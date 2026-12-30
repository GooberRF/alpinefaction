#pragma once

// Alpine Reflection Probe (RFL chunk 0x0AFBAE12), shared by RED and the game: a point the surroundings are captured
// from for shiny surfaces, at the center of the box they are taken to be on.

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <string>
#include <common/utils/math-utils.h>

namespace alpine_reflection_probe
{

inline constexpr uint32_t chunk_id = 0x0AFBAE12u;

inline constexpr uint32_t max_probes = 1024;

inline constexpr float min_dim = 0.1f;
inline constexpr float max_dim = 10000.0f;

inline constexpr float default_width = 10.0f;
inline constexpr float default_height = 5.0f;
inline constexpr float default_depth = 10.0f;

inline constexpr uint8_t flag_always_show_range = 0x1; // editor only

struct Record
{
    int32_t uid = -1;
    float pos[3] = {};
    float orient[9] = {1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f}; // rvec, uvec, fvec
    std::string script_name;
    // Full box size
    float width = default_width;
    float height = default_height;
    float depth = default_depth;
    uint8_t flags = 0;
};

// Writer provides write<T>(T) and write(const void*, size), as RED's rf::File does.
template<class Writer>
void write_record(Writer& w, const Record& rec)
{
    w.template write<int32_t>(rec.uid);
    for (float v : rec.pos) {
        w.template write<float>(v);
    }
    for (float v : rec.orient) {
        w.template write<float>(v);
    }
    const auto len = static_cast<uint16_t>(std::min<std::size_t>(rec.script_name.size(), UINT16_MAX));
    w.template write<uint16_t>(len);
    if (len > 0) {
        w.write(rec.script_name.data(), len);
    }
    w.template write<float>(rec.width);
    w.template write<float>(rec.height);
    w.template write<float>(rec.depth);
    w.template write<uint8_t>(rec.flags);
}

// Reader provides read(T&) and read_string(std::string&), as RflChunkReader does. False on a truncated record.
template<class Reader>
bool read_record(Reader& r, Record& rec)
{
    if (!r.read(rec.uid)) {
        return false;
    }
    for (float& v : rec.pos) {
        if (!r.read(v)) return false;
    }
    for (float& v : rec.orient) {
        if (!r.read(v)) return false;
    }
    return r.read_string(rec.script_name) && r.read(rec.width) && r.read(rec.height) && r.read(rec.depth)
        && r.read(rec.flags);
}

inline float sanitize_dim(float value, float fallback)
{
    return clamp_finite(value, min_dim, max_dim, fallback);
}

// Three unit axes, perpendicular to each other. They can be left-handed, as RED's Mirror makes them.
inline bool is_orthonormal(const float (&orient)[9])
{
    for (int i = 0; i < 3; ++i) {
        for (int j = i; j < 3; ++j) {
            const float* a = &orient[i * 3];
            const float* b = &orient[j * 3];
            const float dot = a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
            // Written so that NaN fails
            if (!(std::fabs(dot - (i == j ? 1.0f : 0.0f)) <= 0.02f)) {
                return false;
            }
        }
    }
    return true;
}

// False if any of the listed probes was not handed on: those over max_probes, those from where the chunk is damaged on,
// and those without a finite position or proper axes. The size of the others is made valid.
template<class Reader, class OnRecord>
bool read_records(Reader& r, OnRecord&& on_record)
{
    uint32_t count = 0;
    if (!r.read(count)) {
        return false;
    }
    bool complete = count <= max_probes;
    count = std::min(count, max_probes);
    for (uint32_t i = 0; i < count; ++i) {
        Record rec;
        if (!read_record(r, rec)) {
            return false;
        }
        if (!std::all_of(std::begin(rec.pos), std::end(rec.pos), [](float v) { return std::isfinite(v); })
            || !is_orthonormal(rec.orient)) {
            complete = false;
            continue;
        }
        rec.width = sanitize_dim(rec.width, default_width);
        rec.height = sanitize_dim(rec.height, default_height);
        rec.depth = sanitize_dim(rec.depth, default_depth);
        on_record(rec);
    }
    return complete;
}

} // namespace alpine_reflection_probe
