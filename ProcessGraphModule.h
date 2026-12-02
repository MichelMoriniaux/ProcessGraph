// ----------------------------------------------------------------------------
// ProcessGraph - node-based processing pipelines for PixInsight
// ProcessGraphModule.h
// ----------------------------------------------------------------------------

#ifndef __ProcessGraphModule_h
#define __ProcessGraphModule_h

#include <pcl/MetaModule.h>

namespace pcl
{

class ProcessGraphModule : public MetaModule
{
public:

   ProcessGraphModule();

   const char* Version() const override;
   IsoString Name() const override;
   String Description() const override;
   String Company() const override;
   String Author() const override;
   String Copyright() const override;
   String TradeMarks() const override;
   String OriginalFileName() const override;
   void GetReleaseDate( int& year, int& month, int& day ) const override;
};

} // pcl

#endif   // __ProcessGraphModule_h
