// ----------------------------------------------------------------------------
// ProcessGraph - node-based processing pipelines for PixInsight
// ProcessGraphInterface.cpp
// ----------------------------------------------------------------------------

#include "ProcessGraphInterface.h"
#include "ProcessGraphProcess.h"

#include <pcl/Console.h>
#include <pcl/ElapsedTime.h>
#include <pcl/ErrorHandler.h>
#include <pcl/ImageWindow.h>
#include <pcl/MetaModule.h>
#include <pcl/Process.h>
#include <pcl/ProcessParameter.h>
#include <pcl/api/APIInterface.h> // direct icon enumeration, see WorkspaceIcons()

#include <algorithm>
#include <cmath>

namespace pcl
{

ProcessGraphInterface* TheProcessGraphInterface = nullptr;

// ----------------------------------------------------------------------------

/*
 * Lists the process icons in the workspace.
 *
 * Do NOT use pcl::ProcessInstance::Icons() / IconsByProcessId(): crash dumps
 * showed heap corruption (0xC0000374) detected when IconsByProcessId() frees
 * its buffer, after the core wrote icon ids into a buffer sized with
 * IsoString::Reserve( len ); IconsByProcessId() also creates a process
 * instance per icon inside the core's enumeration loop. This calls the core
 * directly with an oversized buffer and a callback that only copies the id.
 */
static api_bool api_func CollectIconId( const char* iconId, void* data )
{
   if ( iconId != nullptr )
      reinterpret_cast<IsoStringList*>( data )->Add( IsoString( iconId ) );
   return api_true;
}

static IsoStringList WorkspaceIcons()
{
   IsoStringList icons;
   size_type len = 0;
   (*API->Process->EnumerateProcessIcons)( nullptr, nullptr, &len, nullptr );
   if ( len > 0 )
   {
      ByteArray buffer( len + 4096, uint8( 0 ) );
      (*API->Process->EnumerateProcessIcons)( CollectIconId, reinterpret_cast<char*>( buffer.Begin() ), &len, &icons );
   }
   return icons;
}

// Process id of the instance transported by an icon; empty if not a process icon.
static IsoString IconProcessId( const IsoString& iconId )
{
   ProcessInstance instance = ProcessInstance::FromIcon( iconId );
   return instance.IsNull() ? IsoString() : instance.ParentProcess().Id();
}

// ----------------------------------------------------------------------------

ProcessGraphInterface::ProcessGraphInterface()
   : m_instance( TheProcessGraphProcess )
{
   TheProcessGraphInterface = this;
}

ProcessGraphInterface::~ProcessGraphInterface()
{
   if ( GUI != nullptr )
      delete GUI, GUI = nullptr;
}

IsoString ProcessGraphInterface::Id() const
{
   return "ProcessGraph";
}

MetaProcess* ProcessGraphInterface::Process() const
{
   return TheProcessGraphProcess;
}

String ProcessGraphInterface::IconImageSVGFile() const
{
   return "@module_icons_dir/ProcessGraph.svg";
}

InterfaceFeatures ProcessGraphInterface::Features() const
{
   return InterfaceFeature::Default | InterfaceFeature::ApplyGlobalButton;
}

void ProcessGraphInterface::ApplyInstance() const
{
   m_instance.LaunchOnCurrentView();
}

void ProcessGraphInterface::ApplyInstanceGlobal() const
{
   m_instance.LaunchGlobal();
}

void ProcessGraphInterface::ResetInstance()
{
   ProcessGraphInstance defaultInstance( TheProcessGraphProcess );
   ImportProcess( defaultInstance );
}

bool ProcessGraphInterface::Launch( const MetaProcess& P, const ProcessImplementation*, bool& dynamic, unsigned& /*flags*/ )
{
   if ( GUI == nullptr )
   {
      GUI = new GUIData( *this );
      SetWindowTitle( "ProcessGraph" );
      RebuildLists();
      UpdateControls();
      GUI->IconTimer.Start();
   }

   dynamic = false;
   return &P == TheProcessGraphProcess;
}

ProcessImplementation* ProcessGraphInterface::NewProcess() const
{
   return new ProcessGraphInstance( m_instance );
}

bool ProcessGraphInterface::ValidateProcess( const ProcessImplementation& p, String& whyNot ) const
{
   if ( dynamic_cast<const ProcessGraphInstance*>( &p ) != nullptr )
      return true;
   whyNot = "Not a ProcessGraph instance.";
   return false;
}

bool ProcessGraphInterface::RequiresInstanceValidation() const
{
   return true;
}

bool ProcessGraphInterface::ImportProcess( const ProcessImplementation& p )
{
   const ProcessGraphInstance* x = dynamic_cast<const ProcessGraphInstance*>( &p );
   if ( x == nullptr )
      return false;

   // An evaluation pumps GUI events (Module->ProcessEvents(), process
   // execution), so an icon can be opened mid-evaluation. Replacing the graph
   // then would destroy nodes Evaluate() is using: defer until it finishes.
   if ( m_busy )
   {
      m_pendingImport = x->p_graph;
      m_hasPendingImport = true;
      return true;
   }

   ImportGraph( x->p_graph );
   return true;
}

void ProcessGraphInterface::ImportGraph( const String& graph )
{
   m_instance.p_graph = graph;
   try
   {
      m_graph.Deserialize( graph );
   }
   catch ( Exception& x )
   {
      m_graph.Clear();
      ShowStatus( "Could not load graph: " + x.Message() );
   }
   m_selected = -1;
   m_watchNode = -1;
   m_dirtyAfterBusy.clear();
   m_paramGraphNode = -2; // node ids may be reused by the new graph: rebuild the tree
   UpdateControls();
   ScheduleRecompute();
}

// ----------------------------------------------------------------------------
// Canvas callbacks
// ----------------------------------------------------------------------------

void ProcessGraphInterface::GraphEdited()
{
   SyncInstance();
   UpdateInspector();
   GUI->Canvas.Update();
   ScheduleRecompute();
}

void ProcessGraphInterface::LayoutEdited()
{
   SyncInstance();
}

void ProcessGraphInterface::NodeSelected( int id )
{
   m_selected = id;
   UpdateInspector();
}

void ProcessGraphInterface::NodeActivated( int id )
{
   GraphNode* n = m_graph.Node( id );
   if ( n == nullptr || m_busy )
      return;
   if ( n->kind == NodeKind::Process )
      OpenNativeInterface( *n );
   else if ( n->kind == NodeKind::Output )
   {
      String viewId( n->viewId );
      m_busy = true;
      try
      {
         m_graph.Publish( id );
         ShowStatus( "Published " + viewId );
      }
      catch ( Exception& x )
      {
         ShowStatus( x.Message() );
      }
      m_busy = false;
      FinishBusy();
   }
}

void ProcessGraphInterface::DeleteSelected()
{
   if ( m_selected < 0 )
      return;
   m_graph.RemoveNode( m_selected );
   m_selected = -1;
   GUI->Canvas.SetSelected( -1 );
   GraphEdited();
}

void ProcessGraphInterface::ViewDropped( const View& view, const DPoint& pos )
{
   int id = m_graph.AddSourceNode( view.FullId(), pos );
   m_selected = id;
   GUI->Canvas.SetSelected( id );
   GraphEdited();
}

void ProcessGraphInterface::ShowStatus( const String& text )
{
   if ( GUI != nullptr )
      GUI->Status_Label.SetText( text );
}

// ----------------------------------------------------------------------------
// Internal logic
// ----------------------------------------------------------------------------

void ProcessGraphInterface::SyncInstance()
{
   m_instance.p_graph = m_graph.Serialize();
}

GraphNode* ProcessGraphInterface::SelectedNode() const
{
   return (m_selected >= 0) ? m_graph.Node( m_selected ) : nullptr;
}

void ProcessGraphInterface::ScheduleRecompute()
{
   if ( GUI == nullptr || !GUI->Live_CheckBox.IsChecked() )
      return;
   // Debounce: slider drags restart the timer, so we only recompute once the
   // user pauses for a moment.
   GUI->RecomputeTimer.Stop();
   GUI->RecomputeTimer.Start();
}

void ProcessGraphInterface::Recompute()
{
   if ( GUI == nullptr )
      return;
   if ( m_busy )
   {
      ScheduleRecompute();
      return;
   }

   if ( m_graph.OutputNodeIds().empty() )
   {
      ShowStatus( "Add an Output node to see results." );
      GUI->Canvas.Update();
      return;
   }

   m_busy = true;
   ShowStatus( "Computing..." );
   Module->ProcessEvents();

   ElapsedTime T;
   StringList errors;
   int failures = 0;
   try
   {
      m_graph.SetPreviewScale( 1 << GUI->Scale_ComboBox.CurrentItem() );
      failures = m_graph.PublishAll( errors );
   }
   catch ( ... )
   {
      ++failures;
      errors << "Unexpected error.";
   }
   m_busy = false;

   if ( failures > 0 )
      ShowStatus( "<b>Error:</b> " + errors[0] );
   else
      ShowStatus( String().Format( "Up to date (%.2f s)", T() ) );

   FinishBusy();
}

// Called after every evaluation: applies work deferred while busy.
void ProcessGraphInterface::FinishBusy()
{
   // Parameters edited during the evaluation: the evaluation may have marked
   // those nodes clean after the edit, so mark them dirty again now.
   if ( !m_dirtyAfterBusy.empty() )
   {
      for ( int id : m_dirtyAfterBusy )
         m_graph.MarkDirty( id );
      m_dirtyAfterBusy.clear();
      ScheduleRecompute();
   }
   if ( m_hasPendingImport )
   {
      m_hasPendingImport = false;
      String graph = m_pendingImport;
      m_pendingImport.Clear();
      ImportGraph( graph );
   }
   GUI->Canvas.Update();
}

void ProcessGraphInterface::PlaceAndWire( int newId, bool wireFromSelected )
{
   GraphNode* n = m_graph.Node( newId );
   GraphNode* s = SelectedNode();
   if ( n == nullptr )
      return;

   if ( wireFromSelected && s != nullptr && s->kind != NodeKind::Output )
   {
      n->pos = s->pos + DPoint( 220, 0 );
      // Re-route: whatever consumed the selected node now consumes the new one
      // (insert-in-chain, like Blender's drop-on-link).
      std::vector<GraphLink> downstream;
      for ( const GraphLink& l : m_graph.Links() )
         if ( l.fromNode == s->id && l.fromSocket == 0 ) // reroute the main result only
            downstream.push_back( l );
      m_graph.Connect( s->id, newId, 0 );
      if ( n->kind != NodeKind::Output )
         for ( const GraphLink& l : downstream )
         {
            m_graph.Connect( newId, l.toNode, l.toSocket );
            if ( GraphNode* d = m_graph.Node( l.toNode ) )
               d->pos.x = Max( d->pos.x, n->pos.x + 220 );
         }
   }
   else
      n->pos = GUI->Canvas.VisibleCenter();

   m_selected = newId;
   GUI->Canvas.SetSelected( newId );
   GraphEdited();
}

void ProcessGraphInterface::AddProcessNode( const ProcessInstance& instance, const IsoString& iconId )
{
   try
   {
      int id = m_graph.AddProcessNode( instance, DPoint( 0, 0 ) );
      if ( !iconId.IsEmpty() )
         m_graph.Node( id )->iconId = iconId;
      PlaceAndWire( id, true );
   }
   catch ( Exception& x )
   {
      ShowStatus( x.Message() );
   }
}

/*
 * PCL cannot read parameters back from another process's interface window, so
 * edits return through a process icon (ProcessInstance::FromIcon). To make that
 * a single gesture, opening the window of an unlinked node arms an auto-link:
 * the first new icon of that process that appears in the workspace (the user
 * drags the window's New Instance triangle onto the workspace) is linked to the
 * node. From then on, dragging the triangle onto that icon updates the node.
 */
void ProcessGraphInterface::OpenNativeInterface( GraphNode& n )
{
   if ( !n.instance || n.instance->IsNull() || !n.instance->CanLaunchInterface() )
   {
      ShowStatus( String( n.processId ) + " has no process window to open." );
      return;
   }

   n.instance->LaunchInterface();

   if ( n.linkIcon && !n.iconId.IsEmpty() )
   {
      m_watchNode = -1;
      ShowStatus( "To update this node, drag the " + String( n.processId ) + " window's New Instance "
                  "triangle onto its icon '" + String( n.iconId ) + "'." );
   }
   else
   {
      m_watchNode = n.id;
      m_watchKnownIcons = WorkspaceIcons(); // all icons: any new one is a candidate
      ShowStatus( "Edit the parameters in the " + String( n.processId ) + " window, then drag its New Instance "
                  "triangle onto the workspace. The new icon is linked to this node automatically; later, "
                  "drag the triangle onto that icon to update the node." );
   }
}

void ProcessGraphInterface::PollIcons()
{
   if ( m_busy )
      return;

   // Auto-link a newly created icon to the node whose window was opened.
   if ( m_watchNode >= 0 )
   {
      GraphNode* n = m_graph.Node( m_watchNode );
      if ( n == nullptr || n->kind != NodeKind::Process || n->linkIcon )
         m_watchNode = -1;
      else
         for ( const IsoString& icon : WorkspaceIcons() )
            if ( !m_watchKnownIcons.Contains( icon ) )
            {
               // Check each new icon once: remember it whatever its process.
               m_watchKnownIcons << icon;
               if ( IconProcessId( icon ) != n->processId )
                  continue;
               bool taken = false;
               for ( const auto& o : m_graph.Nodes() )
                  if ( o->linkIcon && o->iconId == icon )
                     taken = true;
               if ( taken )
                  continue;
               n->linkIcon = true;
               n->iconId = icon;
               n->lastIconSource.Clear(); // adopt the icon's parameters below
               m_watchNode = -1;
               RebuildLists();
               UpdateInspector();
               ShowStatus( "Linked " + n->Title() + " to icon '" + String( icon ) + "'." );
               break;
            }
   }

   // Adopt the parameters of linked icons when they change.
   bool changed = false;
   for ( const auto& n : m_graph.Nodes() )
      if ( n->kind == NodeKind::Process && n->linkIcon && !n->iconId.IsEmpty() )
      {
         ProcessInstance ic = ProcessInstance::FromIcon( n->iconId );
         if ( ic.IsNull() )
            continue;
         String src = ic.ToSource( "JavaScript", "P" );
         if ( src != n->lastIconSource )
         {
            n->lastIconSource = src;
            m_graph.SetProcessInstance( n->id, ic );
            changed = true;
         }
      }
   if ( changed )
   {
      m_paramGraphNode = -2; // show the icon's parameters
      UpdateInspector();
      SyncInstance();
      GUI->Canvas.Update();
      ScheduleRecompute();
   }
}

// ----------------------------------------------------------------------------
// Parameter editor
//
// Edits the node's own ProcessInstance with the generic introspection API.
// Every core call uses an explicit row: ScalarParameterRow (0) for scalars,
// the table row for table cells (see GraphModel.h). Only ids obtained from
// Process::Parameters() / TableColumns() reach the core, since every failed
// core call pops up an error dialog.
// ----------------------------------------------------------------------------

static const size_type MaxTableRowsShown = 64;

static ProcessParameter EntryParameter( const pcl::Process& P, const IsoString& param, const IsoString& column )
{
   if ( column.IsEmpty() )
      return ProcessParameter( P, param );
   return ProcessParameter( ProcessParameter( P, param ), column );
}

// Numeric range of a parameter, if it is small enough for a slider.
static bool SliderRange( const ProcessParameter& p, double& lo, double& hi )
{
   p.GetNumericRange( lo, hi );
   return lo < hi && lo > -1.0e7 && hi < 1.0e7;
}

/*
 * Elements of an enumeration parameter. The core cannot list the elements of
 * some enumerations (CurvesTransformation's Rt, Gt, ... interpolation types
 * fail in GetParameterElementIdentifier()); returns false for those, which are
 * then shown and edited as integers. Failures are remembered, so the failing
 * core call is made once per parameter and session.
 */
static bool ReadEnumeration( const ProcessParameter& p, ProcessParameter::enumeration_element_list& elements )
{
   static IsoStringList s_unreadable;
   IsoString key = p.ParentProcess().Id() + '.' + p.Id();
   if ( s_unreadable.Contains( key ) )
      return false;
   try
   {
      elements = p.EnumerationElements();
      return !elements.IsEmpty();
   }
   catch ( Exception& )
   {
      s_unreadable << key;
      return false;
   }
}

static String ParamValueText( const ProcessInstance& inst, const ProcessParameter& p, size_type row )
{
   if ( p.IsBlock() )
      return String().Format( "<%u bytes>", unsigned( inst.ParameterValue( p, row ).ToByteArray().Length() ) );
   Variant v = inst.ParameterValue( p, row );
   if ( !v.IsValid() )
      return String();
   if ( p.IsBoolean() )
      return v.ToBool() ? "true" : "false";
   if ( p.IsEnumeration() )
   {
      int x = v.ToInt();
      ProcessParameter::enumeration_element_list elements;
      if ( ReadEnumeration( p, elements ) )
         for ( const ProcessParameter::EnumerationElement& e : elements )
            if ( e.value == x )
               return String( e.id );
      return String( x );
   }
   if ( p.IsReal() )
   {
      int prec = p.Precision();
      return (prec >= 0 && prec <= 15) ? String().Format( "%.*f", prec, v.ToDouble() )
                                       : String().Format( "%.8g", v.ToDouble() );
   }
   if ( p.IsNumeric() )
      return String().Format( "%lld", (long long)v.ToInt64() );
   String s = v.ToString();
   s.ReplaceString( "\n", " " );
   if ( s.Length() > 120 )
      s = s.Left( 117 ) + "...";
   return s;
}

GraphNode* ProcessGraphInterface::ParamGraphNode() const
{
   GraphNode* n = (m_paramGraphNode >= 0) ? m_graph.Node( m_paramGraphNode ) : nullptr;
   return (n != nullptr && n->kind == NodeKind::Process && n->instance && !n->instance->IsNull()) ? n : nullptr;
}

const ProcessGraphInterface::ParamEntry* ProcessGraphInterface::CurrentParamEntry() const
{
   return (m_paramCurrent >= 0 && m_paramCurrent < int( m_paramEntries.Length() )) ? &m_paramEntries[m_paramCurrent] : nullptr;
}

void ProcessGraphInterface::RebuildParamTree()
{
   if ( GUI == nullptr )
      return;

   // Keep the current entry when the same node is rebuilt (icon sync, row changes).
   GraphNode* sel = SelectedNode();
   int shown = (sel != nullptr && sel->kind == NodeKind::Process) ? sel->id : -1;
   ParamEntry keep;
   bool keepCurrent = false;
   if ( const ParamEntry* e = CurrentParamEntry() )
      if ( shown == m_paramGraphNode || m_paramGraphNode == -2 )
      {
         keep = *e;
         keepCurrent = true;
      }

   bool wasUpdating = m_updating;
   m_updating = true;

   TreeBox& T = GUI->Params_TreeBox;
   T.DisableUpdates();
   T.Clear();
   m_paramEntries.Clear();
   m_paramNodes.clear();
   m_paramCurrent = -1;
   m_paramGraphNode = shown;

   TreeBox::Node* current = nullptr;
   GraphNode* n = ParamGraphNode();
   if ( n != nullptr )
   {
      const RGBA readOnlyColor = RGBAColor( 128, 128, 128 );
      auto addEntry = [&]( TreeBox::Node* node, const ParamEntry& e )
      {
         m_paramEntries.Add( e );
         m_paramNodes.push_back( node );
         if ( keepCurrent && e.param == keep.param && e.column == keep.column && e.row == keep.row && e.isTable == keep.isTable )
            current = node;
      };

      try
      {
         const ProcessInstance& inst = *n->instance;
         pcl::Process P = inst.ParentProcess();
         for ( const ProcessParameter& p : P.Parameters() )
         {
            TreeBox::Node* node = new TreeBox::Node( T );
            node->SetText( 0, String( p.Id() ) );
            String description = p.Description();
            if ( !description.IsEmpty() )
               node->SetToolTip( 0, description );

            // One failing parameter must not hide the ones after it: show
            // its error in place and go on.
            try
            {
               if ( p.IsTable() )
               {
                  size_type rows = inst.TableRowCount( p );
                  node->SetText( 1, String().Format( "(table, %u row%s)", unsigned( rows ), (rows == 1) ? "" : "s" ) );
                  ParamEntry te;
                  te.param = p.Id();
                  te.isTable = true;
                  addEntry( node, te );

                  ProcessParameter::parameter_list columns = p.TableColumns();
                  size_type shownRows = Min( rows, MaxTableRowsShown );
                  for ( size_type r = 0; r < shownRows; ++r )
                     for ( const ProcessParameter& c : columns )
                     {
                        TreeBox::Node* cell = new TreeBox::Node( *node, -1 );
                        cell->SetText( 0, String().Format( "[%u] ", unsigned( r ) ) + String( c.Id() ) );
                        cell->SetText( 1, ParamValueText( inst, c, r ) );
                        if ( c.IsReadOnly() )
                        {
                           cell->SetTextColor( 0, readOnlyColor );
                           cell->SetTextColor( 1, readOnlyColor );
                        }
                        ParamEntry ce;
                        ce.param = p.Id();
                        ce.column = c.Id();
                        ce.row = int( r );
                        addEntry( cell, ce );
                     }
                  if ( rows > shownRows )
                  {
                     TreeBox::Node* more = new TreeBox::Node( *node, -1 );
                     more->SetText( 0, String().Format( "(%u more rows)", unsigned( rows - shownRows ) ) );
                     addEntry( more, te );
                  }
                  node->Expand( m_expandedTables.Contains( p.Id() ) );
               }
               else
               {
                  node->SetText( 1, ParamValueText( inst, p, ScalarParameterRow ) );
                  if ( p.IsReadOnly() )
                  {
                     node->SetTextColor( 0, readOnlyColor );
                     node->SetTextColor( 1, readOnlyColor );
                  }
                  ParamEntry se;
                  se.param = p.Id();
                  addEntry( node, se );
               }
            }
            catch ( Exception& x )
            {
               node->SetText( 1, "(cannot read: " + x.Message() + ")" );
               node->SetTextColor( 1, readOnlyColor );
            }
         }
      }
      catch ( Exception& x )
      {
         ShowStatus( "Cannot read the parameters: " + x.Message() );
      }
   }

   T.AdjustColumnWidthToContents( 0 );
   if ( current != nullptr )
   {
      T.SetCurrentNode( current );
      for ( size_type i = 0; i < m_paramNodes.size(); ++i )
         if ( m_paramNodes[i] == current )
            m_paramCurrent = int( i );
   }
   T.EnableUpdates();

   m_updating = wasUpdating;
   UpdateParamEditor();
}

void ProcessGraphInterface::UpdateParamEditor()
{
   if ( GUI == nullptr )
      return;

   bool wasUpdating = m_updating;
   m_updating = true;

   GUI->ParamSlider_Control.Hide();
   GUI->ParamNumber_Edit.Hide();
   GUI->ParamBool_CheckBox.Hide();
   GUI->ParamEnum_ComboBox.Hide();
   GUI->ParamText_Edit.Hide();
   GUI->ParamInfo_Label.Hide();
   GUI->ParamReset_PushButton.Hide();
   GUI->AddRow_PushButton.Hide();
   GUI->RemoveRow_PushButton.Hide();
   GUI->ParamName_Label.SetText( "Select a parameter" );
   GUI->ParamName_Label.SetToolTip( String() );

   GraphNode* n = ParamGraphNode();
   const ParamEntry* e = CurrentParamEntry();
   if ( n != nullptr && e != nullptr )
   {
      try
      {
         const ProcessInstance& inst = *n->instance;
         pcl::Process P = inst.ParentProcess();

         // Table row controls: on the table header and on its cells.
         ProcessParameter table( P, e->param );
         if ( table.IsTable() )
         {
            size_type minRows = 0, maxRows = 0;
            table.GetLengthLimits( minRows, maxRows );
            size_type rows = inst.TableRowCount( table );
            if ( !table.IsReadOnly() && minRows != maxRows )
            {
               GUI->AddRow_PushButton.Show();
               GUI->AddRow_PushButton.Enable( rows < maxRows );
               GUI->RemoveRow_PushButton.Show();
               GUI->RemoveRow_PushButton.Enable( rows > minRows && rows > 0 );
               GUI->AddRow_PushButton.SetToolTip( (e->row >= 0) ? "<p>Insert a row before this row.</p>"
                                                                 : "<p>Append a row with default values.</p>" );
               GUI->RemoveRow_PushButton.SetToolTip( (e->row >= 0) ? "<p>Remove this row.</p>"
                                                                    : "<p>Remove the last row.</p>" );
            }
         }

         if ( e->isTable )
         {
            GUI->ParamName_Label.SetText( String( e->param ) );
         }
         else
         {
            ProcessParameter p = EntryParameter( P, e->param, e->column );
            size_type row = (e->row >= 0) ? size_type( e->row ) : ScalarParameterRow;
            GUI->ParamName_Label.SetText( (e->row >= 0) ? String( e->param ) + String().Format( "[%d].", e->row ) + String( e->column )
                                                        : String( e->param ) );
            GUI->ParamName_Label.SetToolTip( p.Description() );

            if ( p.IsReadOnly() || p.IsBlock() )
            {
               GUI->ParamInfo_Label.SetText( ParamValueText( inst, p, row ) + (p.IsReadOnly() ? "  (read-only)" : "  (binary, not editable)") );
               GUI->ParamInfo_Label.Show();
            }
            else
            {
               Variant v = inst.ParameterValue( p, row );
               ProcessParameter::enumeration_element_list elements;
               if ( p.IsBoolean() )
               {
                  GUI->ParamBool_CheckBox.SetChecked( v.ToBool() );
                  GUI->ParamBool_CheckBox.Show();
               }
               else if ( p.IsEnumeration() && !ReadEnumeration( p, elements ) )
               {
                  // Element names not available: edit the value as an integer.
                  NumericEdit& edit = GUI->ParamNumber_Edit;
                  edit.SetReal( false );
                  edit.SetPrecision( 0 );
                  edit.SetRange( 0, 1000 );
                  edit.SetValue( v.ToInt() );
                  edit.Show();
                  GUI->ParamInfo_Label.SetText( "The process does not name the values of this option: enter its number." );
                  GUI->ParamInfo_Label.Show();
               }
               else if ( p.IsEnumeration() )
               {
                  GUI->ParamEnum_ComboBox.Clear();
                  m_enumValues.Clear();
                  int x = v.ToInt(), currentItem = -1;
                  for ( const ProcessParameter::EnumerationElement& el : elements )
                  {
                     if ( el.value == x )
                        currentItem = int( m_enumValues.Length() );
                     GUI->ParamEnum_ComboBox.AddItem( String( el.id ) );
                     m_enumValues.Add( el.value );
                  }
                  if ( currentItem >= 0 )
                     GUI->ParamEnum_ComboBox.SetCurrentItem( currentItem );
                  GUI->ParamEnum_ComboBox.Show();
               }
               else if ( p.IsNumeric() )
               {
                  double lo, hi;
                  int prec = p.IsReal() ? ((p.Precision() >= 0) ? Min( p.Precision(), 15 ) : 8) : 0;
                  NumericEdit* edit;
                  if ( SliderRange( p, lo, hi ) )
                  {
                     NumericControl& c = GUI->ParamSlider_Control;
                     double steps = p.IsReal() ? 1000.0 : Min( hi - lo, 1000.0 );
                     c.slider.SetRange( 0, Max( 1, int( steps ) ) );
                     edit = &c;
                  }
                  else
                  {
                     p.GetNumericRange( lo, hi );
                     edit = &GUI->ParamNumber_Edit;
                  }
                  edit->SetReal( p.IsReal() );
                  edit->SetPrecision( prec );
                  edit->SetRange( lo, hi );
                  edit->SetValue( v.ToDouble() );
                  edit->Show();
               }
               else // string
               {
                  GUI->ParamText_Edit.SetText( v.ToString() );
                  GUI->ParamText_Edit.Show();
               }

               if ( e->row < 0 )
                  GUI->ParamReset_PushButton.Show();
            }
         }
      }
      catch ( Exception& x )
      {
         GUI->ParamInfo_Label.SetText( x.Message() );
         GUI->ParamInfo_Label.Show();
      }
   }

   m_updating = wasUpdating;
}

// Writes the edited value of the current parameter into the node's instance.
void ProcessGraphInterface::ApplyParamValue( const Variant& value )
{
   GraphNode* n = ParamGraphNode();
   const ParamEntry* e = CurrentParamEntry();
   if ( n == nullptr || e == nullptr || e->isTable )
      return;
   try
   {
      ProcessParameter p = EntryParameter( n->instance->ParentProcess(), e->param, e->column );
      size_type row = (e->row >= 0) ? size_type( e->row ) : ScalarParameterRow;
      if ( p.IsReadOnly() )
         return;
      // Edits also complete on focus loss: ignore non-changes.
      Variant old = n->instance->ParameterValue( p, row );
      if ( old.IsValid() )
         if ( p.IsString() ? old.ToString() == value.ToString() : old.ToDouble() == value.ToDouble() )
            return;
      if ( !n->instance->SetParameterValue( value, p, row ) )
      {
         ShowStatus( String( p.Id() ) + ": the process rejected this value." );
         UpdateParamEditor(); // show the value actually stored
         return;
      }
      m_paramNodes[m_paramCurrent]->SetText( 1, ParamValueText( *n->instance, p, row ) );
      ParamsChanged( *n );
   }
   catch ( Exception& x )
   {
      ShowStatus( x.Message() );
      UpdateParamEditor();
   }
}

// A node's parameters were edited in the inspector.
void ProcessGraphInterface::ParamsChanged( GraphNode& n )
{
   // An evaluation (which pumps GUI events) may be running: it uses a clone of
   // the instance, so editing it is safe, but the node must be marked dirty
   // again once the evaluation is over.
   if ( m_busy )
      m_dirtyAfterBusy.push_back( n.id );
   else
      m_graph.MarkDirty( n.id );
   SyncInstance();
   GUI->Canvas.Update();
   ScheduleRecompute();
}

void ProcessGraphInterface::ChangeTableRows( bool insert )
{
   GraphNode* n = ParamGraphNode();
   const ParamEntry* e = CurrentParamEntry();
   if ( n == nullptr || e == nullptr )
      return;
   try
   {
      ProcessParameter table( n->instance->ParentProcess(), e->param );
      if ( !table.IsTable() )
         return;
      size_type rows = n->instance->TableRowCount( table );
      bool ok;
      if ( insert )
         ok = ProcessGraph::InsertTableRow( *n->instance, table, (e->row >= 0) ? size_type( e->row ) : rows );
      else
         ok = rows > 0 && ProcessGraph::RemoveTableRow( *n->instance, table, (e->row >= 0) ? size_type( e->row ) : rows-1 );
      if ( !ok )
      {
         ShowStatus( String( table.Id() ) + ": the table row count cannot be changed." );
         return;
      }
      if ( !m_expandedTables.Contains( table.Id() ) )
         m_expandedTables << table.Id();
      m_paramGraphNode = -2; // rebuild, keeping the current entry
      RebuildParamTree();
      ParamsChanged( *n );
   }
   catch ( Exception& x )
   {
      ShowStatus( x.Message() );
   }
}

// ----------------------------------------------------------------------------
// Controls
// ----------------------------------------------------------------------------

void ProcessGraphInterface::RebuildLists()
{
   m_processIds.Clear();
   for ( const pcl::Process& P : pcl::Process::AllProcesses() )
      if ( P.CanProcessViews() && P.Id() != "ProcessGraph" )
         m_processIds.Add( P.Id() );
   m_processIds.Sort();

   GUI->AddProcess_ComboBox.Clear();
   for ( const IsoString& id : m_processIds )
      GUI->AddProcess_ComboBox.AddItem( String( id ) );

   m_iconIds.Clear();
   for ( const IsoString& id : WorkspaceIcons() )
      m_iconIds.Add( id );

   GUI->AddIcon_ComboBox.Clear();
   GUI->LinkIcon_ComboBox.Clear();
   for ( const IsoString& id : m_iconIds )
   {
      GUI->AddIcon_ComboBox.AddItem( String( id ) );
      GUI->LinkIcon_ComboBox.AddItem( String( id ) );
   }

   GUI->SourceView_ViewList.GetAll();
}

void ProcessGraphInterface::UpdateControls()
{
   if ( GUI == nullptr )
      return;
   m_updating = true;
   GUI->Canvas.SetGraph( &m_graph );
   int s = m_graph.PreviewScale();
   GUI->Scale_ComboBox.SetCurrentItem( (s >= 8) ? 3 : (s >= 4) ? 2 : (s >= 2) ? 1 : 0 );
   m_updating = false;
   UpdateInspector();
}

void ProcessGraphInterface::UpdateInspector()
{
   if ( GUI == nullptr )
      return;
   m_updating = true;

   GraphNode* n = SelectedNode();

   GUI->LabelRow.SetVisible( n != nullptr );
   GUI->SourceRow.SetVisible( n != nullptr && n->kind == NodeKind::Source );
   GUI->OutputRow.SetVisible( n != nullptr && n->kind == NodeKind::Output );
   GUI->ProcessRow.SetVisible( n != nullptr && n->kind == NodeKind::Process );
   GUI->Empty_Label.SetVisible( n == nullptr );

   if ( n != nullptr )
   {
      GUI->Inspector_GroupBox.SetTitle( n->Title() );
      GUI->Label_Edit.SetText( n->label );

      switch ( n->kind )
      {
      case NodeKind::Source:
         GUI->SourceView_ViewList.GetAll();
         {
            View v = View::ViewById( n->viewId );
            if ( !v.IsNull() )
               GUI->SourceView_ViewList.SelectView( v );
         }
         GUI->IsTarget_CheckBox.SetChecked( n->isTarget );
         break;

      case NodeKind::Output:
         GUI->OutputId_Edit.SetText( String( n->viewId ) );
         break;

      case NodeKind::Process:
         GUI->Aux_SpinBox.SetValue( n->auxInputs );
         GUI->LinkIcon_CheckBox.SetChecked( n->linkIcon );
         {
            auto i = std::find( m_iconIds.begin(), m_iconIds.end(), n->iconId );
            if ( i != m_iconIds.end() )
               GUI->LinkIcon_ComboBox.SetCurrentItem( int( i - m_iconIds.begin() ) );
         }
         GUI->LinkIcon_ComboBox.Enable( !m_iconIds.IsEmpty() );
         break;
      }
   }
   else
      GUI->Inspector_GroupBox.SetTitle( "Node" );

   m_updating = false;

   int shown = (n != nullptr && n->kind == NodeKind::Process) ? n->id : -1;
   if ( shown != m_paramGraphNode )
      RebuildParamTree();
}

// ----------------------------------------------------------------------------
// Event handlers
// ----------------------------------------------------------------------------

void ProcessGraphInterface::e_Click( Button& sender, bool checked )
{
   if ( m_updating || m_busy ) // busy: see IsBusy()
      return;

   GraphNode* n = SelectedNode();

   if ( sender == GUI->AddProcess_PushButton )
   {
      int i = GUI->AddProcess_ComboBox.CurrentItem();
      if ( i >= 0 && i < int( m_processIds.Length() ) )
         try
         {
            AddProcessNode( ProcessInstance( pcl::Process( m_processIds[i] ) ) );
         }
         catch ( Exception& x )
         {
            ShowStatus( x.Message() );
         }
   }
   else if ( sender == GUI->AddIcon_PushButton )
   {
      int i = GUI->AddIcon_ComboBox.CurrentItem();
      if ( i >= 0 && i < int( m_iconIds.Length() ) )
      {
         ProcessInstance inst = ProcessInstance::FromIcon( m_iconIds[i] );
         if ( inst.IsNull() )
            ShowStatus( "Process icon not found: " + String( m_iconIds[i] ) );
         else
            AddProcessNode( inst, m_iconIds[i] );
      }
   }
   else if ( sender == GUI->Refresh_PushButton )
   {
      RebuildLists();
      UpdateInspector();
   }
   else if ( sender == GUI->AddSource_PushButton )
   {
      IsoString viewId;
      ImageWindow w = ImageWindow::ActiveWindow();
      if ( !w.IsNull() )
         viewId = w.CurrentView().FullId();
      int id = m_graph.AddSourceNode( viewId, DPoint( 0, 0 ) );
      PlaceAndWire( id, false );
   }
   else if ( sender == GUI->AddOutput_PushButton )
   {
      int id = m_graph.AddOutputNode( IsoString(), DPoint( 0, 0 ) );
      PlaceAndWire( id, true );
   }
   else if ( sender == GUI->Delete_PushButton )
   {
      DeleteSelected();
   }
   else if ( sender == GUI->IsTarget_CheckBox )
   {
      if ( n != nullptr && n->kind == NodeKind::Source )
      {
         // Exactly one target at a time.
         if ( checked )
            for ( const auto& o : m_graph.Nodes() )
               if ( o->kind == NodeKind::Source )
                  o->isTarget = false;
         n->isTarget = checked;
         LayoutEdited();
         GUI->Canvas.Update();
      }
   }
   else if ( sender == GUI->Publish_PushButton )
   {
      if ( n != nullptr )
         NodeActivated( n->id );
   }
   else if ( sender == GUI->OpenNative_PushButton )
   {
      if ( n != nullptr && n->kind == NodeKind::Process )
         OpenNativeInterface( *n );
   }
   else if ( sender == GUI->LinkIcon_CheckBox )
   {
      if ( n != nullptr && n->kind == NodeKind::Process )
      {
         int i = GUI->LinkIcon_ComboBox.CurrentItem();
         n->linkIcon = checked && i >= 0 && i < int( m_iconIds.Length() );
         if ( n->linkIcon )
            n->iconId = m_iconIds[i];
         n->lastIconSource.Clear(); // force sync on next poll
         LayoutEdited();
         GUI->Canvas.Update();
      }
   }
   else if ( sender == GUI->Live_CheckBox )
   {
      if ( checked )
         ScheduleRecompute();
   }
   else if ( sender == GUI->Run_PushButton )
   {
      Recompute();
   }
   else if ( sender == GUI->RecomputeAll_PushButton )
   {
      m_graph.MarkAllDirty();
      Recompute();
   }
   else if ( sender == GUI->Release_PushButton )
   {
      m_graph.ReleaseCaches();
      GUI->Canvas.Update();
      ShowStatus( "Working images released." );
   }
}

void ProcessGraphInterface::e_ItemSelected( ComboBox& sender, int itemIndex )
{
   if ( m_updating || m_busy ) // busy: see IsBusy()
      return;

   if ( sender == GUI->Scale_ComboBox )
   {
      m_graph.SetPreviewScale( 1 << itemIndex );
      SyncInstance();
      GUI->Canvas.Update();
      ScheduleRecompute();
   }
   else if ( sender == GUI->LinkIcon_ComboBox )
   {
      GraphNode* n = SelectedNode();
      if ( n != nullptr && n->kind == NodeKind::Process && itemIndex >= 0 && itemIndex < int( m_iconIds.Length() ) )
      {
         n->iconId = m_iconIds[itemIndex];
         n->lastIconSource.Clear();
         LayoutEdited();
         GUI->Canvas.Update();
      }
   }
}

void ProcessGraphInterface::e_EditCompleted( Edit& sender )
{
   if ( m_updating || m_busy ) // busy: see IsBusy()
      return;

   GraphNode* n = SelectedNode();
   if ( n == nullptr )
      return;

   if ( sender == GUI->Label_Edit )
   {
      n->label = sender.Text().Trimmed();
      GUI->Inspector_GroupBox.SetTitle( n->Title() );
      LayoutEdited();
      GUI->Canvas.Update();
   }
   else if ( sender == GUI->OutputId_Edit )
   {
      IsoString id = sender.Text().Trimmed().ToUTF8();
      if ( !id.IsValidIdentifier() )
      {
         ShowStatus( "Invalid image identifier." );
         sender.SetText( String( n->viewId ) );
         return;
      }
      n->viewId = id;
      m_graph.MarkDirty( n->id );
      GraphEdited();
   }
}

void ProcessGraphInterface::e_SpinValueUpdated( SpinBox& sender, int value )
{
   if ( m_updating || m_busy ) // busy: see IsBusy()
      return;
   if ( sender == GUI->Aux_SpinBox )
   {
      GraphNode* n = SelectedNode();
      if ( n != nullptr && n->kind == NodeKind::Process )
      {
         m_graph.SetAuxInputs( n->id, value );
         GraphEdited();
      }
   }
}

void ProcessGraphInterface::e_ViewSelected( ViewList& sender, View& view )
{
   if ( m_updating || m_busy ) // busy: see IsBusy()
      return;
   GraphNode* n = SelectedNode();
   if ( n != nullptr && n->kind == NodeKind::Source && !view.IsNull() )
   {
      n->viewId = view.FullId();
      m_graph.MarkDirty( n->id );
      GraphEdited();
   }
}

void ProcessGraphInterface::e_Timer( Timer& sender )
{
   if ( sender == GUI->RecomputeTimer )
      Recompute();
   else if ( sender == GUI->IconTimer )
      PollIcons();
}

// Parameter editor handlers. Unlike the graph-structure handlers these also
// work during an evaluation: see ParamsChanged().

void ProcessGraphInterface::e_ParamCurrentNode( TreeBox& sender, TreeBox::Node& current, TreeBox::Node& /*oldCurrent*/ )
{
   if ( m_updating )
      return;
   m_paramCurrent = -1;
   for ( size_type i = 0; i < m_paramNodes.size(); ++i )
      if ( m_paramNodes[i] == &current )
         m_paramCurrent = int( i );
   UpdateParamEditor();
}

void ProcessGraphInterface::e_ParamNodeExpanded( TreeBox& sender, TreeBox::Node& node )
{
   if ( m_updating )
      return;
   for ( size_type i = 0; i < m_paramNodes.size(); ++i )
      if ( m_paramNodes[i] == &node && m_paramEntries[i].isTable )
      {
         const IsoString& id = m_paramEntries[i].param;
         if ( node.IsExpanded() )
         {
            if ( !m_expandedTables.Contains( id ) )
               m_expandedTables << id;
         }
         else
            m_expandedTables.Remove( id );
         break;
      }
}

void ProcessGraphInterface::e_ParamValueUpdated( NumericEdit& sender, double value )
{
   if ( m_updating )
      return;
   const ParamEntry* e = CurrentParamEntry();
   GraphNode* n = ParamGraphNode();
   if ( e == nullptr || n == nullptr || e->isTable )
      return;
   try
   {
      ProcessParameter p = EntryParameter( n->instance->ParentProcess(), e->param, e->column );
      if ( p.IsReal() )
         ApplyParamValue( Variant( value ) );
      else if ( p.IsEnumeration() )
         ApplyParamValue( Variant( int( Round( value ) ) ) );
      else
         ApplyParamValue( Variant( int64( Round( value ) ) ) );
   }
   catch ( Exception& x )
   {
      ShowStatus( x.Message() );
   }
}

void ProcessGraphInterface::e_ParamClick( Button& sender, bool checked )
{
   if ( m_updating )
      return;
   if ( sender == GUI->ParamBool_CheckBox )
      ApplyParamValue( Variant( checked ) );
   else if ( sender == GUI->AddRow_PushButton )
      ChangeTableRows( true );
   else if ( sender == GUI->RemoveRow_PushButton )
      ChangeTableRows( false );
   else if ( sender == GUI->ParamReset_PushButton )
   {
      GraphNode* n = ParamGraphNode();
      const ParamEntry* e = CurrentParamEntry();
      if ( n != nullptr && e != nullptr && !e->isTable && e->row < 0 )
         try
         {
            Variant v = ProcessParameter( n->instance->ParentProcess(), e->param ).DefaultValue();
            if ( v.IsValid() )
            {
               ApplyParamValue( v );
               UpdateParamEditor();
            }
         }
         catch ( Exception& x )
         {
            ShowStatus( x.Message() );
         }
   }
}

void ProcessGraphInterface::e_ParamItemSelected( ComboBox& sender, int itemIndex )
{
   if ( m_updating )
      return;
   if ( itemIndex >= 0 && itemIndex < int( m_enumValues.Length() ) )
      ApplyParamValue( Variant( m_enumValues[itemIndex] ) );
}

void ProcessGraphInterface::e_ParamEditCompleted( Edit& sender )
{
   if ( m_updating )
      return;
   ApplyParamValue( Variant( sender.Text() ) );
}

// ----------------------------------------------------------------------------
// GUI construction
// ----------------------------------------------------------------------------

ProcessGraphInterface::GUIData::GUIData( ProcessGraphInterface& w )
   : Canvas( w )
{
   pcl::Font fnt = w.Font();
   int labelWidth = fnt.Width( String( "Window id:" ) + 'M' );

   // Toolbar ------------------------------------------------------------------

   AddProcess_ComboBox.SetToolTip( "<p>Installed processes that can run on images.</p>" );
   AddProcess_PushButton.SetText( "Add Process" );
   AddProcess_PushButton.SetToolTip( "<p>Add a node for the selected process. If a node is selected, "
      "the new node is inserted after it.</p>" );
   AddProcess_PushButton.OnClick( (Button::click_event_handler)&ProcessGraphInterface::e_Click, w );

   AddIcon_ComboBox.SetToolTip( "<p>Process icons in the workspace.</p>" );
   AddIcon_PushButton.SetText( "Add Icon" );
   AddIcon_PushButton.SetToolTip( "<p>Add a node initialized from the selected process icon.</p>" );
   AddIcon_PushButton.OnClick( (Button::click_event_handler)&ProcessGraphInterface::e_Click, w );

   Refresh_PushButton.SetText( "Refresh" );
   Refresh_PushButton.SetToolTip( "<p>Reload the lists of processes, icons and views.</p>" );
   Refresh_PushButton.OnClick( (Button::click_event_handler)&ProcessGraphInterface::e_Click, w );

   AddSource_PushButton.SetText( "+ Source" );
   AddSource_PushButton.SetToolTip( "<p>Add a Source node bound to the active view. "
      "You can also drag an image's view selector onto the canvas.</p>" );
   AddSource_PushButton.OnClick( (Button::click_event_handler)&ProcessGraphInterface::e_Click, w );

   AddOutput_PushButton.SetText( "+ Output" );
   AddOutput_PushButton.SetToolTip( "<p>Add an Output node; it publishes its input to a named image window.</p>" );
   AddOutput_PushButton.OnClick( (Button::click_event_handler)&ProcessGraphInterface::e_Click, w );

   Delete_PushButton.SetText( "Delete" );
   Delete_PushButton.OnClick( (Button::click_event_handler)&ProcessGraphInterface::e_Click, w );

   Toolbar_Sizer.SetSpacing( 4 );
   Toolbar_Sizer.Add( AddProcess_ComboBox, 100 );
   Toolbar_Sizer.Add( AddProcess_PushButton );
   Toolbar_Sizer.AddSpacing( 8 );
   Toolbar_Sizer.Add( AddIcon_ComboBox, 50 );
   Toolbar_Sizer.Add( AddIcon_PushButton );
   Toolbar_Sizer.Add( Refresh_PushButton );
   Toolbar_Sizer.AddSpacing( 8 );
   Toolbar_Sizer.Add( AddSource_PushButton );
   Toolbar_Sizer.Add( AddOutput_PushButton );
   Toolbar_Sizer.Add( Delete_PushButton );

   // Inspector: common --------------------------------------------------------

   Label_Label.SetText( "Label:" );
   Label_Label.SetFixedWidth( labelWidth );
   Label_Label.SetTextAlignment( TextAlign::Right|TextAlign::VertCenter );
   Label_Edit.OnEditCompleted( (Edit::edit_event_handler)&ProcessGraphInterface::e_EditCompleted, w );
   LabelRow_Sizer.SetSpacing( 4 );
   LabelRow_Sizer.Add( Label_Label );
   LabelRow_Sizer.Add( Label_Edit, 100 );
   LabelRow.SetSizer( LabelRow_Sizer );

   // Inspector: source --------------------------------------------------------

   SourceView_Label.SetText( "View:" );
   SourceView_Label.SetFixedWidth( labelWidth );
   SourceView_Label.SetTextAlignment( TextAlign::Right|TextAlign::VertCenter );
   SourceView_ViewList.OnViewSelected( (ViewList::view_event_handler)&ProcessGraphInterface::e_ViewSelected, w );
   IsTarget_CheckBox.SetText( "Target" );
   IsTarget_CheckBox.SetToolTip( "<p>When the ProcessGraph instance is applied to a view, this Source "
      "reads that view instead of the one selected here.</p>" );
   IsTarget_CheckBox.OnClick( (Button::click_event_handler)&ProcessGraphInterface::e_Click, w );
   SourceRow_Sizer.SetSpacing( 4 );
   SourceRow_Sizer.Add( SourceView_Label );
   SourceRow_Sizer.Add( SourceView_ViewList, 100 );
   SourceRow_Sizer.Add( IsTarget_CheckBox );
   SourceRow.SetSizer( SourceRow_Sizer );

   // Inspector: output --------------------------------------------------------

   OutputId_Label.SetText( "Window id:" );
   OutputId_Label.SetFixedWidth( labelWidth );
   OutputId_Label.SetTextAlignment( TextAlign::Right|TextAlign::VertCenter );
   OutputId_Edit.OnEditCompleted( (Edit::edit_event_handler)&ProcessGraphInterface::e_EditCompleted, w );
   Publish_PushButton.SetText( "Publish" );
   Publish_PushButton.OnClick( (Button::click_event_handler)&ProcessGraphInterface::e_Click, w );
   OutputRow_Sizer.SetSpacing( 4 );
   OutputRow_Sizer.Add( OutputId_Label );
   OutputRow_Sizer.Add( OutputId_Edit, 100 );
   OutputRow_Sizer.Add( Publish_PushButton );
   OutputRow.SetSizer( OutputRow_Sizer );

   // Inspector: process -------------------------------------------------------

   Aux_Label.SetText( "Aux inputs:" );
   Aux_Label.SetFixedWidth( labelWidth );
   Aux_Label.SetTextAlignment( TextAlign::Right|TextAlign::VertCenter );
   Aux_SpinBox.SetRange( 0, 16 );
   Aux_SpinBox.SetToolTip( "<p>Number of extra $inN inputs. Their image identifiers replace "
      "$in1, $in2, ... in text parameters, e.g. PixelMath expressions.</p>" );
   Aux_SpinBox.OnValueUpdated( (SpinBox::value_event_handler)&ProcessGraphInterface::e_SpinValueUpdated, w );
   OpenNative_PushButton.SetText( "Process Window" );
   OpenNative_PushButton.SetToolTip( "<p>Open the process's own window with this node's parameters "
      "(same as double-clicking the node). Edits made there return through a process icon: see Sync with icon.</p>" );
   OpenNative_PushButton.OnClick( (Button::click_event_handler)&ProcessGraphInterface::e_Click, w );
   Aux_Sizer.SetSpacing( 4 );
   Aux_Sizer.Add( Aux_Label );
   Aux_Sizer.Add( Aux_SpinBox );
   Aux_Sizer.AddStretch();
   Aux_Sizer.Add( OpenNative_PushButton );

   // Parameter editor
   Params_TreeBox.SetNumberOfColumns( 2 );
   Params_TreeBox.SetHeaderText( 0, "Parameter" );
   Params_TreeBox.SetHeaderText( 1, "Value" );
   Params_TreeBox.EnableAlternateRowColor();
   Params_TreeBox.SetScaledMinHeight( 160 );
   Params_TreeBox.OnCurrentNodeUpdated( (TreeBox::node_navigation_event_handler)&ProcessGraphInterface::e_ParamCurrentNode, w );
   Params_TreeBox.OnNodeExpanded( (TreeBox::node_expand_event_handler)&ProcessGraphInterface::e_ParamNodeExpanded, w );
   Params_TreeBox.OnNodeCollapsed( (TreeBox::node_expand_event_handler)&ProcessGraphInterface::e_ParamNodeExpanded, w );

   ParamName_Label.SetMinWidth( labelWidth );
   ParamName_Label.SetTextAlignment( TextAlign::Left|TextAlign::VertCenter );
   ParamSlider_Control.SetScaledMinWidth( 260 );
   ParamSlider_Control.OnValueUpdated( (NumericEdit::value_event_handler)&ProcessGraphInterface::e_ParamValueUpdated, w );
   ParamNumber_Edit.OnValueUpdated( (NumericEdit::value_event_handler)&ProcessGraphInterface::e_ParamValueUpdated, w );
   ParamBool_CheckBox.SetText( "Enabled" );
   ParamBool_CheckBox.OnClick( (Button::click_event_handler)&ProcessGraphInterface::e_ParamClick, w );
   ParamEnum_ComboBox.OnItemSelected( (ComboBox::item_event_handler)&ProcessGraphInterface::e_ParamItemSelected, w );
   ParamText_Edit.SetScaledMinWidth( 200 );
   ParamText_Edit.OnEditCompleted( (Edit::edit_event_handler)&ProcessGraphInterface::e_ParamEditCompleted, w );
   ParamReset_PushButton.SetText( "Default" );
   ParamReset_PushButton.SetToolTip( "<p>Reset this parameter to the process default.</p>" );
   ParamReset_PushButton.OnClick( (Button::click_event_handler)&ProcessGraphInterface::e_ParamClick, w );
   AddRow_PushButton.SetText( "Add Row" );
   AddRow_PushButton.OnClick( (Button::click_event_handler)&ProcessGraphInterface::e_ParamClick, w );
   RemoveRow_PushButton.SetText( "Remove Row" );
   RemoveRow_PushButton.OnClick( (Button::click_event_handler)&ProcessGraphInterface::e_ParamClick, w );

   ParamEdit_Sizer.SetSpacing( 4 );
   ParamEdit_Sizer.Add( ParamName_Label );
   ParamEdit_Sizer.Add( ParamSlider_Control, 100 );
   ParamEdit_Sizer.Add( ParamNumber_Edit );
   ParamEdit_Sizer.Add( ParamBool_CheckBox );
   ParamEdit_Sizer.Add( ParamEnum_ComboBox );
   ParamEdit_Sizer.Add( ParamText_Edit, 100 );
   ParamEdit_Sizer.Add( ParamInfo_Label, 100 );
   ParamEdit_Sizer.AddStretch();
   ParamEdit_Sizer.Add( ParamReset_PushButton );
   ParamEdit_Sizer.Add( AddRow_PushButton );
   ParamEdit_Sizer.Add( RemoveRow_PushButton );

   LinkIcon_CheckBox.SetText( "Sync with icon:" );
   LinkIcon_CheckBox.SetToolTip( "<p>Keep this node's parameters synchronized with a process icon: when the "
      "icon changes (e.g. you drag the process window's New Instance triangle onto it), the node takes its "
      "parameters. Edits made here are kept until the icon changes again.</p>" );
   LinkIcon_CheckBox.OnClick( (Button::click_event_handler)&ProcessGraphInterface::e_Click, w );
   LinkIcon_ComboBox.OnItemSelected( (ComboBox::item_event_handler)&ProcessGraphInterface::e_ItemSelected, w );
   Icon_Sizer.SetSpacing( 4 );
   Icon_Sizer.Add( LinkIcon_CheckBox );
   Icon_Sizer.Add( LinkIcon_ComboBox, 100 );

   ProcessHelp_Label.SetText( "Edit parameters above; the graph updates as you go. Orange sockets are image "
                              "parameters (e.g. LRGB channels): connecting one sets that image. Blue $inN "
                              "sockets replace $in1, $in2, ... in text parameters such as PixelMath "
                              "expressions. Double-click the node to open the process's own window." );
   ProcessHelp_Label.EnableWordWrapping();

   ProcessRow_Sizer.SetSpacing( 4 );
   ProcessRow_Sizer.Add( Params_TreeBox, 100 );
   ProcessRow_Sizer.Add( ParamEdit_Sizer );
   ProcessRow_Sizer.Add( Aux_Sizer );
   ProcessRow_Sizer.Add( Icon_Sizer );
   ProcessRow_Sizer.Add( ProcessHelp_Label );
   ProcessRow.SetSizer( ProcessRow_Sizer );

   Empty_Label.SetText( "Select a node to edit it.\n\n"
                        "Drag from a node's 'result' socket to another node's input to connect.\n"
                        "Drag an image's view selector onto the canvas to add a Source." );
   Empty_Label.EnableWordWrapping();

   Inspector_Sizer.SetMargin( 6 );
   Inspector_Sizer.SetSpacing( 4 );
   Inspector_Sizer.Add( Empty_Label );
   Inspector_Sizer.Add( LabelRow );
   Inspector_Sizer.Add( SourceRow );
   Inspector_Sizer.Add( OutputRow );
   Inspector_Sizer.Add( ProcessRow, 100 );
   Inspector_GroupBox.SetTitle( "Node" );
   Inspector_GroupBox.SetSizer( Inspector_Sizer );
   Inspector_GroupBox.SetScaledMinWidth( 480 );

   // Run panel ----------------------------------------------------------------

   Live_CheckBox.SetText( "Live update" );
   Live_CheckBox.SetChecked();
   Live_CheckBox.SetToolTip( "<p>Recompute the affected part of the graph automatically after every change.</p>" );
   Live_CheckBox.OnClick( (Button::click_event_handler)&ProcessGraphInterface::e_Click, w );

   Scale_Label.SetText( "Proxy:" );
   Scale_ComboBox.AddItem( "1:1 (full)" );
   Scale_ComboBox.AddItem( "1:2" );
   Scale_ComboBox.AddItem( "1:4" );
   Scale_ComboBox.AddItem( "1:8" );
   Scale_ComboBox.SetToolTip( "<p>Downsample sources for faster interactive feedback. Scale-dependent "
      "parameters (structure sizes, wavelet layers, star radii, ...) behave differently on a proxy. "
      "Applying the instance always runs at full resolution.</p>" );
   Scale_ComboBox.OnItemSelected( (ComboBox::item_event_handler)&ProcessGraphInterface::e_ItemSelected, w );
   Scale_Sizer.SetSpacing( 4 );
   Scale_Sizer.Add( Scale_Label );
   Scale_Sizer.Add( Scale_ComboBox, 100 );

   Run_PushButton.SetText( "Update" );
   Run_PushButton.SetToolTip( "<p>Recompute dirty nodes and publish all outputs.</p>" );
   Run_PushButton.OnClick( (Button::click_event_handler)&ProcessGraphInterface::e_Click, w );

   RecomputeAll_PushButton.SetText( "Recompute All" );
   RecomputeAll_PushButton.SetToolTip( "<p>Recompute every node, e.g. after modifying a source image.</p>" );
   RecomputeAll_PushButton.OnClick( (Button::click_event_handler)&ProcessGraphInterface::e_Click, w );

   Release_PushButton.SetText( "Free Memory" );
   Release_PushButton.SetToolTip( "<p>Close all cached intermediate images.</p>" );
   Release_PushButton.OnClick( (Button::click_event_handler)&ProcessGraphInterface::e_Click, w );

   Status_Label.EnableWordWrapping();
   Status_Label.SetScaledMinWidth( 200 );

   Run_Sizer.SetMargin( 6 );
   Run_Sizer.SetSpacing( 6 );
   Run_Sizer.Add( Live_CheckBox );
   Run_Sizer.Add( Scale_Sizer );
   Run_Sizer.Add( Run_PushButton );
   Run_Sizer.Add( RecomputeAll_PushButton );
   Run_Sizer.Add( Release_PushButton );
   Run_Sizer.Add( Status_Label, 100 );
   Run_GroupBox.SetTitle( "Evaluation" );
   Run_GroupBox.SetSizer( Run_Sizer );

   Bottom_Sizer.SetSpacing( 6 );
   Bottom_Sizer.Add( Inspector_GroupBox, 100 );
   Bottom_Sizer.Add( Run_GroupBox );

   // Global -------------------------------------------------------------------

   Global_Sizer.SetMargin( 8 );
   Global_Sizer.SetSpacing( 6 );
   Global_Sizer.Add( Toolbar_Sizer );
   Global_Sizer.Add( Canvas, 100 );
   Global_Sizer.Add( Bottom_Sizer );

   w.SetSizer( Global_Sizer );
   w.EnsureLayoutUpdated();
   w.AdjustToContents();
   w.SetMinSize();

   // Timers -------------------------------------------------------------------

   RecomputeTimer.SetInterval( 0.25 );
   RecomputeTimer.SetSingleShot();
   RecomputeTimer.OnTimer( (Timer::timer_event_handler)&ProcessGraphInterface::e_Timer, w );

   IconTimer.SetInterval( 1.0 );
   IconTimer.SetPeriodic( true );
   IconTimer.OnTimer( (Timer::timer_event_handler)&ProcessGraphInterface::e_Timer, w );
}

} // pcl
