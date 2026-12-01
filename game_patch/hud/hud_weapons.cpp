#include <algorithm>
#include <cmath>
#include <numbers>
#include <vector>
#include <common/utils/string-utils.h>
#include <patch_common/CallHook.h>
#include <patch_common/FunHook.h>
#include <patch_common/CodeInjection.h>
#include "xlog/xlog.h"
#include "../rf/gr/gr.h"
#include "../rf/bmpman.h"
#include "../rf/hud.h"
#include "../rf/entity.h"
#include "../rf/weapon.h"
#include "../rf/gr/gr_font.h"
#include "../rf/player/player.h"
#include "../rf/multi.h"
#include "../graphics/gr.h"
#include "../graphics/ui_draw.h"
#include "../main/main.h"
#include "../misc/alpine_settings.h"
#include "../misc/misc.h"
#include "../os/console.h"
#include "../os/os.h"
#include "../rf/os/frametime.h"
#include "../multi/vehicles/vehicle.h"
#include "../multi/vehicles/vehicle_physics.h"
#include "hud.h"
#include "hud_internal.h"
#include "multi_spectate.h"

float g_hud_ammo_scale = 1.0f;
bool g_displaying_custom_reticle = false;
static int g_reticle_weapon_slot = -1; // weapon whose reticle is being drawn this frame

static float hud_reticle_scale()
{
    return (g_alpine_game_config.big_hud ? 2.0f : 1.0f) * g_alpine_game_config.get_reticle_scale();
}

std::string_view reticle_weapon_name(int weapon_slot)
{
    return weapon_slot >= 0 && weapon_slot < rf::num_weapon_types
        ? std::string_view{rf::weapon_types[weapon_slot].name.c_str()}
        : std::string_view{};
}

bool reticle_has_bitmap(int weapon_slot)
{
    if (weapon_slot < 0 || weapon_slot >= rf::num_weapon_types) {
        return false;
    }
    const rf::WeaponInfo& info = rf::weapon_types[weapon_slot];
    return info.hud_reticle_bitmap >= 0 || info.hud_locked_reticle_bitmap >= 0;
}

bool reticle_shown_for_slot(int weapon_slot)
{
    const std::string_view name = reticle_weapon_name(weapon_slot);
    if (name.empty()) {
        return true;
    }
    const auto& shown = g_alpine_game_config.weapon_reticle_show;
    const auto it = shown.find(name);
    return it != shown.end() ? it->second : reticle_has_bitmap(weapon_slot);
}

void reticle_set_shown(int weapon_slot, std::optional<bool> show)
{
    const std::string_view name = reticle_weapon_name(weapon_slot);
    if (name.empty()) {
        return;
    }
    auto& shown = g_alpine_game_config.weapon_reticle_show;
    if (!show || *show == reticle_has_bitmap(weapon_slot)) {
        if (const auto it = shown.find(name); it != shown.end()) {
            shown.erase(it);
        }
    }
    else {
        shown.insert_or_assign(std::string{name}, *show);
    }
}

constexpr float reticle_half_ramp = 0.5f;

// loop(s, i, x, y): vertex i of a closed n-point outline offset outward by s. An edge with inner_edge/outer_edge set
// gets a 1 px alpha ramp centered on it, so pixel-aligned edges stay crisp; an edge without is hard.
template<typename Loop>
static void reticle_draw_band(Loop loop, int n, float s_in, float s_out, bool inner_edge, bool outer_edge,
                              rf::Color clr)
{
    rf::gr::set_texture(-1, -1);
    constexpr auto flags = static_cast<rf::gr::TMapperFlags>(rf::gr::TMAP_FLAG_RGB | rf::gr::TMAP_FLAG_ALPHA);
    auto band = [&](float s0, float f0, float s1, float f1) {
        for (int i = 0; i < n; ++i) {
            rf::gr::Vertex v[4]{};
            rf::gr::Vertex* vp[4] = {&v[0], &v[1], &v[2], &v[3]};
            auto set = [&](int idx, float s, int j, float f) {
                loop(s, j % n, v[idx].sx, v[idx].sy);
                v[idx].sx += rf::gr::screen.offset_x;
                v[idx].sy += rf::gr::screen.offset_y;
                v[idx].sw = 1.0f;
                v[idx].r = clr.red;
                v[idx].g = clr.green;
                v[idx].b = clr.blue;
                v[idx].a = static_cast<rf::ubyte>(clr.alpha * f + 0.5f);
            };
            set(0, s1, i, f1);
            set(1, s1, i + 1, f1);
            set(2, s0, i + 1, f0);
            set(3, s0, i, f0);
            rf::gr::tmapper(4, vp, flags, ui_sdf_mode);
        }
    };
    float core_in = s_in;
    if (inner_edge) {
        band(std::max(0.0f, s_in - reticle_half_ramp), 0.0f, s_in + reticle_half_ramp, 1.0f);
        core_in = s_in + reticle_half_ramp;
    }
    const float core_out = outer_edge ? s_out - reticle_half_ramp : s_out;
    if (core_out > core_in) {
        band(core_in, 1.0f, core_out, 1.0f);
    }
    if (outer_edge) {
        band(s_out - reticle_half_ramp, 1.0f, s_out + reticle_half_ramp, 0.0f);
    }
}

// The band between the regular n-gons of inradius s_in and s_out.
static void hud_draw_ngon_band(float cx, float cy, int n, float first_vertex_angle, float s_in, float s_out,
                               bool inner_edge, bool outer_edge, rf::Color clr)
{
    constexpr float pi = std::numbers::pi_v<float>;
    const float circumradius_scale = 1.0f / std::cos(pi / n);
    auto loop = [=](float s, int i, float& x, float& y) {
        const float ang = first_vertex_angle + 2 * pi * i / n;
        x = cx + s * circumradius_scale * std::cos(ang);
        y = cy + s * circumradius_scale * std::sin(ang);
    };
    reticle_draw_band(loop, n, s_in, s_out, inner_edge, outer_edge, clr);
}

static void hud_draw_reticle_rect(int x, int y, int w, int h, rf::Color clr)
{
    const float cx = x + w * 0.5f;
    const float cy = y + h * 0.5f;
    const float hw = w * 0.5f;
    const float hh = h * 0.5f;
    auto loop = [=](float s, int i, float& px, float& py) {
        px = cx + (i == 0 || i == 3 ? -1.0f : 1.0f) * (hw + s);
        py = cy + (i < 2 ? -1.0f : 1.0f) * (hh + s);
    };
    reticle_draw_band(loop, 4, -std::min(hw, hh), 0.0f, false, true, clr);
}

namespace
{
    struct ReticleRect
    {
        int shape, x, y, w, h;
    };
} // namespace

// Writes the parts of `r` outside `cut` to `out` as at most 4 disjoint rects and returns their count.
static int reticle_rect_subtract(const ReticleRect& r, const ReticleRect& cut, ReticleRect* out)
{
    const int x0 = std::max(r.x, cut.x);
    const int x1 = std::min(r.x + r.w, cut.x + cut.w);
    const int y0 = std::max(r.y, cut.y);
    const int y1 = std::min(r.y + r.h, cut.y + cut.h);
    if (x0 >= x1 || y0 >= y1) {
        out[0] = r;
        return 1;
    }
    int count = 0;
    if (y0 > r.y) {
        out[count++] = {r.shape, r.x, r.y, r.w, y0 - r.y};
    }
    if (r.y + r.h > y1) {
        out[count++] = {r.shape, r.x, y1, r.w, r.y + r.h - y1};
    }
    if (x0 > r.x) {
        out[count++] = {r.shape, r.x, y0, x0 - r.x, y1 - y0};
    }
    if (r.x + r.w > x1) {
        out[count++] = {r.shape, x1, y0, r.x + r.w - x1, y1 - y0};
    }
    return count;
}

// Removes `cut` from the first `count` disjoint rects in `pieces`, keeping them disjoint, and returns the new count.
// Pieces past N are dropped rather than written out of bounds.
template<int N>
static int reticle_rects_subtract(ReticleRect (&pieces)[N], int count, const ReticleRect& cut)
{
    ReticleRect result[N];
    int result_count = 0;
    for (int i = 0; i < count; ++i) {
        ReticleRect out[4];
        const int out_count = reticle_rect_subtract(pieces[i], cut, out);
        for (int k = 0; k < out_count && result_count < N; ++k) {
            result[result_count++] = out[k];
        }
    }
    std::copy_n(result, result_count, pieces);
    return result_count;
}

static rf::Color reticle_tint(const ReticleConfig& cfg, bool locked, bool custom_bitmap)
{
    const auto color_override = locked ? cfg.locked_color : cfg.color;
    if (custom_bitmap && !g_alpine_game_config.colorize_custom_reticles) {
        return {255, 255, 255, 255};
    }
    if (color_override) {
        return rf::Color::from_hex(*color_override);
    }
    if (custom_bitmap) {
        return {255, 255, 255, 255};
    }
    return locked ? rf::Color{255, 0, 0, 255} : rf::Color{0, 255, 0, 255};
}

// Drawn at the configured pixel sizes, which reticle_set_int keeps in range. The crosshair scale and Big HUD apply to
// bitmap crosshairs only, so a shared crosshair looks the same for everyone. A shape of odd line thickness is centered
// on the pixel center of (cx, cy), one of even thickness on its top left corner, so every edge lands on a pixel
// boundary.
static void hud_render_vector_reticle(const ReticleConfig& cfg, int cx, int cy, bool locked)
{
    constexpr float pi = std::numbers::pi_v<float>;
    const int style = cfg.style;
    const int dot = cfg.dot_size;
    const int arm = cfg.cross_length;
    const int thick = cfg.cross_thickness;
    const int gap = cfg.cross_gap;
    const int outline = cfg.outline;
    auto deg = [](int v) { return v * pi / 180.0f; };

    // The dot, then the cross as at most 2 horizontal pieces and each vertical arm cut into at most 4 (bounded by the
    // arrays; over all allowed sizes the most measured is 3). The outlines are built from these.
    ReticleRect rects[1 + 2 + 2 * 4];
    int rect_count = 0;
    if (style & reticle_shape_dot) {
        rects[rect_count++] = {reticle_shape_dot, cx - dot / 2, cy - dot / 2, dot, dot};
    }
    if (style & reticle_shape_cross) {
        // Disjoint pieces, so a translucent color doesn't darken where the arms meet.
        const int far_gap = gap + (thick & 1);
        const int band_y = cy - thick / 2;
        const int column_x = cx - thick / 2;
        const int horizontal_begin = rect_count;
        ReticleRect vertical[2];
        int vertical_count = 0;
        if (gap == 0) {
            rects[rect_count++] = {reticle_shape_cross, cx - arm, band_y, 2 * arm + (thick & 1), thick};
            vertical[vertical_count++] = {reticle_shape_cross, column_x, cy - arm, thick, 2 * arm + (thick & 1)};
        }
        else {
            rects[rect_count++] = {reticle_shape_cross, cx - gap - arm, band_y, arm, thick};
            rects[rect_count++] = {reticle_shape_cross, cx + far_gap, band_y, arm, thick};
            vertical[vertical_count++] = {reticle_shape_cross, column_x, cy - gap - arm, thick, arm};
            vertical[vertical_count++] = {reticle_shape_cross, column_x, cy + far_gap, thick, arm};
        }
        const int horizontal_end = rect_count;
        for (int v = 0; v < vertical_count; ++v) {
            ReticleRect pieces[4] = {vertical[v]};
            int piece_count = 1;
            for (int c = horizontal_begin; c < horizontal_end; ++c) {
                piece_count = reticle_rects_subtract(pieces, piece_count, rects[c]);
            }
            std::copy_n(pieces, piece_count, rects + rect_count);
            rect_count += piece_count;
        }
    }
    // The fills: the same, with each cross piece cut around the dot into at most 4 so no pixel is filled twice. Sized
    // for that structurally; over all allowed sizes the most measured is 13.
    ReticleRect fills[1 + (std::size(rects) - 1) * 4];
    int fill_count = 0;
    for (int i = 0; i < rect_count; ++i) {
        if (i > 0 && (style & reticle_shape_dot)) {
            fill_count += reticle_rect_subtract(rects[i], rects[0], fills + fill_count);
        }
        else {
            fills[fill_count++] = rects[i];
        }
    }

    struct Ring
    {
        int shape;
        int sides;
        float inradius;
        int thickness;
        float first_vertex_angle;
    };
    Ring rings[3];
    int ring_count = 0;
    if (style & reticle_shape_square) {
        rings[ring_count++] = {reticle_shape_square, 4, static_cast<float>(cfg.square_size), cfg.square_thickness,
                               -0.75f * pi + deg(cfg.square_angle)};
    }
    if (style & reticle_shape_circle) {
        const float r = static_cast<float>(cfg.circle_size);
        rings[ring_count++] = {reticle_shape_circle, std::clamp(static_cast<int>(r * 2), 24, 128), r,
                               cfg.circle_thickness, 0.0f};
    }
    if (style & reticle_shape_triangle) {
        // Inradius is half the circumradius; 0 degrees points a tip up.
        rings[ring_count++] = {reticle_shape_triangle, 3, cfg.triangle_size * 0.5f, cfg.triangle_thickness,
                               -0.5f * pi + deg(cfg.triangle_angle)};
    }
    auto ring_inner = [](const Ring& ring) { return std::max(0.0f, ring.inradius - ring.thickness * 0.5f); };
    auto ring_outer = [](const Ring& ring) { return ring.inradius + ring.thickness * 0.5f; };
    auto draw_ring_band = [cx, cy](const Ring& ring, float s_in, float s_out, bool inner_edge, bool outer_edge,
                                   rf::Color clr) {
        const float center_offset = (ring.thickness & 1) ? 0.5f : 0.0f;
        hud_draw_ngon_band(cx + center_offset, cy + center_offset, ring.sides, ring.first_vertex_angle, s_in, s_out,
                           inner_edge, outer_edge, clr);
    };

    const rf::Color clr = reticle_tint(cfg, locked, false);

    // Outlines border the rect fills and a translucent ring's fill, so they don't darken a translucent fill; an opaque
    // ring lies over its outline. Outlines are cut around the rect fills only, so an outline crossing a ring, or a
    // ring's outline crossing any shape, still passes under it.
    if (outline > 0) {
        const rf::Color outline_clr = rf::Color::from_hex(cfg.outline_color);
        auto grown = [outline](const ReticleRect& r) {
            return ReticleRect{r.shape, r.x - outline, r.y - outline, r.w + 2 * outline, r.h + 2 * outline};
        };
        // Each grown rect minus the earlier grown ones and every fill, so the pieces are disjoint. The fills cover what
        // `rects` covers. Writes past the arrays are dropped; over all allowed sizes the most measured is 22 pieces of
        // one rect and 52 in all.
        ReticleRect outline_rects[96];
        int outline_count = 0;
        for (int i = 0; i < rect_count; ++i) {
            if (!(rects[i].shape & cfg.outline_shapes)) {
                continue;
            }
            ReticleRect pieces[48] = {grown(rects[i])};
            int piece_count = 1;
            for (int j = 0; j < i && piece_count > 0; ++j) {
                if (rects[j].shape & cfg.outline_shapes) {
                    piece_count = reticle_rects_subtract(pieces, piece_count, grown(rects[j]));
                }
            }
            for (int j = 0; j < rect_count && piece_count > 0; ++j) {
                piece_count = reticle_rects_subtract(pieces, piece_count, rects[j]);
            }
            const int added = std::min(piece_count, static_cast<int>(std::size(outline_rects)) - outline_count);
            std::copy_n(pieces, added, outline_rects + outline_count);
            outline_count += added;
        }
        for (int i = 0; i < outline_count; ++i) {
            const ReticleRect& r = outline_rects[i];
            hud_draw_reticle_rect(r.x, r.y, r.w, r.h, outline_clr);
        }
        // Under an opaque fill, one band beneath the whole ring leaves no seam. A translucent fill would show it, so
        // there the outline borders the fill instead, its ramps meeting the fill's at the edges. On a pixel-aligned
        // edge no fill pixel gets outline under it, also with MSAA, since alpha is taken at pixel centers.
        for (int i = 0; i < ring_count; ++i) {
            const Ring& ring = rings[i];
            if (!(ring.shape & cfg.outline_shapes)) {
                continue;
            }
            const float inner = ring_inner(ring);
            const float outer = ring_outer(ring);
            const float hole = inner > 0.0f ? inner - outline : 0.0f;
            if (clr.alpha == 255) {
                draw_ring_band(ring, std::max(0.0f, hole), outer + outline, hole > 0.0f, true, outline_clr);
                continue;
            }
            draw_ring_band(ring, outer, outer + outline, true, true, outline_clr);
            if (inner > 0.0f) {
                draw_ring_band(ring, std::max(0.0f, hole), inner, hole > 0.0f, true, outline_clr);
            }
        }
    }
    for (int i = 0; i < fill_count; ++i) {
        hud_draw_reticle_rect(fills[i].x, fills[i].y, fills[i].w, fills[i].h, clr);
    }
    for (int i = 0; i < ring_count; ++i) {
        const float inner = ring_inner(rings[i]);
        draw_ring_band(rings[i], inner, ring_outer(rings[i]), inner > 0.0f, true, clr);
    }
}

// The Machine Pistol Special's row under the main widget (0x0043B1D5).
constexpr int hud_second_ammo_slot_offset_y = 45;

// Unscaled pixels, like the ammo widget's own bitmaps.
constexpr int hud_refill_bar_width = 36;
constexpr int hud_refill_bar_height = 6;
constexpr int hud_refill_bar_gap = 6;
// The vehicle health bars' look (vehicle_markers.cpp).
constexpr float hud_refill_bar_back_alpha = 0.45f;
constexpr float hud_refill_bar_fill_alpha = 0.75f;

namespace
{
    // Per weapon slot; only the viewed hull's bars are ever drawn.
    HudVehicleBarFade g_hud_refill_bars[2];
} // namespace

static void hud_ammo_bitmap_size(int bmh, int& w, int& h);

static bool hud_ammo_is_driven_class(const rf::Entity* hull)
{
    const int vdc = vehicle_damage_class(hull);
    return vdc == VDC_APC || vdc == VDC_FIGHTER || vdc == VDC_SUB;
}

// The APC, fighter or sub this rider drives; the ammo widgets show its primary and any secondary.
static rf::Entity* hud_ammo_driven_hull(rf::Entity* rider)
{
    if (!rf::is_multi) {
        return nullptr;
    }
    rf::Entity* hull = vehicle_ridden_hull(rider);
    if (!hull || !hud_ammo_is_driven_class(hull) || vehicle_firing_seat_occupant(hull) != rider) {
        return nullptr;
    }
    return hull;
}

static bool hud_ammo_hull_has_secondary(const rf::Entity* hull)
{
    return vehicle_weapon_ammo(hull, hull->ai.current_secondary_weapon) >= 0;
}

// Left of the no-clip row, centred on its signal light; dy is the row's offset.
static void hud_render_vehicle_refill_bar(const rf::Entity* hull, int slot, int dy)
{
    float progress = 1.0f;
    const bool charging = vehicle_hud_ammo_refill_progress(hull, slot, progress);
    const float alpha = g_hud_refill_bars[slot].update(hull->handle, charging);
    if (alpha <= 0.0f) {
        return;
    }
    if (!charging) {
        progress = 1.0f;
    }

    int signal_w = 0;
    int signal_h = 0;
    hud_ammo_bitmap_size(rf::hud_ammo_signal_green_bmh, signal_w, signal_h);
    const int w = std::max(8, static_cast<int>(std::lround(hud_refill_bar_width * g_hud_ammo_scale)));
    const int h = std::max(3, static_cast<int>(std::lround(hud_refill_bar_height * g_hud_ammo_scale)));
    const int gap = static_cast<int>(std::lround(hud_refill_bar_gap * g_hud_ammo_scale));
    const int row_left = std::min({rf::hud_coords[rf::hud_ammo_bar_position_no_clip].x,
                                   rf::hud_coords[rf::hud_ammo_signal_position_no_clip].x,
                                   rf::hud_coords[rf::hud_ammo_icon_position_no_clip].x});
    const int x = std::max(0, row_left - gap - w);
    const int y = rf::hud_coords[rf::hud_ammo_signal_position_no_clip].y + dy + (signal_h - h) / 2;

    rf::ubyte r, g, b, a;
    hud_vehicle_bar_fill_color(progress, r, g, b, a);
    const int fill_w = std::clamp(static_cast<int>(std::lround(w * progress)), 0, w);
    if (fill_w > 0) {
        rf::gr::set_color(r, g, b, static_cast<rf::ubyte>(255.0f * hud_refill_bar_fill_alpha * alpha));
        rf::gr::rect(x, y, fill_w, h);
    }
    if (fill_w < w) {
        rf::gr::set_color(0, 0, 0, static_cast<rf::ubyte>(255.0f * hud_refill_bar_back_alpha * alpha));
        rf::gr::rect(x + fill_w, y, w - fill_w, h);
    }
}

CallHook<void(int, int, int, rf::gr::Mode)> hud_render_ammo_gr_bitmap_hook{
    {
        // hud_render_ammo_clip
        0x0043A5E9u,
        0x0043A637u,
        0x0043A680u,
        // hud_render_ammo_power
        0x0043A988u,
        0x0043A9DDu,
        0x0043AA24u,
        // hud_render_ammo_no_clip
        0x0043AE80u,
        0x0043AEC3u,
        0x0043AF0Au,
    },
    [](int bm_handle, int x, int y, rf::gr::Mode mode) {
        hud_scaled_bitmap(bm_handle, x, y, g_hud_ammo_scale, mode);
    },
};

static void render_reticle_bitmap(int bm_handle, int x, int y, rf::gr::Mode mode, bool locked)
{
    float aim_dx = 0.0f;
    float aim_dy = 0.0f;
    if (!reticle_shown_for_slot(g_reticle_weapon_slot) || !vehicle_physics_camera_reticle_offset(&aim_dx, &aim_dy)) {
        return;
    }
    const ReticleConfig cfg = g_alpine_game_config.reticle_for_slot(g_reticle_weapon_slot);
    if (cfg.style) {
        hud_render_vector_reticle(cfg, rf::gr::clip_width() / 2 + static_cast<int>(aim_dx),
                                  rf::gr::clip_height() / 2 + static_cast<int>(aim_dy), locked);
        return;
    }
    const float scale = hud_reticle_scale();
    int clip_w = rf::gr::clip_width();
    int clip_h = rf::gr::clip_height();

    x = static_cast<int>((x - clip_w / 2.0F) * scale + clip_w / 2.0F + aim_dx);
    y = static_cast<int>((y - clip_h / 2.0F) * scale + clip_h / 2.0F + aim_dy);

    hud_scaled_bitmap(bm_handle, x, y, scale, mode);
}

CallHook<void(int, int, int, rf::gr::Mode)> render_reticle_locked_gr_bitmap_hook{
    0x0043A499,
    [](int bm_handle, int x, int y, rf::gr::Mode mode) {
        render_reticle_bitmap(bm_handle, x, y, mode, true);
    },
};

CallHook<void(int, int, int, rf::gr::Mode)> render_reticle_gr_bitmap_hook{
    0x0043A4FE,
    [](int bm_handle, int x, int y, rf::gr::Mode mode) {
        render_reticle_bitmap(bm_handle, x, y, mode, false);
    },
};

// Past every early-out, where the stock code picks the locked bitmap (if locked on and the weapon has one) or else the
// normal one, and skips a weapon without that. A weapon shown anyway draws its vector crosshair here, as not locked on;
// the stock code then takes its skip.
CodeInjection render_reticle_no_bitmap_injection{
    0x0043A43C,
    [](auto& regs) {
        const int slot = g_reticle_weapon_slot;
        if (slot < 0 || slot >= rf::num_weapon_types || !reticle_shown_for_slot(slot)) {
            return;
        }
        const rf::WeaponInfo& info = rf::weapon_types[slot];
        // The player_fpgun_locked_on result, stored over the argument slot at 0x0043A42A.
        const bool locked = addr_as_ref<uint8_t>(regs.esp + 0x1C) == 1;
        if ((locked && info.hud_locked_reticle_bitmap >= 0) || info.hud_reticle_bitmap >= 0) {
            return;
        }
        const ReticleConfig cfg = g_alpine_game_config.reticle_for_slot(slot);
        float aim_dx = 0.0f;
        float aim_dy = 0.0f;
        if (cfg.style && vehicle_physics_camera_reticle_offset(&aim_dx, &aim_dy)) {
            hud_render_vector_reticle(cfg, rf::gr::clip_width() / 2 + static_cast<int>(aim_dx),
                                      rf::gr::clip_height() / 2 + static_cast<int>(aim_dy), false);
        }
    },
};

// After the stock vehicle check (AL = entity_is_apc(host), ESI = host), reached in a vehicle by all but the jeep
// gunner: stock shows no crosshair outside the APC. A weapon with no stock bitmap that Show crosshair was turned on
// for, and that has a vector style, passes it here, so the remaining checks apply and the no-bitmap injection above
// draws it. Without a stored Show override nothing changes.
CodeInjection render_reticle_vehicle_check_injection{
    0x0043A395,
    [](auto& regs) {
        if (regs.eax.value & 0xFF) {
            return;
        }
        // What player_get_current_weapon, next after the check, returns in a vehicle.
        const rf::Entity* host = regs.esi;
        const int slot = host->ai.current_primary_weapon;
        const auto& shown = g_alpine_game_config.weapon_reticle_show;
        const auto it = shown.find(reticle_weapon_name(slot));
        if (it != shown.end() && it->second && !reticle_has_bitmap(slot)
            && g_alpine_game_config.reticle_for_slot(slot).style) {
            regs.eax = 1;
        }
    },
};

void hud_draw_reticle_preview(int weapon_slot, bool locked, int cx, int cy)
{
    if (!reticle_shown_for_slot(weapon_slot)) {
        return;
    }
    const std::string_view name = reticle_weapon_name(weapon_slot);
    const ReticleConfig cfg = g_alpine_game_config.reticle_for_weapon(name);
    if (cfg.style) {
        hud_render_vector_reticle(cfg, cx, cy, locked);
        return;
    }

    int bmh = -1;
    bool custom = false;
    const float scale = hud_reticle_scale();
    const bool big_reticle = scale > 1.0f;
    if (!name.empty()) {
        const rf::WeaponInfo& info = rf::weapon_types[weapon_slot];
        const bool use_locked = locked && info.hud_locked_reticle_bitmap >= 0;
        bmh = use_locked ? info.hud_locked_reticle_bitmap : info.hud_reticle_bitmap;
        custom = use_locked && weapon_slot == rf::rocket_launcher_weapon_type
            ? rocket_locked_reticle_is_customized(big_reticle)
            : weapon_reticle_is_customized(weapon_slot, big_reticle);
    }
    else {
        // The default shows reticle_0, the one most weapons share; borrow a weapon's handle to it (weapon
        // init loads them) rather than loading one the level code might free.
        for (int i = 0; i < rf::num_weapon_types && bmh < 0; ++i) {
            const int handle = rf::weapon_types[i].hud_reticle_bitmap;
            const char* file = handle >= 0 ? rf::bm::get_filename(handle) : nullptr;
            if (file && string_iequals(file, "reticle_0.tga")) {
                bmh = handle;
                custom = weapon_reticle_is_customized(i, big_reticle);
            }
        }
    }
    if (bmh < 0) {
        return;
    }
    int w = 0;
    int h = 0;
    rf::bm::get_dimensions(bmh, &w, &h);
    rf::gr::set_color(reticle_tint(cfg, locked, custom));
    hud_scaled_bitmap(bmh, cx - static_cast<int>(w * scale / 2.0f), cy - static_cast<int>(h * scale / 2.0f), scale);
}

CallHook<void(int, int, int, int)> render_reticle_set_color_hook{
    0x0043A4D7,
    [](int, int, int, int) {
        const ReticleConfig cfg = g_alpine_game_config.reticle_for_slot(g_reticle_weapon_slot);
        const rf::Color clr = reticle_tint(cfg, false, g_displaying_custom_reticle);
        render_reticle_set_color_hook.call_target(clr.red, clr.green, clr.blue, clr.alpha);
    },
};

CallHook<void(int, int, int, int)> render_reticle_locked_set_color_hook{
    0x0043A472,
    [](int, int, int, int) {
        const ReticleConfig cfg = g_alpine_game_config.reticle_for_slot(g_reticle_weapon_slot);
        const rf::Color clr = reticle_tint(cfg, true, g_displaying_custom_reticle);
        render_reticle_locked_set_color_hook.call_target(clr.red, clr.green, clr.blue, clr.alpha);
    },
};

CodeInjection render_reticle_check_custom_injection{
    0x0043A3B1,
    [](auto& regs) {
        int weap_slot = regs.eax;
        g_reticle_weapon_slot = weap_slot;

        if (weap_slot >= 0) {
            bool big_reticle = hud_reticle_scale() > 1.0f; // reticle is using _1 variant
            g_displaying_custom_reticle = weapon_reticle_is_customized(weap_slot, big_reticle);

            // special case for rocket lock on reticle
            if (weap_slot == rf::rocket_launcher_weapon_type) {
                rf::Player* pp = regs.edi;
                if (rf::player_fpgun_locked_on(pp)) {
                    g_displaying_custom_reticle = rocket_locked_reticle_is_customized(big_reticle);
                }
            }
        }
        else {
            g_displaying_custom_reticle = false;
        }
    },
};

// A weapon with no FP mesh is confusing, render the weapon's display name
// so at least you know what gun you have out.
bool weapon_has_first_person_mesh(int weapon_type)
{
    if (weapon_type < 0 || weapon_type >= rf::num_weapon_types) {
        return true;
    }
    const char* filename = rf::weapon_types[weapon_type].first_person_vmesh_filename;
    return filename && *filename;
}

void hud_render_weapon_name_label(int weapon_type)
{
    // Hidden with the first person weapon itself.
    if (!rf::local_player || !rf::local_player->settings.render_fpgun) {
        return;
    }
    if (weapon_has_first_person_mesh(weapon_type)) {
        return;
    }
    const char* name = rf::weapon_types[weapon_type].display_name;
    if (!name || !*name) {
        name = rf::weapon_types[weapon_type].name;   // fall back to the class name
    }
    if (!name || !*name) {
        return;
    }

    const int font_id = rf::hud_text_font_num;
    const auto [text_w, text_h] = rf::gr::get_string_size(name, font_id);

    const int pad = std::max(4, static_cast<int>(6 * g_hud_ammo_scale));
    const int box_w = text_w + pad * 2;
    const int box_h = text_h + pad;
    const int margin_x = std::max(8, static_cast<int>(12 * g_hud_ammo_scale));
    const int margin_y = std::max(40, static_cast<int>(64 * g_hud_ammo_scale));
    const int box_x = rf::gr::screen_width() - box_w - margin_x;
    const int box_y = rf::gr::screen_height() - box_h - margin_y;

    rf::gr::set_color(0, 0, 0, 140);
    rf::gr::rect(box_x, box_y, box_w, box_h);
    rf::gr::set_color(rf::hud_full_color);
    hud_rect_border(box_x, box_y, box_w, box_h, 1);
    rf::gr::string(box_x + pad, box_y + pad / 2, name, font_id);
}

FunHook<void(rf::Entity*, int, int, bool)> hud_render_ammo_hook{
    0x0043A510,
    [](rf::Entity *entity, int weapon_type, int offset_y, bool is_inactive) {
        offset_y = static_cast<int>(offset_y * g_hud_ammo_scale);
        hud_render_ammo_hook.call_target(entity, weapon_type, offset_y, is_inactive);
        if (!is_inactive) {
            hud_render_weapon_name_label(weapon_type);
        }
    },
};

FunHook<void(rf::Entity*, int)> hud_render_ammo_no_clip_hook{
    0x0043ADD0,
    [](rf::Entity* entity, int weapon_type) {
        hud_render_ammo_no_clip_hook.call_target(entity, weapon_type);
        // Only the firing seat's paths hand this widget a hull: the jeep gunner's, a turret's, and ours.
        if (rf::is_multi && vehicle_damage_class(entity) >= 0) {
            hud_render_vehicle_refill_bar(entity, 0, 0);
        }
        if (rf::is_multi && hud_ammo_is_driven_class(entity)) {
            if (hud_ammo_hull_has_secondary(entity)) {
                constexpr rf::HudItem no_clip_items[] = {
                    rf::hud_ammo_bar_position_no_clip,
                    rf::hud_ammo_signal_position_no_clip,
                    rf::hud_ammo_icon_position_no_clip,
                    rf::hud_ammo_in_inv_ul_region_coord_no_clip,
                };
                const int dy = static_cast<int>(hud_second_ammo_slot_offset_y * g_hud_ammo_scale);
                for (auto item : no_clip_items) {
                    rf::hud_coords[item].y += dy;
                }
                hud_render_ammo_no_clip_hook.call_target(entity, entity->ai.current_secondary_weapon);
                for (auto item : no_clip_items) {
                    rf::hud_coords[item].y -= dy;
                }
                hud_render_vehicle_refill_bar(entity, 1, dy);
            }
            return;
        }
        hud_render_weapon_name_label(weapon_type);
    },
};

CallHook<bool(rf::Entity*)> hud_weapons_render_jeep_gunner_hook{
    {
        0x0043B0E6,
        0x0043B128,
    },
    [](rf::Entity* ep) {
        return hud_weapons_render_jeep_gunner_hook.call_target(ep) || hud_ammo_driven_hull(ep) != nullptr;
    },
};

void hud_weapons_set_big(bool is_big)
{
    rf::HudItem ammo_hud_items[] = {
        rf::hud_ammo_bar,
        rf::hud_ammo_signal,
        rf::hud_ammo_icon,
        rf::hud_ammo_in_clip_text_ul_region_coord,
        rf::hud_ammo_in_clip_text_width_and_height,
        rf::hud_ammo_in_inv_text_ul_region_coord,
        rf::hud_ammo_in_inv_text_width_and_height,
        rf::hud_ammo_bar_position_no_clip,
        rf::hud_ammo_signal_position_no_clip,
        rf::hud_ammo_icon_position_no_clip,
        rf::hud_ammo_in_inv_ul_region_coord_no_clip,
        rf::hud_ammo_in_inv_text_width_and_height_no_clip,
        rf::hud_ammo_in_clip_ul_coord,
        rf::hud_ammo_in_clip_width_and_height,
    };
    g_hud_ammo_scale = is_big ? 1.875f : 1.0f;
    for (auto item_num : ammo_hud_items) {
        rf::hud_coords[item_num] = hud_scale_coords(rf::hud_coords[item_num], g_hud_ammo_scale);
    }
    rf::hud_ammo_font = rf::gr::load_font(is_big ? "biggerfont.vf" : "bigfont.vf");
}


static void hud_ammo_bitmap_size(int bmh, int& w, int& h)
{
    w = 0;
    h = 0;
    if (bmh >= 0) {
        rf::bm::get_dimensions(bmh, &w, &h);
    }
    w = static_cast<int>(std::round(w * g_hud_ammo_scale));
    h = static_cast<int>(std::round(h * g_hud_ammo_scale));
}

// Union of the clip, power and no-clip layouts, so the result does not change with the weapon; plus the
// second row while one is drawn.
int hud_ammo_counter_bottom_y()
{
    auto bm_bottom = [](rf::HudItem item, int bmh) {
        int w, h;
        hud_ammo_bitmap_size(bmh, w, h);
        return rf::hud_coords[item].y + h;
    };
    auto text_bottom = [](rf::HudItem ul, rf::HudItem wh) {
        return rf::hud_coords[ul].y + rf::hud_coords[wh].y;
    };
    return std::max({
        bm_bottom(rf::hud_ammo_bar, rf::hud_ammo_bar_bmh),
        bm_bottom(rf::hud_ammo_bar, rf::hud_ammo_bar_power_bmh),
        bm_bottom(rf::hud_ammo_signal, rf::hud_ammo_signal_green_bmh),
        bm_bottom(rf::hud_ammo_bar_position_no_clip, rf::hud_noclip_ammo_bar_bmh),
        bm_bottom(rf::hud_ammo_signal_position_no_clip, rf::hud_ammo_signal_green_bmh),
        text_bottom(rf::hud_ammo_in_clip_text_ul_region_coord, rf::hud_ammo_in_clip_text_width_and_height),
        text_bottom(rf::hud_ammo_in_inv_text_ul_region_coord, rf::hud_ammo_in_inv_text_width_and_height),
        text_bottom(rf::hud_ammo_in_inv_ul_region_coord_no_clip, rf::hud_ammo_in_inv_text_width_and_height_no_clip),
        text_bottom(rf::hud_ammo_in_clip_ul_coord, rf::hud_ammo_in_clip_width_and_height),
    }) + (hud_weapons_is_double_ammo() ? static_cast<int>(hud_second_ammo_slot_offset_y * g_hud_ammo_scale) : 0);
}

int hud_ammo_counter_right_x()
{
    int bar_w, bar_h, noclip_w, noclip_h;
    hud_ammo_bitmap_size(rf::hud_ammo_bar_bmh, bar_w, bar_h);
    hud_ammo_bitmap_size(rf::hud_noclip_ammo_bar_bmh, noclip_w, noclip_h);
    return std::max(rf::hud_coords[rf::hud_ammo_bar].x + bar_w,
                    rf::hud_coords[rf::hud_ammo_bar_position_no_clip].x + noclip_w);
}

bool hud_weapons_is_double_ammo()
{
    if (rf::is_multi) {
        rf::Player* pp = multi_spectate_is_following_player() ? multi_spectate_get_target_player() : rf::local_player;
        rf::Entity* hull = pp ? hud_ammo_driven_hull(rf::entity_from_handle(pp->entity_handle)) : nullptr;
        return hull && hud_ammo_hull_has_secondary(hull);
    }
    rf::Entity* entity = rf::entity_from_handle(rf::local_player->entity_handle);
    if (!entity) {
        return false;
    }
    auto weapon_type = entity->ai.current_primary_weapon;
    return weapon_type == rf::machine_pistol_weapon_type || weapon_type == rf::machine_pistol_special_weapon_type;
}

static bool is_mouse_wheel_down() {
    static bool was_mouse_3_down = false;
    static HighResTimer mouse_3_up_cool_down_timer{};
    constexpr int MOUSE_BUTTON_3 = 2;
    const bool is_mouse_3_down = rf::mouse_button_is_down(MOUSE_BUTTON_3);
    if (!is_mouse_3_down && was_mouse_3_down) {
        // Use a cool down after key up to avoid accidental
        // weapon cycle selection.
        constexpr uint64_t COOL_DOWN_MS = 64;
        mouse_3_up_cool_down_timer.set_ms(COOL_DOWN_MS);
    } else if (is_mouse_3_down) {
        mouse_3_up_cool_down_timer.invalidate();
    }
    was_mouse_3_down = is_mouse_3_down;
    return is_mouse_3_down || (mouse_3_up_cool_down_timer.valid()
        && !mouse_3_up_cool_down_timer.elapsed());
}

FunHook<void(rf::Player*, int, bool)> player_select_next_primary_hook{
    0x004A3770,
    [] (rf::Player* const player, const int a2, const bool play_sound) {
        if (!is_mouse_wheel_down() || rf::hud_render_weapon_cycle) {
            player_select_next_primary_hook.call_target(player, a2, play_sound);
        }
    },
};

FunHook<void(rf::Player*, int, bool)> player_select_prev_primary_hook{
    0x004A3BE0,
    [] (rf::Player* const player, const int a2, const bool play_sound) {
        if (!is_mouse_wheel_down() || rf::hud_render_weapon_cycle) {
            player_select_prev_primary_hook.call_target(player, a2, play_sound);
        }
    },
};

static std::string g_reticle_edit_weapon; // canonical weapon class name, empty = default

ReticleConfig& reticle_edit_target()
{
    if (!g_reticle_edit_weapon.empty() && !g_alpine_game_config.weapon_reticles.contains(g_reticle_edit_weapon)) {
        g_reticle_edit_weapon.clear(); // override was removed
    }
    return g_alpine_game_config.reticle_edit(g_reticle_edit_weapon);
}

std::optional<uint32_t>& reticle_edit_color(bool locked)
{
    reticle_edit_target();
    return g_alpine_game_config.reticle_edit_color(g_reticle_edit_weapon, locked);
}

bool reticle_editing_default()
{
    return &reticle_edit_target() == &g_alpine_game_config.reticle;
}

std::string reticle_edit_target_label()
{
    return g_reticle_edit_weapon.empty() ? "default" : "weapon: " + g_reticle_edit_weapon;
}

static void handle_reticle_int_cmd(std::optional<int> value, const ReticleIntField& f)
{
    ReticleConfig& cfg = reticle_edit_target();
    if (value) {
        reticle_set_int(cfg, f, *value);
    }
    rf::console::print("{} is {} {} ({})", f.label, cfg.*f.member, f.kind == ReticleFieldKind::Angle ? "degrees" : "px",
                       reticle_edit_target_label());
}

// "current" is the weapon whose crosshair is on screen: the viewed player's (the spectated one's in first person
// spectate), or his vehicle's or turret's, from player_get_current_weapon as the stock crosshair and ammo HUD read it.
static int reticle_resolve_weapon(const std::string& s)
{
    if (string_to_lower(s) == "current") {
        rf::Player* pp = multi_spectate_is_first_person() ? multi_spectate_get_target_player() : rf::local_player;
        return pp ? rf::player_get_current_weapon(pp) : -1;
    }
    return rf::weapon_lookup_type(s.c_str());
}

ConsoleCommand2 reticle_dot_size_cmd{
    "ui_reticle_dot_size",
    [](std::optional<int> value) {
        handle_reticle_int_cmd(value, reticle_int_field(&ReticleConfig::dot_size));
    },
    "Set the crosshair dot size.",
    "ui_reticle_dot_size [px]",
};

ConsoleCommand2 reticle_cross_length_cmd{
    "ui_reticle_cross_length",
    [](std::optional<int> value) {
        handle_reticle_int_cmd(value, reticle_int_field(&ReticleConfig::cross_length));
    },
    "Set the crosshair cross arm length.",
    "ui_reticle_cross_length [px]",
};

ConsoleCommand2 reticle_cross_thickness_cmd{
    "ui_reticle_cross_thickness",
    [](std::optional<int> value) {
        handle_reticle_int_cmd(value, reticle_int_field(&ReticleConfig::cross_thickness));
    },
    "Set the crosshair cross thickness.",
    "ui_reticle_cross_thickness [px]",
};

ConsoleCommand2 reticle_cross_gap_cmd{
    "ui_reticle_cross_gap",
    [](std::optional<int> value) {
        handle_reticle_int_cmd(value, reticle_int_field(&ReticleConfig::cross_gap));
    },
    "Set the crosshair cross center gap.",
    "ui_reticle_cross_gap [px]",
};

ConsoleCommand2 reticle_square_size_cmd{
    "ui_reticle_square_size",
    [](std::optional<int> value) {
        handle_reticle_int_cmd(value, reticle_int_field(&ReticleConfig::square_size));
    },
    "Set the crosshair square half-width.",
    "ui_reticle_square_size [px]",
};

ConsoleCommand2 reticle_circle_size_cmd{
    "ui_reticle_circle_size",
    [](std::optional<int> value) {
        handle_reticle_int_cmd(value, reticle_int_field(&ReticleConfig::circle_size));
    },
    "Set the crosshair circle radius.",
    "ui_reticle_circle_size [px]",
};

ConsoleCommand2 reticle_triangle_size_cmd{
    "ui_reticle_triangle_size",
    [](std::optional<int> value) {
        handle_reticle_int_cmd(value, reticle_int_field(&ReticleConfig::triangle_size));
    },
    "Set the crosshair triangle size, center to tip.",
    "ui_reticle_triangle_size [px]",
};

ConsoleCommand2 reticle_square_thickness_cmd{
    "ui_reticle_square_thickness",
    [](std::optional<int> value) {
        handle_reticle_int_cmd(value, reticle_int_field(&ReticleConfig::square_thickness));
    },
    "Set the crosshair square line thickness.",
    "ui_reticle_square_thickness [px]",
};

ConsoleCommand2 reticle_circle_thickness_cmd{
    "ui_reticle_circle_thickness",
    [](std::optional<int> value) {
        handle_reticle_int_cmd(value, reticle_int_field(&ReticleConfig::circle_thickness));
    },
    "Set the crosshair circle line thickness.",
    "ui_reticle_circle_thickness [px]",
};

ConsoleCommand2 reticle_triangle_thickness_cmd{
    "ui_reticle_triangle_thickness",
    [](std::optional<int> value) {
        handle_reticle_int_cmd(value, reticle_int_field(&ReticleConfig::triangle_thickness));
    },
    "Set the crosshair triangle line thickness.",
    "ui_reticle_triangle_thickness [px]",
};

ConsoleCommand2 reticle_square_angle_cmd{
    "ui_reticle_square_angle",
    [](std::optional<int> value) {
        handle_reticle_int_cmd(value, reticle_int_field(&ReticleConfig::square_angle));
    },
    "Set the crosshair square rotation, clockwise.",
    "ui_reticle_square_angle [degrees]",
};

ConsoleCommand2 reticle_triangle_angle_cmd{
    "ui_reticle_triangle_angle",
    [](std::optional<int> value) {
        handle_reticle_int_cmd(value, reticle_int_field(&ReticleConfig::triangle_angle));
    },
    "Set the crosshair triangle rotation, clockwise.",
    "ui_reticle_triangle_angle [degrees]",
};

ConsoleCommand2 reticle_outline_cmd{
    "ui_reticle_outline",
    [](std::optional<int> value) {
        handle_reticle_int_cmd(value, reticle_int_field(&ReticleConfig::outline));
    },
    "Set the crosshair outline thickness (0 disables).",
    "ui_reticle_outline [px]",
};

ConsoleCommand2 reticle_style_cmd{
    "ui_reticle_style",
    [](std::optional<std::string> style_opt) {
        ReticleConfig& cfg = reticle_edit_target();
        if (style_opt) {
            const auto style = reticle_style_from_string(*style_opt);
            if (!style) {
                rf::console::print("Invalid shapes. Join dot, cross, square, circle, triangle with '+' (e.g. "
                                   "dot+circle), or use default.");
                return;
            }
            reticle_set_int(cfg, reticle_int_field(&ReticleConfig::style), *style);
        }
        rf::console::print("Crosshair shapes are {} ({})", reticle_style_to_string(cfg.style),
                           reticle_edit_target_label());
    },
    "Select the crosshair shapes: default (weapon bitmap) or any '+'-joined mix of dot, cross, square, circle, "
    "triangle.",
    "ui_reticle_style [default|all|dot|cross|square|circle|triangle|a+b+c]",
};

ConsoleCommand2 reticle_outline_shapes_cmd{
    "ui_reticle_outline_shapes",
    [](std::optional<std::string> shapes_opt) {
        ReticleConfig& cfg = reticle_edit_target();
        if (shapes_opt) {
            const auto mask = string_iequals(*shapes_opt, "default") ? std::optional{ReticleConfig{}.outline_shapes}
                                                                      : reticle_style_from_string(*shapes_opt);
            if (!mask) {
                rf::console::print("Invalid shapes. Use all, none, or a '+'-joined mix of dot, cross, square, "
                                   "circle, triangle.");
                return;
            }
            reticle_set_int(cfg, reticle_int_field(&ReticleConfig::outline_shapes), *mask);
        }
        const int shapes = cfg.outline_shapes;
        rf::console::print("Crosshair outline applies to {} ({})",
                           shapes == reticle_shapes_all ? "all shapes"
                           : shapes == 0                ? "no shapes"
                                                        : reticle_style_to_string(shapes),
                           reticle_edit_target_label());
    },
    "Select which crosshair shapes get the outline (thickness via ui_reticle_outline, color via "
    "ui_color_reticle_outline).",
    "ui_reticle_outline_shapes [default|all|none|dot|cross|square|circle|triangle|a+b+c]",
};

ConsoleCommand2 reticle_weapon_cmd{
    "ui_reticle_weapon",
    [](std::optional<std::string> arg) {
        if (!arg) {
            rf::console::print("Crosshair commands edit: {}", reticle_edit_target_label());
            if (g_alpine_game_config.weapon_reticles.empty()) {
                rf::console::print("No per-weapon crosshairs.");
            }
            for (const auto& [name, cfg] : g_alpine_game_config.weapon_reticles) {
                rf::console::print("  {}: {}", name, reticle_style_to_string(cfg.style));
            }
            return;
        }
        if (string_iequals(*arg, "default")) {
            g_reticle_edit_weapon.clear();
        }
        else {
            const std::string_view name = reticle_weapon_name(reticle_resolve_weapon(*arg));
            if (name.empty()) {
                rf::console::print("Unknown weapon '{}'. Use default, current, or a weapon class name (quote names "
                                   "with spaces).", *arg);
                return;
            }
            if (!g_alpine_game_config.weapon_reticles.contains(name)) {
                g_alpine_game_config.reticle_edit(name);
                rf::console::print("Created a crosshair for {} (copied from the default).", name);
            }
            g_reticle_edit_weapon = name;
        }
        rf::console::print("Crosshair commands now edit: {}", reticle_edit_target_label());
    },
    "Select which crosshair the ui_reticle_* and ui_color_reticle* commands edit: default, current (weapon in use), or "
    "a weapon class name. Creates the per-weapon crosshair if missing. No argument lists per-weapon crosshairs.",
    "ui_reticle_weapon [default|current|<weapon name>]",
};

ConsoleCommand2 reticle_show_cmd{
    "ui_reticle_show",
    [](std::optional<std::string> weapon, std::optional<std::string> state) {
        auto is_state = [](const std::string& s) {
            return string_iequals(s, "on") || string_iequals(s, "off") || string_iequals(s, "default");
        };
        if (weapon && !state && is_state(*weapon)) {
            state = std::move(weapon);
            weapon.reset();
        }
        int slot = -1;
        if (weapon) {
            slot = reticle_resolve_weapon(*weapon);
            if (reticle_weapon_name(slot).empty()) {
                if (string_iequals(*weapon, "current")) {
                    rf::console::print("No weapon is held.");
                }
                else {
                    rf::console::print("Unknown weapon '{}'. Use current or a weapon class name (quote names with "
                                       "spaces).", *weapon);
                }
                return;
            }
        }
        else if (!reticle_editing_default()) {
            slot = rf::weapon_lookup_type(g_reticle_edit_weapon.c_str());
        }
        if (reticle_weapon_name(slot).empty()) {
            rf::console::print("Specify a weapon, or select one first with ui_reticle_weapon. The default crosshair "
                               "is always shown.");
            return;
        }
        if (state) {
            if (!is_state(*state)) {
                rf::console::print("Use on, off, or default.");
                return;
            }
            reticle_set_shown(slot, string_iequals(*state, "default") ? std::nullopt
                                                                      : std::optional{string_iequals(*state, "on")});
        }
        const std::string_view name = reticle_weapon_name(slot);
        const char* const origin = g_alpine_game_config.weapon_reticle_show.contains(name) ? "" : " (default)";
        if (!reticle_shown_for_slot(slot)) {
            rf::console::print("{} shows no crosshair{}.", name, origin);
        }
        else if (!reticle_has_bitmap(slot) && !g_alpine_game_config.reticle_for_slot(slot).style) {
            rf::console::print("{} shows a crosshair{}, but draws nothing: it has no stock crosshair and no shapes are "
                               "on.", name, origin);
        }
        else {
            rf::console::print("{} shows a crosshair{}.", name, origin);
        }
    },
    "Set whether a weapon (the one selected with ui_reticle_weapon if none is given) shows a crosshair. By default it "
    "does if the stock game gives it one. No state prints the setting.",
    "ui_reticle_show [current|<weapon name>] [on|off|default]",
};

ConsoleCommand2 reticle_weapon_reset_cmd{
    "ui_reticle_weapon_reset",
    [](std::optional<std::string> arg) {
        std::string name = arg ? std::string{reticle_weapon_name(reticle_resolve_weapon(*arg))} : g_reticle_edit_weapon;
        if (arg && name.empty()) {
            // A weapon a mod no longer defines can still have an override.
            const auto& weapons = g_alpine_game_config.weapon_reticles;
            const auto it = std::ranges::find_if(weapons, [&](const auto& e) { return string_iequals(e.first, *arg); });
            if (it != weapons.end()) {
                name = it->first;
            }
        }
        if (name.empty()) {
            rf::console::print("Specify a weapon, or select one first with ui_reticle_weapon.");
            return;
        }
        if (g_alpine_game_config.weapon_reticles.erase(name)) {
            rf::console::print("Removed the crosshair of {}; it now uses the default crosshair.", name);
        }
        else {
            rf::console::print("{} has no crosshair of its own.", name);
        }
        if (g_reticle_edit_weapon == name) {
            g_reticle_edit_weapon.clear();
        }
    },
    "Remove a per-weapon crosshair (the selected weapon, or the named one) so that weapon uses the default crosshair.",
    "ui_reticle_weapon_reset [current|<weapon name>]",
};

// The source is a weapon's effective config, so a weapon without an override copies the default.
ConsoleCommand2 reticle_weapon_copy_cmd{
    "ui_reticle_weapon_copy",
    [](std::string from, std::string to) {
        auto resolve = [](const std::string& s, std::string& name) {
            if (string_iequals(s, "default")) {
                return true;
            }
            name = reticle_weapon_name(reticle_resolve_weapon(s));
            if (name.empty()) {
                rf::console::print("Unknown weapon '{}'. Use default, current, or a weapon class name (quote names "
                                   "with spaces).", s);
                return false;
            }
            return true;
        };
        std::string from_name, to_name;
        if (!resolve(from, from_name) || !resolve(to, to_name)) {
            return;
        }
        const ReticleConfig src = g_alpine_game_config.reticle_for_weapon(from_name); // copy: dest may alias
        g_alpine_game_config.set_reticle(to_name, src);
        rf::console::print("Copied the crosshair from {} to {}.", from_name.empty() ? "default" : from_name,
                           to_name.empty() ? "default" : to_name);
    },
    "Copy a crosshair: from/to are default, current (weapon in use), or a weapon class name. Copying to a weapon "
    "creates its per-weapon crosshair.",
    "ui_reticle_weapon_copy <from> <to>",
};

ConsoleCommand2 reticle_code_cmd{
    "ui_reticle_code",
    []() {
        reticle_edit_target();
        const std::string code = reticle_share_code(g_alpine_game_config.reticle_for_weapon(g_reticle_edit_weapon));
        write_clipboard_text(code);
        rf::console::print("Crosshair code for {} (copied to clipboard): {}", reticle_edit_target_label(), code);
    },
    "Print the share code of the crosshair selected with ui_reticle_weapon and copy it to the clipboard.",
};

ConsoleCommand2 reticle_load_cmd{
    "ui_reticle_load",
    [](std::optional<std::string> arg) {
        const auto& saved = g_alpine_game_config.saved_reticles;
        if (!arg) {
            if (saved.empty()) {
                rf::console::print("No saved crosshairs. Save one with ui_reticle_save.");
            }
            for (const auto& [name, code] : saved) {
                rf::console::print("  {}: {}", name, code);
            }
            return;
        }
        auto cfg = reticle_from_share_code(*arg);
        if (!cfg) {
            const auto it = g_alpine_game_config.saved_reticle_find(*arg);
            if (it == saved.end()) {
                rf::console::print("'{}' is not a crosshair code or a saved crosshair name.", *arg);
                return;
            }
            cfg = reticle_from_share_code(it->second);
            if (!cfg) {
                rf::console::print("Saved crosshair '{}' has an unreadable code: {}", it->first, it->second);
                return;
            }
        }
        reticle_edit_target();
        g_alpine_game_config.set_reticle(g_reticle_edit_weapon, *cfg);
        rf::console::print("Loaded the crosshair into {}.", reticle_edit_target_label());
    },
    "Load a crosshair share code or saved crosshair into the crosshair selected with ui_reticle_weapon. No argument "
    "lists saved crosshairs.",
    "ui_reticle_load [code|saved name]",
};

ConsoleCommand2 reticle_save_cmd{
    "ui_reticle_save",
    [](ConsoleCasedString arg) {
        const std::string& name = arg.value;
        auto& saved = g_alpine_game_config.saved_reticles;
        if (!reticle_saved_name_valid(name)) {
            rf::console::print("Invalid name. Use up to {} letters, digits, spaces, '-', '_' or '.', not starting or "
                               "ending with a space (quote names with spaces).", reticle_saved_name_max_len);
            return;
        }
        const auto existing = g_alpine_game_config.saved_reticle_find(name);
        if (existing == saved.end() && saved.size() >= AlpineGameSettings::max_saved_reticles) {
            rf::console::print("You have {} saved crosshairs, the most allowed. Delete one with ui_reticle_delete.",
                               saved.size());
            return;
        }
        if (existing != saved.end()) {
            saved.erase(existing);
        }
        reticle_edit_target();
        saved[name] = reticle_share_code(g_alpine_game_config.reticle_for_weapon(g_reticle_edit_weapon));
        rf::console::print("Saved the crosshair of {} as '{}'.", reticle_edit_target_label(), name);
    },
    "Save the crosshair selected with ui_reticle_weapon under a name (replacing one of that name). Load it with "
    "ui_reticle_load.",
    "ui_reticle_save <name>",
};

ConsoleCommand2 reticle_delete_cmd{
    "ui_reticle_delete",
    [](ConsoleCasedString arg) {
        auto& saved = g_alpine_game_config.saved_reticles;
        if (const auto it = g_alpine_game_config.saved_reticle_find(arg.value); it != saved.end()) {
            rf::console::print("Deleted saved crosshair '{}'.", it->first);
            saved.erase(it);
        }
        else {
            rf::console::print("No saved crosshair named '{}'.", arg.value);
        }
    },
    "Delete a saved crosshair.",
    "ui_reticle_delete <name>",
};

void hud_weapons_apply_patches()
{
    // Big HUD support for ammo display
    hud_render_ammo_gr_bitmap_hook.install();
    hud_render_ammo_hook.install();
    hud_render_ammo_no_clip_hook.install();
    hud_weapons_render_jeep_gunner_hook.install();

    // reticle color, scale and vector reticle
    render_reticle_locked_gr_bitmap_hook.install();
    render_reticle_gr_bitmap_hook.install();
    render_reticle_set_color_hook.install();
    render_reticle_locked_set_color_hook.install();
    render_reticle_check_custom_injection.install();
    render_reticle_no_bitmap_injection.install();
    render_reticle_vehicle_check_injection.install();

    reticle_style_cmd.register_cmd();
    reticle_outline_shapes_cmd.register_cmd();
    reticle_weapon_cmd.register_cmd();
    reticle_show_cmd.register_cmd();
    reticle_weapon_reset_cmd.register_cmd();
    reticle_weapon_copy_cmd.register_cmd();
    reticle_code_cmd.register_cmd();
    reticle_load_cmd.register_cmd();
    reticle_save_cmd.register_cmd();
    reticle_delete_cmd.register_cmd();
    reticle_dot_size_cmd.register_cmd();
    reticle_cross_length_cmd.register_cmd();
    reticle_cross_thickness_cmd.register_cmd();
    reticle_cross_gap_cmd.register_cmd();
    reticle_square_size_cmd.register_cmd();
    reticle_circle_size_cmd.register_cmd();
    reticle_triangle_size_cmd.register_cmd();
    reticle_square_thickness_cmd.register_cmd();
    reticle_circle_thickness_cmd.register_cmd();
    reticle_triangle_thickness_cmd.register_cmd();
    reticle_square_angle_cmd.register_cmd();
    reticle_triangle_angle_cmd.register_cmd();
    reticle_outline_cmd.register_cmd();

    // Disable weapon cycle selection, if `Mouse 3` is pressed.
    player_select_next_primary_hook.install();
    player_select_prev_primary_hook.install();
}
