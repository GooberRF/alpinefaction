#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <optional>
#include <string>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <vector>
#include <common/alpine_reflection_probe.h>
#include <common/utils/list-utils.h>
#include <xlog/xlog.h>
#include "../bmpman/atx.h"
#include "../misc/alpine_settings.h"
#include "../misc/destruction.h"
#include "../misc/level.h"
#include "../misc/settings_registry.h"
#include "../misc/waypoints.h"
#include "../os/console.h"
#include "../os/os.h"
#include "../rf/bmpman.h"
#include "../rf/geometry.h"
#include "../rf/gr/gr.h"
#include "../rf/gr/gr_light.h"
#include "../rf/item.h"
#include "../rf/math/matrix.h"
#include "../rf/mover.h"
#include "../rf/multi.h"
#include "../rf/os/frametime.h"
#include "../rf/player/camera.h"
#include "../rf/player/player.h"
#include "../rf/vmesh.h"
#include "../object/object.h"
#include "d3d11/gr_d3d11_hooks.h"
#include "gr.h"
#include "material_map_cache.h"
#include "reflection_probes.h"
#include "scene_capture.h"
#include "specular_map.h"

// Of a texture whose ATX file has [specular] and no strength in [reflect], times the strength of its highlights up to 1
static constexpr float specular_probe_strength = 0.2f;
static constexpr int max_probes = 32;
static constexpr int probe_face_size = 128;
static constexpr int num_cube_faces = 6;
// Rooms smaller than this get no automatic probe, in cubic meters
static constexpr float min_room_volume = 125.0f;
// How far a capture point has to be from the level around it
static constexpr float min_clearance = 0.5f;
static constexpr float min_placed_clearance = 0.05f;
// Capture points taken from what is in the room are this much higher if there is space
static constexpr float capture_point_rise = 1.0f;
static constexpr std::size_t max_capture_points_tried = 64;
static constexpr int fade_in_ms = 300;
// A probe in use gives way to one of its kind this many times nearer
static constexpr float kept_probe_preference = 1.25f;
// Craters and breaking brushes have to stop for this long before the rooms they changed are captured again, unless they
// go on for longer than the second
static constexpr int quiet_ms = 500;
static constexpr int max_quiet_wait_ms = 3000;

namespace
{
    // An object of the level
    struct PlacedProbe
    {
        int uid;
        rf::Vector3 pos;
        rf::Matrix3 orient;
        rf::Vector3 half_extents;
    };

    // A placed one, or the automatic one of a room
    struct Probe
    {
        bool placed;
        int room_uid;     // the room it is captured in
        rf::Matrix3 axes; // of the box, which is given along them
        rf::Vector3 box_min;
        rf::Vector3 box_max;
        std::optional<rf::Vector3> pos; // where the next capture is made from
        bool pos_searched = false;      // since the last change
        int cube = -1;                  // what it shows, -1 for nothing yet
        rf::Vector3 cube_pos;           // where that was captured, along the axes
        int last_request = -1;          // frame
        int64_t shown_since = 0;
        std::optional<int64_t> stale_since; // the first change it doesn't show
    };

    // Indices in g_probes
    struct RoomProbes
    {
        std::optional<std::size_t> level;  // for the level itself, and for objects in none of the boxes
        std::vector<std::size_t> in_reach; // placed ones whose box reaches into the room, the smallest first
    };

    struct Capture
    {
        std::size_t probe;
        rf::Vector3 pos;
        int cube;
        int next_face;
        int target_generation;
    };

    // While it lives, movers and the clutter they carry are where the level's author put them.
    class ScopedMoversAtStart
    {
    public:
        explicit ScopedMoversAtStart(rf::GSolid* solid)
        {
            for (const rf::Mover& mover : DoublyLinkedList{rf::mover_list}) {
                put_at_start(solid, mover.brush_handles);
                put_at_start(solid, mover.object_handles);
            }
        }

        ~ScopedMoversAtStart()
        {
            for (const Moved& moved : moved_) {
                moved.obj->room = moved.room;
                moved.obj->pos = moved.pos;
                moved.obj->orient = moved.orient;
            }
        }

        ScopedMoversAtStart(const ScopedMoversAtStart&) = delete;
        ScopedMoversAtStart& operator=(const ScopedMoversAtStart&) = delete;

    private:
        struct Moved
        {
            rf::Object* obj;
            rf::GRoom* room;
            rf::Vector3 pos;
            rf::Matrix3 orient;
        };

        void put_at_start(rf::GSolid* solid, const rf::VArray<int>& handles)
        {
            for (const int handle : handles) {
                rf::Object* const obj = rf::obj_from_handle(handle);
                if (!obj || (obj->type != rf::OT_MOVER_BRUSH && obj->type != rf::OT_CLUTTER)
                    || (obj->pos == obj->start_pos && obj->orient == obj->start_orient)) {
                    continue;
                }
                // Drawing a .vfx puts its light there and makes its emitters think they moved
                if (obj->vmesh && rf::vmesh_get_type(obj->vmesh) == rf::MESH_TYPE_ANIM_FX) {
                    continue;
                }
                moved_.push_back({obj, obj->room, obj->pos, obj->orient});
                if (rf::GRoom* const room = rf::find_room(solid, &obj->start_pos)) {
                    obj->room = room;
                }
                obj->pos = obj->start_pos;
                obj->orient = obj->start_orient;
            }
        }

        std::vector<Moved> moved_;
    };
}

static std::vector<PlacedProbe> g_placed_probes;
static std::vector<Probe> g_probes; // those of g_placed_probes and, as rooms are asked for, automatic ones
static std::unordered_map<int, RoomProbes> g_room_probes; // by room uid
static std::array<bool, max_probes + 1> g_cube_used; // one more, for a probe that is captured again
static std::optional<Capture> g_capture;
static int g_target_bm = -1;
static int g_last_capture_frame = -1;
static int64_t g_last_change_ms = 0; // to a level that is shown in a probe
static MaterialMapCache<ProbeMaterial> g_materials;

static std::optional<ProbeMaterial> resolve_material(int bm, bool& cacheable)
{
    const rf::bm::BitmapEntry* entry = material_map_atx_entry(bm, cacheable);
    if (!entry) {
        return std::nullopt;
    }
    const AtxSpec::Reflect* reflect = atx_reflect(*entry);
    const std::optional<SpecularMap> specular = specular_map_find(bm);
    if ((!reflect && !specular) || (reflect && !reflect->enabled)) {
        return std::nullopt;
    }
    float strength = specular ? specular_probe_strength * std::min(specular->strength, 1.0f)
                              : ATX_DEFAULT_REFLECT_STRENGTH;
    if (reflect && reflect->strength) {
        strength = *reflect->strength;
    }
    if (strength <= 0.0f) {
        return std::nullopt;
    }
    return ProbeMaterial{strength, reflect ? reflect->metallic : 0.0f,
                         specular ? specular->gloss : ATX_DEFAULT_SPECULAR_GLOSS};
}

static bool rooms_have_probes()
{
    return g_alpine_game_config.reflection_probes >= AlpineGameSettings::reflection_probes_rooms;
}

static bool any_probes()
{
    return rooms_have_probes()
        || (g_alpine_game_config.reflection_probes == AlpineGameSettings::reflection_probes_placed
            && !g_placed_probes.empty());
}

std::optional<ProbeMaterial> reflection_probes_material(int bm_handle)
{
    if (!any_probes()) {
        return std::nullopt;
    }
    return g_materials.find(bm_handle, resolve_material);
}

static rf::GRoom* find_normal_room(rf::GSolid* solid, int uid)
{
    for (rf::GRoom* room : solid->all_rooms) {
        if (room->uid == uid && !room->is_detail && !room->is_sky) {
            return room;
        }
    }
    return nullptr;
}

static void free_cube(int& cube)
{
    if (cube >= 0) {
        g_cube_used[cube] = false;
        cube = -1;
    }
}

static void abort_capture()
{
    if (g_capture) {
        free_cube(g_capture->cube);
        g_capture.reset();
    }
}

static void release_target()
{
    if (g_target_bm >= 0) {
        // Before another bitmap can get the handle
        rf::gr::mark_texture_dirty(g_target_bm);
        rf::bm::release(g_target_bm);
        g_target_bm = -1;
    }
}

void reflection_probes_reset()
{
    g_probes.clear();
    g_room_probes.clear();
    g_capture.reset();
    g_cube_used.fill(false);
    release_target();
    gr::d3d11::release_probe_cubes();
    g_materials.reset();
}

void reflection_probes_level_reset()
{
    g_placed_probes.clear();
    reflection_probes_reset();
}

void reflection_probes_load_chunk(rf::File& file, std::size_t chunk_len)
{
    std::size_t remaining = chunk_len;
    rf::File::ChunkGuard chunk_guard{file, remaining};
    if (rf::is_dedicated_server || !is_d3d11()) {
        return;
    }
    AlpineChunkReader reader{file, remaining};
    bool over_limit = false;
    const bool complete =
        alpine_reflection_probe::read_records(reader, [&](const alpine_reflection_probe::Record& rec) {
            // A damaged level can have several of these chunks
            if (g_placed_probes.size() >= alpine_reflection_probe::max_probes) {
                over_limit = true;
                return;
            }
            const auto& [px, py, pz] = rec.pos;
            const auto& [rx, ry, rz, ux, uy, uz, fx, fy, fz] = rec.orient;
            g_placed_probes.push_back({rec.uid, {px, py, pz}, {{rx, ry, rz}, {ux, uy, uz}, {fx, fy, fz}},
                                       rf::Vector3{rec.width, rec.height, rec.depth} * 0.5f});
        });
    if (!complete || over_limit) {
        xlog::warn("[ReflectionProbes] Some of the level's reflection probes are damaged or over the limit of {} and "
                   "were left out (chunk len {})", alpine_reflection_probe::max_probes, chunk_len);
    }
}

// How far the level leaves `len` meters from pos free
static float free_distance(rf::GSolid* solid, const rf::Vector3& pos, const rf::Vector3& dir, float len)
{
    rf::GCollisionInput in;
    rf::GCollisionOutput out;
    in.start_pos = pos;
    in.len = dir * len;
    in.radius = 0.0f;
    in.flags = rf::GCF_MESH_SPACE;
    solid->collide(&in, &out, true);
    return out.num_hits > 0 ? out.fraction * len : len;
}

// In the room's open space, with nothing too near. Faces can't be hit from behind, so from inside a brush the way out
// is free. The way back is not.
static bool is_open_space(rf::GSolid* solid, rf::GRoom* room, const rf::Vector3& pos, float clearance)
{
    if (rf::find_room(solid, &pos) != room || rf::point_in_liquid(room, &pos)) {
        return false;
    }
    const std::array<std::pair<rf::Vector3, float>, num_cube_faces> ways{{
        {{1.0f, 0.0f, 0.0f}, room->bbox_max.x - pos.x},
        {{-1.0f, 0.0f, 0.0f}, pos.x - room->bbox_min.x},
        {{0.0f, 1.0f, 0.0f}, room->bbox_max.y - pos.y},
        {{0.0f, -1.0f, 0.0f}, pos.y - room->bbox_min.y},
        {{0.0f, 0.0f, 1.0f}, room->bbox_max.z - pos.z},
        {{0.0f, 0.0f, -1.0f}, pos.z - room->bbox_min.z},
    }};
    return std::ranges::all_of(ways, [&](const auto& way) {
        const auto& [dir, to_box] = way;
        if (to_box < clearance) {
            return false;
        }
        const float distance = free_distance(solid, pos, dir, to_box);
        // Not from the very surface that was hit
        const float back = distance - 0.01f;
        return distance >= clearance && free_distance(solid, pos + dir * back, -dir, back) >= back;
    });
}

// The center of the room if it is in open space, otherwise the nearest place to it something is put at that is
static std::optional<rf::Vector3> find_capture_point(rf::GSolid* solid, rf::GRoom* room)
{
    const rf::Vector3 center = (room->bbox_min + room->bbox_max) * 0.5f;
    if (is_open_space(solid, room, center, min_clearance)) {
        return center;
    }
    std::vector<rf::Vector3> points;
    const auto add = [&](const rf::Vector3& pos) {
        if (rf::bbox_overlap(&pos, &pos, &room->bbox_min, &room->bbox_max)) {
            points.push_back(pos);
        }
    };
    for (const rf::Item& item : DoublyLinkedList{rf::item_list}) {
        add(item.pos);
    }
    for (const rf::AlpineRespawnPoint& point : get_alpine_respawn_points()) {
        add(point.position);
    }
    for (int i = 0; i < waypoints_count(); ++i) {
        if (rf::Vector3 pos; waypoints_get_pos(i, pos)) {
            add(pos);
        }
    }
    for (const rf::GPathNode* node : solid->nodes.nodes) {
        add(node->pos);
    }
    std::ranges::sort(points, {}, [&](const rf::Vector3& pos) { return (pos - center).len_sq(); });
    if (points.size() > max_capture_points_tried) {
        points.resize(max_capture_points_tried);
    }
    for (const rf::Vector3& pos : points) {
        const rf::Vector3 raised = pos + rf::Vector3{0.0f, capture_point_rise, 0.0f};
        if (is_open_space(solid, room, raised, min_clearance)) {
            return raised;
        }
        if (is_open_space(solid, room, pos, min_clearance)) {
            return pos;
        }
    }
    return std::nullopt;
}

static rf::Vector3 along_axes(const rf::Matrix3& axes, const rf::Vector3& v)
{
    return {v.dot_prod(axes.rvec), v.dot_prod(axes.uvec), v.dot_prod(axes.fvec)};
}

static float distance_to_probe(const rf::Vector3& eye_pos, const Probe& probe)
{
    const rf::Vector3 eye = along_axes(probe.axes, eye_pos);
    const rf::Vector3 nearest{
        std::clamp(eye.x, probe.box_min.x, probe.box_max.x),
        std::clamp(eye.y, probe.box_min.y, probe.box_max.y),
        std::clamp(eye.z, probe.box_min.z, probe.box_max.z),
    };
    return (eye - nearest).len();
}

static bool is_in_box(const Probe& probe, const rf::Vector3& pos)
{
    return distance_to_probe(pos, probe) <= 0.0f;
}

static float volume(const rf::Vector3& box_min, const rf::Vector3& box_max)
{
    const rf::Vector3 size = box_max - box_min;
    return size.x * size.y * size.z;
}

// Those that can't be captured are forgotten.
static void add_placed_probes(rf::GSolid* solid)
{
    std::erase_if(g_placed_probes, [&](const PlacedProbe& placed) {
        rf::GRoom* const room = rf::find_room(solid, &placed.pos);
        if (!room || room->is_detail || room->is_sky || !is_open_space(solid, room, placed.pos, min_placed_clearance)) {
            xlog::warn("[ReflectionProbes] Skipped the reflection probe with uid {}: it is not in open space",
                       placed.uid);
            return true;
        }
        const rf::Vector3 center = along_axes(placed.orient, placed.pos);
        g_probes.push_back({
            .placed = true,
            .room_uid = room->uid,
            .axes = placed.orient,
            .box_min = center - placed.half_extents,
            .box_max = center + placed.half_extents,
        });
        return false;
    });
}

// Whether the box around the probe's box and the one around the room overlap
static bool reaches_room(const PlacedProbe& placed, const rf::GRoom* room)
{
    const rf::Vector3& half = placed.half_extents;
    const auto& [r, u, f] = placed.orient;
    const rf::Vector3 reach{
        std::abs(r.x) * half.x + std::abs(u.x) * half.y + std::abs(f.x) * half.z,
        std::abs(r.y) * half.x + std::abs(u.y) * half.y + std::abs(f.y) * half.z,
        std::abs(r.z) * half.x + std::abs(u.z) * half.y + std::abs(f.z) * half.z,
    };
    const rf::Vector3 box_min = placed.pos - reach;
    const rf::Vector3 box_max = placed.pos + reach;
    return rf::bbox_overlap(&box_min, &box_max, &room->bbox_min, &room->bbox_max);
}

static bool faded_in(const Probe& probe, int64_t now_ms)
{
    return now_ms - probe.shown_since >= fade_in_ms;
}

static RoomProbes find_room_probes(const rf::GRoom* room)
{
    RoomProbes found;
    const rf::Vector3 center = (room->bbox_min + room->bbox_max) * 0.5f;
    float nearest = std::numeric_limits<float>::max();
    for (std::size_t i = 0; i < g_placed_probes.size(); ++i) {
        if (reaches_room(g_placed_probes[i], room)) {
            found.in_reach.push_back(i);
        }
        const float distance = (g_placed_probes[i].pos - center).len_sq();
        if (g_probes[i].room_uid == room->uid && distance < nearest) {
            found.level = i;
            nearest = distance;
        }
    }
    std::ranges::stable_sort(found.in_reach, {}, [](std::size_t i) {
        return volume(g_probes[i].box_min, g_probes[i].box_max);
    });
    if (!found.level) {
        const auto around = std::ranges::find_if(found.in_reach, [&](std::size_t i) {
            return is_in_box(g_probes[i], center);
        });
        if (around != found.in_reach.end()) {
            found.level = *around;
        }
        else if (rooms_have_probes()) {
            found.level = g_probes.size();
            g_probes.push_back({
                .placed = false,
                .room_uid = room->uid,
                .axes = rf::identity_matrix,
                .box_min = room->bbox_min,
                .box_max = room->bbox_max,
            });
        }
    }
    return found;
}

void reflection_probes_level_init()
{
    if (rf::g_level_solid && g_probes.empty() && any_probes()) {
        add_placed_probes(rf::g_level_solid);
    }
}

std::optional<ProbeView> reflection_probes_request(int room_uid, const std::optional<rf::Vector3>& object_pos)
{
    rf::GSolid* const solid = rf::g_level_solid;
    if (room_uid < 0 || !solid) {
        return std::nullopt;
    }
    auto it = g_room_probes.find(room_uid);
    if (it == g_room_probes.end()) {
        if (g_probes.empty()) {
            add_placed_probes(solid);
        }
        const rf::GRoom* const room = find_normal_room(solid, room_uid);
        it = g_room_probes.emplace(room_uid, room ? find_room_probes(room) : RoomProbes{}).first;
    }
    const int64_t now_ms = timer::get_i64(1000);
    Probe* asked = nullptr;
    Probe* shown = nullptr; // the next best one until the one asked for is there
    // Whether nothing better can follow
    const auto consider = [&](Probe& probe) {
        if (!asked) {
            asked = &probe;
        }
        // While both fade in, the one that began first is the first to be done
        if (probe.cube < 0 || (shown && probe.shown_since >= shown->shown_since)) {
            return false;
        }
        shown = &probe;
        return faded_in(probe, now_ms);
    };
    const RoomProbes& room_probes = it->second;
    const bool found = object_pos && std::ranges::any_of(room_probes.in_reach, [&](std::size_t i) {
        return is_in_box(g_probes[i], *object_pos) && consider(g_probes[i]);
    });
    if (!found && room_probes.level) {
        consider(g_probes[*room_probes.level]);
    }
    if (asked) {
        asked->last_request = rf::frame_count;
    }
    if (!shown) {
        return std::nullopt;
    }
    if (shown != asked) {
        // Not wanted for itself: it gives way to those that are, after any that haven't been in use for longer
        shown->last_request = std::max(shown->last_request, rf::frame_count - 2);
    }
    const auto shown_ms = static_cast<float>(now_ms - shown->shown_since);
    return ProbeView{shown->cube, shown->axes, shown->cube_pos, shown->box_min, shown->box_max,
                     std::min(shown_ms / fade_in_ms, 1.0f)};
}

static bool wanted(const Probe& probe)
{
    // The draws that ask come after this frame's capture
    return probe.last_request >= rf::frame_count - 1;
}

// Whether the changes it doesn't show, if any, have stopped for now
static bool settled(const Probe& probe, int64_t now_ms)
{
    return !probe.stale_since || now_ms - g_last_change_ms >= quiet_ms
        || now_ms - *probe.stale_since >= max_quiet_wait_ms;
}

// Makes sure one more probe can be shown: with all of them in use the least recently wanted one goes, then an automatic
// one for a placed one, then the farthest of a kind for one of that kind that is much nearer.
static bool make_space(const rf::Vector3& eye_pos, const Probe& added)
{
    int shown = 0;
    Probe* last = nullptr;
    std::tuple<int, bool, float> last_rank;
    for (Probe& probe : g_probes) {
        if (probe.cube < 0) {
            continue;
        }
        ++shown;
        const std::tuple rank{wanted(probe) ? 0 : rf::frame_count - probe.last_request, !probe.placed,
                              distance_to_probe(eye_pos, probe)};
        if (!last || rank > last_rank) {
            last = &probe;
            last_rank = rank;
        }
    }
    if (shown < max_probes) {
        return true;
    }
    const auto [frames_unwanted, automatic, distance] = last_rank;
    const bool same_kind = automatic != added.placed;
    const bool gives_way =
        same_kind ? distance > distance_to_probe(eye_pos, added) * kept_probe_preference : added.placed;
    if (frames_unwanted == 0 && !gives_way) {
        return false;
    }
    free_cube(last->cube);
    last->stale_since.reset();
    return true;
}

// Where to capture the probe from. For an automatic one a search is made once until the room changes again, which can
// bury the point or free a better one.
static std::optional<rf::Vector3> capture_point(rf::GSolid* solid, std::size_t index)
{
    Probe& probe = g_probes[index];
    if (!probe.pos_searched) {
        probe.pos_searched = true;
        if (probe.placed) {
            probe.pos = g_placed_probes[index].pos;
            return probe.pos;
        }
        rf::GRoom* const room = find_normal_room(solid, probe.room_uid);
        probe.pos = room ? find_capture_point(solid, room) : std::nullopt;
    }
    return probe.pos;
}

static void fit_to_room(Probe& probe, const rf::GRoom* room)
{
    if (!probe.placed) {
        probe.box_min = room->bbox_min;
        probe.box_max = room->bbox_max;
    }
}

static bool can_be_captured(const Probe& probe)
{
    return (probe.placed || volume(probe.box_min, probe.box_max) >= min_room_volume)
        && (probe.pos || !probe.pos_searched);
}

// Starts on the wanted probe that is to be captured next: one with nothing to show, if it can have a cube, before one
// that is out of date, then a placed one before an automatic one, then the nearest.
static void begin_capture(rf::GSolid* solid, const rf::GRoom* eye_room, const rf::Vector3& eye_pos)
{
    const int64_t now_ms = timer::get_i64(1000);
    struct Candidate
    {
        std::optional<std::size_t> probe;
        std::tuple<bool, float, bool> rank;
    };
    std::array<Candidate, 2> best; // with nothing to show, and out of date
    for (std::size_t i = 0; i < g_probes.size(); ++i) {
        Probe& probe = g_probes[i];
        if (!wanted(probe) || !settled(probe, now_ms) || (probe.cube >= 0 && !probe.stale_since)) {
            continue;
        }
        if (probe.cube < 0 && probe.stale_since) {
            // Craters can make the room larger
            if (const rf::GRoom* const room = find_normal_room(solid, probe.room_uid)) {
                fit_to_room(probe, room);
            }
            probe.stale_since.reset();
        }
        if (!can_be_captured(probe)) {
            continue;
        }
        const std::tuple rank{!probe.placed, distance_to_probe(eye_pos, probe),
                              !eye_room || eye_room->uid != probe.room_uid};
        Candidate& candidate = best[probe.cube >= 0 ? 1 : 0];
        if (!candidate.probe || rank < candidate.rank) {
            candidate = {i, rank};
        }
    }
    for (const Candidate& candidate : best) {
        if (!candidate.probe) {
            continue;
        }
        Probe& probe = g_probes[*candidate.probe];
        const std::optional<rf::Vector3> pos = capture_point(solid, *candidate.probe);
        if (!pos) {
            // What it shows, if anything, stays
            probe.stale_since.reset();
            return;
        }
        if (probe.cube < 0 && !make_space(eye_pos, probe)) {
            continue;
        }
        const auto unused = std::ranges::find(g_cube_used, false);
        if (unused != g_cube_used.end()) {
            *unused = true;
            g_capture = Capture{*candidate.probe, *pos, static_cast<int>(unused - g_cube_used.begin()), 0,
                                gr_render_target_generation()};
        }
        return;
    }
}

// The depth buffer a face is drawn with is as large as the screen, which stays as it is while the game runs
static int face_size()
{
    return std::min({probe_face_size, rf::gr::screen.max_w, rf::gr::screen.max_h});
}

// The view a face of a cube map holds, in the order and orientation Direct3D looks them up
static rf::Matrix3 face_orientation(int face)
{
    static const std::array<std::pair<rf::Vector3, rf::Vector3>, num_cube_faces> forward_up{{
        {{1.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f}},
        {{-1.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f}},
        {{0.0f, 1.0f, 0.0f}, {0.0f, 0.0f, -1.0f}},
        {{0.0f, -1.0f, 0.0f}, {0.0f, 0.0f, 1.0f}},
        {{0.0f, 0.0f, 1.0f}, {0.0f, 1.0f, 0.0f}},
        {{0.0f, 0.0f, -1.0f}, {0.0f, 1.0f, 0.0f}},
    }};
    const auto& [fvec, uvec] = forward_up[face];
    return {uvec.cross(fvec), uvec, fvec};
}

// Draws what stays as it is of the level: no characters, items, effects or dynamic lights, and nothing whose look
// depends on where it is seen from.
static bool capture_face(rf::GSolid* solid, rf::GRoom* room, const Capture& capture)
{
    if (g_target_bm < 0) {
        g_target_bm = rf::bm::create(rf::bm::FORMAT_RENDER_TARGET, face_size(), face_size());
    }
    if (g_target_bm < 0) {
        return false;
    }
    const SceneView main_view = scene_capture_save_view();
    if (!gr_set_render_target(g_target_bm)) {
        return false;
    }
    const bool dynamic_lights = std::exchange(rf::gr::dynamic_lights_enabled, false);
    const bool decals = std::exchange(rf::gr::decals_enabled, false);
    const rf::Color background = rf::gr::screen.fog_mode ? rf::gr::screen.fog_color : rf::Color{0, 0, 0, 255};
    gr::d3d11::begin_probe_capture();
    {
        const ScopedMoversAtStart movers_at_start{solid};
        scene_capture_draw_world(capture.pos, face_orientation(capture.next_face), 90.0f, face_size(),
                                 face_size(), room, background);
    }
    rf::gr::flush();
    solid->reset_room_render_frames();
    gr::d3d11::end_probe_capture();
    rf::gr::dynamic_lights_enabled = dynamic_lights;
    rf::gr::decals_enabled = decals;
    scene_capture_restore_view(main_view);
    return gr::d3d11::store_probe_face(capture.cube, capture.next_face, g_target_bm);
}

void reflection_probes_do_frame()
{
    rf::GSolid* const solid = rf::g_level_solid;
    const rf::Player* const player = rf::render_player;
    if (g_probes.empty() || !solid || !player || !player->cam || player->fpgun_data.scanning_for_target
        || rf::gr::show_lightmaps || g_last_capture_frame == rf::frame_count || !geomod_settled()) {
        return;
    }
    rf::GRoom* const eye_room = rf::camera_get_room(player->cam);
    // The fog is that of the liquid
    if (eye_room && rf::point_in_liquid(eye_room, &rf::gameplay_view_pos)) {
        return;
    }
    if (!g_capture) {
        begin_capture(solid, eye_room, rf::gr::eye_pos);
    }
    if (!g_capture) {
        return;
    }
    g_last_capture_frame = rf::frame_count;
    // The faces so far can be lost
    if (const int generation = gr_render_target_generation(); g_capture->target_generation != generation) {
        g_capture->target_generation = generation;
        g_capture->next_face = 0;
    }
    Probe& probe = g_probes[g_capture->probe];
    rf::GRoom* const room = find_normal_room(solid, probe.room_uid);
    if (!room || !capture_face(solid, room, *g_capture)) {
        if (probe.placed) {
            xlog::warn("[ReflectionProbes] Could not capture the reflection probe with uid {}",
                       g_placed_probes[g_capture->probe].uid);
        }
        else {
            xlog::warn("[ReflectionProbes] Could not capture the automatic probe of room {}", probe.room_uid);
        }
        abort_capture();
        // What it shows, if anything, stays
        probe.stale_since.reset();
        if (probe.cube < 0) {
            probe.pos.reset();
        }
        return;
    }
    if (++g_capture->next_face < num_cube_faces) {
        return;
    }
    gr::d3d11::finish_probe_cube(g_capture->cube);
    if (probe.cube < 0) {
        probe.shown_since = timer::get_i64(1000);
    }
    free_cube(probe.cube);
    probe.cube = g_capture->cube;
    probe.cube_pos = along_axes(probe.axes, g_capture->pos);
    fit_to_room(probe, room);
    probe.stale_since.reset();
    g_capture.reset();
}

// Those captured in one of the rooms, and placed ones whose box reaches into the one that changed
static void probes_outdated(const std::vector<const rf::GRoom*>& rooms, const rf::GRoom* changed)
{
    for (std::size_t i = 0; i < g_probes.size(); ++i) {
        Probe& probe = g_probes[i];
        if (std::ranges::find(rooms, probe.room_uid, &rf::GRoom::uid) == rooms.end()
            && !(probe.placed && reaches_room(g_placed_probes[i], changed))) {
            continue;
        }
        if (g_capture && g_capture->probe == i) {
            abort_capture();
        }
        g_last_change_ms = timer::get_i64(1000);
        probe.pos_searched = false;
        if (!probe.stale_since) {
            probe.stale_since = g_last_change_ms;
        }
    }
}

void reflection_probes_room_changed(const rf::GRoom* room)
{
    if (g_probes.empty()) {
        return;
    }
    std::vector<const rf::GRoom*> rooms{room};
    const auto add_neighbors = [&](const rf::GRoom* from) {
        for (const rf::GPortal* portal : from->portals) {
            const rf::GRoom* const other = portal->room1 == from ? portal->room2 : portal->room1;
            if (std::ranges::find(rooms, other) == rooms.end()) {
                rooms.push_back(other);
            }
        }
    };
    // Those next to it show it too, also through a portal so thick that it is a room of its own
    add_neighbors(room);
    for (std::size_t i = 1, num_next = rooms.size(); i < num_next; ++i) {
        if (volume(rooms[i]->bbox_min, rooms[i]->bbox_max) < min_room_volume) {
            add_neighbors(rooms[i]);
        }
    }
    probes_outdated(rooms, room);
}

void reflection_probes_notify_geomod(const rf::Vector3& pos, float radius)
{
    if (g_probes.empty() || !rf::g_level_solid) {
        return;
    }
    const rf::Vector3 reach{radius, radius, radius};
    const rf::Vector3 crater_min = pos - reach;
    const rf::Vector3 crater_max = pos + reach;
    for (const rf::GRoom* room : rf::g_level_solid->all_rooms) {
        if (room->is_detail || room->is_sky
            || !rf::bbox_overlap(&crater_min, &crater_max, &room->bbox_min, &room->bbox_max)) {
            continue;
        }
        reflection_probes_room_changed(room);
    }
}

static ConsoleCommand2 reflection_probes_cmd{
    "r_reflectionprobes",
    [](std::optional<int> mode) {
        if (mode) {
            setting_console_set("reflection_probes", std::to_string(mode.value()));
        }
        rf::console::print("Reflection probes are set to {} (0 = off, 1 = placed ones, 2 = also automatic ones for "
                           "rooms without one; Direct3D 11 renderer only)", g_alpine_game_config.reflection_probes);
    },
    "Sets which reflection probes shiny materials reflect their surroundings from (Direct3D 11 renderer only)",
    "r_reflectionprobes [0-2]",
};

void reflection_probes_register_commands()
{
    reflection_probes_cmd.register_cmd();
}
