// ----------------------------------------------------------------------------
// ProcessGraph - node-based processing pipelines for PixInsight
// GraphCanvas.cpp
// ----------------------------------------------------------------------------

#include "GraphCanvas.h"
#include "GraphModel.h"
#include "ProcessGraphInterface.h"

#include <pcl/ButtonCodes.h>
#include <pcl/Color.h>
#include <pcl/Font.h>
#include <pcl/KeyCodes.h>
#include <pcl/Graphics.h>

#include <cmath>

namespace pcl
{

// Node layout, in logical pixels.
static const double NODE_W   = 180;
static const double HEADER_H = 22;
static const double SUB_H    = 16;
static const double ROW_H    = 20;
static const double SOCKET_R = 6;
static const double GRID     = 24;

// Palette (Blender-ish dark theme).
static RGBA BgColor()         { return RGBAColor(  38,  38,  42 ); }
static RGBA GridColor()       { return RGBAColor(  50,  50,  56 ); }
static RGBA BodyColor()       { return RGBAColor(  60,  60,  66 ); }
static RGBA BorderColor()     { return RGBAColor(  20,  20,  22 ); }
static RGBA SelectColor()     { return RGBAColor( 255, 170,  40 ); }
static RGBA ErrorColor()      { return RGBAColor( 230,  60,  60 ); }
static RGBA TextColor()       { return RGBAColor( 225, 225, 225 ); }
static RGBA SubTextColor()    { return RGBAColor( 160, 160, 170 ); }
static RGBA LinkColor()       { return RGBAColor( 200, 200, 120 ); }
static RGBA SocketColor()     { return RGBAColor( 199, 199,  41 ); }
static RGBA AuxSocketColor()  { return RGBAColor(  99, 150, 220 ); }
static RGBA ImageInputSocketColor() { return RGBAColor( 230, 140, 60 ); }
static RGBA CreatedSocketColor()    { return RGBAColor( 120, 200, 150 ); }
static RGBA DirtyColor()      { return RGBAColor( 240, 200,  60 ); }
static RGBA CleanColor()      { return RGBAColor(  90, 200, 110 ); }

static RGBA HeaderColor( NodeKind k )
{
   switch ( k )
   {
   case NodeKind::Source: return RGBAColor(  60, 120,  70 );
   case NodeKind::Output: return RGBAColor( 150,  80,  40 );
   default:
   case NodeKind::Process: return RGBAColor(  60,  80, 130 );
   }
}

// ----------------------------------------------------------------------------

GraphCanvas::GraphCanvas( ProcessGraphInterface& owner )
   : Control( owner )
   , m_owner( owner )
{
   SetScaledMinSize( 760, 420 );
   SetFocusStyle( FocusStyle::Click );
   EnableMouseTracking();

   OnPaint( (Control::paint_event_handler)&GraphCanvas::e_Paint, *this );
   OnMousePress( (Control::mouse_button_event_handler)&GraphCanvas::e_MousePress, *this );
   OnMouseMove( (Control::mouse_event_handler)&GraphCanvas::e_MouseMove, *this );
   OnMouseRelease( (Control::mouse_button_event_handler)&GraphCanvas::e_MouseRelease, *this );
   OnMouseDoubleClick( (Control::mouse_event_handler)&GraphCanvas::e_MouseDoubleClick, *this );
   OnKeyPress( (Control::keyboard_event_handler)&GraphCanvas::e_KeyPress, *this );
   OnViewDrag( (Control::view_drag_event_handler)&GraphCanvas::e_ViewDrag, *this );
   OnViewDrop( (Control::view_drop_event_handler)&GraphCanvas::e_ViewDrop, *this );
}

void GraphCanvas::SetGraph( ProcessGraph* graph )
{
   m_graph = graph;
   m_selected = -1;
   m_drag = Drag::None;
   Update();
}

void GraphCanvas::SetSelected( int id )
{
   m_selected = id;
   Update();
}

DPoint GraphCanvas::VisibleCenter() const
{
   return DPoint( Width()/S()/2, Height()/S()/2 ) - m_pan - DPoint( NODE_W/2, HEADER_H );
}

// ----------------------------------------------------------------------------

double GraphCanvas::S() const
{
   return DisplayPixelRatio();
}

DPoint GraphCanvas::ToLogical( const pcl::Point& p ) const
{
   return DPoint( p.x/S(), p.y/S() ) - m_pan;
}

DPoint GraphCanvas::ToScreen( const DPoint& p ) const
{
   return (p + m_pan)*S();
}

DRect GraphCanvas::NodeRect( const GraphNode& n ) const
{
   double h = HEADER_H + SUB_H + Max( 1, Max( n.NumberOfInputs(), n.NumberOfOutputs() ) )*ROW_H + 6;
   return DRect( n.pos.x, n.pos.y, n.pos.x + NODE_W, n.pos.y + h );
}

DPoint GraphCanvas::InSocket( const GraphNode& n, int socket ) const
{
   return DPoint( n.pos.x, n.pos.y + HEADER_H + SUB_H + ROW_H*socket + ROW_H/2 );
}

DPoint GraphCanvas::OutSocket( const GraphNode& n, int socket ) const
{
   return DPoint( n.pos.x + NODE_W, n.pos.y + HEADER_H + SUB_H + ROW_H*socket + ROW_H/2 );
}

int GraphCanvas::HitNode( const DPoint& p ) const
{
   if ( m_graph == nullptr )
      return -1;
   // Topmost = last drawn.
   const auto& nodes = m_graph->Nodes();
   for ( auto i = nodes.rbegin(); i != nodes.rend(); ++i )
      if ( NodeRect( **i ).Includes( p ) )
         return (*i)->id;
   return -1;
}

bool GraphCanvas::HitOutSocket( const DPoint& p, int& node, int& socket ) const
{
   if ( m_graph == nullptr )
      return false;
   for ( const auto& n : m_graph->Nodes() )
      for ( int k = 0; k < n->NumberOfOutputs(); ++k )
         if ( p.DistanceTo( OutSocket( *n, k ) ) <= SOCKET_R + 4 )
         {
            node = n->id;
            socket = k;
            return true;
         }
   return false;
}

bool GraphCanvas::HitInSocket( const DPoint& p, int& node, int& socket ) const
{
   if ( m_graph == nullptr )
      return false;
   for ( const auto& n : m_graph->Nodes() )
      for ( int k = 0; k < n->NumberOfInputs(); ++k )
         if ( p.DistanceTo( InSocket( *n, k ) ) <= SOCKET_R + 4 )
         {
            node = n->id;
            socket = k;
            return true;
         }
   return false;
}

// ----------------------------------------------------------------------------

static void DrawBezier( VectorGraphics& G, const DPoint& a, const DPoint& b )
{
   double dx = Max( 40.0, Abs( b.x - a.x )*0.5 );
   DPoint c1( a.x + dx, a.y ), c2( b.x - dx, b.y );
   const int N = 32;
   DPoint prev = a;
   for ( int i = 1; i <= N; ++i )
   {
      double t = double( i )/N, u = 1 - t;
      DPoint p = a*(u*u*u) + c1*(3*u*u*t) + c2*(3*u*t*t) + b*(t*t*t);
      G.DrawLine( prev, p );
      prev = p;
   }
}

void GraphCanvas::e_Paint( Control& sender, const pcl::Rect& /*updateRect*/ )
{
   VectorGraphics G( sender );
   G.EnableAntialiasing();

   const double s = S();

   // Background + grid.
   G.FillRect( DRect( 0, 0, Width(), Height() ), Brush( BgColor() ) );
   G.SetPen( Pen( GridColor(), 1 ) );
   {
      double step = GRID*s;
      double ox = std::fmod( m_pan.x*s, step ), oy = std::fmod( m_pan.y*s, step );
      for ( double x = ox; x < Width(); x += step )
         G.DrawLine( x, 0, x, Height() );
      for ( double y = oy; y < Height(); y += step )
         G.DrawLine( 0, y, Width(), y );
   }

   if ( m_graph == nullptr )
   {
      G.EndPaint();
      return;
   }

   pcl::Font font = this->Font();
   G.SetFont( font );
   double ascent = font.Ascent();

   // Links.
   G.SetPen( Pen( LinkColor(), float( 2*s ) ) );
   for ( const GraphLink& l : m_graph->Links() )
   {
      const GraphNode* a = m_graph->Node( l.fromNode );
      const GraphNode* b = m_graph->Node( l.toNode );
      if ( a != nullptr && b != nullptr )
         DrawBezier( G, ToScreen( OutSocket( *a, l.fromSocket ) ), ToScreen( InSocket( *b, l.toSocket ) ) );
   }

   // Link being dragged.
   if ( m_drag == Drag::Link )
   {
      const GraphNode* a = m_graph->Node( m_dragNode );
      if ( a != nullptr )
      {
         G.SetPen( Pen( SelectColor(), float( 2*s ) ) );
         DrawBezier( G, ToScreen( OutSocket( *a, m_dragSocket ) ), ToScreen( m_mouse ) );
      }
   }

   // Nodes.
   for ( const auto& np : m_graph->Nodes() )
   {
      const GraphNode& n = *np;
      DRect r = NodeRect( n );
      DPoint p0 = ToScreen( DPoint( r.x0, r.y0 ) );
      DPoint p1 = ToScreen( DPoint( r.x1, r.y1 ) );
      DRect sr( p0.x, p0.y, p1.x, p1.y );

      bool selected = n.id == m_selected;
      bool hasError = !n.error.IsEmpty();

      // Body.
      G.SetPen( Pen( selected ? SelectColor() : (hasError ? ErrorColor() : BorderColor()), float( (selected || hasError) ? 2*s : s ) ) );
      G.SetBrush( Brush( BodyColor() ) );
      G.DrawRect( sr );

      // Header.
      G.FillRect( DRect( sr.x0+1, sr.y0+1, sr.x1-1, sr.y0 + HEADER_H*s ), Brush( HeaderColor( n.kind ) ) );
      G.SetPen( Pen( TextColor() ) );
      G.DrawText( sr.x0 + 8*s, sr.y0 + (HEADER_H*s - font.Height())/2 + ascent, n.Title() );

      // Status dot (clean/dirty) for nodes that produce images.
      G.SetPen( Pen( BorderColor() ) );
      G.SetBrush( Brush( n.dirty ? DirtyColor() : CleanColor() ) );
      G.DrawCircle( sr.x1 - 10*s, sr.y0 + HEADER_H*s/2, 4*s );

      // Subtitle.
      String sub;
      switch ( n.kind )
      {
      case NodeKind::Source:
         sub = String( n.viewId ) + (n.isTarget ? "  [target]" : "");
         break;
      case NodeKind::Output:
         sub = String( char16_type( 0x2192 ) ) + ' ' + String( n.viewId ); // right arrow
         break;
      case NodeKind::Process:
         sub = String( n.processId );
         if ( n.linkIcon )
            sub += String( "  " ) + String( char16_type( 0x21C4 ) ) + ' ' + String( n.iconId ); // left-right arrows
         if ( !n.dirty && n.seconds > 0 )
            sub += String().Format( "  %.2fs", n.seconds );
         break;
      }
      G.SetPen( Pen( hasError ? ErrorColor() : SubTextColor() ) );
      G.DrawText( sr.x0 + 8*s, sr.y0 + HEADER_H*s + ascent + 1*s, hasError ? n.error.Left( 40 ) : sub );

      // Input sockets.
      for ( int k = 0; k < n.NumberOfInputs(); ++k )
      {
         DPoint c = ToScreen( InSocket( n, k ) );
         G.SetPen( Pen( BorderColor(), float( s ) ) );
         G.SetBrush( Brush( (k == 0) ? SocketColor() : ((k < n.FirstAuxSocket()) ? ImageInputSocketColor() : AuxSocketColor()) ) );
         G.DrawCircle( c.x, c.y, SOCKET_R*s );
         String name = n.InputName( k );
         G.SetPen( Pen( TextColor() ) );
         G.DrawText( c.x + (SOCKET_R + 6)*s, c.y - font.Height()/2.0 + ascent, name );
      }

      // Output sockets: result, then images the process created.
      for ( int k = 0; k < n.NumberOfOutputs(); ++k )
      {
         DPoint c = ToScreen( OutSocket( n, k ) );
         bool produced = k == 0 || (k-1 < int( n.extraOwned.Length() ) && !n.extraOwned[k-1].IsNull());
         G.SetPen( Pen( BorderColor(), float( s ) ) );
         G.SetBrush( Brush( (k == 0) ? SocketColor() : CreatedSocketColor() ) );
         G.DrawCircle( c.x, c.y, SOCKET_R*s );
         String name = n.OutputName( k );
         G.SetPen( Pen( (produced || n.dirty) ? TextColor() : SubTextColor() ) );
         G.DrawText( c.x - (SOCKET_R + 6)*s - font.Width( name ), c.y - font.Height()/2.0 + ascent, name );
      }
   }

   G.EndPaint();
}

// ----------------------------------------------------------------------------

void GraphCanvas::e_MousePress( Control& /*sender*/, const pcl::Point& pos, int button, unsigned /*buttons*/, unsigned /*modifiers*/ )
{
   if ( m_graph == nullptr )
      return;
   if ( m_owner.IsBusy() ) // evaluation in progress (it pumps GUI events)
      return;

   Focus();
   DPoint p = ToLogical( pos );
   m_mouse = p;
   m_dragStart = p;
   m_moved = false;

   if ( button == MouseButton::Middle )
   {
      m_drag = Drag::Pan;
      m_dragOrigin = m_pan;
      return;
   }

   if ( button != MouseButton::Left )
      return;

   int node, socket;
   if ( HitOutSocket( p, node, socket ) )
   {
      m_drag = Drag::Link;
      m_dragNode = node;
      m_dragSocket = socket;
   }
   else if ( HitInSocket( p, node, socket ) )
   {
      // Blender behavior: grabbing a connected input picks up the link.
      if ( const GraphLink* l = m_graph->LinkInto( node, socket ) )
      {
         m_drag = Drag::Link;
         m_dragNode = l->fromNode;
         m_dragSocket = l->fromSocket;
         m_graph->Disconnect( node, socket );
         m_owner.GraphEdited();
      }
   }
   else if ( (node = HitNode( p )) >= 0 )
   {
      m_drag = Drag::MoveNode;
      m_dragNode = node;
      m_dragOrigin = m_graph->Node( node )->pos;
      if ( node != m_selected )
      {
         m_selected = node;
         m_owner.NodeSelected( node );
      }
   }
   else
   {
      m_drag = Drag::Pan;
      m_dragOrigin = m_pan;
      if ( m_selected >= 0 )
      {
         m_selected = -1;
         m_owner.NodeSelected( -1 );
      }
   }
   Update();
}

void GraphCanvas::e_MouseMove( Control& /*sender*/, const pcl::Point& pos, unsigned /*buttons*/, unsigned /*modifiers*/ )
{
   if ( m_graph == nullptr )
      return;

   switch ( m_drag )
   {
   case Drag::MoveNode:
      if ( GraphNode* n = m_graph->Node( m_dragNode ) )
      {
         DPoint p = ToLogical( pos );
         n->pos = m_dragOrigin + (p - m_dragStart);
         m_moved = true;
         Update();
      }
      break;
   case Drag::Pan:
      {
         // Pan in screen space (ToLogical depends on m_pan itself).
         DPoint screen( pos.x/S(), pos.y/S() );
         DPoint start = m_dragStart + m_dragOrigin;
         m_pan = m_dragOrigin + (screen - start);
         Update();
      }
      break;
   case Drag::Link:
      m_mouse = ToLogical( pos );
      Update();
      break;
   default:
      break;
   }
}

void GraphCanvas::e_MouseRelease( Control& /*sender*/, const pcl::Point& pos, int /*button*/, unsigned /*buttons*/, unsigned /*modifiers*/ )
{
   if ( m_graph == nullptr )
      return;
   if ( m_owner.IsBusy() ) // evaluation in progress (it pumps GUI events)
   {
      m_drag = Drag::None;
      return;
   }

   Drag drag = m_drag;
   m_drag = Drag::None;

   if ( drag == Drag::Link )
   {
      int node, socket;
      if ( HitInSocket( ToLogical( pos ), node, socket ) )
      {
         if ( m_graph->Connect( m_dragNode, node, socket, m_dragSocket ) )
            m_owner.GraphEdited();
         else
            m_owner.ShowStatus( "Cannot connect: the link would create a cycle or is invalid." );
      }
   }
   else if ( drag == Drag::MoveNode )
   {
      if ( m_moved )
         m_owner.LayoutEdited();
   }

   Update();
}

void GraphCanvas::e_MouseDoubleClick( Control& /*sender*/, const pcl::Point& pos, unsigned /*buttons*/, unsigned /*modifiers*/ )
{
   if ( m_owner.IsBusy() ) // evaluation in progress (it pumps GUI events)
      return;
   int node = HitNode( ToLogical( pos ) );
   if ( node >= 0 )
      m_owner.NodeActivated( node );
}

void GraphCanvas::e_KeyPress( Control& /*sender*/, int key, unsigned /*modifiers*/, bool& wantsKey )
{
   if ( m_owner.IsBusy() ) // evaluation in progress (it pumps GUI events)
      return;
   if ( key == KeyCode::Delete || key == KeyCode::Backspace )
   {
      m_owner.DeleteSelected();
      wantsKey = true;
   }
}

void GraphCanvas::e_ViewDrag( Control& /*sender*/, const pcl::Point& /*pos*/, const View& /*view*/, unsigned /*modifiers*/, bool& wantsView )
{
   wantsView = true;
}

void GraphCanvas::e_ViewDrop( Control& /*sender*/, const pcl::Point& pos, const View& view, unsigned /*modifiers*/ )
{
   if ( m_owner.IsBusy() ) // evaluation in progress (it pumps GUI events)
      return;
   m_owner.ViewDropped( view, ToLogical( pos ) );
}

} // pcl
