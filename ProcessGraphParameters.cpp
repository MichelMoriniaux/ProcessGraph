// ----------------------------------------------------------------------------
// ProcessGraph - node-based processing pipelines for PixInsight
// ProcessGraphParameters.cpp
// ----------------------------------------------------------------------------

#include "ProcessGraphParameters.h"

namespace pcl
{

PGGraph* ThePGGraphParameter = nullptr;

PGGraph::PGGraph( MetaProcess* P ) : MetaString( P )
{
   ThePGGraphParameter = this;
}

IsoString PGGraph::Id() const
{
   return "graph";
}

} // pcl
