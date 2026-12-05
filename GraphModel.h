// ----------------------------------------------------------------------------
// ProcessGraph - node-based processing pipelines for PixInsight
// GraphModel.h
//
// UI-independent graph model + lazy, cached, dirty-tracking evaluator.
// Used both by the interface (live editing) and by ProcessGraphInstance
// (batch execution on a view or globally).
// ----------------------------------------------------------------------------

#ifndef __GraphModel_h
#define __GraphModel_h

#include <pcl/Array.h>
#include <pcl/ImageWindow.h>
#include <pcl/Point.h>
#include <pcl/ProcessInstance.h>
#include <pcl/String.h>
#include <pcl/StringList.h>
#include <pcl/View.h>

#include <memory>
#include <vector>

namespace pcl
{

// ----------------------------------------------------------------------------

enum class NodeKind
{
   Source,  // binds an existing view (no inputs, one output)
   Process, // wraps any PixInsight process (1 primary input + N aux inputs, one output)
   Output   // publishes its input to a named image window (one input)
};

/*
 * Output sockets: Source and Process nodes have socket 0, "result" (for a
 * Process node, the image it was executed on, or the image a global execution
 * created). Process nodes also get one extra output socket (1..K) for every
 * other image window the process creates, e.g. ChannelExtraction R,G,B or a
 * StarNet star image; see GraphNode::outputNames. Output nodes have none.
 *
 * Process node input sockets:
 *
 *    0            primary image: the image the process is executed on.
 *    1..B         image inputs: process parameters that hold an image
 *                 identifier (e.g. LRGBCombination channels R,G,B,L, or a
 *                 referenceViewId). Discovered from the process parameters,
 *                 see ImageInput. Connecting one writes the (hidden) input
 *                 view id into that parameter before execution.
 *    B+1..B+N     auxiliary inputs: their view identifiers are substituted
 *                 for $in1..$inN in string parameters, e.g. a PixelMath
 *                 expression "$T*0.5 + $in1*0.5".
 */

/*
 * A process parameter that holds an image (view) identifier, exposed as a
 * named input socket. Either a scalar string parameter (column empty, row < 0)
 * or one cell of a string table column (one socket per table row).
 */
struct ImageInput
{
   IsoString param;          // parameter id, or table id
   IsoString column;         // table column id; empty for a scalar parameter
   int       row = -1;       // table row; < 0 for a scalar parameter
   IsoString enabledColumn;  // table: boolean column set to "connected", if any
   String    label;          // socket label
};

using image_input_list = Array<ImageInput>;

/*
 * Row index to pass for scalar (non-table) parameters in ProcessInstance
 * ParameterValue() / SetParameterValue(). PCL's default (~0, "not a table
 * cell") is rejected by the PixInsight core ("Invalid table row index"), and
 * every failed call pops up a core error dialog; row 0 works. Verified on
 * PixInsight 2026-11 with LRGBCombination.mL.
 */
constexpr size_type ScalarParameterRow = 0;

struct GraphLink
{
   int fromNode   = -1;
   int toNode     = -1;
   int toSocket   = 0;
   int fromSocket = 0;  // output socket of fromNode
};

struct GraphNode
{
   // Persistent state -------------------------------------------------------
   int         id = -1;
   NodeKind    kind = NodeKind::Process;
   String      label;
   IsoString   processId;      // Process
   std::unique_ptr<ProcessInstance> instance; // Process
   image_input_list imageInputs; // Process: derived from the process, not serialized
   int         auxInputs = 0;  // Process: number of $inN sockets
   IsoString   viewId;         // Source: bound view; Output: output window id
   bool        isTarget = false; // Source: rebound to the target view on ExecuteOn()
   bool        linkIcon = false; // Process: keep parameters synced with a process icon
   IsoString   iconId;
   DPoint      pos = DPoint( 0, 0 ); // logical canvas coordinates
   StringList  outputNames;    // Process: labels of extra output sockets 1..K, learned
                               // from the windows the process created (persisted, so
                               // links survive reloading before the next evaluation)

   // Runtime state ----------------------------------------------------------
   bool        dirty = true;
   bool        visiting = false;
   View        result;          // evaluated image (may be an owned hidden window or a source view)
   ImageWindow owned;           // hidden window owned by this node, if any
   Array<ImageWindow> extraOwned; // extra outputs, parallel to outputNames; null = not produced
   String      error;
   double      seconds = 0;
   String      lastIconSource;

   int NumberOfInputs() const
   {
      switch ( kind )
      {
      case NodeKind::Source:  return 0;
      case NodeKind::Output:  return 1;
      default:
      case NodeKind::Process: return FirstAuxSocket() + auxInputs;
      }
   }

   int FirstAuxSocket() const
   {
      return 1 + int( imageInputs.Length() );
   }

   int NumberOfOutputs() const
   {
      switch ( kind )
      {
      case NodeKind::Source:  return 1;
      case NodeKind::Output:  return 0;
      default:
      case NodeKind::Process: return 1 + int( outputNames.Length() );
      }
   }

   String InputName( int socket ) const;
   String OutputName( int socket ) const;
   String Title() const;
};

// ----------------------------------------------------------------------------

class ProcessGraph
{
public:

   using node_list = std::vector<std::unique_ptr<GraphNode>>;
   using link_list = std::vector<GraphLink>;

   ProcessGraph();
   ~ProcessGraph();

   ProcessGraph( const ProcessGraph& ) = delete;
   ProcessGraph& operator =( const ProcessGraph& ) = delete;

   // Structure ---------------------------------------------------------------

   const node_list& Nodes() const { return m_nodes; }
   const link_list& Links() const { return m_links; }

   GraphNode* Node( int id ) const;
   const GraphLink* LinkInto( int toNode, int socket ) const;

   int AddSourceNode( const IsoString& viewId, const DPoint& pos );
   int AddProcessNode( const ProcessInstance& instance, const DPoint& pos ); // throws on invalid instance
   int AddOutputNode( const IsoString& windowId, const DPoint& pos );
   void RemoveNode( int id );

   // Returns false (and does nothing) if the link would create a cycle.
   bool Connect( int fromNode, int toNode, int toSocket, int fromSocket = 0 );
   void Disconnect( int toNode, int toSocket );

   void SetAuxInputs( int id, int count );
   void SetProcessInstance( int id, const ProcessInstance& instance );

   void Clear();

   // Image-identifier parameters of a process, in socket order. Never throws
   // (returns an empty list if the process cannot be introspected).
   static image_input_list DiscoverImageInputs( const Process& process );

   // Inserts a row (filled with column defaults) before 'row', or removes
   // 'row', from a table parameter of an instance. The core can only
   // reallocate a whole table, so the other rows are copied and written back.
   // Row limits are checked first; returns false if the change is not allowed.
   static bool InsertTableRow( ProcessInstance& instance, const ProcessParameter& table, size_type row );
   static bool RemoveTableRow( ProcessInstance& instance, const ProcessParameter& table, size_type row );

   // Evaluation --------------------------------------------------------------

   void MarkDirty( int id );   // node + everything downstream
   void MarkAllDirty();
   void ReleaseCaches();

   // 1 = full resolution; 2, 4, 8 = integer-downsampled proxy (interactive use)
   int PreviewScale() const { return m_previewScale; }
   void SetPreviewScale( int s );

   // When set, Source nodes flagged isTarget read this view instead of viewId.
   void SetTargetView( const View& v ) { m_target = v; MarkAllDirty(); }

   // Evaluates node id (and, lazily, its upstream). Throws pcl::Error.
   View Evaluate( int id );
   // Same, returning the image of an output socket (0 = result). Throws if
   // the process did not produce that output in this evaluation.
   View Evaluate( int id, int outputSocket );

   // Evaluates an Output node and copies the result into its named window,
   // creating/showing the window if needed. Returns the window.
   ImageWindow Publish( int outputNodeId );

   // Publishes every Output node. Returns the number of failures; messages appended to errors.
   int PublishAll( StringList& errors );

   std::vector<int> OutputNodeIds() const;
   int TargetSourceCount() const;

   // Persistence -------------------------------------------------------------

   String Serialize() const;
   // Throws pcl::Error on malformed input. With restoreParameters = false only
   // the structure is loaded (no process instances are created, no core API
   // calls): cheap and safe for validation callbacks like CanExecuteOn().
   void Deserialize( const String& text, bool restoreParameters = true );

private:

   node_list m_nodes;
   link_list m_links;
   int       m_nextId = 1;
   int       m_previewScale = 1;
   View      m_target;
   unsigned  m_uid;

   GraphNode& NewNode( NodeKind kind, const DPoint& pos );
   bool IsReachable( int from, int to ) const; // is 'to' downstream of 'from'?
   void ReleaseCache( GraphNode& n );
   IsoString CacheId( const GraphNode& n ) const;

   void EvaluateSource( GraphNode& n );
   void EvaluateProcess( GraphNode& n );
   void ExecuteGlobalAndAdopt( GraphNode& n, ProcessInstance& exec );
   static IsoStringList WindowIds();
   void AdoptNewWindows( GraphNode& n, const IsoStringList& before, bool firstIsResult );
   void EvaluateOutput( GraphNode& n );
};

// ----------------------------------------------------------------------------

} // pcl

#endif   // __GraphModel_h
