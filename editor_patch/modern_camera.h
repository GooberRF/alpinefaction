#pragma once

#include <windows.h>

struct EditorViewport;

// The Modern camera scheme (Preferences > Alpine): mouse navigation added to the stock view controls. Right drag flies
// (3D, with the fly keys) or pans (2D), middle drag pans, Alt + left or middle drag orbits (3D), the wheel moves toward
// the cursor (3D) or zooms about it (2D) and while flying steps the Camera speed, and Frame selection fits the
// selection in the view. A right, left or middle click that never drags is given back to the views as it was pressed.
// With the Classic scheme every entry point passes through.

enum class ViewButton
{
    left,
    right,
    middle,
};

// A press of a view's mouse button, from the shared view dispatcher: true when the camera takes it (a gesture may
// start, or one in progress drops the press). Its release then comes to modern_camera_button_up.
bool modern_camera_button_down(ViewButton button, EditorViewport* view, UINT flags, int x, int y);

// A press to give back to the views, at its own view and point.
struct ViewClick
{
    EditorViewport* view = nullptr;
    UINT flags = 0;
    int x = 0;
    int y = 0;
};
// The release of a press the camera took: true when the press was a click, given in `click`.
bool modern_camera_button_up(ViewButton button, ViewClick& click);

// A gesture holds a view (the cursor is hidden or the press is held back): hover picking, RED's hover focus and the
// views' keys stay off.
bool modern_camera_active();
// A gesture is active, or keys pressed during one are still held: their presses and repeats stay from RED until
// they come up.
bool modern_camera_holds_keys();

// From the GetMessage hook: true drops the message. Takes the keys during a gesture, the wheel over the views, and
// keeps an Alt release after an orbit from opening the menu bar.
bool modern_camera_take_message(MSG& msg);

// From RED's idle loop: the gesture in progress.
void modern_camera_idle();

// The level is being emptied (File > New or Open, close): a gesture and the wheel's partial notches end with it.
void modern_camera_level_reset();

// The Frame selection key, from the active view's key queue.
void modern_camera_frame_selection();

void ApplyModernCameraPatches();
