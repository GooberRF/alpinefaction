#include <windows.h>
#include <commctrl.h>
#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <exception>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>
#include <common/utils/string-utils.h>
#include <patch_common/CallHook.h>
#include <xlog/xlog.h>
#include "bindings.h"
#include "gizmo.h"
#include "level.h"
#include "mfc_types.h"
#include "modern_camera.h"
#include "resources.h"
#include "terrain_paint.h"
#include "texture_mode.h"
#include "vtypes.h"

// Stock menu commands that are also view keys or accelerators
static constexpr UINT cmd_dialogue_text = 0x807C;
static constexpr UINT cmd_delete = 0x8018;
static constexpr UINT cmd_morph = 0x8076;
static constexpr UINT cmd_properties = 0x8019;
static constexpr UINT cmd_calculate_lightmaps = 0x8044;
static constexpr UINT cmd_calculate_lighting = 0x8045;

// DirectInput scancodes, as RED's key system indexes its keys (0x80 set for an extended key)
static constexpr uint8_t DIK_1 = 0x02;
static constexpr uint8_t DIK_2 = 0x03;
static constexpr uint8_t DIK_3 = 0x04;
static constexpr uint8_t DIK_4 = 0x05;
static constexpr uint8_t DIK_5 = 0x06;
static constexpr uint8_t DIK_6 = 0x07;
static constexpr uint8_t DIK_7 = 0x08;
static constexpr uint8_t DIK_8 = 0x09;
static constexpr uint8_t DIK_MINUS = 0x0C;
static constexpr uint8_t DIK_EQUALS = 0x0D;
static constexpr uint8_t DIK_BACK = 0x0E;
static constexpr uint8_t DIK_Q = 0x10;
static constexpr uint8_t DIK_W = 0x11;
static constexpr uint8_t DIK_E = 0x12;
static constexpr uint8_t DIK_R = 0x13;
static constexpr uint8_t DIK_T = 0x14;
static constexpr uint8_t DIK_Y = 0x15;
static constexpr uint8_t DIK_U = 0x16;
static constexpr uint8_t DIK_I = 0x17;
static constexpr uint8_t DIK_O = 0x18;
static constexpr uint8_t DIK_P = 0x19;
static constexpr uint8_t DIK_LBRACKET = 0x1A;
static constexpr uint8_t DIK_RBRACKET = 0x1B;
static constexpr uint8_t DIK_RETURN = 0x1C;
static constexpr uint8_t DIK_A = 0x1E;
static constexpr uint8_t DIK_S = 0x1F;
static constexpr uint8_t DIK_D = 0x20;
static constexpr uint8_t DIK_F = 0x21;
static constexpr uint8_t DIK_G = 0x22;
static constexpr uint8_t DIK_H = 0x23;
static constexpr uint8_t DIK_J = 0x24;
static constexpr uint8_t DIK_K = 0x25;
static constexpr uint8_t DIK_L = 0x26;
static constexpr uint8_t DIK_BACKSLASH = 0x2B;
static constexpr uint8_t DIK_Z = 0x2C;
static constexpr uint8_t DIK_X = 0x2D;
static constexpr uint8_t DIK_C = 0x2E;
static constexpr uint8_t DIK_V = 0x2F;
static constexpr uint8_t DIK_B = 0x30;
static constexpr uint8_t DIK_N = 0x31;
static constexpr uint8_t DIK_M = 0x32;
static constexpr uint8_t DIK_SPACE = 0x39;
static constexpr uint8_t DIK_F4 = 0x3E;
static constexpr uint8_t DIK_F5 = 0x3F;
static constexpr uint8_t DIK_F7 = 0x41;
static constexpr uint8_t DIK_F8 = 0x42;
static constexpr uint8_t DIK_NUMPAD7 = 0x47;
static constexpr uint8_t DIK_NUMPAD8 = 0x48;
static constexpr uint8_t DIK_NUMPAD9 = 0x49;
static constexpr uint8_t DIK_SUBTRACT = 0x4A;
static constexpr uint8_t DIK_NUMPAD4 = 0x4B;
static constexpr uint8_t DIK_NUMPAD6 = 0x4D;
static constexpr uint8_t DIK_ADD = 0x4E;
static constexpr uint8_t DIK_NUMPAD1 = 0x4F;
static constexpr uint8_t DIK_NUMPAD2 = 0x50;
static constexpr uint8_t DIK_NUMPAD3 = 0x51;
static constexpr uint8_t DIK_DECIMAL = 0x53;
static constexpr uint8_t DIK_NUMPADENTER = 0x9C;
static constexpr uint8_t DIK_HOME = 0xC7;
static constexpr uint8_t DIK_UP = 0xC8;
static constexpr uint8_t DIK_PRIOR = 0xC9;
static constexpr uint8_t DIK_LEFT = 0xCB;
static constexpr uint8_t DIK_RIGHT = 0xCD;
static constexpr uint8_t DIK_END = 0xCF;
static constexpr uint8_t DIK_DOWN = 0xD0;
static constexpr uint8_t DIK_NEXT = 0xD1;
static constexpr uint8_t DIK_DELETE = 0xD3;
static constexpr uint8_t DIK_LWIN = 0xDB;
static constexpr uint8_t DIK_RWIN = 0xDC;

static constexpr uint8_t mod_ctrl = 1;
static constexpr uint8_t mod_shift = 2;
static constexpr uint8_t mod_alt = 4;

// RED's key queue codes: the scancode (0x80 set for an extended key) and these modifier bits (0x004B59B0)
static constexpr int queue_shift = 0x1000;
static constexpr int queue_alt = 0x2000;
static constexpr int queue_ctrl = 0x4000;
static constexpr int queue_grave = 0x0800;


static constexpr int no_ext = -1;

namespace
{

enum class Mech : uint8_t
{
    accel,      // value: command id; a frame accelerator, or the key dispatcher for a typed key
    gizmo,      // value: gizmo hotkey index; the key dispatcher
    view_press, // value: stock queue code
    view_nudge, // value: stock queue code, read while a transform key is held
    view_hold,  // value: the scancode stock reads (0x0047BA70)
    pivot_hold, // the gizmo's hold V
    camera,     // value: the scancode the camera reads (0x004014B0)
    uv_press,   // value: UV Unwrap queue code
    uv_nudge,   // value: UV Unwrap queue code; Shift gives the Shift code
    uv_hold,    // value: UV Unwrap queue code that starts it; held until the key comes up
    uv_alpine,  // Select All
    terrain,    // value: 0 smaller, 1 larger
    fly,        // the Modern camera's fly keys, read while flying
    view_alpine, // a view press Alpine runs; value: 0 frame selection
};

enum class Cat : uint8_t
{
    file,
    edit,
    select,
    modes,
    transform,
    camera,
    texture,
    build,
    view,
    gizmo,
    uv,
    terrain,
    count,
};

struct KeyChord
{
    uint8_t key = 0; // scancode, 0x80 set for an extended key
    uint8_t mods = 0;

    bool empty() const
    {
        return key == 0;
    }
    bool operator==(const KeyChord&) const = default;
};

// A default: a scancode, or a virtual key taken through the keyboard layout at startup (as the stock accelerators
// and the gizmo's hold V follow the layout).
struct KeyDef
{
    uint8_t key = 0;
    uint8_t mods = 0;
    bool vk = false;
};

struct Action
{
    const char* id; // the ini name, never renamed
    const char* label;
    Cat cat;
    Mech mech;
    uint8_t modes;
    int value;
    UINT menu_cmd;
    std::array<KeyDef, 2> defaults;
    int ext = no_ext;
};

using KeyChords = std::array<KeyChord, 2>;

struct KeyName
{
    uint8_t key;
    const char* token;   // the ini's name
    const char* display; // null: the keyboard layout's character
};

enum class Scope
{
    frame,
    view,
    uv,
    terrain,
    fly,
};

struct Clash
{
    int action;
    int slot;
};

struct CaptureState
{
    std::string prompt;
    KeyChord chord;
};

} // namespace

static constexpr const char* cat_names[] = {
    "File and play", "Edit", "Selection and hiding", "Edit modes", "Transform", "Camera",
    "Texture", "Build and lighting", "View", "Gizmo", "UV Unwrap", "Terrain Tools",
};
static_assert(std::size(cat_names) == static_cast<std::size_t>(Cat::count));

static constexpr uint8_t m_brush = 1 << static_cast<int>(DedEditMode::Brush);
static constexpr uint8_t m_face = 1 << static_cast<int>(DedEditMode::Face);
static constexpr uint8_t m_vertex = 1 << static_cast<int>(DedEditMode::Vertex);
static constexpr uint8_t m_texture = 1 << static_cast<int>(DedEditMode::Texture);
static constexpr uint8_t m_object = 1 << static_cast<int>(DedEditMode::Object);
static constexpr uint8_t m_group = 1 << static_cast<int>(DedEditMode::Group);
static constexpr uint8_t m_all = m_brush | m_face | m_vertex | m_texture | m_object | m_group;

static constexpr const char* mode_names[] = {"Brush", "Face", "Vertex", "Texture", "Object", "Group"};

static constexpr KeyDef sc(uint8_t key, uint8_t mods = 0)
{
    return {key, mods, false};
}

static constexpr KeyDef vk(uint8_t key, uint8_t mods = 0)
{
    return {key, mods, true};
}

static constexpr int ext(Bind b)
{
    return static_cast<int>(b);
}

// clang-format off
static const Action actions[] = {
    {"file.new", "New", Cat::file, Mech::accel, m_all, ID_FILE_NEW, ID_FILE_NEW, {vk('N', mod_ctrl)}},
    {"file.open", "Open", Cat::file, Mech::accel, m_all, ID_FILE_OPEN, ID_FILE_OPEN, {vk('O', mod_ctrl)}},
    {"file.save", "Save", Cat::file, Mech::accel, m_all, ID_FILE_SAVE, ID_FILE_SAVE, {vk('S', mod_ctrl)},
     ext(Bind::save)},
    {"file.create_packfile", "Create level packfile", Cat::file, Mech::accel, m_all, ID_CREATE_LEVEL_PACKFILE,
     ID_CREATE_LEVEL_PACKFILE, {vk('S', mod_ctrl | mod_shift)}, ext(Bind::create_packfile)},
    {"file.play_level", "Play level", Cat::file, Mech::view_press, m_all, 0x41, ID_PLAY_LEVEL, {sc(DIK_F7)},
     ext(Bind::play_level)},
    {"file.play_from_camera", "Play level from camera", Cat::file, Mech::view_press, m_all, 0x42,
     ID_PLAY_LEVEL_FROM_CAMERA, {sc(DIK_F8)}, ext(Bind::play_from_camera)},
    {"file.play_multi", "Play in multi", Cat::file, Mech::accel, m_all, ID_PLAY_MULTI, 0, {vk(VK_F9)},
     ext(Bind::play_multi)},
    {"file.play_multi_camera", "Play in multi from camera", Cat::file, Mech::accel, m_all, ID_PLAY_MULTI_CAMERA, 0,
     {vk(VK_F10)}, ext(Bind::play_multi_camera)},
    {"file.dialogue_text", "Open dialogue text", Cat::file, Mech::view_press, m_all, 0x43, cmd_dialogue_text, {}},

    {"edit.undo", "Undo", Cat::edit, Mech::accel, m_all, ID_EDIT_UNDO, ID_EDIT_UNDO,
     {vk('Z', mod_ctrl), vk(VK_BACK, mod_alt)}, ext(Bind::undo)},
    {"edit.redo", "Redo", Cat::edit, Mech::accel, m_all, ID_EDIT_REDO, ID_EDIT_REDO, {vk('Y', mod_ctrl)},
     ext(Bind::redo)},
    {"edit.cut", "Cut", Cat::edit, Mech::accel, m_all, ID_EDIT_CUT, ID_EDIT_CUT,
     {vk('X', mod_ctrl), vk(VK_DELETE, mod_shift)}},
    {"edit.copy", "Copy", Cat::edit, Mech::accel, m_all, ID_EDIT_COPY, ID_EDIT_COPY,
     {vk('C', mod_ctrl), vk(VK_INSERT, mod_ctrl)}},
    {"edit.paste", "Paste", Cat::edit, Mech::accel, m_all, ID_EDIT_PASTE, ID_EDIT_PASTE,
     {vk('V', mod_ctrl), vk(VK_INSERT, mod_shift)}, ext(Bind::paste)},
    {"edit.delete", "Delete selection", Cat::edit, Mech::view_press, m_all, 0xD3, cmd_delete, {sc(DIK_DELETE)}},
    {"edit.morph", "Morph", Cat::edit, Mech::accel, m_all, cmd_morph, cmd_morph, {vk('M', mod_ctrl)}},
    {"edit.properties", "Properties", Cat::edit, Mech::accel, m_all, cmd_properties, cmd_properties,
     {vk('P', mod_ctrl)}},
    {"edit.link", "Link", Cat::edit, Mech::view_press, m_all, 0x25, 0, {sc(DIK_K)}},
    {"edit.unlink", "Unlink selected objects", Cat::edit, Mech::view_press, m_all, 0x1025, 0, {sc(DIK_K, mod_shift)}},
    {"edit.back_link", "Back link", Cat::edit, Mech::accel, m_all, ID_BACK_LINK, 0, {vk('K', mod_ctrl)}},
    {"edit.links_dialog", "Links dialog", Cat::edit, Mech::view_press, m_all, 0x4026, 0, {sc(DIK_L, mod_ctrl)}},
    {"edit.cycle_nav_link", "Cycle nav point link", Cat::edit, Mech::view_press, m_object, 0x24, 0, {sc(DIK_J)}},
    {"edit.waypoint_list", "Select waypoint list", Cat::edit, Mech::view_press, m_object, 0x4011, 0,
     {sc(DIK_W, mod_ctrl)}},

    {"select.invert", "Invert selection", Cat::select, Mech::view_press, m_all, 0x17, ID_INVERT_SELECTION,
     {sc(DIK_I)}},
    {"select.by_uid", "Select by UID", Cat::select, Mech::view_press, m_brush | m_object | m_group, 0x16,
     ID_SELECT_OBJECT_BY_UID, {sc(DIK_U)}},
    {"select.restore_faces", "Restore previous face selection", Cat::select, Mech::view_press, m_all, 0x0E, 0,
     {sc(DIK_BACK)}},
    {"select.brush_faces", "Select all faces of their brushes", Cat::select, Mech::view_press, m_face | m_texture,
     0x101F, 0, {sc(DIK_S, mod_shift)}},
    {"select.all_vertices", "Select all vertices of their brushes", Cat::select, Mech::view_press, m_vertex, 0x101F, 0,
     {sc(DIK_S, mod_shift)}},
    {"select.same_texture", "Select faces with the same texture", Cat::select, Mech::view_press, m_texture, 0x1020,
     0, {sc(DIK_D, mod_shift)}},
    {"hide.all_objects", "Hide all objects", Cat::select, Mech::view_press, m_all, 0x11, ID_HIDE_ALL_OBJECTS,
     {sc(DIK_W)}},
    {"hide.show_all_objects", "Show all objects", Cat::select, Mech::view_press, m_all, 0x1011, ID_SHOW_ALL_OBJECTS,
     {sc(DIK_W, mod_shift)}},
    {"hide.selected", "Hide selected", Cat::select, Mech::view_press, m_brush | m_object | m_group, 0x23,
     ID_HIDE_SELECTED, {sc(DIK_H)}},
    {"hide.show_brushes", "Show hidden brushes", Cat::select, Mech::view_press, m_all, 0x1023, 0,
     {sc(DIK_H, mod_shift)}},
    {"brush.lock_selected", "Lock selected brushes", Cat::select, Mech::view_press, m_brush | m_group, 0x10, 0,
     {sc(DIK_Q)}},
    {"brush.unlock_all", "Unlock all brushes", Cat::select, Mech::view_press, m_all, 0x1010, 0,
     {sc(DIK_Q, mod_shift)}},
    {"hide.swap", "Swap hidden and shown", Cat::select, Mech::view_press, m_all, 0x4023, 0, {sc(DIK_H, mod_ctrl)}},
    {"hide.objects_except", "Hide objects except clutter and entities", Cat::select, Mech::view_press,
     m_all & ~m_brush, 0x2D, 0, {sc(DIK_X)}},
    {"hide.show_objects_except", "Show objects except clutter and entities", Cat::select, Mech::view_press, m_all,
     0x102D, 0, {sc(DIK_X, mod_shift)}},

    {"mode.brush", "Brush mode", Cat::modes, Mech::view_press, m_all, 0x1030, 0, {sc(DIK_B, mod_shift)}},
    {"mode.face", "Face mode", Cat::modes, Mech::view_press, m_all, 0x1021, 0, {sc(DIK_F, mod_shift)}},
    {"mode.vertex", "Vertex mode", Cat::modes, Mech::view_press, m_all, 0x102F, 0, {sc(DIK_V, mod_shift)}},
    {"mode.texture", "Texture mode", Cat::modes, Mech::view_press, m_all, 0x1014, 0, {sc(DIK_T, mod_shift)}},
    {"mode.object", "Object mode", Cat::modes, Mech::view_press, m_all, 0x1018, 0, {sc(DIK_O, mod_shift)}},
    {"mode.group", "Group mode", Cat::modes, Mech::view_press, m_all, 0x1022, 0, {sc(DIK_G, mod_shift)}},

    {"hold.move", "Move (hold)", Cat::transform, Mech::view_hold, m_all, DIK_M, 0, {sc(DIK_M)}, ext(Bind::view_move)},
    {"hold.move_axis", "Move along first axis (hold)", Cat::transform, Mech::view_hold, m_all, DIK_N, 0, {sc(DIK_N)},
     ext(Bind::view_move_axis)},
    {"hold.rotate", "Rotate (hold)", Cat::transform, Mech::view_hold, m_all, DIK_R, 0, {sc(DIK_R)},
     ext(Bind::view_rotate)},
    {"hold.rotate_axis", "Rotate about first axis (hold)", Cat::transform, Mech::view_hold, m_all, DIK_E, 0,
     {sc(DIK_E)}, ext(Bind::view_rotate_axis)},
    {"hold.scale", "Scale, or drop objects (hold)", Cat::transform, Mech::view_hold,
     m_face | m_vertex | m_texture | m_object, DIK_S, 0, {sc(DIK_S)}, ext(Bind::view_scale)},
    {"hold.place", "Place at clicked point (hold)", Cat::transform, Mech::view_hold, m_all, DIK_P, 0, {sc(DIK_P)},
     ext(Bind::view_place)},
    {"nudge.right", "Nudge right (while holding)", Cat::transform, Mech::view_nudge, m_all, 0xCD, 0, {sc(DIK_RIGHT)}},
    {"nudge.left", "Nudge left (while holding)", Cat::transform, Mech::view_nudge, m_all, 0xCB, 0, {sc(DIK_LEFT)}},
    {"nudge.up", "Nudge up (while holding)", Cat::transform, Mech::view_nudge, m_all, 0xC8, 0, {sc(DIK_UP)}},
    {"nudge.down", "Nudge down (while holding)", Cat::transform, Mech::view_nudge, m_all, 0xD0, 0, {sc(DIK_DOWN)}},
    {"nudge.view_axis_plus", "Nudge along view axis + (while holding)", Cat::transform, Mech::view_nudge, m_all, 0xD1,
     0, {sc(DIK_NEXT)}},
    {"nudge.view_axis_minus", "Nudge along view axis - (while holding)", Cat::transform, Mech::view_nudge, m_all,
     0xC9, 0, {sc(DIK_PRIOR)}},
    {"transform.set_position", "Set position", Cat::transform, Mech::view_press, m_all, 0x1019, 0,
     {sc(DIK_P, mod_shift)}},
    {"transform.reset_rotation", "Reset rotation", Cat::transform, Mech::view_press, m_all, 0x18, 0, {sc(DIK_O)}},
    {"transform.stretch", "Stretch selection", Cat::transform, Mech::view_press, m_brush | m_face | m_vertex, 0x20,
     0, {sc(DIK_D)}},
    {"transform.snap_to_grid", "Snap selection to grid", Cat::transform, Mech::view_press, m_all, 0x4022, 0,
     {sc(DIK_G, mod_ctrl)}},
    // Stock's Ctrl+C never reached the views: the Copy accelerator takes it.
    {"transform.center_pivot", "Center brush pivot", Cat::transform, Mech::view_press, m_brush, 0x402E, 0, {}},
    {"transform.object_to_camera", "Move object to camera", Cat::transform, Mech::view_press, m_object, 0x101F, 0,
     {sc(DIK_S, mod_shift)}},
    {"transform.cursor_to_camera", "Move brush cursor to camera", Cat::transform, Mech::view_press, m_brush, 0x30,
     0, {sc(DIK_B)}},
    {"transform.clip_brush", "Clip brush", Cat::transform, Mech::view_press, m_brush, 0x2D, 0, {sc(DIK_X)}},
    {"transform.bevel", "Bevel faces", Cat::transform, Mech::view_press, m_face, 0x30, 0, {sc(DIK_B)}},
    {"transform.extrude", "Extrude faces", Cat::transform, Mech::view_press, m_face, 0x4012, 0,
     {sc(DIK_E, mod_ctrl)}},
    {"transform.grid_smaller", "Smaller grid size", Cat::transform, Mech::view_press, m_all, 0x1A, 0,
     {sc(DIK_LBRACKET)}},
    {"transform.grid_larger", "Larger grid size", Cat::transform, Mech::view_press, m_all, 0x1B, 0, {sc(DIK_RBRACKET)}},
    {"transform.rotate_step_smaller", "Smaller rotate step", Cat::transform, Mech::view_press, m_all, 0x101A, 0,
     {sc(DIK_LBRACKET, mod_shift)}},
    {"transform.rotate_step_larger", "Larger rotate step", Cat::transform, Mech::view_press, m_all, 0x101B, 0,
     {sc(DIK_RBRACKET, mod_shift)}},
    {"transform.coords", "Toggle global/local coords", Cat::transform, Mech::view_press, m_all, 0x22, 0,
     {sc(DIK_G)}},

    {"camera.forward", "Camera forward (2D: zoom in)", Cat::camera, Mech::camera, m_all, DIK_A, 0, {sc(DIK_A)}},
    {"camera.back", "Camera back (2D: zoom out)", Cat::camera, Mech::camera, m_all, DIK_Z, 0, {sc(DIK_Z)}},
    {"camera.right", "Camera right", Cat::camera, Mech::camera, m_all, DIK_NUMPAD3, 0, {sc(DIK_NUMPAD3)}},
    {"camera.left", "Camera left", Cat::camera, Mech::camera, m_all, DIK_NUMPAD1, 0, {sc(DIK_NUMPAD1)}},
    {"camera.up", "Camera up", Cat::camera, Mech::camera, m_all, DIK_ADD, 0, {sc(DIK_ADD)}},
    {"camera.down", "Camera down", Cat::camera, Mech::camera, m_all, DIK_NUMPADENTER, 0, {sc(DIK_NUMPADENTER)}},
    {"camera.pitch_up", "Camera pitch up", Cat::camera, Mech::camera, m_all, DIK_NUMPAD8, 0, {sc(DIK_NUMPAD8)}},
    {"camera.pitch_down", "Camera pitch down", Cat::camera, Mech::camera, m_all, DIK_NUMPAD2, 0, {sc(DIK_NUMPAD2)}},
    {"camera.yaw_right", "Camera yaw right", Cat::camera, Mech::camera, m_all, DIK_NUMPAD6, 0, {sc(DIK_NUMPAD6)}},
    {"camera.yaw_left", "Camera yaw left", Cat::camera, Mech::camera, m_all, DIK_NUMPAD4, 0, {sc(DIK_NUMPAD4)}},
    {"camera.roll_left", "Camera roll left", Cat::camera, Mech::camera, m_all, DIK_NUMPAD7, 0, {sc(DIK_NUMPAD7)}},
    {"camera.roll_right", "Camera roll right", Cat::camera, Mech::camera, m_all, DIK_NUMPAD9, 0, {sc(DIK_NUMPAD9)}},
    {"camera.player_start", "Move camera to player start", Cat::camera, Mech::view_press, m_all, 0xC7, 0,
     {sc(DIK_HOME)}},
    {"camera.to_selection", "Move camera to selection", Cat::camera, Mech::view_press, m_all, 0x4014, 0,
     {sc(DIK_T, mod_ctrl)}},
    {"camera.set_position", "Set camera position", Cat::camera, Mech::view_press, m_all, 0x14, 0, {sc(DIK_T)}},
    {"camera.center_views", "Center views on 3D camera", Cat::camera, Mech::view_press, m_all, 0x2E, 0, {sc(DIK_C)}},
    {"camera.level", "Level camera (3D views)", Cat::camera, Mech::view_press, m_all, 0x102E, 0,
     {sc(DIK_C, mod_shift)}},
    {"camera.zoom_out", "Zoom out (2D views)", Cat::camera, Mech::view_press, m_all, 0x0C, 0, {sc(DIK_MINUS)}},
    {"camera.zoom_in", "Zoom in (2D views)", Cat::camera, Mech::view_press, m_all, 0x0D, 0, {sc(DIK_EQUALS)}},
    {"camera.frame_selection", "Frame selection", Cat::camera, Mech::view_alpine, m_all, 0, 0, {sc(DIK_F)},
     ext(Bind::frame_selection)},
    {"fly.forward", "Fly forward", Cat::camera, Mech::fly, m_all, 0, 0, {sc(DIK_W)}, ext(Bind::fly_forward)},
    {"fly.back", "Fly back", Cat::camera, Mech::fly, m_all, 0, 0, {sc(DIK_S)}, ext(Bind::fly_back)},
    {"fly.left", "Fly left", Cat::camera, Mech::fly, m_all, 0, 0, {sc(DIK_A)}, ext(Bind::fly_left)},
    {"fly.right", "Fly right", Cat::camera, Mech::fly, m_all, 0, 0, {sc(DIK_D)}, ext(Bind::fly_right)},
    {"fly.down", "Fly down", Cat::camera, Mech::fly, m_all, 0, 0, {sc(DIK_Q)}, ext(Bind::fly_down)},
    {"fly.up", "Fly up", Cat::camera, Mech::fly, m_all, 0, 0, {sc(DIK_E)}, ext(Bind::fly_up)},

    {"texture.flip_h", "Flip texture horizontally", Cat::texture, Mech::view_press, m_texture, 0x23, 0, {sc(DIK_H)}},
    {"texture.flip_v", "Flip texture vertically", Cat::texture, Mech::view_press, m_texture, 0x2F, 0, {sc(DIK_V)}},
    {"texture.box_map", "Box map", Cat::texture, Mech::view_press, m_texture, 0x4010, 0, {sc(DIK_Q, mod_ctrl)}},
    {"texture.cylinder_map", "Cylinder map", Cat::texture, Mech::view_press, m_texture, 0x4011, 0,
     {sc(DIK_W, mod_ctrl)}},
    {"texture.planar_map", "Planar map", Cat::texture, Mech::view_press, m_texture, 0x4012, 0, {sc(DIK_E, mod_ctrl)}},

    {"build.geometry", "Build geometry", Cat::build, Mech::view_press, m_all, 0x39, 0, {sc(DIK_SPACE)}},
    {"build.lightmaps", "Calculate lightmaps", Cat::build, Mech::view_press, m_all, 0x26, cmd_calculate_lightmaps,
     {sc(DIK_L)}},
    {"build.lighting", "Calculate lighting", Cat::build, Mech::view_press, m_all, 0x1026, cmd_calculate_lighting,
     {sc(DIK_L, mod_shift)}},
    {"build.maps_and_light", "Calculate maps and light", Cat::build, Mech::accel, m_all, ID_CALCULATE_MAPS_AND_LIGHT,
     ID_CALCULATE_MAPS_AND_LIGHT, {vk('L', mod_ctrl | mod_shift)}, ext(Bind::maps_and_light)},

    {"view.maximize", "Maximize active viewport", Cat::view, Mech::view_press, m_all, 0x3E, 0, {sc(DIK_F4)}},
    {"view.restore", "Restore viewports", Cat::view, Mech::view_press, m_all, 0x3F, 0, {sc(DIK_F5)}},
    {"view.toggle_maximize", "Toggle maximized viewport", Cat::view, Mech::accel, m_all, ID_TOGGLE_MAXIMIZE_VIEWPORT,
     0, {vk(VK_TAB)}},
    {"view.grid_brightness", "Cycle grid brightness", Cat::view, Mech::view_press, m_all, 0x2B, 0, {sc(DIK_BACKSLASH)}},
    {"view.next_pane", "Next pane", Cat::view, Mech::accel, m_all, ID_NEXT_PANE, 0, {vk(VK_F6)}},
    {"view.prev_pane", "Previous pane", Cat::view, Mech::accel, m_all, ID_PREV_PANE, 0, {vk(VK_F6, mod_shift)}},
    {"view.wiki", "Wiki: editing main page", Cat::view, Mech::accel, m_all, ID_WIKI_EDITING_MAIN_PAGE,
     ID_WIKI_EDITING_MAIN_PAGE, {vk(VK_F1)}},

    {"gizmo.select", "Gizmo: Select", Cat::gizmo, Mech::gizmo, m_all, 0, 0, {sc(DIK_1)}, ext(Bind::gizmo_select)},
    {"gizmo.move", "Gizmo: Move", Cat::gizmo, Mech::gizmo, m_all, 1, 0, {sc(DIK_2)}, ext(Bind::gizmo_move)},
    {"gizmo.rotate", "Gizmo: Rotate", Cat::gizmo, Mech::gizmo, m_all, 2, 0, {sc(DIK_3)}, ext(Bind::gizmo_rotate)},
    {"gizmo.scale", "Gizmo: Scale", Cat::gizmo, Mech::gizmo, m_all, 3, 0, {sc(DIK_4)}, ext(Bind::gizmo_scale)},
    {"gizmo.snap", "Toggle snap", Cat::gizmo, Mech::gizmo, m_all, 4, 0, {sc(DIK_5)}, ext(Bind::gizmo_snap)},
    {"gizmo.texture_lock", "Toggle texture lock", Cat::gizmo, Mech::gizmo, m_all, 5, 0, {sc(DIK_6)},
     ext(Bind::gizmo_texture_lock)},
    {"gizmo.textured_preview", "Toggle textured brush preview", Cat::gizmo, Mech::gizmo, m_all, 6,
     ID_GIZMO_TEXPREVIEW, {sc(DIK_7)}, ext(Bind::gizmo_textured_preview)},
    {"gizmo.vertex_snap", "Toggle vertex snap", Cat::gizmo, Mech::gizmo, m_all, 7, 0, {sc(DIK_8)},
     ext(Bind::gizmo_vertex_snap)},
    {"gizmo.pivot_hold", "Move pivot (hold)", Cat::gizmo, Mech::pivot_hold, m_brush | m_object | m_group, 0, 0,
     {vk('V')}, ext(Bind::pivot_hold)},

    {"uv.move", "Move (hold)", Cat::uv, Mech::uv_hold, m_all, 0x32, 0, {sc(DIK_M)}},
    {"uv.rotate", "Rotate (hold)", Cat::uv, Mech::uv_hold, m_all, 0x13, 0, {sc(DIK_R)}},
    {"uv.scale", "Scale (hold)", Cat::uv, Mech::uv_hold, m_all, 0x1F, 0, {sc(DIK_S)}},
    {"uv.decal_scale", "Decal UVs alternate scale (hold)", Cat::uv, Mech::uv_hold, m_all, 0x401F, 0,
     {sc(DIK_S, mod_ctrl)}},
    {"uv.grid_snap", "Grid snap", Cat::uv, Mech::uv_press, m_all, 0x22, 0, {sc(DIK_G)}},
    {"uv.flip_v", "Flip vertical", Cat::uv, Mech::uv_press, m_all, 0x2F, 0, {sc(DIK_V)}},
    {"uv.flip_h", "Flip horizontal", Cat::uv, Mech::uv_press, m_all, 0x23, 0, {sc(DIK_H)}},
    {"uv.align_v", "Align vertical", Cat::uv, Mech::uv_press, m_all, 0x102F, 0, {sc(DIK_V, mod_shift)}},
    {"uv.align_h", "Align horizontal", Cat::uv, Mech::uv_press, m_all, 0x1023, 0, {sc(DIK_H, mod_shift)}},
    {"uv.non_uniform_scaling", "Non-uniform scaling", Cat::uv, Mech::uv_press, m_all, 0x101F, 0,
     {sc(DIK_S, mod_shift)}},
    {"uv.decal_uvs", "Decal UVs mode", Cat::uv, Mech::uv_press, m_all, 0x20, 0, {sc(DIK_D)}},
    {"uv.texture_uvs", "Texture UVs mode", Cat::uv, Mech::uv_press, m_all, 0x14, 0, {sc(DIK_T)}},
    {"uv.move_step_smaller", "Smaller movement increment", Cat::uv, Mech::uv_press, m_all, 0x1A, 0, {sc(DIK_LBRACKET)}},
    {"uv.move_step_larger", "Larger movement increment", Cat::uv, Mech::uv_press, m_all, 0x1B, 0, {sc(DIK_RBRACKET)}},
    {"uv.rotate_step_smaller", "Smaller rotation increment", Cat::uv, Mech::uv_press, m_all, 0x101A, 0,
     {sc(DIK_LBRACKET, mod_shift)}},
    {"uv.rotate_step_larger", "Larger rotation increment", Cat::uv, Mech::uv_press, m_all, 0x101B, 0,
     {sc(DIK_RBRACKET, mod_shift)}},
    {"uv.undo", "Undo", Cat::uv, Mech::uv_press, m_all, 0x402C, 0, {sc(DIK_Z, mod_ctrl)}},
    {"uv.redo", "Redo", Cat::uv, Mech::uv_press, m_all, 0x4015, 0, {sc(DIK_Y, mod_ctrl)}},
    {"uv.print", "Print", Cat::uv, Mech::uv_press, m_all, 0x4019, 0, {sc(DIK_P, mod_ctrl)}},
    {"uv.select_all", "Select all", Cat::uv, Mech::uv_alpine, m_all, 0, 0, {vk('A', mod_ctrl)},
     ext(Bind::uv_select_all)},
    {"uv.nudge_x_plus", "Nudge +X", Cat::uv, Mech::uv_nudge, m_all, 0xCD, 0, {sc(DIK_RIGHT)}},
    {"uv.nudge_x_minus", "Nudge -X", Cat::uv, Mech::uv_nudge, m_all, 0xCB, 0, {sc(DIK_LEFT)}},
    {"uv.nudge_y_plus", "Nudge +Y", Cat::uv, Mech::uv_nudge, m_all, 0xD0, 0, {sc(DIK_DOWN)}},
    {"uv.nudge_y_minus", "Nudge -Y", Cat::uv, Mech::uv_nudge, m_all, 0xC8, 0, {sc(DIK_UP)}},
    {"uv.nudge_z_plus", "Nudge +Z", Cat::uv, Mech::uv_nudge, m_all, 0xC9, 0, {sc(DIK_PRIOR)}},
    {"uv.nudge_z_minus", "Nudge -Z", Cat::uv, Mech::uv_nudge, m_all, 0xD1, 0, {sc(DIK_NEXT)}},

    {"terrain.radius_smaller", "Smaller brush radius", Cat::terrain, Mech::terrain, m_all, 0, 0, {sc(DIK_LBRACKET)},
     ext(Bind::terrain_radius_down)},
    {"terrain.radius_larger", "Larger brush radius", Cat::terrain, Mech::terrain, m_all, 1, 0, {sc(DIK_RBRACKET)},
     ext(Bind::terrain_radius_up)},
};
// clang-format on

static constexpr int action_count = static_cast<int>(std::size(actions));

static constexpr KeyName key_names[] = {
    {0x01, "Esc", "Esc"}, {0x02, "1", nullptr}, {0x03, "2", nullptr}, {0x04, "3", nullptr}, {0x05, "4", nullptr},
    {0x06, "5", nullptr}, {0x07, "6", nullptr}, {0x08, "7", nullptr}, {0x09, "8", nullptr}, {0x0A, "9", nullptr},
    {0x0B, "0", nullptr}, {0x0C, "Minus", nullptr}, {0x0D, "Equals", nullptr}, {0x0E, "Backspace", "Backspace"},
    {0x0F, "Tab", "Tab"}, {0x10, "Q", nullptr}, {0x11, "W", nullptr}, {0x12, "E", nullptr}, {0x13, "R", nullptr},
    {0x14, "T", nullptr}, {0x15, "Y", nullptr}, {0x16, "U", nullptr}, {0x17, "I", nullptr}, {0x18, "O", nullptr},
    {0x19, "P", nullptr}, {0x1A, "LBracket", nullptr}, {0x1B, "RBracket", nullptr}, {0x1C, "Enter", "Enter"},
    {0x1D, "LCtrl", "Ctrl"}, {0x1E, "A", nullptr}, {0x1F, "S", nullptr}, {0x20, "D", nullptr}, {0x21, "F", nullptr},
    {0x22, "G", nullptr}, {0x23, "H", nullptr}, {0x24, "J", nullptr}, {0x25, "K", nullptr}, {0x26, "L", nullptr},
    {0x27, "Semicolon", nullptr}, {0x28, "Apostrophe", nullptr}, {0x29, "Grave", nullptr},
    {0x2A, "LShift", "Shift"}, {0x2B, "Backslash", nullptr}, {0x2C, "Z", nullptr}, {0x2D, "X", nullptr},
    {0x2E, "C", nullptr}, {0x2F, "V", nullptr}, {0x30, "B", nullptr}, {0x31, "N", nullptr}, {0x32, "M", nullptr},
    {0x33, "Comma", nullptr}, {0x34, "Period", nullptr}, {0x35, "Slash", nullptr}, {0x36, "RShift", "Right Shift"},
    {0x37, "NumStar", "Num *"}, {0x38, "LAlt", "Alt"}, {0x39, "Space", "Space"}, {0x3A, "CapsLock", "Caps Lock"},
    {0x3B, "F1", "F1"}, {0x3C, "F2", "F2"}, {0x3D, "F3", "F3"}, {0x3E, "F4", "F4"}, {0x3F, "F5", "F5"},
    {0x40, "F6", "F6"}, {0x41, "F7", "F7"}, {0x42, "F8", "F8"}, {0x43, "F9", "F9"}, {0x44, "F10", "F10"},
    {0x45, "Pause", "Pause"}, {0x46, "ScrollLock", "Scroll Lock"}, {0x47, "Num7", "Num 7"}, {0x48, "Num8", "Num 8"},
    {0x49, "Num9", "Num 9"}, {0x4A, "NumMinus", "Num -"}, {0x4B, "Num4", "Num 4"}, {0x4C, "Num5", "Num 5"},
    {0x4D, "Num6", "Num 6"}, {0x4E, "NumPlus", "Num +"}, {0x4F, "Num1", "Num 1"}, {0x50, "Num2", "Num 2"},
    {0x51, "Num3", "Num 3"}, {0x52, "Num0", "Num 0"}, {0x53, "NumPeriod", "Num ."}, {0x56, "Oem102", nullptr},
    {0x57, "F11", "F11"}, {0x58, "F12", "F12"}, {0x9C, "NumEnter", "Num Enter"}, {0x9D, "RCtrl", "Right Ctrl"},
    {0xB5, "NumSlash", "Num /"}, {0xB7, "PrintScreen", "Print Screen"}, {0xB8, "RAlt", "Right Alt"},
    {0xC5, "NumLock", "Num Lock"}, {0xC7, "Home", "Home"}, {0xC8, "Up", "Up"}, {0xC9, "PgUp", "PgUp"},
    {0xCB, "Left", "Left"}, {0xCD, "Right", "Right"}, {0xCF, "End", "End"}, {0xD0, "Down", "Down"},
    {0xD1, "PgDn", "PgDn"}, {0xD2, "Ins", "Ins"}, {0xD3, "Del", "Del"}, {0xDB, "LWin", "Win"},
    {0xDC, "RWin", "Right Win"}, {0xDD, "Apps", "Menu"},
};

// ─── State ──────────────────────────────────────────────────────────────────

static std::vector<KeyChords> g_bound;
static std::vector<KeyChords> g_defaults;
static std::vector<KeyChords> g_remembered;
static std::array<int, static_cast<std::size_t>(Bind::count)> g_ext_index{};
// The accelerators, menu text and tooltips wait for the frame.
static bool g_apply_pending = true;
static HACCEL g_accel_table = nullptr;
static std::array<bool, 256> g_dispatch_key_down{};
static std::array<bool, 256> g_dispatch_message_taken{};

// ─── Keys ───────────────────────────────────────────────────────────────────

static const KeyName* find_key_name(uint8_t key)
{
    for (const KeyName& name : key_names) {
        if (name.key == key) return &name;
    }
    return nullptr;
}

static UINT key_to_vk(uint8_t key)
{
    const UINT code = (key & 0x80) ? (0xE000u | (key & 0x7Fu)) : key;
    return MapVirtualKeyA(code, MAPVK_VSC_TO_VK_EX);
}

static uint8_t vk_to_key(UINT vk)
{
    const UINT code = MapVirtualKeyA(vk, MAPVK_VK_TO_VSC_EX);
    if ((code & 0xFF) == 0 || (code & 0xFF) >= 0x80) return 0;
    // It leaves the E0 prefix off the navigation keys, which share their scancodes with the numpad.
    const bool extended = (code & 0xFF00) == 0xE000 || vk == VK_INSERT || vk == VK_DELETE || vk == VK_HOME ||
                          vk == VK_END || vk == VK_PRIOR || vk == VK_NEXT || (vk >= VK_LEFT && vk <= VK_DOWN);
    return static_cast<uint8_t>((code & 0x7F) | (extended ? 0x80 : 0));
}

// As RED's key system reads it (0x004B5C70)
static uint8_t message_key(LPARAM lp)
{
    const uint8_t key = static_cast<uint8_t>((lp >> 16) & 0xFF);
    return (lp & (1 << 24)) ? static_cast<uint8_t>(key + 0x80) : key;
}

static uint8_t os_mods()
{
    return (GetKeyState(VK_CONTROL) < 0 ? mod_ctrl : 0) | (GetKeyState(VK_SHIFT) < 0 ? mod_shift : 0) |
           (GetKeyState(VK_MENU) < 0 ? mod_alt : 0);
}

static uint8_t red_mods()
{
    return (g_dinput_keys[DIK_LCONTROL] || g_dinput_keys[DIK_RCONTROL] ? mod_ctrl : 0) |
           (g_dinput_keys[DIK_LSHIFT] || g_dinput_keys[DIK_RSHIFT] ? mod_shift : 0) |
           (g_dinput_keys[DIK_LMENU] || g_dinput_keys[DIK_RMENU] ? mod_alt : 0);
}

static bool is_modifier_key(uint8_t key)
{
    return key == DIK_LCONTROL || key == DIK_RCONTROL || key == DIK_LSHIFT || key == DIK_RSHIFT ||
           key == DIK_LMENU || key == DIK_RMENU || key == DIK_LWIN || key == DIK_RWIN;
}

static std::string key_display(uint8_t key)
{
    const KeyName* name = find_key_name(key);
    if (name && name->display) return name->display;
    const UINT ch = MapVirtualKeyA(key_to_vk(key), MAPVK_VK_TO_CHAR) & 0x7FFF;
    if (ch > ' ' && ch < 0x7F) {
        return std::string(1, static_cast<char>(std::toupper(static_cast<int>(ch))));
    }
    if (name) return name->token;
    char text[64] = {};
    const LONG lp = (static_cast<LONG>(key & 0x7F) << 16) | ((key & 0x80) ? (1 << 24) : 0);
    if (GetKeyNameTextA(lp, text, sizeof(text)) > 0) return text;
    return std::format("Key {:02X}", key);
}

static std::string key_token(uint8_t key)
{
    const KeyName* name = find_key_name(key);
    return name ? name->token : std::format("Sc{:02X}", key);
}

static std::optional<uint8_t> parse_key_token(std::string_view token)
{
    for (const KeyName& name : key_names) {
        if (string_iequals(token, name.token)) return name.key;
    }
    if (token.size() == 4 && string_istarts_with(token, "Sc")) {
        unsigned value = 0;
        if (std::sscanf(std::string{token.substr(2)}.c_str(), "%2x", &value) == 1 && value > 0 && value < 0x100) {
            return static_cast<uint8_t>(value);
        }
    }
    return std::nullopt;
}

static std::string mods_prefix(uint8_t mods)
{
    std::string text;
    if (mods & mod_ctrl) {
        text += "Ctrl+";
    }
    if (mods & mod_shift) {
        text += "Shift+";
    }
    if (mods & mod_alt) {
        text += "Alt+";
    }
    return text;
}

static std::string chord_display(const KeyChord& c)
{
    return c.empty() ? std::string{} : mods_prefix(c.mods) + key_display(c.key);
}

static std::string chord_token(const KeyChord& c)
{
    return mods_prefix(c.mods) + key_token(c.key);
}

static std::optional<KeyChord> parse_chord(std::string_view text)
{
    const std::vector<std::string_view> parts = string_split(text, '+');
    if (parts.empty()) return std::nullopt;
    KeyChord c;
    for (std::size_t i = 0; i + 1 < parts.size(); i++) {
        const std::string_view part = trim(parts[i]);
        if (string_iequals(part, "Ctrl")) {
            c.mods |= mod_ctrl;
        }
        else if (string_iequals(part, "Shift")) {
            c.mods |= mod_shift;
        }
        else if (string_iequals(part, "Alt")) {
            c.mods |= mod_alt;
        }
        else {
            return std::nullopt;
        }
    }
    const auto key = parse_key_token(trim(parts.back()));
    if (!key) return std::nullopt;
    c.key = *key;
    return c;
}

static KeyChord code_chord(int code)
{
    const auto mods = static_cast<uint8_t>(((code & queue_ctrl) ? mod_ctrl : 0) |
                                           ((code & queue_shift) ? mod_shift : 0) | ((code & queue_alt) ? mod_alt : 0));
    return {static_cast<uint8_t>(code & 0xFF), mods};
}

// A key that types into a text field, so a menu command on it goes through the dispatcher (which leaves typing
// alone) instead of the accelerator table.
static bool is_typing_chord(const KeyChord& c)
{
    if (c.mods & (mod_ctrl | mod_alt)) return false;
    const UINT ch = MapVirtualKeyA(key_to_vk(c.key), MAPVK_VK_TO_CHAR) & 0x7FFF;
    if (ch >= ' ') return true;
    switch (c.key) {
        // Backspace, Home, End and the arrows and page keys move or delete in a text field.
        case DIK_BACK:
        case DIK_HOME:
        case DIK_END:
        case DIK_UP:
        case DIK_DOWN:
        case DIK_LEFT:
        case DIK_RIGHT:
        case DIK_PRIOR:
        case DIK_NEXT:
            return true;
        case DIK_DELETE:
            return !(c.mods & mod_shift);
        default:
            return false;
    }
}

// ─── Actions ────────────────────────────────────────────────────────────────

static Scope scope_of(Mech mech)
{
    switch (mech) {
        case Mech::accel:
        case Mech::gizmo:
            return Scope::frame;
        case Mech::uv_press:
        case Mech::uv_nudge:
        case Mech::uv_hold:
        case Mech::uv_alpine:
            return Scope::uv;
        case Mech::terrain:
            return Scope::terrain;
        case Mech::fly:
            return Scope::fly;
        default:
            return Scope::view;
    }
}

// Read from the key state, so the key counts whatever the modifiers.
static bool is_key_state(Mech mech)
{
    return mech == Mech::view_hold || mech == Mech::pivot_hold || mech == Mech::camera || mech == Mech::terrain ||
           mech == Mech::fly;
}

// Runs from the GetMessage hook or the idle tick, not the accelerator table.
static bool is_dispatched(const Action& a, const KeyChord& c)
{
    return a.mech == Mech::gizmo || (a.mech == Mech::accel && is_typing_chord(c));
}

static KeyChord default_chord(const KeyDef& def)
{
    if (!def.key) return {};
    if (!def.vk) return {def.key, def.mods};
    const uint8_t key = vk_to_key(def.key);
    return key ? KeyChord{key, def.mods} : KeyChord{};
}

static void init_tables()
{
    if (!g_defaults.empty()) return;
    g_ext_index.fill(-1);
    for (int i = 0; i < action_count; i++) {
        const Action& a = actions[i];
        g_defaults.push_back({default_chord(a.defaults[0]), default_chord(a.defaults[1])});
        if (a.ext != no_ext) {
            g_ext_index[a.ext] = i;
        }
    }
    g_bound = g_defaults;
}

static const Action* ext_action(Bind b, int* index = nullptr)
{
    init_tables();
    const int i = g_ext_index[static_cast<int>(b)];
    if (index) {
        *index = i;
    }
    return i >= 0 ? &actions[i] : nullptr;
}

static const KeyChord& first_chord(int i)
{
    return g_bound[i][0].empty() ? g_bound[i][1] : g_bound[i][0];
}

static int find_action(std::string_view id)
{
    for (int i = 0; i < action_count; i++) {
        if (id == actions[i].id) return i;
    }
    return -1;
}

static bool action_bound_to(int i, const KeyChord& c)
{
    return !c.empty() && (g_bound[i][0] == c || g_bound[i][1] == c);
}

static bool action_key_down(int i)
{
    for (const KeyChord& c : g_bound[i]) {
        if (!c.empty() && g_dinput_keys[c.key]) return true;
    }
    return false;
}

static std::string where_text(const Action& a)
{
    switch (scope_of(a.mech)) {
        case Scope::frame:
            return "Everywhere";
        case Scope::uv:
            return "UV Unwrap";
        case Scope::terrain:
            return "Terrain Tools";
        case Scope::fly:
            return "3D view, while flying (Modern)";
        case Scope::view:
            break;
    }
    std::string text = a.mech == Mech::view_nudge   ? "Views, while transforming"
                       : a.mech == Mech::view_alpine ? "Views (Modern)"
                                                     : "Views";
    if (a.modes != m_all) {
        std::string modes;
        for (int m = 0; m < static_cast<int>(std::size(mode_names)); m++) {
            if (a.modes & (1 << m)) {
                modes += modes.empty() ? "" : ", ";
                modes += mode_names[m];
            }
        }
        text += ": " + modes;
    }
    return text;
}

// The chords a UV nudge answers: its own, and with Shift added.
static std::array<KeyChord, 2> uv_variants(const Action& a, const KeyChord& c)
{
    if (a.mech == Mech::uv_nudge && !(c.mods & mod_shift)) {
        return {c, KeyChord{c.key, static_cast<uint8_t>(c.mods | mod_shift)}};
    }
    return {c, c};
}

// Both would act on one key press (or one held key), or one would keep the key from the other.
static bool chords_conflict(const Action& a, const KeyChord& ca, const Action& b, const KeyChord& cb)
{
    if (ca.empty() || cb.empty()) return false;
    const Scope sa = scope_of(a.mech), sb = scope_of(b.mech);
    // While flying every other key is kept from RED, and the fly keys do nothing otherwise.
    if (sa == Scope::fly || sb == Scope::fly) return sa == sb && ca.key == cb.key;
    // Terrain Tools' keys take precedence over the views' queued keys only (bindings_view_key), not over the frame's
    // keys or the keys the views and camera read as held.
    if (sa == Scope::terrain || sb == Scope::terrain) {
        const Action& o = sa == Scope::terrain ? b : a;
        return ca.key == cb.key && (scope_of(o.mech) == Scope::terrain || scope_of(o.mech) == Scope::frame ||
                                    is_key_state(o.mech));
    }
    if (sa == Scope::frame && sb == Scope::frame) return ca == cb;
    if (sa == Scope::frame || sb == Scope::frame) {
        const bool a_frame = sa == Scope::frame;
        const KeyChord& cf = a_frame ? ca : cb;
        const Action& o = a_frame ? b : a;
        const KeyChord& co = a_frame ? cb : ca;
        // UV Unwrap is modal: the frame and its keys are disabled while it is open.
        if (scope_of(o.mech) == Scope::uv) return false;
        // The camera reads its keys with any modifier, but Ctrl+Back never moves it (0x0040156A); stock's hold keys
        // stop only for Ctrl or Shift (0x0047BA70).
        if (is_key_state(o.mech)) {
            const bool camera_reads = o.mech == Mech::camera && !(o.value == DIK_Z && (cf.mods & mod_ctrl));
            const bool hold_reads = o.mech == Mech::view_hold && !(cf.mods & (mod_ctrl | mod_shift));
            return cf.key == co.key && (cf.mods == 0 || camera_reads || hold_reads);
        }
        return cf == co;
    }
    if (sa != sb) return false;
    if (sa == Scope::uv) {
        for (const KeyChord& va : uv_variants(a, ca)) {
            for (const KeyChord& vb : uv_variants(b, cb)) {
                if (va == vb) return true;
            }
        }
        return false;
    }
    if (!(a.modes & b.modes)) return false;
    const bool ka = is_key_state(a.mech), kb = is_key_state(b.mech);
    if (!ka && !kb) return ca == cb;
    if (ka && kb) return ca.key == cb.key;
    // Stock skips its hold keys while Ctrl or Shift is held; the camera reads its keys with any modifier.
    const Action& held = ka ? a : b;
    const KeyChord& press = ka ? cb : ca;
    if (ca.key != cb.key) return false;
    return held.mech == Mech::camera || press.mods == 0;
}

static std::vector<Clash> find_clashes(int i, const KeyChord& c, const std::vector<KeyChords>& bound)
{
    std::vector<Clash> clashes;
    for (int j = 0; j < action_count; j++) {
        if (j == i) continue;
        for (int s = 0; s < 2; s++) {
            if (chords_conflict(actions[i], c, actions[j], bound[j][s])) {
                clashes.push_back({j, s});
            }
        }
    }
    return clashes;
}

// Why the key can't go on the action, or empty.
// A numpad key that is an arrow or page key with NumLock off, which a virtual key can't tell apart from that key.
static bool is_numlock_dependent(uint8_t key)
{
    return key >= DIK_NUMPAD7 && key <= DIK_DECIMAL && key != DIK_SUBTRACT && key != DIK_ADD;
}

// Ctrl+Alt is AltGr on some layouts, which types a character.
static bool types_with_altgr(const KeyChord& c)
{
    if ((c.mods & (mod_ctrl | mod_alt)) != (mod_ctrl | mod_alt)) return false;
    BYTE state[256] = {};
    state[VK_CONTROL] = state[VK_MENU] = 0x80;
    if (c.mods & mod_shift) {
        state[VK_SHIFT] = 0x80;
    }
    wchar_t text[4] = {};
    // Flag 4 keeps the keyboard's dead key state.
    const int count = ToUnicodeEx(key_to_vk(c.key), c.key, state, text, 4, 4, GetKeyboardLayout(0));
    return count < 0 || (count > 0 && text[0] >= L' ');
}

// `layout`: also the rules that depend on the keyboard layout, which a file saved under another layout may break.
static std::string refuse_reason(const Action& a, const KeyChord& c, bool layout = true)
{
    if (c.key == DIK_ESCAPE || c.key == DIK_RETURN) return "Esc and Enter can't be bound.";
    if (is_modifier_key(c.key)) return "Ctrl, Shift, Alt and Win work only with another key.";
    if (c.key == DIK_F4 && (c.mods & mod_alt)) return "Alt+F4 closes the editor.";
    const UINT vk_code = key_to_vk(c.key);
    if (layout && (c.mods & mod_alt) && !(c.mods & mod_ctrl) &&
        ((vk_code >= 'A' && vk_code <= 'Z') || (vk_code >= '0' && vk_code <= '9'))) {
        return "Alt with a letter or digit opens the menus.";
    }
    const Scope scope = scope_of(a.mech);
    if (is_key_state(a.mech) && c.mods) return "This action takes a key without Ctrl, Shift or Alt.";
    if ((scope == Scope::view || scope == Scope::uv) && (c.mods & mod_alt)) return "This action can't use Alt.";
    if (a.mech == Mech::accel) {
        if (is_numlock_dependent(c.key) || c.key == DIK_NUMPADENTER) return "Menu commands can't use this key.";
        if (layout && types_with_altgr(c)) return "This key types a character.";
        if (layout && !is_typing_chord(c) && !vk_code) return "Menu commands can't use this key.";
    }
    if ((a.mech == Mech::pivot_hold || a.mech == Mech::fly) && is_numlock_dependent(c.key)) {
        return "This action can't use this numpad key.";
    }
    return {};
}

// ─── Applying ───────────────────────────────────────────────────────────────

static void apply_accelerators()
{
    std::vector<ACCEL> accels;
    for (int i = 0; i < action_count; i++) {
        const Action& a = actions[i];
        if (a.mech != Mech::accel) continue;
        for (const KeyChord& c : g_bound[i]) {
            if (c.empty() || is_dispatched(a, c)) continue;
            const UINT vk_code = key_to_vk(c.key);
            if (!vk_code) continue;
            const auto flags = static_cast<BYTE>(FVIRTKEY | ((c.mods & mod_ctrl) ? FCONTROL : 0) |
                                                 ((c.mods & mod_shift) ? FSHIFT : 0) | ((c.mods & mod_alt) ? FALT : 0));
            accels.push_back({flags, static_cast<WORD>(vk_code), static_cast<WORD>(a.value)});
        }
    }
    const HACCEL table =
        accels.empty() ? nullptr : CreateAcceleratorTableA(accels.data(), static_cast<int>(accels.size()));
    if (!accels.empty() && !table) {
        xlog::error("[Bindings] CreateAcceleratorTable failed: {}", GetLastError());
        return;
    }
    g_main_frame->accel_table = table;
    if (g_accel_table) {
        DestroyAcceleratorTable(g_accel_table);
    }
    g_accel_table = table;
}

static const Action* menu_action(UINT id, int* index)
{
    for (int i = 0; i < action_count; i++) {
        if (actions[i].menu_cmd == id) {
            *index = i;
            return &actions[i];
        }
    }
    return nullptr;
}

static void apply_menu_text(HMENU menu)
{
    const int count = GetMenuItemCount(menu);
    for (int pos = 0; pos < count; pos++) {
        MENUITEMINFOA info{};
        info.cbSize = sizeof(info);
        info.fMask = MIIM_ID | MIIM_SUBMENU | MIIM_FTYPE;
        if (!GetMenuItemInfoA(menu, pos, TRUE, &info)) continue;
        if (info.hSubMenu) {
            apply_menu_text(info.hSubMenu);
            continue;
        }
        int i = 0;
        if ((info.fType & MFT_SEPARATOR) || !menu_action(info.wID, &i)) continue;
        char text[256] = {};
        if (GetMenuStringA(menu, pos, text, sizeof(text), MF_BYPOSITION) <= 0) continue;
        std::string label{text};
        label = label.substr(0, label.find('\t'));
        const KeyChord& c = first_chord(i);
        if (!c.empty()) {
            label += "\t" + chord_display(c);
        }
        MENUITEMINFOA set{};
        set.cbSize = sizeof(set);
        set.fMask = MIIM_STRING;
        set.dwTypeData = label.data();
        SetMenuItemInfoA(menu, pos, TRUE, &set);
    }
}

static void apply_now()
{
    const HWND frame = GetMainFrameHandle();
    if (!frame || !g_main_frame || !editor_main_frame_alive()) return;
    g_apply_pending = false;
    apply_accelerators();
    if (const HMENU menu = GetMenu(frame)) {
        apply_menu_text(menu);
        DrawMenuBar(frame);
    }
    gizmo_bindings_changed();
    texture_mode_bindings_changed();
}

static void bindings_changed()
{
    g_apply_pending = true;
    apply_now();
}

// ─── Dispatcher ─────────────────────────────────────────────────────────────

static int dispatched_action(const KeyChord& c)
{
    for (int i = 0; i < action_count; i++) {
        if (action_bound_to(i, c) && is_dispatched(actions[i], c)) return i;
    }
    return -1;
}

static void run_dispatched(int i)
{
    const Action& a = actions[i];
    if (a.mech == Mech::gizmo) {
        gizmo_run_hotkey(a.value);
    }
    else if (const HWND frame = GetMainFrameHandle()) {
        // As an accelerator sends it, so MFC checks the command is enabled first
        PostMessageA(frame, WM_COMMAND, MAKEWPARAM(a.value, 1), 0);
    }
}

// Typed keys belong to edit controls (an editable combo's text box is one), rich edits and combo boxes (a drop-down
// list selects by typed character), so no frame key takes them there. A tree or list box gets the frame key instead,
// its type-ahead losing the key (bindings_take_key_message).
static bool typing_in(HWND hwnd)
{
    char cls[32] = {};
    if (!hwnd || !GetClassNameA(hwnd, cls, sizeof(cls))) return false;
    return _stricmp(cls, "Edit") == 0 || _strnicmp(cls, "RichEdit", 8) == 0 || _stricmp(cls, "ComboBox") == 0 ||
           _stricmp(cls, "ComboLBox") == 0;
}

// A key message may run a frame key with a control focused (a focused view reads RED's key state instead, in
// bindings_idle), or with no usable focus at all, as when a clicked button disabled itself: the active window then
// gets the key as WM_SYSKEYDOWN with Alt up (lParam bit 29 clear).
static bool message_may_dispatch(const MSG& msg)
{
    const HWND focus = GetFocus();
    if (msg.message == WM_SYSKEYDOWN && !(msg.lParam & (1 << 29))) {
        const bool unfocused = !focus || !IsWindowEnabled(focus);
        return unfocused && bindings_keys_usable(msg.hwnd);
    }
    return !bindings_focus_on_views() && bindings_keys_usable(focus);
}

// ─── Stock key hooks ────────────────────────────────────────────────────────

static int view_hold_action(int stock_key)
{
    for (int i = 0; i < action_count; i++) {
        if (actions[i].mech == Mech::view_hold && actions[i].value == stock_key) return i;
    }
    return -1;
}

// The view's hold keys (0x0047BA70) and the camera's check of the Scale key (0x004014B0)
static CallHook<char(int)> view_hold_key_hook{
    {0x0047BB39, 0x0047BB5C, 0x0047BB83, 0x0047BBA6, 0x0047BBCD, 0x0047BBFD, 0x0047BC26, 0x00401621, 0x004019EC},
    [](int key) -> char {
        init_tables();
        const int i = view_hold_action(key);
        return i >= 0 ? action_key_down(i) : view_hold_key_hook.call_target(key);
    },
};

// The camera's movement keys: each bound key's share of the frame it was down, the largest of them. Every key is
// read, as a read also restarts the key's count.
static CallHook<float(int)> camera_key_hook{
    {0x0040156A, 0x0040159A, 0x004015A5, 0x004015CA, 0x004015D8, 0x004015FD, 0x00401608, 0x0040174E,
     0x00401759, 0x00401798, 0x004017A3, 0x004017E2, 0x004017ED, 0x004018F3, 0x004018FE, 0x0040190D,
     0x0040191B, 0x0040195F, 0x0040196A, 0x00401979, 0x00401984, 0x004019C8, 0x004019D3},
    [](int key) -> float {
        init_tables();
        for (int i = 0; i < action_count; i++) {
            if (actions[i].mech != Mech::camera || actions[i].value != key) continue;
            float scale = 0.0f;
            for (const KeyChord& c : g_bound[i]) {
                if (!c.empty()) {
                    scale = std::max(scale, camera_key_hook.call_target(c.key));
                }
            }
            return scale;
        }
        return camera_key_hook.call_target(key);
    },
};

static int uv_action_starting(int code)
{
    for (int i = 0; i < action_count; i++) {
        if (actions[i].mech == Mech::uv_hold && actions[i].value == code) return i;
    }
    return -1;
}

// UV Unwrap's key up (0x00474D00) ends a Move, Rotate or Scale drag once its key is up; Ctrl+S's drag mode ends with
// the S check too.
static CallHook<char(int)> uv_hold_key_hook{
    0x00474D7A,
    [](int key) -> char {
        init_tables();
        int code = key;
        if (key == DIK_S && uv_unwrap_drag_mode == UV_UNWRAP_DRAG_DECAL_SCALE_CTRL) {
            code = 0x401F;
        }
        const int i = uv_action_starting(code);
        return i >= 0 ? action_key_down(i) : uv_hold_key_hook.call_target(key);
    },
};

static int uv_key(int code)
{
    if (!code || (code & queue_grave)) return code;
    init_tables();
    const KeyChord c = code_chord(code);
    bool owned = false;
    for (int i = 0; i < action_count; i++) {
        const Action& a = actions[i];
        if (scope_of(a.mech) != Scope::uv) continue;
        for (const KeyChord& bound : g_bound[i]) {
            if (bound.empty()) continue;
            const auto variants = uv_variants(a, bound);
            if (variants[0] == c) {
                return a.mech == Mech::uv_alpine ? 0 : a.value;
            }
            if (variants[1] == c) {
                return a.value | queue_shift;
            }
        }
        if (a.mech != Mech::uv_alpine) {
            owned = owned || a.value == code || (a.mech == Mech::uv_nudge && (a.value | queue_shift) == code);
        }
    }
    return owned ? 0 : code;
}

// UV Unwrap's WM_KEYDOWN reads its key here (0x00474690)
static CallHook<int()> uv_key_hook{
    0x004746D3,
    []() { return uv_key(uv_key_hook.call_target()); },
};

// ─── Preferences page ───────────────────────────────────────────────────────

static LRESULT CALLBACK capture_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR id, DWORD_PTR data)
{
    switch (msg) {
        case WM_GETDLGCODE:
            return DLGC_WANTALLKEYS;
        case WM_KEYDOWN:
        case WM_SYSKEYDOWN: {
            const uint8_t key = message_key(lp);
            if (is_modifier_key(key) || wp == VK_SHIFT || wp == VK_CONTROL || wp == VK_MENU) return 0;
            const HWND dlg = GetParent(hwnd);
            if (key == DIK_ESCAPE && !os_mods()) {
                EndDialog(dlg, IDCANCEL);
                return 0;
            }
            reinterpret_cast<CaptureState*>(data)->chord = {key, os_mods()};
            EndDialog(dlg, IDOK);
            return 0;
        }
        case WM_CHAR:
        case WM_SYSCHAR:
        case WM_KEYUP:
        case WM_SYSKEYUP:
            return 0;
        case WM_NCDESTROY:
            RemoveWindowSubclass(hwnd, capture_proc, id);
            break;
    }
    return DefSubclassProc(hwnd, msg, wp, lp);
}

static INT_PTR CALLBACK capture_dialog_proc(HWND hdlg, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_INITDIALOG) {
        auto* state = reinterpret_cast<CaptureState*>(lp);
        const HWND key = GetDlgItem(hdlg, IDC_BIND_CAPTURE_KEY);
        SetWindowTextA(key, state->prompt.c_str());
        SetWindowSubclass(key, capture_proc, 1, reinterpret_cast<DWORD_PTR>(state));
        SetFocus(key);
        return FALSE;
    }
    if (msg == WM_COMMAND && LOWORD(wp) == IDCANCEL) {
        EndDialog(hdlg, IDCANCEL);
        return TRUE;
    }
    return FALSE;
}

static std::optional<KeyChord> capture_chord(HWND parent, const Action& a)
{
    CaptureState state{std::format("Press a key for {}.\nEsc cancels.", a.label), {}};
    const INT_PTR result =
        DialogBoxParamA(reinterpret_cast<HINSTANCE>(&__ImageBase), MAKEINTRESOURCEA(IDD_ALPINE_BIND_CAPTURE), parent,
                        capture_dialog_proc, reinterpret_cast<LPARAM>(&state));
    if (result != IDOK || state.chord.empty()) return std::nullopt;
    return state.chord;
}

static std::string clash_list(const std::vector<Clash>& clashes)
{
    std::string text;
    for (const Clash& clash : clashes) {
        const std::string item = std::format("{} ({})", actions[clash.action].label, where_text(actions[clash.action]));
        if (text.find(item) != std::string::npos) continue;
        text += text.empty() ? "" : ", ";
        text += item;
    }
    return text;
}

static void compact(KeyChords& chords)
{
    if (chords[0].empty() && !chords[1].empty()) {
        std::swap(chords[0], chords[1]);
    }
    if (chords[0] == chords[1]) {
        chords[1] = {};
    }
}

static void remove_clashes(const std::vector<Clash>& clashes)
{
    for (const Clash& clash : clashes) {
        g_bound[clash.action][clash.slot] = {};
    }
    for (const Clash& clash : clashes) {
        compact(g_bound[clash.action]);
    }
}

static int selected_action(HWND list)
{
    const int item = static_cast<int>(SendMessageA(list, LVM_GETNEXTITEM, static_cast<WPARAM>(-1), LVNI_SELECTED));
    if (item < 0) return -1;
    LVITEMA lvi{};
    lvi.mask = LVIF_PARAM;
    lvi.iItem = item;
    SendMessageA(list, LVM_GETITEMA, 0, reinterpret_cast<LPARAM>(&lvi));
    return static_cast<int>(lvi.lParam);
}

static void update_buttons(HWND hdlg)
{
    const bool selected = selected_action(GetDlgItem(hdlg, IDC_BIND_LIST)) >= 0;
    for (int id : {IDC_BIND_SET1, IDC_BIND_SET2, IDC_BIND_CLEAR, IDC_BIND_RESET}) {
        EnableWindow(GetDlgItem(hdlg, id), selected);
    }
}

static void set_cell(HWND list, int item, int column, const std::string& text)
{
    LVITEMA lvi{};
    lvi.iSubItem = column;
    lvi.pszText = const_cast<char*>(text.c_str());
    SendMessageA(list, LVM_SETITEMTEXTA, item, reinterpret_cast<LPARAM>(&lvi));
}

static void fill_list(HWND hdlg)
{
    const HWND list = GetDlgItem(hdlg, IDC_BIND_LIST);
    const int keep = selected_action(list);
    char search[128] = {};
    GetDlgItemTextA(hdlg, IDC_BIND_SEARCH, search, sizeof(search));
    const std::string_view query = trim(search);
    const LRESULT cat = SendDlgItemMessageA(hdlg, IDC_BIND_CATEGORY, CB_GETCURSEL, 0, 0);

    SendMessageA(list, WM_SETREDRAW, FALSE, 0);
    SendMessageA(list, LVM_DELETEALLITEMS, 0, 0);
    int row = 0;
    for (int i = 0; i < action_count; i++) {
        const Action& a = actions[i];
        if (cat > 0 && static_cast<int>(a.cat) != cat - 1) continue;
        const std::string key1 = chord_display(g_bound[i][0]);
        const std::string key2 = chord_display(g_bound[i][1]);
        if (!query.empty() && !string_icontains(a.label, query) && !string_icontains(key1, query) &&
            !string_icontains(key2, query) && !string_icontains(cat_names[static_cast<int>(a.cat)], query)) {
            continue;
        }
        const bool changed = g_bound[i] != g_defaults[i];
        const std::string label = changed ? std::string{a.label} + " *" : std::string{a.label};
        LVITEMA lvi{};
        lvi.mask = LVIF_TEXT | LVIF_PARAM;
        lvi.iItem = row;
        lvi.pszText = const_cast<char*>(label.c_str());
        lvi.lParam = i;
        const int item = static_cast<int>(SendMessageA(list, LVM_INSERTITEMA, 0, reinterpret_cast<LPARAM>(&lvi)));
        set_cell(list, item, 1, key1);
        set_cell(list, item, 2, key2);
        set_cell(list, item, 3, where_text(a));
        if (i == keep) {
            ListView_SetItemState(list, item, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
            ListView_EnsureVisible(list, item, FALSE);
        }
        row++;
    }
    SendMessageA(list, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(list, nullptr, TRUE);
    update_buttons(hdlg);
}

static void set_key(HWND hdlg, int i, int slot)
{
    const Action& a = actions[i];
    const auto chord = capture_chord(hdlg, a);
    if (!chord) return;
    if (const std::string reason = refuse_reason(a, *chord); !reason.empty()) {
        MessageBoxA(hdlg, reason.c_str(), "Bindings", MB_OK | MB_ICONWARNING);
        return;
    }
    const std::vector<Clash> clashes = find_clashes(i, *chord, g_bound);
    if (!clashes.empty()) {
        const std::string text = std::format("{} is already bound to {}.\nBind it to {} instead?",
                                             chord_display(*chord), clash_list(clashes), a.label);
        if (MessageBoxA(hdlg, text.c_str(), "Bindings", MB_YESNO | MB_ICONQUESTION) != IDYES) return;
        remove_clashes(clashes);
    }
    g_bound[i][slot] = *chord;
    if (g_bound[i][1 - slot] == *chord) {
        g_bound[i][1 - slot] = {};
    }
    compact(g_bound[i]);
    bindings_changed();
    fill_list(hdlg);
}

static void reset_action(HWND hdlg, int i)
{
    std::vector<Clash> clashes;
    for (const KeyChord& c : g_defaults[i]) {
        for (const Clash& clash : find_clashes(i, c, g_bound)) {
            clashes.push_back(clash);
        }
    }
    if (!clashes.empty()) {
        const std::string text = std::format("{}'s default keys are bound to {}.\nReset it anyway?",
                                             actions[i].label, clash_list(clashes));
        if (MessageBoxA(hdlg, text.c_str(), "Bindings", MB_YESNO | MB_ICONQUESTION) != IDYES) return;
        remove_clashes(clashes);
    }
    g_bound[i] = g_defaults[i];
    bindings_changed();
    fill_list(hdlg);
}

static void init_page(HWND hdlg)
{
    init_tables();
    const HWND list = GetDlgItem(hdlg, IDC_BIND_LIST);
    SendMessageA(list, LVM_SETEXTENDEDLISTVIEWSTYLE, LVS_EX_FULLROWSELECT, LVS_EX_FULLROWSELECT);
    RECT rect;
    GetClientRect(list, &rect);
    const int width = rect.right - rect.left - GetSystemMetrics(SM_CXVSCROLL);
    const std::pair<const char*, int> columns[] = {
        {"Action", width * 40 / 100}, {"Key", width * 17 / 100}, {"Key 2", width * 17 / 100},
        {"Where", width - width * 74 / 100},
    };
    for (int c = 0; c < static_cast<int>(std::size(columns)); c++) {
        LVCOLUMNA col{};
        col.mask = LVCF_TEXT | LVCF_WIDTH;
        col.pszText = const_cast<char*>(columns[c].first);
        col.cx = columns[c].second;
        SendMessageA(list, LVM_INSERTCOLUMNA, c, reinterpret_cast<LPARAM>(&col));
    }
    const HWND cat = GetDlgItem(hdlg, IDC_BIND_CATEGORY);
    SendMessageA(cat, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>("All"));
    for (const char* name : cat_names) {
        SendMessageA(cat, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(name));
    }
    SendMessageA(cat, CB_SETCURSEL, 0, 0);
    fill_list(hdlg);
}

// ─── Exports ────────────────────────────────────────────────────────────────

bool bindings_is_modifier_key(uint8_t key)
{
    return is_modifier_key(key);
}

bool bindings_key_down(Bind action)
{
    int i = 0;
    return ext_action(action, &i) && action_key_down(i);
}

bool bindings_message_matches(Bind action, const MSG& msg)
{
    int i = 0;
    const Action* a = ext_action(action, &i);
    if (!a) return false;
    const uint8_t mods = os_mods();
    for (const KeyChord& c : g_bound[i]) {
        if (c.empty() || c.mods != mods) continue;
        if (a->mech == Mech::accel ? key_to_vk(c.key) == msg.wParam : c.key == message_key(msg.lParam)) return true;
    }
    return false;
}

bool bindings_message_has_key(Bind action, const MSG& msg)
{
    int i = 0;
    if (!ext_action(action, &i)) return false;
    const uint8_t key = message_key(msg.lParam);
    return std::any_of(g_bound[i].begin(), g_bound[i].end(),
                       [&](const KeyChord& c) { return !c.empty() && c.key == key; });
}

bool bindings_async_held(Bind action)
{
    int i = 0;
    if (!ext_action(action, &i)) return false;
    for (const KeyChord& c : g_bound[i]) {
        if (!c.empty() && (GetAsyncKeyState(static_cast<int>(key_to_vk(c.key))) & 0x8000)) return true;
    }
    return false;
}

std::string bindings_chord_text(Bind action)
{
    int i = 0;
    if (!ext_action(action, &i)) return {};
    return chord_display(first_chord(i));
}

void bindings_label_uv_unwrap(HWND dlg)
{
    init_tables();
    // Stock's control ids (IDD_UV_UNWRAP)
    const std::pair<int, const char*> buttons[] = {
        {1425, "uv.grid_snap"}, {1426, "uv.flip_v"}, {1427, "uv.flip_h"},  {1428, "uv.align_v"},
        {1429, "uv.align_h"},   {1436, "uv.decal_uvs"}, {1437, "uv.texture_uvs"}, {1515, "uv.print"},
        {IDC_UV_SELECT_ALL, "uv.select_all"},
    };
    for (const auto& [id, action] : buttons) {
        const HWND button = GetDlgItem(dlg, id);
        const int i = find_action(action);
        char text[64] = {};
        if (!button || i < 0 || !GetWindowTextA(button, text, sizeof(text))) continue;
        std::string label{text};
        label = std::string{trim(label.substr(0, label.find('(')))};
        if (const std::string key = chord_display(first_chord(i)); !key.empty()) {
            label += " (" + key + ")";
        }
        SetWindowTextA(button, label.c_str());
    }
    // The hints have no id: they are found by their stock text.
    EnumChildWindows(
        dlg,
        [](HWND child, LPARAM) -> BOOL {
            const std::tuple<const char*, const char*, const char*, const char*> hints[] = {
                {"Hold M = Move Mode", "uv.move", "Hold {} = Move Mode", "Move Mode: no key"},
                {"Hold R = Rotate Mode", "uv.rotate", "Hold {} = Rotate Mode", "Rotate Mode: no key"},
                {"Hold S = Scale Mode", "uv.scale", "Hold {} = Scale Mode", "Scale Mode: no key"},
                {"Shift+S = Non-Uniform Scaling", "uv.non_uniform_scaling", "{} = Non-Uniform Scaling",
                 "Non-Uniform Scaling: no key"},
            };
            char text[64] = {};
            GetWindowTextA(child, text, sizeof(text));
            for (const auto& [stock, action, bound, unbound] : hints) {
                const int i = find_action(action);
                if (i < 0 || std::strcmp(text, stock) != 0) continue;
                const std::string key = chord_display(first_chord(i));
                const std::string label = key.empty() ? std::string{unbound} : string_replace(bound, "{}", key);
                SetWindowTextA(child, label.c_str());
            }
            return TRUE;
        },
        0);
}

bool editor_transform_key_held()
{
    for (Bind b : {Bind::view_move, Bind::view_move_axis, Bind::view_rotate, Bind::view_rotate_axis, Bind::view_scale,
                   Bind::view_place}) {
        if (bindings_key_down(b)) return true;
    }
    return false;
}

bool bindings_focus_on_views()
{
    const HWND focus = GetFocus();
    if (focus && focus == GetMainFrameHandle()) return true;
    for (int i = 0; focus && i < editor_num_views; i++) {
        if (editor_view_hwnd(editor_view_at(i)) == focus) return true;
    }
    return false;
}

bool bindings_keys_usable(HWND focus)
{
    const HWND main = GetMainFrameHandle();
    const HWND front = GetForegroundWindow();
    GUITHREADINFO gui{};
    gui.cbSize = sizeof(gui);
    if (GetGUIThreadInfo(GetCurrentThreadId(), &gui) &&
        (gui.flags & (GUI_INMENUMODE | GUI_POPUPMENUMODE | GUI_SYSTEMMENUMODE))) {
        return false;
    }
    return main && IsWindowEnabled(main) && front && GetAncestor(front, GA_ROOTOWNER) == main && focus &&
           GetAncestor(focus, GA_ROOTOWNER) == main && !typing_in(focus);
}

bool bindings_take_key_message(const MSG& msg)
{
    init_tables();
    const uint8_t key = message_key(msg.lParam);
    if (msg.message == WM_KEYUP || msg.message == WM_SYSKEYUP) {
        g_dispatch_message_taken[key] = false;
        return false;
    }
    if (msg.message != WM_KEYDOWN && msg.message != WM_SYSKEYDOWN) return false;
    if (!(msg.lParam & (1 << 30))) {
        const int i = dispatched_action({key, os_mods()});
        g_dispatch_message_taken[key] = i >= 0 && message_may_dispatch(msg);
        if (g_dispatch_message_taken[key]) {
            try {
                run_dispatched(i);
            }
            catch (const std::exception& e) {
                xlog::error("[Bindings] {}: {}", actions[i].id, e.what());
            }
        }
    }
    // Dropping the key down also drops the WM_CHAR TranslateMessage would make of it.
    return g_dispatch_message_taken[key];
}

void bindings_idle()
{
    init_tables();
    if (g_apply_pending) {
        apply_now();
    }
    // A focused view gets its keys as RED's key state rather than through the dispatcher's message hook.
    const bool usable = bindings_focus_on_views() && bindings_keys_usable(GetFocus());
    const uint8_t mods = red_mods();
    for (int key = 1; key < 256; key++) {
        const bool down = g_dinput_keys[key] != 0;
        const bool pressed = down && !g_dispatch_key_down[key];
        g_dispatch_key_down[key] = down;
        if (!pressed || !usable || is_modifier_key(static_cast<uint8_t>(key))) continue;
        const int i = dispatched_action({static_cast<uint8_t>(key), mods});
        if (i >= 0) {
            run_dispatched(i);
        }
    }
}

int bindings_view_key(int code)
{
    if (!code || (code & queue_grave)) return code;
    init_tables();
    const KeyChord c = code_chord(code);
    if (terrain_paint_active()) {
        for (Bind b : {Bind::terrain_radius_down, Bind::terrain_radius_up}) {
            int i = 0;
            if (!ext_action(b, &i)) continue;
            for (const KeyChord& t : g_bound[i]) {
                if (!t.empty() && t.key == c.key) return 0;
            }
        }
    }
    const CDedLevel* level = CDedLevel::Get();
    const int mode = level ? 1 << static_cast<int>(level->edit_mode) : 0;
    bool owned = false;
    for (int i = 0; i < action_count; i++) {
        const Action& a = actions[i];
        const Scope scope = scope_of(a.mech);
        if (scope == Scope::frame && action_bound_to(i, c)) return 0;
        if (scope != Scope::view) continue;
        const bool press = a.mech == Mech::view_press || a.mech == Mech::view_nudge;
        if ((a.modes & mode) && action_bound_to(i, c)) {
            if (a.mech == Mech::view_alpine) {
                modern_camera_frame_selection();
            }
            return press ? a.value : 0;
        }
        // A key bound to a press of other edit modes does nothing here, rather than what stock gives its code.
        owned = owned || (press && (a.value == code || action_bound_to(i, c)));
    }
    return owned ? 0 : code;
}

void bindings_load(std::unordered_map<std::string, std::string>& values)
{
    init_tables();
    g_bound = g_defaults;
    constexpr std::string_view prefix = "Bind.";
    std::vector<bool> loaded(action_count, false);
    for (int i = 0; i < action_count; i++) {
        const auto it = values.find(std::string{prefix} + actions[i].id);
        if (it == values.end()) continue;
        KeyChords chords{};
        bool ok = true;
        int slot = 0;
        if (!string_iequals(trim(it->second), "none")) {
            for (std::string_view part : string_split(it->second, ',')) {
                part = trim(part);
                if (part.empty() || string_iequals(part, "none")) continue;
                const auto chord = parse_chord(part);
                if (!chord || slot >= 2 || !refuse_reason(actions[i], *chord, false).empty()) {
                    ok = false;
                    break;
                }
                chords[slot++] = *chord;
            }
        }
        if (!ok) {
            xlog::warn("[Bindings] Ignoring {}={}; using the default keys", it->first, it->second);
            values.erase(it);
            continue;
        }
        compact(chords);
        g_bound[i] = chords;
        loaded[i] = true;
        values.erase(it);
    }
    // A key two actions would share (a hand-edited file, or an action the file predates): one the file names keeps it
    // over one it doesn't, and of two it names, the first keeps it.
    for (int i = 0; i < action_count; i++) {
        for (KeyChord& c : g_bound[i]) {
            for (const Clash& clash : find_clashes(i, c, g_bound)) {
                const int j = clash.action;
                if (j < i || (!loaded[i] && !loaded[j])) continue;
                KeyChord& lost = loaded[i] ? g_bound[j][clash.slot] : c;
                xlog::warn("[Bindings] {} is bound to {} and {}; unbinding it from {}", chord_display(lost),
                           actions[i].id, actions[j].id, loaded[i] ? actions[j].id : actions[i].id);
                lost = {};
                if (c.empty()) break;
            }
        }
    }
    for (KeyChords& chords : g_bound) {
        compact(chords);
    }
    g_apply_pending = true;
}

void bindings_write(std::ostream& out)
{
    init_tables();
    out << "\n[Bindings]\n";
    out << "; Keys are named by their place on a US keyboard. none = unbound.\n";
    for (int i = 0; i < action_count; i++) {
        std::string value;
        for (const KeyChord& c : g_bound[i]) {
            if (c.empty()) continue;
            value += value.empty() ? "" : ", ";
            value += chord_token(c);
        }
        out << "Bind." << actions[i].id << "=" << (value.empty() ? "none" : value) << "\n";
    }
}

void bindings_remember()
{
    init_tables();
    g_remembered = g_bound;
}

void bindings_restore()
{
    if (g_remembered.size() != g_bound.size() || g_remembered == g_bound) return;
    g_bound = g_remembered;
    try {
        bindings_changed();
    }
    catch (const std::exception& e) {
        xlog::error("[Bindings] restore: {}", e.what());
    }
}

INT_PTR CALLBACK bindings_page_proc(HWND hdlg, UINT msg, WPARAM wp, LPARAM lp)
{
    try {
        if (msg == WM_INITDIALOG) {
            init_page(hdlg);
            return TRUE;
        }
        if (msg == WM_NOTIFY) {
            const auto* hdr = reinterpret_cast<const NMHDR*>(lp);
            if (hdr->idFrom != IDC_BIND_LIST) return FALSE;
            if (hdr->code == LVN_ITEMCHANGED) {
                update_buttons(hdlg);
                return TRUE;
            }
            if (hdr->code == NM_DBLCLK) {
                if (const int i = selected_action(hdr->hwndFrom); i >= 0) {
                    set_key(hdlg, i, 0);
                }
                return TRUE;
            }
            return FALSE;
        }
        if (msg != WM_COMMAND) return FALSE;
        const int id = LOWORD(wp);
        if (id == IDC_BIND_SEARCH && HIWORD(wp) == EN_CHANGE) {
            fill_list(hdlg);
            return TRUE;
        }
        if (id == IDC_BIND_CATEGORY && HIWORD(wp) == CBN_SELCHANGE) {
            fill_list(hdlg);
            return TRUE;
        }
        if (HIWORD(wp) != BN_CLICKED) return FALSE;
        const int i = selected_action(GetDlgItem(hdlg, IDC_BIND_LIST));
        switch (id) {
            case IDC_BIND_SET1:
            case IDC_BIND_SET2:
                if (i >= 0) {
                    set_key(hdlg, i, id == IDC_BIND_SET1 ? 0 : 1);
                }
                return TRUE;
            case IDC_BIND_CLEAR:
                if (i >= 0) {
                    g_bound[i] = {};
                    bindings_changed();
                    fill_list(hdlg);
                }
                return TRUE;
            case IDC_BIND_RESET:
                if (i >= 0) {
                    reset_action(hdlg, i);
                }
                return TRUE;
            case IDC_BIND_RESET_ALL:
                if (MessageBoxA(hdlg, "Reset every key to its default?", "Bindings", MB_YESNO | MB_ICONQUESTION) ==
                    IDYES) {
                    g_bound = g_defaults;
                    bindings_changed();
                    fill_list(hdlg);
                }
                return TRUE;
            default:
                return FALSE;
        }
    }
    catch (const std::exception& e) {
        xlog::error("[Bindings] page: {}", e.what());
        return FALSE;
    }
}

void ApplyBindingsPatches()
{
    view_hold_key_hook.install();
    camera_key_hook.install();
    uv_key_hook.install();
    uv_hold_key_hook.install();
}
