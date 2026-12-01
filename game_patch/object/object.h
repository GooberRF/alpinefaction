#pragma once

#include <cstddef>
#include <string>
#include <utility>
#include <vector>

namespace rf
{
    struct GFace;
    struct VMesh;
    struct Debris;
    struct Object;
    struct Player;
    struct Entity;
    struct Vector3;
    struct Item;
    struct GRoom;

    struct AlpineRespawnPoint
    {
        int uid;
        bool enabled;
        String name;
        Vector3 position;
        Matrix3 orientation;
        bool red_team;
        bool blue_team;
        float dist_other_player;
    };
}

void object_do_patch();
void item_do_frame();
void items_advance_spin();
rf::Vector3 item_spin_render_pos(const rf::Item& item);
bool is_monitor_screen_bitmap(int bitmap_handle);
void obj_mesh_lighting_alloc_one(rf::Object *objp);
void obj_mesh_lighting_free_one(rf::Object *objp);
void obj_mesh_lighting_update_one(rf::Object *objp);
void obj_mesh_lighting_maybe_update(rf::Object *objp);
void evaluate_fullbright_meshes();
void trigger_send_state_info(rf::Player* player);
rf::AlpineRespawnPoint* get_alpine_respawn_point_by_uid(int uid);
void set_alpine_respawn_point_enabled(rf::AlpineRespawnPoint* point, bool enabled);
void set_alpine_respawn_point_teams(rf::AlpineRespawnPoint* point, bool red, bool blue);
std::vector<rf::AlpineRespawnPoint> get_alpine_respawn_points();
void entity_set_gib_flag(rf::Entity* ep);
// For the local entity or a server bot: the ground snap leaves it alone for the next 64 ms, as after a jump.
void entity_skip_land_handling_after_jump(rf::Entity* entity);
void gib_flames_level_init();
// A client-side flame on a debris chunk, spawning for `burn_ms` and then left to fade; dropped past the flame cap.
void gib_flame_attach(rf::Debris* gib, int burn_ms);
void shell_casings_level_init();
void riot_shield_apply_remote_state(rf::Entity* ep, float life, const rf::Vector3& impact_pos);
void riot_shield_do_frame();
void riot_shield_on_player_spawn(rf::Player* player);
void riot_shield_reset_fp_decals(rf::Player* player);
void riot_shield_on_multi_level_init();
void entity_rate_limit_on_entity_delete(int handle);
void entity_rate_limit_clear();
// The alt skin on an entity or corpse mesh (entity_set_skin 0x00428FB0), empty for none or another object type
std::string obj_get_skin(rf::Object& obj);
void obj_set_skin(rf::Object& obj, const std::string& skin);

// The animation state a savegame keeps, which entity_restore_mesh (0x0042C570) resets on a new mesh
struct EntityAnimState
{
    int current_state_anim = 0;
    int next_state_anim = -1;
    float total_transition_time = 0.0f;
    float elapsed_transition_time = 0.0f;
    int custom_state_anim = -1;  // vmesh anim of the custom state
    int custom_action_anim = -1; // last custom action, replayed on set
};
EntityAnimState entity_get_anim_state(const rf::Entity& e);
void entity_set_anim_state(rf::Entity& e, const EntityAnimState& s);

// A character animation by file, which unlike its index holds across a new load of the character
struct CharacterAnimRef
{
    std::string filename;
    bool is_state = false;
};
CharacterAnimRef character_anim_ref(const rf::VMesh* vmesh, int anim_index);
// The index of the animation in the mesh's character, loading it if needed; -1 when it cannot be had
int character_anim_index(rf::VMesh* vmesh, const CharacterAnimRef& anim);
bool level_allows_extra_items();
float liquid_depth_update_surface_y(const rf::GRoom* room);
bool liquid_depth_update_moving_surface_y(const rf::GRoom* room, float& out_y);
// The highest the room's liquid surface reaches, now or once a Set_Liquid_Depth event aimed at it runs
float liquid_depth_update_max_surface_y(const rf::GRoom* room);

// While alive, the liquid faces of each room whose liquid is moving have their planes at the surface's current height,
// for stock code that projects onto the face a sweep hit
class MovingLiquidFacePlanes
{
public:
    MovingLiquidFacePlanes();
    ~MovingLiquidFacePlanes();
    MovingLiquidFacePlanes(const MovingLiquidFacePlanes&) = delete;
    MovingLiquidFacePlanes& operator=(const MovingLiquidFacePlanes&) = delete;

private:
    std::vector<std::pair<rf::GFace*, float>> saved_offsets_;
};

constexpr size_t old_obj_limit = 1024;
constexpr size_t obj_limit = 65536;

// Item limit of pre-v306 levels, and of v306+ levels (see level_allows_extra_items).
constexpr int stock_item_limit = 200;
constexpr int extended_item_limit = 2000;

// Length limits for names read from untrusted alpine level chunks (max_bitmap_name: misc/level.h).
constexpr size_t max_mesh_name = 65;
constexpr size_t max_anim_name = 60;
constexpr size_t max_file_ext_tail = 14;   // rf::File::open-style 16-byte extension buffer bound

inline bool anim_ext_over_long(const std::string& name)
{
    auto dot = name.rfind('.');
    return dot != std::string::npos && name.size() - dot > max_file_ext_tail;
}
