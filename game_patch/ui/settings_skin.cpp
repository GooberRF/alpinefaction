#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <limits>
#include <common/utils/string-utils.h>
#include "settings_skin.h"
#include "../bmpman/bmpman.h"
#include "../graphics/gr.h"
#include "../graphics/svg_cache.h"
#include "../graphics/ui_draw.h"
#include "../hud/hud_internal.h"
#include "../misc/alpine_settings.h"
#include "../rf/bmpman.h"
#include "../rf/gr/gr.h"
#include "../rf/gr/gr_font.h"

namespace
{

// Chrome bitmaps carry their own alpha; the vertex colour tints them, which is how the white
// icon sheets become any palette colour.
constexpr rf::gr::Mode skin_bitmap_mode{
    rf::gr::TEXTURE_SOURCE_CLAMP,
    rf::gr::COLOR_SOURCE_VERTEX_TIMES_TEXTURE,
    rf::gr::ALPHA_SOURCE_VERTEX_TIMES_TEXTURE,
    rf::gr::ALPHA_BLEND_ALPHA,
    rf::gr::ZBUFFER_TYPE_NONE,
    rf::gr::FOG_NOT_ALLOWED,
};

// The stock highlight colours: the red glow of a selected button and a lit list row.
constexpr rf::Color glow_hi{0x7C, 0x1C, 0x0A, 255};
constexpr rf::Color glow_mid{0x4A, 0x0A, 0x06, 255};
constexpr rf::Color glow_lo{0x1A, 0x03, 0x02, 255};
// Every highlighted button and switch in one even red, rather than a glow that fades to black at its ends.
constexpr bool flat_highlight = true;
constexpr rf::Color focus_ring_color{0xD0, 0x30, 0x20, 230};

void fill(int x, int y, int w, int h, rf::Color color)
{
    if (w <= 0 || h <= 0) {
        return;
    }
    rf::gr::set_color(color);
    rf::gr::rect(x, y, w, h);
}

void frame(int x, int y, int w, int h, int thickness, rf::Color color)
{
    if (w <= 0 || h <= 0 || thickness <= 0) {
        return;
    }
    rf::gr::set_color(color);
    hud_rect_border(x, y, w, h, thickness);
}

// Salts that derive a widget's internal sub-ids from its own id.
constexpr UiId dropdown_scroll_salt = 0xD30D0001u;
constexpr UiId dropdown_bar_salt = 0xD30D0002u;
constexpr UiId slider_edit_salt = 0x5D1E0001u;
constexpr UiId stepper_up_salt = 0x57E9A001u;
constexpr UiId stepper_down_salt = 0x57E9A002u;
constexpr UiId stepper_edit_salt = 0x57E9A003u;
constexpr UiId preview_drag_salt = 0x9E71D001u;
constexpr UiId switch_slide_salt = 0x5A1D0001u;

constexpr float switch_slide_seconds = 0.1f;

UiId sub_id(UiId id, UiId salt)
{
    return id ? (id ^ salt) : 0;
}

int font_h(int font)
{
    return rf::gr::get_font_height(font);
}

int scaled_px(float scale, float reference_px)
{
    return std::max(1, static_cast<int>(reference_px * scale + 0.5f));
}

// Flat bands standing in for a vertical gradient; the engine has no gradient primitive.
void band_fill(int x, int y, int w, int h, const rf::Color* colors, const float* stops, int count)
{
    for (int i = 0; i < count; ++i) {
        const int y0 = y + static_cast<int>(static_cast<float>(h) * stops[i]);
        const int y1 = y + static_cast<int>(static_cast<float>(h) * stops[i + 1]);
        fill(x, y0, w, y1 - y0, colors[i]);
    }
}

void bevel(int x, int y, int w, int h, int t, rf::Color hi, rf::Color lo)
{
    if (w <= 2 * t || h <= 2 * t) {
        return;
    }
    fill(x + t, y + t, w - 2 * t, t, hi);
    fill(x + t, y + t, t, h - 2 * t, hi);
    fill(x + t, y + h - 2 * t, w - 2 * t, t, lo);
    fill(x + w - 2 * t, y + t, t, h - 2 * t, lo);
}

void lamp_dot(const UiContext& ctx, int cx, int cy, float size, rf::Color color, bool lit)
{
    const float s = std::max(2.0f, size * ctx.scale());
    const float r = s * 0.5f;
    const rf::Color dark{static_cast<rf::ubyte>(color.red / 3), static_cast<rf::ubyte>(color.green / 3),
                         static_cast<rf::ubyte>(color.blue / 3), color.alpha};
    ui_rounded_rect(static_cast<float>(cx) - r, static_cast<float>(cy) - r, s, s, r,
                    lit ? color : dark);
}

bool text_focused(const UiContext& ctx, UiId id)
{
    return ctx.focused_text_id() == id;
}

bool focus_shown(const UiContext& ctx, UiId id)
{
    return id != 0 && ctx.focus_visible() && ctx.focus_id() == id;
}

void draw_focus_if_focused(const UiContext& ctx, const UiRect& d, UiId id)
{
    if (focus_shown(ctx, id)) {
        skin_focus_ring(ctx, d.x, d.y, d.w, d.h);
    }
}

// Typing into a numeric well with the kit's text machinery, in the units the well displays: a 0..1
// value shown as a percentage takes "35". The commit clamps to [min_value, max_value]. `activated`
// (Enter on the owning widget) opens it like a click. Hit-test only.
void numeric_entry(UiContext& ctx, const UiRect& well, UiId edit_id, float& value, const UiNumberFormat& fmt,
                   bool integral, float min_value, float max_value, int font, bool enabled, bool activated)
{
    const bool editing = text_focused(ctx, edit_id);
    std::string formatted = ui_format_number(value, fmt);
    const UiTextInputResult res = ui_text_input(ctx, well, edit_id, editing ? ctx.text_buffer() : formatted, 12,
                                                ui_char_filter_numeric, nullptr, font, enabled);
    if (!res.gained_focus) {
        if (!activated || !enabled || editing) {
            return;
        }
        ctx.focus_text(edit_id);
    }
    const float scale = fmt.display_scale != 0.0f ? fmt.display_scale : 1.0f;
    const float shown = value * scale;
    ctx.text_buffer() = integral ? std::format("{}", static_cast<int>(std::lround(shown))) : std::format("{:g}", shown);
    float* const target = &value;
    // The prefill is rounded for display, so an untouched box must not write it back.
    ctx.set_text_commit_callback([c = &ctx, target, min_value, max_value, integral, scale,
                                  prefill = ctx.text_buffer()](bool commit) {
        if (!commit || c->text_buffer() == prefill) {
            return;
        }
        try {
            float parsed = std::stof(c->text_buffer()) / scale;
            if (integral) {
                parsed = std::round(parsed);
            }
            if (std::isfinite(parsed)) {
                *target = std::clamp(parsed, min_value, max_value);
            }
        }
        catch (const std::exception&) {
            // Keep the value that was already there.
        }
    });
    ui_play_click();
}

// One sub-rect of a chrome sheet, drawn 1:1. `sheet_w`/`sheet_h` are the sheet's authored size;
// the sheet is rasterised at that size times the current scale, and `src_*` are authored pixels.
void skin_sheet_blit(const UiContext& ctx, const char* name, float sheet_w, float sheet_h, int x,
                     int y, float src_x, float src_y, float src_w, float src_h)
{
    const int bw = skin_px(ctx, sheet_w);
    const int bh = skin_px(ctx, sheet_h);
    const int bmh = svg_bitmap(name, bw, bh);
    if (bmh == -1) {
        return;
    }
    const int sx = static_cast<int>(src_x * ctx.scale() + 0.5f);
    const int sy = static_cast<int>(src_y * ctx.scale() + 0.5f);
    const int sw = std::min(skin_px(ctx, src_w), bw - sx);
    const int sh = std::min(skin_px(ctx, src_h), bh - sy);
    if (sw <= 0 || sh <= 0) {
        return;
    }
    rf::gr::set_color(255, 255, 255, 255);
    rf::gr::bitmap_scaled(bmh, x, y, sw, sh, sx, sy, sw, sh, false, false, skin_bitmap_mode);
}

void stretch_bitmap(int bm, const UiRect& d, rf::Color tint, bool flip_y)
{
    if (bm == -1 || d.w <= 0 || d.h <= 0) {
        return;
    }
    int bw = 0;
    int bh = 0;
    rf::bm::get_dimensions(bm, &bw, &bh);
    rf::gr::set_color(tint);
    rf::gr::bitmap_scaled(bm, d.x, d.y, d.w, d.h, 0, 0, bw, bh, false, flip_y, skin_bitmap_mode);
}

uint32_t argb(rf::Color c, float alpha)
{
    const auto a = static_cast<uint32_t>(std::lround(std::clamp(alpha, 0.0f, 1.0f) * 255.0f));
    return (a << 24) | (static_cast<uint32_t>(c.red) << 16) | (static_cast<uint32_t>(c.green) << 8) | c.blue;
}

rf::Color mix(rf::Color a, rf::Color b, float t)
{
    const auto lerp = [t](rf::ubyte x, rf::ubyte y) {
        return static_cast<rf::ubyte>(std::lround(static_cast<float>(x) + (static_cast<float>(y) - x) * t));
    };
    return rf::Color{lerp(a.red, b.red), lerp(a.green, b.green), lerp(a.blue, b.blue), 255};
}

// A pixel of stock's 640x480 panel art.
float groove_line(const UiContext& ctx)
{
    return std::max(1.0f, 2.25f * ctx.scale());
}

// Texture pixels per art pixel.
constexpr int art_detail = 4;
// The art's column and row that stretch are three pixels wide in the texture, so that a piece of it is one plain color.
constexpr int art_mid_extra = 2;

// Pixels of stock's server_list_panel.vbm, smoothed as they are when stretched to the screen, for draw_art. Clear ones
// lend no color. `mid_col` and `mid_row` stretch, -1 for none.
int art_bitmap(std::span<const rf::Color> art, int cols, int mid_col = -1, int mid_row = -1)
{
    const int rows = static_cast<int>(art.size()) / cols;
    const int last_col = cols + (mid_col >= 0 ? art_mid_extra : 0) - 1;
    const int last_row = rows + (mid_row >= 0 ? art_mid_extra : 0) - 1;
    return bm_create_procedural((last_col + 1) * art_detail, (last_row + 1) * art_detail, [&](int px, int py) {
        const float x = std::clamp((static_cast<float>(px) + 0.5f) / art_detail - 0.5f, 0.0f, 1.0f * last_col);
        const float y = std::clamp((static_cast<float>(py) + 0.5f) / art_detail - 0.5f, 0.0f, 1.0f * last_row);
        const int x0 = std::min(static_cast<int>(x), last_col - 1);
        const int y0 = std::min(static_cast<int>(y), last_row - 1);
        const float fx = x - static_cast<float>(x0);
        const float fy = y - static_cast<float>(y0);
        const auto art_at = [](int i, int mid) {
            return mid < 0 || i <= mid ? i : std::max(mid, i - art_mid_extra);
        };
        float red = 0.0f;
        float green = 0.0f;
        float blue = 0.0f;
        float alpha = 0.0f;
        for (int i = 0; i < 4; ++i) {
            const int dx = i & 1;
            const int dy = i >> 1;
            const rf::Color& p = art[art_at(y0 + dy, mid_row) * cols + art_at(x0 + dx, mid_col)];
            const float k = (dx ? fx : 1.0f - fx) * (dy ? fy : 1.0f - fy) * static_cast<float>(p.alpha) / 255.0f;
            red += k * p.red;
            green += k * p.green;
            blue += k * p.blue;
            alpha += k;
        }
        if (alpha <= 0.0f) {
            return 0u;
        }
        const auto channel = [alpha](float v) { return static_cast<rf::ubyte>(std::lround(v / alpha)); };
        return argb({channel(red), channel(green), channel(blue)}, alpha);
    });
}

// The pieces of `bm` between the cuts `sx` and `sy`, in its art's pixels, at `dx` and `dy` on the screen. No piece may
// be empty in the art, as the renderers skip those.
void draw_art(int bm, std::span<const float> sx, std::span<const float> sy, std::span<const float> dx,
              std::span<const float> dy)
{
    if (bm == -1) {
        return;
    }
    rf::gr::set_color(255, 255, 255, 255);
    for (std::size_t row = 0; row + 1 < sy.size(); ++row) {
        for (std::size_t col = 0; col + 1 < sx.size(); ++col) {
            const float w = dx[col + 1] - dx[col];
            const float h = dy[row + 1] - dy[row];
            if (w > 0.0f && h > 0.0f) {
                gr_bitmap_scaled_float(bm, dx[col], dy[row], w, h, sx[col] * art_detail, sy[row] * art_detail,
                                       (sx[col + 1] - sx[col]) * art_detail, (sy[row + 1] - sy[row]) * art_detail,
                                       false, false, skin_bitmap_mode);
            }
        }
    }
}

// The groove around the art's button openings: its corners, with a column and a row in the middle to stretch. Clear
// outside, where the steel shows, and in the opening.
int groove_bitmap()
{
    static const int bm = [] {
        constexpr rf::Color o{0, 0, 0, 0};
        constexpr rf::Color a{90, 90, 90};
        constexpr rf::Color b{131, 131, 123};
        constexpr rf::Color d{106, 106, 106};
        // Stock's follows the steel's own brightness.
        constexpr rf::Color l{178, 178, 180};
        constexpr rf::Color h{222, 222, 197};
        constexpr rf::Color f{172, 172, 164, 110};
        constexpr rf::Color art[] = {
            o, o, o, o, o, o, o, o,
            o, {98, 98, 98}, {82, 82, 82}, a, a, a, a, o,
            o, d, {131, 131, 131}, b, b, b, b, o,
            o, d, l, o, {106, 106, 98}, {131, 123, 115}, o, o,
            o, d, l, o, {115, 115, 106}, {148, 139, 131}, o, o,
            o, d, l, o, {123, 123, 115}, {164, 156, 148}, o, o,
            o, d, l, o, {139, 131, 123}, {172, 164, 156}, o, o,
            o, d, l, o, {123, 123, 115}, {156, 148, 139}, o, o,
            o, d, l, o, {123, 115, 115}, {148, 148, 139}, o, o,
            o, d, {115, 115, 106}, d, {115, 115, 115}, {139, 139, 131}, o, o,
            o, {139, 139, 131}, {205, 205, 189}, h, h, h, h, o,
            o, f, f, f, f, f, f, o,
            o, o, o, o, o, o, o, o,
        };
        return art_bitmap(art, 8, 3, 6);
    }();
    return bm;
}

// `r` is the groove's outside, `line` the size of an art pixel.
void button_groove(const UiRect& r, float line)
{
    const auto x = static_cast<float>(r.x);
    const auto y = static_cast<float>(r.y);
    const float right = x + static_cast<float>(r.w);
    const float bottom = y + static_cast<float>(r.h);
    // From the middle of the clear pixels outside, cut within the middle column and row.
    draw_art(groove_bitmap(), std::array{0.5f, 4.0f, 5.0f, 9.5f}, std::array{0.5f, 7.0f, 8.0f, 14.5f},
             std::array{x, x + 3.5f * line, right - 4.5f * line, right},
             std::array{y, y + 6.5f * line, bottom - 6.5f * line, bottom});
}

// The opening inside a groove at `r`: under its inner line, where nothing shows through it. Stock's is a line wider at
// the right and bottom.
UiRect groove_hole(const UiRect& r, float line)
{
    const int near_rim = static_cast<int>(2.0f * line);
    const int far_rim = static_cast<int>(3.0f * line);
    return UiRect{r.x + near_rim, r.y + near_rim, r.w - near_rim - far_rim, r.h - near_rim - far_rim};
}

// The steel box left of the opening, which holds the lamp: a bright left edge, and the lines above and below, which run
// on into the groove.
int lamp_box_bitmap()
{
    static const int bm = [] {
        constexpr rf::Color o{0, 0, 0, 0};
        constexpr rf::Color a{98, 98, 90};
        constexpr rf::Color l{213, 222, 230};
        constexpr rf::Color f{172, 172, 164, 110};
        constexpr rf::Color art[] = {
            o, o, o,
            o, {115, 106, 106}, a,
            o, l, f,
            o, l, o,
            o, a, a,
            o, f, f,
            o, o, o,
        };
        return art_bitmap(art, 3, 2, 3);
    }();
    return bm;
}

int lamp_bitmap(bool lit)
{
    // 0xRRGGBB
    static constexpr int cols = 8;
    static constexpr uint32_t art[] = {
        0x313131, 0x414141, 0x414141, 0x414141, 0x414141, 0x414141, 0x393941, 0x838373,
        0x313131, 0x393939, 0x393139, 0x413131, 0x413131, 0x413139, 0x393131, 0xBDB494,
        0x313131, 0x313139, 0x4A1818, 0x5A1010, 0x621010, 0x5A1010, 0x5A1818, 0xBDB494,
        0x313131, 0x393939, 0x5A1010, 0x7B0808, 0x7B0808, 0x7B0808, 0x731008, 0xBDB494,
        0x313131, 0x393939, 0x621010, 0x831010, 0x8B1010, 0x830808, 0x7B1008, 0xBDB494,
        0x313131, 0x393139, 0x6A1010, 0x8B1818, 0x8B1818, 0x8B1010, 0x831810, 0xBDB494,
        0x313131, 0x313131, 0x731818, 0x8B1818, 0x8B1818, 0x8B1818, 0x832018, 0xBDB494,
        0x313131, 0x313131, 0x731818, 0x8B2020, 0x8B1820, 0x8B1818, 0x8B2018, 0xBDB494,
        0x313131, 0x312931, 0x731818, 0x8B2929, 0x8B2929, 0x8B2020, 0x8B2020, 0xBDB494,
        0x313131, 0x312929, 0x731818, 0x8B2929, 0x8B3131, 0x8B2929, 0x8B2018, 0xBDB494,
        0x313131, 0x312929, 0x731818, 0x8B2929, 0x8B3131, 0x8B2929, 0x8B1818, 0xBDB494,
        0x313131, 0x312929, 0x731818, 0x8B2020, 0x8B2929, 0x8B2929, 0x8B2018, 0xBDB494,
        0x313131, 0x292929, 0x732020, 0x8B2020, 0x8B2020, 0x8B2020, 0x8B1818, 0xBDB494,
        0x313131, 0x292929, 0x731818, 0x8B2020, 0x8B2020, 0x8B1818, 0x8B1810, 0xBDB494,
        0x313131, 0x292929, 0x6A1818, 0x8B1818, 0x8B1818, 0x8B1818, 0x831818, 0xBDB494,
        0x313131, 0x292929, 0x621010, 0x831818, 0x8B1818, 0x8B1818, 0x831010, 0xBDB494,
        0x313131, 0x292929, 0x5A1010, 0x7B1010, 0x7B1010, 0x7B0808, 0x7B1010, 0xBDB494,
        0x313131, 0x292929, 0x5A1010, 0x730808, 0x7B0808, 0x730000, 0x731010, 0xBDB494,
        0x313131, 0x202020, 0x4A1010, 0x5A0808, 0x620808, 0x5A0808, 0x5A1810, 0xBDB494,
        0x313131, 0x393941, 0x4A3939, 0x5A3939, 0x5A3939, 0x5A3939, 0x5A4141, 0x9C8B7B,
    };
    const auto create = [](bool bright) {
        // A clear border, for the smoothing to fade out over.
        constexpr int rows = static_cast<int>(std::size(art)) / cols;
        std::vector<rf::Color> pixels((rows + 2) * (cols + 2), rf::Color{0, 0, 0, 0});
        for (int i = 0; i < rows * cols; ++i) {
            const uint32_t rgb = art[i];
            rf::Color color{static_cast<rf::ubyte>(rgb >> 16), static_cast<rf::ubyte>(rgb >> 8),
                            static_cast<rf::ubyte>(rgb)};
            // The glass, not its frame.
            if (bright && color.red > color.green + 0x28) {
                color.red = static_cast<rf::ubyte>(std::min(255, color.red * 2));
                color.green = static_cast<rf::ubyte>(std::min(255, color.green * 3 / 2));
                color.blue = static_cast<rf::ubyte>(std::min(255, color.blue * 3 / 2));
            }
            pixels[(i / cols + 1) * (cols + 2) + i % cols + 1] = color;
        }
        return art_bitmap(pixels, cols + 2);
    };
    static const int dark_bm = create(false);
    static const int lit_bm = create(true);
    return lit ? lit_bm : dark_bm;
}

// A see-through button is stock's scaled to its height, so everything about it keeps stock's proportions. In art
// pixels: its height, and from its left end to its groove.
constexpr float clear_button_h = 28.0f;
constexpr float lamp_box_w = 19.0f;

float clear_button_line(int h)
{
    return static_cast<float>(h) / clear_button_h;
}

// `r` is the whole button.
void button_lamp(const UiRect& r, float line, bool lit)
{
    const auto x = static_cast<float>(r.x);
    const auto y = static_cast<float>(r.y);
    const float bottom = y + static_cast<float>(r.h);
    // To the middle of the groove's outer line, drawn over it.
    draw_art(lamp_box_bitmap(), std::array{0.5f, 3.0f, 4.0f}, std::array{0.5f, 4.0f, 5.0f, 8.5f},
             std::array{x, x + 2.5f * line, x + (lamp_box_w + 1.0f) * line},
             std::array{y, y + 3.5f * line, bottom - 3.5f * line, bottom});
    draw_art(lamp_bitmap(lit), std::array{0.5f, 9.5f}, std::array{0.5f, 21.5f},
             std::array{x + 2.0f * line, x + 11.0f * line}, std::array{y + 3.0f * line, bottom - 4.0f * line});
}

int glow_bar_bitmap()
{
    static const int bm = bm_create_procedural(256, 4, [](int x, int) {
        constexpr rf::Color tail{0x2A, 0x04, 0x03, 255};
        const float t = static_cast<float>(x) / 255.0f;
        if (t < 0.55f) {
            const float k = t / 0.55f;
            return argb(mix({0x6A, 0x14, 0x08, 255}, glow_mid, k), 0.95f + (0.7f - 0.95f) * k);
        }
        const float k = (t - 0.55f) / 0.45f;
        return argb(mix(glow_mid, tail, k), 0.7f * (1.0f - k));
    });
    return bm;
}

int red_glow_bitmap()
{
    constexpr int size = 64;
    static const int bm = bm_create_procedural(size, size, [](int x, int y) {
        const float dx = (static_cast<float>(x) + 0.5f) / size - 0.5f;
        const float dy = (static_cast<float>(y) + 0.5f) / size - 0.5f;
        const float d = std::min(1.0f, std::sqrt(dx * dx + dy * dy) / 0.62f);
        const rf::Color c = d < 0.6f ? mix(glow_hi, glow_mid, d / 0.6f) : mix(glow_mid, glow_lo, (d - 0.6f) / 0.4f);
        return argb(c, 1.0f);
    });
    return bm;
}

// Repeatable 0..1 noise from integer lattice coordinates.
float lattice_noise(int x, int y)
{
    uint32_t h = static_cast<uint32_t>(x) * 374761393u + static_cast<uint32_t>(y) * 668265263u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return static_cast<float>(h ^ (h >> 16)) / 4294967295.0f;
}

// Brushed steel after stock's panel plates: fine horizontal grain over broad diagonal sheens.
// Stretched over the panel's content area.
int brushed_steel_bitmap()
{
    constexpr int w = 1024;
    constexpr int h = 512;
    static const int bm = bm_create_procedural(w, h, [](int x, int y) {
        // Grain: every pixel row is its own streak, smooth along x and unrelated to its neighbours.
        const float gx = static_cast<float>(x) / 40.0f;
        const int gi = static_cast<int>(gx);
        float gf = gx - static_cast<float>(gi);
        gf = gf * gf * (3.0f - 2.0f * gf);
        const float streak = lattice_noise(gi, y) + (lattice_noise(gi + 1, y) - lattice_noise(gi, y)) * gf;
        const float grain = (lattice_noise(0, y + 7919) - 0.5f) * 0.035f + (streak - 0.5f) * 0.03f;
        // Sheens: a wide bright band from the upper left and a fainter one lower right, over a
        // ground that darkens toward the bottom.
        const float u = static_cast<float>(x) / w * 0.75f + static_cast<float>(y) / h * 0.55f;
        const auto band = [u](float centre, float width) {
            const float k = (u - centre) / width;
            return std::exp(-k * k);
        };
        const float level = 0.64f - 0.06f * static_cast<float>(y) / h + 0.13f * band(0.32f, 0.16f)
                          + 0.07f * band(0.98f, 0.12f) + grain;
        const auto channel = [](float v) {
            return static_cast<rf::ubyte>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f));
        };
        return argb(rf::Color{channel(level), channel(level), channel(level + 0.025f), 255}, 1.0f);
    });
    return bm;
}

// Brushed steel over a rect at the texture's own proportions: a long thin bar takes a slice of it
// rather than the whole texture squashed, which would lose the grain. `tint` darkens it. `cutouts`, which must not
// overlap, are left open.
void brushed_fill(int x, int y, int w, int h, rf::Color tint, std::span<const UiRect> cutouts = {})
{
    const int bm = brushed_steel_bitmap();
    if (bm == -1 || w <= 0 || h <= 0) {
        return;
    }
    int bw = 0;
    int bh = 0;
    rf::bm::get_dimensions(bm, &bw, &bh);
    int sw = bw;
    int sh = std::max(1, bw * h / w);
    if (sh > bh) {
        sh = bh;
        sw = std::max(1, bh * w / h);
    }
    rf::gr::set_color(tint);
    if (cutouts.empty()) {
        rf::gr::bitmap_scaled(bm, x, y, w, h, 0, 0, sw, sh, false, false, skin_bitmap_mode);
        return;
    }
    // Pieces around the cutouts, each showing its own part of the texture, so the grain runs on across them.
    const float u = static_cast<float>(sw) / static_cast<float>(w);
    const float v = static_cast<float>(sh) / static_cast<float>(h);
    const auto piece = [&](int left, int top, int right, int bottom) {
        if (left < right && top < bottom) {
            const auto px = static_cast<float>(left);
            const auto py = static_cast<float>(top);
            const auto pw = static_cast<float>(right - left);
            const auto ph = static_cast<float>(bottom - top);
            gr_bitmap_scaled_float(bm, px, py, pw, ph, static_cast<float>(left - x) * u,
                                   static_cast<float>(top - y) * v, pw * u, ph * v, false, false, skin_bitmap_mode);
        }
    };
    std::vector<UiRect> holes{cutouts.begin(), cutouts.end()};
    std::ranges::sort(holes, {}, &UiRect::x);
    std::vector<int> edges{y, y + h};
    for (const UiRect& hole : holes) {
        edges.push_back(std::clamp(hole.y, y, y + h));
        edges.push_back(std::clamp(hole.y + hole.h, y, y + h));
    }
    std::ranges::sort(edges);
    for (std::size_t i = 0; i + 1 < edges.size(); ++i) {
        const int top = edges[i];
        const int bottom = edges[i + 1];
        int left = x;
        for (const UiRect& hole : holes) {
            if (hole.y <= top && hole.y + hole.h >= bottom) {
                piece(left, top, std::min(hole.x, x + w), bottom);
                left = std::max(left, hole.x + hole.w);
            }
        }
        piece(left, top, x + w, bottom);
    }
}

void red_glow(const UiRect& d)
{
    if (flat_highlight) {
        fill(d.x, d.y, d.w, d.h, glow_hi);
        return;
    }
    stretch_bitmap(red_glow_bitmap(), d, rf::Color{255, 255, 255, 255}, false);
}

// Scale-taking forms, for the overlay lambdas that outlive the context reference.
void led(float scale, int cx, int cy, float w_ref, float h_ref, bool lit)
{
    const float w = std::max(2.0f, w_ref * scale);
    const float h = std::max(3.0f, h_ref * scale);
    const float x = static_cast<float>(cx) - w * 0.5f;
    const float y = static_cast<float>(cy) - h * 0.5f;
    if (lit) {
        ui_rounded_rect(x - w * 1.1f, y - h * 0.2f, w * 3.2f, h * 1.4f, w * 1.6f, rf::Color{0xFF, 0x30, 0x20, 40});
        ui_rounded_rect(x - w * 0.5f, y - h * 0.08f, w * 2.0f, h * 1.16f, w, rf::Color{0xFF, 0x30, 0x20, 64});
    }
    ui_rounded_rect(x, y, w, h, w * 0.5f, rf::Color{0x12, 0x03, 0x02, 255});
    const float inset = std::max(1.0f, scale);
    ui_rounded_rect(x + inset, y + inset, w - 2.0f * inset, h - 2.0f * inset, (w - 2.0f * inset) * 0.5f,
                    lit ? skin::lamp_red : rf::Color{0x3A, 0x0A, 0x08, 255});
    if (lit) {
        const float hw = w * 0.4f;
        ui_rounded_rect(static_cast<float>(cx) - hw * 0.5f, y + h * 0.18f, hw, h * 0.34f, hw * 0.5f,
                        rf::Color{0xFF, 0xD8, 0xD0, 200});
    }
}

void selection_bar(float scale, int x, int y, int w, int h, bool with_led = true)
{
    stretch_bitmap(glow_bar_bitmap(), UiRect{x, y, w, h}, rf::Color{255, 255, 255, 255}, false);
    if (with_led) {
        led(scale, x + scaled_px(scale, 12.0f), y + h / 2, 7.0f, std::min(26.0f, static_cast<float>(h) * 0.6f / scale),
            true);
    }
}

void slot(float scale, int x, int y, int w, int h)
{
    fill(x, y, w, h, skin::field);
    frame(x, y, w, h, scaled_px(scale, 1.0f), skin::field_edge);
}

rf::Color value_color(bool enabled, bool hot)
{
    if (!enabled) {
        return skin::txt_dim;
    }
    return hot ? skin::txt_hi : skin::txt;
}

rf::Color arrow_color(bool enabled, bool lit)
{
    if (!enabled) {
        return skin::txt_dim;
    }
    return lit ? skin::teal_led : skin::arrow;
}

void skin_steel_plate(const UiContext& ctx, int x, int y, int w, int h)
{
    if (w <= 0 || h <= 0) {
        return;
    }
    static constexpr rf::Color bands[5] = {skin::steel_hi, skin::steel_lit, skin::steel, skin::steel_low,
                                           skin::steel_mid};
    static constexpr float stops[6] = {0.0f, 0.16f, 0.42f, 0.68f, 0.86f, 1.0f};
    band_fill(x, y, w, h, bands, stops, 5);
    const int t = skin_px(ctx, 1.0f);
    frame(x, y, w, h, t, skin::steel_edge);
    bevel(x, y, w, h, t, skin::steel_hi, skin::steel_dark);
}

void skin_bevel_field(const UiContext& ctx, int x, int y, int w, int h)
{
    if (w <= 0 || h <= 0) {
        return;
    }
    const int t = skin_px(ctx, 2.0f);
    fill(x, y, w, h, skin::field);
    fill(x, y, w, t, skin::bevel_hi);
    fill(x, y, t, h, skin::bevel_hi);
    fill(x + t, y + h - t, w - t, t, skin::bevel_lo);
    fill(x + w - t, y + t, t, h - t, skin::bevel_lo);
}

struct CyclerParts
{
    UiRect left;
    UiRect right;
    UiRect well;
};

CyclerParts cycler_parts(const UiContext& ctx, const UiRect& r)
{
    const int aw = skin_px(ctx, skin::cycler_arrow);
    const int gap = skin_px(ctx, skin::cycler_gap);
    return CyclerParts{UiRect{r.x, r.y, aw, r.h}, UiRect{r.x + r.w - aw, r.y, aw, r.h},
                       UiRect{r.x + aw + gap, r.y, std::max(0, r.w - 2 * (aw + gap)), r.h}};
}

// An arrow centred in `d`, on steel, so it is dark; a lit one turns teal inside a dark outline, as stock's do.
void draw_steel_arrow(const UiContext& ctx, SkinArrow arrow, const UiRect& d, int size, bool lit)
{
    const int edge = std::max(1, skin_px(ctx, 2.0f));
    const int x = d.x + (d.w - size) / 2;
    const int y = d.y + (d.h - size) / 2;
    skin_arrow(arrow, x - edge, y - edge, size + 2 * edge, skin::ink_status);
    if (lit) {
        skin_arrow(arrow, x, y, size, skin::teal_led);
    }
}

void draw_cycler_arrows(const UiContext& ctx, const UiRect& dl, const UiRect& dr, bool enabled, bool left_lit,
                        bool right_lit)
{
    const int size = std::min(dl.h, skin_px(ctx, 30.0f));
    const auto draw = [&](SkinArrow arrow, const UiRect& d, bool lit) {
        if (!enabled) {
            skin_arrow(arrow, d.x + (d.w - size) / 2, d.y + (d.h - size) / 2, size, skin::ink_dim);
            return;
        }
        draw_steel_arrow(ctx, arrow, d, size, lit);
    };
    draw(SkinArrow::Left, dl, left_lit);
    draw(SkinArrow::Right, dr, right_lit);
}

// A closed dropdown: the value on the left of a well, a down arrow in the cap on its right.
void draw_select_box(const UiContext& ctx, const UiRect& d, std::string_view text, int font, bool enabled,
                     bool active, bool hot)
{
    const int cap_w = skin_px(ctx, skin::dropdown_cap);
    skin_slot(ctx, d.x, d.y, d.w, d.h);
    const int size = std::min(d.h, skin_px(ctx, 26.0f));
    skin_arrow(SkinArrow::Down, d.x + d.w - cap_w + (cap_w - size) / 2, d.y + (d.h - size) / 2, size,
               arrow_color(enabled, active));
    const int tp = skin_px(ctx, 12.0f);
    rf::gr::set_color(value_color(enabled, hot || active));
    const SkinText fitted = skin_fit_text(ctx, text, font, std::max(0, d.w - cap_w - 2 * tp));
    rf::gr::string(d.x + tp, d.y + (d.h - font_h(fitted.font)) / 2, fitted.text.c_str(), fitted.font);
}

// skin_fit_text's floor. menu_font already clamps to 8 px; below that the atlas is unreadable anyway.
constexpr float fit_min_ratio = 0.70f;

int fit_min_px(const UiContext& ctx)
{
    return std::max(8, static_cast<int>(std::lround(12.0f * ctx.scale())));
}

// The largest size of TTF `font` at which `fits` holds, stepping down no lower than the larger of `min_px` and
// `min_ratio` of its size; if none fits, the smallest tried. A bitmap font is returned as is.
int shrink_font(int font, float min_ratio, int min_px, const std::function<bool(int)>& fits)
{
    bool bold = false;
    int px = 0;
    if (fits(font) || !ui_ttf_font_info(font, bold, px)) {
        return font;
    }
    int fitted = font;
    const int floor_px = std::max(min_px, static_cast<int>(std::lround(px * min_ratio)));
    for (int size = px - 1; size >= floor_px; --size) {
        const int candidate = ui_ttf_font(bold, size);
        if (candidate < 0) {
            break;
        }
        fitted = candidate;
        if (fits(candidate)) {
            break;
        }
    }
    return fitted;
}

// `text` as draw_two_line_label lays it out at `font`: one line when it fits `max_w`, else two broken at the space
// that leaves the wider line narrowest. A line break in `text` always breaks it there.
std::vector<std::string_view> two_line_parts(std::string_view text, int font, int max_w)
{
    std::size_t split = text.find('\n');
    if (split == std::string_view::npos && rf::gr::get_string_size(text, font).first > max_w) {
        int best = std::numeric_limits<int>::max();
        for (std::size_t i = text.find(' '); i != std::string_view::npos; i = text.find(' ', i + 1)) {
            const int wider = std::max(rf::gr::get_string_size(text.substr(0, i), font).first,
                                       rf::gr::get_string_size(text.substr(i + 1), font).first);
            if (wider < best) {
                best = wider;
                split = i;
            }
        }
    }
    if (split == std::string_view::npos) {
        return {text};
    }
    return {text.substr(0, split), text.substr(split + 1)};
}

// The smallest size draw_two_line_label takes `font` down to.
int two_line_min_font(int font)
{
    return shrink_font(font, 0.0f, 8, [](int) { return false; });
}

// A picker tile's caption inset, both sides; a few pixels at least, so a caption that fills it clears the border.
int picker_caption_pad(const UiContext& ctx)
{
    return std::max(6, skin_px(ctx, 8.0f));
}

// `text` centered on `cx` and in the band `y`..`y + h`, laid out by two_line_parts. Both lines share the largest size
// they fit at, down to two_line_min_font rather than skin_fit_text's floor, since a cut name is no use; a line that
// still doesn't fit is cut.
void draw_two_line_label(std::string_view text, int font, int max_w, int cx, int y, int h)
{
    const std::vector<std::string_view> parts = two_line_parts(text, font, max_w);
    const int fitted = max_w <= 0 ? font : shrink_font(font, 0.0f, 8, [&](int f) {
        return std::ranges::all_of(parts, [&](std::string_view part) {
            return rf::gr::get_string_size(part, f).first <= max_w;
        });
    });
    const int line_h = font_h(fitted);
    int ly = y + (h - static_cast<int>(parts.size()) * line_h) / 2;
    for (const std::string_view part : parts) {
        const std::string line = ui_fit_end(part, max_w, fitted);
        rf::gr::string_aligned(rf::gr::ALIGN_CENTER, cx, ly, line.c_str(), fitted);
        ly += line_h;
    }
}

constexpr int ramp_texels = 256;

uint32_t ramp_alpha(int i)
{
    return static_cast<uint32_t>(i * 255 / (ramp_texels - 1));
}

int white_fade_right_bitmap()
{
    static const int bm = bm_create_procedural(ramp_texels, 4, [](int x, int) {
        return ((255u - ramp_alpha(x)) << 24) | 0x00FFFFFFu;
    });
    return bm;
}

int white_fade_down_bitmap()
{
    static const int bm = bm_create_procedural(4, ramp_texels, [](int, int y) {
        return (ramp_alpha(y) << 24) | 0x00FFFFFFu;
    });
    return bm;
}

int hue_bitmap()
{
    static const int bm = bm_create_procedural(4, ramp_texels, [](int, int y) {
        const float h = static_cast<float>(y) / static_cast<float>(ramp_texels - 1);
        return 0xFF000000u | (skin_hsva_to_rgba(SkinHsva{h, 1.0f, 1.0f, 1.0f}) >> 8);
    });
    return bm;
}

// Grey checks behind anything translucent, so the alpha of a colour reads.
void checker(const UiContext& ctx, const UiRect& d)
{
    const int cell = skin_px(ctx, 8.0f);
    fill(d.x, d.y, d.w, d.h, rf::Color{0x9A, 0x9A, 0x9A, 255});
    for (int row = 0; row * cell < d.h; ++row) {
        for (int col = row & 1; col * cell < d.w; col += 2) {
            fill(d.x + col * cell, d.y + row * cell, std::min(cell, d.w - col * cell),
                 std::min(cell, d.h - row * cell), rf::Color{0x5C, 0x5C, 0x5C, 255});
        }
    }
}

void picker_well(const UiContext& ctx, const UiRect& d)
{
    frame(d.x - skin_px(ctx, 2.0f), d.y - skin_px(ctx, 2.0f), d.w + 2 * skin_px(ctx, 2.0f),
          d.h + 2 * skin_px(ctx, 2.0f), skin_px(ctx, 2.0f), rf::Color{0, 0, 0, 255});
}

// Horizontal bar across a strip at `t` (0 = top).
void strip_marker(const UiContext& ctx, const UiRect& d, float t)
{
    const int over = skin_px(ctx, 4.0f);
    const int h = skin_px(ctx, 8.0f);
    const int y = d.y + static_cast<int>(t * static_cast<float>(d.h - 1)) - h / 2;
    frame(d.x - over, y, d.w + 2 * over, h, skin_px(ctx, 1.0f), rf::Color{0, 0, 0, 255});
    frame(d.x - over + skin_px(ctx, 1.0f), y + skin_px(ctx, 1.0f), d.w + 2 * over - 2 * skin_px(ctx, 1.0f),
          h - 2 * skin_px(ctx, 1.0f), skin_px(ctx, 2.0f), skin::txt_hi);
}

// A press inside captures the area; the cursor then drives it, clamped to the area, until the
// button is released. `tx` / `ty` run 0..1 across / down.
bool picker_drag(UiContext& ctx, const UiRect& r, UiId id, float& tx, float& ty)
{
    if (ui_hover(ctx, r, id) && ctx.click) {
        ctx.capture(id);
        ui_play_click();
    }
    if (ctx.captured_id() != id) {
        return false;
    }
    if (!ctx.lmb_down) {
        ctx.release_capture();
        return false;
    }
    tx = std::clamp(static_cast<float>(ctx.mx - r.x) / static_cast<float>(std::max(1, r.w - 1)), 0.0f, 1.0f);
    ty = std::clamp(static_cast<float>(ctx.my - r.y) / static_cast<float>(std::max(1, r.h - 1)), 0.0f, 1.0f);
    return true;
}

// Left / Right on a focused picker area.
bool picker_adjust(UiContext& ctx, UiId id, float& value, float step)
{
    const int adjust = ctx.consume_adjust(id);
    if (adjust == 0) {
        return false;
    }
    value = std::clamp(value + step * static_cast<float>(adjust), 0.0f, 1.0f);
    return true;
}

constexpr float picker_key_step = 0.02f;

// A header control's label, which is part of the control and lit with it. True when hovered.
bool header_label(const UiContext& ctx, const UiRect& label, const char* text, int font, bool enabled, UiId id,
                  rf::Color lit, rf::Color idle)
{
    const bool hovered = enabled && ui_hover(ctx, label);
    if (ctx.draw) {
        const bool hot = hovered || focus_shown(ctx, id);
        rf::gr::set_color(!enabled ? skin::txt_dim : hot ? lit : idle);
        rf::gr::string(label.x, label.y + (label.h - font_h(font)) / 2, text, font);
    }
    return hovered;
}

// The search box's edges, icons and gaps around its text.
int search_box_chrome(const UiContext& ctx)
{
    return 2 * skin_px(ctx, 12.0f) + 2 * skin_px(ctx, 20.0f) + skin_px(ctx, 20.0f);
}

} // namespace

void skin_icon(const char* name, int x, int y, int size, rf::Color tint)
{
    if (size <= 0) {
        return;
    }
    const int bmh = svg_bitmap(name, size, size);
    if (bmh == -1) {
        return;
    }
    rf::gr::set_color(tint);
    rf::gr::bitmap(bmh, x, y, skin_bitmap_mode);
}

void skin_arrow(SkinArrow arrow, int x, int y, int size, rf::Color tint)
{
    // af_arrows is a strip of square cells in SkinArrow order, rasterized so one cell is `size`.
    constexpr int cells = 6;
    if (size <= 0) {
        return;
    }
    const int bmh = svg_bitmap("af_arrows", cells * size, size);
    if (bmh == -1) {
        return;
    }
    rf::gr::set_color(tint);
    rf::gr::bitmap_scaled(bmh, x, y, size, size, static_cast<int>(arrow) * size, 0, size, size, false, false,
                          skin_bitmap_mode);
}

int skin_px(const UiContext& ctx, float reference_px)
{
    if (reference_px <= 0.0f) {
        return 0;
    }
    return scaled_px(ctx.scale(), reference_px);
}

SkinText skin_fit_text(const UiContext& ctx, std::string_view text, int font, int max_w)
{
    if (text.empty() || max_w <= 0 || rf::gr::get_string_size(text, font).first <= max_w) {
        return SkinText{std::string{text}, font};
    }
    const int fitted =
        skin_fit_font_to(ctx, font, [&](int f) { return rf::gr::get_string_size(text, f).first <= max_w; });
    // ui_fit_end passes through text the fitted size already holds.
    return SkinText{ui_fit_end(text, max_w, fitted), fitted};
}

int skin_fit_font_to(const UiContext& ctx, int font, const std::function<bool(int)>& fits)
{
    return shrink_font(font, fit_min_ratio, fit_min_px(ctx), fits);
}

int skin_fit_min_width(const UiContext& ctx, std::string_view text, int font)
{
    return rf::gr::get_string_size(text, skin_fit_font_to(ctx, font, [](int) { return false; })).first;
}

int skin_text_box_px(const UiContext& ctx, float ref_w, int font)
{
    const int w = skin_px(ctx, ref_w);
    bool bold = false;
    int px = 0;
    if (!ui_ttf_font_info(font, bold, px)) {
        return w;
    }
    const float shrunk_px = static_cast<float>(px) * fit_min_ratio;
    const float floor_px = static_cast<float>(std::max(fit_min_px(ctx), static_cast<int>(std::lround(shrunk_px))));
    return static_cast<int>(static_cast<float>(w) * std::max(1.0f, floor_px / shrunk_px));
}

int skin_button_width(const UiContext& ctx, const char* text, int font, float min_ref_w)
{
    const int needed = rf::gr::get_string_size(text ? text : "", font).first + 2 * skin_px(ctx, 14.0f);
    return std::max(skin_px(ctx, min_ref_w), needed);
}

int skin_cycler_width(const UiContext& ctx, int value_w)
{
    // As skin_cycler lays it out: an arrow and a gap at each end, the value inset in the plate.
    return 2 * (skin_px(ctx, skin::cycler_arrow) + skin_px(ctx, skin::cycler_gap)) + skin_px(ctx, 20.0f) + value_w;
}

int skin_inline_icon_px(const UiContext& ctx)
{
    // Below 9 px the icon sheets stop reading as their shapes.
    return std::max(9, skin_px(ctx, skin::icon_size));
}

void skin_draw_text(int x, int y, const std::string& text, int font, rf::Color color)
{
    rf::gr::set_color(color);
    rf::gr::string(x, y, text.c_str(), font);
}

UiStyle settings_menu_style()
{
    UiStyle s;
    s.body_text = skin::txt;

    s.toast_bg = skin::popup;
    s.toast_border = skin::border;
    s.toast_text = skin::txt_hi;

    // The scroll region keeps the wheel, the clip window and the drag; skin_scrollbar paints the
    // gutter, so the kit's own bar is made invisible rather than removed.
    s.scrollbar = rf::Color{0, 0, 0, 0};
    s.scrollbar_hover = rf::Color{0, 0, 0, 0};
    s.scrollbar_track = rf::Color{0, 0, 0, 0};
    s.scrollbar_w = skin::scrollbar_w;
    s.scrollbar_w_min = 4;
    s.scrollbar_cap = skin::scrollbar_w;
    return s;
}

// ---------------------------------------------------------------------------
// Surfaces
// ---------------------------------------------------------------------------

void skin_brushed_plate(const UiContext& ctx, int x, int y, int w, int h, bool shaded,
                        std::span<const UiRect> cutouts)
{
    if (w <= 0 || h <= 0) {
        return;
    }
    brushed_fill(x, y, w, h, shaded ? rf::Color{0xB8, 0xB8, 0xBE, 255} : rf::Color{255, 255, 255, 255}, cutouts);
    const int t = skin_px(ctx, 1.0f);
    frame(x, y, w, h, t, skin::steel_edge);
    bevel(x, y, w, h, t, shaded ? skin::steel_lit : skin::steel_hi, skin::steel_dark);
}

void skin_steel_field(const UiContext& ctx, int x, int y, int w, int h, std::span<const UiRect> cutouts)
{
    if (w <= 0 || h <= 0) {
        return;
    }
    brushed_fill(x, y, w, h, rf::Color{255, 255, 255, 255}, cutouts);
    // Recessed: dark top and left edges, bright bottom and right.
    const int t = std::max(1, skin_px(ctx, 1.0f));
    fill(x, y, w, t, skin::steel_dark);
    fill(x, y, t, h, skin::steel_dark);
    fill(x, y + h - t, w, t, skin::steel_hi);
    fill(x + w - t, y, t, h, skin::steel_hi);
}

void skin_ridge(const UiContext& ctx, int x, int y, int w)
{
    const int t = std::max(1, skin_px(ctx, 1.0f));
    fill(x, y, w, t, skin::steel_mid);
    fill(x, y + t, w, t, skin::steel_hi);
}

void skin_screw(const UiContext& ctx, int cx, int cy, float size_ref)
{
    const float d = size_ref * ctx.scale();
    const float r = d * 0.5f;
    const float x = static_cast<float>(cx) - r;
    const float y = static_cast<float>(cy) - r;
    const float width = std::max(1.0f, 1.5f * ctx.scale());
    ui_rounded_rect(x, y, d, d, r, skin::steel_lit);
    ui_rounded_rect_border(x, y, d, d, r, width, skin::steel_dark);
    const float arm = r * 0.55f;
    ui_aa_line(static_cast<float>(cx) - arm, static_cast<float>(cy), static_cast<float>(cx) + arm,
               static_cast<float>(cy), width, skin::steel_dark);
    ui_aa_line(static_cast<float>(cx), static_cast<float>(cy) - arm, static_cast<float>(cx),
               static_cast<float>(cy) + arm, width, skin::steel_dark);
}

void skin_slot(const UiContext& ctx, int x, int y, int w, int h)
{
    slot(ctx.scale(), x, y, w, h);
}

void skin_clear_slot(const UiContext& ctx, const UiRect& r)
{
    fill(r.x, r.y, r.w, r.h, skin::field_clear);
    frame(r.x, r.y, r.w, r.h, skin_px(ctx, 1.0f), skin::field_edge);
}

void skin_led(const UiContext& ctx, int cx, int cy, float w_ref, float h_ref, bool lit)
{
    led(ctx.scale(), cx, cy, w_ref, h_ref, lit);
}

void skin_selection_bar(const UiContext& ctx, int x, int y, int w, int h, bool with_led)
{
    selection_bar(ctx.scale(), x, y, w, h, with_led);
}

void skin_focus_ring(const UiContext& ctx, int x, int y, int w, int h)
{
    const int out = skin_px(ctx, 3.0f);
    ui_rounded_rect_border(static_cast<float>(x - out), static_cast<float>(y - out), static_cast<float>(w + 2 * out),
                           static_cast<float>(h + 2 * out), 2.0f * ctx.scale(),
                           static_cast<float>(skin_px(ctx, 2.0f)), focus_ring_color);
}

void skin_sized_chrome(const char* name, const UiRect& r)
{
    if (r.w <= 0 || r.h <= 0) {
        return;
    }
    const int bmh = svg_bitmap(name, r.w, r.h);
    if (bmh == -1) {
        return;
    }
    rf::gr::set_color(255, 255, 255, 255);
    rf::gr::bitmap(bmh, r.x, r.y, skin_bitmap_mode);
}

void skin_popup(const UiContext& ctx, const UiRect& dialog, const UiRect& band, const char* title, int font)
{
    fill(dialog.x, dialog.y, dialog.w, dialog.h, skin::popup);
    frame(dialog.x, dialog.y, dialog.w, dialog.h, skin_px(ctx, 1.0f), skin::border);
    fill(band.x, band.y, band.w, band.h, skin::field);
    fill(band.x, band.y + band.h - skin_px(ctx, 1.0f), band.w, skin_px(ctx, 1.0f), skin::border_dim);
    skin_led(ctx, band.x + skin_px(ctx, 18.0f), band.y + band.h / 2, 7.0f, 24.0f, true);
    rf::gr::set_color(skin::txt_hi);
    rf::gr::string(band.x + skin_px(ctx, 36.0f), band.y + (band.h - font_h(font)) / 2, title ? title : "", font);
}

// ---------------------------------------------------------------------------
// Widgets
// ---------------------------------------------------------------------------

int skin_clear_button_lamp_w(int h)
{
    return static_cast<int>(std::lround(lamp_box_w * clear_button_line(h)));
}

UiRect skin_clear_button_hole(const UiRect& r)
{
    const int lamp_w = skin_clear_button_lamp_w(r.h);
    return groove_hole(UiRect{r.x + lamp_w, r.y, r.w - lamp_w, r.h}, clear_button_line(r.h));
}

bool skin_button(UiContext& ctx, const UiRect& r, const char* text, int font, SkinButton kind,
                 bool enabled, UiId id, bool lit)
{
    const bool hovered = enabled && ui_hover(ctx, r, id);
    if (hovered) {
        ctx.note_hovered(id);
    }
    if (enabled) {
        ctx.register_focusable(id, UiFocusKind::Activate);
    }

    if (ctx.draw) {
        const UiRect d = ui_draw_rect(ctx, r);
        const bool glow = enabled && (lit || hovered || focus_shown(ctx, id));
        const bool clear = kind == SkinButton::Clear;
        const int clear_lamp_w = clear ? skin_clear_button_lamp_w(d.h) : 0;
        const UiRect face = clear ? skin_clear_button_hole(d) : d;
        if (glow) {
            red_glow(face);
        }
        else {
            fill(face.x, face.y, face.w, face.h, clear ? skin::field_clear : skin::field);
        }
        if (clear) {
            const float line = clear_button_line(d.h);
            button_lamp(d, line, glow);
            button_groove(UiRect{d.x + clear_lamp_w, d.y, d.w - clear_lamp_w, d.h}, line);
        }
        else {
            frame(d.x, d.y, d.w, d.h, skin_px(ctx, 1.0f), skin::field_edge);
        }
        const int pad = skin_px(ctx, 12.0f);
        int text_x = face.x + face.w / 2;
        int text_w = d.w - clear_lamp_w - 2 * pad;
        if (kind == SkinButton::Danger) {
            const int lamp_w = skin_px(ctx, 30.0f);
            skin_led(ctx, d.x + skin_px(ctx, 18.0f), d.y + d.h / 2, 7.0f, std::min(24.0f, d.h * 0.6f / ctx.scale()),
                     enabled);
            text_x = d.x + lamp_w + (d.w - lamp_w) / 2;
            text_w = d.w - lamp_w - 2 * pad;
        }
        rf::gr::set_color(!enabled ? skin::txt_dim : (glow ? skin::txt_hi : skin::txt));
        const SkinText label = skin_fit_text(ctx, text ? text : "", font, text_w);
        rf::gr::string_aligned(rf::gr::ALIGN_CENTER, text_x,
                               d.y + (d.h - font_h(label.font)) / 2, label.text.c_str(), label.font);
        return false;
    }

    if (enabled && ctx.consume_activation(id)) {
        return true;
    }
    return hovered && ctx.click;
}

int skin_menu_button_label_w(const UiContext& ctx, int w)
{
    // The face left of the end cap, less a pad each side.
    return std::max(0, w - skin_px(ctx, skin::menu_cap_w) - 2 * skin_px(ctx, 12.0f));
}

bool skin_menu_button(UiContext& ctx, const UiRect& r, int hidden_w, const char* label, int font, bool selected,
                      bool arrow, bool tall, UiId id, bool enabled)
{
    // The part under the bar still takes clicks, as stock's buttons do.
    const bool hovered = enabled && ui_hover(ctx, UiRect{r.x - hidden_w, r.y, r.w + hidden_w, r.h}, id);
    if (hovered) {
        ctx.note_hovered(id);
    }
    if (enabled) {
        ctx.register_focusable(id, UiFocusKind::Activate);
    }

    if (ctx.draw) {
        const bool focused = enabled && focus_shown(ctx, id);
        const bool lit = selected || hovered || focused;
        const UiRect d = ui_draw_rect(ctx, r);
        const int cap_w = skin_px(ctx, skin::menu_cap_w);
        const int cap_x = d.x + d.w - cap_w;
        const int x0 = d.x - hidden_w;
        const int face_x = d.x;
        // The rails run on under the cap body, as on stock button.tga.
        const int rail_h = std::max(2, d.h * 12 / 100);
        const UiRect face{face_x, d.y + rail_h, cap_x - face_x, d.h - 2 * rail_h};
        if (lit) {
            red_glow(face);
        }
        else {
            fill(face.x, face.y, face.w, face.h, rf::Color{0x12, 0x07, 0x03, 158});
        }
        // The plate shows between the bar and the face.
        const int plate_w = skin_px(ctx, skin::menu_plate_w);
        skin_sized_chrome(tall ? "af_menu_plate_tall" : "af_menu_plate",
                          UiRect{face_x - plate_w, face.y, plate_w, face.h});
        const int rail_w = cap_x + skin_px(ctx, skin::menu_cap_body_w) - x0;
        skin_steel_plate(ctx, x0, d.y, rail_w, rail_h);
        skin_steel_plate(ctx, x0, d.y + d.h - rail_h, rail_w, rail_h);
        // Each sheet stacks four caps 8 apart: arrow, arrow lit, plain, plain lit. af_menu_cap's are 72x78,
        // af_menu_cap_tall's 72x143.
        const int state = (arrow ? 0 : 2) + (lit ? 1 : 0);
        const float cap_h = tall ? skin::menu_button_tall_h : skin::menu_button_h;
        const float gap = 8.0f * skin::menu_cap_scale;
        // Tall slots and their cap round apart; centered, the cap's brackets meet the connector at the slot's middle.
        const int cap_y = d.y + (d.h - skin_px(ctx, cap_h)) / 2;
        skin_sheet_blit(ctx, tall ? "af_menu_cap_tall" : "af_menu_cap", skin::menu_cap_w, 4.0f * cap_h + 3.0f * gap,
                        cap_x, cap_y, 0.0f, (cap_h + gap) * static_cast<float>(state), skin::menu_cap_w, cap_h);
        // The selected button is already lit, so keyboard focus on it needs its own mark.
        if (focused && selected) {
            skin_focus_ring(ctx, face_x, d.y, d.x + d.w - face_x, d.h);
        }

        rf::gr::set_color(!enabled ? skin::txt_dim : lit ? skin::txt_hi : skin::txt);
        draw_two_line_label(label ? label : "", font, skin_menu_button_label_w(ctx, d.w), (face_x + cap_x) / 2, d.y,
                            d.h);
        return false;
    }

    if (enabled && ctx.consume_activation(id)) {
        return true;
    }
    return hovered && ctx.click;
}

bool skin_icon_button(UiContext& ctx, const UiRect& r, const char* icon, rf::Color tint,
                      rf::Color tint_hover, UiId id)
{
    const bool hovered = ui_hover(ctx, r, id);
    if (hovered) {
        ctx.note_hovered(id);
    }
    ctx.register_focusable(id, UiFocusKind::Activate);

    if (ctx.draw) {
        const UiRect d = ui_draw_rect(ctx, r);
        const int size = std::min(d.w, d.h);
        skin_icon(icon, d.x + (d.w - size) / 2, d.y + (d.h - size) / 2, size,
                  hovered || focus_shown(ctx, id) ? tint_hover : tint);
        draw_focus_if_focused(ctx, d, id);
        return false;
    }

    if (ctx.consume_activation(id)) {
        return true;
    }
    return hovered && ctx.click;
}

SkinCyclerRects skin_header_cycler_rects(const UiContext& ctx, const UiRect& line, const char* text, float value_w,
                                         int font, bool centred, std::initializer_list<const char*> values)
{
    const int text_w = rf::gr::get_string_size(text, font).first;
    int toggle_w = skin_px(ctx, 2.0f * (skin::cycler_arrow + skin::cycler_gap) + value_w);
    for (const char* value : values) {
        toggle_w = std::max(toggle_w, skin_cycler_width(ctx, skin_fit_min_width(ctx, value, font)));
    }
    const int toggle_h = skin_px(ctx, skin::widget_h);
    const int gap = skin_px(ctx, 14.0f);
    const int right = centred ? line.x + (line.w + text_w + gap + toggle_w) / 2 : line.x + line.w;
    const UiRect toggle{right - toggle_w, line.y + (line.h - toggle_h) / 2, toggle_w, toggle_h};
    return {UiRect{toggle.x - gap - text_w, line.y, text_w + gap, line.h}, toggle};
}

int skin_labeled_cycler(UiContext& ctx, const UiRect& label, const UiRect& toggle, const char* text, const char* value,
                        int font, bool enabled, UiId id, rf::Color lit, rf::Color idle)
{
    const bool label_hovered = header_label(ctx, label, text, font, enabled, id, lit, idle);
    int step = skin_cycler(ctx, toggle, value, font, enabled, id, label_hovered);
    if (!ctx.draw && step == 0 && ctx.click && label_hovered) {
        step = 1;
    }
    return step;
}

UiRect skin_clear_cycler_hole(const UiContext& ctx, const UiRect& r)
{
    const auto [left, right, plate] = cycler_parts(ctx, r);
    return groove_hole(plate, groove_line(ctx));
}

int skin_cycler(UiContext& ctx, const UiRect& r, const char* value, int font, bool enabled, UiId id, bool hot,
                bool clear)
{
    const auto [left, right, plate] = cycler_parts(ctx, r);

    const bool hl = enabled && ui_hover(ctx, left, id);
    const bool hr = enabled && ui_hover(ctx, right, id);
    const bool hm = enabled && ui_hover(ctx, plate, id);
    if (hl || hr || hm) {
        ctx.note_hovered(id);
    }
    if (enabled) {
        ctx.register_focusable(id, UiFocusKind::Adjustable);
    }

    if (ctx.draw) {
        const UiRect dl = ui_draw_rect(ctx, left);
        const UiRect dr = ui_draw_rect(ctx, right);
        const UiRect dp = ui_draw_rect(ctx, plate);
        const bool active = focus_shown(ctx, id);
        draw_cycler_arrows(ctx, dl, dr, enabled, hl || active, hr || hm || active);
        const UiRect face = clear ? groove_hole(dp, groove_line(ctx)) : dp;
        if (clear) {
            fill(face.x, face.y, face.w, face.h, skin::field_clear);
            button_groove(dp, groove_line(ctx));
        }
        else {
            skin_slot(ctx, dp.x, dp.y, dp.w, dp.h);
        }
        rf::gr::set_color(value_color(enabled, hot || hl || hr || hm || active));
        const SkinText fitted =
            skin_fit_text(ctx, value ? value : "", font, dp.w - skin_px(ctx, 20.0f));
        int text_y = dp.y + (dp.h - font_h(fitted.font)) / 2;
        int cap_top = 0;
        int cap_h = 0;
        int tail_top = 0;
        int tail_h = 0;
        // The opening is tight, so there the letters are centred, from a capital's top to a tail's end, not their line.
        if (clear && gr_font_glyph_rows(fitted.font, 'A', cap_top, cap_h)
            && gr_font_glyph_rows(fitted.font, 'y', tail_top, tail_h)) {
            text_y = face.y + (face.h - (tail_top + tail_h - cap_top)) / 2 - cap_top;
        }
        rf::gr::string_aligned(rf::gr::ALIGN_CENTER, dp.x + dp.w / 2, text_y, fitted.text.c_str(), fitted.font);
        return 0;
    }

    if (!enabled) {
        return 0;
    }
    if (const int adjust = ctx.consume_adjust(id); adjust != 0) {
        return adjust;
    }
    if (ctx.consume_activation(id)) {
        return 1;
    }
    if (ctx.rclick && (hl || hr || hm)) {
        return -1;
    }
    if (!ctx.click) {
        return 0;
    }
    if (hl) {
        return -1;
    }
    return (hr || hm) ? 1 : 0;
}

bool skin_switch(UiContext& ctx, const UiRect& r, bool on, int font, bool enabled, UiId id, bool hot)
{
    const bool hovered = enabled && ui_hover(ctx, r, id);
    if (hovered) {
        ctx.note_hovered(id);
    }
    if (enabled) {
        ctx.register_focusable(id, UiFocusKind::Adjustable);
    }

    if (!ctx.draw) {
        if (!enabled) {
            return false;
        }
        if (const int adjust = ctx.consume_adjust(id); adjust != 0) {
            return (adjust > 0) != on;
        }
        return ctx.consume_activation(id) || ((ctx.click || ctx.rclick) && hovered);
    }

    // The plate's position, 0 (off) to 1 (on), stored as 1 + pos so an id not yet seen (0) starts at its state.
    float& stored = ctx.scroll_offset(sub_id(id, switch_slide_salt));
    const float target = on ? 1.0f : 0.0f;
    float pos = stored >= 1.0f ? stored - 1.0f : target;
    const float step = ui_animation_step(switch_slide_seconds);
    pos = pos < target ? std::min(target, pos + step) : std::max(target, pos - step);
    stored = 1.0f + pos;

    const UiRect d = ui_draw_rect(ctx, r);
    const bool focused = enabled && focus_shown(ctx, id);
    const int edge = std::max(1, skin_px(ctx, 1.0f));
    skin_slot(ctx, d.x, d.y, d.w, d.h);
    const UiRect well{d.x + edge, d.y + edge, d.w - 2 * edge, d.h - 2 * edge};
    const UiRect left{well.x, well.y, well.w / 2, well.h};
    const UiRect right{well.x + well.w / 2, well.y, well.w - well.w / 2, well.h};
    const auto centered = [&](const UiRect& box, const char* text, rf::Color color) {
        rf::gr::set_color(color);
        rf::gr::string_aligned(rf::gr::ALIGN_CENTER, box.x + box.w / 2, box.y + (box.h - font_h(font)) / 2, text,
                               font);
    };
    // Both states sit under a plate covering half the well, so its slide uncovers one as it hides the other.
    red_glow(right);
    centered(left, "OFF", value_color(enabled, hot || hovered || focused));
    centered(right, "ON", enabled ? skin::txt_hi : skin::txt_dim);
    const int plate_w = well.w / 2;
    const int plate_x = well.x + static_cast<int>((1.0f - pos) * static_cast<float>(well.w - plate_w) + 0.5f);
    // The darker steel, so the plate stands off the panel around it.
    skin_brushed_plate(ctx, plate_x, well.y, plate_w, well.h, true);
    const int groove_h = well.h / 2;
    const int groove_y = well.y + (well.h - groove_h) / 2;
    const int pitch = skin_px(ctx, 5.0f);
    for (int i = -1; i <= 1; ++i) {
        const int gx = plate_x + plate_w / 2 + i * pitch;
        fill(gx - edge, groove_y, edge, groove_h, skin::steel_dark);
        fill(gx, groove_y, edge, groove_h, skin::steel_hi);
    }

    if (!enabled) {
        fill(d.x, d.y, d.w, d.h, rf::Color{0, 0, 0, 140});
    }
    if (hovered || focused) {
        frame(d.x, d.y, d.w, d.h, skin_px(ctx, 2.0f), skin::txt_hi);
    }
    return false;
}

bool skin_labeled_switch(UiContext& ctx, const UiRect& label, const UiRect& toggle, const char* text, bool on, int font,
                         UiId id, rf::Color lit, rf::Color idle)
{
    const bool label_hovered = header_label(ctx, label, text, font, true, id, lit, idle);
    const bool flip = skin_switch(ctx, toggle, on, font, true, id, label_hovered);
    return flip || (!ctx.draw && ctx.click && label_hovered);
}

bool skin_lamp_toggle(UiContext& ctx, const UiRect& r, const char* label, bool on, int font, UiId id, bool boxed)
{
    const bool hovered = ui_hover(ctx, r, id);
    if (hovered) {
        ctx.note_hovered(id);
    }
    ctx.register_focusable(id, UiFocusKind::Activate);
    if (ctx.draw) {
        const UiRect d = ui_draw_rect(ctx, r);
        const bool focused = focus_shown(ctx, id);
        const bool hot = hovered || focused;
        if (boxed) {
            // Like the select boxes', so it reads as a control rather than a heading's lamp.
            skin_slot(ctx, d.x, d.y, d.w, d.h);
        }
        skin_led(ctx, d.x + skin_px(ctx, 12.0f), d.y + d.h / 2, 7.0f, 16.0f, on);
        const int text_x = d.x + skin_px(ctx, 24.0f);
        skin_draw_text(text_x, d.y + (d.h - font_h(font)) / 2,
                       ui_fit_end(label, d.x + d.w - skin_px(ctx, 12.0f) - text_x, font), font,
                       boxed || hot ? value_color(true, hot) : on ? skin::ink_title : skin::ink_status);
        if (focused) {
            skin_focus_ring(ctx, d.x, d.y, d.w, d.h);
        }
        return false;
    }
    if (ctx.consume_activation(id) || (hovered && ctx.click)) {
        ui_play_toggle(!on);
        return true;
    }
    return false;
}

int skin_lamp_toggle_width(const UiContext& ctx, const char* label, int font)
{
    return skin_px(ctx, 24.0f) + rf::gr::get_string_size(label, font).first + skin_px(ctx, 12.0f);
}

bool skin_dropdown(UiContext& ctx, const UiRect& r, const std::vector<std::string>& items, int& sel,
                   int font, bool enabled, UiId id, bool hot)
{
    const int row_h = font_h(font) + skin_px(ctx, 10.0f);
    const int count = static_cast<int>(items.size());
    const int pad = skin_px(ctx, 3.0f);
    // A long enum would run off the canvas, so the open list is capped to a third of the screen
    // and scrolled instead.
    // Sized against the screen, not the clip: the clip is the scroll viewport in the draw pass but
    // the whole screen in the hit-test pass, and both passes must lay the list out identically.
    const int screen_h = rf::gr::screen_height();
    const int fit_rows = std::max(4, screen_h / std::max(1, row_h) / 3);
    const int shown_rows = std::max(1, std::min(count, fit_rows));
    const int max_first = std::max(0, count - shown_rows);
    const int list_h = shown_rows * row_h + 2 * pad;
    const int below = r.y + r.h + skin_px(ctx, 2.0f);
    const bool fits = below + list_h <= screen_h;

    bool open = ctx.popup_open_for(id);
    if (open && !enabled && !ctx.draw) {
        ctx.close_popup();
        open = false;
    }
    // The open list is as wide as its widest entry, out to the left of a narrower box, and kept on the screen.
    const int text_x = skin_px(ctx, 28.0f);
    int list_w = r.w;
    if (open) {
        for (const std::string& item : items) {
            list_w = std::max(list_w, text_x + rf::gr::get_string_size(item, font).first + skin_px(ctx, 20.0f));
        }
        list_w = std::min(list_w, rf::gr::screen_width());
    }
    const UiRect list{std::max(0, r.x + r.w - list_w), fits ? below : std::max(0, r.y - list_h), list_w, list_h};
    const bool hovered = enabled && ui_hover(ctx, r, id);
    if (hovered) {
        ctx.note_hovered(id);
    }
    if (enabled) {
        ctx.register_focusable(id, UiFocusKind::Adjustable);
    }

    bool changed = false;
    float& list_scroll = ctx.scroll_offset(sub_id(id, dropdown_scroll_salt));
    // Opening the list parks the selection in the middle of the window.
    const auto centre_on_selection = [&] {
        list_scroll = static_cast<float>(std::clamp(sel - shown_rows / 2, 0, max_first));
    };

    // The scrollbar, grabbed anywhere in a strip wider than the bar itself, out to the list's edges.
    const bool scrollable = count > shown_rows;
    const UiId bar_id = sub_id(id, dropdown_bar_salt);
    const int bar_w = skin_px(ctx, 6.0f);
    const int strip_w = skin_px(ctx, 16.0f);
    const UiRect bar_strip{list.x + list.w - pad - strip_w, list.y, strip_w + pad, list.h};
    const UiRect track{bar_strip.x, list.y + pad, strip_w, list.h - 2 * pad};
    const int track_y = track.y;
    const int track_h = track.h;
    const int thumb_h = std::min(track_h, std::max(bar_w * 2, track_h * shown_rows / std::max(1, count)));
    const auto thumb_y = [&] {
        const int first = std::clamp(static_cast<int>(list_scroll), 0, max_first);
        return track_y + (max_first > 0 ? std::max(0, track_h - thumb_h) * first / max_first : 0);
    };

    if (!ctx.draw && !open && ctx.captured_id() == bar_id) {
        ctx.release_capture();
    }
    // A press on the scrollbar must not pick a row or close the list.
    const bool bar_clicked = open && scrollable && ctx.click && ui_point_in(ctx.mx, ctx.my, bar_strip);

    if (!ctx.draw && enabled) {
        if (open && ctx.wheel != 0 && ui_point_in(ctx.mx, ctx.my, list)) {
            list_scroll += ctx.wheel > 0 ? -1.0f : 1.0f;
        }
        if (ctx.consume_activation(id)) {
            if (open) {
                ctx.close_popup();
            }
            else {
                centre_on_selection();
                ctx.open_popup(id);
            }
            ui_play_click();
        }
        else if (const int adjust = ctx.consume_adjust(id); adjust != 0 && count > 0) {
            sel = std::clamp(sel + adjust, 0, count - 1);
            changed = true;
            if (open) {
                centre_on_selection();
            }
        }
        else if (ctx.click && !bar_clicked) {
            if (open) {
                if (ui_point_in(ctx.mx, ctx.my, list)) {
                    // The frame's pad belongs to the row beside it, not to one scrolled out of view.
                    const int index = std::clamp((ctx.my - list.y - pad) / row_h, 0, shown_rows - 1)
                        + std::clamp(static_cast<int>(list_scroll), 0, max_first);
                    if (index >= 0 && index < count) {
                        sel = index;
                        changed = true;
                    }
                    ui_play_click();
                }
                ctx.close_popup();
            }
            else if (hovered) {
                centre_on_selection();
                ctx.open_popup(id);
                ui_play_click();
            }
        }
        if (open && scrollable) {
            if (const std::optional<float> t = ui_scrollbar_drag(ctx, bar_id, bar_strip, track, thumb_y(), thumb_h)) {
                list_scroll = std::round(*t * static_cast<float>(max_first));
            }
        }
        list_scroll = std::clamp(list_scroll, 0.0f, static_cast<float>(max_first));
    }

    if (ctx.draw) {
        const UiRect d = ui_draw_rect(ctx, r);
        draw_select_box(ctx, d, (sel >= 0 && sel < count) ? std::string_view{items[sel]} : std::string_view{"-"},
                        font, enabled, hovered || open || focus_shown(ctx, id), hot);

        if (open && count > 0) {
            const int selected = sel;
            const int first = std::clamp(static_cast<int>(list_scroll), 0, max_first);
            const std::vector<std::string> rows{items.begin() + first,
                                                items.begin() + first + shown_rows};
            const int mx = ctx.mx;
            const int my = ctx.my;
            const bool on_bar = scrollable && ui_point_in(mx, my, bar_strip);
            const bool bar_lit = on_bar || ctx.captured_id() == bar_id;
            const int bar_y = thumb_y();
            const float scale = ctx.scale();
            ctx.push_overlay([list, rows, selected, first, scrollable, on_bar, bar_lit, bar_w, bar_y, thumb_h,
                              track_y, track_h, font, row_h, pad, mx, my, scale, text_x]() {
                const rf::Color opaque{skin::popup.red, skin::popup.green, skin::popup.blue, 255};
                fill(list.x, list.y, list.w, list.h, opaque);
                frame(list.x, list.y, list.w, list.h, scaled_px(scale, 1.0f), skin::border);
                int save_x = 0, save_y = 0, save_w = 0, save_h = 0;
                rf::gr::get_clip(&save_x, &save_y, &save_w, &save_h);
                rf::gr::set_clip(list.x + pad, list.y + pad, list.w - 2 * pad, list.h - 2 * pad);
                // Clamped as the click is, so the pad lights the row it picks.
                const int hovered_row = !on_bar && ui_point_in(mx, my, list)
                    ? std::clamp((my - list.y - pad) / row_h, 0, static_cast<int>(rows.size()) - 1)
                    : -1;
                for (int i = 0; i < static_cast<int>(rows.size()); ++i) {
                    const int dy = i * row_h;
                    const bool row_hovered = i == hovered_row;
                    const bool row_selected = first + i == selected;
                    if (row_selected) {
                        selection_bar(scale, 0, dy, list.w - 2 * pad, row_h);
                    }
                    rf::gr::set_color(row_selected || row_hovered ? skin::txt_hi : skin::txt);
                    const std::string text = ui_fit_end(rows[i], list.w - 2 * pad - text_x, font);
                    rf::gr::string(text_x, dy + (row_h - rf::gr::get_font_height(font)) / 2, text.c_str(), font);
                }
                rf::gr::set_clip(save_x, save_y, save_w, save_h);
                if (scrollable) {
                    const int bx = list.x + list.w - pad - bar_w;
                    fill(bx, track_y, bar_w, track_h, rf::Color{0x18, 0x18, 0x18, 255});
                    fill(bx, bar_y, bar_w, thumb_h, bar_lit ? skin::steel_hi : skin::steel_mid);
                }
            });
        }
    }

    return changed;
}

bool skin_select_box(UiContext& ctx, const UiRect& r, const char* text, int font, bool enabled, UiId id, bool hot)
{
    const bool hovered = enabled && ui_hover(ctx, r, id);
    if (hovered) {
        ctx.note_hovered(id);
    }
    if (enabled) {
        ctx.register_focusable(id, UiFocusKind::Activate);
    }

    if (ctx.draw) {
        draw_select_box(ctx, ui_draw_rect(ctx, r), text ? text : "", font, enabled,
                        hovered || focus_shown(ctx, id), hot);
        return false;
    }

    if (enabled && ctx.consume_activation(id)) {
        return true;
    }
    return hovered && ctx.click;
}

int skin_slider_readout_w(const UiContext& ctx, float min_value, float max_value, const UiNumberFormat& fmt,
                          int font)
{
    int text_w = fmt.zero_label ? rf::gr::get_string_size(fmt.zero_label, font).first : 0;
    for (const float v : {min_value, max_value}) {
        std::string text = ui_format_number(v, fmt);
        std::replace_if(text.begin(), text.end(), [](char c) { return c >= '0' && c <= '9'; }, '8');
        text_w = std::max(text_w, rf::gr::get_string_size(text, font).first);
    }
    return std::max(skin_px(ctx, skin::readout_w), text_w + 2 * skin_px(ctx, 8.0f));
}

bool skin_slider(UiContext& ctx, const UiRect& r, float& value, float min_value, float max_value,
                 float step, float nudge, const UiNumberFormat& fmt, int font, int readout_w, bool enabled,
                 UiId id, bool hot)
{
    const int rw = readout_w;
    const int rh = skin_px(ctx, skin::readout_h);
    const int gap = skin_px(ctx, 12.0f);
    const int th = skin_px(ctx, skin::slider_track_h);
    // The track takes the rest of `r`, less the half nub that overhangs its left end at the minimum.
    const int tw = std::max(skin_px(ctx, 60.0f), r.w - rw - gap - skin_px(ctx, skin::slider_thumb_w) / 2);
    const UiRect readout{r.x + r.w - rw, r.y + (r.h - rh) / 2, rw, rh};
    const UiRect track{readout.x - gap - tw, r.y + (r.h - th) / 2, tw, th};
    // The nub overhangs the track, so grabbing is tested against the taller band.
    const int grab_h = skin_px(ctx, skin::slider_thumb_h);
    const UiRect grab{track.x, r.y + (r.h - grab_h) / 2, track.w, grab_h};

    const bool hovered = enabled && ui_hover(ctx, grab, id);
    const bool readout_hovered = enabled && ui_hover(ctx, readout, id);
    if (hovered || readout_hovered) {
        ctx.note_hovered(id);
    }
    if (enabled) {
        ctx.register_focusable(id, UiFocusKind::Adjustable);
    }

    const float span = max_value - min_value;
    const float before = value;

    const auto snap = [&](float v) {
        float out = v;
        if (step > 0.0f) {
            out = min_value + std::round((out - min_value) / step) * step;
        }
        return std::clamp(out, min_value, max_value);
    };

    bool activated = false;
    if (!ctx.draw && enabled) {
        activated = ctx.consume_activation(id);
        // The wheel over the track steps the value like Left / Right, instead of scrolling the page.
        int adjust = ctx.consume_adjust(id);
        if (hovered && ctx.claim_wheel(id) && adjust == 0 && ctx.wheel != 0) {
            adjust = ctx.wheel > 0 ? 1 : -1;
        }
        // A stored value can sit outside the track's range; a step must not clamp it the wrong way.
        if (adjust != 0 && !(adjust > 0 && value >= max_value) && !(adjust < 0 && value <= min_value)) {
            const float delta = step > 0.0f ? step : (nudge > 0.0f ? nudge : span / 20.0f);
            value = snap(value + delta * static_cast<float>(adjust));
        }
        if (hovered && ctx.click) {
            ctx.capture(id);
        }
        if (ctx.captured_id() == id) {
            if (ctx.lmb_down) {
                const float t = std::clamp(static_cast<float>(ctx.mx - track.x)
                                               / static_cast<float>(std::max(1, track.w)),
                                           0.0f, 1.0f);
                value = snap(min_value + t * span);
            }
            else {
                ctx.release_capture();
            }
        }
    }

    // The readout takes a typed value too. It is not held to the track's range: the setting's own
    // limits apply when it is stored, so a value beyond the track can still be entered.
    const UiId edit_id = sub_id(id, slider_edit_salt);
    const bool editing = text_focused(ctx, edit_id);
    if (!ctx.draw) {
        numeric_entry(ctx, readout, edit_id, value, fmt, false, std::numeric_limits<float>::lowest(),
                      std::numeric_limits<float>::max(), font, enabled, activated);
    }

    const float t = span > 0.0f ? std::clamp((value - min_value) / span, 0.0f, 1.0f) : 0.0f;

    if (ctx.draw) {
        const UiRect d = ui_draw_rect(ctx, track);
        skin_slot(ctx, d.x, d.y, d.w, d.h);
        const int thumb_w = skin_px(ctx, skin::slider_thumb_w);
        const int thumb_h = skin_px(ctx, skin::slider_thumb_h);
        const int thumb_x = d.x + static_cast<int>(t * static_cast<float>(d.w)) - thumb_w / 2;
        const int thumb_y = d.y + (d.h - thumb_h) / 2;
        const bool dragging = ctx.captured_id() == id;
        skin_steel_plate(ctx, thumb_x, thumb_y, thumb_w, thumb_h);
        if (dragging) {
            const int core = std::max(2, skin_px(ctx, 4.0f));
            fill(thumb_x + (thumb_w - core) / 2, thumb_y + skin_px(ctx, 3.0f), core,
                 thumb_h - 2 * skin_px(ctx, 3.0f), skin::teal_led);
        }
        if (!enabled) {
            fill(thumb_x, thumb_y, thumb_w, thumb_h, rf::Color{0, 0, 0, 140});
        }

        const UiRect dro = ui_draw_rect(ctx, readout);
        if (editing) {
            skin_bevel_field(ctx, dro.x, dro.y, dro.w, dro.h);
        }
        else {
            skin_slot(ctx, dro.x, dro.y, dro.w, dro.h);
        }
        rf::gr::set_color(editing ? skin::txt_hi : value_color(enabled, hot || hovered || readout_hovered || dragging));
        const int text_pad = skin_px(ctx, 8.0f);
        const SkinText shown = skin_fit_text(ctx, editing ? ctx.text_buffer() + "_" : ui_format_number(value, fmt),
                                             font, std::max(0, dro.w - 2 * text_pad));
        rf::gr::string_aligned(rf::gr::ALIGN_RIGHT, dro.x + dro.w - text_pad,
                               dro.y + (dro.h - font_h(shown.font)) / 2, shown.text.c_str(), shown.font);
        return false;
    }

    return value != before;
}

bool skin_stepper(UiContext& ctx, const UiRect& r, float& value, float min_value, float max_value,
                  float step, const UiNumberFormat& fmt, int font, bool enabled, UiId id,
                  bool integral, bool hot)
{
    const int h = std::min(r.h, skin_px(ctx, skin::widget_h));
    const auto [down, up, well] = cycler_parts(ctx, UiRect{r.x, r.y + (r.h - h) / 2, r.w, h});

    const UiId up_id = sub_id(id, stepper_up_salt);
    const UiId down_id = sub_id(id, stepper_down_salt);
    const bool hu = enabled && ui_hover(ctx, up, id);
    const bool hd = enabled && ui_hover(ctx, down, id);
    const bool hw = enabled && ui_hover(ctx, well, id);
    if (hu || hd || hw) {
        ctx.note_hovered(id);
    }
    if (enabled) {
        ctx.register_focusable(id, UiFocusKind::Adjustable);
    }

    const float before = value;
    int delta = 0;
    bool activated = false;

    if (!ctx.draw && enabled) {
        activated = ctx.consume_activation(id);
        if (ctx.click && (hu || hd)) {
            ctx.capture(hu ? up_id : down_id);
        }
        if (const int adjust = ctx.consume_adjust(id); adjust != 0) {
            delta = adjust;
        }
        else if (hu && ctx.captured_id() == up_id) {
            if (ctx.repeat_tick(up_id, 1)) {
                delta = 1;
            }
        }
        else if (hd && ctx.captured_id() == down_id) {
            if (ctx.repeat_tick(down_id, -1)) {
                delta = -1;
            }
        }
        else {
            ctx.clear_repeat(up_id);
            ctx.clear_repeat(down_id);
        }
        if ((delta > 0 && value >= max_value) || (delta < 0 && value <= min_value)) {
            delta = 0;
        }
        if (delta != 0) {
            const float unit = step > 0.0f ? step : 1.0f;
            // A held arrow on a long range speeds up to 10 steps at a time, landing on multiples of
            // the big step so the values it passes stay round.
            constexpr int accelerate_after_repeats = 12;
            constexpr float accelerated_steps = 10.0f;
            const float big = unit * accelerated_steps;
            if (ctx.lmb_down && ctx.repeat_count() >= accelerate_after_repeats
                && max_value - min_value >= big * accelerated_steps) {
                const float slots = value / big;
                value = (delta > 0 ? std::floor(slots + 1.0e-4f) + 1.0f : std::ceil(slots - 1.0e-4f) - 1.0f) * big;
            }
            else {
                value += static_cast<float>(delta) * unit;
            }
            value = std::clamp(value, min_value, max_value);
        }
    }

    const UiId edit_id = sub_id(id, stepper_edit_salt);
    const bool editing = text_focused(ctx, edit_id);
    std::string shown = ui_format_number(value, fmt);
    if (!ctx.draw) {
        numeric_entry(ctx, well, edit_id, value, fmt, integral, min_value, max_value, font, enabled, activated);
        return value != before;
    }

    const UiRect dw = ui_draw_rect(ctx, well);
    if (editing) {
        skin_bevel_field(ctx, dw.x, dw.y, dw.w, dw.h);
    }
    else {
        skin_slot(ctx, dw.x, dw.y, dw.w, dw.h);
    }
    const bool active = focus_shown(ctx, id);
    draw_cycler_arrows(ctx, ui_draw_rect(ctx, down), ui_draw_rect(ctx, up), enabled, hd || active, hu || active);
    rf::gr::set_color(editing ? skin::txt_hi : value_color(enabled, hot || hu || hd || hw));
    const std::string text = editing ? ctx.text_buffer() + "_" : shown;
    // Large values (connection rate, max FPS) would run out of the well; shrink them to fit.
    const int text_pad = skin_px(ctx, 10.0f);
    const SkinText fitted = skin_fit_text(ctx, text, font, std::max(0, dw.w - 2 * text_pad));
    rf::gr::string_aligned(rf::gr::ALIGN_CENTER, dw.x + dw.w / 2,
                           dw.y + (dw.h - font_h(fitted.font)) / 2, fitted.text.c_str(), fitted.font);
    return false;
}

bool skin_swatch(UiContext& ctx, const UiRect& r, std::optional<uint32_t> rgba, int font, bool enabled, UiId id,
                 bool hot)
{
    const bool hovered = enabled && ui_hover(ctx, r, id);
    if (hovered) {
        ctx.note_hovered(id);
    }
    if (enabled) {
        ctx.register_focusable(id, UiFocusKind::Activate);
    }
    if (!ctx.draw) {
        return (enabled && ctx.consume_activation(id)) || (hovered && ctx.click);
    }

    const UiRect d = ui_draw_rect(ctx, r);
    draw_select_box(ctx, d, "", font, enabled, hovered || focus_shown(ctx, id), hot);
    if (!rgba) {
        // An unset optional color uses the game's own color. Dimmed so it does not read as a stored value.
        rf::gr::set_color(enabled ? skin::txt_hint : skin::txt_dim);
        rf::gr::string(d.x + skin_px(ctx, 12.0f), d.y + (d.h - font_h(font)) / 2, "Default", font);
        return false;
    }
    const int inset = skin_px(ctx, 4.0f);
    const UiRect chip{r.x + inset, r.y + inset, std::max(0, r.w - skin_px(ctx, skin::dropdown_cap) - inset),
                      std::max(0, r.h - 2 * inset)};
    skin_color_preview(ctx, chip, rgba, font);
    const UiRect dc = ui_draw_rect(ctx, chip);
    // The label is dark or light by what shows under it: the color over the checks' mid gray by its alpha.
    const rf::Color c = rf::Color::from_hex(*rgba, true);
    const float alpha = static_cast<float>(c.alpha) / 255.0f;
    const float luma = (0.299f * c.red + 0.587f * c.green + 0.114f * c.blue) * alpha + 0x7B * (1.0f - alpha);
    rf::gr::set_color(luma > 140.0f ? skin::ink_title : skin::txt_hi);
    const SkinText hex = skin_fit_text(ctx, format_hex_color_string(*rgba), font, dc.w - 2 * skin_px(ctx, 6.0f));
    rf::gr::string_aligned(rf::gr::ALIGN_CENTER, dc.x + dc.w / 2, dc.y + (dc.h - font_h(hex.font)) / 2,
                           hex.text.c_str(), hex.font);
    if (!enabled) {
        fill(dc.x, dc.y, dc.w, dc.h, rf::Color{0, 0, 0, 150});
    }
    return false;
}

// ---------------------------------------------------------------------------
// Colour picker
// ---------------------------------------------------------------------------

SkinHsva skin_rgba_to_hsva(uint32_t rgba)
{
    const float r = static_cast<float>((rgba >> 24) & 0xFF) / 255.0f;
    const float g = static_cast<float>((rgba >> 16) & 0xFF) / 255.0f;
    const float b = static_cast<float>((rgba >> 8) & 0xFF) / 255.0f;
    const float a = static_cast<float>(rgba & 0xFF) / 255.0f;
    const float hi = std::max({r, g, b});
    const float d = hi - std::min({r, g, b});
    float h = 0.0f;
    if (d > 0.0f) {
        if (hi == r) {
            h = (g - b) / d;
        }
        else if (hi == g) {
            h = 2.0f + (b - r) / d;
        }
        else {
            h = 4.0f + (r - g) / d;
        }
        h /= 6.0f;
        if (h < 0.0f) {
            h += 1.0f;
        }
    }
    return SkinHsva{h, hi > 0.0f ? d / hi : 0.0f, hi, a};
}

uint32_t skin_hsva_to_rgba(const SkinHsva& c)
{
    const float h6 = (c.h - std::floor(c.h)) * 6.0f;
    const float f = h6 - std::floor(h6);
    const float p = c.v * (1.0f - c.s);
    const float q = c.v * (1.0f - c.s * f);
    const float t = c.v * (1.0f - c.s * (1.0f - f));
    const float sectors[6][3] = {{c.v, t, p}, {q, c.v, p}, {p, c.v, t}, {p, q, c.v}, {t, p, c.v}, {c.v, p, q}};
    const float* rgb = sectors[static_cast<int>(h6) % 6];
    const auto byte = [](float x) {
        return static_cast<uint32_t>(std::lround(std::clamp(x, 0.0f, 1.0f) * 255.0f));
    };
    return (byte(rgb[0]) << 24) | (byte(rgb[1]) << 16) | (byte(rgb[2]) << 8) | byte(c.a);
}

bool skin_sv_square(UiContext& ctx, const UiRect& r, SkinHsva& c, UiId id)
{
    if (!ctx.draw) {
        ctx.register_focusable(id, UiFocusKind::Adjustable);
        float tx = 0.0f;
        float ty = 0.0f;
        if (picker_drag(ctx, r, id, tx, ty)) {
            c.s = tx;
            c.v = 1.0f - ty;
            return true;
        }
        return picker_adjust(ctx, id, c.s, picker_key_step);
    }

    const UiRect d = ui_draw_rect(ctx, r);
    picker_well(ctx, d);
    // The flat hue under a white ramp that fades out to the right and a black ramp that fades in
    // downwards, which is the HSV mix.
    fill(d.x, d.y, d.w, d.h, rf::Color::from_hex(skin_hsva_to_rgba(SkinHsva{c.h, 1.0f, 1.0f, 1.0f}), true));
    stretch_bitmap(white_fade_right_bitmap(), d, rf::Color{255, 255, 255, 255}, false);
    stretch_bitmap(white_fade_down_bitmap(), d, rf::Color{0, 0, 0, 255}, false);

    // A ring the cursor sits inside: black then white, so it reads on light and dark colours.
    const int ring = skin_px(ctx, 14.0f);
    const int mx = d.x + static_cast<int>(c.s * static_cast<float>(d.w - 1)) - ring / 2;
    const int my = d.y + static_cast<int>((1.0f - c.v) * static_cast<float>(d.h - 1)) - ring / 2;
    frame(mx, my, ring, ring, skin_px(ctx, 1.0f), rf::Color{0, 0, 0, 255});
    frame(mx + skin_px(ctx, 1.0f), my + skin_px(ctx, 1.0f), ring - 2 * skin_px(ctx, 1.0f),
          ring - 2 * skin_px(ctx, 1.0f), skin_px(ctx, 2.0f), skin::txt_hi);
    draw_focus_if_focused(ctx, d, id);
    return false;
}

bool skin_hue_strip(UiContext& ctx, const UiRect& r, SkinHsva& c, UiId id)
{
    if (!ctx.draw) {
        ctx.register_focusable(id, UiFocusKind::Adjustable);
        float tx = 0.0f;
        float ty = 0.0f;
        if (picker_drag(ctx, r, id, tx, ty)) {
            c.h = ty;
            return true;
        }
        return picker_adjust(ctx, id, c.h, picker_key_step);
    }

    const UiRect d = ui_draw_rect(ctx, r);
    picker_well(ctx, d);
    stretch_bitmap(hue_bitmap(), d, rf::Color{255, 255, 255, 255}, false);
    strip_marker(ctx, d, c.h);
    draw_focus_if_focused(ctx, d, id);
    return false;
}

bool skin_alpha_strip(UiContext& ctx, const UiRect& r, SkinHsva& c, UiId id)
{
    if (!ctx.draw) {
        ctx.register_focusable(id, UiFocusKind::Adjustable);
        float tx = 0.0f;
        float ty = 0.0f;
        if (picker_drag(ctx, r, id, tx, ty)) {
            c.a = 1.0f - ty;
            return true;
        }
        // Negated so a key moves the marker the same way as on the hue strip.
        return picker_adjust(ctx, id, c.a, -picker_key_step);
    }

    const UiRect d = ui_draw_rect(ctx, r);
    picker_well(ctx, d);
    checker(ctx, d);
    // Opaque at the top, like the value axis of the square beside it.
    const rf::Color solid = rf::Color::from_hex(skin_hsva_to_rgba(SkinHsva{c.h, c.s, c.v, 1.0f}), true);
    stretch_bitmap(white_fade_down_bitmap(), d, solid, true);
    strip_marker(ctx, d, 1.0f - c.a);
    draw_focus_if_focused(ctx, d, id);
    return false;
}

void skin_color_preview(const UiContext& ctx, const UiRect& r, std::optional<uint32_t> rgba, int font)
{
    const UiRect d = ui_draw_rect(ctx, r);
    if (rgba) {
        checker(ctx, d);
        fill(d.x, d.y, d.w, d.h, rf::Color::from_hex(*rgba, true));
    }
    else {
        fill(d.x, d.y, d.w, d.h, skin::field);
        const SkinText fitted = skin_fit_text(ctx, "Default", font, d.w - 2 * skin_px(ctx, 6.0f));
        rf::gr::set_color(skin::txt_hint);
        rf::gr::string_aligned(rf::gr::ALIGN_CENTER, d.x + d.w / 2, d.y + (d.h - font_h(fitted.font)) / 2,
                               fitted.text.c_str(), fitted.font);
    }
    frame(d.x, d.y, d.w, d.h, skin_px(ctx, 1.0f), rgba ? rf::Color{0, 0, 0, 255} : skin::border_dim);
}

bool skin_color_chip(UiContext& ctx, const UiRect& r, std::optional<uint32_t> rgba, int font, UiId id)
{
    const bool hovered = ui_hover(ctx, r, id);
    if (!ctx.draw) {
        if (hovered) {
            ctx.note_hovered(id);
        }
        ctx.register_focusable(id, UiFocusKind::Activate);
        return ctx.consume_activation(id) || (hovered && ctx.click);
    }
    skin_color_preview(ctx, r, rgba, font);
    const UiRect d = ui_draw_rect(ctx, r);
    if (hovered) {
        frame(d.x, d.y, d.w, d.h, skin_px(ctx, 2.0f), skin::txt_hi);
    }
    draw_focus_if_focused(ctx, d, id);
    return false;
}

bool skin_field(UiContext& ctx, const UiRect& r, UiId id, std::string& text, size_t max_len,
                UiCharFilter filter, const char* hint, int font, bool enabled, bool invalid,
                const char* warn_text)
{
    const bool editing = text_focused(ctx, id);
    const bool hovered = enabled && ui_hover(ctx, r, id);
    if (hovered) {
        ctx.note_hovered(id);
    }

    if (!ctx.draw) {
        if (enabled) {
            ctx.register_focusable(id, UiFocusKind::Text);
        }
        const UiTextInputResult res =
            ui_text_input(ctx, r, id, text, max_len, filter, hint, font, enabled);
        if (res.gained_focus) {
            ui_play_click();
        }
        return res.changed;
    }

    const UiRect d = ui_draw_rect(ctx, r);
    skin_bevel_field(ctx, d.x, d.y, d.w, d.h);
    if (hovered) {
        frame(d.x, d.y, d.w, d.h, skin_px(ctx, 2.0f), skin::txt_hi);
    }
    if (invalid) {
        frame(d.x, d.y, d.w, d.h, skin_px(ctx, 2.0f), skin::lamp_red);
    }
    if (warn_text && *warn_text) {
        // Fields sit at the right edge of their row, so the message goes on the label side: on the steel, or on the
        // selection glow of a focused form row.
        rf::gr::set_color(focus_shown(ctx, id) ? skin::warn : skin::ink_alert);
        rf::gr::string_aligned(rf::gr::ALIGN_RIGHT, d.x - skin_px(ctx, 12.0f), d.y + (d.h - font_h(font)) / 2,
                               warn_text, font);
    }
    const int pad = skin_px(ctx, 10.0f);
    const int ty = d.y + (d.h - font_h(font)) / 2;
    if (text.empty() && !editing) {
        rf::gr::set_color(skin::txt_hint);
        rf::gr::string(d.x + pad, ty, hint ? hint : "", font);
    }
    else {
        rf::gr::set_color(value_color(enabled, editing || hovered));
        // Typing goes on at the end, so an edit keeps the end in view.
        const int max_w = d.w - 2 * pad;
        const std::string shown =
            editing ? ui_fit_tail(text, max_w - skin_px(ctx, 4.0f), font) : hud_fit_string(text, max_w, nullptr, font);
        rf::gr::string(d.x + pad, ty, shown.c_str(), font);
        if (editing) {
            const int tw = rf::gr::get_string_size(shown, font).first;
            fill(d.x + pad + tw + skin_px(ctx, 2.0f), ty, skin_px(ctx, 2.0f), font_h(font), skin::txt_hi);
        }
    }
    if (!editing) {
        draw_focus_if_focused(ctx, d, id);
    }
    return false;
}

void skin_field_face(const UiContext& ctx, const UiRect& r, std::string_view text, int font, bool caret)
{
    const UiRect d = ui_draw_rect(ctx, r);
    skin_bevel_field(ctx, d.x, d.y, d.w, d.h);
    const int pad = skin_px(ctx, 10.0f);
    const int ty = d.y + (d.h - font_h(font)) / 2;
    const int max_w = d.w - 2 * pad;
    const std::string shown =
        caret ? ui_fit_tail(text, max_w - skin_px(ctx, 4.0f), font) : hud_fit_string(text, max_w, nullptr, font);
    rf::gr::set_color(skin::txt_hi);
    rf::gr::string(d.x + pad, ty, shown.c_str(), font);
    if (caret) {
        const int tw = rf::gr::get_string_size(shown, font).first;
        fill(d.x + pad + tw + skin_px(ctx, 2.0f), ty, skin_px(ctx, 2.0f), font_h(font), skin::txt_hi);
    }
}

int skin_search_box_width(const UiContext& ctx, float ref_w, int font, const char* hint)
{
    return std::max(skin_px(ctx, ref_w), skin_fit_min_width(ctx, hint, font) + search_box_chrome(ctx));
}

bool skin_search_box(UiContext& ctx, const UiRect& r, UiId id, std::string& text, int font, const char* hint)
{
    const int icon = skin_px(ctx, 20.0f);
    const int pad = skin_px(ctx, 12.0f);
    const UiRect inner{r.x + pad + icon + skin_px(ctx, 10.0f), r.y, std::max(0, r.w - search_box_chrome(ctx)), r.h};
    const UiRect clear{r.x + r.w - pad - icon, r.y + (r.h - icon) / 2, icon, icon};

    bool changed = false;
    const bool editing = text_focused(ctx, id);
    const bool hovered = ui_hover(ctx, r, id);
    if (hovered) {
        ctx.note_hovered(id);
    }

    if (!ctx.draw) {
        ctx.register_focusable(id, UiFocusKind::Text);
        if (!text.empty() && ctx.click && hovered && ui_point_in(ctx.mx, ctx.my, clear)) {
            if (editing) {
                ctx.release_text_focus(false);
            }
            text.clear();
            ui_play_click();
            return true;
        }
        const UiTextInputResult res = ui_text_input(ctx, r, id, text, 40, ui_char_filter_filename, hint, font, true);
        if (res.gained_focus) {
            ui_play_click();
        }
        changed = res.changed;
        return changed;
    }

    const UiRect d = ui_draw_rect(ctx, r);
    const UiRect di = ui_draw_rect(ctx, inner);
    skin_bevel_field(ctx, d.x, d.y, d.w, d.h);
    if (hovered) {
        frame(d.x, d.y, d.w, d.h, skin_px(ctx, 2.0f), skin::txt_hi);
    }
    skin_icon("af_search_icon", d.x + pad, d.y + (d.h - icon) / 2, icon,
              editing || !text.empty() ? skin::txt : skin::txt_dim);
    if (text.empty() && !editing) {
        const SkinText fitted = skin_fit_text(ctx, hint, font, di.w);
        rf::gr::set_color(skin::txt_hint);
        rf::gr::string(di.x, d.y + (d.h - font_h(fitted.font)) / 2, fitted.text.c_str(), fitted.font);
    }
    else {
        rf::gr::set_color(skin::txt_hi);
        SkinText shown;
        if (editing) {
            // Typing goes on at the end, so an edit keeps the end and the caret in view.
            const int max_w = di.w - skin_px(ctx, 4.0f);
            const int fitted =
                skin_fit_font_to(ctx, font, [&](int f) { return rf::gr::get_string_size(text, f).first <= max_w; });
            shown = SkinText{ui_fit_tail(text, max_w, fitted), fitted};
        }
        else {
            shown = skin_fit_text(ctx, text, font, di.w);
        }
        const int ty = d.y + (d.h - font_h(shown.font)) / 2;
        rf::gr::string(di.x, ty, shown.text.c_str(), shown.font);
        if (editing) {
            const int tw = rf::gr::get_string_size(shown.text, shown.font).first;
            fill(di.x + tw + skin_px(ctx, 2.0f), ty, skin_px(ctx, 2.0f), font_h(shown.font), skin::txt_hi);
        }
        if (!text.empty()) {
            const UiRect dc = ui_draw_rect(ctx, clear);
            skin_icon("af_close_icon", dc.x, dc.y, icon, skin::txt_hint);
        }
    }
    if (!editing) {
        draw_focus_if_focused(ctx, d, id);
    }
    return false;
}

SkinKeyCapResult skin_key_cap(UiContext& ctx, const UiRect& r, const char* text, bool bound,
                              bool capturing, bool enabled, UiId id, int font, bool inherited)
{
    SkinKeyCapResult out;
    const int clear_size = skin_px(ctx, 14.0f);
    const int pad = skin_px(ctx, 10.0f);
    const UiRect clear{r.x + r.w - pad - clear_size, r.y + (r.h - clear_size) / 2, clear_size,
                       clear_size};

    const bool hovered = enabled && ui_hover(ctx, r, id);
    const bool over_clear = hovered && ui_point_in(ctx.mx, ctx.my, clear);
    if (hovered) {
        ctx.note_hovered(id);
    }
    if (enabled) {
        ctx.register_focusable(id, UiFocusKind::Activate);
    }
    // The x is offered on hover or focus, and only when there is something to unbind.
    const bool show_clear = enabled && bound && !capturing && (hovered || focus_shown(ctx, id));

    if (!ctx.draw) {
        if (!enabled || capturing) {
            return out;
        }
        if (ctx.consume_activation(id)) {
            out.activated = true;
        }
        else if (ctx.click && hovered) {
            if (show_clear && over_clear) {
                out.cleared = true;
            }
            else {
                out.activated = true;
            }
        }
        else if (ctx.rclick && hovered && bound) {
            out.cleared = true;
        }
        return out;
    }

    const UiRect d = ui_draw_rect(ctx, r);
    skin_slot(ctx, d.x, d.y, d.w, d.h);
    if (capturing) {
        frame(d.x, d.y, d.w, d.h, skin_px(ctx, 2.0f), skin::lamp_red);
    }

    int tx = d.x + pad;
    if (capturing) {
        skin_led(ctx, tx + skin_px(ctx, 4.0f), d.y + d.h / 2, 7.0f, 20.0f, true);
        tx += skin_px(ctx, 18.0f);
    }
    const bool lit = hovered || focus_shown(ctx, id);
    rf::Color color = skin::txt_dim;
    if (capturing) {
        color = skin::warn;
    }
    else if (enabled && inherited) {
        color = lit ? skin::txt : skin::txt_hint;
    }
    else if (enabled && bound) {
        color = lit ? skin::txt_hi : skin::txt;
    }
    if (inherited && !capturing && text && text[0] != '\0') {
        const int icon = skin_inline_icon_px(ctx);
        skin_icon("af_globe_icon", tx, d.y + (d.h - icon) / 2, icon, color);
        tx += icon + skin_px(ctx, 6.0f);
    }
    rf::gr::set_color(color);
    const int text_w = std::max(0, d.w - (tx - d.x) - pad - (show_clear ? clear_size + pad : 0));
    const SkinText cap = skin_fit_text(ctx, text ? text : "", font, text_w);
    rf::gr::string(tx, d.y + (d.h - font_h(cap.font)) / 2, cap.text.c_str(), cap.font);

    if (show_clear) {
        const UiRect dc = ui_draw_rect(ctx, clear);
        skin_icon("af_close_icon", dc.x, dc.y, clear_size, over_clear ? skin::txt_hi : skin::txt);
    }
    draw_focus_if_focused(ctx, d, id);
    return out;
}

bool skin_reorder_row(UiContext& ctx, const UiRect& r, const char* label, bool selected, int font,
                      UiId id)
{
    const bool hovered = ui_hover(ctx, r, id);
    if (hovered) {
        ctx.note_hovered(id);
    }
    ctx.register_focusable(id, UiFocusKind::Activate);

    if (!ctx.draw) {
        if (ctx.consume_activation(id)) {
            return true;
        }
        return hovered && ctx.click;
    }

    const UiRect d = ui_draw_rect(ctx, r);
    if (selected) {
        skin_selection_bar(ctx, d.x, d.y, d.w, d.h);
    }

    // 3x2 grip dots, clear of the selection LED.
    const int dot = std::max(1, skin_px(ctx, 3.0f));
    const int step = skin_px(ctx, 6.0f);
    const int gx = d.x + skin_px(ctx, 26.0f);
    const int gy = d.y + d.h / 2 - step;
    for (int row = 0; row < 3; ++row) {
        for (int col = 0; col < 2; ++col) {
            fill(gx + col * step, gy + row * step, dot, dot, skin::txt_dim);
        }
    }

    rf::gr::set_color(selected || hovered ? skin::txt_hi : skin::txt);
    const int tx = gx + 2 * step + skin_px(ctx, 10.0f);
    const SkinText fitted = skin_fit_text(ctx, label ? label : "", font,
                                          std::max(0, d.x + d.w - tx - skin_px(ctx, 10.0f)));
    rf::gr::string(tx, d.y + (d.h - font_h(fitted.font)) / 2, fitted.text.c_str(), fitted.font);
    draw_focus_if_focused(ctx, d, id);
    return false;
}

SkinListRow skin_list_row(UiContext& ctx, const UiRect& r, bool selected, UiId id)
{
    SkinListRow row;
    const bool hovered = ui_hover(ctx, r, id);
    if (hovered) {
        ctx.note_hovered(id);
    }
    ctx.register_focusable(id, UiFocusKind::Activate);
    row.lit = hovered || selected || focus_shown(ctx, id);
    row.draw = ui_draw_rect(ctx, r);
    if (!ctx.draw) {
        row.activated = ctx.consume_activation(id);
        row.clicked = hovered && ctx.click;
        return row;
    }

    const auto s = [&](float v) { return skin_px(ctx, v); };
    const UiRect& d = row.draw;
    rf::gr::set_color(skin::border_dim);
    rf::gr::rect(d.x + s(8.0f), d.y + d.h - s(1.0f), d.w - s(8.0f), s(1.0f));
    if (selected) {
        const int inset = s(2.0f);
        skin_selection_bar(ctx, d.x, d.y + inset, d.w, d.h - 2 * inset);
    }
    return row;
}

void skin_list_heading(UiContext& ctx, const UiRect& r, const char* text, int font)
{
    if (!ctx.draw) {
        return;
    }
    const UiRect d = ui_draw_rect(ctx, r);
    const int x = d.x + skin_px(ctx, 10.0f);
    rf::gr::set_color(skin::txt_hint);
    rf::gr::string(x, d.y + (d.h - font_h(font)) / 2, ui_fit_end(text, d.x + d.w - x, font).c_str(), font);
}

int skin_list_row_h(const UiContext& ctx, int font)
{
    return std::max(skin_px(ctx, skin::list_row_h), font_h(font) + skin_px(ctx, 10.0f));
}

void skin_scroll_list(UiContext& ctx, const UiRect& well, const SkinScrollList& list, float& scroll, UiId& scrolled_to,
                      const std::function<void(const SkinScrollListRow&)>& build_row)
{
    const auto s = [&](float v) { return skin_px(ctx, v); };
    const UiRect view{well.x + s(4.0f), well.y + s(4.0f), well.w - s(8.0f), well.h - s(8.0f)};
    const int gutter = ui_scrollbar_width(ctx);
    const int row_w = view.w - gutter - s(4.0f);
    if (ctx.draw) {
        skin_slot(ctx, well.x, well.y, well.w, well.h);
    }

    const std::vector<std::string_view> note =
        list.empty_text ? string_split(list.empty_text, '\n') : std::vector<std::string_view>{};
    const int content_h = (list.count + static_cast<int>(note.size())) * list.row_h;
    const UiId list_id = ui_id(list.id_name);
    // Three rows a notch, as the form screens scroll, but never a whole short well's worth.
    const int row_h = std::max(1, list.row_h);
    const int wheel_step = std::clamp(view.h / row_h - 1, 1, 3) * row_h;
    const float before = scroll;
    UiScrollRegion region = ui_scroll_begin(ctx, view, content_h, scroll, wheel_step, list_id, true);
    // A notch lands on a row boundary, whatever a drag of the scrollbar left, except at the bottom, which
    // needn't be one.
    if (!ctx.draw && ctx.wheel != 0 && scroll != before && scroll < region.max_scroll) {
        const float row = static_cast<float>(row_h);
        scroll = std::min(std::round(scroll / row) * row, region.max_scroll);
    }
    std::optional<UiRect> focus_rect;
    for (int i = 0; i < list.count; ++i) {
        SkinScrollListRow row{
            .index = i,
            .rect = UiRect{view.x, region.start_y() + i * list.row_h, row_w, list.row_h},
            .id = ui_id(list.row_id_name, i),
        };
        if (ctx.focus_id() == row.id) {
            focus_rect = row.rect;
        }
        row.in_view = row.rect.y + row.rect.h >= view.y && row.rect.y <= view.y + view.h;
        if (!row.in_view && !(list.heading && list.heading(i))) {
            row.offscreen_activated = ui_offscreen_activatable(ctx, row.id);
        }
        build_row(row);
    }
    if (ctx.draw) {
        rf::gr::set_color(skin::txt_hint);
        for (int i = 0; i < static_cast<int>(note.size()); ++i) {
            const int y = region.start_y() + (list.count + i) * list.row_h;
            const UiRect d = ui_draw_rect(ctx, UiRect{view.x, y, row_w, list.row_h});
            rf::gr::string_aligned(rf::gr::ALIGN_CENTER, d.x + d.w / 2, d.y + (d.h - font_h(list.font)) / 2,
                                   ui_fit_end(note[i], row_w - s(16.0f), list.font).c_str(), list.font);
        }
    }
    ui_scroll_end(ctx, region);

    if (ctx.draw) {
        skin_scrollbar(ctx, view, content_h, scroll, ctx.captured_id() == list_id);
    }
    else {
        ui_scroll_focus_into_view(ctx, view, focus_rect, scroll, scrolled_to);
    }
}

int skin_picker_grid(UiContext& ctx, const UiRect& view, const SkinPickerGrid& grid, float& scroll, UiId& scrolled_to)
{
    const int tile_h = skin_px(ctx, grid.tile_h) + (grid.caption_line ? skin_picker_caption_h(ctx, grid.font) : 0);
    const int gap = skin_px(ctx, 12.0f);
    const int gutter = ui_scrollbar_width(ctx);
    int tile_w = skin_px(ctx, grid.tile_w);
    if (grid.caption_line && grid.caption) {
        // Wide enough for every caption at the smallest size it shrinks to, as long as min_cols still fit.
        const int min_font = two_line_min_font(grid.font);
        int need = tile_w;
        for (int i = 0; i < grid.count; ++i) {
            const char* caption = grid.caption(i);
            for (const std::string_view part : two_line_parts(caption ? caption : "", grid.font, 0)) {
                need = std::max(need, rf::gr::get_string_size(part, min_font).first + picker_caption_pad(ctx));
            }
        }
        const int min_cols = std::max(1, grid.min_cols);
        tile_w = std::max(tile_w, std::min(need, (view.w - gutter - (min_cols - 1) * gap) / min_cols));
    }
    // The columns keep clear of the scrollbar; the grid then centres in the whole view.
    const int fit_cols = (view.w - gutter + gap) / std::max(1, tile_w + gap);
    const int max_cols = grid.max_cols > 0 ? grid.max_cols : fit_cols;
    const int cols = std::clamp(fit_cols, grid.min_cols, std::max(grid.min_cols, max_cols));
    const int rows = grid.count > 0 ? (grid.count + cols - 1) / cols : 0;
    const int content_h = rows * (tile_h + gap) + gap;
    const int grid_w = cols * tile_w + (cols - 1) * gap;
    const UiId grid_id = ui_id(grid.id_name);

    int picked = -1;
    std::optional<UiRect> focus_rect;
    UiScrollRegion region = ui_scroll_begin(ctx, view, content_h, scroll, tile_h + gap, grid_id, true);
    for (int i = 0; i < grid.count; ++i) {
        const UiRect r{view.x + (view.w - grid_w) / 2 + (i % cols) * (tile_w + gap),
                       region.start_y() + gap + (i / cols) * (tile_h + gap), tile_w, tile_h};
        const UiId id = ui_id(grid.id_name, i);
        if (ctx.focus_id() == id) {
            focus_rect = r;
        }
        if (r.y + r.h < view.y || r.y > view.y + view.h) {
            if (grid.enabled && ui_offscreen_activatable(ctx, id)) {
                picked = i;
            }
            continue;
        }
        if (skin_picker_tile(ctx, r, grid.bitmap(i), i == grid.selected, grid.caption(i), grid.caption_line,
                             grid.font, id, grid.enabled)) {
            picked = i;
        }
    }
    ui_scroll_end(ctx, region);
    if (ctx.draw) {
        skin_scrollbar(ctx, view, content_h, scroll, ctx.captured_id() == grid_id);
    }
    else {
        ui_scroll_focus_into_view(ctx, view, focus_rect, scroll, scrolled_to);
    }
    return picked;
}

int skin_picker_caption_h(const UiContext& ctx, int font)
{
    return 2 * font_h(font) + skin_px(ctx, 6.0f);
}

void skin_draw_fitted_bitmap(int bitmap, const UiRect& r)
{
    int bw = 0;
    int bh = 0;
    rf::bm::get_dimensions(bitmap, &bw, &bh);
    int dw = r.w;
    int dh = r.h;
    if (bw > 0 && bh > 0) {
        const float fit = std::min(static_cast<float>(r.w) / static_cast<float>(bw),
                                   static_cast<float>(r.h) / static_cast<float>(bh));
        dw = std::max(1, static_cast<int>(static_cast<float>(bw) * fit));
        dh = std::max(1, static_cast<int>(static_cast<float>(bh) * fit));
    }
    rf::gr::set_color(255, 255, 255, 255);
    rf::gr::bitmap_scaled(bitmap, r.x + (r.w - dw) / 2, r.y + (r.h - dh) / 2, dw, dh, 0, 0, bw, bh, false, false,
                          rf::gr::bitmap_clamp_mode);
}

void skin_preview_well(const UiContext& ctx, const UiRect& well, int bitmap, int font)
{
    skin_preview_well(ctx, well, UiRect{well.x + 1, well.y + 1, well.w - 2, well.h - 2}, bitmap, font);
}

std::optional<int> skin_preview_drag(UiContext& ctx, const UiRect& r, UiId id)
{
    if (ctx.draw) {
        return std::nullopt;
    }
    float& last_x = ctx.scroll_offset(sub_id(id, preview_drag_salt));
    if (ctx.click && ui_hover(ctx, r, id)) {
        ctx.capture(id);
        last_x = static_cast<float>(ctx.mx);
    }
    if (ctx.captured_id() != id) {
        return std::nullopt;
    }
    if (!ctx.lmb_down) {
        ctx.release_capture();
        return std::nullopt;
    }
    const int dx = ctx.mx - static_cast<int>(last_x);
    last_x = static_cast<float>(ctx.mx);
    return dx;
}

void skin_preview_well(const UiContext& ctx, const UiRect& well, const UiRect& image, int bitmap, int font)
{
    skin_slot(ctx, well.x, well.y, well.w, well.h);
    if (bitmap >= 0) {
        skin_draw_fitted_bitmap(bitmap, image);
        return;
    }
    rf::gr::set_color(skin::txt_hint);
    rf::gr::string_aligned(rf::gr::ALIGN_CENTER, image.x + image.w / 2, image.y + (image.h - font_h(font)) / 2,
                           "No preview", font);
}

bool skin_picker_tile(UiContext& ctx, const UiRect& r, int bitmap, bool selected, const char* caption,
                      bool caption_line, int font, UiId id, bool enabled)
{
    const bool hovered = enabled && ui_hover(ctx, r, id);
    if (hovered) {
        ctx.note_hovered(id);
    }
    if (enabled) {
        ctx.register_focusable(id, UiFocusKind::Activate);
    }

    if (!ctx.draw) {
        if (enabled && ctx.consume_activation(id)) {
            return true;
        }
        return hovered && ctx.click;
    }

    const UiRect d = ui_draw_rect(ctx, r);
    const bool lit = hovered || focus_shown(ctx, id);
    const int cap_h = caption_line ? skin_picker_caption_h(ctx, font) : 0;
    const int caption_w = d.w - picker_caption_pad(ctx);
    const int img_h = std::max(1, d.h - cap_h);
    fill(d.x, d.y, d.w, d.h, skin::field);
    if (bitmap >= 0) {
        // Portraits are not square, so the blit is letterboxed inside the image area.
        skin_draw_fitted_bitmap(bitmap, UiRect{d.x, d.y, d.w, img_h});
    }
    else if (caption && !caption_line) {
        rf::gr::set_color(skin::txt_hint);
        rf::gr::string_aligned(rf::gr::ALIGN_CENTER, d.x + d.w / 2, d.y + (img_h - font_h(font)) / 2,
                               ui_fit_end(caption, caption_w, font).c_str(), font);
    }

    if (caption_line) {
        rf::gr::set_color(selected || lit ? skin::txt_hi : skin::txt);
        draw_two_line_label(caption ? caption : "", font, caption_w, d.x + d.w / 2, d.y + img_h, cap_h);
    }

    if (selected) {
        frame(d.x, d.y, d.w, d.h, skin_px(ctx, 4.0f), glow_hi);
        frame(d.x + skin_px(ctx, 1.0f), d.y + skin_px(ctx, 1.0f), d.w - 2 * skin_px(ctx, 1.0f),
              d.h - 2 * skin_px(ctx, 1.0f), skin_px(ctx, 2.0f), skin::lamp_red);
    }
    else if (lit) {
        frame(d.x, d.y, d.w, d.h, skin_px(ctx, 2.0f), skin::txt_hi);
    }
    else {
        frame(d.x, d.y, d.w, d.h, skin_px(ctx, 1.0f), skin::field_edge);
    }
    if (selected && lit) {
        // The selection ring stays red, so the highlight moves inside it.
        const int in = skin_px(ctx, 4.0f);
        frame(d.x + in, d.y + in, d.w - 2 * in, d.h - 2 * in, skin_px(ctx, 1.0f), skin::txt_hi);
    }
    if (!enabled) {
        fill(d.x, d.y, d.w, d.h, rf::Color{0, 0, 0, 150});
    }
    return false;
}

int skin_badge_width(const UiContext& ctx, const char* text, int font, bool has_marker)
{
    const int pad = skin_px(ctx, 8.0f);
    const int marker = has_marker ? skin_px(ctx, 19.0f) : 0;
    return rf::gr::get_string_size(text, font).first + 2 * pad + marker;
}

void skin_badge(const UiContext& ctx, const UiRect& r, const char* text, rf::Color color, int font,
                const char* icon, bool lamp)
{
    if (!ctx.draw) {
        return;
    }
    const UiRect d = ui_draw_rect(ctx, r);
    const float radius = 4.0f * ctx.scale();
    ui_rounded_rect(static_cast<float>(d.x), static_cast<float>(d.y), static_cast<float>(d.w),
                    static_cast<float>(d.h), radius, rf::Color{0x10, 0x10, 0x14, 235});
    ui_rounded_rect_border(static_cast<float>(d.x), static_cast<float>(d.y),
                           static_cast<float>(d.w), static_cast<float>(d.h), radius,
                           static_cast<float>(skin_px(ctx, 1.0f)), color);
    int tx = d.x + skin_px(ctx, 8.0f);
    if (lamp) {
        lamp_dot(ctx, tx + skin_px(ctx, 4.0f), d.y + d.h / 2, 7.0f, color, true);
        tx += skin_px(ctx, 13.0f);
    }
    else if (icon) {
        const int size = skin_px(ctx, 13.0f);
        skin_icon(icon, tx, d.y + (d.h - size) / 2, size, color);
        tx += size + skin_px(ctx, 6.0f);
    }
    rf::gr::set_color(color);
    rf::gr::string(tx, d.y + (d.h - font_h(font)) / 2, text, font);
}

void skin_scrollbar(const UiContext& ctx, const UiRect& view, int content_h, float scroll,
                    bool dragging, bool clear)
{
    if (content_h <= view.h) {
        return;
    }
    const UiScrollbarGeometry bar = ui_scrollbar_geometry(ctx, view, content_h, scroll);
    const UiRect& g = bar.gutter;
    if (clear) {
        frame(g.x, g.y, g.w, g.h, skin_px(ctx, 1.0f), skin::field_edge);
    }
    else {
        skin_slot(ctx, g.x, g.y, g.w, g.h);
    }
    const int cap = bar.track.y - g.y;
    if (cap > 0) {
        for (const bool top : {true, false}) {
            const UiRect box{g.x, top ? g.y : bar.track.y + bar.track.h, g.w, cap};
            skin_brushed_plate(ctx, box.x, box.y, box.w, box.h, false);
            draw_steel_arrow(ctx, top ? SkinArrow::Up : SkinArrow::Down, box, cap - skin_px(ctx, 4.0f),
                             !dragging && ui_hover(ctx, box));
        }
    }

    const int inset = skin_px(ctx, 3.0f);
    const int thumb_w = std::max(2, g.w - 2 * inset);
    skin_steel_plate(ctx, g.x + inset, bar.thumb_y, thumb_w, bar.thumb_h);
    if (dragging) {
        const int core = std::max(2, skin_px(ctx, 4.0f));
        fill(g.x + inset + (thumb_w - core) / 2, bar.thumb_y + skin_px(ctx, 4.0f), core,
             std::max(0, bar.thumb_h - 2 * skin_px(ctx, 4.0f)), skin::teal_led);
    }
}
