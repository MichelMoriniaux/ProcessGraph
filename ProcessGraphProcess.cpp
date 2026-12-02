// ----------------------------------------------------------------------------
// ProcessGraph - node-based processing pipelines for PixInsight
// ProcessGraphProcess.cpp
// ----------------------------------------------------------------------------

#include "ProcessGraphProcess.h"
#include "ProcessGraphInstance.h"
#include "ProcessGraphInterface.h"
#include "ProcessGraphParameters.h"

namespace pcl
{

ProcessGraphProcess* TheProcessGraphProcess = nullptr;

ProcessGraphProcess::ProcessGraphProcess()
{
   TheProcessGraphProcess = this;
   new PGGraph( this );
}

IsoString ProcessGraphProcess::Id() const
{
   return "ProcessGraph";
}

IsoString ProcessGraphProcess::Categories() const
{
   return "ProcessContainer,Development";
}

uint32 ProcessGraphProcess::Version() const
{
   return 0x100;
}

String ProcessGraphProcess::Description() const
{
   return
   "<html>"
   "<p>ProcessGraph lets you build processing pipelines as a node graph, in the spirit of "
   "Blender's shader editor. Each node wraps an installed PixInsight process. Connect node "
   "outputs to inputs; when you change a parameter, the affected node and everything downstream "
   "of it are recomputed automatically.</p>"
   "<p>Apply to a view: the Source node marked as <i>target</i> is bound to the view, and the "
   "result of the single Output node replaces its image. Apply globally: every Output node "
   "writes to its named image window.</p>"
   "</html>";
}

String ProcessGraphProcess::IconImageSVGFile() const
{
   return "@module_icons_dir/ProcessGraph.svg";
}

ProcessInterface* ProcessGraphProcess::DefaultInterface() const
{
   return TheProcessGraphInterface;
}

ProcessImplementation* ProcessGraphProcess::Create() const
{
   return new ProcessGraphInstance( this );
}

ProcessImplementation* ProcessGraphProcess::Clone( const ProcessImplementation& p ) const
{
   const ProcessGraphInstance* instance = dynamic_cast<const ProcessGraphInstance*>( &p );
   return (instance != nullptr) ? new ProcessGraphInstance( *instance ) : nullptr;
}

bool ProcessGraphProcess::CanProcessViews() const
{
   return true;
}

bool ProcessGraphProcess::CanProcessGlobal() const
{
   return true;
}

} // pcl
