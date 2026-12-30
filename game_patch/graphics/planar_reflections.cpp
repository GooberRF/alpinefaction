#include <algorithm>
#include <cmath>
#include <functional>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>
#include <common/alpine_liquid_reflection.h>
#include <common/gr_d3d11/gr_d3d11_context.h>
#include <patch_common/CallHook.h>
#include <xlog/xlog.h>
#include "../bmpman/atx.h"
#include "../misc/alpine_settings.h"
#include "../misc/alpine_terrain.h"
#include "../misc/level.h"
#include "../misc/misc.h"
#include "../misc/settings_registry.h"
#include "../object/object.h"
#include "../os/console.h"
#include "../rf/bmpman.h"
#include "../rf/file/file.h"
#include "../rf/geometry.h"
#include "../rf/gr/gr.h"
#include "../rf/level.h"
#include "../rf/math/matrix.h"
#include "../rf/math/plane.h"
#include "../rf/math/vector.h"
#include "../rf/misc.h"
#include "../rf/os/timestamp.h"
#include "../rf/player/camera.h"
#include "../rf/player/player.h"
#include "d3d11/gr_d3d11_hooks.h"
#include "gr.h"
#include "material_map_cache.h"
#include "planar_reflections.h"
#include "reflection_probes.h"
#include "scene_capture.h"

// Planes farther than this from the eye don't reflect; from the start of the fade on they reflect ever less
static constexpr float reflection_reach = 60.0f;
static constexpr float reflection_fade_start = 45.0f;
// Faces are on one plane when their vertices are this close to it and their normals agree
static constexpr float coplanar_distance = 0.01f;
static constexpr float coplanar_normal_dot = 0.9999f;
// An eye closer to the plane than this sees nothing of it
static constexpr float min_eye_distance = 0.01f;
// A liquid's reflection fades out as the eye comes down to the surface from this height, as nothing reflects below it
static constexpr float waterline_fade_height = 0.35f;
// How much a plane that got a pass last frame is preferred, so two alike don't take turns
static constexpr float kept_plane_preference = 1.25f;
// Older levels can't say what reflects
static constexpr int first_reflecting_level_version = 307;
// Passes for liquids in a frame, on top of those for faces
static constexpr std::size_t max_liquid_passes = 2;
// The mirror image goes on this far below a liquid's surface, for waves at its edges to reach into.
// liquid_reflect_max_shift in standard_ps.hlsl
static constexpr float liquid_clip_depth = 0.3f;
// A liquid shares the pass of another surface in its plane if the pass shows its room through at least this much of
// what the view does
static constexpr float shared_pass_coverage = 0.9f;
// A render target that no view has needed for this long is freed
static constexpr int unused_target_ms = 5000;
// Liquids are numbered from here, planes of faces from 0
static constexpr int first_liquid_plane = 1 << 20;

namespace
{
    // What a plane's reflecting faces in one normal room, those of its detail rooms included, take up
    struct PlaneSurface
    {
        rf::GRoom* room;
        rf::Vector3 bbox_min;
        rf::Vector3 bbox_max;
    };

    struct ReflectingPlane
    {
        rf::Plane plane;
        std::vector<PlaneSurface> surfaces;
        std::vector<int> textures;
        bool drawn = false; // in the last view
    };

    struct LiquidSurface
    {
        rf::GRoom* room;
        std::optional<PlaneSurface> built; // its faces, where the engine last built them
        float built_y;
        float built_depth;
        bool drawn = false; // in the last view
    };

    struct ReflectionCandidate
    {
        int plane;
        rf::GRoom* room; // where most of it shows
        float score;
        float fade;
    };

    struct LiquidCandidate
    {
        int liquid;
        PlaneSurface surface;
        float coverage;
        float score;
        float fade;
    };

    struct ReflectionTarget
    {
        int bm;
        rf::TimestampRealtime unused; // elapsed when no view needs it anymore
    };
}

// By plane number. Planes stay when their faces go, as render caches hold their numbers.
static std::vector<ReflectingPlane> g_planes;
static std::vector<LiquidSurface> g_liquids;
static std::unordered_map<int, alpine_liquid_reflection::Mode> g_liquid_modes; // by room uid
static bool g_surfaces_stale = true;
static std::vector<ReflectionTarget> g_targets; // a frame uses them from the first on
static int g_target_w = 0;
static int g_target_h = 0;
static MaterialMapCache<float> g_strengths;

static std::optional<float> resolve_strength(int bm, bool& cacheable)
{
    const rf::bm::BitmapEntry* entry = material_map_atx_entry(bm, cacheable);
    const AtxSpec::Reflect* atx = entry ? atx_reflect(*entry) : nullptr;
    if (!atx) {
        return ATX_DEFAULT_REFLECT_STRENGTH;
    }
    return atx->enabled ? atx->strength.value_or(ATX_DEFAULT_REFLECT_STRENGTH) : 0.0f;
}

float planar_reflections_strength(int bm_handle)
{
    return g_strengths.find(bm_handle, resolve_strength).value_or(0.0f);
}

static bool face_reflects(const rf::GFace& face)
{
    const rf::GFaceAttributes& attr = face.attributes;
    return attr.is_mirrored() && !attr.is_liquid() && !attr.is_show_sky() && !attr.is_invisible() && !attr.is_portal()
        && face.edge_loop && level_rfl_version_at_least(first_reflecting_level_version);
}

// Terrain chunks draw such faces with the terrain shader, which shows no reflections
static bool face_is_terrain(const rf::GFace& face)
{
    return face.attributes.surface_index < 0 && !face.attributes.is_see_thru()
        && alpine_terrain_is_chunk_room(face.which_room);
}

static bool face_is_on_plane(const rf::GFace& face, const rf::Plane& plane)
{
    if (face.plane.normal.dot_prod(plane.normal) < coplanar_normal_dot) {
        return false;
    }
    int count = 0;
    for (const rf::GFaceVertex* fv = face.edge_loop; fv && count < rf::max_face_vertices; ++count) {
        if (std::abs(plane.distance_to_point(fv->vertex->pos)) > coplanar_distance) {
            return false;
        }
        fv = fv->next;
        if (fv == face.edge_loop) {
            break;
        }
    }
    return true;
}

int planar_reflections_plane(const rf::GFace& face)
{
    if (!face_reflects(face) || face_is_terrain(face)) {
        return -1;
    }
    const auto it = std::ranges::find_if(g_planes, [&](const ReflectingPlane& p) {
        return face_is_on_plane(face, p.plane);
    });
    if (it != g_planes.end()) {
        return static_cast<int>(it - g_planes.begin());
    }
    g_planes.push_back({face.plane});
    g_surfaces_stale = true;
    return static_cast<int>(g_planes.size()) - 1;
}

static void extend_surface(PlaneSurface& surface, const rf::GFace& face)
{
    surface.bbox_min.x = std::min(surface.bbox_min.x, face.bounding_box_min.x);
    surface.bbox_min.y = std::min(surface.bbox_min.y, face.bounding_box_min.y);
    surface.bbox_min.z = std::min(surface.bbox_min.z, face.bounding_box_min.z);
    surface.bbox_max.x = std::max(surface.bbox_max.x, face.bounding_box_max.x);
    surface.bbox_max.y = std::max(surface.bbox_max.y, face.bounding_box_max.y);
    surface.bbox_max.z = std::max(surface.bbox_max.z, face.bounding_box_max.z);
}

static bool liquid_reflects(const rf::GRoom& room)
{
    if (!g_alpine_game_config.liquid_reflections_legacy
        && !level_rfl_version_at_least(first_reflecting_level_version)) {
        return false;
    }
    using Mode = alpine_liquid_reflection::Mode;
    const auto it = g_liquid_modes.find(room.uid);
    const Mode mode = it != g_liquid_modes.end() ? it->second : Mode::by_type;
    if (mode != Mode::by_type) {
        return mode == Mode::on;
    }
    return room.liquid_type == rf::LIQUID_WATER || room.liquid_type == rf::LIQUID_ACID;
}

static void find_built_surface(LiquidSurface& liquid)
{
    liquid.built.reset();
    liquid.built_depth = liquid.room->liquid_depth;
    for (const rf::GFace& face : liquid.room->face_list) {
        if (!face.attributes.is_liquid() || !face.edge_loop || std::abs(face.plane.normal.y) < coplanar_normal_dot) {
            continue;
        }
        if (!liquid.built) {
            liquid.built = PlaneSurface{liquid.room, face.bounding_box_min, face.bounding_box_max};
            liquid.built_y = -face.plane.offset / face.plane.normal.y;
        }
        else {
            extend_surface(*liquid.built, face);
        }
    }
    if (liquid.built) {
        liquid.built->bbox_min.y = liquid.built->bbox_max.y = liquid.built_y;
    }
}

// Where the liquid's surface is drawn, flat
static std::optional<PlaneSurface> liquid_surface_now(LiquidSurface& liquid)
{
    const rf::GRoom& room = *liquid.room;
    if (!room.contains_liquid) {
        return std::nullopt;
    }
    float y;
    if (liquid_depth_update_moving_surface_y(&room, y)) {
        if (y <= room.bbox_min.y || y >= room.bbox_max.y) {
            return std::nullopt;
        }
        return PlaneSurface{liquid.room, {room.bbox_min.x, y, room.bbox_min.z}, {room.bbox_max.x, y, room.bbox_max.z}};
    }
    if (liquid.built_depth != room.liquid_depth) {
        find_built_surface(liquid);
    }
    return liquid.built;
}

static void gather_surfaces(rf::GSolid* solid)
{
    g_liquids.clear();
    for (ReflectingPlane& p : g_planes) {
        p.surfaces.clear();
        p.textures.clear();
    }
    for (rf::GRoom* room : solid->all_rooms) {
        if (room->is_detail || room->is_sky) {
            continue;
        }
        if (room->contains_liquid) {
            find_built_surface(g_liquids.emplace_back(LiquidSurface{room}));
        }
        const auto add_faces = [room](rf::GRoom* from) {
            for (rf::GFace& face : from->face_list) {
                const int plane = planar_reflections_plane(face);
                if (plane < 0) {
                    continue;
                }
                ReflectingPlane& p = g_planes[plane];
                if (p.surfaces.empty() || p.surfaces.back().room != room) {
                    p.surfaces.push_back({room, face.bounding_box_min, face.bounding_box_max});
                }
                else {
                    extend_surface(p.surfaces.back(), face);
                }
                if (std::ranges::find(p.textures, face.attributes.bitmap_id) == p.textures.end()) {
                    p.textures.push_back(face.attributes.bitmap_id);
                }
            }
        };
        add_faces(room);
        for (rf::GRoom* detail_room : room->detail_rooms) {
            add_faces(detail_room);
        }
    }
    g_surfaces_stale = false;
    xlog::debug("Level has {} reflecting planes and {} liquid surfaces", g_planes.size(), g_liquids.size());
}

static float distance_to_box(const rf::Vector3& p, const rf::Vector3& mn, const rf::Vector3& mx)
{
    const rf::Vector3 nearest{std::clamp(p.x, mn.x, mx.x), std::clamp(p.y, mn.y, mx.y), std::clamp(p.z, mn.z, mx.z)};
    return (p - nearest).len();
}

// The part of the screen the surface can take up, given the portals its room is seen through
static float surface_coverage(const PlaneSurface& surface)
{
    const rf::GRoom& room = *surface.room;
    float left, top, right, bot;
    if (!room.visited_this_search || rf::gr::cull_bounding_box(surface.bbox_min, surface.bbox_max)
        || !rf::gr::project_bounding_box(surface.bbox_min, surface.bbox_max, &left, &top, &right, &bot)) {
        return 0.0f;
    }
    const float w = std::min(right, room.clip_wnd.right) - std::max(left, room.clip_wnd.left);
    const float h = std::min(bot, room.clip_wnd.bot) - std::max(top, room.clip_wnd.top);
    if (w <= 0.0f || h <= 0.0f) {
        return 0.0f;
    }
    return w * h / static_cast<float>(std::max(rf::gr::clip_width() * rf::gr::clip_height(), 1));
}

static float surface_score(float distance, float coverage, bool drawn)
{
    return (1.0f - distance / reflection_reach) * (0.25f + coverage) * (drawn ? kept_plane_preference : 1.0f);
}

static float distance_fade(float distance)
{
    return std::min((reflection_reach - distance) / (reflection_reach - reflection_fade_start), 1.0f);
}

static float waterline_fade(float eye_height)
{
    const float t = std::clamp(eye_height / waterline_fade_height, 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

// Lists the rooms the current view shows, once. The main view searches again.
static void search_rooms(rf::GSolid* solid, rf::GRoom* eye_room, bool& searched)
{
    if (!searched) {
        searched = true;
        rf::g_portal_camera_room = eye_room;
        rf::g_solid_collect_visible_rooms(solid, eye_room, 0);
    }
}

// The planes of faces worth a pass from the current view, best first
static std::vector<ReflectionCandidate> select_planes(rf::GSolid* solid, rf::GRoom* eye_room,
                                                      const rf::Vector3& eye_pos, bool& rooms_searched)
{
    std::vector<ReflectionCandidate> candidates;
    for (std::size_t i = 0; i < g_planes.size(); ++i) {
        const ReflectingPlane& p = g_planes[i];
        if (p.surfaces.empty() || p.plane.distance_to_point(eye_pos) < min_eye_distance
            || std::ranges::none_of(p.textures, [](int bm) { return planar_reflections_strength(bm) > 0.0f; })) {
            continue;
        }
        float distance = reflection_reach;
        float coverage = 0.0f;
        const PlaneSurface* shows_most = nullptr;
        for (const PlaneSurface& surface : p.surfaces) {
            const float surface_distance = distance_to_box(eye_pos, surface.bbox_min, surface.bbox_max);
            if (surface_distance >= reflection_reach) {
                continue;
            }
            search_rooms(solid, eye_room, rooms_searched);
            const float surface_part = surface_coverage(surface);
            if (surface_part <= 0.0f) {
                continue;
            }
            distance = std::min(distance, surface_distance);
            if (!shows_most || surface_part > coverage) {
                shows_most = &surface;
                coverage = surface_part;
            }
        }
        if (!shows_most) {
            continue;
        }
        candidates.push_back({static_cast<int>(i), shows_most->room, surface_score(distance, coverage, p.drawn),
                              distance_fade(distance)});
    }
    std::ranges::stable_sort(candidates, std::ranges::greater{}, &ReflectionCandidate::score);
    if (const auto limit = static_cast<std::size_t>(g_alpine_game_config.reflections); candidates.size() > limit) {
        candidates.resize(limit);
    }
    return candidates;
}

// The liquid surfaces worth a pass from the current view, best first
static std::vector<LiquidCandidate> select_liquids(rf::GSolid* solid, rf::GRoom* eye_room, const rf::Vector3& eye_pos,
                                                   bool& rooms_searched)
{
    std::vector<LiquidCandidate> candidates;
    for (std::size_t i = 0; i < g_liquids.size(); ++i) {
        LiquidSurface& liquid = g_liquids[i];
        if (!liquid_reflects(*liquid.room)) {
            continue;
        }
        const std::optional<PlaneSurface> surface = liquid_surface_now(liquid);
        if (!surface) {
            continue;
        }
        // The lower of the eye and the point that tells if the view is in the liquid
        const float eye_height = std::min(eye_pos.y, rf::gameplay_view_pos.y) - surface->bbox_max.y;
        if (eye_height < min_eye_distance) {
            continue;
        }
        const float distance = distance_to_box(eye_pos, surface->bbox_min, surface->bbox_max);
        if (distance >= reflection_reach) {
            continue;
        }
        search_rooms(solid, eye_room, rooms_searched);
        const float coverage = surface_coverage(*surface);
        if (coverage > 0.0f) {
            const float waterline = waterline_fade(eye_height);
            candidates.push_back({static_cast<int>(i), *surface, coverage,
                                  surface_score(distance, coverage, liquid.drawn) * waterline,
                                  distance_fade(distance) * waterline});
        }
    }
    std::ranges::stable_sort(candidates, std::ranges::greater{}, &LiquidCandidate::score);
    return candidates;
}

static bool surface_is_on_plane(const PlaneSurface& surface, const rf::Plane& plane)
{
    return plane.normal.y > coplanar_normal_dot
        && std::abs(plane.distance_to_point(surface.bbox_min)) <= coplanar_distance
        && std::abs(plane.distance_to_point(surface.bbox_max)) <= coplanar_distance;
}

static void release_last_target()
{
    const int bm = g_targets.back().bm;
    // Before another bitmap can get the handle
    rf::gr::mark_texture_dirty(bm);
    rf::bm::release(bm);
    g_targets.pop_back();
}

void planar_reflections_release_targets()
{
    while (!g_targets.empty()) {
        release_last_target();
    }
}

static void release_unused_targets()
{
    while (!g_targets.empty() && g_targets.back().unused.elapsed()) {
        release_last_target();
    }
}

static bool provide_targets(std::size_t count, int w, int h)
{
    if (w != g_target_w || h != g_target_h) {
        planar_reflections_release_targets();
        g_target_w = w;
        g_target_h = h;
    }
    while (g_targets.size() < count) {
        const int bm = rf::bm::create(rf::bm::FORMAT_RENDER_TARGET, w, h);
        if (bm < 0) {
            static bool warned = false;
            if (!warned) {
                warned = true;
                xlog::warn("Could not create a {}x{} render target for reflections", w, h);
            }
            return false;
        }
        g_targets.push_back({bm});
        g_targets.back().unused.set(unused_target_ms);
    }
    for (std::size_t i = 0; i < count; ++i) {
        g_targets[i].unused.set(unused_target_ms);
    }
    return true;
}

static rf::Vector3 mirror_direction(const rf::Vector3& v, const rf::Plane& plane)
{
    return v - plane.normal * (2.0f * v.dot_prod(plane.normal));
}

// Renders the mirror images the view that was just set up shows and sets that view up again.
static void render_reflections()
{
    gr::d3d11::set_plane_reflections({});
    release_unused_targets();
    rf::GSolid* const solid = rf::g_level_solid;
    rf::Player* const player = rf::render_player;
    const bool faces_reflect = g_alpine_game_config.reflections > 0;
    const bool liquids_reflect = g_alpine_game_config.liquid_reflections;
    if ((!faces_reflect && !liquids_reflect) || !solid || !player || !player->cam
        || player->fpgun_data.scanning_for_target || rf::gr::show_lightmaps) {
        return;
    }
    if (g_surfaces_stale) {
        gather_surfaces(solid);
    }
    if (g_planes.empty() && g_liquids.empty()) {
        return;
    }
    const rf::Vector3 eye_pos = rf::gr::eye_pos;
    const rf::Matrix3 eye_orient = rf::gr::eye_matrix;
    rf::GRoom* const eye_room = rf::camera_get_room(player->cam);
    // With the fog of a liquid
    if (eye_room && rf::point_in_liquid(eye_room, &rf::gameplay_view_pos)) {
        return;
    }
    bool rooms_searched = false;
    std::vector<ReflectionCandidate> chosen;
    if (faces_reflect) {
        chosen = select_planes(solid, eye_room, eye_pos, rooms_searched);
    }
    std::vector<LiquidCandidate> liquids;
    if (liquids_reflect) {
        liquids = select_liquids(solid, eye_room, eye_pos, rooms_searched);
    }
    for (ReflectingPlane& p : g_planes) {
        p.drawn = false;
    }
    for (LiquidSurface& liquid : g_liquids) {
        liquid.drawn = false;
    }
    if (chosen.empty() && liquids.empty()) {
        return;
    }

    const SceneView main_view = scene_capture_save_view();
    const int w = std::max((main_view.clip_w + 1) / 2, 1);
    const int h = std::max((main_view.clip_h + 1) / 2, 1);
    if (!provide_targets(chosen.size() + std::min(liquids.size(), max_liquid_passes), w, h)) {
        return;
    }
    const rf::Color background = rf::gr::screen.fog_mode ? rf::gr::screen.fog_color : rf::Color{0, 0, 0, 255};

    std::vector<gr::d3d11::PlaneReflection> reflections;
    std::size_t targets_used = 0;
    const auto show_in_liquid = [&](const LiquidCandidate& candidate, int bm) {
        g_liquids[candidate.liquid].drawn = true;
        reflections.push_back({first_liquid_plane + candidate.liquid, bm, candidate.fade, true,
                               g_alpine_game_config.liquid_ripples});
    };
    // Draws the scene mirrored in the plane, rooms from `room` on, and gives it to the liquids in the plane that it
    // serves as well. Returns the render target, -1 for none. The pass can add to g_planes, so its plane is a copy.
    const auto draw_pass = [&](const rf::Plane plane, rf::GRoom* room, bool for_liquid) {
        const int bm = g_targets[targets_used].bm;
        if (!gr_set_render_target(bm)) {
            return -1;
        }
        ++targets_used;
        // The mirrored view with its right turned to the left again, which makes it a rotation: the image is flipped
        // left to right, and winding stays as it is
        const rf::Vector3 mirrored_pos = eye_pos - plane.normal * (2.0f * plane.distance_to_point(eye_pos));
        rf::Matrix3 mirrored_orient;
        mirrored_orient.rvec = -mirror_direction(eye_orient.rvec, plane);
        mirrored_orient.uvec = mirror_direction(eye_orient.uvec, plane);
        mirrored_orient.fvec = mirror_direction(eye_orient.fvec, plane);

        const auto in_plane = [&](const LiquidCandidate& candidate) {
            return surface_is_on_plane(candidate.surface, plane);
        };
        rf::Plane clip_plane = plane;
        if (for_liquid || std::ranges::any_of(liquids, in_plane)) {
            // The limits of liquid_wave_shift
            clip_plane.offset += std::min(liquid_clip_depth, 0.5f * plane.distance_to_point(eye_pos));
        }
        gr::d3d11::begin_mirror_pass(clip_plane, eye_pos);
        scene_capture_draw_world(mirrored_pos, mirrored_orient, rf::gr::gameplay_fov, w, h, room, background);
        rf::gr::flush();
        // While the rooms still tell how the pass saw them
        std::erase_if(liquids, [&](const LiquidCandidate& candidate) {
            if (!in_plane(candidate)
                || surface_coverage(candidate.surface) < candidate.coverage * shared_pass_coverage) {
                return false;
            }
            show_in_liquid(candidate, bm);
            return true;
        });
        solid->reset_room_render_frames();
        gr::d3d11::end_mirror_pass();
        return bm;
    };

    for (const ReflectionCandidate& candidate : chosen) {
        if (const int bm = draw_pass(g_planes[candidate.plane].plane, candidate.room, false); bm >= 0) {
            g_planes[candidate.plane].drawn = true;
            reflections.push_back({candidate.plane, bm, candidate.fade, false, 0.0f});
        }
    }
    for (std::size_t pass = 0; pass < max_liquid_passes && !liquids.empty(); ++pass) {
        const LiquidCandidate best = liquids.front();
        liquids.erase(liquids.begin());
        const rf::Plane plane{{0.0f, 1.0f, 0.0f}, -best.surface.bbox_max.y};
        if (const int bm = draw_pass(plane, best.surface.room, true); bm >= 0) {
            show_in_liquid(best, bm);
        }
    }

    scene_capture_restore_view(main_view);
    gr::d3d11::set_plane_reflections(reflections);
}

// gr_light_frame_begin in gameplay_render_frame, after its gr_setup_3d and before anything of the world is drawn
static CallHook<void()> gameplay_render_frame_light_frame_begin_hook{
    0x00431FA1,
    [] {
        gameplay_render_frame_light_frame_begin_hook.call_target();
        reflection_probes_do_frame();
        render_reflections();
    },
};

static ConsoleCommand2 reflections_cmd{
    "r_reflections",
    [](std::optional<int> planes) {
        if (planes) {
            setting_console_set("reflections", std::to_string(planes.value()));
        }
        rf::console::print("At most {} planes of mirrored faces reflect at once, 0 = none (Direct3D 11 renderer only)",
                           g_alpine_game_config.reflections);
    },
    "Sets how many planes of faces with the Mirrored flag reflect at once (Direct3D 11 renderer only)",
    "r_reflections [0-16]",
};

static ConsoleCommand2 liquid_reflections_cmd{
    "r_liquidreflections",
    [](std::optional<bool> enabled) {
        setting_console_set_bool("liquid_reflections", enabled);
        rf::console::print("Liquid reflections are {} (Direct3D 11 renderer only)",
                           g_alpine_game_config.liquid_reflections ? "enabled" : "disabled");
    },
    "Toggles reflections on liquid surfaces (Direct3D 11 renderer only)",
    "r_liquidreflections [0|1]",
};

static ConsoleCommand2 liquid_reflections_legacy_cmd{
    "r_liquidreflectionslegacy",
    [](std::optional<bool> enabled) {
        setting_console_set_bool("liquid_reflections_legacy", enabled);
        rf::console::print("Liquid reflections in levels older than RFL v307 are {} (Direct3D 11 renderer only)",
                           g_alpine_game_config.liquid_reflections_legacy ? "enabled" : "disabled");
    },
    "Toggles reflections on liquid surfaces in levels older than RFL v307 (Direct3D 11 renderer only)",
    "r_liquidreflectionslegacy [0|1]",
};

static ConsoleCommand2 liquid_ripples_cmd{
    "r_liquidripples",
    [](std::optional<float> scale) {
        if (scale) {
            setting_console_set("liquid_ripples", std::to_string(scale.value()));
        }
        rf::console::print("Liquid reflection ripples: {:.2f} (Direct3D 11 renderer only)",
                           g_alpine_game_config.liquid_ripples);
    },
    "Sets how strongly waves ripple the reflections on liquid surfaces, 0 = not at all, 1 = normal "
    "(Direct3D 11 renderer only)",
    "r_liquidripples [0-2]",
};

int planar_reflections_liquid_plane(const rf::GRoom* room)
{
    const auto it = std::ranges::find(g_liquids, room, &LiquidSurface::room);
    return it != g_liquids.end() ? first_liquid_plane + static_cast<int>(it - g_liquids.begin()) : -1;
}

void planar_reflections_load_liquid_chunk(rf::File& file, std::size_t chunk_len)
{
    std::size_t remaining = chunk_len;
    rf::File::ChunkGuard chunk_guard{file, remaining};
    AlpineChunkReader reader{file, remaining};
    const bool complete =
        alpine_liquid_reflection::read_records(reader, [](const alpine_liquid_reflection::Record& rec) {
            if (rec.room_uid != -1) {
                g_liquid_modes[rec.room_uid] = rec.mode;
            }
        });
    if (!complete) {
        xlog::warn("[LiquidReflection] Chunk is damaged (len={})", chunk_len);
    }
}

void planar_reflections_geometry_changed()
{
    g_surfaces_stale = true;
}

void planar_reflections_level_reset()
{
    g_planes.clear();
    g_liquids.clear();
    g_liquid_modes.clear();
    g_surfaces_stale = true;
    g_strengths.reset();
    planar_reflections_release_targets();
}

void planar_reflections_apply_patch()
{
    if (is_d3d11()) {
        gameplay_render_frame_light_frame_begin_hook.install();
    }
    reflections_cmd.register_cmd();
    liquid_reflections_cmd.register_cmd();
    liquid_reflections_legacy_cmd.register_cmd();
    liquid_ripples_cmd.register_cmd();
}
