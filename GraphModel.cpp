// ----------------------------------------------------------------------------
// ProcessGraph - node-based processing pipelines for PixInsight
// GraphModel.cpp
// ----------------------------------------------------------------------------

#include "GraphModel.h"

#include <pcl/Console.h>
#include <pcl/ElapsedTime.h>
#include <pcl/Exception.h>
#include <pcl/ImageVariant.h>
#include <pcl/IntegerResample.h>
#include <pcl/Process.h>
#include <pcl/ProcessParameter.h>

#include <algorithm>

namespace pcl
{

// ----------------------------------------------------------------------------
// Helpers
// ----------------------------------------------------------------------------

static unsigned s_graphCounter = 0;

static const char* KindToken( NodeKind k )
{
   switch ( k )
   {
   case NodeKind::Source: return "source";
   case NodeKind::Output: return "output";
   default:
   case NodeKind::Process: return "process";
   }
}

static NodeKind KindFromToken( const String& t )
{
   if ( t == "source" )
      return NodeKind::Source;
   if ( t == "output" )
      return NodeKind::Output;
   if ( t == "process" )
      return NodeKind::Process;
   throw Error( "ProcessGraph: unknown node kind '" + t + "'" );
}

// Field escaping for the line/pipe based serialization format.
static String Esc( const String& s )
{
   String r;
   for ( String::const_iterator i = s.Begin(); i < s.End(); ++i )
      switch ( *i )
      {
      case '\\': r += "\\\\"; break;
      case '\n': r += "\\n";  break;
      case '\r': r += "\\r";  break;
      case '|':  r += "\\p";  break;
      default:   r += *i;     break;
      }
   return r;
}

static String Unesc( const String& s )
{
   String r;
   for ( String::const_iterator i = s.Begin(); i < s.End(); ++i )
   {
      if ( *i == '\\' && i+1 < s.End() )
      {
         ++i;
         switch ( *i )
         {
         case 'n': r += '\n'; break;
         case 'r': r += '\r'; break;
         case 'p': r += '|';  break;
         default:  r += *i;   break;
         }
      }
      else
         r += *i;
   }
   return r;
}

/*
 * Creates a hidden image window holding a copy of src. The window is never
 * shown, so it doesn't clutter the workspace; it exists so that arbitrary
 * processes can be executed on it through ProcessInstance::ExecuteOn( View& ).
 */
static ImageWindow MakeHiddenCopy( const ImageVariant& src, const IsoString& id )
{
   ImageWindow w( src.Width(), src.Height(), src.NumberOfNominalChannels(),
                  src.BitsPerSample(), src.IsFloatSample(), src.IsColor(),
                  false/*initialProcessing*/, id );
   if ( w.IsNull() )
      throw Error( "ProcessGraph: unable to create working image window." );
   ImageVariant dst = w.MainView().Image();
   dst.CopyImage( src );
   return w;
}

/*
 * Row index to pass for scalar (non-table) parameters in ProcessInstance
 * ParameterValue() / SetParameterValue(). PCL's default (~0, "not a table
 * cell") is rejected by the PixInsight core ("Invalid table row index"), and
 * every failed call pops up a core error dialog; row 0 works. Verified on
 * PixInsight 2026-11 with LRGBCombination.mL.
 */
static const size_type ScalarRow = 0;

/*
 * Replaces $in1..$inN tokens in every string parameter (including string
 * columns of table parameters) of a process instance.
 */
static void SubstituteTokens( ProcessInstance& inst, const StringList& auxIds )
{
   if ( auxIds.IsEmpty() )
      return;

   auto subst = []( String s, const StringList& ids ) -> String
   {
      // Descending order so that $in10 is replaced before $in1.
      for ( int k = int( ids.Length() ); k >= 1; --k )
         s.ReplaceString( String().Format( "$in%d", k ), ids[k-1] );
      return s;
   };

   Process P = inst.ParentProcess();
   ProcessParameter::parameter_list params = P.Parameters();
   for ( const ProcessParameter& p : params )
   {
      if ( p.IsReadOnly() )
         continue;
      if ( p.IsString() )
      {
         String v = inst.ParameterValue( p, ScalarRow ).ToString();
         String w = subst( v, auxIds );
         if ( w != v )
            inst.SetParameterValue( Variant( w ), p, ScalarRow );
      }
      else if ( p.IsTable() )
      {
         ProcessParameter::parameter_list cols = p.TableColumns();
         size_type rows = inst.TableRowCount( p );
         for ( const ProcessParameter& c : cols )
            if ( c.IsString() && !c.IsReadOnly() )
               for ( size_type r = 0; r < rows; ++r )
               {
                  String v = inst.ParameterValue( c, r ).ToString();
                  String w = subst( v, auxIds );
                  if ( w != v )
                     inst.SetParameterValue( Variant( w ), c, r );
               }
      }
   }
}

// ----------------------------------------------------------------------------
// Parameter (de)serialization
//
// ProcessInstance::FromSource() is not implemented in PCL (always returns a
// null instance), so node parameters are stored as explicit values and
// written back into a default instance with SetParameterValue(). Encoding,
// entries separated by ';' (no entry can contain ';', '|' or a newline):
//
//    <param>=<value>              scalar parameter
//    <table>#<rows>               table row count (precedes its cells)
//    <table>.<column>@<row>=<value>
//
// <value> is 'n' + number (bool 0/1, enum/integer, real %.17g), or 's' + Base64
// of the UTF-8 string, or 'b' + Base64 of a binary block.
// ----------------------------------------------------------------------------

static IsoString EncodeValue( const Variant& v, const ProcessParameter& p )
{
   if ( p.IsString() )
      return 's' + IsoString::ToBase64( v.ToString().ToUTF8() );
   if ( p.IsBlock() )
      return 'b' + IsoString::ToBase64( v.ToByteArray() );
   if ( p.IsBoolean() )
      return v.ToBool() ? "n1" : "n0";
   if ( p.IsReal() )
      return IsoString().Format( "n%.17g", v.ToDouble() );
   return IsoString().Format( "n%lld", (long long)v.ToInt64() );
}

static Variant DecodeValue( const IsoString& s, const ProcessParameter& p )
{
   if ( s.IsEmpty() )
      return Variant();
   IsoString body = s.Substring( 1 );
   switch ( s[0] )
   {
   case 's':
      {
         // FromBase64() returns a ByteArray that is NOT null-terminated, and
         // UTF8ToUTF16() calls strlen(): copy into an IsoString first.
         ByteArray bytes = body.FromBase64();
         IsoString utf8;
         if ( !bytes.IsEmpty() )
            utf8 = IsoString( reinterpret_cast<const char*>( bytes.Begin() ),
                              reinterpret_cast<const char*>( bytes.End() ) );
         return String::UTF8ToUTF16( utf8.c_str() );
      }
   case 'b':
      return body.FromBase64();
   case 'n':
      if ( p.IsBoolean() )
         return Variant( body.ToInt() != 0 );
      if ( p.IsReal() )
         return Variant( body.ToDouble() );
      if ( p.IsEnumeration() )
         return Variant( body.ToInt() );
      return Variant( body.ToInt64() );
   default:
      return Variant();
   }
}

static String EncodeParameters( const ProcessInstance& inst )
{
   IsoStringList entries;
   for ( const ProcessParameter& p : inst.ParentProcess().Parameters() )
   {
      if ( p.IsReadOnly() )
         continue;
      if ( p.IsTable() )
      {
         size_type rows = inst.TableRowCount( p );
         entries << p.Id() + IsoString().Format( "#%u", unsigned( rows ) );
         for ( const ProcessParameter& c : p.TableColumns() )
            if ( !c.IsReadOnly() )
               for ( size_type r = 0; r < rows; ++r )
                  entries << p.Id() + '.' + c.Id() + IsoString().Format( "@%u=", unsigned( r ) )
                           + EncodeValue( inst.ParameterValue( c, r ), c );
      }
      else
         entries << p.Id() + '=' + EncodeValue( inst.ParameterValue( p, ScalarRow ), p );
   }
   return String( IsoString().ToSeparated( entries, ';' ) );
}

/*
 * Returns a default instance of the process with the encoded parameters
 * applied. Entries for parameters the process no longer has are skipped, so
 * graphs survive process version changes. Failures are reported in 'warnings'.
 */
static ProcessInstance DecodeParameters( const Process& P, const String& text, String& warnings )
{
   ProcessInstance inst( P );

   // Index the process parameters, so unknown ids never reach the core API
   // (every failed core call shows an error dialog).
   IsoStringList scalars, tables;
   for ( const ProcessParameter& p : P.Parameters() )
      if ( !p.IsReadOnly() )
         (p.IsTable() ? tables : scalars) << p.Id();

   IsoStringList entries;
   IsoString( text.ToUTF8() ).Break( entries, ';' );
   for ( const IsoString& e : entries )
   {
      try
      {
         size_type eq = e.Find( '=' );
         size_type hash = e.Find( '#' );
         if ( hash != String::notFound && (eq == String::notFound || hash < eq) )
         {
            IsoString table = e.Left( hash );
            if ( tables.Contains( table ) )
               inst.AllocateTableRows( ProcessParameter( P, table ), size_type( e.Substring( hash+1 ).ToUInt() ) );
            continue;
         }
         if ( eq == String::notFound )
            continue;
         IsoString key = e.Left( eq ), value = e.Substring( eq+1 );
         size_type dot = key.Find( '.' ), at = key.Find( '@' );
         if ( dot != String::notFound && at != String::notFound && dot < at )
         {
            IsoString table = key.Left( dot ), column = key.Substring( dot+1, at-dot-1 );
            size_type row = key.Substring( at+1 ).ToUInt();
            if ( !tables.Contains( table ) )
               continue;
            ProcessParameter t( P, table );
            bool known = false;
            for ( const ProcessParameter& c : t.TableColumns() )
               if ( c.Id() == column && !c.IsReadOnly() )
                  known = true;
            if ( !known || row >= inst.TableRowCount( t ) )
               continue;
            ProcessParameter c( t, column );
            Variant v = DecodeValue( value, c );
            if ( v.IsValid() )
               inst.SetParameterValue( v, c, row );
         }
         else if ( scalars.Contains( key ) )
         {
            ProcessParameter p( P, key );
            Variant v = DecodeValue( value, p );
            if ( v.IsValid() )
               inst.SetParameterValue( v, p, ScalarRow );
         }
      }
      catch ( Exception& x )
      {
         warnings += String( e.Left( 40 ) ) + ": " + x.Message() + "; ";
      }
   }
   return inst;
}

// ----------------------------------------------------------------------------
// Image-input discovery
// ----------------------------------------------------------------------------

/*
 * PCL has no "this parameter is a view id" flag, so image inputs are found by
 * parameter naming conventions, checked against the processes that ship with
 * PixInsight: id (table column, e.g. LRGBCombination/ChannelCombination
 * channels), viewId, *ViewId (referenceViewId, backgroundReferenceViewId,
 * supportViewId, inputViewId, ...), reference*Image* / reference*View*.
 * Identifiers of images a process *creates* (newImageId, correctedImageId,
 * outputId, ...) are excluded.
 */
static bool IsImageIdName( const IsoString& id )
{
   IsoString s = id.Lowercase();
   static const char* const excludedPrefixes[] =
      { "new", "output", "corrected", "catalog", "field", "model", "signing" };
   for ( const char* p : excludedPrefixes )
      if ( s.StartsWith( p ) )
         return false;
   return s == "id"
       || s.EndsWith( "viewid" )
       || (s.StartsWith( "reference" ) && (s.Contains( "image" ) || s.Contains( "view" )));
}

/*
 * Cosmetic socket labels for well-known table rows. Purely presentational:
 * discovery and execution stay generic; unknown tables get "table[row]".
 */
static StringList RowLabelHint( const IsoString& processId, const IsoString& tableId )
{
   struct Hint { const char* process; const char* table; const char* labels; };
   static const Hint hints[] =
   {
      { "LRGBCombination",    "channels", "R,G,B,L" },
      { "ChannelCombination", "channels", "R,G,B" }
   };
   StringList labels;
   for ( const Hint& h : hints )
      if ( processId == h.process && tableId == h.table )
         String( h.labels ).Break( labels, ',' );
   return labels;
}

image_input_list ProcessGraph::DiscoverImageInputs( const Process& P )
{
   const size_type maxRows = 8;
   image_input_list inputs;
   try
   {
      for ( const ProcessParameter& p : P.Parameters() )
      {
         if ( p.IsReadOnly() )
            continue;

         if ( p.IsString() )
         {
            if ( IsImageIdName( p.Id() ) )
            {
               ImageInput in;
               in.param = p.Id();
               in.label = String( p.Id() );
               inputs.Add( in );
            }
         }
         else if ( p.IsTable() )
         {
            IsoString idColumn, enabledColumn;
            for ( const ProcessParameter& c : p.TableColumns() )
            {
               if ( c.IsReadOnly() )
                  continue;
               if ( idColumn.IsEmpty() && c.IsString() && IsImageIdName( c.Id() ) )
                  idColumn = c.Id();
               else if ( enabledColumn.IsEmpty() && c.IsBoolean() && c.Id().Lowercase() == "enabled" )
                  enabledColumn = c.Id();
            }
            if ( idColumn.IsEmpty() )
               continue;

            // Fixed-length tables (e.g. LRGB channels) have one socket per
            // row; otherwise use the row count of a default instance.
            size_type minLen = 0, maxLen = 0;
            p.GetLengthLimits( minLen, maxLen );
            size_type rows = (minLen > 0 && minLen == maxLen) ? minLen
                                                               : ProcessInstance( P ).TableRowCount( p );
            rows = Min( rows, maxRows );

            StringList hint = RowLabelHint( P.Id(), p.Id() );
            for ( size_type r = 0; r < rows; ++r )
            {
               ImageInput in;
               in.param = p.Id();
               in.column = idColumn;
               in.row = int( r );
               in.enabledColumn = enabledColumn;
               in.label = (r < hint.Length()) ? hint[r] : String( p.Id() ) + String().Format( "[%u]", unsigned( r ) );
               inputs.Add( in );
            }
         }
      }
   }
   catch ( ... )
   {
      // Introspection failure must never prevent adding a node: no image inputs.
      inputs.Clear();
   }
   return inputs;
}

// ----------------------------------------------------------------------------
// GraphNode
// ----------------------------------------------------------------------------

String GraphNode::InputName( int socket ) const
{
   if ( socket == 0 )
      return "image";
   if ( kind == NodeKind::Process )
   {
      if ( socket < FirstAuxSocket() )
         return imageInputs[socket-1].label;
      return String().Format( "$in%d", socket - FirstAuxSocket() + 1 );
   }
   return String();
}

String GraphNode::Title() const
{
   if ( !label.IsEmpty() )
      return label;
   switch ( kind )
   {
   case NodeKind::Source:  return "Source";
   case NodeKind::Output:  return "Output";
   default:
   case NodeKind::Process: return String( processId );
   }
}

// ----------------------------------------------------------------------------
// ProcessGraph
// ----------------------------------------------------------------------------

ProcessGraph::ProcessGraph() : m_uid( ++s_graphCounter )
{
}

ProcessGraph::~ProcessGraph()
{
   ReleaseCaches();
}

GraphNode* ProcessGraph::Node( int id ) const
{
   for ( const auto& n : m_nodes )
      if ( n->id == id )
         return n.get();
   return nullptr;
}

const GraphLink* ProcessGraph::LinkInto( int toNode, int socket ) const
{
   for ( const GraphLink& l : m_links )
      if ( l.toNode == toNode && l.toSocket == socket )
         return &l;
   return nullptr;
}

GraphNode& ProcessGraph::NewNode( NodeKind kind, const DPoint& pos )
{
   std::unique_ptr<GraphNode> n( new GraphNode );
   n->id = m_nextId++;
   n->kind = kind;
   n->pos = pos;
   m_nodes.push_back( std::move( n ) );
   return *m_nodes.back();
}

int ProcessGraph::AddSourceNode( const IsoString& viewId, const DPoint& pos )
{
   GraphNode& n = NewNode( NodeKind::Source, pos );
   n.viewId = viewId;
   n.isTarget = TargetSourceCount() == 0; // first source becomes the target by default
   return n.id;
}

int ProcessGraph::AddProcessNode( const ProcessInstance& instance, const DPoint& pos )
{
   if ( instance.IsNull() )
      throw Error( "ProcessGraph: null process instance." );
   GraphNode& n = NewNode( NodeKind::Process, pos );
   n.instance.reset( new ProcessInstance( instance.Clone() ) );
   n.processId = instance.ParentProcess().Id();
   n.imageInputs = DiscoverImageInputs( instance.ParentProcess() );
   return n.id;
}

int ProcessGraph::AddOutputNode( const IsoString& windowId, const DPoint& pos )
{
   GraphNode& n = NewNode( NodeKind::Output, pos );
   n.viewId = windowId.IsEmpty() ? IsoString().Format( "PG_out%d", n.id ) : windowId;
   return n.id;
}

void ProcessGraph::RemoveNode( int id )
{
   MarkDirty( id );
   m_links.erase( std::remove_if( m_links.begin(), m_links.end(),
                     [id]( const GraphLink& l ) { return l.fromNode == id || l.toNode == id; } ),
                  m_links.end() );
   for ( auto i = m_nodes.begin(); i != m_nodes.end(); ++i )
      if ( (*i)->id == id )
      {
         ReleaseCache( **i );
         m_nodes.erase( i );
         break;
      }
}

bool ProcessGraph::IsReachable( int from, int to ) const
{
   if ( from == to )
      return true;
   for ( const GraphLink& l : m_links )
      if ( l.fromNode == from && IsReachable( l.toNode, to ) )
         return true;
   return false;
}

bool ProcessGraph::Connect( int fromNode, int toNode, int toSocket )
{
   GraphNode* a = Node( fromNode );
   GraphNode* b = Node( toNode );
   if ( a == nullptr || b == nullptr )
      return false;
   if ( a->kind == NodeKind::Output )
      return false;
   if ( toSocket < 0 || toSocket >= b->NumberOfInputs() )
      return false;
   if ( IsReachable( toNode, fromNode ) ) // would create a cycle
      return false;

   Disconnect( toNode, toSocket );
   GraphLink l;
   l.fromNode = fromNode;
   l.toNode = toNode;
   l.toSocket = toSocket;
   m_links.push_back( l );
   MarkDirty( toNode );
   return true;
}

void ProcessGraph::Disconnect( int toNode, int toSocket )
{
   auto i = std::find_if( m_links.begin(), m_links.end(),
               [=]( const GraphLink& l ) { return l.toNode == toNode && l.toSocket == toSocket; } );
   if ( i != m_links.end() )
   {
      m_links.erase( i );
      MarkDirty( toNode );
   }
}

void ProcessGraph::SetAuxInputs( int id, int count )
{
   GraphNode* n = Node( id );
   if ( n == nullptr || n->kind != NodeKind::Process )
      return;
   n->auxInputs = Range( count, 0, 16 );
   m_links.erase( std::remove_if( m_links.begin(), m_links.end(),
                     [n]( const GraphLink& l ) { return l.toNode == n->id && l.toSocket >= n->NumberOfInputs(); } ),
                  m_links.end() );
   MarkDirty( id );
}

void ProcessGraph::SetProcessInstance( int id, const ProcessInstance& instance )
{
   GraphNode* n = Node( id );
   if ( n == nullptr || n->kind != NodeKind::Process || instance.IsNull() )
      return;
   IsoString processId = instance.ParentProcess().Id();
   n->instance.reset( new ProcessInstance( instance.Clone() ) );
   if ( processId != n->processId )
   {
      n->processId = processId;
      n->imageInputs = DiscoverImageInputs( instance.ParentProcess() );
      m_links.erase( std::remove_if( m_links.begin(), m_links.end(),
                        [n]( const GraphLink& l ) { return l.toNode == n->id && l.toSocket >= n->NumberOfInputs(); } ),
                     m_links.end() );
   }
   MarkDirty( id );
}

void ProcessGraph::Clear()
{
   ReleaseCaches();
   m_nodes.clear();
   m_links.clear();
   m_nextId = 1;
}

// ----------------------------------------------------------------------------

void ProcessGraph::MarkDirty( int id )
{
   GraphNode* n = Node( id );
   if ( n == nullptr || n->visiting )
      return;
   n->dirty = true;
   n->visiting = true; // recursion guard
   for ( const GraphLink& l : m_links )
      if ( l.fromNode == id )
         MarkDirty( l.toNode );
   n->visiting = false;
}

void ProcessGraph::MarkAllDirty()
{
   for ( auto& n : m_nodes )
      n->dirty = true;
}

void ProcessGraph::ReleaseCache( GraphNode& n )
{
   n.result = View();
   if ( !n.owned.IsNull() )
   {
      n.owned.ForceClose();
      n.owned = ImageWindow();
   }
}

void ProcessGraph::ReleaseCaches()
{
   for ( auto& n : m_nodes )
   {
      ReleaseCache( *n );
      n->dirty = true;
   }
}

void ProcessGraph::SetPreviewScale( int s )
{
   s = (s >= 8) ? 8 : (s >= 4) ? 4 : (s >= 2) ? 2 : 1;
   if ( s != m_previewScale )
   {
      m_previewScale = s;
      MarkAllDirty();
   }
}

IsoString ProcessGraph::CacheId( const GraphNode& n ) const
{
   return IsoString().Format( "_PG%u_N%d", m_uid, n.id );
}

std::vector<int> ProcessGraph::OutputNodeIds() const
{
   std::vector<int> ids;
   for ( const auto& n : m_nodes )
      if ( n->kind == NodeKind::Output )
         ids.push_back( n->id );
   return ids;
}

int ProcessGraph::TargetSourceCount() const
{
   int count = 0;
   for ( const auto& n : m_nodes )
      if ( n->kind == NodeKind::Source && n->isTarget )
         ++count;
   return count;
}

// ----------------------------------------------------------------------------

View ProcessGraph::Evaluate( int id )
{
   GraphNode* n = Node( id );
   if ( n == nullptr )
      throw Error( String().Format( "ProcessGraph: invalid node #%d", id ) );

   if ( !n->dirty && !n->result.IsNull() )
      return n->result;

   if ( n->visiting )
      throw Error( "ProcessGraph: cycle detected at node '" + n->Title() + "'" );

   n->visiting = true;
   n->error.Clear();
   ElapsedTime T;
   try
   {
      switch ( n->kind )
      {
      case NodeKind::Source:  EvaluateSource( *n );  break;
      case NodeKind::Process: EvaluateProcess( *n ); break;
      case NodeKind::Output:  EvaluateOutput( *n );  break;
      }
   }
   catch ( Exception& x )
   {
      n->visiting = false;
      n->error = x.Message();
      throw;
   }
   catch ( ... )
   {
      n->visiting = false;
      n->error = "Unknown error";
      throw;
   }
   n->visiting = false;
   n->dirty = false;
   n->seconds = T();
   return n->result;
}

void ProcessGraph::EvaluateSource( GraphNode& n )
{
   View v = (n.isTarget && !m_target.IsNull()) ? m_target : View::ViewById( n.viewId );
   if ( v.IsNull() )
      throw Error( "Source '" + n.Title() + "': no such view: '" + String( n.viewId ) + "'" );

   ReleaseCache( n );

   if ( m_previewScale > 1 )
   {
      // Interactive proxy: 32-bit float, integer-downsampled copy.
      ImageVariant src = v.Image();
      ImageVariant tmp;
      tmp.CreateFloatImage( 32 );
      tmp.CopyImage( src );
      IntegerResample R( -m_previewScale );
      R >> static_cast<Image&>( *tmp );
      n.owned = MakeHiddenCopy( tmp, CacheId( n ) );
      n.result = n.owned.MainView();
   }
   else
   {
      // Full resolution: reference the view directly, no copy. Downstream
      // Process nodes always work on their own copies, so it is never modified.
      n.result = v;
   }
}

void ProcessGraph::EvaluateProcess( GraphNode& n )
{
   if ( !n.instance || n.instance->IsNull() )
      throw Error( "Process node '" + n.Title() + "' has no process instance." );

   // Image inputs: evaluate connected upstream nodes first (null id = unconnected).
   StringList imageIds;
   bool anyImageInput = false;
   for ( size_type j = 0; j < n.imageInputs.Length(); ++j )
   {
      const GraphLink* l = LinkInto( n.id, 1 + int( j ) );
      imageIds << ((l != nullptr) ? String( Evaluate( l->fromNode ).FullId() ) : String());
      if ( l != nullptr )
         anyImageInput = true;
   }

   // With 'image' connected, the process runs on a copy of it. Without it,
   // a node whose image inputs are connected runs globally and adopts the
   // image the process creates (e.g. ChannelCombination from R,G,B inputs).
   const GraphLink* primary = LinkInto( n.id, 0 );
   if ( primary == nullptr && !anyImageInput )
      throw Error( "Process node '" + n.Title() + "': input 'image' is not connected." );
   View in = (primary != nullptr) ? Evaluate( primary->fromNode ) : View::Null();

   StringList auxIds;
   for ( int k = 1; k <= n.auxInputs; ++k )
   {
      const GraphLink* l = LinkInto( n.id, n.FirstAuxSocket() + k - 1 );
      if ( l == nullptr )
         throw Error( "Process node '" + n.Title() + "': input $in" + String().Format( "%d", k ) + " is not connected." );
      auxIds << String( Evaluate( l->fromNode ).FullId() );
   }

   // Fresh hidden window per evaluation: no undo history accumulates, and the
   // window keeps a stable id so other nodes' $inN references stay valid.
   ReleaseCache( n );
   if ( !in.IsNull() )
   {
      n.owned = MakeHiddenCopy( in.Image(), CacheId( n ) );
      n.result = n.owned.MainView();
   }

   ProcessInstance exec = n.instance->Clone();

   // Connected image inputs override the corresponding parameter; for tables
   // with an 'enabled' column, rows are enabled iff their socket is connected.
   // Unconnected scalar inputs keep the value set in the process window.
   for ( size_type j = 0; j < n.imageInputs.Length(); ++j )
   {
      const ImageInput& b = n.imageInputs[j];
      const String& viewId = imageIds[j];
      try
      {
         ProcessParameter p( exec.ParentProcess(), b.param );
         if ( b.row >= 0 )
         {
            if ( !viewId.IsEmpty() )
               if ( !exec.SetParameterValue( Variant( viewId ), ProcessParameter( p, b.column ), size_type( b.row ) ) )
                  throw Error( "the process rejected the value" );
            if ( !b.enabledColumn.IsEmpty() )
               if ( !exec.SetParameterValue( Variant( !viewId.IsEmpty() ), ProcessParameter( p, b.enabledColumn ), size_type( b.row ) ) )
                  throw Error( "the process rejected the value" );
         }
         else if ( !viewId.IsEmpty() )
         {
            if ( !exec.SetParameterValue( Variant( viewId ), p, ScalarRow ) )
               throw Error( "the process rejected the value" );
         }
      }
      catch ( Exception& x )
      {
         throw Error( n.Title() + ": cannot set input '" + b.label + "': " + x.Message() );
      }
   }

   try
   {
      SubstituteTokens( exec, auxIds );
   }
   catch ( Exception& x )
   {
      throw Error( n.Title() + ": cannot substitute $inN inputs: " + x.Message() );
   }

   String whyNot;
   if ( in.IsNull() )
   {
      ExecuteGlobalAndAdopt( n, exec );
      return;
   }

   View target = n.result;
   if ( !exec.CanExecuteOn( target, whyNot ) )
      throw Error( n.Title() + ": " + whyNot );

   Console().WriteLn( "<end><cbr><b>ProcessGraph:</b> " + n.Title() );
   if ( !exec.ExecuteOn( target, false/*swapFile*/ ) )
      throw Error( n.Title() + ": process execution failed." );
}

/*
 * Executes a process globally and adopts the image window it creates as the
 * node's result (hidden, renamed to the node's cache id). Any additional new
 * windows are closed, since a node has a single output.
 */
void ProcessGraph::ExecuteGlobalAndAdopt( GraphNode& n, ProcessInstance& exec )
{
   String whyNot;
   if ( !exec.CanExecuteGlobal( whyNot ) )
      throw Error( n.Title() + ": input 'image' is not connected, and the process cannot run globally: " + whyNot );

   IsoStringList before;
   for ( const ImageWindow& w : ImageWindow::AllWindows() )
      before << w.MainView().FullId();

   Console().WriteLn( "<end><cbr><b>ProcessGraph:</b> " + n.Title() + " (global)" );
   if ( !exec.ExecuteGlobal() )
      throw Error( n.Title() + ": process execution failed." );

   ImageWindow created;
   for ( ImageWindow& w : ImageWindow::AllWindows() )
      if ( !before.Contains( w.MainView().FullId() ) )
      {
         if ( created.IsNull() )
            created = w;
         else
            w.ForceClose();
      }

   if ( created.IsNull() )
      throw Error( n.Title() + ": the process did not create an image. Connect the 'image' input to run it on an image." );

   created.Hide();
   created.MainView().Rename( CacheId( n ) );
   n.owned = created;
   n.result = created.MainView();
}

void ProcessGraph::EvaluateOutput( GraphNode& n )
{
   const GraphLink* l = LinkInto( n.id, 0 );
   if ( l == nullptr )
      throw Error( "Output '" + n.Title() + "': input is not connected." );
   ReleaseCache( n );
   n.result = Evaluate( l->fromNode );
}

ImageWindow ProcessGraph::Publish( int outputNodeId )
{
   GraphNode* n = Node( outputNodeId );
   if ( n == nullptr || n->kind != NodeKind::Output )
      throw Error( "ProcessGraph: not an output node." );

   for ( const auto& s : m_nodes )
      if ( s->kind == NodeKind::Source && s->viewId == n->viewId )
         throw Error( "Output '" + n->Title() + "' would overwrite its own source view '" + String( n->viewId ) + "'." );

   View r = Evaluate( outputNodeId );
   ImageVariant src = r.Image();

   ImageWindow w = ImageWindow::WindowById( n->viewId );
   if ( w.IsNull() )
   {
      w = MakeHiddenCopy( src, n->viewId );
      w.Show();
      w.ZoomToFit( true/*optimalFit*/, false/*allowMagnification*/ );
   }
   else
   {
      // Update in place so the user keeps zoom, position, STF, etc.
      View mv = w.MainView();
      mv.Lock();
      ImageVariant dst = mv.Image();
      dst.CopyImage( src );
      mv.Unlock();
      w.Regenerate();
   }
   return w;
}

int ProcessGraph::PublishAll( StringList& errors )
{
   int failures = 0;
   for ( int id : OutputNodeIds() )
      try
      {
         Publish( id );
      }
      catch ( Exception& x )
      {
         ++failures;
         errors << x.Message();
      }
   return failures;
}

// ----------------------------------------------------------------------------
// Serialization
//
//    #ProcessGraph 3
//    scale|<n>
//    node|<id>|<kind>|<x>|<y>|<label>|<processId>|<viewId>|<aux>|<isTarget>|<linkIcon>|<iconId>|<parameters>
//    link|<from>|<to>|<socket>
//
// Version 3: <instanceSource> is replaced by <parameters>, the encoding of
// EncodeParameters() (FromSource() is not implemented in PCL, so the JS source
// stored by versions 1-2 cannot be restored; those nodes load with default
// parameters).
//
// Version 2: process node sockets are 0 = image, 1..B = image inputs
// (derived from the process, see DiscoverImageInputs), then the $inN
// sockets. Version 1 had no image inputs ($inN at 1..N); its links are
// remapped on load.
//
// Fields are escaped (\\, \n, \r, \p for '|'). The process instance is stored
// as JavaScript source generated by ProcessInstance::ToSource(), so it is
// human-readable and survives process version changes the same way icons do.
// ----------------------------------------------------------------------------

String ProcessGraph::Serialize() const
{
   String s = "#ProcessGraph 3\n";
   s.AppendFormat( "scale|%d\n", m_previewScale );
   for ( const auto& n : m_nodes )
   {
      String src;
      if ( n->kind == NodeKind::Process && n->instance && !n->instance->IsNull() )
         src = EncodeParameters( *n->instance );

      s.AppendFormat( "node|%d|", n->id );
      s += KindToken( n->kind );
      s.AppendFormat( "|%.1f|%.1f|", n->pos.x, n->pos.y );
      s += Esc( n->label ) + '|';
      s += Esc( String( n->processId ) ) + '|';
      s += Esc( String( n->viewId ) ) + '|';
      s.AppendFormat( "%d|%d|%d|", n->auxInputs, n->isTarget ? 1 : 0, n->linkIcon ? 1 : 0 );
      s += Esc( String( n->iconId ) ) + '|';
      s += Esc( src ) + '\n';
   }
   for ( const GraphLink& l : m_links )
      s.AppendFormat( "link|%d|%d|%d\n", l.fromNode, l.toNode, l.toSocket );
   return s;
}

void ProcessGraph::Deserialize( const String& text, bool restoreParameters )
{
   Clear();
   if ( text.Trimmed().IsEmpty() )
      return;

   StringList lines;
   text.Break( lines, '\n' );

   int maxId = 0;
   int version = 1;
   for ( const String& rawLine : lines )
   {
      String line = rawLine;
      line.Trim();
      if ( line.StartsWith( "#ProcessGraph " ) )
      {
         version = line.Substring( 14 ).Trimmed().ToInt();
         if ( version < 1 || version > 3 )
            throw Error( String().Format( "ProcessGraph: unsupported graph format version %d", version ) );
         continue;
      }
      if ( line.IsEmpty() || line.StartsWith( '#' ) )
         continue;

      StringList f;
      line.Break( f, '|' );
      for ( String& x : f )
         x = Unesc( x );

      if ( f[0] == "scale" && f.Length() >= 2 )
      {
         SetPreviewScale( f[1].ToInt() );
      }
      else if ( f[0] == "node" && f.Length() >= 13 )
      {
         std::unique_ptr<GraphNode> n( new GraphNode );
         n->id        = f[1].ToInt();
         n->kind      = KindFromToken( f[2] );
         n->pos       = DPoint( f[3].ToDouble(), f[4].ToDouble() );
         n->label     = f[5];
         n->processId = f[6].ToUTF8();
         n->viewId    = f[7].ToUTF8();
         n->auxInputs = f[8].ToInt();
         n->isTarget  = f[9].ToInt() != 0;
         n->linkIcon  = f[10].ToInt() != 0;
         n->iconId    = f[11].ToUTF8();

         if ( n->kind == NodeKind::Process && restoreParameters )
         {
            ProcessInstance inst = ProcessInstance::Null();
            try
            {
               Process P( n->processId );
               if ( version >= 3 )
               {
                  String warnings;
                  inst = DecodeParameters( P, f[12], warnings );
                  if ( !warnings.IsEmpty() )
                     n->error = "Some parameters could not be restored: " + warnings;
               }
               else
               {
                  // Versions 1-2 stored JS source, which PCL cannot parse
                  // (FromSource() is not implemented): default parameters.
                  inst = ProcessInstance( P );
                  n->error = "Saved by an older ProcessGraph version: parameters reset to defaults.";
               }
            }
            catch ( ... )
            {
            }
            if ( !inst.IsNull() )
            {
               n->instance.reset( new ProcessInstance( inst ) );
               n->imageInputs = DiscoverImageInputs( inst.ParentProcess() );
            }
            else
               n->error = "Process not available: " + String( n->processId );
         }

         maxId = Max( maxId, n->id );
         m_nodes.push_back( std::move( n ) );
      }
      else if ( f[0] == "link" && f.Length() >= 4 )
      {
         GraphLink l;
         l.fromNode = f[1].ToInt();
         l.toNode   = f[2].ToInt();
         l.toSocket = f[3].ToInt();
         m_links.push_back( l );
      }
   }

   // Version 1 -> 2: $inN sockets moved after the image-input sockets.
   if ( version < 2 )
      for ( GraphLink& l : m_links )
         if ( l.toSocket >= 1 )
            if ( GraphNode* b = Node( l.toNode ) )
               if ( b->kind == NodeKind::Process )
                  l.toSocket += int( b->imageInputs.Length() );

   // Drop dangling links.
   m_links.erase( std::remove_if( m_links.begin(), m_links.end(),
                     [this]( const GraphLink& l )
                     {
                        GraphNode* b = Node( l.toNode );
                        return Node( l.fromNode ) == nullptr || b == nullptr || l.toSocket >= b->NumberOfInputs();
                     } ),
                  m_links.end() );

   m_nextId = maxId + 1;
}

// ----------------------------------------------------------------------------

} // pcl
