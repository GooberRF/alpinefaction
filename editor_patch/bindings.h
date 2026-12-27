#pragma once

#include <windows.h>
#include <cstdint>
#include <ostream>
#include <string>
#include <unordered_map>

// Rebindable keyboard shortcuts: the frame's accelerators, RED's own view and UV Unwrap keys, and Alpine's keys, each
// an action with up to two chords. Edited on the Bindings page of Preferences and kept in alpine_editor.ini.

// The actions other files read by name.
enum class Bind
{
    undo,
    redo,
    paste,
    save,
    create_packfile,
    maps_and_light,
    play_level,
    play_from_camera,
    play_multi,
    play_multi_camera,
    view_move,
    view_move_axis,
    view_rotate,
    view_rotate_axis,
    view_scale,
    view_place,
    pivot_hold,
    gizmo_select,
    gizmo_move,
    gizmo_rotate,
    gizmo_scale,
    gizmo_snap,
    gizmo_texture_lock,
    gizmo_textured_preview,
    gizmo_vertex_snap,
    draw_brush,
    terrain_radius_down,
    terrain_radius_up,
    uv_select_all,
    fly_forward,
    fly_back,
    fly_left,
    fly_right,
    fly_down,
    fly_up,
    frame_selection,
    count,
};

// Ctrl, Shift, Alt or Win, by scancode (0x80 set for an extended key).
bool bindings_is_modifier_key(uint8_t key);
// A key message's scancode from its lParam (0x80 set for an extended key).
uint8_t bindings_message_key(LPARAM lp);
// A key of the action, from RED's key state (any modifiers).
bool bindings_key_down(Bind action);
// A key message's key and modifiers are a chord of the action. An accelerator action matches by virtual key, as
// TranslateAccelerator does.
bool bindings_message_matches(Bind action, const MSG& msg);
// The key message's key is one of the action's, whatever the modifiers.
bool bindings_message_has_key(Bind action, const MSG& msg);
// A key of the action, from the OS (GetAsyncKeyState).
bool bindings_async_held(Bind action);
// "Ctrl+V", or empty when unbound.
std::string bindings_chord_text(Bind action);
// UV Unwrap's buttons and hints name its keys, as bound.
void bindings_label_uv_unwrap(HWND dlg);

// A key RED's viewport input (0x0047BA70) holds a transform or click action on: move, rotate, scale or drop, place.
bool editor_transform_key_held();

// RED is in front with no modal dialog or menu open, and `focus` is in its main frame or a window it owns, and not a
// text field or list.
bool bindings_keys_usable(HWND focus);
// The keyboard focus is on a view (or the frame itself).
bool bindings_focus_on_views();

// From the GetMessage hook: a key message a frame-wide Alpine key took (it is dropped, with its repeats).
bool bindings_take_key_message(const MSG& msg);
// From the idle loop: frame-wide Alpine keys pressed with a view focused, and pending menu and accelerator updates.
void bindings_idle();
// RED's view key queue: the stock code of the view action bound to the pressed chord in the current edit mode, 0 if
// a moved or other Alpine action owns it, or the code itself.
int bindings_view_key(int code);

// alpine_editor.ini: consumes the Bind.* values it knows (the rest stay orphans) and writes back those that differ
// from the defaults.
void bindings_load(std::unordered_map<std::string, std::string>& values);
void bindings_write(std::ostream& out);
// The Preferences dialog: remember for Cancel, and restore.
void bindings_remember();
void bindings_restore();
INT_PTR CALLBACK bindings_page_proc(HWND hdlg, UINT msg, WPARAM wp, LPARAM lp);

void ApplyBindingsPatches();
