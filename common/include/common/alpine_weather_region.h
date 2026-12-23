#pragma once

// Load-time limits of the Alpine Weather Region, shared by RED's properties dialog and the game

namespace alpine_weather_region
{

// Generous ceilings for RFL-authored floats - wide enough that no sane level notices them, narrow
// enough that a hostile one cannot hand the sim a value it turns into garbage geometry.
inline constexpr float max_dim = 10000.0f;
inline constexpr float max_speed = 10000.0f;
inline constexpr float max_streak_seconds = 10.0f;
inline constexpr float max_active_distance = 1000.0f;
inline constexpr float min_visible_distance = 4.0f;
inline constexpr float max_visible_distance = 200.0f;
inline constexpr float min_column_width = 0.25f;
inline constexpr float max_column_width = 8.0f;
inline constexpr float max_density_scale = 2.0f;

} // namespace alpine_weather_region
