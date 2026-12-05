// ----------------------------------------------------------------------------
// ProcessGraph - node-based processing pipelines for PixInsight
// ProcessGraphInterface.h
// ----------------------------------------------------------------------------

#ifndef __ProcessGraphInterface_h
#define __ProcessGraphInterface_h

#include <pcl/CheckBox.h>
#include <pcl/ComboBox.h>
#include <pcl/Edit.h>
#include <pcl/GroupBox.h>
#include <pcl/Label.h>
#include <pcl/NumericControl.h>
#include <pcl/ProcessInterface.h>
#include <pcl/PushButton.h>
#include <pcl/Sizer.h>
#include <pcl/SpinBox.h>
#include <pcl/Timer.h>
#include <pcl/TreeBox.h>
#include <pcl/ViewList.h>

#include "GraphCanvas.h"
#include "GraphModel.h"
#include "ProcessGraphInstance.h"

#include <vector>

namespace pcl
{

class ProcessGraphInterface : public ProcessInterface
{
public:

   ProcessGraphInterface();
   virtual ~ProcessGraphInterface();

   IsoString Id() const override;
   MetaProcess* Process() const override;
   String IconImageSVGFile() const override;
   InterfaceFeatures Features() const override;
   void ApplyInstance() const override;
   void ApplyInstanceGlobal() const override;
   void ResetInstance() override;
   bool Launch( const MetaProcess&, const ProcessImplementation*, bool& dynamic, unsigned& flags ) override;
   ProcessImplementation* NewProcess() const override;
   bool ValidateProcess( const ProcessImplementation&, String& whyNot ) const override;
   bool RequiresInstanceValidation() const override;
   bool ImportProcess( const ProcessImplementation& ) override;

   // Callbacks from GraphCanvas ---------------------------------------------
   void GraphEdited();                 // topology/parameters changed -> resync + (live) recompute
   void LayoutEdited();                // node moved -> resync only
   void NodeSelected( int id );
   void NodeActivated( int id );       // double click: Process = native window, Output = publish
   void DeleteSelected();
   void ViewDropped( const View& view, const DPoint& pos );
   void ShowStatus( const String& text );

   // True while the graph is being evaluated. Evaluation pumps GUI events, so
   // every handler that changes the graph must check this first.
   bool IsBusy() const { return m_busy; }

private:

   ProcessGraphInstance m_instance;
   ProcessGraph         m_graph;
   int                  m_selected = -1;
   bool                 m_busy = false;
   bool                 m_updating = false;
   bool                 m_hasPendingImport = false;
   String               m_pendingImport;     // graph imported while busy

   // PCL lists, not std::vector: a moved-from PCL string has null data, and
   // STL algorithms (std::sort, erase, ...) move-assign into moved-from
   // elements, which crashes (write to address 0).
   IsoStringList          m_processIds;   // AddProcess combo items
   IsoStringList          m_iconIds;      // icon combo items

   // Icon auto-link: after a node's process window is opened, the first new
   // icon of that process that appears in the workspace is linked to it.
   int                    m_watchNode = -1;
   IsoStringList          m_watchKnownIcons;

   // Parameter editor: one entry per row of Params_TreeBox, in tree order.
   struct ParamEntry
   {
      IsoString param;           // scalar parameter id, or table id
      IsoString column;          // table cell: column id; empty otherwise
      int       row = -1;        // table cell: row index
      bool      isTable = false; // table header row
   };
   Array<ParamEntry>             m_paramEntries;
   std::vector<TreeBox::Node*>   m_paramNodes;     // parallel to m_paramEntries (owned by the tree)
   int                           m_paramGraphNode = -1; // graph node shown in the tree
   int                           m_paramCurrent = -1;   // index into m_paramEntries
   Array<int>                    m_enumValues;     // Param_ComboBox item -> enumeration value
   IsoStringList                 m_expandedTables;
   std::vector<int>              m_dirtyAfterBusy; // nodes edited during an evaluation

   struct GUIData
   {
      GUIData( ProcessGraphInterface& );

      VerticalSizer     Global_Sizer;

      HorizontalSizer   Toolbar_Sizer;
         ComboBox          AddProcess_ComboBox;
         PushButton        AddProcess_PushButton;
         ComboBox          AddIcon_ComboBox;
         PushButton        AddIcon_PushButton;
         PushButton        Refresh_PushButton;
         PushButton        AddSource_PushButton;
         PushButton        AddOutput_PushButton;
         PushButton        Delete_PushButton;

      GraphCanvas       Canvas;

      HorizontalSizer   Bottom_Sizer;
         GroupBox          Inspector_GroupBox;
         VerticalSizer     Inspector_Sizer;
            Control           LabelRow;
            HorizontalSizer   LabelRow_Sizer;
               Label             Label_Label;
               Edit              Label_Edit;
            Control           SourceRow;
            HorizontalSizer   SourceRow_Sizer;
               Label             SourceView_Label;
               ViewList          SourceView_ViewList;
               CheckBox          IsTarget_CheckBox;
            Control           OutputRow;
            HorizontalSizer   OutputRow_Sizer;
               Label             OutputId_Label;
               Edit              OutputId_Edit;
               PushButton        Publish_PushButton;
            Control           ProcessRow;
            VerticalSizer     ProcessRow_Sizer;
               HorizontalSizer   Aux_Sizer;
                  Label             Aux_Label;
                  SpinBox           Aux_SpinBox;
                  PushButton        OpenNative_PushButton;
               TreeBox           Params_TreeBox;
               HorizontalSizer   ParamEdit_Sizer;
                  Label             ParamName_Label;
                  NumericControl    ParamSlider_Control;
                  NumericEdit       ParamNumber_Edit;
                  CheckBox          ParamBool_CheckBox;
                  ComboBox          ParamEnum_ComboBox;
                  Edit              ParamText_Edit;
                  Label             ParamInfo_Label;
                  PushButton        ParamReset_PushButton;
                  PushButton        AddRow_PushButton;
                  PushButton        RemoveRow_PushButton;
               HorizontalSizer   Icon_Sizer;
                  CheckBox          LinkIcon_CheckBox;
                  ComboBox          LinkIcon_ComboBox;
               Label             ProcessHelp_Label;
            Label             Empty_Label;

         GroupBox          Run_GroupBox;
         VerticalSizer     Run_Sizer;
            CheckBox          Live_CheckBox;
            HorizontalSizer   Scale_Sizer;
               Label             Scale_Label;
               ComboBox          Scale_ComboBox;
            PushButton        Run_PushButton;
            PushButton        RecomputeAll_PushButton;
            PushButton        Release_PushButton;
            Label             Status_Label;

      Timer RecomputeTimer;
      Timer IconTimer;
   };

   GUIData* GUI = nullptr;

   void UpdateControls();
   void RebuildLists();
   void UpdateInspector();
   void SyncInstance();
   void ScheduleRecompute();
   void Recompute();
   void FinishBusy();
   void ImportGraph( const String& graph );
   GraphNode* SelectedNode() const;
   void AddProcessNode( const ProcessInstance& instance, const IsoString& iconId = IsoString() );
   void PlaceAndWire( int newId, bool wireFromSelected );
   void OpenNativeInterface( GraphNode& n );
   void PollIcons();

   // Parameter editor
   void RebuildParamTree();
   void UpdateParamEditor();
   GraphNode* ParamGraphNode() const;          // Process node shown in the tree, or null
   const ParamEntry* CurrentParamEntry() const;
   void ApplyParamValue( const Variant& value );
   void ParamsChanged( GraphNode& n );
   void ChangeTableRows( bool insert );

   // Event handlers
   void e_Click( Button& sender, bool checked );
   void e_ItemSelected( ComboBox& sender, int itemIndex );
   void e_EditCompleted( Edit& sender );
   void e_SpinValueUpdated( SpinBox& sender, int value );
   void e_ViewSelected( ViewList& sender, View& view );
   void e_Timer( Timer& sender );
   void e_ParamCurrentNode( TreeBox& sender, TreeBox::Node& current, TreeBox::Node& oldCurrent );
   void e_ParamNodeExpanded( TreeBox& sender, TreeBox::Node& node );
   void e_ParamValueUpdated( NumericEdit& sender, double value );
   void e_ParamClick( Button& sender, bool checked );
   void e_ParamItemSelected( ComboBox& sender, int itemIndex );
   void e_ParamEditCompleted( Edit& sender );

   friend struct GUIData;
};

extern ProcessGraphInterface* TheProcessGraphInterface;

} // pcl

#endif   // __ProcessGraphInterface_h
