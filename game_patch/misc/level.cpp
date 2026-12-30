#include <cmath>
#include <xlog/xlog.h>
#include <patch_common/AsmOpcodes.h>
#include <patch_common/AsmWriter.h>
#include <patch_common/CallHook.h>
#include <patch_common/CodeInjection.h>
#include <patch_common/FunHook.h>
#include "../os/console.h"
#include "../rf/multi.h"
#include "../rf/level.h"
#include "../rf/math/ix.h"
#include "../rf/file/file.h"
#include "../rf/mover.h"
#include "level.h"
#include "alpine_terrain.h"
#include "alpine_terrain_decorations.h"
#include "misc.h"
#include "player.h"
#include "../multi/payload.h"
#include "../multi/server.h"
#include "../multi/vehicles/vehicle_physics.h"
#include "../multi/vehicles/vehicle_headlights.h"
#include "../object/alpine_corona.h"
#include "../object/alpine_bag.h"
#include "../object/alpine_projection_camera.h"
#include "../object/alpine_rope.h"
#include "../object/alpine_dir_light.h"
#include "../object/alpine_waypoint_helper.h"
#include "../object/mover.h"
#include "../hud/hud_world.h"
#include "../hud/minimap.h"
#include "../sound/ambience_region.h"
#include "../sound/sound.h"
#include "../graphics/af_lightmap.h"
#include "../graphics/d3d11/gr_d3d11_hooks.h"
#include "../graphics/weather.h"
#include "../graphics/planar_reflections.h"
#include "../graphics/reflection_probes.h"
#include "../graphics/scene_capture.h"
#include "../multi/multi.h"
#include "../ui/menu_scene.h"

static std::vector<GasRegionInfo> g_gas_regions;
static std::vector<GasRegionTransition> g_gas_region_transitions;

struct ClimbRegionEntry {
    rf::ClimbRegion* region;
    int32_t uid;
};
static std::vector<ClimbRegionEntry> g_climb_regions;
static std::vector<rf::ClimbRegion*> g_disabled_climb_regions;

// The fog near clip the level file sets; Set_Fog_Far_Clip can move the far clip below it and back
static float g_level_fog_near_clip = 0.0f;

CodeInjection level_read_data_check_restore_status_patch{
    0x00461195,
    [](auto& regs) {
        // check if sr_load_level_state is successful
        if (regs.eax != 0)
            return;
        // check if this is auto-load when changing level
        const char* save_filename = regs.edi;
        if (!std::strcmp(save_filename, "auto.svl"))
            return;
        // manual load failed
        xlog::error("Restoring game state failed");
        char* error_info = *reinterpret_cast<char**>(regs.esp + 0x2B0 + 0xC);
        std::strcpy(error_info, "Save file is corrupted");
        // return to level_read_data failure path
        regs.eip = 0x004608CC;
    },
};

CodeInjection level_read_moving_group_travel_time_patch{
    0x00463BF3,
    [](auto& regs) {
        if (AlpineLevelProperties::instance().legacy_movers) {
            rf::MoverCreateInfo* mci = regs.edx;
            // "Force Orient" on translating movers crashes the stock game, so remove it if set just to avoid the crash
            // In Alpine mode, this is fixed so it works properly so the flag shouldn't be removed
            if (!mci->rotate_in_place) {
                mci->force_orient = false;
            }
            return; // legacy behaviour
        }
        else {
            rf::MoverCreateInfo* mci = regs.edx;
            // if "Use Travel Time As Velocity" is used, allow accel/decel values to exceed travel time
            if (!mci->time_is_velocity) {
                for (int i = 0; i < mci->keyframes.size(); ++i) {
                    if (auto kf = mci->keyframes.at(i)) {
                        const float sum_ramp_times = kf->ramp_up_time_seconds + kf->ramp_down_time_seconds;
                        kf->forward_time_seconds = std::max(kf->forward_time_seconds, sum_ramp_times);
                        kf->reverse_time_seconds = std::max(kf->reverse_time_seconds, sum_ramp_times);
                    }
                }
            }
            // "Start Moving Backward" doesn't behave correctly for rotating movers, and it's not necessary
            if (mci->rotate_in_place) {
                mci->is_moving_backwards = false;
            }
        }
    }
};

CodeInjection level_read_moving_group_lift_patch{
    0x00463B35,
    [](auto& regs) {
        if (AlpineLevelProperties::instance().legacy_movers) {
            return; // legacy behaviour
        }
        else {
            regs.eip = 0x00463B3D;
        }
    }
};

CallHook<void(rf::Vector3*, float, float, float, float, bool, int, int)> level_read_geometry_header_light_add_directional_hook{
    0x004619E1,
    [](rf::Vector3 *dir, float intensity, float r, float g, float b, bool is_dynamic, int casts_shadow, int dropoff_type) {
        if (rf::gr::lighting_enabled()) {
            level_read_geometry_header_light_add_directional_hook.call_target(dir, intensity, r, g, b, is_dynamic, casts_shadow, dropoff_type);
        }
    },
};

CodeInjection level_load_init_patch{
    0x00460860,
    []() {
        AlpineLevelProperties::instance() = {};
        DashLevelProps::instance() = {};
        g_level_fog_near_clip = 0.0f;
        alpine_mesh_clear_state();
        alpine_corona_clear_state();
        alpine_bag_clear_state();
        vehicle_factory_clear_state();
        alpine_projection_camera_clear_state();
        alpine_rope_clear_state();
        alpine_dir_light_clear_state();
        alpine_waypoint_helper_clear_state();
        alpine_terrain_decorations_clear_state();
        alpine_terrain_clear_state();
        gr::d3d11::release_terrain_gpu();
        gas_region_clear_state();
        climb_region_clear_state();
        weather_clear_regions();
        ambience_region_clear_state();
        minimap_level_reset();
        af_lightmap_level_reset();
        projector_clear_all();
        alpine_mover_clear_hold_open();
        alpine_mover_path_clear_state();
        hud_world_level_unload();
        set_headlamp_toggle_enabled(AlpineLevelProperties::instance().starts_with_headlamp);
    },
};

void level_shutdown()
{
    climb_region_clear_state();
    weather_clear_regions();
    ambience_region_clear_state();
    af_lightmap_level_reset();
    projector_clear_all();
    alpine_rope_clear_state();
    alpine_dir_light_clear_state();
    alpine_waypoint_helper_clear_state();
    alpine_terrain_decorations_clear_state();
    alpine_terrain_clear_state();
    gr::d3d11::release_terrain_gpu();
    alpine_mesh_free_collision_proxies();
    vehicle_headlights_clear();
    vehicle_physics_level_reset(); // the Bullet world keys on GRoom*, so it goes before the rooms
    snd_level_looping_reset(); // the stock close that follows stops every channel, so nothing still plays the loop
    payload_level_close();
}

// Reached from quit-to-menu and leaving for the multiplayer menu (via game_shutdown), the
// level to level transition, a failed load, and game exit — always before the engine
// releases the level's bitmaps and while the renderer is still up.
FunHook<void()> level_close_hook{
    0x0045C880,
    [] {
        menu_scene_on_level_closed();
        level_shutdown();
        level_close_hook.call_target();
    },
};

CodeInjection level_load_chunk_patch{
    0x00460912,
    [](auto& regs) {
        int chunk_id = regs.eax;
        rf::File& file = addr_as_ref<rf::File>(regs.esp + 0x2B0 - 0x278);
        auto chunk_len = addr_as_ref<std::size_t>(regs.esp + 0x2B0 - 0x2A0);

        if (chunk_id == stock_lightmaps_chunk_id) {
            af_lightmap_note_stock_lightmaps();
        }

        // handling for alpine level props chunk
        if (chunk_id == alpine_props_chunk_id) {
            AlpineLevelProperties::instance().deserialize(file, chunk_len);
            set_headlamp_toggle_enabled(AlpineLevelProperties::instance().starts_with_headlamp);
            // Refused the way an unsupported version is: the string lands in level_load's error buffer
            // and the failure path unwinds. The props chunk precedes every alpine object chunk.
            if (level_refused_without_d3d11(AlpineLevelProperties::instance().require_d3d11,
                                            rf::is_dedicated_server, is_headless_mode(),
                                            g_game_config.renderer == GameConfig::Renderer::d3d11)) {
                char* error_info = *reinterpret_cast<char**>(regs.esp + 0x2B0 + 0xC);
                std::strcpy(error_info, "This level requires the D3D11 renderer");
                regs.eip = 0x004608CC;
                return;
            }
            regs.eip = 0x004608EF; // loop back to begin next chunk
        }

        // handling for alpine mesh objects chunk
        if (chunk_id == alpine_mesh_chunk_id) {
            xlog::debug("[Level] Loading alpine mesh chunk: len={}", chunk_len);
            alpine_mesh_load_chunk(file, chunk_len, file.get_version());
            regs.eip = 0x004608EF;
        }

        // handling for alpine corona objects chunk
        if (chunk_id == alpine_corona_chunk_id) {
            xlog::debug("[Level] Loading alpine corona chunk: len={}", chunk_len);
            alpine_corona_load_chunk(file, chunk_len);
            regs.eip = 0x004608EF;
        }

        // handling for alpine bag objects chunk
        if (chunk_id == alpine_bag_chunk_id) {
            xlog::debug("[Level] Loading alpine bag chunk: len={}", chunk_len);
            alpine_bag_load_chunk(file, chunk_len);
            regs.eip = 0x004608EF;
        }

        // handling for alpine weather region objects chunk
        if (chunk_id == alpine_weather_region_chunk_id) {
            xlog::debug("[Level] Loading alpine weather region chunk: len={}", chunk_len);
            weather_load_chunk(file, chunk_len);
            regs.eip = 0x004608EF;
        }

        // handling for alpine vehicle factory objects chunk
        if (chunk_id == alpine_vehicle_factory_chunk_id) {
            xlog::debug("[Level] Loading alpine vehicle factory chunk: len={}", chunk_len);
            vehicle_factory_load_chunk(file, chunk_len);
            regs.eip = 0x004608EF;
        }

        // handling for alpine projection camera objects chunk
        if (chunk_id == alpine_projection_camera_chunk_id) {
            xlog::debug("[Level] Loading alpine projection camera chunk: len={}", chunk_len);
            alpine_projection_camera_load_chunk(file, chunk_len);
            regs.eip = 0x004608EF;
        }

        // handling for alpine rope objects chunk
        if (chunk_id == alpine_rope_emitter_chunk_id) {
            xlog::debug("[Level] Loading alpine rope chunk: len={}", chunk_len);
            alpine_rope_load_chunk(file, chunk_len);
            regs.eip = 0x004608EF;
        }

        // handling for alpine terrain chunk
        if (chunk_id == alpine_terrain_chunk_id) {
            xlog::debug("[Level] Loading alpine terrain chunk: len={}", chunk_len);
            alpine_terrain_load_chunk(file, chunk_len);
            regs.eip = 0x004608EF;
        }

        // handling for alpine directional light objects chunk
        if (chunk_id == alpine_directional_light_chunk_id) {
            xlog::debug("[Level] Loading alpine directional light chunk: len={}", chunk_len);
            alpine_dir_light_load_chunk(file, chunk_len, file.get_version());
            regs.eip = 0x004608EF;
        }

        if (chunk_id == alpine_waypoint_helper_chunk_id) {
            xlog::debug("[Level] Loading alpine waypoint helper chunk: len={}", chunk_len);
            alpine_waypoint_helper_load_chunk(file, chunk_len);
            regs.eip = 0x004608EF;
        }

        if (chunk_id == alpine_ambience_region_chunk_id) {
            xlog::debug("[Level] Loading alpine ambience region chunk: len={}", chunk_len);
            ambience_region_load_chunk(file, chunk_len);
            regs.eip = 0x004608EF;
        }

        if (chunk_id == alpine_mover_path_chunk_id) {
            xlog::debug("[Level] Loading alpine mover path chunk: len={}", chunk_len);
            if (file.check_version(306)) {
                alpine_mover_path_load_chunk(file, chunk_len);
            }
            else {
                file.seek(chunk_len, rf::File::seek_cur);
            }
            regs.eip = 0x004608EF;
        }

        if (chunk_id == alpine_liquid_reflection_chunk_id) {
            xlog::debug("[Level] Loading alpine liquid reflection chunk: len={}", chunk_len);
            planar_reflections_load_liquid_chunk(file, chunk_len);
            regs.eip = 0x004608EF;
        }

        if (chunk_id == alpine_reflection_probe_chunk_id) {
            xlog::debug("[Level] Loading alpine reflection probe chunk: len={}", chunk_len);
            reflection_probes_load_chunk(file, chunk_len);
            regs.eip = 0x004608EF;
        }

        // handling for dash faction level props chunk, safe up to v1
        if (chunk_id == dash_level_props_chunk_id) {
            auto version = file.read<std::uint32_t>();
            if (version == 1) {
                DashLevelProps::instance().deserialize(file);
            } else {
                file.seek(chunk_len - 4, rf::File::seek_cur);
            }
            regs.eip = 0x004608EF;
        }
    },
};

// After the geometry section is read, cursor just past the surface records the bake fingerprinted.
// Terrains resolve here, before the object chunks whose clutter samples their light.
CodeInjection level_read_geometry_fingerprint_patch{
    0x00460C6A,
    [](auto& regs) {
        auto& file = addr_as_ref<rf::File>(regs.esp + 0x2B0 - 0x278);
        af_lightmap_init_synthesized_page();
        af_lightmap_capture_surface_fingerprint(file);
        alpine_terrain_resolve_rooms();
    },
};

// "ADD ESP,0xC; MOV ECX,ESI; MOV EDI,EAX" right after the movers section reads a mover's solid:
// EAX = the solid, EBX = the mover uid, ESI = the memory VFile, its cursor just past the surface records.
CodeInjection level_read_mover_solid_patch{
    0x00463CC7,
    [](auto& regs) {
        af_lightmap_capture_mover(static_cast<int>(regs.ebx),
                                  reinterpret_cast<rf::GSolid*>(static_cast<uintptr_t>(regs.eax)),
                                  addr_as_ref<rf::VFile>(regs.esi));
    },
};

// "CMP EAX,0x2000", the head of the second chunk dispatcher. Everything written after the
// geometry section, the alpine lightmaps included, arrives here rather than at 0x00460912.
CodeInjection level_load_post_geometry_chunk_patch{
    0x00460D5E,
    [](auto& regs) {
        int chunk_id = regs.eax;
        rf::File& file = addr_as_ref<rf::File>(regs.esp + 0x2B0 - 0x278);
        auto chunk_len = addr_as_ref<std::size_t>(regs.esp + 0x2B0 - 0x2A0);

        if (chunk_id == alpine_lightmaps_chunk_id) {
            xlog::debug("[Level] Loading alpine lightmaps chunk: len={}", chunk_len);
            af_lightmap_load_chunk(file, chunk_len);
            regs.eip = 0x00460D3B; // loop back to begin next chunk
        }
    },
};

FunHook<void(rf::File*)> level_read_mp_respawns_hook{
    0x00462B20,
    [] (rf::File* const file) {
        rf::Vector3 pos{};
        rf::Matrix3 orient{};
        rf::String script_name{};

        const int count = file->read_int(0, 0);

        for (int j = 0; j < count; ++j) {
            [[maybe_unused]]
            const int uid = file->read_int(0, 0);
            file->read_vector(&pos, 0, &rf::file_default_vector);
            file->read_matrix(&orient, 0, &rf::file_default_matrix);
            file->read_string(&script_name, 0, 0);

            if (file->get_version() < 67) {
                rf::String unused{};
                file->read_string(&unused, 0, 0);
            }

            [[maybe_unused]]
            const bool unk1 = file->read_bool(0, true);
            [[maybe_unused]]
            const int team = file->read_int(0, 0);
            const bool red = file->read_bool(172, true);
            const bool blue = file->read_bool(172, true);
            [[maybe_unused]]
            const bool bot = file->read_bool(172, false);

            // xlog::warn(
            //     "[{}] uid={} name='{}' unk1={} team={} red={} blue={} bot={} pos=({}, {}, {})",
            //     j,
            //     uid,
            //     script_name.c_str(),
            //     unk1,
            //     team,
            //     red,
            //     blue,
            //     bot,
            //     pos.x,
            //     pos.y,
            //     pos.z
            // );

            multi_create_alpine_respawn_point(
                uid,
                script_name.c_str(),
                pos,
                orient,
                red,
                blue,
                true
            );
        }
    },
};

// gr_fog_set (0x0050E020) keeps the previous near/far pair when near > far, so fog would stop following the level.
// Below RFL 306 the near clip has no effect, and stock behaviour stays as it is.
void level_sanitize_fog_near_clip()
{
    if (!level_rfl_version_at_least(306)) {
        return;
    }
    const float near_clip = g_level_fog_near_clip;
    const float far_clip = rf::level.distance_fog_far_clip;
    const bool usable = near_clip == 0.0f
        || (std::isfinite(near_clip) && near_clip > 0.0f && (!(far_clip > 0.0f) || near_clip < far_clip));
    rf::level.distance_fog_near_clip = usable ? near_clip : 0.0f;
}

CallHook<void(rf::File*)> level_read_geometry_header_hook{
    0x00460943,
    [](rf::File* file) {
        level_read_geometry_header_hook.call_target(file);
        g_level_fog_near_clip = rf::level.distance_fog_near_clip;
        level_sanitize_fog_near_clip();
        if (rf::level.distance_fog_near_clip != g_level_fog_near_clip) {
            xlog::warn("[Level] Fog near clip {} is not below the far clip {}, using 0", g_level_fog_near_clip,
                       rf::level.distance_fog_far_clip);
        }
    },
};

CodeInjection level_load_hardness_zero_patch{
    0x00461920,
    [](auto& regs) {
        // Injection point is only run if hardness loaded from file is 0
        // Note: Cannot use rfl_version_minimum(304) here because LEVEL_LOADED flag is not yet set
        if (rf::level.version >= 304) {
            // Skip hardness being forced to 55
            regs.eip = 0x0046192A;
        }
    },
};

FunHook<void(rf::File*)> gas_region_load_hook{
    0x00462CA0,
    [](rf::File* file) {
        if (rf::level.version < 304) {
            gas_region_load_hook.call_target(file);
            return;
        }

        int count = file->read_int(0, 0);
        if (count <= 0) return;
        if (count > 10000) count = 10000;

        xlog::debug("[GasRegion] Loading {} gas region(s)", count);
        g_gas_regions.reserve(count);

        for (int i = 0; i < count; i++) {
            GasRegionInfo info;
            rf::String tmp_str;

            info.uid = file->read_int(0, 0);
            // class_name (discard)
            file->read_string(&tmp_str, 0, nullptr);
            // pos
            file->read_vector(&info.pos, 0, &rf::file_default_vector);
            // orient
            file->read_matrix(&info.orient, 0, &rf::file_default_matrix);
            // script_name (discard)
            file->read_string(&tmp_str, 0, nullptr);
            // hidden_in_editor (discard)
            file->read_bool(0, true);
            // shape
            info.shape = file->read_int(0, 0);
            // shape-conditional dimensions
            if (info.shape == 1) { // sphere
                info.radius = file->read_float(0, 0.0f);
            } else if (info.shape == 2) { // box
                info.height = file->read_float(0, 0.0f);
                info.width = file->read_float(0, 0.0f);
                info.depth = file->read_float(0, 0.0f);
            }
            // color (RGBA, 4 bytes)
            file->read(&info.color, 4);
            // density
            info.density = file->read_float(0, 0.0f);

            g_gas_regions.push_back(std::move(info));
        }
    },
};

void gas_region_clear_state()
{
    g_gas_regions.clear();
    g_gas_region_transitions.clear();
}

// Runs inside the stock climbing region chunk loader.
CodeInjection climb_region_load_uid_patch{
    0x00462EAF,
    [](auto& regs) {
        rf::ClimbRegion* region = regs.edi;
        if (region) {
            g_climb_regions.push_back({region, static_cast<int32_t>(regs.eax)});
        }
    },
};

// Faithful reimplementation of the stock query.
FunHook<rf::ClimbRegion*(rf::Vector3*)> level_point_in_climb_region_hook{
    0x0045CCA0,
    [](rf::Vector3* point) -> rf::ClimbRegion* {
        for (int i = 0; i < rf::level.ladders.size(); ++i) {
            rf::ClimbRegion* region = rf::level.ladders[i];
            if (!region) {
                continue;
            }
            if (!g_disabled_climb_regions.empty() &&
                std::find(g_disabled_climb_regions.begin(), g_disabled_climb_regions.end(), region) !=
                    g_disabled_climb_regions.end()) {
                continue;
            }
            if (rf::ix_point_in_box_oriented(*point, region->pos, region->orient, region->extents)) {
                return region;
            }
        }
        return nullptr;
    },
};

void climb_region_clear_state()
{
    g_climb_regions.clear();
    g_disabled_climb_regions.clear();
}

rf::ClimbRegion* climb_region_get_by_uid(int uid)
{
    for (const auto& entry : g_climb_regions) {
        if (entry.uid == uid) return entry.region;
    }
    return nullptr;
}

void climb_region_set_enabled(int uid, bool enabled)
{
    auto* region = climb_region_get_by_uid(uid);
    if (!region) return;

    auto it = std::find(g_disabled_climb_regions.begin(), g_disabled_climb_regions.end(), region);
    if (enabled) {
        if (it != g_disabled_climb_regions.end()) {
            g_disabled_climb_regions.erase(it);
        }
    }
    else if (it == g_disabled_climb_regions.end()) {
        g_disabled_climb_regions.push_back(region);
    }
}

const std::vector<GasRegionInfo>& gas_region_get_all()
{
    return g_gas_regions;
}

GasRegionInfo* gas_region_get_by_uid(int uid)
{
    for (auto& region : g_gas_regions) {
        if (region.uid == uid) return &region;
    }
    return nullptr;
}


void gas_region_add_modify_transition(int32_t region_uid, rf::Color target_color, float target_density, float duration_sec)
{
    auto* region = gas_region_get_by_uid(region_uid);
    if (!region) return;

    // Remove any existing transition for this region that has modify
    std::erase_if(g_gas_region_transitions, [&](const GasRegionTransition& t) {
        return t.region_uid == region_uid && t.has_modify;
    });

    GasRegionTransition transition;
    transition.region_uid = region_uid;
    transition.has_modify = true;
    transition.start_color = region->color;
    transition.target_color = target_color;
    transition.start_density = region->density;
    transition.target_density = target_density;
    transition.timer.set_sec(duration_sec);
    g_gas_region_transitions.push_back(std::move(transition));
}

void gas_region_add_resize_transition(int32_t region_uid, int target_shape, float target_radius,
                                       float target_height, float target_width, float target_depth, float duration_sec)
{
    auto* region = gas_region_get_by_uid(region_uid);
    if (!region) return;

    // Remove any existing transition for this region that has resize
    std::erase_if(g_gas_region_transitions, [&](const GasRegionTransition& t) {
        return t.region_uid == region_uid && t.has_resize;
    });

    GasRegionTransition transition;
    transition.region_uid = region_uid;
    transition.has_resize = true;
    transition.target_shape = target_shape;
    transition.start_radius = region->radius;
    transition.target_radius = target_radius;
    transition.start_height = region->height;
    transition.target_height = target_height;
    transition.start_width = region->width;
    transition.target_width = target_width;
    transition.start_depth = region->depth;
    transition.target_depth = target_depth;
    transition.timer.set_sec(duration_sec);

    // Set the shape immediately
    region->shape = target_shape;

    g_gas_region_transitions.push_back(std::move(transition));
}

void gas_region_transition_do_frame()
{
    auto it = g_gas_region_transitions.begin();
    while (it != g_gas_region_transitions.end()) {
        auto* region = gas_region_get_by_uid(it->region_uid);
        if (!region) {
            it = g_gas_region_transitions.erase(it);
            continue;
        }

        float t = it->timer.elapsed_frac();
        bool finished = it->timer.elapsed();

        if (it->has_modify) {
            if (finished) {
                region->color = it->target_color;
                region->density = it->target_density;
            }
            else {
                region->color = rf::Color::lerp(it->start_color, it->target_color, t);
                region->density = std::lerp(it->start_density, it->target_density, t);
            }
        }

        if (it->has_resize) {
            if (finished) {
                region->radius = it->target_radius;
                region->height = it->target_height;
                region->width = it->target_width;
                region->depth = it->target_depth;
            }
            else {
                region->radius = std::lerp(it->start_radius, it->target_radius, t);
                region->height = std::lerp(it->start_height, it->target_height, t);
                region->width = std::lerp(it->start_width, it->target_width, t);
                region->depth = std::lerp(it->start_depth, it->target_depth, t);
            }
        }

        if (finished) {
            it = g_gas_region_transitions.erase(it);
        }
        else {
            ++it;
        }
    }
}

void level_apply_patch()
{
    // Add checking if restoring game state from save file failed during level loading
    level_read_data_check_restore_status_patch.install();

    // Fix impossible mover timing values and allow lift type movers
    level_read_moving_group_travel_time_patch.install();
    level_read_moving_group_lift_patch.install();

    // Fix dedicated server crash when loading level that uses directional light
    level_read_geometry_header_light_add_directional_hook.install();

    // Load new rfl chunks
    level_load_init_patch.install();
    level_load_chunk_patch.install();
    level_read_geometry_fingerprint_patch.install();
    level_read_mover_solid_patch.install();
    level_load_post_geometry_chunk_patch.install();

    // Release level scoped module state when the engine tears the level down
    level_close_hook.install();

    // Load MP respawns
    level_read_mp_respawns_hook.install();

    // Allow level hardness 0 for version 304+ levels
    level_load_hardness_zero_patch.install();

    // Fog near clip at or past the far clip in 306+ levels
    level_read_geometry_header_hook.install();

    // Hook stock gas region loader to capture gas region data for volumetric fog
    gas_region_load_hook.install();

    // Climbing region uid capture and the Climbing_Region_State disable check
    climb_region_load_uid_patch.install();
    level_point_in_climb_region_hook.install();

    alpine_terrain_decorations_apply_patch();
}
