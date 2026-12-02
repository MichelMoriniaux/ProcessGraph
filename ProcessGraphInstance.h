// ----------------------------------------------------------------------------
// ProcessGraph - node-based processing pipelines for PixInsight
// ProcessGraphInstance.h
// ----------------------------------------------------------------------------

#ifndef __ProcessGraphInstance_h
#define __ProcessGraphInstance_h

#include <pcl/MetaParameter.h>
#include <pcl/ProcessImplementation.h>

namespace pcl
{

class ProcessGraphInstance : public ProcessImplementation
{
public:

   ProcessGraphInstance( const MetaProcess* );
   ProcessGraphInstance( const ProcessGraphInstance& );

   void Assign( const ProcessImplementation& ) override;

   bool CanExecuteOn( const View&, String& whyNot ) const override;
   bool ExecuteOn( View& ) override;

   bool CanExecuteGlobal( String& whyNot ) const override;
   bool ExecuteGlobal() override;

   void* LockParameter( const MetaParameter*, size_type tableRow ) override;
   bool AllocateParameter( size_type sizeOrLength, const MetaParameter* p, size_type tableRow ) override;
   size_type ParameterLength( const MetaParameter* p, size_type tableRow ) const override;

private:

   String p_graph;

   friend class ProcessGraphInterface;
};

} // pcl

#endif   // __ProcessGraphInstance_h
