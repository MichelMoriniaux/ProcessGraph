// ----------------------------------------------------------------------------
// ProcessGraph - node-based processing pipelines for PixInsight
// GraphCanvas.h
//
// Custom-painted node editor control (Blender-style):
//  - drag a node header/body to move it
//  - drag from an output socket (right) to an input socket (left) to link;
//    Process nodes have one output per image they produce (result + created)
//  - drag an already-connected input socket to detach/re-route the link
//  - drag on empty space (or middle button) to pan
//  - click a node -> select it (its parameters show in the inspector)
//  - double-click a Process node -> open its process window;
//    double-click an Output node -> publish
//  - Delete/Backspace: remove the selected node
//  - drop an image (drag its view selector tab) onto the canvas -> Source node
// ----------------------------------------------------------------------------

#ifndef __GraphCanvas_h
#define __GraphCanvas_h

#include <pcl/Control.h>
#include <pcl/Point.h>
#include <pcl/Rectangle.h>
#include <pcl/View.h>

namespace pcl
{

class ProcessGraph;
struct GraphNode;
class ProcessGraphInterface;

class GraphCanvas : public Control
{
public:

   GraphCanvas( ProcessGraphInterface& owner );

   void SetGraph( ProcessGraph* graph );
   int Selected() const { return m_selected; }
   void SetSelected( int id );

   // Logical canvas position at the center of the visible area (for new nodes).
   DPoint VisibleCenter() const;

private:

   enum class Drag { None, MoveNode, Pan, Link };

   ProcessGraphInterface& m_owner;
   ProcessGraph*          m_graph = nullptr;
   int                    m_selected = -1;

   Drag   m_drag = Drag::None;
   int    m_dragNode = -1;      // node being moved, or link source node
   int    m_dragSocket = 0;     // link source output socket
   DPoint m_dragStart;          // logical
   DPoint m_dragOrigin;         // node pos / pan at drag start
   DPoint m_mouse;              // current logical mouse position
   bool   m_moved = false;
   DPoint m_pan = DPoint( 20, 20 );

   // Geometry (logical units) -------------------------------------------------
   double S() const;                         // logical -> physical scale
   DPoint ToLogical( const pcl::Point& p ) const;
   DPoint ToScreen( const DPoint& p ) const;
   DRect  NodeRect( const GraphNode& n ) const;
   DPoint InSocket( const GraphNode& n, int socket ) const;
   DPoint OutSocket( const GraphNode& n, int socket ) const;

   int  HitNode( const DPoint& p ) const;
   bool HitOutSocket( const DPoint& p, int& node, int& socket ) const;
   bool HitInSocket( const DPoint& p, int& node, int& socket ) const;

   // Event handlers -----------------------------------------------------------
   void e_Paint( Control& sender, const pcl::Rect& updateRect );
   void e_MousePress( Control& sender, const pcl::Point& pos, int button, unsigned buttons, unsigned modifiers );
   void e_MouseMove( Control& sender, const pcl::Point& pos, unsigned buttons, unsigned modifiers );
   void e_MouseRelease( Control& sender, const pcl::Point& pos, int button, unsigned buttons, unsigned modifiers );
   void e_MouseDoubleClick( Control& sender, const pcl::Point& pos, unsigned buttons, unsigned modifiers );
   void e_KeyPress( Control& sender, int key, unsigned modifiers, bool& wantsKey );
   void e_ViewDrag( Control& sender, const pcl::Point& pos, const View& view, unsigned modifiers, bool& wantsView );
   void e_ViewDrop( Control& sender, const pcl::Point& pos, const View& view, unsigned modifiers );
};

} // pcl

#endif   // __GraphCanvas_h
