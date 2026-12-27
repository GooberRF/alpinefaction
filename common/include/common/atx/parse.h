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
//   - [detail]: an enabled section names a non-.atx texture; scale and strength are clamped to their limits
//   - [render]: unknown wrap and filter values warn and keep the default; numbers are clamped to their limits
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

    // A malformed [detail] is dropped; it must not fail the texture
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
        else if (d.texture.empty()) {
            xlog::warn("ATX '{}': [detail] has no 'texture', ignoring it", source_name);
        }
        else if (string_iends_with(d.texture, ".atx")) {
            xlog::warn("ATX '{}': nested .atx is not allowed (detail texture '{}'), ignoring it",
                       source_name, d.texture);
        }
        else if (d.texture.size() > ATX_MAX_FILENAME_LEN) {
            xlog::warn("ATX '{}': detail texture '{}' longer than {} characters, ignoring it",
                       source_name, d.texture, ATX_MAX_FILENAME_LEN);
        }
        else {
            spec.detail = std::move(d);
        }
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
