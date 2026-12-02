// ----------------------------------------------------------------------------
// ProcessGraph - node-based processing pipelines for PixInsight
// ProcessGraphModule.cpp
// ----------------------------------------------------------------------------

#define MODULE_VERSION_MAJOR     1
#define MODULE_VERSION_MINOR     0
#define MODULE_VERSION_REVISION  0
#define MODULE_VERSION_BUILD     1
#define MODULE_VERSION_LANGUAGE  eng

#define MODULE_RELEASE_YEAR      2026
#define MODULE_RELEASE_MONTH     12
#define MODULE_RELEASE_DAY       1

#include "ProcessGraphModule.h"
#include "ProcessGraphProcess.h"
#include "ProcessGraphInterface.h"

namespace pcl
{

ProcessGraphModule::ProcessGraphModule()
{
}

const char* ProcessGraphModule::Version() const
{
   return PCL_MODULE_VERSION( MODULE_VERSION_MAJOR,
                              MODULE_VERSION_MINOR,
                              MODULE_VERSION_REVISION,
                              MODULE_VERSION_BUILD,
                              MODULE_VERSION_LANGUAGE );
}

IsoString ProcessGraphModule::Name() const
{
   return "ProcessGraph";
}

String ProcessGraphModule::Description() const
{
   return "Node-based, live-recomputing processing pipelines built from existing PixInsight processes.";
}

String ProcessGraphModule::Company() const
{
   return "N/A";
}

String ProcessGraphModule::Author() const
{
   return "Your name here";
}

String ProcessGraphModule::Copyright() const
{
   return "Copyright (c) 2026, Your name here";
}

String ProcessGraphModule::TradeMarks() const
{
   return "PixInsight";
}

String ProcessGraphModule::OriginalFileName() const
{
#ifdef __PCL_FREEBSD
   return "ProcessGraph-pxm.so";
#endif
#ifdef __PCL_LINUX
   return "ProcessGraph-pxm.so";
#endif
#ifdef __PCL_MACOSX
   return "ProcessGraph-pxm.dylib";
#endif
#ifdef __PCL_WINDOWS
   return "ProcessGraph-pxm.dll";
#endif
}

void ProcessGraphModule::GetReleaseDate( int& year, int& month, int& day ) const
{
   year  = MODULE_RELEASE_YEAR;
   month = MODULE_RELEASE_MONTH;
   day   = MODULE_RELEASE_DAY;
}

} // pcl

// ----------------------------------------------------------------------------

PCL_MODULE_EXPORT int InstallPixInsightModule( int mode )
{
   new pcl::ProcessGraphModule;

   if ( mode == pcl::InstallMode::FullInstall )
   {
      new pcl::ProcessGraphProcess;
      new pcl::ProcessGraphInterface;
   }

   return 0;
}
