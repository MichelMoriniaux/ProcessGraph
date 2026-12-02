// ----------------------------------------------------------------------------
// ProcessGraph - node-based processing pipelines for PixInsight
// ProcessGraphInstance.cpp
// ----------------------------------------------------------------------------

#include "ProcessGraphInstance.h"
#include "ProcessGraphParameters.h"
#include "GraphModel.h"

#include <pcl/AutoViewLock.h>
#include <pcl/Console.h>
#include <pcl/Exception.h>
#include <pcl/ImageVariant.h>
#include <pcl/View.h>

namespace pcl
{

ProcessGraphInstance::ProcessGraphInstance( const MetaProcess* m )
   : ProcessImplementation( m )
{
}

ProcessGraphInstance::ProcessGraphInstance( const ProcessGraphInstance& x )
   : ProcessImplementation( x )
{
   Assign( x );
}

void ProcessGraphInstance::Assign( const ProcessImplementation& p )
{
   const ProcessGraphInstance* x = dynamic_cast<const ProcessGraphInstance*>( &p );
   if ( x != nullptr )
      p_graph = x->p_graph;
}

// ----------------------------------------------------------------------------

bool ProcessGraphInstance::CanExecuteOn( const View& view, String& whyNot ) const
{
   if ( view.Image().IsComplexSample() )
   {
      whyNot = "ProcessGraph cannot be executed on complex images.";
      return false;
   }

   try
   {
      ProcessGraph g;
      g.Deserialize( p_graph, false/*restoreParameters*/ );
      if ( g.OutputNodeIds().size() != 1 )
      {
         whyNot = "To execute on a view, the graph must have exactly one Output node.";
         return false;
      }
      if ( g.TargetSourceCount() != 1 )
      {
         whyNot = "To execute on a view, exactly one Source node must be marked as target.";
         return false;
      }
   }
   catch ( Exception& x )
   {
      whyNot = x.Message();
      return false;
   }

   whyNot.Clear();
   return true;
}

bool ProcessGraphInstance::ExecuteOn( View& view )
{
   ProcessGraph g;
   g.Deserialize( p_graph );
   g.SetPreviewScale( 1 );   // always full resolution outside the interface
   g.SetTargetView( view );

   std::vector<int> outputs = g.OutputNodeIds();
   if ( outputs.size() != 1 )
      throw Error( "ProcessGraph: the graph must have exactly one Output node." );

   Console().EnableAbort();

   View result = g.Evaluate( outputs[0] );

   // Pass-through graph (Source -> Output): nothing to do.
   if ( result.FullId() == view.FullId() )
      return true;

   ImageVariant src = result.Image();

   AutoViewLock lock( view );
   ImageVariant dst = view.Image();
   dst.CopyImage( src );

   return true;
   // g goes out of scope here: all hidden working windows are closed.
}

// ----------------------------------------------------------------------------

bool ProcessGraphInstance::CanExecuteGlobal( String& whyNot ) const
{
   try
   {
      ProcessGraph g;
      g.Deserialize( p_graph, false/*restoreParameters*/ );
      if ( g.OutputNodeIds().empty() )
      {
         whyNot = "The graph has no Output nodes.";
         return false;
      }
   }
   catch ( Exception& x )
   {
      whyNot = x.Message();
      return false;
   }

   whyNot.Clear();
   return true;
}

bool ProcessGraphInstance::ExecuteGlobal()
{
   ProcessGraph g;
   g.Deserialize( p_graph );
   g.SetPreviewScale( 1 );

   Console().EnableAbort();

   StringList errors;
   int failures = g.PublishAll( errors );
   for ( const String& e : errors )
      Console().CriticalLn( "<end><cbr>*** " + e );

   return failures == 0;
}

// ----------------------------------------------------------------------------

void* ProcessGraphInstance::LockParameter( const MetaParameter* p, size_type /*tableRow*/ )
{
   if ( p == ThePGGraphParameter )
      return p_graph.Begin();
   return nullptr;
}

bool ProcessGraphInstance::AllocateParameter( size_type sizeOrLength, const MetaParameter* p, size_type /*tableRow*/ )
{
   if ( p == ThePGGraphParameter )
   {
      p_graph.Clear();
      if ( sizeOrLength > 0 )
         p_graph.SetLength( sizeOrLength );
      return true;
   }
   return false;
}

size_type ProcessGraphInstance::ParameterLength( const MetaParameter* p, size_type /*tableRow*/ ) const
{
   if ( p == ThePGGraphParameter )
      return p_graph.Length();
   return 0;
}

} // pcl
