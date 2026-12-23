#pragma once

#include <windows.h>

struct EditorViewport;

// Draw Brush, the Brush panel's Draw button, in Brush mode: in the 3D view a click places a box's base point (on the
// face under the cursor, else the ground), a second its rectangle on that plane and a third its height; in a 2D view a
// click places a corner and a second the opposite one, one grid step deep. The panel's shape (but Mesh and Face) fills
// the box, made as Create Brush makes one, one undo step.

// Turns it on (in Brush mode) or off.
void draw_brush_toggle();
// The same from the idle loop, for its binding, whose key comes in RED's GetMessage hook.
void draw_brush_request_toggle();
void draw_brush_turn_off();
bool draw_brush_active();
// A box is being drawn: the views' keys and Undo / Redo stay from the level.
bool draw_brush_drawing();
// Drops the box being drawn, if any; the tool stays on.
void draw_brush_cancel();

// From the shared view dispatcher, before the gizmo: true keeps the press (and its release) from stock.
bool draw_brush_view_lbutton_down(EditorViewport* view, UINT flags, int x, int y);
// A plain right press drops the box being drawn.
bool draw_brush_view_rbutton_down(UINT flags, int x, int y);

// From RED's idle loop: the Draw button, the preview under the cursor, Esc.
void draw_brush_idle();
// From the view paint, over everything: the box being drawn.
void draw_brush_render_view();
// The level is being emptied (File > New or Open, close).
void draw_brush_level_reset();

// The Brush panel's window was made (each time Brush mode is entered): its Draw button.
void draw_brush_panel_created(HWND hwnd);
// The Draw button's tip names its key.
void draw_brush_bindings_changed();
