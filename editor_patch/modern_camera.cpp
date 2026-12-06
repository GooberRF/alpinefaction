#include <windows.h>
#include <windowsx.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <exception>
#include <format>
#include <string>
#include <utility>
#include <patch_common/CallHook.h>
#include <xlog/xlog.h>
#include "bindings.h"
#include "editor_settings.h"
#include "gizmo.h"
#include "level.h"
#include "mfc_types.h"
#include "modern_camera.h"
#include "mover_path.h"
#include "terrain_paint.h"
#include "vtypes.h"

namespace
{

enum class Nav : uint8_t
{
    none,
    pending, // the press is held back until it drags (then `drag`) or comes up (a click)
    fly,
    pan,
    orbit,
};

struct Gesture
{
    Nav nav = Nav::none;
    Nav drag = Nav::none;
    ViewButton button = ViewButton::right;
    EditorViewport* view = nullptr;
    HWND hwnd = nullptr;
    ViewClick press;
    POINT press_screen{};
    bool cursor_hidden = false;
    // A fly key went down after the press: a right press starts flying on it
    bool fly_key_pressed = false;
    std::chrono::steady_clock::time_point last_tick;
    float yaw = 0.0f;
    float pitch = 0.0f;
    Vector3 pivot;
    Vector3 orbit_offset; // the camera from the pivot, in the orientation's axes
    float pan_depth = 1.0f;
};

struct CameraState
{
    Gesture gesture;
    // Keys whose presses RED was kept from (or that it was made to release), held back until they come up
    std::array<bool, 256> held_back{};
    // Alt was held during a gesture: its release must not open the menu bar
    bool alt_release_suppressed = false;
    EditorViewport* wheel_view = nullptr;
    int wheel_remainder = 0;
    bool has_orbit_pivot = false;
    Vector3 orbit_pivot;
};

} // namespace

static CameraState g_camera;

static constexpr float pi = 3.14159265f;
static constexpr float max_pitch = 89.0f * pi / 180.0f;
static constexpr float fly_fast_factor = 5.0f;
// Where nothing is under the cursor: the depth that panning and the wheel work at, and the orbit pivot's distance.
static constexpr float fallback_depth = 10.0f;
static constexpr float min_pan_depth = 0.5f;
static constexpr float hit_reach = 50000.0f;
// The wheel moves this fraction of the distance to what is under the cursor per notch, at least the minimum.
static constexpr float wheel_dolly_fraction = 0.2f;
static constexpr float min_wheel_dolly = 0.1f;
static constexpr float max_wheel_dolly_fraction = 0.8f;
static constexpr float min_wheel_dolly_standoff = 0.01f;
static constexpr float wheel_zoom_factor = 1.25f;
// 2D views: world units per pixel kept within these.
static constexpr float min_units_per_px = 1e-4f;
static constexpr float max_units_per_px = 1e4f;
// Framing: the selection's radius is at least this, and the view gets this much room around it.
static constexpr float min_frame_radius = 2.0f;
static constexpr float frame_margin = 1.2f;
// The stock view-type menu's label in a view's corner (0x0047D303)
static constexpr int view_label_width = 80;
static constexpr int view_label_height = 12;

static bool modern_scheme()
{
    return g_editor_settings.camera_scheme != 0;
}

static bool active()
{
    return g_camera.gesture.nav != Nav::none;
}

static bool is_3d(const EditorViewport& view)
{
    return view.view_type == editor_view_type_perspective;
}

static void show_status(const std::string& text)
{
    if (const HWND bar = editor_status_bar()) {
        SetWindowTextA(bar, text.c_str());
    }
}

// ─── Orientation ────────────────────────────────────────────────────────────

// Heading about world up and pitch (positive looks down), with no roll.
static Matrix3 orient_from(float yaw, float pitch)
{
    const Vector3 f{std::sin(yaw) * std::cos(pitch), -std::sin(pitch), std::cos(yaw) * std::cos(pitch)};
    const Vector3 r{std::cos(yaw), 0.0f, -std::sin(yaw)};
    return {r, cross(f, r), f};
}

static void yaw_pitch_of(const Matrix3& m, float& yaw, float& pitch)
{
    const Vector3 f = normalized(m.fvec);
    pitch = std::clamp(std::asin(std::clamp(-f.y, -1.0f, 1.0f)), -max_pitch, max_pitch);
    // Looking straight up or down the forward vector has no heading; the right vector keeps it.
    yaw = std::abs(f.y) > 0.99f ? std::atan2(-m.rvec.z, m.rvec.x) : std::atan2(f.x, f.z);
    if (!std::isfinite(yaw)) {
        yaw = 0.0f;
    }
    if (!std::isfinite(pitch)) {
        pitch = 0.0f;
    }
}

static float look_radians_per_px()
{
    const float deg = std::clamp(g_editor_settings.camera_look_sensitivity, min_camera_look_sensitivity,
                                 max_camera_look_sensitivity);
    return (std::isfinite(deg) ? deg : 0.15f) * pi / 180.0f;
}

// ─── Picking ────────────────────────────────────────────────────────────────

// How far along the ray the built level geometry is hit.
static bool level_hit_distance(CDedLevel& level, const EditorRay& ray, float& distance)
{
    if (!level.solid) return false;
    SolidRayQuery query;
    query.p0 = ray.o;
    query.dir = ray.d * hit_reach;
    query.radius = 0.0f;
    query.pos = {0.0f, 0.0f, 0.0f};
    query.orient = identity_orient;
    query.flags = SRQ_LEVEL_SOLID;
    SolidRayResult result;
    if (!level.solid->collide(query, result)) return false;
    const float t = result.t * hit_reach;
    if (!std::isfinite(t) || t < 0.0f) return false;
    distance = t;
    return true;
}

// The selected faces' corners (Face and Texture modes) or vertices (Vertex mode), else the selected brushes and
// objects.
static bool selection_bounds(CDedLevel& level, Vector3& lo, Vector3& hi)
{
    const DedEditMode mode = level.edit_mode;
    if (mode != DedEditMode::Face && mode != DedEditMode::Texture && mode != DedEditMode::Vertex) {
        return gizmo_selection_bounds(lo, hi);
    }
    lo = {INFINITY, INFINITY, INFINITY};
    hi = {-INFINITY, -INFINITY, -INFINITY};
    bool any = false;
    auto grow = [&](const Vector3& p) {
        lo = {std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z)};
        hi = {std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z)};
        any = true;
    };
    level.for_each_brush([&](BrushNode& brush) {
        const auto* solid = static_cast<GSolid*>(brush.geometry);
        if (!solid) return;
        if (mode == DedEditMode::Vertex) {
            for (int i = 0; i < solid->vertex_selection.size; i++) {
                if (const GVertex* v = solid->vertex_selection.data_ptr[i]) {
                    grow(brush.to_world(v->pos));
                }
            }
            return;
        }
        for (int i = 0; i < solid->face_selection.size; i++) {
            if (const GFace* face = solid->face_selection.data_ptr[i]) {
                for_each_face_corner(*face, [&](GFaceVertex& fv) {
                    if (fv.vertex) {
                        grow(brush.to_world(fv.vertex->pos));
                    }
                });
            }
        }
    });
    return any && is_finite(lo) && is_finite(hi);
}

// The point to orbit about: the selection's pivot, else the last orbit's pivot while it is ahead, else what is under
// the press, else a point ahead.
static Vector3 orbit_pivot(CDedLevel& level, EditorViewport& view, const EditorViewData& cam, const ViewClick& press)
{
    Vector3 pivot, lo, hi;
    if (gizmo_camera_pivot(pivot)) return pivot;
    const DedEditMode mode = level.edit_mode;
    if ((mode == DedEditMode::Face || mode == DedEditMode::Texture || mode == DedEditMode::Vertex) &&
        selection_bounds(level, lo, hi)) {
        return (lo + hi) * 0.5f;
    }
    const Vector3 f = normalized(cam.camera_orient.fvec);
    if (g_camera.has_orbit_pivot && dot(g_camera.orbit_pivot - cam.camera_pos, f) > min_pan_depth) {
        return g_camera.orbit_pivot;
    }
    view.setup_gr(0);
    const EditorRay ray = editor_screen_ray(static_cast<float>(press.x), static_cast<float>(press.y));
    float distance = 0.0f;
    if (level_hit_distance(level, ray, distance) && distance > 0.0f) return ray.o + ray.d * distance;
    return cam.camera_pos + f * fallback_depth;
}

// The depth a 3D pan moves the world at: what is under the press, else the selection's pivot while it is ahead.
static float pan_depth(CDedLevel& level, EditorViewport& view, const EditorViewData& cam, const ViewClick& press)
{
    view.setup_gr(0);
    const Vector3 f = normalized(cam.camera_orient.fvec);
    const EditorRay ray = editor_screen_ray(static_cast<float>(press.x), static_cast<float>(press.y));
    float distance = 0.0f;
    if (level_hit_distance(level, ray, distance)) {
        return std::max(distance * dot(ray.d, f), min_pan_depth);
    }
    Vector3 pivot;
    if (gizmo_camera_pivot(pivot)) {
        const float depth = dot(pivot - cam.camera_pos, f);
        if (depth > min_pan_depth && std::isfinite(depth)) return depth;
    }
    return fallback_depth;
}

// ─── Keys ───────────────────────────────────────────────────────────────────

// The scancode a view's key message feeds RED's key system (0x004B5C70).
static int message_scancode(const MSG& msg)
{
    if (msg.wParam == VK_SNAPSHOT) return 0xB7;
    const int sc = static_cast<int>((msg.lParam >> 16) & 0xFF);
    return (msg.lParam & (1 << 24)) ? sc + 0x80 : sc;
}

static bool is_fly_key(const MSG& msg)
{
    for (Bind b : {Bind::fly_forward, Bind::fly_back, Bind::fly_left, Bind::fly_right, Bind::fly_down, Bind::fly_up}) {
        if (bindings_message_has_key(b, msg)) return true;
    }
    return false;
}

// RED lets go of every key it holds but the modifiers: during a gesture its keys would run their actions, and a held
// transform key would start one. Each stays held back until it comes up.
static void release_red_keys()
{
    for (int index = 1; index < 256; index++) {
        if (!g_dinput_keys[index] || bindings_is_modifier_key(static_cast<uint8_t>(index))) continue;
        // key_process takes a scancode before the layout's remap.
        int sc = (key_layout_index(index) & 0xFF) == index ? index : 0;
        for (int raw = 1; !sc && raw < 256; raw++) {
            if ((key_layout_index(raw) & 0xFF) == index) {
                sc = raw;
            }
        }
        if (sc) {
            key_process(sc, 0, 0);
        }
        g_camera.held_back[index] = true;
    }
}

static bool any_key_held_back()
{
    return std::any_of(g_camera.held_back.begin(), g_camera.held_back.end(), [](bool b) { return b; });
}

static bool take_key_message(const MSG& msg)
{
    const int sc = message_scancode(msg);
    if (bindings_is_modifier_key(static_cast<uint8_t>(sc))) return false;
    const int index = key_layout_index(sc) & 0xFF;
    bool& held_back = g_camera.held_back[index];
    if (msg.message == WM_KEYUP || msg.message == WM_SYSKEYUP) {
        return std::exchange(held_back, false);
    }
    // A fresh press clears it too: the release can go to another window if RED loses focus while the key is held.
    if (!(msg.lParam & (1 << 30))) {
        held_back = false;
        Gesture& g = g_camera.gesture;
        if (g.nav == Nav::pending && g.drag == Nav::fly && is_fly_key(msg)) {
            g.fly_key_pressed = true;
        }
    }
    if (active()) {
        held_back = true;
    }
    return held_back;
}

// ─── Gestures ───────────────────────────────────────────────────────────────

static int button_vk(ViewButton button)
{
    // GetAsyncKeyState reads the physical buttons.
    const bool swapped = GetSystemMetrics(SM_SWAPBUTTON) != 0;
    switch (button) {
        case ViewButton::left:
            return swapped ? VK_RBUTTON : VK_LBUTTON;
        case ViewButton::right:
            return swapped ? VK_LBUTTON : VK_RBUTTON;
        default:
            return VK_MBUTTON;
    }
}

static void end_gesture()
{
    const Gesture g = std::exchange(g_camera.gesture, Gesture{});
    if (g.nav == Nav::none) return;
    if (g.cursor_hidden) {
        ShowCursor(TRUE);
    }
    if (g.hwnd && GetCapture() == g.hwnd) {
        ReleaseCapture();
    }
    if (g.nav != Nav::pending && editor_is_view(g.view)) {
        editor_view_mark_repaint(g.view);
    }
}

// The gesture can't go on: its view, the level or the capture went away, a dialog opened, or another drag began.
static bool gesture_broken()
{
    const Gesture& g = g_camera.gesture;
    const HWND main = GetMainFrameHandle();
    const CDedLevel* level = CDedLevel::Get();
    if (!level || !main || !IsWindowEnabled(main) || !editor_is_view(g.view) || !g.view->view_data ||
        GetCapture() != g.hwnd || level->transform_in_progress || gizmo_dragging() || mover_path_dragging()) {
        return true;
    }
    // A pending press always gets its release, which may give it back as a click; a release lost outside the view
    // ends a drag.
    return g.nav != Nav::pending && !(GetAsyncKeyState(button_vk(g.button)) & 0x8000);
}

static void start_nav(Nav nav)
{
    Gesture& g = g_camera.gesture;
    CDedLevel* level = CDedLevel::Get();
    EditorViewData& cam = *g.view->view_data;
    g.nav = nav;
    yaw_pitch_of(cam.camera_orient, g.yaw, g.pitch);
    if (nav == Nav::orbit) {
        g.pivot = orbit_pivot(*level, *g.view, cam, g.press);
        g_camera.orbit_pivot = g.pivot;
        g_camera.has_orbit_pivot = true;
        const Matrix3 base = orient_from(g.yaw, g.pitch);
        const Vector3 d = cam.camera_pos - g.pivot;
        g.orbit_offset = {dot(d, base.rvec), dot(d, base.uvec), dot(d, base.fvec)};
    }
    else if (nav == Nav::pan && is_3d(*g.view)) {
        g.pan_depth = pan_depth(*level, *g.view, cam, g.press);
    }
    // As stock mouse drags: the cursor hides and is put back at the press each tick, so it reappears there.
    if (!g.cursor_hidden) {
        ShowCursor(FALSE);
        g.cursor_hidden = true;
    }
}

static void fly_tick(int dx, int dy, float dt)
{
    Gesture& g = g_camera.gesture;
    EditorViewData& cam = *g.view->view_data;
    bool moved = false;
    if (dx || dy) {
        const float step = look_radians_per_px();
        const float invert = g_editor_settings.camera_invert_y ? -1.0f : 1.0f;
        g.yaw += static_cast<float>(dx) * step;
        g.pitch = std::clamp(g.pitch + static_cast<float>(dy) * step * invert, -max_pitch, max_pitch);
        cam.camera_orient = orient_from(g.yaw, g.pitch);
        moved = true;
    }
    auto axis = [](Bind plus, Bind minus) {
        return (bindings_async_held(plus) ? 1.0f : 0.0f) - (bindings_async_held(minus) ? 1.0f : 0.0f);
    };
    const Matrix3& m = cam.camera_orient;
    const Vector3 dir = normalized(m.fvec * axis(Bind::fly_forward, Bind::fly_back) +
                                   m.rvec * axis(Bind::fly_right, Bind::fly_left) +
                                   Vector3{0.0f, 1.0f, 0.0f} * axis(Bind::fly_up, Bind::fly_down));
    if (length(dir) > 0.5f && g_main_frame) {
        const float fast = (GetAsyncKeyState(VK_SHIFT) & 0x8000) ? fly_fast_factor : 1.0f;
        const Vector3 pos = cam.camera_pos + dir * (g_main_frame->camera_speed() * fast * dt);
        if (is_finite(pos)) {
            cam.camera_pos = pos;
            moved = true;
        }
    }
    if (moved) {
        editor_view_mark_repaint(g.view);
    }
}

static void pan_tick(int dx, int dy)
{
    Gesture& g = g_camera.gesture;
    EditorViewData& cam = *g.view->view_data;
    g.view->setup_gr(0);
    Vector3 px_x, px_y, fwd;
    bool perspective = false;
    if (!gizmo_pixel_axes(px_x, px_y, fwd, perspective)) return;
    // The world under the cursor follows it.
    const float depth = perspective ? g.pan_depth : 1.0f;
    const Vector3 move = (px_x * static_cast<float>(dx) + px_y * static_cast<float>(dy)) * depth;
    const Vector3 pos = cam.camera_pos - move;
    if (is_finite(pos)) {
        cam.camera_pos = pos;
        editor_view_mark_repaint(g.view);
    }
}

// The camera turns about the pivot as one with its view of it, so the pivot stays where it is on screen.
static void orbit_tick(int dx, int dy)
{
    Gesture& g = g_camera.gesture;
    EditorViewData& cam = *g.view->view_data;
    const float step = look_radians_per_px();
    g.yaw += static_cast<float>(dx) * step;
    g.pitch = std::clamp(g.pitch + static_cast<float>(dy) * step, -max_pitch, max_pitch);
    const Matrix3 m = orient_from(g.yaw, g.pitch);
    const Vector3 pos = g.pivot + m.rvec * g.orbit_offset.x + m.uvec * g.orbit_offset.y + m.fvec * g.orbit_offset.z;
    if (!is_finite(pos)) return;
    cam.camera_orient = m;
    cam.camera_pos = pos;
    editor_view_mark_repaint(g.view);
}

static void gesture_tick()
{
    Gesture& g = g_camera.gesture;
    const auto now = std::chrono::steady_clock::now();
    const float dt = std::clamp(std::chrono::duration<float>(now - g.last_tick).count(), 0.0f, 0.1f);
    g.last_tick = now;
    POINT cursor{};
    if (!GetCursorPos(&cursor)) return;
    if (g.nav == Nav::pending) {
        POINT client = cursor;
        ScreenToClient(g.hwnd, &client);
        const bool dragged = std::abs(client.x - g.press.x) > GetSystemMetrics(SM_CXDRAG) ||
                             std::abs(client.y - g.press.y) > GetSystemMetrics(SM_CYDRAG);
        // A fly key pressed while the right button is held starts flying too; one already held at the press doesn't.
        if (dragged || g.fly_key_pressed) {
            start_nav(g.drag);
        }
        if (g.nav == Nav::pending) return;
    }
    // Alt held during a drag (an orbit's own Alt among them): DefWindowProc would open the menu bar on its release.
    if (GetKeyState(VK_MENU) < 0) {
        g_camera.alt_release_suppressed = true;
    }
    const int dx = cursor.x - g.press_screen.x;
    const int dy = cursor.y - g.press_screen.y;
    if (dx || dy) {
        SetCursorPos(g.press_screen.x, g.press_screen.y);
    }
    switch (g.nav) {
        case Nav::fly:
            fly_tick(dx, dy, dt);
            break;
        case Nav::pan:
            if (dx || dy) {
                pan_tick(dx, dy);
            }
            break;
        case Nav::orbit:
            if (dx || dy) {
                orbit_tick(dx, dy);
            }
            break;
        default:
            break;
    }
}

// What a press becomes once dragged, or none when it stays stock's.
static Nav drag_of(ViewButton button, const EditorViewport& view, UINT flags, int x, int y)
{
    const bool alt = GetKeyState(VK_MENU) < 0;
    switch (button) {
        case ViewButton::right:
            // Shift + right stays stock's mouse look or pan, Ctrl + right its move-the-camera-here; the label keeps
            // the view-type menu.
            if ((flags & (MK_SHIFT | MK_CONTROL | MK_LBUTTON | MK_MBUTTON)) || alt) return Nav::none;
            if (x < view_label_width && y < view_label_height) return Nav::none;
            return is_3d(view) ? Nav::fly : Nav::pan;
        case ViewButton::middle:
            // Shift + middle stays stock's roll, Ctrl + middle its place-object.
            if (flags & (MK_SHIFT | MK_CONTROL | MK_LBUTTON | MK_RBUTTON)) return Nav::none;
            if (alt) return is_3d(view) ? Nav::orbit : Nav::none;
            return Nav::pan;
        case ViewButton::left:
            // The 2D views keep Alt's marquee deselect.
            if (!alt || !is_3d(view) || (flags & (MK_SHIFT | MK_CONTROL | MK_RBUTTON | MK_MBUTTON))) return Nav::none;
            return Nav::orbit;
    }
    return Nav::none;
}

static bool may_start(ViewButton button, EditorViewport* view)
{
    const HWND main = GetMainFrameHandle();
    const CDedLevel* level = CDedLevel::Get();
    if (!level || !main || !IsWindowEnabled(main) || !editor_is_view(view) || !view->view_data) return false;
    if (view->lbutton_held || view->rbutton_held || view->mbutton_held) return false;
    if (gizmo_dragging() || mover_path_dragging() || terrain_paint_stroke_active()) return false;
    if (level->transform_in_progress || editor_transform_key_held()) return false;
    return button != ViewButton::left || level->transform_mode == 0;
}

static void begin_pending(ViewButton button, Nav drag, EditorViewport* view, UINT flags, int x, int y)
{
    Gesture g;
    g.nav = Nav::pending;
    g.drag = drag;
    g.button = button;
    g.view = view;
    g.hwnd = editor_view_hwnd(view);
    g.press = {view, flags, x, y};
    g.press_screen = {x, y};
    ClientToScreen(g.hwnd, &g.press_screen);
    g.last_tick = std::chrono::steady_clock::now();
    g_camera.gesture = g;
    // Before the focus moves: the view's focus change clears RED's key state (0x0047D550).
    release_red_keys();
    SetCapture(g.hwnd);
    // RED runs the camera tick only for the focused view.
    if (GetFocus() != g.hwnd) {
        SetFocus(g.hwnd);
    }
    // The keyboard camera's drift stops: it is not run during a gesture.
    view->view_data->linear_velocity = {};
    view->view_data->angular_velocity = {};
}

// ─── Wheel ──────────────────────────────────────────────────────────────────

static void step_camera_speed(int notches)
{
    CMainFrame* frame = g_main_frame;
    const HWND bar = frame ? frame->top_bar_hwnd() : nullptr;
    if (!bar) return;
    const LRESULT count = SendDlgItemMessageA(bar, editor_camera_speed_combo, CB_GETCOUNT, 0, 0);
    if (count <= 0) return;
    const int index = std::clamp(frame->camera_speed_index + notches, 0, static_cast<int>(count) - 1);
    if (index != frame->camera_speed_index) {
        SendDlgItemMessageA(bar, editor_camera_speed_combo, CB_SETCURSEL, index, 0);
        frame->on_camera_speed_changed();
    }
    show_status(std::format("Camera speed: {:g} m/s", frame->camera_speed()));
}

static void wheel_dolly(CDedLevel& level, EditorViewport& view, POINT client, int notches)
{
    EditorViewData& cam = *view.view_data;
    view.setup_gr(0);
    const EditorRay ray = editor_screen_ray(static_cast<float>(client.x), static_cast<float>(client.y));
    float distance = fallback_depth;
    const bool hit = level_hit_distance(level, ray, distance);
    float move = std::max(distance * wheel_dolly_fraction, min_wheel_dolly) * static_cast<float>(notches);
    // However many notches one message carries, the camera stops short of the surface.
    if (hit) {
        move = std::min(
            {move, distance * max_wheel_dolly_fraction, std::max(distance - min_wheel_dolly_standoff, 0.0f)});
    }
    const Vector3 pos = cam.camera_pos + ray.d * move;
    if (is_finite(pos)) {
        cam.camera_pos = pos;
        editor_view_mark_repaint(&view);
    }
}

// The level point under the cursor stays under it. Units per pixel scale with the zoom.
static void wheel_zoom(EditorViewport& view, POINT client, int notches)
{
    EditorViewData& cam = *view.view_data;
    const float x = static_cast<float>(client.x), y = static_cast<float>(client.y);
    view.setup_gr(0);
    const Vector3 before = editor_screen_ray(x, y).o;
    Vector3 px_x, px_y, fwd;
    bool perspective = false;
    if (!gizmo_pixel_axes(px_x, px_y, fwd, perspective)) return;
    const float upp = length(px_x);
    if (!(upp > 0.0f) || !std::isfinite(upp)) return;
    const float old_zoom = view.zoom;
    const float wanted = old_zoom * std::pow(wheel_zoom_factor, static_cast<float>(-notches));
    // A step past a limit stops at it; a view already past one is not pulled back.
    const float zoom = std::clamp(wanted, old_zoom * (min_units_per_px / upp), old_zoom * (max_units_per_px / upp));
    if (!std::isfinite(zoom) || zoom <= 0.0f || (notches > 0 ? zoom >= old_zoom : zoom <= old_zoom)
        || std::abs(zoom - old_zoom) <= old_zoom * 1e-3f) {
        return;
    }
    view.zoom = zoom;
    view.setup_gr(0);
    const Vector3 pos = cam.camera_pos + (before - editor_screen_ray(x, y).o);
    if (is_finite(pos)) {
        cam.camera_pos = pos;
    }
    editor_view_mark_repaint(&view);
}

static EditorViewport* view_of_window(HWND hwnd)
{
    for (int i = 0; hwnd && i < editor_num_views; i++) {
        void* view = editor_view_at(i);
        if (view && editor_view_hwnd(view) == hwnd) return static_cast<EditorViewport*>(view);
    }
    return nullptr;
}

static bool take_wheel(const MSG& msg)
{
    const int delta = GET_WHEEL_DELTA_WPARAM(msg.wParam);
    if (g_camera.gesture.nav == Nav::fly) {
        if (delta) {
            step_camera_speed(delta > 0 ? 1 : -1);
        }
        return true;
    }
    if (active()) return true;
    if (!modern_scheme()) return false;
    EditorViewport* view = view_of_window(msg.hwnd);
    CDedLevel* level = CDedLevel::Get();
    const HWND main = GetMainFrameHandle();
    if (!view || !view->view_data || !level || !main || !IsWindowEnabled(main)) return false;
    if (view->lbutton_held || view->rbutton_held || view->mbutton_held || gizmo_dragging() || mover_path_dragging() ||
        terrain_paint_stroke_active() || level->transform_in_progress) {
        return false;
    }
    POINT client{GET_X_LPARAM(msg.lParam), GET_Y_LPARAM(msg.lParam)};
    RECT rect{};
    if (!ScreenToClient(msg.hwnd, &client) || !GetClientRect(msg.hwnd, &rect) || !PtInRect(&rect, client)) return false;
    // Precision touchpads send fractions of a notch.
    if (g_camera.wheel_view != view) {
        g_camera.wheel_view = view;
        g_camera.wheel_remainder = 0;
    }
    g_camera.wheel_remainder += delta;
    const int notches = g_camera.wheel_remainder / WHEEL_DELTA;
    g_camera.wheel_remainder -= notches * WHEEL_DELTA;
    if (notches) {
        if (is_3d(*view)) {
            wheel_dolly(*level, *view, client, notches);
        }
        else {
            wheel_zoom(*view, client, notches);
        }
    }
    return true;
}

// ─── Framing ────────────────────────────────────────────────────────────────

static void frame_bounds(EditorViewport& view, const Vector3& lo, const Vector3& hi)
{
    EditorViewData& cam = *view.view_data;
    const Vector3 center = (lo + hi) * 0.5f;
    const float radius = std::max(length(hi - lo) * 0.5f, min_frame_radius) * frame_margin;
    const Vector3 f = normalized(cam.camera_orient.fvec);
    view.setup_gr(0);
    Vector3 px_x, px_y, fwd;
    bool perspective = false;
    if (!gizmo_pixel_axes(px_x, px_y, fwd, perspective)) return;
    if (perspective) {
        // The narrower half angle of the view, from its unit-depth pixel steps.
        const float tan_half = std::min(length(px_x) * gr_half_width, length(px_y) * gr_half_height);
        const float sin_half = std::sin(std::atan(tan_half));
        if (!(sin_half > 1e-4f)) return;
        const Vector3 pos = center - f * (radius / sin_half);
        if (is_finite(pos)) {
            cam.camera_pos = pos;
        }
    }
    else {
        // In the view's plane only: its depth stays.
        const Vector3 pos = center - f * dot(center - cam.camera_pos, f);
        if (!is_finite(pos)) return;
        cam.camera_pos = pos;
        const float half_px = std::min(gr_half_width, gr_half_height);
        const float target = std::clamp(radius / std::max(half_px, 1.0f), min_units_per_px, max_units_per_px);
        // How the zoom maps to units per pixel is measured, not assumed: a few corrections converge on it.
        for (int i = 0; i < 4; i++) {
            const float units_per_px = length(px_x);
            const float zoom = view.zoom * (target / units_per_px);
            if (!std::isfinite(zoom) || zoom <= 0.0f || std::abs(units_per_px - target) <= target * 0.01f) break;
            view.zoom = zoom;
            view.setup_gr(0);
            if (!gizmo_pixel_axes(px_x, px_y, fwd, perspective)) break;
        }
    }
    editor_view_mark_repaint(&view);
}

// ─── Stock hook ─────────────────────────────────────────────────────────────

// The view tick's keyboard camera (0x004014B0, thiscall: the view's camera, frame time, the view, its zoom scale),
// run for the focused view while no stock mouse drag is on; it returns whether the camera moved. A gesture moves the
// camera itself.
static char __fastcall view_keyboard_camera(EditorViewData* cam, void* edx, float dt, EditorViewport* view,
                                            float scale);
static CallHook<char __fastcall(EditorViewData*, void*, float, EditorViewport*, float)> view_keyboard_camera_hook{
    0x0047CBE9, view_keyboard_camera};
static char __fastcall view_keyboard_camera(EditorViewData* cam, void* edx, float dt, EditorViewport* view, float scale)
{
    if (active()) return 0;
    return view_keyboard_camera_hook.call_target(cam, edx, dt, view, scale);
}

// ─── Exports ────────────────────────────────────────────────────────────────

bool modern_camera_button_down(ViewButton button, EditorViewport* view, UINT flags, int x, int y)
{
    if (active()) return true;
    if (!modern_scheme()) return false;
    try {
        if (!may_start(button, view)) return false;
        const Nav drag = drag_of(button, *view, flags, x, y);
        if (drag == Nav::none) return false;
        begin_pending(button, drag, view, flags, x, y);
        return true;
    }
    catch (const std::exception& e) {
        xlog::error("[Camera] press: {}", e.what());
        end_gesture();
        return false;
    }
}

bool modern_camera_button_up(ViewButton button, ViewClick& click)
{
    if (!active() || button != g_camera.gesture.button) return false;
    const bool clicked = g_camera.gesture.nav == Nav::pending;
    click = g_camera.gesture.press;
    end_gesture();
    return clicked && editor_is_view(click.view);
}

bool modern_camera_active()
{
    return active();
}

bool modern_camera_holds_keys()
{
    return active() || any_key_held_back();
}

bool modern_camera_take_message(MSG& msg)
{
    try {
        // A dialog's message loop runs this too, while RED's idle loop does not.
        if (active() && gesture_broken()) {
            end_gesture();
        }
        if (msg.message == WM_MOUSEWHEEL) return take_wheel(msg);
        if (msg.message != WM_KEYDOWN && msg.message != WM_SYSKEYDOWN && msg.message != WM_KEYUP &&
            msg.message != WM_SYSKEYUP) {
            return false;
        }
        if (msg.wParam == VK_MENU) {
            if (msg.message == WM_SYSKEYUP && g_camera.alt_release_suppressed) {
                // The view feeds RED the same release (0x0047CE60), but DefWindowProc opens no menu bar for it.
                g_camera.alt_release_suppressed = false;
                msg.message = WM_KEYUP;
            }
            else if ((msg.message == WM_SYSKEYDOWN || msg.message == WM_KEYDOWN) && !(msg.lParam & (1 << 30))) {
                g_camera.alt_release_suppressed = false;
            }
            return false;
        }
        if (!active() && !any_key_held_back()) return false;
        return take_key_message(msg);
    }
    catch (const std::exception& e) {
        xlog::error("[Camera] message: {}", e.what());
        end_gesture();
        return false;
    }
}

void modern_camera_idle()
{
    if (!active()) return;
    try {
        if (gesture_broken()) {
            end_gesture();
            return;
        }
        gesture_tick();
    }
    catch (const std::exception& e) {
        xlog::error("[Camera] {}", e.what());
        end_gesture();
    }
}

void modern_camera_level_reset()
{
    g_camera.has_orbit_pivot = false;
}

void modern_camera_frame_selection()
{
    if (!modern_scheme() || active()) return;
    try {
        CDedLevel* level = CDedLevel::Get();
        EditorViewport* view = view_of_window(GetFocus());
        if (!view) {
            view = get_active_viewport();
        }
        if (!level || !view || !editor_is_view(view) || !view->view_data) return;
        Vector3 lo, hi;
        if (!selection_bounds(*level, lo, hi)) {
            show_status("Nothing selected to frame.");
            return;
        }
        frame_bounds(*view, lo, hi);
    }
    catch (const std::exception& e) {
        xlog::error("[Camera] frame: {}", e.what());
    }
}

void ApplyModernCameraPatches()
{
    view_keyboard_camera_hook.install();
}
