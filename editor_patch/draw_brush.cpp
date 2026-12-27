#include <windows.h>
#include <commctrl.h>
#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdint>
#include <exception>
#include <format>
#include <string>
#include <vector>
#include <xlog/xlog.h>
#include "bindings.h"
#include "brush_primitives.h"
#include "dialog_tooltips.h"
#include "draw_brush.h"
#include "editor_settings.h"
#include "gizmo.h"
#include "graphics/editor_gr.h"
#include "grid_units.h"
#include "level.h"
#include "mfc_types.h"
#include "modern_camera.h"
#include "mover_path.h"
#include "resources.h"
#include "terrain_paint.h"
#include "vtypes.h"

namespace
{

enum class Stage
{
    base,      // picking the base point
    rectangle, // the base point placed, sizing the rectangle on its plane
    height,    // 3D: the rectangle placed, sizing the height
};

// An axis-aligned box on a plane square to world axis `axis` at `level` along it: the rectangle between corners a and b
// (their `axis` coordinates unused), `height` deep along the axis by `sign` (or centered on the plane, the 3D
// rectangle's preview slab). A shape's own axis points along the axis by `sign`. A 2D view's box is one grid step deep
// toward the viewer, with no height stage.
struct Box
{
    int axis = 1;
    float sign = 1.0f;
    float level = 0.0f;
    Vector3 a;
    Vector3 b;
    float height = 0.0f;
    bool centered = false;
    bool flat_view = false;
};

struct Tool
{
    bool active = false;
    Stage stage = Stage::base;
    Box box;
    // The view the box was begun in, which alone moves it on, and its type then
    EditorViewport* view = nullptr;
    int view_type = editor_view_type_perspective;
    // The base point under the cursor
    bool preview = false;
    Vector3 preview_point;
    // What the last update saw
    POINT cursor{LONG_MIN, LONG_MIN};
    bool snap = false;
    bool vertex_snap = false;
    float grid = 0.0f;
    DWORD updated = 0;
    // Vertex snap targets, gathered once a stage
    std::vector<Vector3> vertices;
    bool vertices_ready = false;
    DWORD vertices_gathered = 0;
    // The status bar's text from before the box began
    bool status_saved = false;
    std::string saved_status;
    // A refused click's message, kept for refusal_ms or until the box changes
    bool refusal_shown = false;
    DWORD refused = 0;
    bool escape_down = false;
};

// A refused activation's message, with no box to give back the text it covered
struct Notice
{
    bool shown = false;
    std::string text;
    std::string covered;
    DWORD shown_at = 0;
};

// A shape the tool draws: the brush's orient for a box `size` large, with the box's size along the brush's own axes,
// and the shape built that large with the panel's other settings.
struct DrawShape
{
    BrushPanelShape shape;
    Matrix3 (*frame)(const Box& box, const Vector3& size, Vector3& local_size);
    GSolid* (*build)(const BrushModePanel& panel, const Vector3& local_size, std::string& error);
    // Low at the first corner, high at the second: the preview shows the slope.
    bool slope;
};

} // namespace

// With nothing behind the cursor and no ground ahead, the base goes this far along the ray.
static constexpr float fallback_distance = 10.0f;
// As far as the 3D view's picking reaches; a ground point farther than this is a ray grazing it.
static constexpr float max_reach = 50000.0f;
// A box needs the smallest grid step offered along each axis, and is refused larger than max_extent.
static constexpr float min_extent = 1e-3f;
static constexpr float max_extent = 10000.0f;
// The rectangle's preview is drawn as a slab this thick, as is a box of no height yet.
static constexpr float slab_thickness = 0.05f;
static constexpr DWORD update_ms = 100;
static constexpr DWORD vertices_refresh_ms = 500;
// A refused click's message stays this long unless the box changes.
static constexpr DWORD refusal_ms = 1500;
static constexpr uint8_t preview_r = 255, preview_g = 220, preview_b = 60;

static Tool g_tool;
static Notice g_notice;
// The binding's toggle, run from the idle loop: its key comes in RED's GetMessage hook, too early for a mode change
// that may open a message box.
static bool g_toggle_requested = false;
// The status bar text the tool last wrote
static std::string g_status_written;

// One grid step between snapped coordinates far from the origin can come out a little short of the step in floats, so
// only under half of min_extent counts as none.
static bool too_small(float extent)
{
    return !(extent >= min_extent * 0.5f);
}

static float& component(Vector3& v, int axis)
{
    return axis == 0 ? v.x : axis == 1 ? v.y : v.z;
}

static float component(const Vector3& v, int axis)
{
    return axis == 0 ? v.x : axis == 1 ? v.y : v.z;
}

static Vector3 unit_axis(int axis, float sign)
{
    Vector3 v;
    component(v, axis) = sign;
    return v;
}

// The world axis nearest the direction, and its sign along it.
static int nearest_axis(const Vector3& dir, float& sign)
{
    const float ax = std::abs(dir.x), ay = std::abs(dir.y), az = std::abs(dir.z);
    const int axis = ax >= ay && ax >= az ? 0 : ay >= az ? 1 : 2;
    sign = component(dir, axis) < 0.0f ? -1.0f : 1.0f;
    return axis;
}

// The rectangle's width and depth axes on the plane square to `axis`: a shape's own X and Z, its width and depth
// settings, and the order its size is shown in. X and Z on the ground, horizontal then vertical on a wall.
static int width_axis(int axis)
{
    return axis == 0 ? 2 : 0;
}

static int depth_axis(int axis)
{
    return 3 - axis - width_axis(axis);
}

static bool drawing()
{
    return g_tool.active && g_tool.stage != Stage::base;
}

// The grid size points snap to, 0 when they don't.
static float snap_grid(const CDedLevel& level)
{
    const float grid = level.grid_size;
    return gizmo_snapping() && grid > 1e-6f && std::isfinite(grid) ? grid : 0.0f;
}

// p on the plane square to `axis` at `level`, its other coordinates on the grid when `grid` is set.
static Vector3 on_plane(Vector3 p, int axis, float level, float grid)
{
    for (int i = 0; i < 3; i++) {
        if (i != axis && grid > 0.0f) {
            component(p, i) = grid_units_round(component(p, i), grid);
        }
    }
    component(p, axis) = level;
    return p;
}

// With Vertex Snap on, the vertex a snap at the client point of the view last set up lands on. The vertices are
// gathered once a box stage, and before a box begins again at most every vertices_refresh_ms (the hover asks only as
// the cursor moves), as the level may change meanwhile.
static bool snap_vertex(const CDedLevel& level, float x, float y, Vector3& vertex)
{
    if (!gizmo_vertex_snap()) return false;
    const DWORD now = GetTickCount();
    const bool waiting = g_tool.stage == Stage::base;
    if (!g_tool.vertices_ready || (waiting && now - g_tool.vertices_gathered >= vertices_refresh_ms)) {
        g_tool.vertices = gizmo_snap_vertices(level);
        g_tool.vertices_ready = true;
        g_tool.vertices_gathered = now;
    }
    const Vector3* found = gizmo_snap_vertex(g_tool.vertices, x, y);
    if (!found) return false;
    vertex = *found;
    return true;
}

static bool rectangle_corner(CDedLevel& level, const Box& box, const EditorRay& ray, bool perspective, float x,
                             float y, Vector3& corner);

// The work plane and the base point on it under the cursor. 3D: on the level face hit, with its normal (toward the
// camera) rounded to a world axis; else on the ground (y = 0); else on a level plane fallback_distance along the ray.
// 2D: on the view's plane through the brush cursor (on the grid when snapping), the box toward the viewer.
static bool base_point(CDedLevel& level, const EditorViewport& view, const EditorRay& ray, float x, float y, Box& box)
{
    box = Box{};
    if (view.view_type != editor_view_type_perspective) {
        float away = 1.0f;
        box.axis = nearest_axis(ray.d, away);
        box.sign = -away;
        box.level = component(level.brush_cursor_pos, box.axis);
        if (const float grid = snap_grid(level)) {
            box.level = grid_units_round(box.level, grid);
        }
        box.flat_view = true;
        box.height = level.grid_size;
        box.a = level.brush_cursor_pos;
        Vector3 corner;
        if (!rectangle_corner(level, box, ray, false, x, y, corner)) return false;
        box.a = corner;
        box.b = corner;
        return true;
    }
    float distance = 0.0f;
    GFace* face = nullptr;
    Vector3 hit;
    if (level_ray_hit_shown(level, ray.o, ray.d, max_reach, distance, face) && face) {
        hit = ray.o + ray.d * distance;
        const Vector3& n = face->plane.normal;
        box.axis = nearest_axis(dot(n, ray.d) > 0.0f ? n * -1.0f : n, box.sign);
    }
    else {
        // Toward the camera's side of the plane, as off a face
        box.sign = ray.d.y > 0.0f ? -1.0f : 1.0f;
        if (!gizmo_ray_plane(ray, {}, unit_axis(1, 1.0f), true, hit) || length(hit - ray.o) > max_reach) {
            hit = ray.o + ray.d * fallback_distance;
        }
    }
    Vector3 point;
    if (!snap_vertex(level, x, y, point)) {
        point = on_plane(hit, box.axis, component(hit, box.axis), snap_grid(level));
    }
    box.level = component(point, box.axis);
    box.a = point;
    box.b = point;
    return is_finite(point);
}

// The rectangle's corner under the cursor, on the box's plane.
static bool rectangle_corner(CDedLevel& level, const Box& box, const EditorRay& ray, bool perspective, float x,
                             float y, Vector3& corner)
{
    Vector3 p;
    if (snap_vertex(level, x, y, p)) {
        corner = on_plane(p, box.axis, box.level, 0.0f);
        return is_finite(corner);
    }
    const Vector3 origin = on_plane(box.a, box.axis, box.level, 0.0f);
    if (!gizmo_ray_plane(ray, origin, unit_axis(box.axis, 1.0f), perspective, p) || length(p - origin) > max_reach) {
        return false;
    }
    corner = on_plane(p, box.axis, box.level, snap_grid(level));
    return is_finite(corner);
}

// The height under the cursor: where the ray passes nearest the axis up through the rectangle's center, or a snap
// vertex's, never below the plane.
static bool box_height(CDedLevel& level, const Box& box, const EditorRay& ray, float x, float y, float& height)
{
    const Vector3 up = unit_axis(box.axis, box.sign);
    const Vector3 center = on_plane((box.a + box.b) * 0.5f, box.axis, box.level, 0.0f);
    float h = 0.0f;
    Vector3 vertex;
    if (snap_vertex(level, x, y, vertex)) {
        h = dot(vertex - center, up);
    }
    else {
        if (!gizmo_closest_on_axis(center, up, ray, true, h)) return false;
        if (const float grid = snap_grid(level)) {
            h = grid_units_round(h, grid);
        }
    }
    if (!std::isfinite(h)) return false;
    height = std::max(h, 0.0f);
    return true;
}

static void bounds(const Box& box, Vector3& lo, Vector3& hi)
{
    lo = {std::min(box.a.x, box.b.x), std::min(box.a.y, box.b.y), std::min(box.a.z, box.b.z)};
    hi = {std::max(box.a.x, box.b.x), std::max(box.a.y, box.b.y), std::max(box.a.z, box.b.z)};
    float n0 = box.level;
    float n1 = box.level + box.sign * box.height;
    if (box.centered) {
        n0 = box.level - box.height * 0.5f;
        n1 = box.level + box.height * 0.5f;
    }
    component(lo, box.axis) = std::min(n0, n1);
    component(hi, box.axis) = std::max(n0, n1);
}

static float rectangle_size(const Box& box, int axis)
{
    return std::abs(component(box.a, axis) - component(box.b, axis));
}

// ─── Status bar ─────────────────────────────────────────────────────────────

// Left alone when it already shows the text, as the hover rewrites it often.
static void show_status(const std::string& text)
{
    const HWND bar = editor_status_bar();
    char shown[256] = {};
    if (bar && (GetWindowTextA(bar, shown, sizeof(shown)) <= 0 || text != shown)) {
        SetWindowTextA(bar, text.c_str());
    }
    g_status_written = text;
}

static void save_status()
{
    const HWND bar = editor_status_bar();
    if (g_tool.status_saved || !bar) return;
    char text[256] = {};
    GetWindowTextA(bar, text, sizeof(text));
    g_tool.saved_status = text;
    g_tool.status_saved = true;
}

static std::string status_text()
{
    char text[256] = {};
    if (const HWND bar = editor_status_bar()) {
        GetWindowTextA(bar, text, sizeof(text));
    }
    return text;
}

// The text from before the box back, unless something else has written to the bar since the tool did.
static void restore_status()
{
    if (!g_tool.status_saved) return;
    g_tool.status_saved = false;
    if (status_text() == g_status_written) {
        show_status(g_tool.saved_status);
    }
}

static void show_notice(const char* text)
{
    if (!g_notice.shown) {
        g_notice.covered = status_text();
    }
    g_notice.shown = true;
    g_notice.text = text;
    g_notice.shown_at = GetTickCount();
    show_status(text);
}

// The covered text back, unless something else has written to the bar since.
static void end_notice(bool expired_only)
{
    if (!g_notice.shown || (expired_only && GetTickCount() - g_notice.shown_at < refusal_ms)) return;
    g_notice.shown = false;
    if (status_text() == g_notice.text) {
        show_status(g_notice.covered);
    }
}

// A click refused during a box, over the box's status; the box's end puts the text from before back. A refused
// activation, with no box, is a notice.
static void show_refusal(const char* text)
{
    show_status(text);
    g_tool.refusal_shown = true;
    g_tool.refused = GetTickCount();
}

static void show_size_status(const CDedLevel& level)
{
    const Box& box = g_tool.box;
    const int decimals = grid_units_decimals(level.grid_size);
    if (g_tool.stage == Stage::height) {
        show_status(std::format("Draw brush height {:.{}f} m", box.height, decimals));
        return;
    }
    show_status(std::format("Draw brush {:.{}f} ", rectangle_size(box, width_axis(box.axis)), decimals) +
                status_times_sign +
                std::format(" {:.{}f} m", rectangle_size(box, depth_axis(box.axis)), decimals));
}

// ─── Shapes ─────────────────────────────────────────────────────────────────

static GSolid* build_box(const BrushModePanel& panel, const Vector3& size, std::string& error);
static GSolid* build_wedge(const BrushModePanel& panel, const Vector3& size, std::string& error);
static GSolid* build_round(const BrushModePanel& panel, const Vector3& size, std::string& error);
static GSolid* build_primitive(const BrushModePanel& panel, const Vector3& size, std::string& error);
static Matrix3 world_frame(const Box& box, const Vector3& size, Vector3& local_size);
static Matrix3 wedge_frame(const Box& box, const Vector3& size, Vector3& local_size);
static Matrix3 stairs_frame(const Box& box, const Vector3& size, Vector3& local_size);
static Matrix3 axis_frame(const Box& box, const Vector3& size, Vector3& local_size);
static Matrix3 doorway_frame(const Box& box, const Vector3& size, Vector3& local_size);

// Mesh needs a file; Face is flat, with no box to fill.
static constexpr DrawShape draw_shapes[] = {
    {BrushPanelShape::box, world_frame, build_box, false},
    {BrushPanelShape::wedge, wedge_frame, build_wedge, true},
    {BrushPanelShape::cylinder, axis_frame, build_round, false},
    {BrushPanelShape::cone, axis_frame, build_round, false},
    {BrushPanelShape::sphere, axis_frame, build_round, false},
    {BrushPanelShape::stairs, stairs_frame, build_primitive, true},
    {BrushPanelShape::arch, doorway_frame, build_primitive, false},
    {BrushPanelShape::pyramid, axis_frame, build_primitive, false},
};

static const DrawShape* draw_shape(BrushPanelShape shape)
{
    for (const DrawShape& d : draw_shapes) {
        if (d.shape == shape) return &d;
    }
    return nullptr;
}

static bool shape_supported(BrushPanelShape shape)
{
    return draw_shape(shape) != nullptr;
}

// ─── The Brush panel's Draw button ──────────────────────────────────────────

static HWND panel_window(BrushModePanel* panel)
{
    const HWND hwnd = panel ? WndToHandle(panel) : nullptr;
    return hwnd && IsWindow(hwnd) ? hwnd : nullptr;
}

static std::string draw_tip()
{
    const std::string key = bindings_chord_text(Bind::draw_brush);
    return "Draw brush" + (key.empty() ? std::string{} : " (" + key + ")") +
           ": click a base point, a rectangle and a height in the 3D view, or click two corners in a 2D view";
}

// Pressed while the tool is on, grayed for a shape it can't draw.
static void sync_panel_button()
{
    BrushModePanel* panel = brush_mode_panel();
    const HWND hwnd = panel_window(panel);
    const HWND button = hwnd ? GetDlgItem(hwnd, IDC_BRUSH_DRAW) : nullptr;
    if (!button) return;
    const bool enabled = shape_supported(panel->shape);
    if ((IsWindowEnabled(button) != FALSE) != enabled) {
        EnableWindow(button, enabled);
    }
    const WPARAM check = g_tool.active ? BST_CHECKED : BST_UNCHECKED;
    if (static_cast<WPARAM>(SendMessageA(button, BM_GETCHECK, 0, 0)) != check) {
        SendMessageA(button, BM_SETCHECK, check, 0);
    }
}

static LRESULT CALLBACK panel_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR subclass_id, DWORD_PTR)
{
    if (msg == WM_COMMAND && LOWORD(wp) == IDC_BRUSH_DRAW && HIWORD(wp) == BN_CLICKED) {
        draw_brush_toggle();
        sync_panel_button();
        // The keyboard goes back to the views, where Esc works.
        if (EditorViewport* view = get_active_viewport()) {
            SetFocus(editor_view_hwnd(view));
        }
        return 0;
    }
    if (msg == WM_NCDESTROY) {
        RemoveWindowSubclass(hwnd, panel_proc, subclass_id);
    }
    return DefSubclassProc(hwnd, msg, wp, lp);
}

// ─── Building ───────────────────────────────────────────────────────────────

// A shape's int setting, as its cookie cutter rebuild reads it.
static bool shape_setting(const BrushShapeDialog* dialog, int index, int& value)
{
    const auto* spinner = dialog ? static_cast<const DedIntSpinner*>(dialog->spinners[index]) : nullptr;
    if (!spinner) return false;
    value = spinner->value;
    return true;
}

// The solid's vertices moved into the box of `size` centered on its origin, as a Scale drag leaves a brush, then its
// faces textured again as the shape builders texture them, for the size it now has.
static bool fit_solid(GSolid& solid, const Vector3& size)
{
    Vector3 lo{INFINITY, INFINITY, INFINITY}, hi{-INFINITY, -INFINITY, -INFINITY};
    for (int i = 0; i < solid.vertices.size; i++) {
        if (const GVertex* v = solid.vertices.data_ptr[i]) {
            lo = {std::min(lo.x, v->pos.x), std::min(lo.y, v->pos.y), std::min(lo.z, v->pos.z)};
            hi = {std::max(hi.x, v->pos.x), std::max(hi.y, v->pos.y), std::max(hi.z, v->pos.z)};
        }
    }
    const Vector3 extent = hi - lo;
    if (!is_finite(extent) || too_small(std::min({extent.x, extent.y, extent.z}))) return false;
    const Vector3 center = (lo + hi) * 0.5f;
    const Vector3 scale{size.x / extent.x, size.y / extent.y, size.z / extent.z};
    for (int i = 0; i < solid.vertices.size; i++) {
        if (GVertex* v = solid.vertices.data_ptr[i]) {
            const Vector3 p = v->pos - center;
            v->pos = {p.x * scale.x, p.y * scale.y, p.z * scale.z};
        }
    }
    gizmo_refresh_solid(solid);
    // The builder's room took the solid's bounds before the fit, and built its face tree from them (0x00485850).
    for (int i = 0; i < solid.all_rooms.size; i++) {
        if (GRoom* room = solid.all_rooms.data_ptr[i]) {
            recompute_room_bbox(room);
            room->rebuild_bbox();
        }
    }
    for (GFace* face = solid.face_list_head; face; face = face->next_solid) {
        solid.texture_new_face(face);
    }
    return true;
}

// The stock shapes are built with their settings but their sizes, by the builder their cookie cutter rebuild calls,
// then fitted to `size`.
static GSolid* fitted(GSolid* solid, const Vector3& size, std::string& error)
{
    if (solid && fit_solid(*solid, size)) return solid;
    if (solid) {
        GSolid::destroy(solid);
    }
    error = "Draw brush: the shape was not made";
    return nullptr;
}

// World-aligned, so its splits are the world axes' as Create Brush's cookie cutter has them (0x0043ED30)
static GSolid* build_box(const BrushModePanel& panel, const Vector3& size, std::string& error)
{
    int x_splits = 0, y_splits = 0, z_splits = 0;
    if (!shape_setting(panel.box_dialog, 4, x_splits) || !shape_setting(panel.box_dialog, 3, y_splits) ||
        !shape_setting(panel.box_dialog, 5, z_splits)) {
        error = "Draw brush: no Box settings";
        return nullptr;
    }
    GSolid* solid = GSolid::create_box(size.x, size.y, size.z, x_splits, y_splits, z_splits);
    if (!solid) {
        error = "Draw brush: the shape was not made";
    }
    return solid;
}

// Its builder reads no splits.
static GSolid* build_wedge(const BrushModePanel&, const Vector3& size, std::string& error)
{
    return fitted(GSolid::create_wedge(size.y, size.x, size.z, 0, 0, 0), size, error);
}

// The settings each rebuild reads, by spinner: Cylinder and Cone (0x0043EE60, 0x0043EDE0) sides from 3 and splits from
// 2; Sphere (0x0043F030) sides from 2 and rings from 1.
static GSolid* build_round(const BrushModePanel& panel, const Vector3& size, std::string& error)
{
    int a = 0, b = 0;
    GSolid* solid = nullptr;
    const float round_radius = std::max(size.x, size.z) * 0.5f;
    if (panel.shape == BrushPanelShape::cylinder) {
        if (shape_setting(panel.cylinder_dialog, 3, a) && shape_setting(panel.cylinder_dialog, 2, b)) {
            solid = GSolid::create_cylinder(a, round_radius, size.y, b);
        }
    }
    else if (panel.shape == BrushPanelShape::cone) {
        if (shape_setting(panel.cone_dialog, 3, a) && shape_setting(panel.cone_dialog, 2, b)) {
            solid = GSolid::create_cone(a, round_radius, size.y, b);
        }
    }
    else if (shape_setting(panel.sphere_dialog, 2, a) && shape_setting(panel.sphere_dialog, 1, b)) {
        solid = GSolid::create_sphere(a, std::max(round_radius, size.y * 0.5f), b);
    }
    return fitted(solid, size, error);
}

// Alpine's shapes are built at the size, so their steps, vault and top keep their proportions to it.
static GSolid* build_primitive(const BrushModePanel& panel, const Vector3& size, std::string& error)
{
    GSolid* solid = brush_primitive_build(panel.shape, size);
    if (!solid) {
        error = "Draw brush: the shape was not made";
    }
    return solid;
}

// A Box lines up with the world.
static Matrix3 world_frame(const Box&, const Vector3& size, Vector3& local_size)
{
    local_size = size;
    return identity_orient;
}

// A drawn Wedge or Stairs runs along the rectangle's longer side (its width on a tie), from the first corner, low, to
// the second, high. Its other rectangle axis is `side`.
static int slope_run(const Box& box, int& side)
{
    const int across = width_axis(box.axis), deep = depth_axis(box.axis);
    const bool deep_run = rectangle_size(box, deep) > rectangle_size(box, across);
    side = deep_run ? across : deep;
    return deep_run ? deep : across;
}

// The Wedge's builder (0x004A5020) extrudes along its Y the right triangle (0, 0), (x, 0), (0, z) of its XZ, its
// args 1, 0, 2 the X, Y and Z sizes: lying on a side, its full height at X = 0. Its Z goes up and its X from the second
// corner toward the first along the run, so its high face is at the second; its Y, along the other side, keeps the
// frame a rotation whichever way the ramp runs.
static Matrix3 wedge_frame(const Box& box, const Vector3& size, Vector3& local_size)
{
    int side = 0;
    const int run = slope_run(box, side);
    local_size = {component(size, run), component(size, side), component(size, box.axis)};
    const Vector3 up_dir = unit_axis(box.axis, box.sign);
    const Vector3 run_dir = unit_axis(run, component(box.a, run) >= component(box.b, run) ? 1.0f : -1.0f);
    return {run_dir, cross(up_dir, run_dir), up_dir};
}

// The Stairs climb along their Z, from the first corner toward the second, their Y up.
static Matrix3 stairs_frame(const Box& box, const Vector3& size, Vector3& local_size)
{
    int side = 0;
    const int run = slope_run(box, side);
    local_size = {component(size, side), component(size, box.axis), component(size, run)};
    const Vector3 up_dir = unit_axis(box.axis, box.sign);
    const Vector3 run_dir = unit_axis(run, component(box.b, run) >= component(box.a, run) ? 1.0f : -1.0f);
    return {cross(up_dir, run_dir), up_dir, run_dir};
}

// A shape's axis (its Y) turns to the box's: the height pulled out, or toward the 2D view.
static Matrix3 axis_frame(const Box& box, const Vector3& size, Vector3& local_size)
{
    const int up = box.axis, across = width_axis(up), deep = depth_axis(up);
    local_size = {component(size, across), component(size, up), component(size, deep)};
    const Vector3 up_dir = unit_axis(up, box.sign);
    const Vector3 across_dir = unit_axis(across, 1.0f);
    return {across_dir, up_dir, cross(across_dir, up_dir)};
}

// An Arch is a doorway: its vault always up, its opening (its Z) through a wall it is drawn on (along the box's axis),
// or on a floor or ceiling across the rectangle's shorter side (its depth on a tie).
static Matrix3 doorway_frame(const Box& box, const Vector3& size, Vector3& local_size)
{
    int through = box.axis;
    if (through == 1) {
        through = rectangle_size(box, 0) < rectangle_size(box, 2) ? 0 : 2;
    }
    const int across = through == 0 ? 2 : 0;
    local_size = {component(size, across), size.y, component(size, through)};
    const Vector3 up_dir = unit_axis(1, 1.0f);
    const Vector3 through_dir = unit_axis(through, 1.0f);
    return {cross(up_dir, through_dir), up_dir, through_dir};
}

// ─── Lifecycle ──────────────────────────────────────────────────────────────

// Ends the box being drawn, with nothing made.
static void end_box()
{
    g_tool.view = nullptr;
    g_tool.stage = Stage::base;
    g_tool.box = Box{};
    g_tool.updated = 0;
    g_tool.vertices_ready = false;
    g_tool.refusal_shown = false;
    restore_status();
    editor_views_mark_repaint_all();
}

// As Create Brush makes its brush (0x0043E890), from the panel's shape filling the box rather than the cookie cutter,
// and selected alone (with the Stairs' collision ramp). One undo step. False with `error` set when nothing was made.
static bool create_brush(CDedLevel& level, const Box& box, std::string& error)
{
    Vector3 lo, hi;
    bounds(box, lo, hi);
    const Vector3 size = hi - lo;
    const Vector3 center = (lo + hi) * 0.5f;
    if (!is_finite(size) || !is_finite(center) || std::max({size.x, size.y, size.z}) > max_extent) {
        error = "Draw brush: too large";
        return false;
    }
    if (too_small(std::min({size.x, size.y, size.z}))) {
        error = "Draw brush: no width, depth or height";
        return false;
    }
    if (level.build_running) {
        error = "Draw brush: not while building";
        return false;
    }
    BrushModePanel* panel = brush_mode_panel();
    if (!panel_window(panel)) {
        error = "Draw brush: no Brush panel";
        return false;
    }
    const DrawShape* shape = draw_shape(panel->shape);
    if (!shape) {
        error = "Draw brush: not for this shape";
        return false;
    }
    Vector3 local_size;
    const Matrix3 orient = shape->frame(box, size, local_size);
    GSolid* solid = shape->build(*panel, local_size, error);
    if (!solid) return false;
    int type = panel->type_combo.GetCurSel();
    if (type != BRUSH_TYPE_AIR && type != BRUSH_TYPE_SOLID) {
        panel->type_combo.SetCurSel(BRUSH_TYPE_UNDEFINED);
        type = BRUSH_TYPE_AIR;
    }
    BrushNode* brush = BrushNode::create();
    if (!brush) {
        GSolid::destroy(solid);
        error = "Draw brush: out of memory";
        return false;
    }
    brush->state = BRUSH_STATE_SELECTED;
    brush->brush_type = static_cast<BrushType>(type);
    brush->pos = center;
    brush->orient = orient;
    brush->is_portal = 0;
    brush->geometry = solid;
    level.deselect_brushes_and_objects();
    {
        BooleanFaceTexturesKept textures_kept;
        level.insert_brush(brush, true);
        if (panel->shape == BrushPanelShape::stairs) {
            brush_primitive_add_ramp(level, *brush, local_size);
        }
        if (type == BRUSH_TYPE_SOLID) {
            level.csg_solid_brush(brush);
            solid->flip_normals();
        }
        else {
            level.csg_air_brush(brush);
        }
    }
    panel->refresh();
    redraw_all_viewports();
    return true;
}

// Makes the box; by default the tool then goes back to Select. A refused box stays to be changed.
static void commit_box(CDedLevel& level)
{
    std::string error;
    if (!create_brush(level, g_tool.box, error)) {
        show_refusal(error.c_str());
        return;
    }
    end_box();
    if (!g_editor_settings.draw_brush_stays_active) {
        gizmo_select_tool();
    }
}

// A click in the box's view: places the base point, then the rectangle, then in 3D the height; the last one makes
// the box. In a 2D view the rectangle makes it, one grid step deep.
static void click(CDedLevel& level, EditorViewport& view, const EditorRay& ray, float x, float y)
{
    Box& box = g_tool.box;
    switch (g_tool.stage) {
        case Stage::base: {
            Box placed;
            if (!base_point(level, view, ray, x, y, placed)) return;
            box = placed;
            g_tool.view = &view;
            g_tool.view_type = view.view_type;
            g_tool.stage = Stage::rectangle;
            g_tool.preview = false;
            g_tool.vertices_ready = false;
            save_status();
            show_size_status(level);
            break;
        }
        case Stage::rectangle: {
            Vector3 corner;
            if (rectangle_corner(level, box, ray, !box.flat_view, x, y, corner)) {
                box.b = corner;
            }
            const float w = rectangle_size(box, width_axis(box.axis));
            const float d = rectangle_size(box, depth_axis(box.axis));
            if (too_small(w) || too_small(d)) {
                show_refusal("Draw brush: no width or depth");
                return;
            }
            if (w > max_extent || d > max_extent) {
                show_refusal("Draw brush: too large");
                return;
            }
            if (box.flat_view) {
                box.height = level.grid_size;
                commit_box(level);
                break;
            }
            box.height = 0.0f;
            g_tool.stage = Stage::height;
            g_tool.vertices_ready = false;
            g_tool.refusal_shown = false;
            show_size_status(level);
            break;
        }
        case Stage::height: {
            float h = 0.0f;
            if (box_height(level, box, ray, x, y, h)) {
                box.height = h;
            }
            if (too_small(box.height)) {
                show_refusal("Draw brush: no height");
                return;
            }
            commit_box(level);
            break;
        }
    }
    g_tool.updated = 0;
    editor_views_mark_repaint_all();
}

static bool view_latched(const EditorViewport& view)
{
    return view.lbutton_held || view.rbutton_held || view.mbutton_held;
}

static void hide_preview()
{
    if (g_tool.preview) {
        g_tool.preview = false;
        editor_views_mark_repaint_all();
    }
}

// The preview follows the cursor with no button held: over any view before a box is begun, then over the box's view.
static void hover_tick(CDedLevel& level)
{
    POINT cursor{};
    if (!GetCursorPos(&cursor)) return;
    const HWND main = GetMainFrameHandle();
    // Another program is in front, or a modal dialog is open.
    if (!main || !IsWindowEnabled(main) || GetForegroundWindow() != main) {
        if (drawing()) {
            end_box();
        }
        hide_preview();
        return;
    }
    // Its ray casts against level geometry a build is remaking
    if (level.build_running) {
        hide_preview();
        return;
    }
    const bool snap = gizmo_snapping();
    const bool vertex_snap = gizmo_vertex_snap();
    const bool moved = cursor.x != g_tool.cursor.x || cursor.y != g_tool.cursor.y;
    const DWORD now = GetTickCount();
    // Before a box only a move or a setting changes the point; a box's view may move under a still cursor.
    const bool unchanged =
        !moved && snap == g_tool.snap && vertex_snap == g_tool.vertex_snap && level.grid_size == g_tool.grid;
    if (unchanged && g_tool.updated != 0 && (g_tool.stage == Stage::base || now - g_tool.updated < update_ms)) {
        return;
    }
    g_tool.cursor = cursor;
    g_tool.snap = snap;
    g_tool.vertex_snap = vertex_snap;
    g_tool.grid = level.grid_size;
    g_tool.updated = now;
    auto* view = static_cast<EditorViewport*>(editor_view_under_cursor(cursor));
    POINT client = cursor;
    if (!view || view_latched(*view) || modern_camera_active() || !ScreenToClient(editor_view_hwnd(view), &client)) {
        hide_preview();
        return;
    }
    if (drawing() && view != g_tool.view) return;
    view->setup_gr(0);
    const float x = static_cast<float>(client.x), y = static_cast<float>(client.y);
    const EditorRay ray = editor_screen_ray(x, y);
    Box& box = g_tool.box;
    bool changed = false;
    switch (g_tool.stage) {
        case Stage::base: {
            Box placed;
            const bool shown = base_point(level, *view, ray, x, y, placed);
            if (shown != g_tool.preview || !(placed.a == g_tool.preview_point)) {
                g_tool.preview = shown;
                g_tool.preview_point = placed.a;
                editor_views_mark_repaint_all();
            }
            return;
        }
        case Stage::rectangle: {
            Vector3 corner;
            if (rectangle_corner(level, box, ray, !box.flat_view, x, y, corner) && !(corner == box.b)) {
                box.b = corner;
                changed = true;
            }
            if (box.flat_view && box.height != level.grid_size) {
                box.height = level.grid_size;
                changed = true;
            }
            break;
        }
        case Stage::height: {
            float h = 0.0f;
            if (box_height(level, box, ray, x, y, h) && h != box.height) {
                box.height = h;
                changed = true;
            }
            break;
        }
    }
    if (changed) {
        editor_views_mark_repaint_all();
    }
    if (changed || now - g_tool.refused >= refusal_ms) {
        g_tool.refusal_shown = false;
    }
    if (!g_tool.refusal_shown) {
        show_size_status(level);
    }
}

// ─── Preview ────────────────────────────────────────────────────────────────

static void draw_line(const Vector3& a, const Vector3& b)
{
    gr_line_3d(&a, &b, mode_overlay);
}

static void draw_box_edges(const Vector3& lo, const Vector3& hi)
{
    auto corner = [&](int i) {
        return Vector3{(i & 4) ? hi.x : lo.x, (i & 2) ? hi.y : lo.y, (i & 1) ? hi.z : lo.z};
    };
    for (int i = 0; i < 8; i++) {
        for (int bit : {1, 2, 4}) {
            if (!(i & bit)) {
                draw_line(corner(i), corner(i | bit));
            }
        }
    }
}

void draw_brush_request_toggle()
{
    g_toggle_requested = true;
}

bool draw_brush_active()
{
    return g_tool.active;
}

bool draw_brush_drawing()
{
    return drawing();
}

void draw_brush_cancel()
{
    if (drawing()) {
        end_box();
    }
}

void draw_brush_turn_off()
{
    if (!g_tool.active) return;
    draw_brush_cancel();
    g_tool = Tool{};
    editor_views_mark_repaint_all();
}

void draw_brush_toggle()
{
    try {
        if (g_tool.active) {
            draw_brush_turn_off();
            return;
        }
        CDedLevel* level = CDedLevel::Get();
        if (!level || gizmo_dragging() || mover_path_dragging()) return;
        if (terrain_paint_panel_open()) {
            show_notice("Draw brush: close Terrain Tools first");
            return;
        }
        const BrushModePanel* panel = brush_mode_panel();
        if (!panel || !shape_supported(panel->shape)) {
            show_notice("Draw brush: not for this shape");
            return;
        }
        // As the Brush mode key does (0x0047C787)
        if (level->edit_mode != DedEditMode::Brush && level->set_edit_mode(DedEditMode::Brush)) {
            if (const HWND bar = g_main_frame ? g_main_frame->top_bar_hwnd() : nullptr) {
                SendDlgItemMessageA(bar, editor_mode_combo, CB_SELECTSTRING, static_cast<WPARAM>(-1),
                                    reinterpret_cast<LPARAM>("Brush"));
            }
        }
        if (level->edit_mode != DedEditMode::Brush) return;
        end_notice(false);
        g_tool = Tool{};
        g_tool.active = true;
        g_tool.escape_down = g_dinput_keys[DIK_ESCAPE] != 0;
        editor_views_mark_repaint_all();
    }
    catch (const std::exception& e) {
        xlog::error("[DrawBrush] toggle: {}", e.what());
    }
}

bool draw_brush_view_lbutton_down(EditorViewport* view, UINT flags, int x, int y)
{
    if (!g_tool.active) return false;
    try {
        CDedLevel* level = CDedLevel::Get();
        const HWND main = GetMainFrameHandle();
        if (!level || level->edit_mode != DedEditMode::Brush || !editor_is_view(view) || !main ||
            !IsWindowEnabled(main)) {
            return false;
        }
        // Shift and Alt clicks stay the camera's and the marquee's, Ctrl clicks the selection's until a box is begun.
        if ((flags & (MK_SHIFT | MK_RBUTTON | MK_MBUTTON)) || GetKeyState(VK_MENU) < 0) return false;
        if ((flags & MK_CONTROL) && !drawing()) return false;
        if (view_latched(*view) || editor_transform_key_held() || level->transform_in_progress ||
            level->transform_mode != 0) {
            return false;
        }
        // A box belongs to its view: a click in another drops it and begins one there.
        if (drawing() && view != g_tool.view) {
            end_box();
        }
        view->setup_gr(0);
        const float fx = static_cast<float>(x), fy = static_cast<float>(y);
        click(*level, *view, editor_screen_ray(fx, fy), fx, fy);
        return true;
    }
    catch (const std::exception& e) {
        xlog::error("[DrawBrush] press: {}", e.what());
        draw_brush_cancel();
        return false;
    }
}

bool draw_brush_view_rbutton_down(UINT flags, int x, int y)
{
    if (!drawing()) return false;
    // Only a plain one: Shift, Ctrl and Alt stay stock's mouse look and move-camera-here, and the view's label its
    // view type menu.
    if ((flags & (MK_SHIFT | MK_CONTROL | MK_LBUTTON | MK_MBUTTON)) || GetKeyState(VK_MENU) < 0 ||
        (x < editor_view_label_width && y < editor_view_label_height)) {
        return false;
    }
    draw_brush_cancel();
    return true;
}

void draw_brush_idle()
{
    try {
        end_notice(true);
        if (g_toggle_requested) {
            g_toggle_requested = false;
            draw_brush_toggle();
        }
        if (g_tool.active) {
            const CDedLevel* level = CDedLevel::Get();
            const BrushModePanel* panel = brush_mode_panel();
            if (!level || level->edit_mode != DedEditMode::Brush || terrain_paint_panel_open() || !panel ||
                !shape_supported(panel->shape)) {
                draw_brush_turn_off();
            }
        }
        sync_panel_button();
        if (!g_tool.active) return;
        CDedLevel& level = *CDedLevel::Get();
        // Esc drops the box being drawn, or with none turns the tool off; not while typing in a field. Its edge is
        // tracked whatever has the focus, so a key still held as a view gets the focus is no press.
        const bool escape = g_dinput_keys[DIK_ESCAPE] != 0;
        const bool escape_pressed = escape && !g_tool.escape_down && bindings_focus_on_views() &&
                                    bindings_keys_usable(GetFocus());
        g_tool.escape_down = escape;
        if (escape_pressed) {
            if (drawing()) {
                end_box();
            }
            else {
                draw_brush_turn_off();
            }
            return;
        }
        // A view turned to another type (its label's menu) would fit the box with the other projection.
        if (drawing() && (!editor_is_view(g_tool.view) || g_tool.view->view_type != g_tool.view_type)) {
            end_box();
            return;
        }
        hover_tick(level);
    }
    catch (const std::exception& e) {
        xlog::error("[DrawBrush] idle: {}", e.what());
        draw_brush_cancel();
    }
}

void draw_brush_render_view()
{
    const CDedLevel* level = CDedLevel::Get();
    if (!g_tool.active || !level) return;
    Box box = g_tool.box;
    if (g_tool.stage == Stage::base) {
        if (!g_tool.preview) return;
        const float r = std::max(0.15f, level->grid_size * 0.25f);
        const Vector3& p = g_tool.preview_point;
        editor_gr_flush();
        set_draw_color(preview_r, preview_g, preview_b, 255);
        for (int axis = 0; axis < 3; axis++) {
            draw_line(p - unit_axis(axis, r), p + unit_axis(axis, r));
        }
        editor_gr_flush();
        return;
    }
    // 3D: the rectangle as a thin slab on its plane; 2D: the box it makes
    if (g_tool.stage == Stage::rectangle && !box.flat_view) {
        box.height = slab_thickness;
        box.centered = true;
    }
    else {
        box.height = std::max(box.height, slab_thickness);
    }
    Vector3 lo, hi;
    bounds(box, lo, hi);
    if (!is_finite(lo) || !is_finite(hi)) return;
    editor_gr_flush();
    set_draw_color(preview_r, preview_g, preview_b, 255);
    draw_box_edges(lo, hi);
    const BrushModePanel* panel = brush_mode_panel();
    const DrawShape* shape = panel && !box.centered ? draw_shape(panel->shape) : nullptr;
    // Alpine's shapes as they will be made, from the box's own height (not the drawn slab's), once it has one
    BrushPrimitiveMesh mesh;
    if (shape && brush_primitive_shape(shape->shape) && !too_small(g_tool.box.height)) {
        Vector3 made_lo, made_hi;
        bounds(g_tool.box, made_lo, made_hi);
        Vector3 local_size;
        const Matrix3 orient = shape->frame(g_tool.box, made_hi - made_lo, local_size);
        if (brush_primitive_mesh(shape->shape, local_size, mesh)) {
            const Vector3 center = (made_lo + made_hi) * 0.5f;
            for (const std::vector<int>& face : mesh.faces) {
                for (size_t i = 0; i < face.size(); i++) {
                    const int a = face[i], b = face[(i + 1) % face.size()];
                    // Each edge once: its other face has it the other way
                    if (a < b) {
                        draw_line(orient * mesh.positions[a] + center, orient * mesh.positions[b] + center);
                    }
                }
            }
        }
    }
    // A Wedge's slope, from the first corner's base to the second's top, once the box has its height
    if (shape && shape->slope && mesh.faces.empty()) {
        int side = 0;
        const int run = slope_run(box, side);
        for (const float side_at : {component(lo, side), component(hi, side)}) {
            Vector3 low = box.a, high = box.b;
            component(low, box.axis) = box.level;
            component(high, box.axis) = box.level + box.sign * box.height;
            component(low, side) = side_at;
            component(high, side) = side_at;
            component(low, run) = component(box.a, run);
            component(high, run) = component(box.b, run);
            draw_line(low, high);
        }
    }
    editor_gr_flush();
}

// The views and the frame may be gone already: nothing is repainted or shown.
void draw_brush_level_reset()
{
    if (editor_main_frame_alive()) {
        restore_status();
    }
    g_tool = Tool{};
    g_toggle_requested = false;
}

void draw_brush_panel_created(HWND hwnd)
{
    const std::string tip = draw_tip();
    const DialogTooltip tips[] = {{IDC_BRUSH_DRAW, tip.c_str()}};
    alpine_dlg_add_tooltips(hwnd, tips);
    SetWindowSubclass(hwnd, panel_proc, 1, 0);
    sync_panel_button();
}

void draw_brush_bindings_changed()
{
    if (const HWND hwnd = panel_window(brush_mode_panel())) {
        alpine_dlg_update_tooltip(hwnd, IDC_BRUSH_DRAW, draw_tip().c_str());
    }
}
