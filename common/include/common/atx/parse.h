#pragma once

// Pure ATX parser — takes TOML bytes, returns a structurally-validated AtxSpec, or nullopt.
//
// What this DOES validate:
//   - Valid TOML syntax (toml++ parses it)
//   - At least one [[frame]]
//   - Each frame has a non-empty `file` that doesn't end in .atx (no nesting)
//   - Frame `file` and `alpha_mask` are at most ATX_MAX_FILENAME_LEN characters
//   - animation_mode is in range (0–4); out-of-range warns and falls back to default
//   - Numeric fields clamped to ATX_MIN_FRAME_TIME_MS
//   - [detail], [normal], [glow], [specular], [height]: an enabled section names a non-.atx texture, which only
//     [specular] can leave out; numbers are clamped to their limits
//   - [reflect]: numbers are clamped to their limits
//   - [render]: unknown wrap and filter values warn and keep the default; numbers are clamped to their limits
//   - Colors that aren't RRGGBB warn and keep the default
//
// What this does NOT do (caller's responsibility):
//   - File IO (caller supplies the bytes)
//   - Loading or decoding frame textures
//   - Cross-frame validation (dimensions/format/mip-count must match)
//   - Material name → engine material index lookup
//   - Format string → engine format enum lookup
//
// Header-only and engine-agnostic. Each consumer just needs toml++ on the include path.

#include <algorithm>
#include <cmath>
#include <optional>
#include <string>
#include <string_view>
#include <toml++/toml.hpp>
#include <xlog/xlog.h>
#include <common/utils/string-utils.h>
#include "spec.h"

// Returns the parsed AtxSpec on success, or nullopt on TOML parse error or schema violation.
// `source_name` is included in log messages to identify the file in question (typically
// the .atx filename).
inline std::optional<AtxSpec> parse_atx(std::string_view toml_bytes, std::string_view source_name = {})
{
    toml::table tbl;
    try {
        tbl = toml::parse(toml_bytes, source_name);
    }
    catch (const toml::parse_error& e) {
        xlog::warn("ATX: parse error in '{}': {}", source_name, e.description());
        return std::nullopt;
    }
    catch (...) {
        xlog::warn("ATX: unexpected exception while parsing '{}'", source_name);
        return std::nullopt;
    }

    AtxSpec spec;

    // [header] is optional — defaults apply if absent.
    if (const auto* hdr = tbl.get_as<toml::table>(ATX_TABLE_HEADER)) {
        if (auto v = (*hdr)[ATX_KEY_FRAME_TIME].value<int64_t>()) {
            spec.header.frame_time_ms = std::max<int>(ATX_MIN_FRAME_TIME_MS, static_cast<int>(*v));
        }
        if (auto v = (*hdr)[ATX_KEY_INITIALLY_ON].value<bool>()) {
            spec.header.initially_on = *v;
        }
        if (auto v = (*hdr)[ATX_KEY_ANIMATION_MODE].value<int64_t>()) {
            int mode = static_cast<int>(*v);
            if (mode < 0 || mode > static_cast<int>(AtxSpec::AnimationMode::Random)) {
                xlog::warn("ATX '{}': animation_mode {} out of range, defaulting to static",
                           source_name, mode);
                mode = static_cast<int>(AtxSpec::AnimationMode::Static);
            }
            spec.header.animation_mode = static_cast<AtxSpec::AnimationMode>(mode);
        }
        if (auto v = (*hdr)[ATX_KEY_RANDOM_START].value<bool>()) {
            spec.header.random_start = *v;
        }
        if (auto v = (*hdr)[ATX_KEY_FORMAT].value<std::string>()) {
            if (!v->empty()) spec.header.format = *v;
        }
        if (auto v = (*hdr)[ATX_KEY_ALPHA_MASK].value<std::string>()) {
            if (v->size() > ATX_MAX_FILENAME_LEN) {
                xlog::warn("ATX '{}': alpha_mask '{}' longer than {} characters",
                           source_name, *v, ATX_MAX_FILENAME_LEN);
                return std::nullopt;
            }
            if (!v->empty()) spec.header.alpha_mask = *v;
        }
        if (auto v = (*hdr)[ATX_KEY_MATERIAL].value<std::string>()) {
            if (!v->empty()) spec.header.material = *v;
        }
    }

    // For [detail], [normal], [glow], [specular] and [height], whose name is also `table`'s
    const auto names_texture = [&](std::string_view table, const std::string& texture) {
        if (texture.empty()) {
            xlog::warn("ATX '{}': [{}] has no 'texture', ignoring it", source_name, table);
            return false;
        }
        if (string_iends_with(texture, ".atx")) {
            xlog::warn("ATX '{}': nested .atx is not allowed ({} texture '{}'), ignoring it",
                       source_name, table, texture);
            return false;
        }
        if (texture.size() > ATX_MAX_FILENAME_LEN) {
            xlog::warn("ATX '{}': {} texture '{}' longer than {} characters, ignoring it",
                       source_name, table, texture, ATX_MAX_FILENAME_LEN);
            return false;
        }
        return true;
    };
    const auto read_color = [&](std::string_view table, const toml::table& from, std::string_view key,
                                AtxSpec::Color& out) {
        if (auto v = from[key].value<std::string>()) {
            if (auto color = atx_parse_color_token(*v)) {
                out = *color;
            }
            else {
                xlog::warn("ATX '{}': {} '{}' in [{}] is not an RRGGBB color, ignoring it", source_name, key, *v, table);
            }
        }
        else if (from.contains(key)) {
            xlog::warn("ATX '{}': {} in [{}] is not a quoted RRGGBB color, ignoring it", source_name, key, table);
        }
    };

    // A malformed one of these sections is dropped; it must not fail the texture
    if (const auto* det = tbl.get_as<toml::table>(ATX_TABLE_DETAIL)) {
        AtxSpec::Detail d;
        if (auto v = (*det)[ATX_KEY_DETAIL_ENABLED].value<bool>()) {
            d.enabled = *v;
        }
        if (auto v = (*det)[ATX_KEY_DETAIL_TEXTURE].value<std::string>()) {
            d.texture = *v;
        }
        if (auto v = (*det)[ATX_KEY_DETAIL_SCALE].value<double>(); v && std::isfinite(*v)) {
            d.scale = static_cast<float>(std::clamp(*v, double{ATX_MIN_DETAIL_SCALE}, double{ATX_MAX_DETAIL_SCALE}));
        }
        if (auto v = (*det)[ATX_KEY_DETAIL_STRENGTH].value<double>(); v && std::isfinite(*v)) {
            d.strength = static_cast<float>(std::clamp(*v, 0.0, double{ATX_MAX_DETAIL_STRENGTH}));
        }
        if (!d.enabled) {
            d.texture.clear();
            spec.detail = std::move(d);
        }
        else if (names_texture(ATX_TABLE_DETAIL, d.texture)) {
            spec.detail = std::move(d);
        }
    }

    if (const auto* nor = tbl.get_as<toml::table>(ATX_TABLE_NORMAL)) {
        AtxSpec::Normal n;
        if (auto v = (*nor)[ATX_KEY_NORMAL_ENABLED].value<bool>()) {
            n.enabled = *v;
        }
        if (auto v = (*nor)[ATX_KEY_NORMAL_TEXTURE].value<std::string>()) {
            n.texture = *v;
        }
        if (auto v = (*nor)[ATX_KEY_NORMAL_STRENGTH].value<double>(); v && std::isfinite(*v)) {
            n.strength = static_cast<float>(std::clamp(*v, 0.0, double{ATX_MAX_NORMAL_STRENGTH}));
        }
        if (!n.enabled) {
            n.texture.clear();
            spec.normal = std::move(n);
        }
        else if (names_texture(ATX_TABLE_NORMAL, n.texture)) {
            spec.normal = std::move(n);
        }
    }

    if (const auto* glo = tbl.get_as<toml::table>(ATX_TABLE_GLOW)) {
        AtxSpec::Glow g;
        if (auto v = (*glo)[ATX_KEY_GLOW_ENABLED].value<bool>()) {
            g.enabled = *v;
        }
        if (auto v = (*glo)[ATX_KEY_GLOW_TEXTURE].value<std::string>()) {
            g.texture = *v;
        }
        if (auto v = (*glo)[ATX_KEY_GLOW_STRENGTH].value<double>(); v && std::isfinite(*v)) {
            g.strength = static_cast<float>(std::clamp(*v, 0.0, double{ATX_MAX_GLOW_STRENGTH}));
        }
        if (auto v = (*glo)[ATX_KEY_GLOW_PULSE_SPEED].value<double>(); v && std::isfinite(*v)) {
            g.pulse_speed = static_cast<float>(std::clamp(*v, 0.0, double{ATX_MAX_GLOW_PULSE_SPEED}));
        }
        read_color(ATX_TABLE_GLOW, *glo, ATX_KEY_GLOW_COLOR, g.color);
        read_color(ATX_TABLE_GLOW, *glo, ATX_KEY_GLOW_PULSE_COLOR, g.pulse_color);
        if (!g.enabled) {
            g.texture.clear();
            spec.glow = std::move(g);
        }
        else if (names_texture(ATX_TABLE_GLOW, g.texture)) {
            spec.glow = std::move(g);
        }
    }

    if (const auto* spe = tbl.get_as<toml::table>(ATX_TABLE_SPECULAR)) {
        AtxSpec::Specular s;
        if (auto v = (*spe)[ATX_KEY_SPECULAR_ENABLED].value<bool>()) {
            s.enabled = *v;
        }
        if (auto v = (*spe)[ATX_KEY_SPECULAR_TEXTURE].value<std::string>()) {
            s.texture = *v;
        }
        if (auto v = (*spe)[ATX_KEY_SPECULAR_STRENGTH].value<double>(); v && std::isfinite(*v)) {
            s.strength = static_cast<float>(std::clamp(*v, 0.0, double{ATX_MAX_SPECULAR_STRENGTH}));
        }
        if (auto v = (*spe)[ATX_KEY_SPECULAR_GLOSS].value<double>(); v && std::isfinite(*v)) {
            s.gloss = static_cast<float>(
                std::clamp(*v, double{ATX_MIN_SPECULAR_GLOSS}, double{ATX_MAX_SPECULAR_GLOSS}));
        }
        if (!s.enabled) {
            s.texture.clear();
            spec.specular = std::move(s);
        }
        else if (!spe->contains(ATX_KEY_SPECULAR_TEXTURE) || names_texture(ATX_TABLE_SPECULAR, s.texture)) {
            spec.specular = std::move(s);
        }
    }

    if (const auto* hei = tbl.get_as<toml::table>(ATX_TABLE_HEIGHT)) {
        AtxSpec::Height h;
        if (auto v = (*hei)[ATX_KEY_HEIGHT_ENABLED].value<bool>()) {
            h.enabled = *v;
        }
        if (auto v = (*hei)[ATX_KEY_HEIGHT_TEXTURE].value<std::string>()) {
            h.texture = *v;
        }
        if (auto v = (*hei)[ATX_KEY_HEIGHT_SCALE].value<double>(); v && std::isfinite(*v)) {
            h.scale = static_cast<float>(std::clamp(*v, 0.0, double{ATX_MAX_HEIGHT_SCALE}));
        }
        if (!h.enabled) {
            h.texture.clear();
            spec.height = std::move(h);
        }
        else if (names_texture(ATX_TABLE_HEIGHT, h.texture)) {
            spec.height = std::move(h);
        }
    }

    if (const auto* ref = tbl.get_as<toml::table>(ATX_TABLE_REFLECT)) {
        AtxSpec::Reflect r;
        if (auto v = (*ref)[ATX_KEY_REFLECT_ENABLED].value<bool>()) {
            r.enabled = *v;
        }
        if (auto v = (*ref)[ATX_KEY_REFLECT_STRENGTH].value<double>(); v && std::isfinite(*v)) {
            r.strength = static_cast<float>(std::clamp(*v, 0.0, double{ATX_MAX_REFLECT_STRENGTH}));
        }
        if (auto v = (*ref)[ATX_KEY_REFLECT_METALLIC].value<double>(); v && std::isfinite(*v)) {
            r.metallic = static_cast<float>(std::clamp(*v, 0.0, 1.0));
        }
        spec.reflect = r;
    }

    // Like [detail], a bad value must not fail the texture
    if (const auto* ren = tbl.get_as<toml::table>(ATX_TABLE_RENDER)) {
        AtxSpec::Render r;
        const auto read_wrap = [&](std::string_view key, AtxSpec::Render::Wrap& out) {
            if (auto v = (*ren)[key].value<std::string>()) {
                if (auto wrap = atx_parse_wrap_token(*v)) {
                    out = *wrap;
                }
                else {
                    xlog::warn("ATX '{}': unrecognized {} '{}' in [render], ignoring it", source_name, key, *v);
                }
            }
        };
        const auto read_float = [&](std::string_view key, float min, float max, float& out) {
            if (auto v = (*ren)[key].value<double>(); v && std::isfinite(*v)) {
                out = static_cast<float>(std::clamp(*v, double{min}, double{max}));
            }
        };
        read_wrap(ATX_KEY_RENDER_WRAP_U, r.wrap_u);
        read_wrap(ATX_KEY_RENDER_WRAP_V, r.wrap_v);
        if (auto v = (*ren)[ATX_KEY_RENDER_FILTER].value<std::string>()) {
            r.nearest = string_iequals(*v, "nearest");
            if (!r.nearest && !string_iequals(*v, "default")) {
                xlog::warn("ATX '{}': unrecognized filter '{}' in [render], ignoring it", source_name, *v);
            }
        }
        read_float(ATX_KEY_RENDER_SCROLL_U, -ATX_MAX_SCROLL_SPEED, ATX_MAX_SCROLL_SPEED, r.scroll_u);
        read_float(ATX_KEY_RENDER_SCROLL_V, -ATX_MAX_SCROLL_SPEED, ATX_MAX_SCROLL_SPEED, r.scroll_v);
        read_float(ATX_KEY_RENDER_SELF_ILLUM, 0.0f, 1.0f, r.self_illumination);
        read_float(ATX_KEY_RENDER_ALPHA_TEST, 0.0f, 1.0f, r.alpha_test);
        read_color(ATX_TABLE_RENDER, *ren, ATX_KEY_RENDER_COLOR, r.color);
        spec.render = r;
    }

    const auto* frames_arr = tbl.get_as<toml::array>(ATX_ARRAY_FRAME);
    if (!frames_arr || frames_arr->empty()) {
        xlog::warn("ATX '{}': no [[frame]] entries", source_name);
        return std::nullopt;
    }

    spec.frames.reserve(frames_arr->size());
    for (auto&& node : *frames_arr) {
        const auto* frame_tbl = node.as_table();
        if (!frame_tbl) {
            xlog::warn("ATX '{}': non-table frame entry", source_name);
            return std::nullopt;
        }
        AtxSpec::Frame f;
        if (auto v = (*frame_tbl)[ATX_KEY_FRAME_FILE].value<std::string>()) {
            f.filename = *v;
        }
        if (f.filename.empty()) {
            xlog::warn("ATX '{}': frame missing 'file'", source_name);
            return std::nullopt;
        }
        if (string_iends_with(f.filename, ".atx")) {
            xlog::warn("ATX '{}': nested .atx is not allowed (frame '{}')",
                       source_name, f.filename);
            return std::nullopt;
        }
        if (f.filename.size() > ATX_MAX_FILENAME_LEN) {
            xlog::warn("ATX '{}': frame file '{}' longer than {} characters",
                       source_name, f.filename, ATX_MAX_FILENAME_LEN);
            return std::nullopt;
        }
        if (auto v = (*frame_tbl)[ATX_KEY_FRAME_TIME_OVR].value<int64_t>()) {
            f.frame_time_ms = std::max<int>(ATX_MIN_FRAME_TIME_MS, static_cast<int>(*v));
        }
        if (auto v = (*frame_tbl)[ATX_KEY_FRAME_MATERIAL].value<std::string>()) {
            if (!v->empty()) f.material = *v;
        }
        spec.frames.push_back(std::move(f));
    }

    return spec;
}
