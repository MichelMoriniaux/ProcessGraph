// ----------------------------------------------------------------------------
// ProcessGraph - node-based processing pipelines for PixInsight
// ProcessGraphParameters.h
// ----------------------------------------------------------------------------

#ifndef __ProcessGraphParameters_h
#define __ProcessGraphParameters_h

#include <pcl/MetaParameter.h>

namespace pcl
{

PCL_BEGIN_LOCAL

// ----------------------------------------------------------------------------

/*
 * The whole pipeline is stored as a single serialized string parameter. This
 * keeps ProcessGraph instances fully compatible with process icons, projects,
 * ProcessContainer and scripts (the graph travels with the instance).
 */
class PGGraph : public MetaString
{
public:

   PGGraph( MetaProcess* );

   IsoString Id() const override;
};

extern PGGraph* ThePGGraphParameter;

// ----------------------------------------------------------------------------

PCL_END_LOCAL

} // pcl

#endif   // __ProcessGraphParameters_h
