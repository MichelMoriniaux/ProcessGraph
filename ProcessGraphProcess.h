// ----------------------------------------------------------------------------
// ProcessGraph - node-based processing pipelines for PixInsight
// ProcessGraphProcess.h
// ----------------------------------------------------------------------------

#ifndef __ProcessGraphProcess_h
#define __ProcessGraphProcess_h

#include <pcl/MetaProcess.h>

namespace pcl
{

class ProcessGraphProcess : public MetaProcess
{
public:

   ProcessGraphProcess();

   IsoString Id() const override;
   IsoString Categories() const override;
   uint32 Version() const override;
   String Description() const override;
   String IconImageSVGFile() const override;
   ProcessInterface* DefaultInterface() const override;
   ProcessImplementation* Create() const override;
   ProcessImplementation* Clone( const ProcessImplementation& ) const override;
   bool CanProcessViews() const override;
   bool CanProcessGlobal() const override;
};

extern ProcessGraphProcess* TheProcessGraphProcess;

} // pcl

#endif   // __ProcessGraphProcess_h
