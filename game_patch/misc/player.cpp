#include <numbers>
#include "player.h"
#include "../rf/player/player.h"
#include "../rf/player/camera.h"
#include "../rf/player/player_fpgun.h"
#include "../rf/entity.h"
#include "../rf/multi.h"
#include "../rf/sound/sound.h"
#include "../rf/bmpman.h"
#include "../rf/weapon.h"
#include "../rf/level.h"
#include "../rf/hud.h"
#include "../rf/input.h"
#include "../rf/collide.h"
#include "../rf/gr/gr_light.h"
#include "../graphics/gr.h"
#include "../graphics/d3d11/gr_d3d11_hooks.h"
#include "../graphics/detail_texture.h"
#include "../rf/os/os.h"
#include "../rf/os/frametime.h"
#include "../rf/gameseq.h"
#include "../os/console.h"
#include "../main/main.h"
#include "../misc/alpine_options.h"
#include "../misc/alpine_settings.h"
#include "../sound/sound.h"
#include "../input/input.h"
#include "../multi/multi.h"
#include "../multi/network.h"
#include "../multi/demo/demo_ui.h"
#include "../multi/demo/demo.h"
#include "../multi/gametype.h"
#include "../multi/server_internal.h"
#include "../multi/bagman.h"
#include "../multi/salvage.h"
#include "../multi/sprays.h"
#include "../multi/pit.h"
#include "../multi/gungame.h"
#include "../multi/awards.h"
#include "../multi/mutators.h"
#include "../multi/powerups.h"
#include "../multi/bots/server_bots.h"
#include "../multi/vehicles/vehicle.h"
#include "../hud/multi_spectate.h"
#include "../hud/hud_internal.h"
#include "../hud/hud.h"
#include "../multi/alpine_packets.h"
#include "../fflink/afstats_events.h"
#include "../hud/hud_world.h"
#include <common/utils/list-utils.h>
#include <common/version/version.h>
#include <common/config/GameConfig.h>
#include <patch_common/FunHook.h>
#include <patch_common/CallHook.h>
#include <patch_common/CodeInjection.h>
#include <patch_common/AsmWriter.h>
#include "../misc/settings_registry.h"
#include "../object/zipline.h"

static rf::PlayerHeadlampSettings g_local_headlamp_settings;

// The Direct3D 11 renderer's headlamp, where the level or mod does not set its own
static constexpr float headlamp_default_reach = 30.0f;
static constexpr float headlamp_default_cone_angle = 60.0f; // degrees across
static constexpr float headlamp_default_cone_softness = 0.7f;
static constexpr int headlamp_attenuation = 2; // cosine
// Brings $Player Headlamp Intensity to about the brightness the point light of the other renderers has with it
static constexpr float headlamp_intensity_scale = 2.5f;
// Where it shines from, in view space: about where the first-person weapon is, so that its shadows show
static const rf::Vector3 headlamp_offset{0.25f, -0.25f, 0.0f};
static constexpr float headlamp_wall_clearance = 0.1f;
// Distance from the eye at which the middle of the beam meets the middle of the view
static constexpr float headlamp_convergence_distance = 10.0f;

void set_headlamp_toggle_enabled(bool enabled)
{
    g_headlamp_toggle_enabled = enabled;

    if (!g_headlamp_toggle_enabled && rf::local_player_entity && rf::entity_headlamp_is_on(rf::local_player_entity)) {
        rf::entity_headlamp_turn_off(rf::local_player_entity);
    }
}

void find_player(const StringMatcher& query, std::function<void(rf::Player*)> consumer)
{
    auto player_list = SinglyLinkedList{rf::player_list};
    for (auto& player : player_list) {
        if (query(player.name))
            consumer(&player);
    }
}

// used for compatibility checks
bool is_player_minimum_af_client_version(
    const rf::Player* const player,
    const int version_major,
    const int version_minor,
    const int version_patch,
    const bool only_release
) {
    if (!player) {
        return false;
    }

    // The demo listener runs the current AF build's code and reports its version,
    // so AF version gates must treat it as an Alpine client - otherwise no
    // AF-gated packet would ever reach the demo recorder.
    if (player->version_info.software != ClientSoftware::AlpineFaction
        && player->version_info.software != ClientSoftware::Observer) {
        return false;
    }

    if (only_release && player->version_info.type != VERSION_TYPE_RELEASE) {
        return false;
    }

    if (player->version_info.major > version_major) {
        return true;
    }

    if (player->version_info.major < version_major) {
        return false;
    }

    if (player->version_info.minor > version_minor) {
        return true;
    }

    if (player->version_info.minor < version_minor) {
        return false;
    }

    return player->version_info.patch >= version_patch;
}

bool is_server_minimum_af_version(int version_major, int version_minor) {
    auto& server_info = get_af_server_info();

    if (!server_info.has_value()) {
        return false;
    }

    // Lexicographic, matching is_player_minimum_af_client_version. A per-field
    // >= comparison would wrongly reject e.g. 2.0 against a (1, 4) requirement.
    if (server_info->version_major > version_major) {
        return true;
    }

    if (server_info->version_major < version_major) {
        return false;
    }

    return server_info->version_minor >= version_minor;
}

std::string build_local_spawn_string(bool can_respawn) {
    std::string respawn_timer_notification_text = "";
    if (!can_respawn) {
        respawn_timer_notification_text = "You are not allowed to spawn right now";
    }
    else if (!g_respawn_timer_local.valid() || g_respawn_timer_local.elapsed()) {
        if (g_local_queued_delayed_spawn) {
            respawn_timer_notification_text = "Spawning...";
        }
        else {
            std::string respawn_key_text = get_action_bind_name(rf::ControlConfigAction::CC_ACTION_SECONDARY_ATTACK);
            respawn_timer_notification_text = "Press " + respawn_key_text + " to spawn";
        }
    }
    else {
        int ms_left = g_respawn_timer_local.time_until();

        int tenths = (ms_left > 0) ? ((ms_left + 99) / 100) : 0;

        if (tenths > 0) {
            int whole = tenths / 10;
            int frac = tenths % 10;
            bool singular = (tenths == 10);
            respawn_timer_notification_text =
                std::format("{} in {}.{} second{}", g_local_queued_delayed_spawn ? "Spawning" : "You can spawn", whole, frac, singular ? "" : "s");
        }
        else {
            respawn_timer_notification_text.clear();
        }
    }
    return respawn_timer_notification_text;
}

void set_local_spawn_delay(bool can_respawn, bool force_respawn, int spawn_delay) {
    // only called by Alpine packet handler when ADS server has configured spawn delay
    if (!rf::is_multi || rf::is_dedicated_server) {
        return; // safety, should never happen
    }    

    g_local_queued_delayed_spawn = can_respawn && force_respawn;
    g_respawn_timer_local.set(spawn_delay);
    //xlog::warn("setting delay {}, {}", spawn_delay, g_respawn_timer_local.time_until());
    draw_respawn_timer_notification(can_respawn, force_respawn, spawn_delay);
}

void attempt_spawn_local_player(rf::Player* pp) {
    if (!g_respawn_timer_local.valid() || g_respawn_timer_local.elapsed()) {
        // allow immediate retry after local delay timer resets, only used for click spawning
        // avoids niche case delays where you click with <1 sec remaining and death anim is still playing
        rf::local_spawn_attempt_timer.set(1);

        if (rf::is_server) { // listen server hosts
            rf::multi_spawn_player_server_side(pp);
        }
        else if (pp && pp->net_data) {
            rf::send_respawn_req_packet(pp->settings.multi_character, pp->net_data->player_id);
        }
        else {
            xlog::warn("Local delayed spawn was attempted but failed");
            return;
        }
        g_local_queued_delayed_spawn = false;
        stop_draw_respawn_timer_notification();
    }
}

void local_delayed_spawn_do_frame() {
    if (!g_local_queued_delayed_spawn) {
        return; // no delayed spawn queued
    }

    if (!rf::is_multi || rf::is_dedicated_server) {
        return; // safety, should never happen
    }

    attempt_spawn_local_player(rf::local_player);
}

void reset_local_delayed_spawn() {
    stop_draw_respawn_timer_notification();
    g_respawn_timer_local.invalidate();
}

CodeInjection player_execute_action_respawn_req_patch{ // click to spawn
    0x004A6778,
    [] (auto& regs) {
        // Do not waste packets.
        if (!rf::is_server
            && rf::local_player->is_bot
            && rf::local_player->is_spawn_disabled) {
            rf::String prefix{};
            rf::String msg{"You are not allowed to spawn right now"};
            rf::multi_chat_print(msg, rf::ChatMsgColor::white_white, prefix);
            regs.eip = 0x004A67BB;
            return;
        }

        const AlpineServerConfigRules& cfg_rules = g_alpine_server_config_active_rules;
        if ((get_af_server_info().has_value() && get_af_server_info()->delayed_spawns)
            || (rf::is_server && cfg_rules.spawn_delay.enabled)) {
            g_local_queued_delayed_spawn = true;
            regs.eip = 0x004A67BB;
        }
    }
};

CodeInjection player_dying_frame_respawn_req_patch{ // force respawn
    0x004A6DCA,
    [] (auto& regs) {
        // Do not waste packets.
        if (!rf::is_server
            && rf::local_player->is_bot
            && rf::local_player->is_spawn_disabled) {
            rf::String prefix{};
            rf::String msg{"You are not allowed to force respawn right now"};
            rf::multi_chat_print(msg, rf::ChatMsgColor::white_white, prefix);
            regs.eip = 0x004A6DF8;
            return;
        }

        const AlpineServerConfigRules& cfg_rules = g_alpine_server_config_active_rules;
        if ((get_af_server_info().has_value() && get_af_server_info()->delayed_spawns)
            || (rf::is_server && cfg_rules.spawn_delay.enabled)) {
            g_local_queued_delayed_spawn = true;
            regs.eip = 0x004A6DF8;
        }
    }
};

FunHook<rf::Player*(bool)> player_create_hook{
    0x004A3310,
    [](bool is_local) {
        rf::Player* player = player_create_hook.call_target(is_local);
        multi_init_player(player);
        return player;
    },
};

FunHook<void(rf::Player*)> player_destroy_hook{
    0x004A35C0,
    [](rf::Player* player) {
        // Must run before any other subsystem frees state: if the engine is deleting
        // the virtual demo recorder, the demo module has to drop its raw pointer here
        // or it dangles (C1). Cheap no-op when no recording is active.
        demo_record_on_player_deleted(player);
        multi_spectate_on_destroy_player(player);
        bagman_on_player_disconnect(player);
        salvage_on_player_disconnect(player);
        sprays_on_player_destroyed(player);
        pit_on_player_disconnect(player);
        gungame_on_player_disconnect(player);
        vehicle_on_player_disconnect(player);
        accuracy_stats_on_player_destroy(player);
        awards_on_player_destroy(player);
        mutators_on_player_destroy(player);
        if (rf::is_server) {
            // Must run while PlayerAdditionalData is still alive, since the leave
            // event carries the player's partial-game summary.
            afstats::on_player_leave(player);
            remove_ready_player_silent(player);
            server_vote_on_player_leave(player);
            if (player->is_bot) {
                g_bot_profile_slots.release_slot(player);
                server_bots_on_player_destroyed(player);
            }
            if (player->net_data) {
                g_select_weapon_done_timestamp[player->net_data->player_id].invalidate();
                // Reset the rcon brute-force throttle/session for this address.
                clear_rcon_state_for_addr(player->net_data->addr);
            }
        }
        // Before the engine frees this player, drop any dangling spectatee
        // back-reference other players hold to it. The engine frees net_data
        // without nulling these, so a stale spectatee pointer would be a
        // use-after-free (e.g. af_set_player_spectatee's old_target notify).
        for (rf::Player& other : SinglyLinkedList{rf::player_list}) {
            if (&other == player) continue;
            if (other.spectatee.value_or(nullptr) == player) {
                other.spectatee = std::nullopt;
            }
        }
        player_destroy_hook.call_target(player);
    },
};

FunHook<rf::Entity*(rf::Player*, int, const rf::Vector3*, const rf::Matrix3*, int)> player_create_entity_hook{
    0x004A4130,
    [](rf::Player* pp, int entity_type, const rf::Vector3* pos, const rf::Matrix3* orient, int multi_entity_index) {
        rf::Entity* ep = player_create_entity_hook.call_target(pp, entity_type, pos, orient, multi_entity_index);

        // The riot shield break latch is only cleared by the fpgun break completion,
        // which cannot run if the shield broke on the hit that killed the holder.
        if (pp && pp == rf::local_player) {
            rf::fpgun_riot_shield_breaking = false;
        }

        if (ep) {
            multi_spectate_player_create_entity_post(pp, ep);
            if (pp->is_bot) {
                ep->ai.ep = ep;
                ep->ai.current_path.waypoint_list_index = -1;
                ep->ai.current_path.goal_waypoint_index = -1;
                ep->ai.current_path.owner_handle = ep->handle;
                ep->ai.default_waypoint_path = -1;
                ep->ai.default_waypoint_path_flags = 0;
                ep->ai.target_handle = -1;
                ep->ai.look_at_handle = -1;
                ep->ai.shoot_at_handle = -1;
                ep->ai.danger_weapon_handle = -1;
                rf::ai_set_mode(&ep->ai, rf::AI_MODE_CHASE, -1, -1);
                rf::ai_set_submode(&ep->ai, rf::AI_SUBMODE_NONE);
            }
            if (server_bot_from_player(pp)) {
                // Simulated from its own ai.ci and control_data like the local player, not from interp.
                ep->p_data.flags &= ~rf::PF_NET_PLAYER;
            }
        }
        if (pp == rf::local_player) {
            // Update sound listener position so respawn sound is not classified as too quiet to play
            rf::Vector3 cam_pos = rf::camera_get_pos(pp->cam);
            rf::Matrix3 cam_orient = rf::camera_get_orient(pp->cam);
            rf::snd_update_sounds(cam_pos, rf::zero_vector, cam_orient);
            reset_local_delayed_spawn();
            multi_hud_on_local_spawn();
        }
        return ep;
    },
};

bool should_swap_weapon_alt_fire(rf::Player* player)
{
    auto* entity = rf::entity_from_handle(player->entity_handle);
    if (!entity) {
        return false;
    }

    // Check if local entity is attached to a parent (vehicle or torret)
    auto* parent = rf::entity_from_handle(entity->host_handle);
    if (parent) {
        return false;
    }

    if (g_alpine_game_config.swap_ar_controls && entity->ai.current_primary_weapon == rf::assault_rifle_weapon_type)
        return true;

    if (g_alpine_game_config.swap_gn_controls && entity->ai.current_primary_weapon == rf::grenade_weapon_type)
        return true;

    if (g_alpine_game_config.swap_sg_controls && entity->ai.current_primary_weapon == rf::shotgun_weapon_type)
        return true;

    return false;
}

bool is_player_weapon_on(rf::Player* player, bool alt_fire) {
    if (!player) {
        player = rf::local_player;
    }
    auto* entity = rf::entity_from_handle(player->entity_handle);
    bool is_continous_fire = rf::entity_weapon_is_on(entity->handle, entity->ai.current_primary_weapon);
    bool is_alt_fire_flag_set = (entity->ai.ai_flags & rf::AIF_ALT_FIRE) != 0;
    if (should_swap_weapon_alt_fire(player)) {
        is_alt_fire_flag_set = !is_alt_fire_flag_set;
    }
    return is_continous_fire && is_alt_fire_flag_set == alt_fire;
}

FunHook<void(rf::Player*, bool, bool)> player_fire_primary_weapon_hook{
    0x004A4E80,
    [](rf::Player* player, bool alt_fire, bool was_pressed) {
        // A listen host would otherwise fire twice: here and from the vehicle module's server pass.
        if (vehicle_suppress_local_fire(player)) {
            return;
        }
        if (should_swap_weapon_alt_fire(player)) {
            alt_fire = !alt_fire;
        }
        // The stock path writes its post-shot fire-wait onto ai.next_fire_primary whichever trigger
        // fired, so restore the untouched trigger's timestamp across the predicted shot.
        rf::Entity* vehicle = nullptr;
        if (rf::is_multi && !rf::is_server) {
            vehicle = vehicle_ridden_hull(rf::entity_from_handle(player->entity_handle));
        }
        if (vehicle) {
            const rf::Timestamp saved_primary = vehicle->ai.next_fire_primary;
            const rf::Timestamp saved_secondary = vehicle->ai.next_fire_secondary;
            player_fire_primary_weapon_hook.call_target(player, alt_fire, was_pressed);
            if (alt_fire) {
                vehicle->ai.next_fire_primary = saved_primary;
            }
            else {
                vehicle->ai.next_fire_secondary = saved_secondary;
            }
            return;
        }
        player_fire_primary_weapon_hook.call_target(player, alt_fire, was_pressed);
    },
};

CodeInjection stop_continous_primary_fire_patch{
    0x00430EC5,
    [](auto& regs) {
        rf::Entity* entity = regs.esi;
        if (is_player_weapon_on(entity->local_player, false)) {
            regs.eip = 0x00430EDF;
        }
        else {
            regs.eip = 0x00430EF2;
        }
    }
};

CodeInjection stop_continous_alternate_fire_patch{
    0x00430F09,
    [](auto& regs) {
        rf::Entity* entity = regs.esi;
        if (is_player_weapon_on(entity->local_player, true)) {
            regs.eip = 0x00430F23;
        }
        else {
            regs.eip = 0x00430F36;
        }
    }
};

ConsoleCommand2 swap_assault_rifle_controls_cmd{
    "cl_swaparcontrols",
    []() {
        setting_console_set("swap_ar_controls", "toggle");
        rf::console::print("Swap Assault Rifle controls: {}", g_alpine_game_config.swap_ar_controls ? "enabled" : "disabled");
    },
    "Swap Assault Rifle controls",
};

ConsoleCommand2 swap_grenade_controls_cmd{
    "cl_swapgrenadecontrols",
    []() {
        setting_console_set("swap_gn_controls", "toggle");
        rf::console::print("Swap Grenade controls: {}", g_alpine_game_config.swap_gn_controls ? "enabled" : "disabled"); 
    },
    "Swap Grenade controls",
};

ConsoleCommand2 swap_shotgun_controls_cmd{
    "cl_swapsgcontrols",
    []() {
        setting_console_set("swap_sg_controls", "toggle");
        rf::console::print("Swap Shotgun controls: {}", g_alpine_game_config.swap_sg_controls ? "enabled" : "disabled"); 
    },
    "Swap Shotgun controls",
};

ConsoleCommand2 mp_join_beep_cmd{
    "mp_join_beep",
    [] {
        setting_console_set("player_join_beep", "toggle");
        rf::console::print(
            "Beeps upon player joins are {}",
            g_alpine_game_config.player_join_beep ? "enabled" : "disabled"
        );
    },
    "Toggles beeps upon player joins, if your window is out of focus",
};

ConsoleCommand2 mp_join_flash_cmd{
    "mp_join_flash",
    [] {
        setting_console_set("player_join_flash", "toggle");
        rf::console::print(
            "Window flashes upon player joins are {}",
            g_alpine_game_config.player_join_flash ? "enabled" : "disabled"
        );
    },
    "Toggles window flashes upon player joins, if your window is out of focus",
};

ConsoleCommand2 mp_set_character_cmd{
    "mp_character",
    [](std::optional<int> character_index) {
        rf::Player* player = rf::local_player;
        if (!player) {
            rf::console::print("Local player is invalid.");
            return;
        }

        if (character_index.has_value()) {
            auto index = character_index.value();
            if (index < 0 || index >= rf::num_multi_characters) {
                rf::console::print("Invalid character index {}. Valid range is 0-{}.",
                    index, std::max(0, rf::num_multi_characters - 1));
                return;
            }

            setting_console_set("multi_character", std::to_string(index));
        }

        rf::console::print("Multiplayer character index is {}.", player->settings.multi_character);
    },
    "Get multiplayer character index or set by index",
    "mp_character <index>",
};

FunHook<void(rf::Player*, int)> player_make_weapon_current_selection_hook{
    0x004A4980,
    [](rf::Player* player, int weapon_type) {
        player_make_weapon_current_selection_hook.call_target(player, weapon_type);
        rf::Entity* entity = rf::entity_from_handle(player->entity_handle);
        if (entity && rf::is_multi) {
            // Reset impact delay timers when switching weapon (except in SP because of speedrunners)
            entity->ai.create_weapon_delay_timestamps[0].invalidate();
            entity->ai.create_weapon_delay_timestamps[1].invalidate();
            // Reset burst counters and timers
            entity->ai.primary_burst_fire_remaining = 0;
            entity->ai.secondary_burst_fire_remaining = 0;
            entity->ai.primary_burst_fire_next_timestamp.invalidate();
            entity->ai.secondary_burst_fire_next_timestamp.invalidate();
        }
    },
};

void __fastcall player_execute_action_timestamp_set_new(rf::Timestamp* fire_wait_timer, int, int value)
{
    rf::Entity* ep = rf::local_player_entity;
    if (ep && fire_wait_timer == &ep->ai.next_fire_primary) {
        value = haste_scale_ms(ep, value);
    }
    if (!fire_wait_timer->valid() || fire_wait_timer->time_until() < value) {
        fire_wait_timer->set(value);
    }
}

CallHook<void __fastcall(rf::Timestamp*, int, int)> player_execute_action_timestamp_set_fire_wait_patch{
    {0x004A62C2u, 0x004A6325u},
    &player_execute_action_timestamp_set_new,
};

FunHook<void(rf::Player*, rf::ControlConfigAction, bool)> player_execute_action_hook{
    0x004A6210,
    [](rf::Player* player, rf::ControlConfigAction action, bool was_pressed) {
        if (demo_controls_ui_execute_action(action, was_pressed)) {
            return; // demo playback controls (USE popup toggle, seek/pause keys)
        }
        if (multi_spectate_execute_action(action, was_pressed)) {
            return;
        }
        if (zipline_execute_action(player, action)) {
            return;
        }
        // A turret operator's or jeep gunner's alt is his zoom, read from the raw control state. Stock
        // would run his hand weapon's alt route, which can fire the gun locally where the server never
        // hears it. A dying gunner still needs alt: it is his respawn request.
        if (action == rf::CC_ACTION_SECONDARY_ATTACK && rf::is_multi) {
            rf::Entity* ep = rf::entity_from_handle(player->entity_handle);
            rf::Entity* hull = ep && !rf::entity_is_dying(ep) ? vehicle_ridden_hull(ep) : nullptr;
            if (hull && vehicle_alt_fire_zooms(hull) && vehicle_firing_seat_occupant(hull) == ep) {
                return;
            }
        }
        player_execute_action_hook.call_target(player, action, was_pressed);
    },
};

FunHook<bool(rf::Player*)> player_is_local_hook{
    0x004A68D0,
    [](rf::Player* player) {
        if (multi_spectate_is_spectating()) {
            return false;
        }
        return player_is_local_hook.call_target(player);
    }
};

// Any player without an entity has entity_handle -1, so the stock lookup would resolve "no killer" to one of them.
FunHook<rf::Player*(int)> player_from_entity_handle_hook{
    0x004A3740,
    [](int entity_handle) -> rf::Player* {
        if (entity_handle == -1) {
            return nullptr;
        }
        return player_from_entity_handle_hook.call_target(entity_handle);
    }
};

bool player_is_dead_and_not_spectating(rf::Player* player)
{
    if (multi_spectate_is_spectating() || !g_alpine_game_config.death_bars) {
        return false;
    }
    return rf::player_is_dead(player);
}

CallHook player_is_dead_red_bars_hook{0x00432A52, player_is_dead_and_not_spectating};
CallHook player_is_dead_scoreboard_hook{0x00437BEE, player_is_dead_and_not_spectating};
CallHook player_is_dead_scoreboard2_hook{0x00437C25, player_is_dead_and_not_spectating};

static bool player_is_dying_and_not_spectating(rf::Player* player)
{
    if (multi_spectate_is_spectating() || !g_alpine_game_config.death_bars) {
        return false;
    }
    return rf::player_is_dying(player);
}

CallHook player_is_dying_red_bars_hook{0x00432A5F, player_is_dying_and_not_spectating};
CallHook player_is_dying_scoreboard_hook{0x00437C01, player_is_dying_and_not_spectating};
CallHook player_is_dying_scoreboard2_hook{0x00437C36, player_is_dying_and_not_spectating};

bool player_death_bars_visible(rf::Player* player)
{
    return player_is_dead_and_not_spectating(player) || player_is_dying_and_not_spectating(player);
}

// Report our locally-selected mp character to the server whenever it changes,
// so server-driven spawns (round modes) and the first post-join spawn use it
// instead of the default.
void multi_character_sync_client_do_frame() {
    static int last_reported = -1;

    if (rf::is_server || !rf::is_multi || !rf::local_player) {
        last_reported = -1;
        return;
    }
    if (rf::gameseq_get_state() != rf::GameState::GS_GAMEPLAY) {
        return;
    }

    const int cur = rf::local_player->settings.multi_character;
    if (cur != last_reported) {
        af_send_character_request(cur);
        last_reported = cur;
    }
}

FunHook<void()> players_do_frame_hook{
    0x004A26D0,
    []() {
        players_do_frame_hook.call_target();
        multi_character_sync_client_do_frame();
        if (multi_spectate_is_spectating()) {
            rf::Player* target = multi_spectate_get_target_player();
            rf::hud_do_frame(target);
        }
        else {
            local_delayed_spawn_do_frame(); // try to spawn if a delayed spawn is queued
        }
    },
};

// Stock 0x004A7520 is exactly local_screen_flash(local_player, 255, 0, 0, 128), so the fallback
// here is what every caller drew before.
void player_damage_feedback()
{
    if (g_alpine_game_config.damage_flash == 0) {
        return;
    }
    // Mask 0 arms a radial hit. The directional indicator call that follows on both the SP and
    // MP damage paths converts it to screen edges when it lands in the same frame. Falls back to
    // the flash when the vignette has no D3D11 renderer to draw on.
    if (g_alpine_game_config.damage_flash == 2 && gr::d3d11::trigger_damage_vignette(0)) {
        return;
    }
    rf::local_screen_flash(rf::local_player, 255, 0, 0, 128);
}

FunHook<void()> player_do_damage_screen_flash_hook{
    0x004A7520,
    []() {
        player_damage_feedback();
    },
};

// Sets Player::flags bits 13-16 from a 4-way front/left/back/right mask. Only fires for the
// local player with a non-zero mask, so it is the directional feed for the vignette.
FunHook<void(rf::Player*, unsigned)> player_start_hud_damage_indicators_hook{
    0x004A5AF0,
    [](rf::Player* pp, unsigned dir_mask) {
        player_start_hud_damage_indicators_hook.call_target(pp, dir_mask);
        // Stock is a no-op for mask 0; only player_damage_feedback's explicit 0 means "radial".
        if (pp == rf::local_player && g_alpine_game_config.damage_flash == 2 && (dir_mask & 0xF) != 0) {
            gr::d3d11::trigger_damage_vignette(dir_mask);
        }
    },
};

// Fall damage (0x0049CD80) plays its hit indicators and camera shake locally whether or not the
// server deals the damage. Stock obj_apply_damage drops fall damage when neither flag is set, and
// clients get the server's flags in join_accept (Alpine servers resync later changes).
CodeInjection fall_damage_feedback_injection{
    0x0049CEDF,
    [](auto& regs) {
        if (g_alpine_game_config.hide_disabled_fall_damage_feedback && rf::is_multi
            && (rf::netgame.flags & (rf::NG_FLAG_FALL_DAMAGE | rf::NG_FLAG_REAL_FALL_DAMAGE)) == 0) {
            regs.eip = 0x0049CF34;
        }
    },
};

ConsoleCommand2 hide_disabled_fall_damage_feedback_cmd{
    "cl_hidenofalldamage",
    []() {
        setting_console_set("hide_disabled_fall_damage_feedback", "toggle");
        rf::console::print("Fall feedback on servers without fall damage is {}",
                           g_alpine_game_config.hide_disabled_fall_damage_feedback ? "hidden" : "shown");
    },
    "Toggle hiding fall damage feedback on servers with fall damage disabled",
};

ConsoleCommand2 damage_screen_flash_cmd{
    "cl_damageflash",
    [](std::optional<int> level_opt) {
        if (level_opt) {
            setting_console_set("damage_flash", std::to_string(level_opt.value()));
        }
        rf::console::print("Damage feedback level is {}", g_alpine_game_config.damage_flash);
    },
    "Damage feedback: 0 off, 1 screen flash, 2 edge vignette (D3D11 only)",
    "cl_damageflash <0-2>",
};

ConsoleCommand2 spectate_damage_screen_flash_cmd{
    "cl_damageflash_spectator",
    []() {
        setting_console_set("spectate_damage_screen_flash", "toggle");
        rf::console::print("Spectator damage screen flash effect is {}", g_alpine_game_config.spectate_damage_screen_flash ? "enabled" : "disabled");
    },
    "Toggle damage screen flash effect while spectating",
};

ConsoleCommand2 weapon_explosion_flash_lights_cmd{
    "cl_explosionflashweapons",
    []() {
        setting_console_set("explosion_weapon_flash_lights", "toggle");
        rf::console::print("Explosion flash lights from weapons are {}",
            g_alpine_game_config.explosion_weapon_flash_lights ? "enabled" : "disabled");
    },
    "Toggle explosion flash dynamic lights from weapons (Direct3D 11 renderer only)",
};

ConsoleCommand2 env_explosion_flash_lights_cmd{
    "cl_explosionflashenv",
    []() {
        setting_console_set("explosion_env_flash_lights", "toggle");
        rf::console::print("Explosion flash lights from environmental sources are {}",
            g_alpine_game_config.explosion_env_flash_lights ? "enabled" : "disabled");
    },
    "Toggle explosion flash dynamic lights from environmental sources (Direct3D 11 renderer only)",
};

ConsoleCommand2 burning_entity_lights_cmd{
    "cl_burningentityglow",
    []() {
        setting_console_set("burning_entity_lights", "toggle");
        rf::console::print("Dynamic light glow from burning entities is {}",
            g_alpine_game_config.burning_entity_lights ? "enabled" : "disabled");
    },
    "Toggle dynamic light glow from burning entities (Direct3D 11 renderer only)",
};

void play_local_sound_3d(uint16_t sound_id, rf::Vector3 pos, int group, float volume) {
    rf::snd_play_3d(sound_id, pos, volume, rf::Vector3{}, group);
}

int play_local_sound_2d(uint16_t sound_id, int group, float volume) {
    return rf::snd_play(sound_id, group, 0.0f, volume);
}

void play_local_hit_sound(uint8_t victim_player_id, int victim_hull_handle, bool died) {
    if (!g_alpine_game_config.play_hit_sounds) {
        return; // turned off
    }

    static rf::TimestampRealtime hit_sound_timestamp;
    static bool last_hit_sound_was_died = false;
    const int interval_ms = g_alpine_game_config.hit_sound_min_interval_ms;
    if (interval_ms > 0) {
        const bool recently_played = hit_sound_timestamp.valid() && !hit_sound_timestamp.elapsed();
        if (recently_played && !(died && !last_hit_sound_was_died)) {
            return;
        }
        hit_sound_timestamp.set(interval_ms);
    }
    else {
        hit_sound_timestamp.invalidate();
    }

    // Each hit on the same victim within the damage number merge window of the last climbs a step in pitch; a new
    // victim restarts the streak, and a kill ends it and always plays at its own pitch.
    constexpr float streak_pitch_step = 0.06f;
    constexpr int streak_max_steps = 6;
    static rf::TimestampRealtime streak_timestamp;
    static int streak = 0;
    static uint8_t streak_player_id = 0;
    static int streak_hull_handle = -1;
    const bool same_victim = streak_player_id == victim_player_id && streak_hull_handle == victim_hull_handle;
    streak = same_victim && streak_timestamp.valid() && !streak_timestamp.elapsed()
        ? std::min(streak + 1, streak_max_steps)
        : 0;
    streak_timestamp.set(damage_number_merge_ms);
    streak_player_id = victim_player_id;
    streak_hull_handle = victim_hull_handle;
    if (died) {
        streak_timestamp.invalidate();
    }

    const int instance = play_local_sound_2d(get_custom_sound_id(died ? 3 : 2), 0, 1.0f);
    if (g_alpine_game_config.hit_sound_streak_pitch && !died && streak > 0) {
        snd_instance_set_pitch(instance, 1.0f + streak_pitch_step * streak);
    }
    last_hit_sound_was_died = died;
}

ConsoleCommand2 tauntsound_cmd{
    "mp_taunts",
    []() {
        setting_console_set("play_taunt_sounds", "toggle");
        rf::console::print("Voice lines for multiplayer taunts are {}", g_alpine_game_config.play_taunt_sounds ? "enabled" : "disabled");
    },
    "Toggle whether to play voice lines for taunts used by players in multiplayer",
    "mp_taunts",
};

ConsoleCommand2 localhitsound_cmd{
    "cl_hitsounds",
    []() {
        setting_console_set("play_hit_sounds", "toggle");
        rf::console::print("Playing of hit sounds is {}", g_alpine_game_config.play_hit_sounds ? "enabled" : "disabled");
    },
    "Toggle whether to play a sound when you hit players in multiplayer (if enabled by an Alpine Faction server)",
    "cl_hitsounds",
};

ConsoleCommand2 hit_sound_interval_cmd{
    "cl_hitsounds_min_interval",
    [](std::optional<int> interval_ms) {
        if (interval_ms) {
            setting_console_set("hit_sound_min_interval_ms", std::to_string(interval_ms.value()));
        }
        rf::console::print("Hit sound minimum interval is {} ms.", g_alpine_game_config.hit_sound_min_interval_ms);
    },
    "Set a minimum interval between damage notification hit sounds in milliseconds",
};

ConsoleCommand2 hit_sound_streak_pitch_cmd{
    "cl_hitsounds_streakpitch",
    []() {
        g_alpine_game_config.hit_sound_streak_pitch = !g_alpine_game_config.hit_sound_streak_pitch;
        rf::console::print("Hit sound pitch rising with consecutive hits is {}",
                           g_alpine_game_config.hit_sound_streak_pitch ? "enabled" : "disabled");
    },
    "Toggle whether hit sounds rise in pitch as consecutive hits land",
    "cl_hitsounds_streakpitch",
};

ConsoleCommand2 location_ping_display_cmd{
    "cl_locationpings",
    []() {
        setting_console_set("show_location_pings", "toggle");
        rf::console::print("Location pinging is {}", g_alpine_game_config.show_location_pings ? "enabled" : "disabled");
    },
    "Toggle whether location pinging is enabled (only available in team gametypes and in RUN)",
    "cl_locationpings",
};

ConsoleCommand2 set_autoswitch_fire_wait_cmd{
    "cl_autoswitchfirewait",
    [](std::optional<int> new_fire_wait) {
        if (new_fire_wait) {
            setting_console_set("suppress_autoswitch_fire_wait", std::to_string(new_fire_wait.value()));
        }
        rf::console::print("Your suppress autoswitch fire wait is {}.", g_alpine_game_config.suppress_autoswitch_fire_wait);
    },
    "Set a minimum delay after firing a weapon before autoswitch can trigger",
};

void ping_looked_at_location() {
    if (!rf::is_multi) {
        return;
    }

    if (!g_alpine_game_config.show_location_pings) {
        rf::String msg{"Failed to ping location because the setting is turned off"};
        rf::String prefix;
        rf::multi_chat_print(msg, rf::ChatMsgColor::white_white, prefix);
        return;
    }

    if (!get_af_server_info().has_value() || !get_af_server_info()->location_pinging) {
        rf::String msg{"This server does not allow you to ping locations"};
        rf::String prefix;
        rf::multi_chat_print(msg, rf::ChatMsgColor::white_white, prefix);
        return;
    }

    if (!multi_is_team_game_type() && !gt_is_run()) {
        rf::String msg{"Location pinging is only available in team gametypes"};
        rf::String prefix;
        rf::multi_chat_print(msg, rf::ChatMsgColor::white_white, prefix);
        return;
    }

    // Get the point the player is looking at
    rf::Player* player = rf::local_player;
    if (!player || !player->cam) {
        return; // check player and camera are valid
    }

    // Raycast from the player camera
    rf::Vector3 p0 = rf::camera_get_pos(player->cam);
    rf::Matrix3 orient = rf::camera_get_orient(player->cam);
    rf::Vector3 p1 = p0 + orient.fvec * 10000.0f;

    // Perform raycast
    rf::LevelCollisionOut col_info;
    col_info.face = nullptr;
    col_info.obj_handle = -1;
    rf::Entity* entity = rf::entity_from_handle(player->entity_handle);
    bool hit = rf::collide_linesegment_level_for_multi(p0, p1, entity, nullptr, &col_info, 0.1f, false, 1.0f);

    if (!hit) {
        return; // If no hit, do not proceed with the ping
    }

    // Only action ping if there's a valid hit
    af_send_ping_location_req_packet(&col_info.hit_point);                    // Send to server
    add_location_ping_world_hud_sprite(col_info.hit_point, player->name, -1); // Render locally
}

ConsoleCommand2 death_bars_cmd{
    "mp_deathbars",
    []() {
        setting_console_set("death_bars", "toggle");
        rf::console::print("Death bars are {}", g_alpine_game_config.death_bars ? "enabled" : "disabled");
    },
    "Toggle red bars at the top and bottom of screen when dead",
};

CallHook<void(rf::VMesh*, rf::Vector3*, rf::Matrix3*, void*)> player_cockpit_vmesh_render_hook{
    0x004A7907,
    [](rf::VMesh *vmesh, rf::Vector3 *pos, rf::Matrix3 *orient, void *params) {
        // Must land ahead of the driller stretch below, which has to be the last correction applied.
        rf::Vector3 view_pos;
        rf::Matrix3 view_orient;
        if (vehicle_cockpit_view_pose(&view_pos, &view_orient)) {
            pos = &view_pos;
            orient = &view_orient;
        }

        rf::Matrix3 new_orient = *orient;

        if (string_iequals(rf::vmesh_get_name(vmesh), "driller01.vfx")) {
            float m = static_cast<float>(rf::gr::screen_width()) / static_cast<float>(rf::gr::screen_height()) / (4.0f / 3.0f);
            new_orient.rvec *= m;
        }

        // Drawn outside obj_render
        ScopedMeshObjectMaterial material{rf::MATERIAL_METAL};
        player_cockpit_vmesh_render_hook.call_target(vmesh, pos, &new_orient, params);
    }
};

CodeInjection sr_load_player_weapon_anims_injection{
    0x004B4F9E,
    [](auto& regs) {
        rf::Entity *ep = regs.ebp;
        static auto& entity_update_weapon_animations = addr_as_ref<void(void*, int)>(0x0042AB20);
        entity_update_weapon_animations(ep, ep->ai.current_primary_weapon);
    },
};

float map_range(float value, float old_min, float old_max, float new_min, float new_max)
{
    value = std::max(old_min, std::min(value, old_max));
    return ((value - old_min) / (old_max - old_min)) * (new_max - new_min) + new_min;
}

static rf::Vector3 player_headlamp_pos(const rf::Entity* ep)
{
    // No weapon shows from a seat
    if (ep->host_handle != -1) {
        return ep->eye_pos;
    }
    rf::Vector3 eye_pos = ep->eye_pos;
    const rf::Vector3 offset = ep->eye_orient.transform_vector(headlamp_offset);
    const float distance = offset.len();
    const rf::Vector3 dir = offset / distance;
    rf::Vector3 end = eye_pos + dir * (distance + headlamp_wall_clearance);
    rf::PCollisionOut collision{};
    collision.obj_handle = -1;
    if (!rf::collide_linesegment_world(eye_pos, end, 0, &collision)) {
        return eye_pos + offset;
    }
    const float hit_distance = ep->eye_pos.distance_to(collision.hit_point);
    return ep->eye_pos + dir * std::clamp(hit_distance - headlamp_wall_clearance, 0.0f, distance);
}

static int player_headlamp_create_spotlight(const rf::Entity* ep)
{
    const rf::PlayerHeadlampSettings& settings = g_local_headlamp_settings;
    rf::Vector3 pos = player_headlamp_pos(ep);
    rf::Vector3 dir = ep->eye_pos + ep->eye_orient.fvec * headlamp_convergence_distance - pos;
    dir.normalize();
    const float cone = settings.cone_angle * (std::numbers::pi_v<float> / 180.0f);
    const int handle = rf::gr::light_create_spotlight(
        &pos, &dir, cone * (1.0f - settings.cone_softness), cone, settings.max_range,
        settings.intensity * headlamp_intensity_scale, settings.r, settings.g, settings.b, true,
        rf::gr::SHADOWCAST_RUNTIME, 0.0f, headlamp_attenuation, false);
    // From a seat, the vehicle around the eye must not block it
    gr_light_set_owner(handle, ep->host_handle != -1 ? ep->host_handle : ep->handle);
    return handle;
}

// Stock lights the spot the headlamp shines on, at hit_pos
CallHook<int(rf::Vector3*, float, float, float, float, float, bool, rf::gr::LightShadowcastCondition, int)>
    player_headlamp_light_create_hook{
        0x004A6B0F,
        [](rf::Vector3* hit_pos, float radius, float intensity, float r, float g, float b, bool dynamic,
           rf::gr::LightShadowcastCondition shadow_condition, int atten_algo) {
            const rf::Entity* ep = rf::local_player_entity;
            if (is_d3d11()) {
                return player_headlamp_create_spotlight(ep);
            }

            float dist = ep->eye_pos.distance_to(*hit_pos);
            radius *= sqrt(dist);

            // Used from the next frame on
            float mapped_dist = map_range(dist, 0.0f, g_local_headlamp_settings.max_range, 1.0f, 0.05f);
            rf::g_player_flashlight_intensity = g_local_headlamp_settings.intensity * mapped_dist;
            return player_headlamp_light_create_hook.call_target(hit_pos, radius, intensity, r, g, b, dynamic,
                                                                 shadow_condition, atten_algo);
        },
    };

void player_multi_level_post_init() {
    g_local_queued_delayed_spawn = false;
    stop_draw_respawn_timer_notification();
}

// called on game start and during each level post init
void update_player_flashlight() {

    //color
    if (g_alpine_level_info_config.is_option_loaded(rf::level.filename, AlpineLevelInfoID::PlayerHeadlampColor)) {
        auto headlamp_color =
            get_level_info_value<uint32_t>(AlpineLevelInfoID::PlayerHeadlampColor);
        float _a;

        std::tie(g_local_headlamp_settings.r,
            g_local_headlamp_settings.g,
            g_local_headlamp_settings.b,
            _a) = // alpha is discarded
            extract_normalized_color_components(headlamp_color);
    }
    else if (g_alpine_options_config.is_option_loaded(AlpineOptionID::PlayerHeadlampColor)) {
        auto headlamp_color = get_option_value<uint32_t>(AlpineOptionID::PlayerHeadlampColor);
        float _a;

        std::tie(g_local_headlamp_settings.r,
            g_local_headlamp_settings.g,
            g_local_headlamp_settings.b,
            _a) = // alpha is discarded
            extract_normalized_color_components(headlamp_color);
    }
    else {
        g_local_headlamp_settings.r = 1.0f;
        g_local_headlamp_settings.g = 0.872f;
        g_local_headlamp_settings.b = 0.75f;
    }

    //intensity
    if (g_alpine_level_info_config.is_option_loaded(rf::level.filename, AlpineLevelInfoID::PlayerHeadlampIntensity)) {
        g_local_headlamp_settings.intensity = std::clamp(
            get_level_info_value<float>(AlpineLevelInfoID::PlayerHeadlampIntensity), 0.0f, 0.99f);
    }
    else if (g_alpine_options_config.is_option_loaded(AlpineOptionID::PlayerHeadlampIntensity)) {
        g_local_headlamp_settings.intensity =
            std::clamp(get_option_value<float>(AlpineOptionID::PlayerHeadlampIntensity), 0.0f, 0.99f);
    }    
    else {
        g_local_headlamp_settings.intensity = 0.6f;
    }

    //range
    if (g_alpine_level_info_config.is_option_loaded(rf::level.filename, AlpineLevelInfoID::PlayerHeadlampRange)) {
        g_local_headlamp_settings.max_range =
            get_level_info_value<float>(AlpineLevelInfoID::PlayerHeadlampRange);
    }
    else if (g_alpine_options_config.is_option_loaded(AlpineOptionID::PlayerHeadlampRange)) {
        g_local_headlamp_settings.max_range = get_option_value<float>(AlpineOptionID::PlayerHeadlampRange);
    }    
    else {
        g_local_headlamp_settings.max_range = is_d3d11() ? headlamp_default_reach : 20.0f;
    }

    //radius
    if (g_alpine_level_info_config.is_option_loaded(rf::level.filename, AlpineLevelInfoID::PlayerHeadlampRadius)) {
        g_local_headlamp_settings.base_radius =
            get_level_info_value<float>(AlpineLevelInfoID::PlayerHeadlampRadius);
    }
    else if (g_alpine_options_config.is_option_loaded(AlpineOptionID::PlayerHeadlampRadius)) {
        g_local_headlamp_settings.base_radius = get_option_value<float>(AlpineOptionID::PlayerHeadlampRadius);
    }
    else {
        g_local_headlamp_settings.base_radius = 3.25f;
    }

    //cone angle
    if (g_alpine_level_info_config.is_option_loaded(rf::level.filename, AlpineLevelInfoID::PlayerHeadlampConeAngle)) {
        g_local_headlamp_settings.cone_angle = std::clamp(
            get_level_info_value<float>(AlpineLevelInfoID::PlayerHeadlampConeAngle), 1.0f, 160.0f);
    }
    else if (g_alpine_options_config.is_option_loaded(AlpineOptionID::PlayerHeadlampConeAngle)) {
        g_local_headlamp_settings.cone_angle =
            std::clamp(get_option_value<float>(AlpineOptionID::PlayerHeadlampConeAngle), 1.0f, 160.0f);
    }
    else {
        g_local_headlamp_settings.cone_angle = headlamp_default_cone_angle;
    }

    //cone softness
    if (g_alpine_level_info_config.is_option_loaded(rf::level.filename, AlpineLevelInfoID::PlayerHeadlampConeSoftness)) {
        g_local_headlamp_settings.cone_softness = std::clamp(
            get_level_info_value<float>(AlpineLevelInfoID::PlayerHeadlampConeSoftness), 0.0f, 1.0f);
    }
    else if (g_alpine_options_config.is_option_loaded(AlpineOptionID::PlayerHeadlampConeSoftness)) {
        g_local_headlamp_settings.cone_softness =
            std::clamp(get_option_value<float>(AlpineOptionID::PlayerHeadlampConeSoftness), 0.0f, 1.0f);
    }
    else {
        g_local_headlamp_settings.cone_softness = headlamp_default_cone_softness;
    }

    // Write the values
    AsmWriter{0x004A6AF9}.push(std::bit_cast<int32_t>(g_local_headlamp_settings.b)); // Blue (stock 1.0f)
    AsmWriter{0x004A6AFE}.push(std::bit_cast<int32_t>(g_local_headlamp_settings.g)); // Green (stock 1.0f)
    AsmWriter{0x004A6B03}.push(std::bit_cast<int32_t>(g_local_headlamp_settings.r)); // Red (stock 1.0f)

    // range defined in player_headlamp_light_create_hook
    //*reinterpret_cast<float*>(0x005A0100) = g_local_headlamp_settings.max_range;     // max range (stock 12.0)
    *reinterpret_cast<float*>(0x005A0108) = g_local_headlamp_settings.base_radius;   // base radius (stock 3.0)
    AsmWriter{0x004A6AF3}.push(2);                                                 // attenuation algo (stock 0)
}

bool player_is_idle(const rf::Player* const player) {
    if (rf::is_server) {
        // The demo recorder never spawns and never sends activity; its idle timer
        // is never armed either, but keep the exemption explicit.
        if (player->is_observer()) {
            return false;
        }
        // Nobody is idle in a live match (players outside it are spawn-blocked anyway, below), nor once readied
        // up for one; the roster fills before match_active is set
        rf::Player* const p = const_cast<rf::Player*>(player);
        if (g_match_info.match_active || g_match_info.active_match_players.contains(p) || is_player_ready(p)) {
            return false;
        }
        // Check if the player's idle timer has elapsed
        const bool is_idle = player->idle.check_timer.valid()
            && player->idle.check_timer.elapsed();
        // Player is idle if timer has elapsed and they're not spawned
        if (!is_idle || !rf::player_is_dead(player) || player->is_spectator) {
            return false;
        }
        // ...but never when the game itself is what is keeping them unspawned.
        // Waiting players are not idle and can vote. Players who fail client
        // requirements (like not having a sufficient AF version) are not exempt.
        return !player_spawn_blocked_by_game(player);
    } else {
        return player->received_pf_status
            == std::optional{pf_pure_status::af_idle};
    }
}

FunHook<rf::Player* __fastcall(rf::Player*)> player_ctor_hook{
    0x00472AD0,
    [] (rf::Player* const player) FASTCALL_LAMBDA {
        player_ctor_hook.call_target(player);
        PlayerAdditionalData* const player_add_data =
            static_cast<PlayerAdditionalData*>(player);
        std::construct_at(player_add_data);
        return player;
    }
};

FunHook<void __fastcall(rf::Player*)> player_dtor_hook{
    0x00472B80,
    [] (rf::Player* const player) FASTCALL_LAMBDA {
        PlayerAdditionalData* const player_add_data =
            static_cast<PlayerAdditionalData*>(player);
        std::destroy_at(player_add_data);
        player_dtor_hook.call_target(player);
    }
};

void player_do_patch()
{
    // Extend `rf::Player` structure.
    AsmWriter{0x004A3329}.push<size_t>(sizeof(rf::Player));
    player_ctor_hook.install();
    player_dtor_hook.install();

    // Support player headlamp
    player_headlamp_light_create_hook.install();
    update_player_flashlight();

    // general hooks
    player_create_hook.install();
    player_destroy_hook.install();

    // Support spawn delays in ADS servers
    player_execute_action_respawn_req_patch.install();
    player_dying_frame_respawn_req_patch.install();

    // Allow swapping Assault Rifle primary and alternate fire controls
    player_fire_primary_weapon_hook.install();
    stop_continous_primary_fire_patch.install();
    stop_continous_alternate_fire_patch.install();

    // Reset impact delay timers when switching weapon to avoid delayed fire after switching
    player_make_weapon_current_selection_hook.install();

    // Fix setting fire wait timer when closing weapon switch menu
    // Note: this timer makes sense for weapons that require holding (not clicking) the control to fire (e.g. shotgun)
    player_execute_action_timestamp_set_fire_wait_patch.install();

    // spectate mode support
    player_execute_action_hook.install();
    player_create_entity_hook.install();
    player_is_local_hook.install();
    player_from_entity_handle_hook.install();

    player_is_dying_red_bars_hook.install();
    player_is_dying_scoreboard_hook.install();
    player_is_dying_scoreboard2_hook.install();

    player_is_dead_red_bars_hook.install();
    player_is_dead_scoreboard_hook.install();
    player_is_dead_scoreboard2_hook.install();

    // Increase damage for kill command in Single Player
    write_mem<float>(0x004A4DF5 + 1, 100000.0f);

    // Allow undefined mp_character in player_create_entity
    // Fixes Go_Undercover event not changing player 3rd person character
    AsmWriter(0x004A414F, 0x004A4153).nop();

    // Fix hud msg never disappearing in spectate mode
    players_do_frame_hook.install();

    // Fix jeep cockpit not rendering for any jeeps entered after the first
    AsmWriter(0x004A77C3).jmp(0x004A77FB);

    // Make sure scanner bitmap is a render target in player_allocate
    write_mem<u8>(0x004A34BF + 1, rf::bm::FORMAT_RENDER_TARGET);

    // Support disabling of damage screen flash effect
    player_do_damage_screen_flash_hook.install();

    // Directional feed for the damage vignette
    player_start_hud_damage_indicators_hook.install();
    fall_damage_feedback_injection.install();

    // Stretch driller cockpit when using a wide-screen
    player_cockpit_vmesh_render_hook.install();

    // Load correct third person weapon animations when restoring the game from a save file
    // Fixes mirror reflections and view from third person camera
    sr_load_player_weapon_anims_injection.install();

    // Change default 'Use' key to E
    write_mem<u8>(0x0043D0A3 + 1, rf::KEY_E);

    // Commands
    damage_screen_flash_cmd.register_cmd();
    hide_disabled_fall_damage_feedback_cmd.register_cmd();
    spectate_damage_screen_flash_cmd.register_cmd();
    weapon_explosion_flash_lights_cmd.register_cmd();
    env_explosion_flash_lights_cmd.register_cmd();
    burning_entity_lights_cmd.register_cmd();
    death_bars_cmd.register_cmd();
    swap_assault_rifle_controls_cmd.register_cmd();
    swap_grenade_controls_cmd.register_cmd();
    swap_shotgun_controls_cmd.register_cmd();
    mp_join_beep_cmd.register_cmd();
    mp_join_flash_cmd.register_cmd();
    mp_set_character_cmd.register_cmd();
    localhitsound_cmd.register_cmd();
    hit_sound_interval_cmd.register_cmd();
    hit_sound_streak_pitch_cmd.register_cmd();
    tauntsound_cmd.register_cmd();
    set_autoswitch_fire_wait_cmd.register_cmd();
    location_ping_display_cmd.register_cmd();
}
