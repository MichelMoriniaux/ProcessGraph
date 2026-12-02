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

void ProcessGraphInterface::NodeClicked( int id )
{
   GraphNode* n = m_graph.Node( id );
   if ( n != nullptr && n->kind == NodeKind::Process )
      OpenNativeInterface( *n );
}

void ProcessGraphInterface::NodeActivated( int id )
{
   GraphNode* n = m_graph.Node( id );
   if ( n == nullptr )
      return;
   if ( n->kind == NodeKind::Output && !m_busy )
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
         if ( l.fromNode == s->id )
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
      SyncInstance();
      GUI->Canvas.Update();
      ScheduleRecompute();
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
      "(same as clicking the node).</p>" );
   OpenNative_PushButton.OnClick( (Button::click_event_handler)&ProcessGraphInterface::e_Click, w );
   Aux_Sizer.SetSpacing( 4 );
   Aux_Sizer.Add( Aux_Label );
   Aux_Sizer.Add( Aux_SpinBox );
   Aux_Sizer.AddStretch();
   Aux_Sizer.Add( OpenNative_PushButton );

   LinkIcon_CheckBox.SetText( "Sync with icon:" );
   LinkIcon_CheckBox.SetToolTip( "<p>Keep this node's parameters synchronized with a process icon. "
      "Edit the process in its native interface, drag its New Instance triangle onto the icon, and the "
      "graph recomputes. This is the way to edit table parameters such as curves.</p>" );
   LinkIcon_CheckBox.OnClick( (Button::click_event_handler)&ProcessGraphInterface::e_Click, w );
   LinkIcon_ComboBox.OnItemSelected( (ComboBox::item_event_handler)&ProcessGraphInterface::e_ItemSelected, w );
   Icon_Sizer.SetSpacing( 4 );
   Icon_Sizer.Add( LinkIcon_CheckBox );
   Icon_Sizer.Add( LinkIcon_ComboBox, 100 );

   ProcessHelp_Label.SetText( "Click the node to open its process window. Edit the parameters there, then "
                              "drag the window's New Instance triangle onto the workspace: the new icon is "
                              "linked to this node and the graph updates. Later edits: drag the triangle "
                              "onto that same icon.\n\n"
                              "Orange sockets are image parameters of the process (e.g. LRGB channels); "
                              "connecting one sets that image. Blue $inN sockets replace $in1, $in2, ... "
                              "in text parameters such as PixelMath expressions." );
   ProcessHelp_Label.EnableWordWrapping();

   ProcessRow_Sizer.SetSpacing( 4 );
   ProcessRow_Sizer.Add( Aux_Sizer );
   ProcessRow_Sizer.Add( Icon_Sizer );
   ProcessRow_Sizer.Add( ProcessHelp_Label );
   ProcessRow_Sizer.AddStretch();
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
