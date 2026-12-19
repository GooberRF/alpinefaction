#pragma once

#include <algorithm>
#include <cmath>
#include <iterator>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <common/utils/color-utils.h>
#include "../rf/os/timestamp.h"
#include "../hud/hud.h"
#include "../hud/remote_server_cfg_ui.h"
#include "../input/gyro.h"

namespace rf
{
    struct Player;
    struct ControlConfig;
}

extern bool g_loaded_alpine_settings_file;

// forward declaration (in sprays.cpp)
int spray_count();

// Bits of ReticleConfig::style and outline_shapes. A style of 0 draws the stock bitmap.
constexpr int reticle_shape_dot = 1 << 0;
constexpr int reticle_shape_cross = 1 << 1;
constexpr int reticle_shape_square = 1 << 2;
constexpr int reticle_shape_circle = 1 << 3;
constexpr int reticle_shape_triangle = 1 << 4;
constexpr int reticle_shapes_all =
    reticle_shape_dot | reticle_shape_cross | reticle_shape_square | reticle_shape_circle | reticle_shape_triangle;

// Sizes and thicknesses in px.
struct ReticleConfig
{
    int style = 0;
    int dot_size = 3;
    int cross_length = 8;
    int cross_thickness = 1;
    int cross_gap = 3;
    int square_size = 10;   // half-width
    int circle_size = 10;   // radius
    int triangle_size = 12; // center to tip
    int square_thickness = 1;
    int circle_thickness = 1;
    int triangle_thickness = 1;
    int square_angle = 0;   // degrees clockwise
    int triangle_angle = 0; // degrees clockwise, 0 = tip up
    int outline = 1;        // 0 = off
    int outline_shapes = reticle_shapes_all;
    static constexpr uint32_t default_outline_color = 0x000000FF;
    uint32_t outline_color = default_outline_color;
    // Per-weapon overrides only: the default config's colors live in the ReticleColor / ReticleLockedColor rows.
    std::optional<uint32_t> color{};        // unset = stock color
    std::optional<uint32_t> locked_color{}; // unset = stock color

    bool operator==(const ReticleConfig&) const = default;
};

enum class ReticleFieldKind
{
    Size,  // clamped to min..max
    Angle, // degrees, wrapped into [0, 360)
    Mask,  // shape bits
};

// Table order and ranges are part of the share code format.
struct ReticleIntField
{
    const char* cmd;     // console command suffix and per-weapon key, e.g. "dot_size"
    const char* ini_key; // default-config ini key, e.g. "ReticleDotSize"
    const char* label;
    int ReticleConfig::* member;
    int min;
    int max;
    ReticleFieldKind kind = ReticleFieldKind::Size;
};

inline constexpr ReticleIntField reticle_int_fields[] = {
    {"style", "ReticleStyle", "Crosshair shapes", &ReticleConfig::style, 0, reticle_shapes_all,
     ReticleFieldKind::Mask},
    {"dot_size", "ReticleDotSize", "Crosshair dot size", &ReticleConfig::dot_size, 1, 100},
    {"cross_length", "ReticleCrossLength", "Crosshair cross arm length", &ReticleConfig::cross_length, 1, 100},
    {"cross_thickness", "ReticleCrossThickness", "Crosshair cross thickness", &ReticleConfig::cross_thickness, 1, 20},
    {"cross_gap", "ReticleCrossGap", "Crosshair cross center gap", &ReticleConfig::cross_gap, 0, 100},
    {"square_size", "ReticleSquareSize", "Crosshair square half-width", &ReticleConfig::square_size, 1, 200},
    {"circle_size", "ReticleCircleSize", "Crosshair circle radius", &ReticleConfig::circle_size, 1, 200},
    {"triangle_size", "ReticleTriangleSize", "Crosshair triangle size", &ReticleConfig::triangle_size, 1, 200},
    {"square_thickness", "ReticleSquareThickness", "Crosshair square line thickness",
     &ReticleConfig::square_thickness, 1, 20},
    {"circle_thickness", "ReticleCircleThickness", "Crosshair circle line thickness",
     &ReticleConfig::circle_thickness, 1, 20},
    {"triangle_thickness", "ReticleTriangleThickness", "Crosshair triangle line thickness",
     &ReticleConfig::triangle_thickness, 1, 20},
    {"square_angle", "ReticleSquareAngle", "Crosshair square rotation", &ReticleConfig::square_angle, 0, 359,
     ReticleFieldKind::Angle},
    {"triangle_angle", "ReticleTriangleAngle", "Crosshair triangle rotation", &ReticleConfig::triangle_angle, 0, 359,
     ReticleFieldKind::Angle},
    {"outline", "ReticleOutline", "Crosshair outline thickness", &ReticleConfig::outline, 0, 10},
    {"outline_shapes", "ReticleOutlineShapes", "Crosshair outline shapes", &ReticleConfig::outline_shapes, 0,
     reticle_shapes_all, ReticleFieldKind::Mask},
};

consteval const ReticleIntField& reticle_int_field(int ReticleConfig::* member)
{
    for (const ReticleIntField& f : reticle_int_fields) {
        if (f.member == member) {
            return f;
        }
    }
    throw "not a reticle_int_fields member";
}

constexpr void reticle_set_int(ReticleConfig& cfg, const ReticleIntField& f, int v)
{
    switch (f.kind) {
        case ReticleFieldKind::Angle:
            cfg.*f.member = ((v % 360) + 360) % 360;
            break;
        case ReticleFieldKind::Mask:
            cfg.*f.member = v & reticle_shapes_all;
            break;
        case ReticleFieldKind::Size:
            cfg.*f.member = std::clamp(v, f.min, f.max);
            break;
    }
}

// "style=3;dot_size=3;...;color=00FF00" (color and locked_color only when set)
std::string reticle_config_to_string(const ReticleConfig& cfg);
void reticle_config_from_string(ReticleConfig& cfg, const std::string& s);
// Shape bits as "dot+circle"; "default" for none.
std::string reticle_style_to_string(int style);
// Shape names joined by '+', ',' or ' ', or a number; "none" / "off" / "default" for none. Nullopt when unreadable.
std::optional<int> reticle_style_from_string(std::string_view text);

// Share code: "AFX" then Crockford base32 (letters and digits, case-insensitive) of a version byte, the
// reticle_int_fields values in table order (2 bytes big-endian when the field's max exceeds 255, else 1), a flags byte
// (1 outline color, 2 color, 4 locked color), those colors as 4 bytes RGBA each, and a checksum byte. Changing the
// fields or their ranges changes the layout: bump the version and keep decoding the old one.
std::string reticle_share_code(const ReticleConfig& cfg);
std::optional<ReticleConfig> reticle_from_share_code(std::string_view code);

constexpr std::size_t reticle_saved_name_max_len = 32;
// Saved crosshair names become ini keys (SavedReticle_<name>): letters, digits, space - _ . and no outer spaces.
bool reticle_saved_name_valid(std::string_view name);

struct AlpineGameSettings
{
    // fov
    static constexpr float min_fov = 75.0f;
    static constexpr float max_fov = 160.0f;
    float horz_fov = 0.0f;
    void set_horz_fov(float fov)
    {
        if (fov == 0.0f) {
            horz_fov = 0.0f; // Allow 0.0f for auto scaling
        }
        else {
            horz_fov = std::clamp(fov, min_fov, max_fov);
        }
    }

    // fpgun fov scale
    static constexpr float min_fpgun_fov_scale = 0.1f;
    static constexpr float max_fpgun_fov_scale = 1.5f;
    float fpgun_fov_scale = 1.0f;
    void set_fpgun_fov_scale(float scale)
    {
        fpgun_fov_scale = std::clamp(scale, min_fpgun_fov_scale, max_fpgun_fov_scale);
    }

    // scope and scanner sens modifiers
    static constexpr float min_sens_mod = 0.01f;
    static constexpr float max_sens_mod = 10.0f;
    float scope_sensitivity_modifier = 0.25f;    
    void set_scope_sens_mod(float mod)
    {
        scope_sensitivity_modifier = std::clamp(mod, min_sens_mod, max_sens_mod);
    }
    float scanner_sensitivity_modifier = 0.25f;
    void set_scanner_sens_mod(float mod)
    {
        scanner_sensitivity_modifier = std::clamp(mod, min_sens_mod, max_sens_mod);
    }

    float gamepad_scope_sensitivity_modifier = 0.25f;
    void set_gamepad_scope_sens_mod(float mod)
    {
        gamepad_scope_sensitivity_modifier = std::clamp(mod, min_sens_mod, max_sens_mod);
    }

    float gamepad_scanner_sensitivity_modifier = 0.25f;
    void set_gamepad_scanner_sens_mod(float mod)
    {
        gamepad_scanner_sensitivity_modifier = std::clamp(mod, min_sens_mod, max_sens_mod);
    }

    float gamepad_scope_gyro_sensitivity_modifier = 0.25f;
    void set_gamepad_scope_gyro_sens_mod(float mod)
    {
        gamepad_scope_gyro_sensitivity_modifier = std::clamp(mod, min_sens_mod, max_sens_mod);
    }

    float gamepad_scanner_gyro_sensitivity_modifier = 0.25f;
    void set_gamepad_scanner_gyro_sens_mod(float mod)
    {
        gamepad_scanner_gyro_sensitivity_modifier = std::clamp(mod, min_sens_mod, max_sens_mod);
    }

    static constexpr float min_master_volume = 0.0f;
    static constexpr float max_master_volume = 1.0f;
    float master_volume = 1.0f;
    void set_master_volume(float scale)
    {
        master_volume = std::clamp(scale, min_master_volume, max_master_volume);
    }

    float gamepad_scope_touchpad_sensitivity_modifier = 0.25f;
    void set_gamepad_scope_touchpad_sens_mod(float mod)
    {
        gamepad_scope_touchpad_sensitivity_modifier = std::clamp(mod, min_sens_mod, max_sens_mod);
    }

    float gamepad_scanner_touchpad_sensitivity_modifier = 0.25f;
    void set_gamepad_scanner_touchpad_sens_mod(float mod)
    {
        gamepad_scanner_touchpad_sensitivity_modifier = std::clamp(mod, min_sens_mod, max_sens_mod);
    }

    static constexpr float min_level_sound_volume = 0.0f;
    static constexpr float max_level_sound_volume = 1.0f;
    float level_sound_volume = 1.0f;
    void set_level_sound_volume(float scale)
    {
        level_sound_volume = std::clamp(scale, min_level_sound_volume, max_level_sound_volume);
    }

    // lod settings
    bool multi_no_character_lod = true;

    static constexpr float min_entity_sim_distance = 1.0f;
    static constexpr float max_entity_sim_distance = 100000.0f;
    float entity_sim_distance = 100.0f;
    void set_entity_sim_distance(float dist)
    {
        entity_sim_distance = std::clamp(dist, min_entity_sim_distance, max_entity_sim_distance);
    }

    static constexpr float min_lod_dist_scale = 0.1f;
    static constexpr float max_lod_dist_scale = 1000.0f;
    float lod_dist_scale = 10.0f;
    void set_lod_dist_scale(float scale)
    {
        lod_dist_scale = std::clamp(scale, min_lod_dist_scale, max_lod_dist_scale);
    }

    static constexpr int min_monitor_resolution_scale = 1;
    static constexpr int max_monitor_resolution_scale = 8;
    int monitor_resolution_scale = 2;
    void set_monitor_resolution_scale(int scale)
    {
        monitor_resolution_scale = std::clamp(scale, min_monitor_resolution_scale, max_monitor_resolution_scale);
    }

    bool scope_static_sensitivity = false;
    bool swap_ar_controls = false;
    bool swap_gn_controls = false;
    bool swap_sg_controls = false;
    bool mouse_linear_pitch = true;
    int mouse_scale = 0; // 0=Classic (RF native), 1=Raw (pure degrees), 2=Modern (id Tech/Source 0.022 deg/pixel)
    bool big_hud = false;
    bool big_hud_health = true;
    bool big_hud_ammo = true;
    int skip_cutscene_bind_alias = -1;
    bool try_disable_weapon_shake = false;
    bool try_fullbright_characters = false;
    bool try_disable_textures = false;
    bool try_disable_muzzle_flash_lights = false;
    bool world_hud_ctf_icons = true;
    bool world_hud_alt_damage_indicators = false;
    bool world_hud_flag_overdraw = true;
    bool world_hud_hill_overdraw = true;
    bool world_hud_cp_medallions = true;
    bool world_hud_cp_role_text = true;
    bool world_hud_damage_numbers = true;
    bool world_hud_payload_tethers = true;
    bool world_hud_payload_push_zone = true;
    bool world_hud_payload_cart_status = true;
    bool world_hud_payload_track_pulse = true;
    bool world_hud_route_arrows = true;
    static constexpr float default_world_hud_route_arrow_time = 6.5f;
    static constexpr float min_world_hud_route_arrow_time = 1.0f;
    static constexpr float max_world_hud_route_arrow_time = 30.0f;
    float world_hud_route_arrow_time = default_world_hud_route_arrow_time; // s each arrow stays
    void set_world_hud_route_arrow_time(float value)
    {
        if (!std::isnan(value)) {
            world_hud_route_arrow_time =
                std::clamp(value, min_world_hud_route_arrow_time, max_world_hud_route_arrow_time);
        }
    }
    bool world_hud_spectate_player_labels = false;
    bool world_hud_demo_player_info = false;
    bool world_hud_demo_spawns = false;
    bool demo_powerup_timers = true;
    bool demo_minimal_compact_bar = false;
    bool world_hud_team_player_labels = false;
    bool show_location_pings = true;
    bool play_hit_sounds = true;
    bool hit_sound_streak_pitch = true;
    bool show_awards = true;
    bool vehicle_respawn_markers = true;
    bool vehicle_health_bars = true;
    bool vehicle_driver_third_person = false;
    bool vehicle_gunner_third_person = false;
    bool vehicle_control_hints = true;

    // Third-person vehicle camera. Times are smoothing times in seconds (0 = rigid).
    bool vehicle_cam_recenter = true; // idle drift back behind the vehicle
    static constexpr float default_vehicle_cam_follow = 0.3f;
    static constexpr float max_vehicle_cam_follow = 2.0f;
    float vehicle_cam_follow = default_vehicle_cam_follow;
    void set_vehicle_cam_follow(float value)
    {
        if (!std::isnan(value)) {
            vehicle_cam_follow = std::clamp(value, 0.0f, max_vehicle_cam_follow);
        }
    }
    static constexpr float default_vehicle_cam_velocity = 1.0f;
    static constexpr float max_vehicle_cam_velocity = 1.0f;
    float vehicle_cam_velocity = default_vehicle_cam_velocity; // share of the travel heading at speed
    void set_vehicle_cam_velocity(float value)
    {
        if (!std::isnan(value)) {
            vehicle_cam_velocity = std::clamp(value, 0.0f, max_vehicle_cam_velocity);
        }
    }
    static constexpr float default_vehicle_cam_min_speed = 1.5f;
    static constexpr float max_vehicle_cam_min_speed = 10.0f;
    float vehicle_cam_min_speed = default_vehicle_cam_min_speed; // m/s
    void set_vehicle_cam_min_speed(float value)
    {
        if (!std::isnan(value)) {
            vehicle_cam_min_speed = std::clamp(value, 0.0f, max_vehicle_cam_min_speed);
        }
    }
    static constexpr float default_vehicle_cam_lookahead = 0.2f;
    static constexpr float max_vehicle_cam_lookahead = 1.0f;
    float vehicle_cam_lookahead = default_vehicle_cam_lookahead; // s of yaw rate
    void set_vehicle_cam_lookahead(float value)
    {
        if (!std::isnan(value)) {
            vehicle_cam_lookahead = std::clamp(value, 0.0f, max_vehicle_cam_lookahead);
        }
    }
    static constexpr float default_vehicle_cam_lookahead_max = 12.0f;
    static constexpr float max_vehicle_cam_lookahead_max = 30.0f;
    float vehicle_cam_lookahead_max = default_vehicle_cam_lookahead_max; // degrees
    void set_vehicle_cam_lookahead_max(float value)
    {
        if (!std::isnan(value)) {
            vehicle_cam_lookahead_max = std::clamp(value, 0.0f, max_vehicle_cam_lookahead_max);
        }
    }
    static constexpr float default_vehicle_cam_pitch_follow = 0.35f;
    static constexpr float max_vehicle_cam_pitch_follow = 1.0f;
    float vehicle_cam_pitch_follow = default_vehicle_cam_pitch_follow; // share of the hull pitch
    void set_vehicle_cam_pitch_follow(float value)
    {
        if (!std::isnan(value)) {
            vehicle_cam_pitch_follow = std::clamp(value, 0.0f, max_vehicle_cam_pitch_follow);
        }
    }
    static constexpr float default_vehicle_cam_pitch_smooth = 0.9f;
    static constexpr float max_vehicle_cam_pitch_smooth = 3.0f;
    float vehicle_cam_pitch_smooth = default_vehicle_cam_pitch_smooth;
    void set_vehicle_cam_pitch_smooth(float value)
    {
        if (!std::isnan(value)) {
            vehicle_cam_pitch_smooth = std::clamp(value, 0.0f, max_vehicle_cam_pitch_smooth);
        }
    }
    static constexpr float default_vehicle_cam_bounce = 0.15f;
    static constexpr float max_vehicle_cam_bounce = 1.0f;
    float vehicle_cam_bounce = default_vehicle_cam_bounce; // vertical
    void set_vehicle_cam_bounce(float value)
    {
        if (!std::isnan(value)) {
            vehicle_cam_bounce = std::clamp(value, 0.0f, max_vehicle_cam_bounce);
        }
    }
    static constexpr float default_vehicle_cam_lag = 0.04f;
    static constexpr float max_vehicle_cam_lag = 0.5f;
    float vehicle_cam_lag = default_vehicle_cam_lag; // horizontal
    void set_vehicle_cam_lag(float value)
    {
        if (!std::isnan(value)) {
            vehicle_cam_lag = std::clamp(value, 0.0f, max_vehicle_cam_lag);
        }
    }

    bool vehicle_tracers = true;
    bool vehicle_effects = true;
    bool vehicle_hit_flash = true;
    bool vehicle_debris = true;
    bool vehicle_debris_flames = true;
    static constexpr int default_vehicle_tracer_frequency = 1;
    static constexpr int min_vehicle_tracer_frequency = 1;
    static constexpr int max_vehicle_tracer_frequency = 10;
    int vehicle_tracer_frequency = default_vehicle_tracer_frequency; // every Nth round
    void set_vehicle_tracer_frequency(int value)
    {
        vehicle_tracer_frequency =
            std::clamp(value, min_vehicle_tracer_frequency, max_vehicle_tracer_frequency);
    }
    static constexpr uint32_t default_vehicle_tracer_color = 0xFFB43CFF; // RRGGBBAA
    uint32_t vehicle_tracer_color = default_vehicle_tracer_color;
    static constexpr float default_vehicle_tracer_length = 3.0f;
    static constexpr float min_vehicle_tracer_length = 0.5f;
    static constexpr float max_vehicle_tracer_length = 10.0f;
    float vehicle_tracer_length = default_vehicle_tracer_length; // m
    void set_vehicle_tracer_length(float value)
    {
        if (!std::isnan(value)) {
            vehicle_tracer_length =
                std::clamp(value, min_vehicle_tracer_length, max_vehicle_tracer_length);
        }
    }
    bool vehicle_horns = true; // other players' jeep horns; your own always plays

    bool show_domination_msgs = true;

    bool spray_display = true;
    int selected_spray_index = 0;
    void set_selected_spray_index(int index)
    {
        const int count = spray_count();
        selected_spray_index = (count > 0) ? std::clamp(index, 0, count - 1) : 0;
    }

    static constexpr int min_hit_sound_interval_ms = 0;
    static constexpr int max_hit_sound_interval_ms = 1000;
    int hit_sound_min_interval_ms = 20;
    void set_hit_sound_min_interval_ms(int interval_ms)
    {
        hit_sound_min_interval_ms = std::clamp(interval_ms, min_hit_sound_interval_ms, max_hit_sound_interval_ms);
    }

    bool play_taunt_sounds = true;
    bool play_global_rad_msg_sounds = true;
    bool play_team_rad_msg_sounds = true;
    bool unlimited_semi_auto = false;
    bool gaussian_spread = false;
    bool geo_chunk_physics = true;
    bool show_run_timer = true;
    bool show_gametype_help = true;
    bool show_mini_scoreboard_dm = true;
    bool multi_ricochet = false;
    bool multi_item_bob = false;
    bool crit_reticle_flash = true;
    // 0=off, 1=stock red screen flash, 2=screen-edge vignette (d3d11 only)
    static constexpr int min_damage_flash = 0;
    static constexpr int max_damage_flash = 2;
    int damage_flash = 1;
    void set_damage_flash(int value)
    {
        damage_flash = std::clamp(value, min_damage_flash, max_damage_flash);
    }
    bool hide_disabled_fall_damage_feedback = true;
    bool spectate_damage_screen_flash = true;
    bool explosion_weapon_flash_lights = true;
    bool explosion_env_flash_lights = true;
    bool burning_entity_lights = true;
    bool death_bars = true;
    // Mesh lighting mode: 0 = off (ambient only), 1 = vertex (legacy), 2 = pixel (D3D11 GPU)
    int mesh_lighting_mode = 2;
    bool mesh_lighting_use_static() const { return mesh_lighting_mode >= 1; }
    bool mesh_lighting_use_vertex() const { return mesh_lighting_mode <= 1; }
    static constexpr float max_dynamic_light_ndotl = 1.0f;
    float dynamic_light_ndotl = 1.0f; // N·L blend for dynamic lights on BSP faces: 0.0 = none, 1.0 = full
    void set_dynamic_light_ndotl(float value)
    {
        dynamic_light_ndotl = std::clamp(value, 0.0f, max_dynamic_light_ndotl);
    }
    static constexpr float max_pixel_light_overbright = 3.0f;
    float pixel_light_overbright = 0.5f; // overbright range for pixel lighting compression: 0.0 = hard clamp, higher = more overbright
    void set_pixel_light_overbright(float value)
    {
        pixel_light_overbright = std::clamp(value, 0.0f, max_pixel_light_overbright);
    }
    bool show_glares = true;
    bool weather = true;
    // 0=stock, 1=caustics, 2=+fog/waterline/tint/vignette, 3=+screen distortion (d3d11 only)
    static constexpr int min_underwater_fx = 0;
    static constexpr int max_underwater_fx = 3;
    int underwater_fx = 0;
    void set_underwater_fx(int value)
    {
        underwater_fx = std::clamp(value, min_underwater_fx, max_underwater_fx);
    }
    // 0=off, 1=light, 2=heavy scope lens (d3d11 only)
    static constexpr int min_scope_glass = 0;
    static constexpr int max_scope_glass = 2;
    int scope_glass = 0;
    void set_scope_glass(int value)
    {
        scope_glass = std::clamp(value, min_scope_glass, max_scope_glass);
    }
    bool particle_sim_cull = true; // skip simulating level particle emitters that are not being rendered
    bool particle_sim_fixed_step = true; // step cosmetic particle lists at a fixed rate instead of once per frame
    bool particle_sim_collide_lod = true; // test cosmetic particle world collision less often with distance
    static constexpr int min_particle_pool_size = 1100;
    static constexpr int max_particle_pool_size = 16384;
    int particle_pool_size = 8192; // 0 keeps the stock capacities (500 and 1100)
    void set_particle_pool_size(int size)
    {
        particle_pool_size = size <= 0 ? 0 : std::clamp(size, min_particle_pool_size, max_particle_pool_size);
    }
    static constexpr int min_particle_sim_rate = 30;
    static constexpr int max_particle_sim_rate = 240;
    int particle_sim_rate = 60;
    void set_particle_sim_rate(int hz)
    {
        particle_sim_rate = std::clamp(hz, min_particle_sim_rate, max_particle_sim_rate);
    }
    bool show_enemy_bullets = true;
    bool fps_counter = true;
    static constexpr int min_fps_counter_average_ms = 0;
    static constexpr int max_fps_counter_average_ms = 60000;
    int fps_counter_average_ms = 100;
    void set_fps_counter_average_ms(int window_ms)
    {
        fps_counter_average_ms = std::clamp(window_ms, min_fps_counter_average_ms, max_fps_counter_average_ms);
    }
    bool speed_display = false;
    bool minimap = true;
    bool minimap_rotate = false;
    bool minimap_labels = true;
    static constexpr float min_minimap_size = 80.0f;
    static constexpr float max_minimap_size = 240.0f;
    float minimap_size = 140.0f; // small-HUD pixels
    void set_minimap_size(float value)
    {
        if (std::isnan(value)) {
            return;
        }
        minimap_size = std::clamp(value, min_minimap_size, max_minimap_size);
    }
    static constexpr float min_minimap_zoom = 0.1f;
    static constexpr float max_minimap_zoom = 1.0f;
    float minimap_zoom = 0.35f; // share of the level's larger extent shown across the panel
    void set_minimap_zoom(float value)
    {
        if (std::isnan(value)) {
            return;
        }
        minimap_zoom = std::clamp(value, min_minimap_zoom, max_minimap_zoom);
    }
    bool ping_display = true;
    bool netmeter_display = false;
    bool spectate_mode_minimal_ui = false;
    bool spectate_show_camera_meshes = true; // draw camera meshes in free look
    bool spectate_povcomp = true; // delay other players to match what the spectated player saw
    bool save_console_history = false; // checked before config loaded, must be false here
    static constexpr uint32_t default_console_color = 0x274E69C0; // RRGGBBAA
    uint32_t console_color = default_console_color;
    static constexpr int min_console_font_size = 8;
    static constexpr int max_console_font_size = 32;
    int console_font_size = 14;
    void set_console_font_size(int px)
    {
        console_font_size = std::clamp(px, min_console_font_size, max_console_font_size);
    }
    static constexpr int min_console_height_pct = 20;
    static constexpr int max_console_height_pct = 100;
    int console_height_pct = 25;
    void set_console_height_pct(int pct)
    {
        console_height_pct = std::clamp(pct, min_console_height_pct, max_console_height_pct);
    }
    bool console_statusline = true;
    bool console_sounds = true;
    bool console_mouse_wheel = true;
    bool screen_shake_force_off = false;
    bool display_target_player_names = true;
    bool verbose_time_left_display = true;
    bool nearest_texture_filtering = false;
    bool anisotropic_filtering = true;
    bool reduced_speed_in_background = false;
    bool direct_input = true;
    float gamepad_joy_sensitivity = 2.5f;
    float gamepad_move_deadzone = 0.14f;
    float gamepad_look_deadzone = 0.33f;
    bool gamepad_joy_invert_x = false;
    bool gamepad_joy_invert_y = false;
    bool gamepad_swap_sticks = false;
    bool gamepad_gyro_enabled = false;
    float gamepad_gyro_sensitivity = 2.5f;
    float gamepad_gyro_acceleration = 0.0f;
    bool gamepad_gyro_vehicle_camera = false;
    int gamepad_gyro_autocalibration_mode = 1; // 0=Off, 1=OnlyInMenu, 2=Always
    int gamepad_gyro_space = 3; // GyroSpace: Yaw=0  Roll=1  Local=2  Player=3  World=4
    int gamepad_gyro_ratcheting = 0; // 0=Always, 1=HoldOff, 2=HoldOn, 3=Toggle, 4=TouchOn, 5=TouchOff, 6=GripOn, 7=GripOff
    int gamepad_gyro_gripsense = 0;
    bool gamepad_gyro_invert_x = false;
    bool gamepad_gyro_invert_y = false;
    float gamepad_gyro_tightening = 8.0f;
    float gamepad_gyro_smoothing = 7.0f;
    int gamepad_gyro_vh_mixer = 0;  // -100 = reduce vertical, 0 = 1:1, +100 = reduce horizontal
    float gamepad_touchpad_sensitivity = 180.0f; // degrees of camera turn per full swipe
    float gamepad_touchpad_smoothing = 8.0f;     // 0-100
    bool gamepad_touchpad_invert_y = false;
    bool gamepad_swap_touchpads = false;         // dual-touchpad only: swap which pad is camera vs scroll
    bool gamepad_single_touchpad_camera = false;
    int gamepad_touchpad_filter = 0; // 0=Auto, 1=On, 2=Off
    bool gamepad_joy_camera = false;
    bool gamepad_flickstick_allow_scoped = true;
    float gamepad_flickstick_sweep = 1.0f;    
    float gamepad_flickstick_deadzone = 0.90f;
    float gamepad_flickstick_release_deadzone = 0.70f;
    float gamepad_flickstick_smoothing = 0.75f;    
    bool gamepad_flickstick_invert = false;
    float gamepad_rumble_intensity = 1.0f;
    bool gamepad_weapon_rumble_enabled = true;
    bool gamepad_environmental_rumble_enabled = true;
    float gamepad_trigger_rumble_intensity = 0.5f;
    int gamepad_rumble_vibration_filter = 1; // 0=Off, 1=Auto (reduce low-freq when gyro is active), 2=On (always reduce low-freq)
    bool gamepad_rumble_when_primary = true; // disable rumble when keyboard/mouse was last used
    bool gamepad_lightbar_effects = false; // health-indicator LED (green/orange/red/bleedout-white), if supported
    float gamepad_gyro_menu_cursor_sensitivity = 2.0f; // 0 = disabled
    float gamepad_touchpad_menu_cursor_sensitivity = 1.0f;
    float gamepad_joy_menu_cursor_sensitivity = 1.0f;
    int gamepad_icon_override = 0; // 0=Auto, 1=Generic, 2=Xbox360, 3=XboxOne, 4=DS3, 5=DS4, 6=DualSense, 7=NintendoSwitch, 8=NintendoGameCube, 9=Steam
    int input_prompt_override = 0; // 0=Auto, 1=Controller, 2=Keyboard
    bool scoreboard_anim = true;
    bool scoreboard_on_death = true;
    bool scoreboard_cursor = true;
    bool scoreboard_cursor_hint = true;
    bool legacy_bob = false;
    bool weapon_sway = false;
    bool rail_beam_fix = true;
    bool scoreboard_split_simple = true;
    bool scoreboard_split_spectators = true;
    bool scoreboard_split_bots = false;
    bool scoreboard_split_browsers = true;
    bool scoreboard_split_idle = false;
    bool autosave = true;
    bool af_branding = true;
    int seasonal_effect = 1; // 0=none, 1=auto, 2=always_snow
    int main_menu_background = 1; // 0=Mars, 1=live level, 2=MP level
    std::string main_menu_mp_level = "dm04.rfl";
    static constexpr float min_main_menu_mp_shot_seconds = 1.0f;
    static constexpr float max_main_menu_mp_shot_seconds = 60.0f;
    float main_menu_mp_shot_seconds = 12.0f;
    static constexpr float max_main_menu_mp_fade_seconds = 5.0f;
    float main_menu_mp_fade_seconds = 1.0f;
    int main_menu_music = 0; // index into main_menu_music_labels, 0=game.tbl's track
    bool player_join_beep = false;
    bool player_join_flash = true;
    bool discord_rich_presence = true;
    bool discord_join_button = true;
    bool full_range_lighting = true;
    bool always_clamp_official_lightmaps = false;
    bool ignore_tbl_vertex_lighting = false;
    bool ignore_tbl_pixel_light_overbright = false;
    bool ignore_tbl_lightmap_clamping = false;
    bool ignore_tbl_caustics = false;
    bool ignore_tbl_underwater_fog = false;
    bool static_bomb_code = false;
    bool entity_pain_sounds = true;
    bool footsteps = true;
    static constexpr int min_gib_chunk_count = 7;
    static constexpr int max_gib_chunk_count = 100;
    int gib_chunk_count = 14;
    void set_gib_chunk_count(int count)
    {
        gib_chunk_count = std::clamp(count, min_gib_chunk_count, max_gib_chunk_count);
    }
    static constexpr float min_gib_velocity_scale = 3.0f;
    static constexpr float max_gib_velocity_scale = 100.0f;
    float gib_velocity_scale = 15.0f;
    void set_gib_velocity_scale(float scale)
    {
        gib_velocity_scale = std::clamp(scale, min_gib_velocity_scale, max_gib_velocity_scale);
    }
    static constexpr int min_gib_lifetime_ms = 1000;
    static constexpr int max_gib_lifetime_ms = 15000;
    int gib_lifetime_ms = 7000;
    void set_gib_lifetime_ms(int lifetime_ms)
    {
        gib_lifetime_ms = std::clamp(lifetime_ms, min_gib_lifetime_ms, max_gib_lifetime_ms);
    }
    static constexpr float min_freelook_cam_slide = 0.0f;
    static constexpr float max_freelook_cam_slide = 1.0f;
    float freelook_cam_slide = 1.0f;
    void set_freelook_cam_slide(float value)
    {
        if (std::isnan(value)) {
            return;
        }
        freelook_cam_slide = std::clamp(value, min_freelook_cam_slide, max_freelook_cam_slide);
    }
    bool gib_flames = true;
    bool ragdolls = false;
    static constexpr int min_ragdolls_max = 4;
    static constexpr int max_ragdolls_max = 128;
    int ragdolls_max = 16;
    void set_ragdolls_max(int value)
    {
        ragdolls_max = std::clamp(value, min_ragdolls_max, max_ragdolls_max);
    }
    bool shell_casings = true;
    bool shell_casings_collide = true;
    static constexpr int min_shell_casing_lifetime_ms = 1000;
    static constexpr int max_shell_casing_lifetime_ms = 10000;
    int shell_casing_lifetime_ms = 2000;
    void set_shell_casing_lifetime_ms(int lifetime_ms)
    {
        shell_casing_lifetime_ms = std::clamp(lifetime_ms, min_shell_casing_lifetime_ms, max_shell_casing_lifetime_ms);
    }
    bool ejected_magazines = true;
    bool real_armor_values = false;
    bool always_show_spectators = false;
    bool show_advanced_settings = false; // settings menu lists SF_ADVANCED rows
    RemoteServerCfgPopup::DisplayMode remote_server_cfg_display_mode =
        RemoteServerCfgPopup::DISPLAY_MODE_ALIGN_RIGHT_HIGHLIGHT_BOX;
    bool simple_server_chat_msgs = true;
    bool quick_exit = false;
    bool bound_caps_lock_capitalizes = false;
    uint32_t bot_shared_secret = 0;
    std::string bot_personality_preset = "balanced";
    std::string bot_skill_preset = "average";
    bool bot_quit_when_disconnected = true;
    bool waypoints_edit_mode = false;
    bool waypoints_edit_default_enabled = false;
    int suppress_autoswitch_alias = -1;
    bool always_autoswitch_empty = true;
    bool apply_exposure_damage = true;
    bool climb_fix = true;
    bool killfeed_enabled = false;
    bool show_assist_names = true;
    bool highlight_assisted_kills = true;
    bool autodl_blur_background = true;
    bool autodl_download_awps = false;
    bool hide_chat = false;
    bool spectate_cinematic_mode = false;
    bool controller_warning_shown = false;  // show Multiplayer Controller warning

    // MSAA anti-aliasing
    // 1 = disabled, 2/4/8 = MSAA level
    uint32_t sample_count = 1;

    // hud color overrides
    std::optional<uint32_t> sniper_scope_color_override{};
    std::optional<uint32_t> precision_scope_color_override{};
    std::optional<uint32_t> rail_scope_color_override{};
    std::optional<uint32_t> ar_ammo_digit_color_override{};
    std::optional<uint32_t> damage_notify_color_override{};
    std::optional<uint32_t> location_ping_color_override{};
    std::optional<uint32_t> multi_timer_color_override{};
    std::optional<uint32_t> teammate_label_color_override{};
    std::optional<uint32_t> reticle_color_override{};
    std::optional<uint32_t> reticle_locked_color_override{};
    std::optional<uint32_t> thermal_entity_color_override{};
    bool colorize_custom_reticles = false;

    // hud scale overrides
    std::optional<float> reticle_scale{};
    float get_reticle_scale() const
    {
        return reticle_scale.value_or(1.0f);
    }
    void set_reticle_scale(float scale)
    {
        reticle_scale = std::clamp(scale, 0.0f, 100.0f);
    }
    void clear_reticle_scale()
    {
        reticle_scale.reset();
    }

    // The default crosshair, apart from its colors (see default_reticle).
    ReticleConfig reticle{};
    // Per-weapon overrides keyed by weapon class name. The functions below take an empty name to mean the default.
    std::map<std::string, ReticleConfig, std::less<>> weapon_reticles{};
    // Per-weapon "show crosshair" values that differ from the default, which is whether the weapon has a crosshair
    // bitmap (see reticle_shown_for_slot).
    std::map<std::string, bool, std::less<>> weapon_reticle_show{};
    // Saved crosshairs: name -> share code, kept as text so a newer client's code survives. Names pass
    // reticle_saved_name_valid and are unique ignoring case.
    static constexpr std::size_t max_saved_reticles = 128;
    std::map<std::string, std::string, std::less<>> saved_reticles{};
    ReticleConfig default_reticle() const
    {
        ReticleConfig cfg = reticle;
        cfg.color = reticle_color_override;
        cfg.locked_color = reticle_locked_color_override;
        return cfg;
    }
    void set_default_reticle(const ReticleConfig& cfg)
    {
        reticle = cfg;
        reticle.color.reset();
        reticle.locked_color.reset();
        reticle_color_override = cfg.color;
        reticle_locked_color_override = cfg.locked_color;
    }
    void reset_reticles()
    {
        set_default_reticle(ReticleConfig{});
        weapon_reticles.clear();
        weapon_reticle_show.clear();
    }
    ReticleConfig reticle_for_weapon(std::string_view weapon_name) const
    {
        auto it = weapon_reticles.find(weapon_name);
        return it != weapon_reticles.end() ? it->second : default_reticle();
    }
    ReticleConfig reticle_for_slot(int weapon_slot) const
    {
        return reticle_for_weapon(reticle_weapon_name(weapon_slot));
    }
    void set_reticle(std::string_view weapon_name, const ReticleConfig& cfg)
    {
        if (weapon_name.empty()) {
            set_default_reticle(cfg);
        }
        else {
            weapon_reticles.insert_or_assign(std::string{weapon_name}, cfg);
        }
    }
    // A weapon's override, created from the default on first use; an empty name is the default, which doesn't hold
    // its colors (reticle_edit_color reaches them).
    ReticleConfig& reticle_edit(std::string_view weapon_name)
    {
        if (weapon_name.empty()) {
            return reticle;
        }
        auto it = weapon_reticles.find(weapon_name);
        if (it == weapon_reticles.end()) {
            it = weapon_reticles.emplace(std::string{weapon_name}, default_reticle()).first;
        }
        return it->second;
    }
    std::optional<uint32_t>& reticle_edit_color(std::string_view weapon_name, bool locked)
    {
        if (weapon_name.empty()) {
            return locked ? reticle_locked_color_override : reticle_color_override;
        }
        ReticleConfig& cfg = reticle_edit(weapon_name);
        return locked ? cfg.locked_color : cfg.color;
    }
    // Ignores case.
    std::map<std::string, std::string, std::less<>>::iterator saved_reticle_find(std::string_view name);

    std::optional<float> world_hud_damage_text_scale{};
    float get_world_hud_damage_text_scale() const
    {
        return world_hud_damage_text_scale.value_or(1.0f);
    }
    void set_world_hud_damage_text_scale(float scale)
    {
        world_hud_damage_text_scale = std::clamp(scale, 0.5f, 3.0f);
    }
    void clear_world_hud_damage_text_scale()
    {
        world_hud_damage_text_scale.reset();
    }

    std::optional<float> world_hud_countdown_text_scale{};
    float get_world_hud_countdown_text_scale() const
    {
        return world_hud_countdown_text_scale.value_or(1.0f);
    }
    void set_world_hud_countdown_text_scale(float scale)
    {
        world_hud_countdown_text_scale = std::clamp(scale, 0.5f, 3.0f);
    }
    void clear_world_hud_countdown_text_scale()
    {
        world_hud_countdown_text_scale.reset();
    }

    std::optional<float> world_hud_label_text_scale{};
    float get_world_hud_label_text_scale() const
    {
        return world_hud_label_text_scale.value_or(1.0f);
    }
    void set_world_hud_label_text_scale(float scale)
    {
        world_hud_label_text_scale = std::clamp(scale, 0.5f, 3.0f);
    }
    void clear_world_hud_label_text_scale()
    {
        world_hud_label_text_scale.reset();
    }

    std::optional<float> world_hud_ping_label_text_scale{};
    float get_world_hud_ping_label_text_scale() const
    {
        return world_hud_ping_label_text_scale.value_or(1.0f);
    }
    void set_world_hud_ping_label_text_scale(float scale)
    {
        world_hud_ping_label_text_scale = std::clamp(scale, 0.5f, 3.0f);
    }
    void clear_world_hud_ping_label_text_scale()
    {
        world_hud_ping_label_text_scale.reset();
    }

    static constexpr int min_picmip = 1;
    static constexpr int max_picmip = 256;
    int picmip = 1; // d3d11 only
    void set_picmip(int value)
    {
        picmip = std::clamp(value, min_picmip, max_picmip);
    }

    static constexpr int detail_textures_off = 0;
    static constexpr int detail_textures_atx = 1;
    static constexpr int detail_textures_auto = 2;
    int detail_textures = detail_textures_atx; // d3d11 only
    void set_detail_textures(int value)
    {
        detail_textures = std::clamp(value, detail_textures_off, detail_textures_auto);
    }

    static constexpr int min_colorblind_mode = 0;
    static constexpr int max_colorblind_mode = 3;
    int colorblind_mode = 0;    // 0=off,1=protanopia,2=deuteranopia,3=tritanopia (d3d11 only)
    void set_colorblind_mode(int value)
    {
        colorblind_mode = std::clamp(value, min_colorblind_mode, max_colorblind_mode);
    }

    bool precache_rooms = true; // d3d11 only

    // outline rendering (d3d11 multiplayer)
    bool try_outlines = false;
    bool outlines_spectator = false;
    bool outlines_spectator_xray = true;
    bool try_outlines_team_xray = true;

    uint32_t outlines_color = 0xFF3232FF;         // red, opaque (RRGGBBAA)
    uint32_t outlines_color_team_r = 0xFF3232FF;   // 255, 50, 50, 255
    uint32_t outlines_color_team_b = 0x0096FFFF;   // 0, 150, 255, 255
    std::optional<uint32_t> outlines_color_enemy{};
    std::optional<uint32_t> outlines_color_team{};

    static constexpr int min_suppress_autoswitch_fire_wait = 0;
    static constexpr int max_suppress_autoswitch_fire_wait = 10000;
    int suppress_autoswitch_fire_wait = 0;
    void set_suppress_autoswitch_fire_wait(int value)
    {
        suppress_autoswitch_fire_wait =
            std::clamp(value, min_suppress_autoswitch_fire_wait, max_suppress_autoswitch_fire_wait);
    }

    std::string multiplayer_tracker = "rfgt.factionfiles.com";
    static constexpr size_t max_tracker_hostname_length = 63;
    void set_multiplayer_tracker(const std::string& tracker_hostname)
    {
        if (!tracker_hostname.empty() && tracker_hostname.length() <= max_tracker_hostname_length)
            multiplayer_tracker = tracker_hostname;
        else
            multiplayer_tracker = "rfgt.factionfiles.com";
    }
    // A listen server host is asked whatever this says.
    bool confirm_server_switch = true;
    bool server_browser_help_seen = false;
    bool server_browser_details = true;
    // Re-queries the server the browser looks at, and re-pings the list as the browser opens.
    bool server_browser_auto_refresh = true;
    // What Host Game starts each launch with; the rest of its setup is not kept between launches.
    std::string create_game_server_name; // empty: stock's unnamed server name
    std::string create_game_password; // empty: no password
    bool create_game_lan_only = false;

    // Bytes/s budget pre-1.5 servers scale their send rate to this client by (the `rate` command)
    unsigned client_rate = 200000u;

    // Client obj_update send rate on Alpine 1.5+ servers, and the 1.4 rate kept for older and stock servers
    // (stock sends 20/s). client_obj_update_send_interval_ms() picks one.
    static constexpr unsigned client_net_rate = 100u;
    static constexpr unsigned legacy_client_net_rate = 40u;

    // max_fps default is 120
    // Below this a frame limit only makes the game (and the menu used to undo it) unusable.
    static constexpr unsigned min_fps_limit = 10u;
    static constexpr unsigned max_fps_limit = 100000u;
    unsigned max_fps = 240u;
    void set_max_fps(unsigned fps_value)
    {
        max_fps = std::clamp(fps_value, min_fps_limit, max_fps_limit);
    }

    // Net rate tiers. Each tier's send interval is a whole number of ms that divides the server
    // frame at that tier's fps, so ticks are never truncated or bunched. sv_bandwidth cycles
    // through them; medium matches 1.4 (40 net updates/s at 80 fps).
    struct NetRateTier
    {
        const char* name;
        unsigned netfps;
        unsigned server_fps; // dedicated server fps: the send interval is two frames either way
    };
    static constexpr NetRateTier net_rate_tiers[] = {{"low", 20u, 40u}, {"medium", 40u, 80u}, {"high", 100u, 200u}};
    static constexpr size_t default_net_rate_tier = 1; // medium
    // Anything that is not exactly a tier is medium, the 1.4 rate
    static const NetRateTier& net_rate_tier(unsigned netfps)
    {
        const auto it = std::find_if(std::begin(net_rate_tiers), std::end(net_rate_tiers),
                                     [netfps](const NetRateTier& tier) { return tier.netfps == netfps; });
        return it != std::end(net_rate_tiers) ? *it : net_rate_tiers[default_net_rate_tier];
    }

    // Server send rate, always one of net_rate_tiers
    unsigned server_netfps = net_rate_tiers[default_net_rate_tier].netfps;
    const NetRateTier& server_net_rate_tier() const
    {
        return net_rate_tier(server_netfps);
    }
    // alpine_settings.ini stores the tier index (ServerBandwidth)
    int server_net_rate_tier_index() const
    {
        return static_cast<int>(&server_net_rate_tier() - net_rate_tiers);
    }
    void set_server_net_rate_tier_index(int index)
    {
        server_netfps = net_rate_tiers[std::clamp(index, 0, static_cast<int>(std::size(net_rate_tiers)) - 1)].netfps;
    }

    static constexpr int min_desired_handicap = 0;
    static constexpr int max_desired_handicap = 99;
    int desired_handicap = 0;
    void set_desired_handicap(int value)
    {
        desired_handicap = std::clamp(value, min_desired_handicap, max_desired_handicap);
    }

    static constexpr float max_control_point_height_scale = 1000.0f;
    static constexpr int min_control_point_segments = 3;
    static constexpr int max_control_point_segments = 256;

    float control_point_outline_height_scale = 5.0f;
    void set_control_point_outline_height_scale(float scale)
    {
        control_point_outline_height_scale = std::clamp(scale, 0.0f, max_control_point_height_scale);
    }

    int control_point_outline_segments = 32;
    void set_control_point_outline_segments(int segments)
    {
        control_point_outline_segments = std::clamp(segments, min_control_point_segments, max_control_point_segments);
    }

    int control_point_column_segments = 8;
    void set_control_point_column_segments(int segments)
    {
        control_point_column_segments = std::clamp(segments, min_control_point_segments, max_control_point_segments);
    }

    float control_point_column_height_scale = 1.0f;
    void set_control_point_column_height_scale(float scale)
    {
        control_point_column_height_scale = std::clamp(scale, 0.0f, max_control_point_height_scale);
    }

    bool rendering_enabled = true;
    bool sound_enabled = true;
    bool background_mouse = false;
    bool dbg_bot = false;

    // entity shadow settings
    bool shadow_corpses = true;
    bool shadow_items = true;
    static constexpr int min_shadow_distance = 0;
    static constexpr int max_shadow_distance = 5;
    int shadow_distance = 3; // 0=lowest, 1=low, 2=medium, 3=high, 4=very_high, 5=maximum
    void set_shadow_distance(int value)
    {
        shadow_distance = std::clamp(value, min_shadow_distance, max_shadow_distance);
    }
    static constexpr int min_shadow_quality = 0;
    static constexpr int max_shadow_quality = 5;
    int shadow_quality = 3; // 0=lowest(blob), 1=low, 2=medium, 3=high, 4=very_high, 5=maximum
    void set_shadow_quality(int value)
    {
        shadow_quality = std::clamp(value, min_shadow_quality, max_shadow_quality);
    }
    static constexpr int min_shadow_frame_lag = 1;
    static constexpr int max_shadow_frame_lag = 30;
    int shadow_frame_lag = 1; // 1=every frame (default), 2-30=refresh every N frames
    void set_shadow_frame_lag(int value)
    {
        shadow_frame_lag = std::clamp(value, min_shadow_frame_lag, max_shadow_frame_lag);
    }
};

struct FpsCounterState
{
    int last_window_ms = -1;
    float display_fps = 0.0f;
    int accumulated_frames = 0;
    float accumulated_time = 0.0f;
    rf::TimestampRealtime window_timer;
};

extern AlpineGameSettings g_alpine_game_config;
std::optional<uint32_t> parse_hex_color_string(const std::string& value);
std::string format_hex_color_string(uint32_t color);
std::tuple<float, float, float, float> extract_normalized_color_components(uint32_t color);
void initialize_alpine_core_config();
void alpine_core_config_save();
void set_big_hud(bool is_big);
void update_scope_sensitivity();
void update_scanner_sensitivity();
void recalc_mesh_static_lighting();
void apply_show_enemy_bullets();
void apply_console_history_setting();
void apply_console_color_setting();
void build_time_left_string_format();
void gr_update_texture_filtering();
void set_play_sound_events_volume_scale();
void apply_entity_sim_distance();
void gr_d3d_update_vsync();
bool is_d3d11();
void resolve_scan_code_conflicts(rf::ControlConfig& config);
void resolve_mouse_button_conflicts(rf::ControlConfig& config);
