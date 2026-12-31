#pragma once

#include <algorithm>
#include <cmath>
#include <numbers>

// A non-finite serialized or typed value falls back instead of carrying a NaN through the clamp
// (every comparison against a NaN is false, so std::clamp would return it unchanged).
inline float clamp_finite(float v, float lo, float hi, float fallback)
{
    return std::isfinite(v) ? std::clamp(v, lo, hi) : fallback;
}

// Angle in radians, wrapped into [-pi, pi]
inline float wrap_pi(float a)
{
    return std::remainder(a, 2.0f * std::numbers::pi_v<float>);
}

// Half extents of the axis-aligned box around one turned by orient
template<typename Matrix, typename Vector>
Vector oriented_box_envelope(const Matrix& orient, const Vector& half_extents)
{
    const auto& [r, u, f] = orient;
    const Vector& h = half_extents;
    return {
        std::abs(r.x) * h.x + std::abs(u.x) * h.y + std::abs(f.x) * h.z,
        std::abs(r.y) * h.x + std::abs(u.y) * h.y + std::abs(f.y) * h.z,
        std::abs(r.z) * h.x + std::abs(u.z) * h.y + std::abs(f.z) * h.z,
    };
}

// 0 inside the box
template<typename Vector>
float distance_sq_to_box(const Vector& p, const Vector& box_min, const Vector& box_max)
{
    const float dx = std::max({box_min.x - p.x, 0.0f, p.x - box_max.x});
    const float dy = std::max({box_min.y - p.y, 0.0f, p.y - box_max.y});
    const float dz = std::max({box_min.z - p.z, 0.0f, p.z - box_max.z});
    return dx * dx + dy * dy + dz * dz;
}

template<typename Vector>
float distance_to_box(const Vector& p, const Vector& box_min, const Vector& box_max)
{
    return std::sqrt(distance_sq_to_box(p, box_min, box_max));
}
