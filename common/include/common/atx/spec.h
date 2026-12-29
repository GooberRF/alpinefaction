#pragma once

// ATX format core types — describes what an .atx file declares, independent of use.
// Runtime side (loading frames, dispatching locks, animating, etc.) lives per-consumer.

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <common/bitmap/formats.h>      // BM_FORMAT_*
#include <common/utils/string-utils.h>  // string_to_lower

// ─── TOML schema constants ────────────────────────────────────────────────────

// [header] keys
inline constexpr std::string_view ATX_KEY_FRAME_TIME     = "frame_time";
inline constexpr std::string_view ATX_KEY_INITIALLY_ON   = "initially_on";
inline constexpr std::string_view ATX_KEY_ANIMATION_MODE = "animation_mode";
inline constexpr std::string_view ATX_KEY_RANDOM_START   = "random_start";
inline constexpr std::string_view ATX_KEY_FORMAT         = "format";
inline constexpr std::string_view ATX_KEY_ALPHA_MASK     = "alpha_mask";
inline constexpr std::string_view ATX_KEY_MATERIAL       = "material";

// [[frame]] entry keys
inline constexpr std::string_view ATX_KEY_FRAME_FILE     = "file";
inline constexpr std::string_view ATX_KEY_FRAME_TIME_OVR = "frame_time"; // per-frame override
inline constexpr std::string_view ATX_KEY_FRAME_MATERIAL = "material";   // per-frame override

// [detail] keys
inline constexpr std::string_view ATX_KEY_DETAIL_TEXTURE  = "texture";
inline constexpr std::string_view ATX_KEY_DETAIL_SCALE    = "scale";
inline constexpr std::string_view ATX_KEY_DETAIL_STRENGTH = "strength";
inline constexpr std::string_view ATX_KEY_DETAIL_ENABLED  = "enabled";

// [render] keys
inline constexpr std::string_view ATX_KEY_RENDER_WRAP_U     = "wrap_u";
inline constexpr std::string_view ATX_KEY_RENDER_WRAP_V     = "wrap_v";
inline constexpr std::string_view ATX_KEY_RENDER_FILTER     = "filter";
inline constexpr std::string_view ATX_KEY_RENDER_SCROLL_U   = "scroll_u";
inline constexpr std::string_view ATX_KEY_RENDER_SCROLL_V   = "scroll_v";
inline constexpr std::string_view ATX_KEY_RENDER_SELF_ILLUM = "self_illumination";
inline constexpr std::string_view ATX_KEY_RENDER_ALPHA_TEST = "alpha_test";

// TOML structure
inline constexpr std::string_view ATX_TABLE_HEADER       = "header";
inline constexpr std::string_view ATX_ARRAY_FRAME        = "frame";
inline constexpr std::string_view ATX_TABLE_DETAIL       = "detail";
inline constexpr std::string_view ATX_TABLE_RENDER       = "render";

// ─── Default values & limits ──────────────────────────────────────────────────

inline constexpr int    ATX_MIN_FRAME_TIME_MS     = 1;   // floor enforced by parser
inline constexpr size_t ATX_MAX_FILENAME_LEN      = 31;  // bm entry name is char[32]
inline constexpr int    ATX_DEFAULT_FRAME_TIME_MS = 100;
inline constexpr bool   ATX_DEFAULT_INITIALLY_ON  = true;
inline constexpr float  ATX_DEFAULT_DETAIL_SCALE    = 8.0f;
inline constexpr float  ATX_DEFAULT_DETAIL_STRENGTH = 1.0f;
inline constexpr float  ATX_MIN_DETAIL_SCALE        = 0.01f;
inline constexpr float  ATX_MAX_DETAIL_SCALE        = 1024.0f;
inline constexpr float  ATX_MAX_DETAIL_STRENGTH     = 8.0f;
inline constexpr float  ATX_MAX_SCROLL_SPEED        = 100.0f;

// ─── Parsed structures ────────────────────────────────────────────────────────

// All ATX format types are nested under AtxSpec to keep the global namespace clean and
// avoid collisions with other Frame/Header-named types in consumer code.
struct AtxSpec
{
    enum class AnimationMode : int
    {
        Static   = 0, // No anim playback. Frames change only manually (default).
        PingPong = 1, // Forward to last, then backward to first, repeating.
        Loop     = 2, // Forward; wrap to 0 after last, repeating.
        PlayOnce = 3, // Forward; stop and hold on the last frame.
        Random   = 4, // Any frame but the current one, repeating.
    };

    struct Frame
    {
        std::string filename;                  // required; never empty after parse, never .atx
        std::optional<int> frame_time_ms;      // per-frame override
        std::optional<std::string> material;   // per-frame material override (string token)
    };

    struct Header
    {
        int frame_time_ms          = ATX_DEFAULT_FRAME_TIME_MS;
        bool initially_on          = ATX_DEFAULT_INITIALLY_ON;
        AnimationMode animation_mode = AnimationMode::Static;
        bool random_start          = false;    // start on a random frame; PlayOnce ignores it
        std::optional<std::string> format;     // target format token, e.g. "8888_argb"
        std::optional<std::string> alpha_mask; // alpha-mask filename
        std::optional<std::string> material;   // ATX-wide material override token
    };

    struct Detail
    {
        bool enabled = true;                    // false: no detail, not even automatic
        std::string texture;                    // never empty when enabled, never .atx; empty when not
        float scale = ATX_DEFAULT_DETAIL_SCALE; // detail repeats across the frame's width
        float strength = ATX_DEFAULT_DETAIL_STRENGTH;
    };

    // Direct3D 11 renderer only
    struct Render
    {
        enum class Wrap : uint8_t
        {
            Repeat,
            Clamp,
            Mirror,
        };

        Wrap wrap_u = Wrap::Repeat;
        Wrap wrap_v = Wrap::Repeat;
        bool nearest = false;           // no smoothing when magnified
        float scroll_u = 0.0f;          // tiles per second
        float scroll_v = 0.0f;
        float self_illumination = 0.0f; // 0..1, the least light the texture is drawn with
        float alpha_test = 0.0f;        // 0..1, texture alpha below this is not drawn

        bool operator==(const Render&) const = default;
    };

    Header header;
    std::vector<Frame> frames; // always non-empty after a successful parse
    std::optional<Detail> detail;
    std::optional<Render> render;
};

// ─── ATX schema vocabulary parsers ────────────────────────────────────────────

// Maps an ATX [header].format string token like "8888_argb" or "565" to a BM_FORMAT_*
// integer, or std::nullopt if the token isn't a recognised ATX format name.
// The accepted token set is part of the ATX format specification, hence its home here.
inline std::optional<int> atx_parse_format_token(std::string_view token)
{
    std::string s = string_to_lower(token);
    if (s == "565"  || s == "565_rgb")    return BM_FORMAT_565_RGB;
    if (s == "4444" || s == "4444_argb")  return BM_FORMAT_4444_ARGB;
    if (s == "1555" || s == "1555_argb")  return BM_FORMAT_1555_ARGB;
    if (s == "888"  || s == "888_rgb")    return BM_FORMAT_888_RGB;
    if (s == "8888" || s == "8888_argb")  return BM_FORMAT_8888_ARGB;
    return std::nullopt;
}

// Maps a [render] wrap_u / wrap_v token to its mode, or std::nullopt if it isn't one.
inline std::optional<AtxSpec::Render::Wrap> atx_parse_wrap_token(std::string_view token)
{
    const std::string s = string_to_lower(token);
    if (s == "repeat") return AtxSpec::Render::Wrap::Repeat;
    if (s == "clamp")  return AtxSpec::Render::Wrap::Clamp;
    if (s == "mirror") return AtxSpec::Render::Wrap::Mirror;
    return std::nullopt;
}
