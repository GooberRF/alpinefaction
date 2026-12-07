#include <windows.h>
#include <commctrl.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <numbers>
#include <vector>
#include <patch_common/CallHook.h>
#include <patch_common/FunHook.h>
#include <xlog/xlog.h>
#include "alpine_obj.h"
#include "alpine_spinner.h"
#include "brush_import.h"
#include "brush_primitives.h"
#include "geometry.h"
#include "level.h"
#include "mfc_types.h"
#include "resources.h"
#include "vtypes.h"

namespace
{

struct Settings
{
    // x width, y height, z depth
    Vector3 stairs_size{4.0f, 2.0f, 4.0f};
    bool rise_mode = false;
    int steps = 8;
    float rise = 0.25f;
    bool collision_ramp = false;
    Vector3 arch_size{4.0f, 4.0f, 4.0f};
    int arch_sides = 8;
    Vector3 pyramid_size{4.0f, 4.0f, 4.0f};
    float pyramid_top = 0.0f;
};

// What the cookie cutter was built from
struct Cutter
{
    GSolid* solid = nullptr; // only compared: stock frees it when another shape's cutter replaces it
    BrushPanelShape shape = BrushPanelShape::box;
    Vector3 size;
    int steps = 1;
};

} // namespace

// The stock shape spinners' range (0x0043E094)
static constexpr float min_size = 0.01f;
static constexpr float max_size = 10000.0f;
// The smallest grid step: no step is made shallower or shorter than this, and an arch's straight part below it is none.
static constexpr float min_feature = 1e-3f;
static constexpr int max_steps = 64;
static constexpr int min_arch_sides = 2;
static constexpr int max_arch_sides = 32;
// Build Geometry splits a face with more corners (0x004A6950).
static constexpr int max_face_corners = 16;
// Any texture with "invisible" in its name makes its faces invisible at Build (0x0041D3C0); this one is stock.
static constexpr char ramp_texture[] = "sld_invisible01.tga";

static Settings g_settings;
static Cutter g_cutter;
static bool g_cutter_dirty = true;
static HWND g_settings_dialog = nullptr;

// ─── Geometry ───────────────────────────────────────────────────────────────

// A face given counterclockwise as seen from outside, stored the other way, as the stock builders wind theirs; split
// into a fan of runs from its first corner when it has more corners than Build Geometry keeps in one face.
static void add_face(BrushPrimitiveMesh& mesh, std::vector<int> loop)
{
    std::reverse(loop.begin(), loop.end());
    const int n = static_cast<int>(loop.size());
    if (n <= max_face_corners) {
        mesh.faces.push_back(std::move(loop));
        return;
    }
    for (int start = 1; start < n - 1; start += max_face_corners - 2) {
        const int end = std::min(start + max_face_corners - 2, n - 1);
        std::vector<int> piece{loop[0]};
        piece.insert(piece.end(), loop.begin() + start, loop.begin() + end + 1);
        mesh.faces.push_back(std::move(piece));
    }
}

// Steps from the bottom front (-Z) to the top back, each `size.y / steps` high and `size.z / steps` deep. Each side is
// cut into one column under each step, the column after the first carrying the corner of the step before on its
// front edge, where that step's riser starts; the floor is one quad under each column.
static void stairs_mesh(const Vector3& size, int steps, BrushPrimitiveMesh& mesh)
{
    const float hx = size.x * 0.5f, hy = size.y * 0.5f, hz = size.z * 0.5f;
    const float rise = size.y / steps, tread = size.z / steps;
    auto z_at = [&](int i) { return i == steps ? hz : -hz + tread * i; };
    auto y_at = [&](int i) { return i == steps ? hy : -hy + rise * i; };
    // Per side, left (-X) then right: floor corners 0..steps, step i's front top (i = 1..steps), its back top
    const int per_side = 3 * steps + 1;
    for (const float x : {-hx, hx}) {
        for (int i = 0; i <= steps; i++) {
            mesh.positions.push_back({x, -hy, z_at(i)});
        }
        for (int i = 1; i <= steps; i++) {
            mesh.positions.push_back({x, y_at(i), z_at(i - 1)});
        }
        for (int i = 1; i <= steps; i++) {
            mesh.positions.push_back({x, y_at(i), z_at(i)});
        }
    }
    auto floor = [&](int side, int i) { return side * per_side + i; };
    auto front = [&](int side, int i) { return side * per_side + steps + i; };
    auto back = [&](int side, int i) { return side * per_side + 2 * steps + i; };
    for (int i = 1; i <= steps; i++) {
        add_face(mesh, {floor(0, i - 1), floor(1, i - 1), floor(1, i), floor(0, i)});
        add_face(mesh, {front(0, i), back(0, i), back(1, i), front(1, i)});
        const int riser_l = i == 1 ? floor(0, 0) : back(0, i - 1);
        const int riser_r = i == 1 ? floor(1, 0) : back(1, i - 1);
        add_face(mesh, {riser_l, front(0, i), front(1, i), riser_r});
        std::vector<int> left{floor(0, i - 1), floor(0, i), back(0, i), front(0, i)};
        std::vector<int> right{floor(1, i - 1), front(1, i), back(1, i), floor(1, i)};
        if (i > 1) {
            left.push_back(back(0, i - 1));
            right.insert(right.begin() + 1, back(1, i - 1));
        }
        add_face(mesh, std::move(left));
        add_face(mesh, std::move(right));
    }
    add_face(mesh, {floor(0, steps), floor(1, steps), back(1, steps), back(0, steps)});
}

// The stairs' collision ramp in their frame: a wedge as large as the stairs, moved one tread forward, so its slope runs
// through every step's front top edge and a player walks up it without catching on a step.
static void ramp_mesh(const Vector3& size, int steps, BrushPrimitiveMesh& mesh)
{
    const float hx = size.x * 0.5f, hy = size.y * 0.5f, hz = size.z * 0.5f;
    const float tread = size.z / steps;
    // Per side: the foot, the bottom back, the top back
    for (const float x : {-hx, hx}) {
        mesh.positions.push_back({x, -hy, -hz - tread});
        mesh.positions.push_back({x, -hy, hz - tread});
        mesh.positions.push_back({x, hy, hz - tread});
    }
    add_face(mesh, {0, 3, 4, 1});
    add_face(mesh, {1, 4, 5, 2});
    add_face(mesh, {0, 2, 5, 3});
    add_face(mesh, {0, 1, 2});
    add_face(mesh, {3, 5, 4});
}

// A box whose top is a half ellipse across the width, `size.x / 2` high (at most the height) in `sides` segments,
// open along Z. With an odd count no corner lies on the crown, so the vault is stretched up until the two highest do:
// the shape fills its size exactly whatever the count.
static void arch_mesh(const Vector3& size, int sides, BrushPrimitiveMesh& mesh)
{
    const float hx = size.x * 0.5f, hy = size.y * 0.5f, hz = size.z * 0.5f;
    float vault = std::min(hx, size.y);
    if (size.y - vault < min_feature) {
        vault = size.y;
    }
    const float spring = hy - vault;
    const int crown = sides / 2;
    const double crown_sin = std::sin(std::numbers::pi * crown / sides);
    // The profile counterclockwise from +Z: the floor corners (with a straight part), then the vault right to left,
    // mirrored so its two halves match exactly
    std::vector<Vector3> profile;
    if (vault < size.y) {
        profile.push_back({-hx, -hy, 0.0f});
        profile.push_back({hx, -hy, 0.0f});
    }
    std::vector<Vector3> arc(sides + 1);
    for (int k = 0; k <= sides; k++) {
        if (2 * k > sides) {
            arc[k] = {-arc[sides - k].x, arc[sides - k].y, 0.0f};
        }
        else if (k == 0) {
            arc[k] = {hx, spring, 0.0f};
        }
        else if (k == crown) {
            arc[k] = {2 * k == sides ? 0.0f : static_cast<float>(hx * std::cos(std::numbers::pi * k / sides)), hy,
                      0.0f};
        }
        else {
            const double angle = std::numbers::pi * k / sides;
            arc[k] = {static_cast<float>(hx * std::cos(angle)),
                      spring + static_cast<float>(vault * std::sin(angle) / crown_sin), 0.0f};
        }
    }
    profile.insert(profile.end(), arc.begin(), arc.end());
    const int n = static_cast<int>(profile.size());
    for (const float z : {-hz, hz}) {
        for (const Vector3& p : profile) {
            mesh.positions.push_back({p.x, p.y, z});
        }
    }
    std::vector<int> back_cap, front_cap;
    for (int i = 0; i < n; i++) {
        front_cap.push_back(n + i);
        back_cap.push_back(n - 1 - i);
        const int j = (i + 1) % n;
        add_face(mesh, {i, j, n + j, n + i});
    }
    add_face(mesh, std::move(front_cap));
    add_face(mesh, std::move(back_cap));
}

// Its base the full width and depth, its top `top` of them. A top side under min_feature closes to its middle, so the
// top is a rectangle, a ridge or a point.
static void pyramid_mesh(const Vector3& size, float top, BrushPrimitiveMesh& mesh)
{
    const float hx = size.x * 0.5f, hy = size.y * 0.5f, hz = size.z * 0.5f;
    const float corners[4][2] = {{-hx, -hz}, {hx, -hz}, {hx, hz}, {-hx, hz}};
    for (const auto& c : corners) {
        mesh.positions.push_back({c[0], -hy, c[1]});
    }
    const float top_x = top * size.x < min_feature ? 0.0f : top;
    const float top_z = top * size.z < min_feature ? 0.0f : top;
    int top_corner[4];
    for (int k = 0; k < 4; k++) {
        const Vector3 p{corners[k][0] * top_x, hy, corners[k][1] * top_z};
        const auto found = std::find(mesh.positions.begin() + 4, mesh.positions.end(), p);
        top_corner[k] = static_cast<int>(found - mesh.positions.begin());
        if (found == mesh.positions.end()) {
            mesh.positions.push_back(p);
        }
    }
    // A loop with the corners the top closed dropped
    auto add_closed_face = [&](std::vector<int> loop) {
        loop.erase(std::unique(loop.begin(), loop.end()), loop.end());
        if (loop.size() > 1 && loop.front() == loop.back()) {
            loop.pop_back();
        }
        if (loop.size() >= 3) {
            add_face(mesh, std::move(loop));
        }
    };
    add_face(mesh, {0, 1, 2, 3});
    add_closed_face({top_corner[0], top_corner[3], top_corner[2], top_corner[1]});
    for (int k = 0; k < 4; k++) {
        const int next = (k + 1) % 4;
        add_closed_face({next, k, top_corner[k], top_corner[next]});
    }
}

// ─── Settings ───────────────────────────────────────────────────────────────

// The steps the settings give stairs `height` high and `depth` deep: in Rise mode as many as fill the height, none
// shallower or shorter than min_feature.
static int stairs_steps(const Settings& s, float height, float depth)
{
    float steps = static_cast<float>(s.steps);
    if (s.rise_mode) {
        steps = s.rise > 0.0f ? std::round(height / s.rise) : 1.0f;
    }
    const float fit = std::floor(std::min(height, depth) / min_feature);
    const float most = std::max(1.0f, std::min(static_cast<float>(max_steps), fit));
    return std::isfinite(steps) ? static_cast<int>(std::clamp(steps, 1.0f, most)) : 1;
}

static bool size_valid(const Vector3& size)
{
    return is_finite(size) && size.x > 0.0f && size.y > 0.0f && size.z > 0.0f;
}

bool brush_primitive_shape(BrushPanelShape shape)
{
    return shape == BrushPanelShape::stairs || shape == BrushPanelShape::arch || shape == BrushPanelShape::pyramid;
}

bool brush_primitive_mesh(BrushPanelShape shape, const Vector3& size, BrushPrimitiveMesh& mesh)
{
    mesh = {};
    if (!size_valid(size)) return false;
    const Settings& s = g_settings;
    switch (shape) {
        case BrushPanelShape::stairs:
            stairs_mesh(size, stairs_steps(s, size.y, size.z), mesh);
            return true;
        case BrushPanelShape::arch:
            arch_mesh(size, std::clamp(s.arch_sides, min_arch_sides, max_arch_sides), mesh);
            return true;
        case BrushPanelShape::pyramid:
            pyramid_mesh(size, std::isfinite(s.pyramid_top) ? std::clamp(s.pyramid_top, 0.0f, 1.0f) : 0.0f, mesh);
            return true;
        default:
            return false;
    }
}

GSolid* brush_primitive_build(BrushPanelShape shape, const Vector3& size)
{
    BrushPrimitiveMesh mesh;
    if (!brush_primitive_mesh(shape, size, mesh)) return nullptr;
    return build_textured_brush_solid(mesh.positions, mesh.faces);
}

// The panel's size for the shape, in the stock spinners' range
static Vector3 settings_size(BrushPanelShape shape)
{
    const Settings& s = g_settings;
    Vector3 size = shape == BrushPanelShape::stairs ? s.stairs_size
                   : shape == BrushPanelShape::arch ? s.arch_size
                                                    : s.pyramid_size;
    for (float* v : {&size.x, &size.y, &size.z}) {
        *v = std::isnan(*v) ? min_size : std::clamp(*v, min_size, max_size);
    }
    return size;
}

// ─── Collision ramp ─────────────────────────────────────────────────────────

// A Solid detail brush, so it never seals or splits rooms, with the invisible texture on every face. One step has no
// edge to smooth (the wedge would lie in front of it). Into the type 1 undo entry insert_brush opened for the stairs,
// as Duplicate puts several clones in one (0x00412CB8): its undo and redo (0x0043D470) unlink and relink every brush
// in it.
static void add_ramp(CDedLevel& level, BrushNode& stairs, const Vector3& size, int steps)
{
    if (stairs.brush_type != BRUSH_TYPE_SOLID || steps < 2) return;
    UndoEntry* entry = undo_stack_top(level.undo_stack);
    if (!entry || entry->type != undo_create_brushes || entry->brushes.size != 1 ||
        entry->brushes.data_ptr[0] != &stairs) {
        xlog::warn("[BrushPrimitives] no undo entry for the stairs: no collision ramp");
        return;
    }
    // A missing file would load as the stand-in checker (0x004BC9C0), never as invisible.
    const int bitmap = alpine_dlg_resolve_bitmap(ramp_texture);
    if (bitmap < 0) {
        xlog::warn("[BrushPrimitives] {} not found: no collision ramp", ramp_texture);
        return;
    }
    BrushPrimitiveMesh mesh;
    ramp_mesh(size, steps, mesh);
    // Create Brush inserts with the texturer set to keep faces as they are (0x0043E959); the ramp's faces get the
    // default mode's projection, as the shape builders give theirs.
    const int texture_mode = boolean_face_texture_mode;
    boolean_face_texture_mode = boolean_face_texture_default;
    GSolid* solid = build_textured_brush_solid(mesh.positions, mesh.faces);
    boolean_face_texture_mode = texture_mode;
    if (!solid) {
        xlog::warn("[BrushPrimitives] the collision ramp was not made");
        return;
    }
    for (GFace* face = solid->face_list_head; face; face = face->next_solid) {
        face->bitmap_id = bitmap;
    }
    // A Solid brush's faces point out, as Create Brush leaves them after its CSG (0x0043E978)
    solid->flip_normals();
    BrushNode* ramp = insert_detail_solid_brush(&level, solid, stairs.pos, stairs.orient);
    if (!ramp) return;
    ramp->state = stairs.state;
    entry->brushes.push_back(ramp);
    // Detail is not carved into the level geometry until a build
    level.mark_geometry_dirty();
}

void brush_primitive_add_ramp(CDedLevel& level, BrushNode& stairs, const Vector3& size)
{
    if (g_settings.collision_ramp && size_valid(size)) {
        add_ramp(level, stairs, size, stairs_steps(g_settings, size.y, size.z));
    }
}

// ─── Settings dialog ────────────────────────────────────────────────────────

static int settings_template(BrushPanelShape shape)
{
    return shape == BrushPanelShape::stairs ? IDD_BRUSH_STAIRS
           : shape == BrushPanelShape::arch ? IDD_BRUSH_ARCH
                                            : IDD_BRUSH_PYRAMID;
}

static Vector3& dialog_size(BrushPanelShape shape)
{
    Settings& s = g_settings;
    return shape == BrushPanelShape::stairs ? s.stairs_size : shape == BrushPanelShape::arch ? s.arch_size : s.pyramid_size;
}

// The dialog's shape is kept as shape + 1 in GWLP_USERDATA, 0 while its fields are written: their EN_CHANGE then
// leaves the settings alone, which keep their exact values rather than the rounded ones shown.
static LONG_PTR dialog_data(BrushPanelShape shape)
{
    return static_cast<LONG_PTR>(shape) + 1;
}

// As the stock shape fields show their value (0x0044B180): max_decimals, trailing zeros dropped down to two
static void set_size_field(HWND hdlg, int id, float value, int max_decimals = 5)
{
    char text[32];
    std::snprintf(text, sizeof(text), "%.*f", max_decimals, static_cast<double>(value));
    if (const char* dot = std::strchr(text, '.')) {
        const std::size_t min_len = static_cast<std::size_t>(dot - text) + 3;
        for (std::size_t len = std::strlen(text); len > min_len && text[len - 1] == '0';) {
            text[--len] = '\0';
        }
    }
    SetDlgItemTextA(hdlg, id, text);
}

// The field's number, one past the float range the largest; false for none, as while one is being typed.
static bool read_field(HWND hdlg, int id, float& value)
{
    char text[32] = {};
    GetDlgItemTextA(hdlg, id, text, sizeof(text));
    char* end = nullptr;
    const double v = std::strtod(text, &end);
    while (end && *end == ' ') {
        end++;
    }
    if (end == text || !end || *end != '\0' || std::isnan(v)) return false;
    value = static_cast<float>(std::clamp(v, -1e30, 1e30));
    return true;
}

static void settings_changed()
{
    g_cutter_dirty = true;
    editor_views_mark_repaint_all();
}

// Steps and Rise: the one the mode doesn't set shows what the other makes of the height.
static void show_stairs_mode(HWND hdlg)
{
    const Settings& s = g_settings;
    const Vector3 size = settings_size(BrushPanelShape::stairs);
    const int steps = stairs_steps(s, size.y, size.z);
    CheckRadioButton(hdlg, IDC_PRIM_STEPS_MODE, IDC_PRIM_RISE_MODE, s.rise_mode ? IDC_PRIM_RISE_MODE : IDC_PRIM_STEPS_MODE);
    const int shown = s.rise_mode ? IDC_PRIM_STEPS : IDC_PRIM_RISE;
    for (const int id : {IDC_PRIM_STEPS, IDC_PRIM_RISE}) {
        SendDlgItemMessageA(hdlg, id, EM_SETREADONLY, id == shown, 0);
    }
    EnableWindow(GetDlgItem(hdlg, IDC_PRIM_STEPS_SPIN), !s.rise_mode);
    EnableWindow(GetDlgItem(hdlg, IDC_PRIM_RISE_SPIN), s.rise_mode);
    if (s.rise_mode) {
        SetDlgItemInt(hdlg, IDC_PRIM_STEPS, steps, FALSE);
    }
    else {
        set_size_field(hdlg, IDC_PRIM_RISE, size.y / steps, 3);
    }
}

// The value a field gives, written back to it (one showing what the other Stairs mode makes is show_stairs_mode's).
static void show_field(HWND hdlg, BrushPanelShape shape, int id)
{
    const Settings& s = g_settings;
    const Vector3& size = dialog_size(shape);
    const LONG_PTR data = GetWindowLongPtrA(hdlg, GWLP_USERDATA);
    SetWindowLongPtrA(hdlg, GWLP_USERDATA, 0);
    switch (id) {
        case IDC_PRIM_WIDTH:
            set_size_field(hdlg, id, size.x);
            break;
        case IDC_PRIM_HEIGHT:
            set_size_field(hdlg, id, size.y);
            break;
        case IDC_PRIM_DEPTH:
            set_size_field(hdlg, id, size.z);
            break;
        case IDC_PRIM_STEPS:
            if (!s.rise_mode) {
                SetDlgItemInt(hdlg, id, s.steps, FALSE);
            }
            break;
        case IDC_PRIM_RISE:
            if (s.rise_mode) {
                set_size_field(hdlg, id, s.rise, 3);
            }
            break;
        case IDC_PRIM_SIDES:
            SetDlgItemInt(hdlg, id, s.arch_sides, FALSE);
            break;
        case IDC_PRIM_TOP:
            set_size_field(hdlg, id, s.pyramid_top);
            break;
    }
    SetWindowLongPtrA(hdlg, GWLP_USERDATA, data);
}

// Enter in a field shows the value it gives, as leaving it does; the panel's dialog manager would take it otherwise.
static LRESULT CALLBACK field_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR subclass_id, DWORD_PTR)
{
    switch (msg) {
        case WM_GETDLGCODE:
            if (wp == VK_RETURN) {
                return DefSubclassProc(hwnd, msg, wp, lp) | DLGC_WANTALLKEYS;
            }
            break;
        case WM_KEYDOWN:
            if (wp == VK_RETURN) {
                const HWND hdlg = GetParent(hwnd);
                if (const LONG_PTR data = GetWindowLongPtrA(hdlg, GWLP_USERDATA)) {
                    show_field(hdlg, static_cast<BrushPanelShape>(data - 1), GetDlgCtrlID(hwnd));
                }
                return 0;
            }
            break;
        case WM_CHAR:
            if (wp == '\r') return 0;
            break;
        case WM_NCDESTROY:
            RemoveWindowSubclass(hwnd, field_proc, subclass_id);
            break;
    }
    return DefSubclassProc(hwnd, msg, wp, lp);
}

static void init_settings_dialog(HWND hdlg, BrushPanelShape shape)
{
    std::vector<int> fields{IDC_PRIM_WIDTH, IDC_PRIM_HEIGHT, IDC_PRIM_DEPTH};
    alpine_spinner_init(hdlg, IDC_PRIM_WIDTH, IDC_PRIM_WIDTH_SPIN, 0.1f, min_size, max_size, 2);
    alpine_spinner_init(hdlg, IDC_PRIM_HEIGHT, IDC_PRIM_HEIGHT_SPIN, 0.1f, min_size, max_size, 2);
    alpine_spinner_init(hdlg, IDC_PRIM_DEPTH, IDC_PRIM_DEPTH_SPIN, 0.1f, min_size, max_size, 2);
    switch (shape) {
        case BrushPanelShape::stairs:
            alpine_spinner_init_int(hdlg, IDC_PRIM_STEPS, IDC_PRIM_STEPS_SPIN, 1, 1, max_steps);
            // Down to the shallowest step the stairs make
            alpine_spinner_init(hdlg, IDC_PRIM_RISE, IDC_PRIM_RISE_SPIN, 0.01f, min_feature, max_size, 3);
            CheckDlgButton(hdlg, IDC_PRIM_RAMP, g_settings.collision_ramp ? BST_CHECKED : BST_UNCHECKED);
            fields.insert(fields.end(), {IDC_PRIM_STEPS, IDC_PRIM_RISE});
            break;
        case BrushPanelShape::arch:
            alpine_spinner_init_int(hdlg, IDC_PRIM_SIDES, IDC_PRIM_SIDES_SPIN, 1, min_arch_sides, max_arch_sides);
            fields.push_back(IDC_PRIM_SIDES);
            break;
        default:
            alpine_spinner_init(hdlg, IDC_PRIM_TOP, IDC_PRIM_TOP_SPIN, 0.05f, 0.0f, 1.0f, 2);
            fields.push_back(IDC_PRIM_TOP);
            break;
    }
    SetWindowLongPtrA(hdlg, GWLP_USERDATA, dialog_data(shape));
    for (const int id : fields) {
        SetWindowSubclass(GetDlgItem(hdlg, id), field_proc, 1, 0);
        show_field(hdlg, shape, id);
    }
    if (shape == BrushPanelShape::stairs) {
        show_stairs_mode(hdlg);
    }
}

// A field typed in or spun, its value taken into the setting's range; one showing what the other Stairs mode makes is
// left alone, as is one holding no number yet.
static void field_changed(HWND hdlg, BrushPanelShape shape, int id)
{
    Settings& s = g_settings;
    Vector3& size = dialog_size(shape);
    float value = 0.0f;
    if (!read_field(hdlg, id, value)) return;
    switch (id) {
        case IDC_PRIM_WIDTH:
            size.x = std::clamp(value, min_size, max_size);
            break;
        case IDC_PRIM_HEIGHT:
            size.y = std::clamp(value, min_size, max_size);
            break;
        case IDC_PRIM_DEPTH:
            size.z = std::clamp(value, min_size, max_size);
            break;
        case IDC_PRIM_STEPS:
            if (s.rise_mode) return;
            s.steps = static_cast<int>(std::clamp(value, 1.0f, static_cast<float>(max_steps)));
            break;
        case IDC_PRIM_RISE:
            if (!s.rise_mode) return;
            s.rise = std::clamp(value, min_feature, max_size);
            break;
        case IDC_PRIM_SIDES:
            s.arch_sides = static_cast<int>(std::clamp(value, static_cast<float>(min_arch_sides),
                                                       static_cast<float>(max_arch_sides)));
            break;
        case IDC_PRIM_TOP:
            s.pyramid_top = std::clamp(value, 0.0f, 1.0f);
            break;
        default:
            return;
    }
    if (shape == BrushPanelShape::stairs && id != IDC_PRIM_WIDTH) {
        show_stairs_mode(hdlg);
    }
    settings_changed();
}

static INT_PTR CALLBACK settings_proc(HWND hdlg, UINT msg, WPARAM wp, LPARAM lp)
{
    const LONG_PTR data = GetWindowLongPtrA(hdlg, GWLP_USERDATA);
    const auto shape = static_cast<BrushPanelShape>(data - 1);
    switch (msg) {
        case WM_INITDIALOG:
            init_settings_dialog(hdlg, static_cast<BrushPanelShape>(lp));
            return TRUE;
        case WM_NOTIFY:
            return alpine_spinner_handle_notify(hdlg, lp) ? TRUE : FALSE;
        case WM_COMMAND: {
            if (!data) break;
            const int id = LOWORD(wp);
            if (HIWORD(wp) == EN_CHANGE) {
                field_changed(hdlg, shape, id);
                return TRUE;
            }
            if (HIWORD(wp) == EN_KILLFOCUS) {
                show_field(hdlg, shape, id);
                return TRUE;
            }
            if (HIWORD(wp) != BN_CLICKED) break;
            Settings& s = g_settings;
            if (id == IDC_PRIM_STEPS_MODE || id == IDC_PRIM_RISE_MODE) {
                if ((id == IDC_PRIM_RISE_MODE) == s.rise_mode) return TRUE;
                // The mode now set takes the exact steps or rise the other one made (not the rounded value shown),
                // so the stairs stay as they are
                const Vector3 size = settings_size(BrushPanelShape::stairs);
                s.steps = stairs_steps(s, size.y, size.z);
                s.rise = size.y / s.steps;
                s.rise_mode = id == IDC_PRIM_RISE_MODE;
                show_field(hdlg, shape, s.rise_mode ? IDC_PRIM_RISE : IDC_PRIM_STEPS);
                show_stairs_mode(hdlg);
                settings_changed();
                return TRUE;
            }
            if (id == IDC_PRIM_RAMP) {
                s.collision_ramp = IsDlgButtonChecked(hdlg, IDC_PRIM_RAMP) == BST_CHECKED;
                return TRUE;
            }
            break;
        }
        case WM_DESTROY:
            if (g_settings_dialog == hdlg) {
                g_settings_dialog = nullptr;
            }
            break;
    }
    return FALSE;
}

static void close_settings_dialog()
{
    if (g_settings_dialog && IsWindow(g_settings_dialog)) {
        DestroyWindow(g_settings_dialog);
    }
    g_settings_dialog = nullptr;
}

// The panel's current_dialog is one of its stock settings dialogs, with its window.
static bool stock_dialog_current(const BrushModePanel& panel)
{
    const void* current = panel.current_dialog;
    const void* const dialogs[] = {panel.box_dialog,  panel.wedge_dialog,  panel.cylinder_dialog, panel.cone_dialog,
                                   panel.sphere_dialog, panel.mesh_dialog, panel.face_dialog};
    return current && std::find(std::begin(dialogs), std::end(dialogs), current) != std::end(dialogs) &&
           IsWindow(WndToHandle(panel.current_dialog));
}

// In the stock dialog's place, which stays current, hidden.
static void open_settings_dialog(BrushModePanel& panel, BrushPanelShape shape)
{
    const HWND hwnd = WndToHandle(&panel);
    const HWND host = WndToHandle(panel.current_dialog);
    RECT rect{};
    if (!hwnd || !host || !GetWindowRect(host, &rect)) return;
    MapWindowPoints(nullptr, hwnd, reinterpret_cast<POINT*>(&rect), 2);
    const HWND dialog = CreateDialogParamA(g_module, MAKEINTRESOURCEA(settings_template(shape)), hwnd, settings_proc,
                                           static_cast<LPARAM>(shape));
    if (!dialog) {
        xlog::error("[BrushPrimitives] settings dialog: error {}", GetLastError());
        return;
    }
    ShowWindow(host, SW_HIDE);
    g_settings_dialog = dialog;
    // After the Type combo in tab order, as stock places its dialogs (0x00483D77)
    SetWindowPos(dialog, WndToHandle(&panel.type_combo), rect.left, rect.top, 0, 0,
                 SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
}

// ─── Brush panel hooks ──────────────────────────────────────────────────────

// The panel's OnInitDialog, at its base OnInitDialog (CDialog::OnInitDialog 0x0052F6AD), which fills the Shape list
// from DLGINIT, before it selects the panel's shape (0x0043EA49).
static int __fastcall panel_base_init_dialog(BrushModePanel* panel);
CallHook<int __fastcall(BrushModePanel*)> panel_base_init_dialog_hook{0x0043EA04, panel_base_init_dialog};
static int __fastcall panel_base_init_dialog(BrushModePanel* panel)
{
    const int result = panel_base_init_dialog_hook.call_target(panel);
    // Its UpdateData (0x0052F6D1) attached the combo.
    const HWND combo = WndToHandle(&panel->shape_combo);
    if (combo && SendMessageA(combo, CB_GETCOUNT, 0, 0) == static_cast<LRESULT>(BrushPanelShape::stairs)) {
        for (const char* name : {"Stairs", "Arch", "Pyramid"}) {
            panel->shape_combo.AddString(name);
        }
    }
    return result;
}

// FUN_0043EB30 (thiscall, RET 4): shows the shape's settings, the stock ones through FUN_00483CE0, which takes the
// rectangle of current_dialog, destroys it and makes the shape's own dialog current. Alpine's own dialog is never
// current: for an Alpine shape a stock dialog stays current, hidden (the Box's when the placeholder of a new panel
// window is current), so stock code always finds one there.
static void __fastcall panel_show_shape_settings(BrushModePanel* panel, int edx, BrushPanelShape shape);
FunHook<decltype(panel_show_shape_settings)> panel_show_shape_settings_hook{0x0043EB30, panel_show_shape_settings};
static void __fastcall panel_show_shape_settings(BrushModePanel* panel, int edx, BrushPanelShape shape)
{
    close_settings_dialog();
    // Stock may free the last cutter built here, and its address may come back for another.
    g_cutter = {};
    if (!brush_primitive_shape(shape)) {
        panel_show_shape_settings_hook.call_target(panel, edx, shape);
        return;
    }
    if (!stock_dialog_current(*panel)) {
        panel_show_shape_settings_hook.call_target(panel, edx, BrushPanelShape::box);
    }
    g_cutter_dirty = true;
    if (stock_dialog_current(*panel)) {
        open_settings_dialog(*panel, shape);
    }
}

// FUN_0043F320 (thiscall): the cookie cutter, rebuilt when its settings changed. Alpine's replaces the cutter as stock's
// rebuilds do (0x0043ED9D); one that cannot be made keeps the old one, as the outline and Create Brush read it unchecked.
static GSolid* __fastcall panel_cutter(BrushModePanel* panel);
FunHook<decltype(panel_cutter)> panel_cutter_hook{0x0043F320, panel_cutter};
static GSolid* __fastcall panel_cutter(BrushModePanel* panel)
{
    const BrushPanelShape shape = panel->shape;
    if (!brush_primitive_shape(shape)) {
        return panel_cutter_hook.call_target(panel);
    }
    // After a failed build g_cutter holds no solid: the stand-in stays until a setting changes.
    if (!g_cutter_dirty && panel->cutter && g_cutter.shape == shape &&
        (!g_cutter.solid || panel->cutter == g_cutter.solid)) {
        return panel->cutter;
    }
    g_cutter_dirty = false;
    // A stand-in is not the shape's, so Create Brush adds no collision ramp to it.
    g_cutter = {nullptr, shape};
    const Vector3 size = settings_size(shape);
    GSolid* solid = brush_primitive_build(shape, size);
    if (!solid) {
        // Once: the stand-in is kept, unbuilt again, until a setting changes
        editor_report(EditorReportLevel::warn, "BrushPrimitives", "Brush shape could not be made with these settings",
                      true);
        if (!panel->cutter) {
            panel->cutter = GSolid::create_box(size.x, size.y, size.z, 0, 0, 0);
        }
        return panel->cutter;
    }
    if (panel->cutter) {
        GSolid::destroy(panel->cutter);
    }
    panel->cutter = solid;
    g_cutter = {solid, shape, size, stairs_steps(g_settings, size.y, size.z)};
    return solid;
}

// Create Brush (FUN_0043E890) inserting its brush with its undo entry: the Stairs' collision ramp goes into that entry.
static void __fastcall create_brush_insert(CDedLevel* level, int edx, BrushNode* brush, int register_undo);
CallHook<void __fastcall(CDedLevel*, int, BrushNode*, int)> create_brush_insert_hook{0x0043E963, create_brush_insert};
static void __fastcall create_brush_insert(CDedLevel* level, int edx, BrushNode* brush, int register_undo)
{
    create_brush_insert_hook.call_target(level, edx, brush, register_undo);
    const BrushModePanel* panel = brush_mode_panel();
    if (panel && panel->shape == BrushPanelShape::stairs && g_cutter.solid && panel->cutter == g_cutter.solid &&
        g_cutter.shape == BrushPanelShape::stairs && g_settings.collision_ramp) {
        add_ramp(*level, *brush, g_cutter.size, g_cutter.steps);
    }
}

void ApplyBrushPrimitivesPatches()
{
    panel_base_init_dialog_hook.install();
    panel_show_shape_settings_hook.install();
    panel_cutter_hook.install();
    create_brush_insert_hook.install();
}
