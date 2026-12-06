#include <windows.h>
#include <commctrl.h>
#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <format>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <common/utils/string-utils.h>
#include <patch_common/AsmWriter.h>
#include <patch_common/CallHook.h>
#include <patch_common/CodeInjection.h>
#include <patch_common/FunHook.h>
#include <patch_common/MemUtils.h>
#include "editor_settings.h"
#include "gizmo.h"
#include "grid_units.h"
#include "level.h"
#include "mfc_types.h"
#include "vtypes.h"

// Classic is stock's list (1/32 to 64 m) with 1/64 and 1/128 m added. Metric steps 1-5, so every size is a whole
// number of every smaller one. A typed size must lie within the list.
static constexpr std::array classic_grid_sizes{0.0078125, 0.015625, 0.03125, 0.0625, 0.125, 0.25, 0.5,
                                               1.0,       2.0,      4.0,     8.0,    16.0,  32.0, 64.0};
static constexpr std::array metric_grid_sizes{0.001, 0.005, 0.01, 0.05, 0.1, 0.5, 1.0, 5.0, 10.0, 50.0, 100.0};

static bool metric_grid()
{
    return g_editor_settings.grid_units != 0;
}

// Classic with the setting off draws stock's grid lines
static bool grid_at_grid_size()
{
    return metric_grid() || g_editor_settings.grid_at_grid_size;
}

static std::span<const double> grid_sizes()
{
    if (metric_grid()) {
        return metric_grid_sizes;
    }
    return classic_grid_sizes;
}

// The decimal a size was listed or typed as: the shortest one that reads back as the same float
static double grid_decimal(float size)
{
    char text[32];
    double value = size;
    const auto [end, ec] = std::to_chars(text, text + sizeof(text), size);
    if (ec == std::errc{}) {
        std::from_chars(text, end, value);
    }
    return value;
}

// steps * size as the float nearest the decimal value. A size of whole micrometers is scaled to an integer, so the
// division is the only rounding, and the float's neighbors settle a double rounding.
static float grid_multiple(double steps, double size)
{
    const double micrometers = std::nearbyint(size * 1e6);
    const double scaled = steps * micrometers;
    if (micrometers < 1.0 || std::abs(size * 1e6 - micrometers) > 1e-6 || std::abs(scaled) >= 0x1p53) {
        return static_cast<float>(steps * size);
    }
    const float nearest = static_cast<float>(scaled / 1e6);
    float best = nearest;
    for (float f : {std::nextafter(nearest, -INFINITY), std::nextafter(nearest, INFINITY)}) {
        if (std::abs(f * 1e6 - scaled) < std::abs(best * 1e6 - scaled)) {
            best = f;
        }
    }
    return best;
}

static float metric_round(float value, double size)
{
    return grid_multiple(std::floor(value / size + 0.5), size);
}

// Within `ulps` float steps of a grid line
static bool near_grid(float value, double size, int ulps)
{
    const float line = metric_round(value, size);
    const float scale = std::max(std::abs(value), std::abs(line));
    return std::abs(value - line) <= (std::nextafter(scale, INFINITY) - scale) * static_cast<float>(ulps);
}

float grid_units_round(float value, float grid)
{
    if (!metric_grid()) {
        return std::round(value / grid) * grid;
    }
    return metric_round(value, grid_decimal(grid));
}

int grid_units_decimals(float grid)
{
    const double size = grid_decimal(grid);
    int decimals = 2;
    for (double scaled = size * 100.0; decimals < 7 && std::abs(scaled - std::nearbyint(scaled)) > 1e-6;
         scaled *= 10.0) {
        ++decimals;
    }
    return decimals;
}

// ─── Top bar list ───────────────────────────────────────────────────────────

// The list size nearest value by ratio, the smaller one on a tie
static int nearest_grid_index(float value)
{
    const auto sizes = grid_sizes();
    int nearest = 0;
    double nearest_ratio = INFINITY;
    for (std::size_t i = 0; i < sizes.size(); ++i) {
        const double ratio = std::abs(std::log(sizes[i] / value));
        if (ratio < nearest_ratio) {
            nearest = static_cast<int>(i);
            nearest_ratio = ratio;
        }
    }
    return nearest;
}

static int listed_grid_index(float value)
{
    const auto sizes = grid_sizes();
    const auto it = std::find_if(sizes.begin(), sizes.end(), [&](double size) {
        return static_cast<float>(size) == value;
    });
    return it == sizes.end() ? -1 : static_cast<int>(it - sizes.begin());
}

// Classic keeps stock's labels (0x00449860: %0.5f below 0.0625, %0.4f below 0.125, %0.3f to 0.25, else %0.2f); its two
// added sizes, and Metric's, show their digits
static std::string grid_size_label(double size)
{
    if (metric_grid() || size < 0.03125) {
        return std::format("{:g}", size);
    }
    if (size < 0.0625) {
        return std::format("{:.5f}", size);
    }
    if (size < 0.125) {
        return std::format("{:.4f}", size);
    }
    if (size <= 0.25) {
        return std::format("{:.3f}", size);
    }
    return std::format("{:.2f}", size);
}

// A typed size shows as the shortest text that reads back as its float
static std::string grid_size_text(float value)
{
    const int listed = listed_grid_index(value);
    return listed >= 0 ? grid_size_label(grid_sizes()[listed]) : std::format("{}", value);
}

static void watch_typed_size(HWND combo);

// As stock's fill (0x00449860) with the active list; a typed size shows as typed, with the nearest list size as the
// index stock reads
static void show_grid_sizes(CMainFrame& frame, float value)
{
    const HWND bar = frame.top_bar_hwnd();
    const HWND combo = GetDlgItem(bar, editor_grid_size_combo);
    SendMessageA(combo, CB_RESETCONTENT, 0, 0);
    for (double size : grid_sizes()) {
        const std::string label = grid_size_label(size);
        SendMessageA(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label.c_str()));
    }
    const int listed = listed_grid_index(value);
    frame.grid_size_index = listed >= 0 ? listed : nearest_grid_index(value);
    SendMessageA(combo, CB_SETCURSEL, static_cast<WPARAM>(listed), 0);
    if (listed < 0) {
        SetWindowTextA(combo, grid_size_text(value).c_str());
    }
    SetDlgItemTextA(bar, editor_grid_unit_label, "meters");
    watch_typed_size(combo);
}

// [ and ]: the next list size below or above the grid size, which may be a typed one. At either end nothing happens,
// as in stock.
static void step_grid_size(CMainFrame& frame, CDedLevel& level, bool larger)
{
    const auto sizes = grid_sizes();
    const int count = static_cast<int>(sizes.size());
    int next = -1;
    for (int i = 0; i < count; ++i) {
        const int at = larger ? i : count - 1 - i;
        const float size = static_cast<float>(sizes[at]);
        if (larger ? size > level.grid_size : size < level.grid_size) {
            next = at;
            break;
        }
    }
    if (next < 0) return;
    frame.grid_size_index = next;
    SendDlgItemMessageA(frame.top_bar_hwnd(), editor_grid_size_combo, CB_SETCURSEL, static_cast<WPARAM>(next), 0);
    level.grid_size = static_cast<float>(sizes[next]);
    if (metric_grid()) {
        editor_views_mark_repaint_all();
    }
}

static void focus_active_view()
{
    if (EditorViewport* view = get_active_viewport()) {
        SetFocus(editor_view_hwnd(view));
    }
}

// A size typed in meters (an "m" after it is fine) within the list's range applies; anything else shows the grid size
// again. Texture mode lists pixel sizes, which only the list sets.
static void apply_typed_size(HWND combo)
{
    CDedLevel* level = CDedLevel::Get();
    if (!level) return;
    if (level->edit_mode == DedEditMode::Texture) {
        SendMessageA(combo, CB_SETCURSEL, static_cast<WPARAM>(g_main_frame->texture_grid_size_index), 0);
        return;
    }
    char text[64] = {};
    GetWindowTextA(combo, text, sizeof(text));
    std::string_view typed = trim(text);
    if (typed.ends_with('m')) {
        typed = trim(typed.substr(0, typed.size() - 1));
    }
    const std::optional<double> value = parse_number<double>(typed);
    const auto sizes = grid_sizes();
    const bool valid = value && std::isfinite(*value) && *value >= sizes.front() && *value <= sizes.back();
    const bool changed = valid && static_cast<float>(*value) != level->grid_size;
    if (changed) {
        level->grid_size = static_cast<float>(*value);
        editor_views_mark_repaint_all();
    }
    if (changed || grid_size_text(level->grid_size) != text) {
        show_grid_sizes(*g_main_frame, level->grid_size);
    }
}

// The Grid list's text box: Enter applies a typed size and Esc drops it, both giving the keyboard back to the view;
// leaving the box applies it too. Up, Down and the wheel step as [ and ] do, which the closed list would do from its
// selection, none for a typed size.
static LRESULT CALLBACK typed_size_proc(HWND edit, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR id, DWORD_PTR)
{
    const HWND combo = GetParent(edit);
    const auto list_closed = [&] {
        return !SendMessageA(combo, CB_GETDROPPEDSTATE, 0, 0);
    };
    // An open list takes Enter and Esc itself, to close
    const auto own_key = [&](WPARAM key) {
        return (key == VK_RETURN || key == VK_ESCAPE) && list_closed();
    };
    const bool step_key = msg == WM_KEYDOWN && (wp == VK_UP || wp == VK_DOWN);
    if ((step_key || msg == WM_MOUSEWHEEL) && list_closed()) {
        CDedLevel* level = CDedLevel::Get();
        if (level && level->edit_mode != DedEditMode::Texture) {
            step_grid_size(*g_main_frame, *level, step_key ? wp == VK_DOWN : GET_WHEEL_DELTA_WPARAM(wp) < 0);
            return 0;
        }
    }
    if (msg == WM_GETDLGCODE && lp) {
        const auto* key = reinterpret_cast<const MSG*>(lp);
        if (key->message == WM_KEYDOWN && own_key(key->wParam)) {
            return DefSubclassProc(edit, msg, wp, lp) | DLGC_WANTALLKEYS;
        }
    }
    else if (msg == WM_KEYDOWN && own_key(wp)) {
        if (wp == VK_ESCAPE) {
            SetWindowTextA(combo, "");
        }
        apply_typed_size(combo);
        SendMessageA(edit, EM_SETMODIFY, FALSE, 0);
        focus_active_view();
        return 0;
    }
    else if (msg == WM_CHAR && (wp == '\r' || wp == '\x1b')) {
        return 0;
    }
    else if (msg == WM_KILLFOCUS && IsWindowVisible(combo)) {
        apply_typed_size(combo);
        SendMessageA(edit, EM_SETMODIFY, FALSE, 0);
    }
    else if (msg == WM_NCDESTROY) {
        RemoveWindowSubclass(edit, typed_size_proc, id);
    }
    return DefSubclassProc(edit, msg, wp, lp);
}

static void watch_typed_size(HWND combo)
{
    COMBOBOXINFO info{};
    info.cbSize = sizeof(info);
    if (GetComboBoxInfo(combo, &info) && info.hwndItem && info.hwndItem != combo) {
        SetWindowSubclass(info.hwndItem, typed_size_proc, 1, 0);
    }
}

static void __fastcall fill_grid_combo(CMainFrame* frame, int edx, float value);
static FunHook<decltype(fill_grid_combo)> fill_grid_combo_hook{0x00449860, fill_grid_combo};
static void __fastcall fill_grid_combo(CMainFrame* frame, [[maybe_unused]] int edx, float value)
{
    show_grid_sizes(*frame, value);
}

// The list entry the Grid list's selection change (0x00449710) and stock's steps read
static float __fastcall grid_size_at_index(CMainFrame* frame, int edx);
static FunHook<decltype(grid_size_at_index)> grid_size_at_index_hook{0x004489E0, grid_size_at_index};
static float __fastcall grid_size_at_index(CMainFrame* frame, [[maybe_unused]] int edx)
{
    const auto sizes = grid_sizes();
    const int index = frame->grid_size_index;
    if (index >= 0 && index < static_cast<int>(sizes.size())) {
        return static_cast<float>(sizes[index]);
    }
    const CDedLevel* level = CDedLevel::Get();
    return level ? level->grid_size : 1.0f;
}

static void __fastcall grid_size_larger(CMainFrame* frame, int edx);
static FunHook<decltype(grid_size_larger)> grid_size_larger_hook{0x00448A20, grid_size_larger};
static void __fastcall grid_size_larger(CMainFrame* frame, int edx)
{
    CDedLevel* level = CDedLevel::Get();
    if (!level || level->edit_mode == DedEditMode::Texture) {
        grid_size_larger_hook.call_target(frame, edx);
        return;
    }
    step_grid_size(*frame, *level, true);
}

static void __fastcall grid_size_smaller(CMainFrame* frame, int edx);
static FunHook<decltype(grid_size_smaller)> grid_size_smaller_hook{0x00448AD0, grid_size_smaller};
static void __fastcall grid_size_smaller(CMainFrame* frame, int edx)
{
    CDedLevel* level = CDedLevel::Get();
    if (!level || level->edit_mode == DedEditMode::Texture) {
        grid_size_smaller_hook.call_target(frame, edx);
        return;
    }
    step_grid_size(*frame, *level, false);
}

// The end of CMainFrame::OnCreate loads the preferences (0x00447360) after the Grid list was filled with the default
// units, while the grid is still the level constructor's 1 m
static void __fastcall frame_load_preferences(CMainFrame* frame, int edx);
static CallHook<decltype(frame_load_preferences)> frame_load_preferences_hook{0x00447295, frame_load_preferences};
static void __fastcall frame_load_preferences(CMainFrame* frame, int edx)
{
    frame_load_preferences_hook.call_target(frame, edx);
    if (metric_grid()) {
        show_grid_sizes(*frame, 1.0f);
    }
}

// The Grid list's selection change (thiscall, 0x00449710) stores the list size at the selection. In Texture mode the
// list holds pixel sizes, whose index stock took as one into its world grid list; it now sets the pixel size, as
// stock's [ and ] do there (0x00448A32).
static void __fastcall grid_size_picked(CMainFrame* frame, int edx);
static FunHook<decltype(grid_size_picked)> grid_size_picked_hook{0x00449710, grid_size_picked};
static void __fastcall grid_size_picked(CMainFrame* frame, int edx)
{
    CDedLevel* level = CDedLevel::Get();
    if (level && level->edit_mode == DedEditMode::Texture) {
        const LRESULT picked = SendDlgItemMessageA(frame->top_bar_hwnd(), editor_grid_size_combo, CB_GETCURSEL, 0, 0);
        if (picked >= 0 && picked < static_cast<LRESULT>(std::size(frame->texture_grid_size_available_values))) {
            frame->texture_grid_size_index = static_cast<int>(picked);
            level->texture_grid_size = frame->texture_grid_size_available_values[picked];
        }
        return;
    }
    grid_size_picked_hook.call_target(frame, edx);
    if (metric_grid()) {
        editor_views_mark_repaint_all();
    }
}

static void set_grid_size(float size)
{
    CDedLevel* level = CDedLevel::Get();
    if (!level || !(size > 0.0f)) return;
    level->grid_size = size;
    if (level->edit_mode == DedEditMode::Texture) {
        // Leaving Texture mode fills the list from the grid size (0x004264EB)
        g_main_frame->grid_size_index = nearest_grid_index(size);
    }
    else {
        show_grid_sizes(*g_main_frame, size);
    }
    editor_views_mark_repaint_all();
}

void grid_units_changed()
{
    if (const CDedLevel* level = CDedLevel::Get()) {
        set_grid_size(static_cast<float>(grid_sizes()[nearest_grid_index(level->grid_size)]));
    }
}

void grid_units_restore(float grid_size)
{
    set_grid_size(grid_size);
}

bool grid_units_typing()
{
    const HWND focus = GetFocus();
    if (!focus || !editor_main_frame_alive() || !g_main_frame) return false;
    const HWND combo = GetDlgItem(g_main_frame->top_bar_hwnd(), editor_grid_size_combo);
    // Setting the text (the list's own selection included) clears the edit's modified flag
    return combo && GetParent(focus) == combo && SendMessageA(focus, EM_GETMODIFY, 0, 0);
}

// ─── Snapping ───────────────────────────────────────────────────────────────

// Snap selection to grid (0x00429A40) rounds each coordinate with 0x004D4470, which truncates (x + grid / 2) / grid
// toward zero and so snaps a coordinate below -grid / 2 one line toward zero
static float __cdecl snap_selection_coord(float value, float grid);
static CallHook<decltype(snap_selection_coord)> snap_selection_coord_hook{
    {0x00429A95, 0x00429AA8, 0x00429ABB, 0x00429AEF, 0x00429B08, 0x00429B21, 0x00429BCA, 0x00429BDD, 0x00429BF0,
     0x00429CA6, 0x00429CB9, 0x00429CCC, 0x00429D43, 0x00429D5C, 0x00429D75},
    snap_selection_coord,
};
static float __cdecl snap_selection_coord(float value, float grid)
{
    if (metric_grid()) {
        return metric_round(value, grid_decimal(grid));
    }
    if (value >= -0.5f * grid) {
        return snap_selection_coord_hook.call_target(value, grid);
    }
    return static_cast<float>(std::floor((static_cast<double>(value) + 0.5 * grid) / grid) * grid);
}

// Every keyboard nudge adds whole grid steps to its items' positions here (thiscall, pos += axes * direction * grid). A
// decimal step lands a float or so off the next line, so in Metric a coordinate that was on the grid is put back on
// the nearest line instead of drifting.
static void __fastcall nudge_by_grid(CDedLevel* level, int edx, Vector3* pos, const void* axes, const void* direction);
static FunHook<decltype(nudge_by_grid)> nudge_by_grid_hook{0x004277A0, nudge_by_grid};
static void __fastcall nudge_by_grid(CDedLevel* level, int edx, Vector3* pos, const void* axes, const void* direction)
{
    const Vector3 before = *pos;
    nudge_by_grid_hook.call_target(level, edx, pos, axes, direction);
    if (!metric_grid()) return;
    const double size = grid_decimal(level->grid_size);
    for (float Vector3::*axis : {&Vector3::x, &Vector3::y, &Vector3::z}) {
        float& value = pos->*axis;
        if (value != before.*axis && near_grid(before.*axis, size, 2) && near_grid(value, size, 4)) {
            value = metric_round(value, size);
        }
    }
}

// ─── Grid lines ─────────────────────────────────────────────────────────────

namespace
{
struct GridSpacing
{
    double minor;
    // Minor lines per major line; 1 when only the major lines show
    int per_major;
};

struct Rgb
{
    int r, g, b;
};
} // namespace

// Minor lines closer than this many pixels are left out, and the major lines are coarsened to stay this far apart
static constexpr double min_minor_px = 8.0;
static constexpr double min_major_px = 32.0;

static bool divides(double size, double multiple)
{
    const double ratio = multiple / size;
    return ratio > 0.5 && std::abs(ratio - std::nearbyint(ratio)) < 1e-6 * ratio;
}

// The next coarser spacing, a whole multiple of spacing: Classic doubles, Metric takes the smallest larger list size
// that is one, else ten times
static double coarser_spacing(double spacing)
{
    if (!metric_grid()) {
        return spacing * 2.0;
    }
    double next = spacing * 10.0;
    for (double size : metric_grid_sizes) {
        if (size > spacing && size < next && divides(spacing, size)) {
            next = size;
        }
    }
    return next;
}

// Major lines every 8 (Classic) or 10 (Metric) grid lines, the grid coarsened while they would be closer than
// min_major_px. The minor lines are the finest multiple of that grid that divides the major spacing and is at least
// min_minor_px apart.
static GridSpacing grid_spacing(float grid, double px_per_unit)
{
    const int lines_per_major = metric_grid() ? 10 : 8;
    double base = grid_decimal(grid);
    for (int i = 0; i < 64 && base * lines_per_major * px_per_unit < min_major_px; ++i) {
        base = coarser_spacing(base);
    }
    const double major = base * lines_per_major;
    double minor = base;
    while (minor * px_per_unit < min_minor_px) {
        const double next = coarser_spacing(minor);
        if (!(next < major) || !divides(next, major)) {
            return {major, 1};
        }
        minor = next;
    }
    return {minor, static_cast<int>(std::lround(major / minor))};
}

// The 2D grid draw (0x00422FB0) picks one of four spacings by the grid size here, then skips views more than 100
// lines across (0x004232FB). At grid size the line drawer below gets the grid size and picks its own spacing, and
// nothing is skipped. Only the site's first byte is a branch target (0x00423179).
static CodeInjection grid_spacing_injection{
    0x00423258,
    [](auto& regs) {
        if (!grid_at_grid_size()) return;
        const CDedLevel* level = addr_as_ref<CDedLevel*>(regs.esp + 0x30);
        addr_as_ref<float>(regs.esp + 0x18) = level->grid_size;
        // Stock's multiplier and major modulus, unused at grid size
        addr_as_ref<int>(regs.esp + 0x2C) = 1;
        addr_as_ref<int>(regs.esp + 0x28) = 1;
        // The view bounds, past the line count test
        regs.eip = 0x00423316;
    },
};

// One 2D view's grid lines (stdcall, only from 0x00423449): the ranges are the view's center plus or minus half its
// width on both of the plane's axes. Stock adds the spacing line after line in float, which drifts off the grid at a
// fine spacing far from the origin; at grid size line n is at n * spacing.
static void __stdcall draw_grid_lines(int plane, float spacing, int multiplier, int major_modulus, float lo1, float hi1,
                                      float lo2, float hi2, int r, int g, int b, int major_r, int major_g, int major_b);
static FunHook<decltype(draw_grid_lines)> draw_grid_lines_hook{0x00422B90, draw_grid_lines};
static void __stdcall draw_grid_lines(int plane, float spacing, int multiplier, int major_modulus, float lo1, float hi1,
                                      float lo2, float hi2, int r, int g, int b, int major_r, int major_g, int major_b)
{
    if (!grid_at_grid_size()) {
        draw_grid_lines_hook.call_target(plane, spacing, multiplier, major_modulus, lo1, hi1, lo2, hi2, r, g, b,
                                         major_r, major_g, major_b);
        return;
    }
    // The world axes of the two ranges in each view plane, as stock's switch on the first argument
    constexpr int plane_axes[3][2] = {{1, 2}, {0, 2}, {0, 1}};
    constexpr double max_lines = 4000.0;
    if (plane < 0 || plane > 2 || !(spacing > 0.0f)) return;
    double units_per_px = (hi1 - lo1) / (2.0 * gr_half_width);
    double half = 0.5 * (hi1 - lo1);
    Vector3 px_x, px_y, fwd;
    bool perspective = false;
    if (gizmo_pixel_axes(px_x, px_y, fwd, perspective)) {
        units_per_px = length(px_x);
        // A pane taller than it is wide reaches past stock's ranges
        half = std::max({half, gr_half_width * units_per_px, gr_half_height * static_cast<double>(length(px_y))});
    }
    if (!(units_per_px > 0.0) || !std::isfinite(units_per_px) || !std::isfinite(half)) return;
    const GridSpacing s = grid_spacing(spacing, 1.0 / units_per_px);
    const double center[2] = {0.5 * (lo1 + hi1), 0.5 * (lo2 + hi2)};
    for (int across = 0; across < 2; ++across) {
        const int along = 1 - across;
        const double first = std::floor((center[across] - half) / s.minor);
        const double last = std::ceil((center[across] + half) / s.minor);
        if (!(last - first < max_lines)) continue;
        const int count = static_cast<int>(last - first);
        for (int i = 0; i <= count; ++i) {
            const double n = first + i;
            float start[3] = {};
            float end[3] = {};
            start[plane_axes[plane][across]] = grid_multiple(n, s.minor);
            end[plane_axes[plane][across]] = start[plane_axes[plane][across]];
            start[plane_axes[plane][along]] = static_cast<float>(center[along] - half);
            end[plane_axes[plane][along]] = static_cast<float>(center[along] + half);
            const bool major = std::fmod(n, s.per_major) == 0.0;
            draw_colored_line_3d(start[0], start[1], start[2], end[0], end[1], end[2], major ? major_r : r,
                                 major ? major_g : g, major ? major_b : b, gr_line_2d_mode);
        }
    }
}

// ─── 3D grid ────────────────────────────────────────────────────────────────

// Minor and major lines each reach this many of their spacing from the camera, each line drawn in pieces that fade
// out with distance from the camera
static constexpr int ground_lines = 30;
static constexpr int ground_line_pieces = 5;
// Pieces fainter than this are left out, so they cannot hide what is drawn after them
static constexpr int min_ground_alpha = 8;
// The gizmo's X and Z axis colors
static constexpr Rgb ground_x_axis_color{235, 60, 70};
static constexpr Rgb ground_z_axis_color{50, 120, 245};

// Lines on y = 0 at each multiple of spacing within radius of the point below the eye, except every skip_every-th
// one, as opaque as alpha near the eye. Line 0 of each direction is a world axis.
static void draw_ground_lines(const Vector3& eye, double spacing, int skip_every, double radius, const Rgb& color,
                              double alpha)
{
    for (int along_x = 0; along_x < 2; ++along_x) {
        const double eye_across = along_x ? eye.z : eye.x;
        const double eye_along = along_x ? eye.x : eye.z;
        const double first = std::ceil((eye_across - radius) / spacing);
        const double last = std::floor((eye_across + radius) / spacing);
        if (!(last - first <= 2.0 * ground_lines)) continue;
        const int count = static_cast<int>(last - first);
        for (int k = 0; k <= count; ++k) {
            const double n = first + k;
            if (skip_every > 1 && std::fmod(n, skip_every) == 0.0) continue;
            const float pos = grid_multiple(n, spacing);
            const Rgb& c = n != 0.0 ? color : along_x ? ground_x_axis_color : ground_z_axis_color;
            const double offset = pos - eye_across;
            const double reach = std::sqrt(std::max(radius * radius - offset * offset, 0.0));
            const double piece = 2.0 * reach / ground_line_pieces;
            for (int i = 0; i < ground_line_pieces; ++i) {
                const double from = eye_along - reach + piece * i;
                const double mid = from + 0.5 * piece - eye_along;
                const double dist = std::sqrt(offset * offset + mid * mid) / radius;
                const int a = static_cast<int>(std::lround(alpha * (1.0 - std::min(dist * dist, 1.0))));
                if (a < min_ground_alpha) continue;
                const float p0 = static_cast<float>(from);
                const float p1 = static_cast<float>(from + piece);
                const Vector3 start = along_x ? Vector3{p0, 0.0f, pos} : Vector3{pos, 0.0f, p0};
                const Vector3 end = along_x ? Vector3{p1, 0.0f, pos} : Vector3{pos, 0.0f, p1};
                set_draw_color(c.r, c.g, c.b, a);
                // Depth-tested and depth-writing as stock's 3D grid: brushes drawn after it are then hidden behind it
                // rather than drawn over it
                gr_line_3d(&start, &end, editor_line_mode());
            }
        }
    }
}

// A grid on y = 0 around the camera, spaced as the 2D grid is for the lines straight below it. Its colors are the
// Grid color and stock's major color for it; the grid brightness is their opacity, as the level shows through.
static void draw_ground_grid(const CDedLevel& level, const EditorViewport& view)
{
    Vector3 px_x, px_y, fwd;
    bool perspective = false;
    if (!view.view_data || !g_main_frame || !gizmo_pixel_axes(px_x, px_y, fwd, perspective) || !perspective) return;
    const Vector3& eye = view.view_data->camera_pos;
    const double height = std::max(std::abs(static_cast<double>(eye.y)), 1e-3);
    const double px_per_unit = 1.0 / (length(px_x) * height);
    if (!is_finite(eye) || !(px_per_unit > 0.0) || !std::isfinite(px_per_unit)) return;
    // Stock's grid color without color preferences (0x00423054)
    Rgb minor_color{160, 160, 160};
    if (const EditorColorPrefs* prefs = editor_color_prefs()) {
        const Color& c = prefs->color(EditorColorPrefIndex::grid);
        minor_color = {c.r, c.g, c.b};
    }
    // Stock's major color (0x0042306F): 50 brighter, less 255 past 255
    const auto brighter = [](int v) {
        return v + 50 > 255 ? v + 50 - 255 : v + 50;
    };
    const Rgb major_color{brighter(minor_color.r), brighter(minor_color.g), brighter(minor_color.b)};
    const double alpha = 255.0 * std::clamp(static_cast<double>(g_main_frame->grid_brightness), 0.0, 1.0);
    const GridSpacing s = grid_spacing(level.grid_size, px_per_unit);
    const double major = s.minor * s.per_major;
    if (s.per_major > 1) {
        draw_ground_lines(eye, s.minor, s.per_major, s.minor * ground_lines, minor_color, alpha);
    }
    draw_ground_lines(eye, major, 0, major * ground_lines, major_color, alpha);
    // Opaque, as stock's grid leaves the draw color
    set_draw_color(major_color.r, major_color.g, major_color.b, 255);
}

// The grid draw's perspective branch (0x00422FB0), past the brightness test: at grid size ours replaces stock's 100 m
// square of 1 m lines. The site is an 8-byte mov reached only by falling through.
static CodeInjection ground_grid_injection{
    0x0042317F,
    [](auto& regs) {
        if (!grid_at_grid_size()) return;
        const CDedLevel* level = addr_as_ref<CDedLevel*>(regs.esp + 0x30);
        const EditorViewport* view = regs.ecx;
        draw_ground_grid(*level, *view);
        // The draw's epilogue
        regs.eip = 0x0042324E;
    },
};

void ApplyGridUnitsPatches()
{
    fill_grid_combo_hook.install();
    grid_size_at_index_hook.install();
    grid_size_larger_hook.install();
    grid_size_smaller_hook.install();
    frame_load_preferences_hook.install();
    grid_size_picked_hook.install();
    snap_selection_coord_hook.install();
    nudge_by_grid_hook.install();
    grid_spacing_injection.install();
    draw_grid_lines_hook.install();
    ground_grid_injection.install();
    // Free Look (0x0047D790, the view popup's command) cleared the view's Show Grid flag
    AsmWriter{0x0047D7C9}.nop(7);
}
