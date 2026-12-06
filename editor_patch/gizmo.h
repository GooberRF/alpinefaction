#pragma once

#include <span>
#include <windows.h>
#include <common/mover_path.h>

struct BrushNode;
struct CDedLevel;
struct DedObject;
struct EditorViewport;
struct UndoEntry;
struct Vector3;

// The viewport transform gizmo: the top bar's Select / Move / Rotate / Scale buttons, Snap and Scale step, their
// hotkeys, the handles drawn over every view at a constant screen size, and handle drags, each recorded as one stock
// undo step when the button comes up.

void ApplyGizmoPatches();

// Run from RED's idle loop: top bar state, hotkeys, the hovered handle and the drag in progress.
void gizmo_idle();

// A gizmo hotkey, from its binding: 0-3 pick the mode, 4 toggles Snap, 5 Texture Lock, 6 Textured Brush Preview,
// 7 Vertex Snap.
void gizmo_run_hotkey(int index);
// The top bar's tips name the keys.
void gizmo_bindings_changed();

// From the shared view dispatcher. A press the gizmo keeps (true) never reaches stock, nor does the release of
// that button, wherever it lands.
// With Shift, a press on a handle first duplicates the selection and drags the copies.
// A double click's second press counts as a press.
bool gizmo_view_lbutton_down(EditorViewport* view, UINT flags, int x, int y);
void gizmo_view_lbutton_up(EditorViewport* view);
// During a drag a right press cancels it and a middle press is dropped; otherwise both go to stock.
bool gizmo_view_rbutton_down(EditorViewport* view);
bool gizmo_view_mbutton_down(EditorViewport* view);

// A handle drag is in progress.
bool gizmo_dragging();
// The top bar's Texture Lock: scaling, stretching and face or vertex transforms keep textures in place in the world.
bool gizmo_texture_lock();
// The top bar's Textured Brush Preview (also on the View menu).
bool gizmo_textured_preview();
// RED's idle hover focus must leave the views alone: a drag holds capture, or the Scale step list is dropped down.
bool gizmo_holds_view_focus();
// Ends a drag in progress, putting back what it moved, with no undo step. False if that failed part way.
bool gizmo_cancel_drag();

bool gizmo_snapping();
// The top bar Pivot's point for a transform of these brushes and objects: their bounds center, the most recently
// selected one's position (the last of them if it is not among them), the world origin or the custom pivot. With
// `individual` (Individual Origins) each goes about its own position instead. False if there is nothing to bound.
bool gizmo_transform_pivot(std::span<BrushNode* const> brushes, std::span<DedObject* const> objects, Vector3& pivot,
                           bool& individual);
// The view last set up (EditorViewport::setup_gr): the world step of one pixel rightwards and downwards (at unit depth
// in perspective) and the unit forward. False when degenerate.
bool gizmo_pixel_axes(Vector3& px_x, Vector3& px_y, Vector3& fwd, bool& perspective);
// gizmo_transform_pivot over the edit mode's selected brushes and objects. False when none is selected.
bool gizmo_camera_pivot(Vector3& pivot);
// The bounds of the edit mode's selected brushes and objects, objects' box and sphere volumes included.
bool gizmo_selection_bounds(Vector3& lo, Vector3& hi);
void gizmo_commit_keyframe_path(CDedLevel& level, DedObject& keyframe, const mover_path::KeyframeData& before,
                                const mover_path::KeyframeData& after);

// The top bar's gizmo, Snap, Texture Lock, Textured Preview, Vertex Snap and Pivot buttons, Play and its mode
// dropdown, and the Scale step list, from CMainFrame::OnCmdMsg.
void gizmo_button_clicked(UINT id);
void gizmo_scale_step_changed();

// The level's Undo (undone) or Redo just applied `entry`: the Alpine state a gizmo drag recorded with it (mesh draw
// scale, region sizes, brush vertices, directional light box yaw, the sun's angles) follows.
void gizmo_undo_entry_applied(UndoEntry* entry, bool undone);
// A level was loaded: no undo entry of the old one is left to apply a side record to.
void gizmo_level_loaded();
// The level is being emptied (File > New or Open, close): the pivot and selection belonged to the old one.
void gizmo_level_reset();
