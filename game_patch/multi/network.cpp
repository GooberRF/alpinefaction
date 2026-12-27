#include <array>
#include <algorithm>
#include <cstddef>
#include <cassert>
#include <cstring>
#include <format>
#include <functional>
#include <thread>
#include <mutex>
#include <cmath>
#include <tuple>
#include <utility>
#include <vector>
#include <deque>
#include <unordered_map>
#include <winsock2.h>
#include <iphlpapi.h>
#include <ws2ipdef.h>
#include <natupnp.h>
#include <timeapi.h>
#include <common/config/BuildConfig.h>
#include <common/rfproto.h>
#include <common/version/version.h>
#include <common/utils/enum-bitwise-operators.h>
#include <common/utils/int-utils.h>
#include <common/utils/list-utils.h>
#include <common/utils/os-utils.h>
#include <common/utils/string-utils.h>
#include <common/ComPtr.h>
#include <common/tlv.h>
#include <xlog/xlog.h>
#include <patch_common/CallHook.h>
#include <patch_common/FunHook.h>
#include <patch_common/CodeInjection.h>
#include <patch_common/AsmWriter.h>
#include <patch_common/ShortTypes.h>
#include <patch_common/StaticBufferResizePatch.h>
#include "network.h"
#include "server_query.h"
#include "timed_out_rejoin.h"
#include "tracker.h"
#include "multi.h"
#include "demo/demo.h"
#include "mutators.h"
#include "alpine_packets.h"
#include "obj_update_delta.h"
#include "netmeter.h"
#include "server.h"
#include "server_internal.h"
#include "listen_server_setup.h"
#include "salvage.h"
#include "scavenger.h"
#include "vehicles/vehicle.h"
#include "vehicles/vehicle_physics.h"
#include "bagman.h"
#include "gungame.h"
#include "gametype.h"
#include "sprays.h"
#include "powerups.h"
#include "vote_client.h"
#include "bots/bot_chat_manager.h"
#include "bots/bot_context_fwd.h"
#include "bots/server_bots.h"
#include "../main/main.h"
#include "../misc/discord_presence.h"
#include "../misc/vpackfile.h"
#include "../os/os.h"
#include "../hud/hud.h"
#include "../hud/multi_spectate.h"
#include "../hud/minimap.h"
#include "../rf/multi.h"
#include "../rf/gameseq.h"
#include "../rf/misc.h"
#include "../rf/player/player.h"
#include "../rf/weapon.h"
#include "../rf/entity.h"
#include "../rf/item.h"
#include "../rf/os/console.h"
#include "../rf/os/os.h"
#include "../rf/os/timer.h"
#include "../rf/os/frametime.h"
#include "../rf/os/timestamp.h"
#include "../rf/geometry.h"
#include "../rf/level.h"
#include "../rf/ui.h"
#include "../misc/misc.h"
#include "../misc/player.h"
#include "../misc/alpine_settings.h"
#include "../misc/vote_panel.h"
#include "../misc/waypoints.h"
#include "../object/object.h"
#include "../graphics/weather.h"
#include "../sound/ambience_region.h"
#include "../graphics/scene_capture.h"
#include "../os/console.h"
#include "../purefaction/pf.h"
#include "../sound/sound.h"
#include "../fflink/afstats_client.h"
#include "../fflink/afstats_events.h"
#include "../fflink/fflink_session.h"
#include "../misc/settings_registry.h"
#include "../object/zipline.h"
#include "../ui/menu_scene.h"

// NET_IFINDEX_UNSPECIFIED is not defined in MinGW headers
#ifndef NET_IFINDEX_UNSPECIFIED
#define NET_IFINDEX_UNSPECIFIED 0
#endif

bool af_server_is_1_5_or_newer()
{
    const auto& info = get_af_server_info();
    return info && !version_is_older(info->version_major, info->version_minor, 1, 5);
}

int client_obj_update_send_interval_ms()
{
    // Older and stock servers only rewind within the engine ring, which the 1.4 rate fills over 500 ms
    return static_cast<int>(1000u / (af_server_is_1_5_or_newer() ? AlpineGameSettings::client_net_rate
                                                                  : AlpineGameSettings::legacy_client_net_rate));
}

// Send rate of the client whose keyframes fill a ring on this server
static int source_client_net_fps(const rf::Entity* ep)
{
    // Vehicles are new in 1.5, so a client-driven hull's rows always come from a 1.5 driver
    if (vehicle_is_synced_entity_type(ep))
        return static_cast<int>(AlpineGameSettings::client_net_rate);
    const rf::Player* src = rf::player_from_entity_handle(ep->handle);
    const bool af_1_5 = src && src->version_info.software == ClientSoftware::AlpineFaction
        && !version_is_older(src->version_info.major, src->version_info.minor, 1, 5);
    return static_cast<int>(af_1_5 ? AlpineGameSettings::client_net_rate : AlpineGameSettings::legacy_client_net_rate);
}

void show_unsupported_game_type_popup()
{
    rf::ui::popup_message(
        "Update Required",
        "This server is running a game type that your version of Alpine\n"
        "Faction doesn't support. Visit alpinefaction.com to update.",
        nullptr,
        false);
}

// Lightweight cancel sequence for an in-progress join.
// Stock cancel path (0x0044B9A0) does this, but also kicks off a server list refresh.
static void cancel_pending_join()
{
    rf::multi_clear_current_server_addr();
    rf::multi_join_in_progress = false;
}

ClientSoftware g_joining_client_version = ClientSoftware::Unknown;
AlpineFactionJoinReqPacketExt g_joining_player_info{};
StashedPacket g_join_request_stashed;
std::optional<int> g_conn_rate_stashed; // currently only used for detecting RFSB 5.1.6
static const uint8_t* g_rx_base = nullptr;
static size_t g_rx_len = 0;

// True datagram-remaining length for the stock sub-packet currently being dispatched.
static const uint8_t* g_cur_subpkt_data = nullptr;
static size_t g_cur_subpkt_remaining = 0;

// Report the true datagram-remaining byte count for a stock handler's payload pointer.
// Returns false (leaving out_remaining untouched) if the pointer doesn't match the current
// dispatch, i.e. no trustworthy remaining length is available for this call.
static bool multi_io_subpacket_remaining(const void* data, size_t& out_remaining)
{
    if (g_cur_subpkt_data && data == static_cast<const void*>(g_cur_subpkt_data)) {
        out_remaining = g_cur_subpkt_remaining;
        return true;
    }
    return false;
}
static std::unordered_map<uint64_t, AfGiReqSeen> g_af_gi_req_seen;
static std::unordered_map<uint64_t, RconAccessEntry> g_rcon_access_by_addr;

// Client-side: stashed game_info packet for AF extension parsing
// Client-side: per-server extra data parsed from AF game_info extension
static std::unordered_map<uint64_t, AFGameInfoExtra> g_server_browser_extra;

std::optional<int> g_desired_multiplayer_character; // caches local mp character when forced by server

using rf::MultiIoPacketHandler;

class BufferOverflowPatch
{
private:
    std::unique_ptr<BaseCodeInjection> m_movsb_patch;
    uintptr_t m_shr_ecx_2_addr;
    uintptr_t m_and_ecx_3_addr;
    int32_t m_buffer_size;
    int32_t m_ret_addr;

public:
    BufferOverflowPatch(uintptr_t shr_ecx_2_addr, uintptr_t and_ecx_3_addr, int32_t buffer_size) :
        m_movsb_patch(new CodeInjection{and_ecx_3_addr, [this](auto& regs) { movsb_handler(regs); }}),
        m_shr_ecx_2_addr(shr_ecx_2_addr), m_and_ecx_3_addr(and_ecx_3_addr), m_buffer_size(buffer_size)
    {}

    void install()
    {
        const std::byte* shr_ecx_2_ptr = reinterpret_cast<std::byte*>(m_shr_ecx_2_addr);
        const std::byte* and_ecx_3_ptr = reinterpret_cast<std::byte*>(m_and_ecx_3_addr);
        assert(std::memcmp(shr_ecx_2_ptr, "\xC1\xE9\x02", 3) == 0); // shr ecx, 2
        assert(std::memcmp(and_ecx_3_ptr, "\x83\xE1\x03", 3) == 0); // and ecx, 3

        using namespace asm_regs;
        if (std::memcmp(shr_ecx_2_ptr + 3, "\xF3\xA5", 2) == 0) { // rep movsd
            m_movsb_patch->set_addr(m_shr_ecx_2_addr);
            m_ret_addr = m_shr_ecx_2_addr + 5;
            AsmWriter(m_and_ecx_3_addr, m_and_ecx_3_addr + 3).xor_(ecx, ecx);
        }
        else if (std::memcmp(and_ecx_3_ptr + 3, "\xF3\xA4", 2) == 0) { // rep movsb
            AsmWriter(m_shr_ecx_2_addr, m_shr_ecx_2_addr + 3).xor_(ecx, ecx);
            m_movsb_patch->set_addr(m_and_ecx_3_addr);
            m_ret_addr = m_and_ecx_3_addr + 5;
        }
        else {
            assert(false);
        }

        m_movsb_patch->install();
    }

private:
    void movsb_handler(BaseCodeInjection::Regs& regs) const
    {
        char* dst_ptr = regs.edi;
        char* src_ptr = regs.esi;
        int num_bytes = regs.ecx;
        num_bytes = std::min(num_bytes, m_buffer_size - 1);
        std::memcpy(dst_ptr, src_ptr, num_bytes);
        dst_ptr[num_bytes] = '\0';
        regs.eip = m_ret_addr;
    }
};

// Note: player name is limited to 32 because some functions assume it is short (see 0x0046EBA5 for example)
// Note: server browser internal functions use strings safely (see 0x0044DDCA for example)
// Note: level filename was limited to 64 because of VPP format limits
std::array g_buffer_overflow_patches{
    BufferOverflowPatch{0x0047ACF6, 0x0047AD03, 32},  // process_join_req_packet (player name)
    BufferOverflowPatch{0x0047AD4E, 0x0047AD55, 256}, // process_join_req_packet (password)
    BufferOverflowPatch{0x0047A8AE, 0x0047A8B5, 64},  // process_join_accept_packet (level filename)
    BufferOverflowPatch{0x0047A5F4, 0x0047A5FF, 32},  // process_new_player_packet (player name)
    BufferOverflowPatch{0x00481EE6, 0x00481EEF, 32},  // process_players_packet (player name)
    BufferOverflowPatch{0x00481BEC, 0x00481BF8, 64},  // process_state_info_req_packet (level filename)
    BufferOverflowPatch{0x004448B0, 0x004448B7, 256}, // process_chat_line_packet (message)
    BufferOverflowPatch{0x0046EB24, 0x0046EB2B, 32},  // process_name_change_packet (player name)
    BufferOverflowPatch{0x0047C1C3, 0x0047C1CA, 64},  // process_leave_limbo_packet (level filename)
    BufferOverflowPatch{0x0047EE6E, 0x0047EE77, 256}, // process_obj_kill_packet (item name)
    BufferOverflowPatch{0x0047EF9C, 0x0047EFA5, 256}, // process_obj_kill_packet (item name)
    BufferOverflowPatch{0x00475474, 0x0047547D, 256}, // process_entity_create_packet (entity name)
    BufferOverflowPatch{0x00479FAA, 0x00479FB3, 256}, // process_item_create_packet (item name)
    BufferOverflowPatch{0x0046C590, 0x0046C59B, 256}, // process_rcon_req_packet (password)
    BufferOverflowPatch{0x0046C751, 0x0046C75A, 512}, // process_rcon_packet (command)
    // These functions are not called anymore, but are patched for completeness.
    BufferOverflowPatch{0x0047B2D3, 0x0047B2DE, 256}, // process_game_info_packet (server name)
    BufferOverflowPatch{0x0047B334, 0x0047B33D, 256}, // process_game_info_packet (level name)
    BufferOverflowPatch{0x0047B38E, 0x0047B397, 256}, // process_game_info_packet (mod name)
};

// clang-format off
enum packet_type : uint8_t {
    game_info_request      = 0x00,
    game_info              = 0x01,
    join_request           = 0x02,
    join_accept            = 0x03,
    join_deny              = 0x04,
    new_player             = 0x05,
    players                = 0x06,
    left_game              = 0x07,
    end_game               = 0x08,
    state_info_request     = 0x09,
    state_info_done        = 0x0A,
    client_in_game         = 0x0B,
    chat_line              = 0x0C,
    name_change            = 0x0D,
    respawn_request        = 0x0E,
    trigger_activate       = 0x0F,
    use_key_pressed        = 0x10,
    pregame_boolean        = 0x11,
    pregame_glass          = 0x12,
    pregame_remote_charge  = 0x13,
    suicide                = 0x14,
    enter_limbo            = 0x15, // level end
    leave_limbo            = 0x16, // level change
    team_change            = 0x17,
    ping                   = 0x18,
    pong                   = 0x19,
    netgame_update         = 0x1A, // stats
    rate_change            = 0x1B,
    select_weapon_request  = 0x1C,
    clutter_udate          = 0x1D,
    clutter_kill           = 0x1E,
    ctf_flag_pick_up       = 0x1F,
    ctf_flag_capture       = 0x20,
    ctf_flag_update        = 0x21,
    ctf_flag_return        = 0x22,
    ctf_flag_drop          = 0x23,
    remote_charge_kill     = 0x24,
    item_update            = 0x25,
    obj_update             = 0x26,
    obj_kill               = 0x27,
    item_apply             = 0x28,
    boolean_               = 0x29,
    // Note: `mover_update` overlaps with `pf_player_stats`.
    // Has an empty handler in stock netcode.
    mover_update           = 0x2A,
    respawn                = 0x2B,
    entity_create          = 0x2C,
    item_create            = 0x2D,
    reload                 = 0x2E,
    reload_request         = 0x2F,
    weapon_fire            = 0x30,
    fall_damage            = 0x31,
    rcon_request           = 0x32,
    rcon                   = 0x33,
    sound                  = 0x34,
    team_score             = 0x35,
    glass_kill             = 0x36,
    pf_player_stats        = 0x2A,
    af_ping_location_req   = 0x50,
    af_ping_location       = 0x51,
    af_damage_notify       = 0x52,
    af_obj_update          = 0x53,
    af_client_req          = 0x55,
    af_just_spawned_info   = 0x56,
    af_koth_hill_state     = 0x57,
    af_koth_hill_captured  = 0x58,
    af_just_died_info      = 0x59,
    af_server_info         = 0x5A,
    af_spectate_start      = 0x5B,
    af_spectate_notify     = 0x5C,
    af_server_msg          = 0x5D,
    af_server_req          = 0x5E,
    af_server_bot_control  = 0x5F,
    af_bagman_state        = 0x60,
    af_pit_roster          = 0x61,
    af_gungame_order       = 0x62,
    af_salvage_state       = 0x63,
    af_crit_shot           = 0x64,
    af_vehicle_state       = 0x65,
    af_vehicle_fire        = 0x66,
    af_vehicle_health      = 0x67,
    af_vehicle_orient      = 0x68,
    af_vehicle_factory_state = 0x69,
    af_scavenger_state     = 0x6A,
    af_payload_state       = 0x6B,
    af_obj_update_delta    = 0x6C,
    af_obj_update_ack      = 0x6D
};

// client -> server
std::array g_server_side_packet_whitelist{
    game_info_request,
    join_request,
    left_game,
    state_info_request,
    client_in_game,
    chat_line,
    name_change,
    respawn_request,
    use_key_pressed,
    suicide,
    team_change,
    pong,
    rate_change,
    select_weapon_request,
    obj_update,
    reload_request,
    weapon_fire,
    fall_damage,
    rcon_request,
    rcon,
    af_ping_location_req,
    af_client_req,
    af_spectate_start,
    af_vehicle_fire,
    af_vehicle_orient,
    af_obj_update_ack
};

// server -> client
std::array g_client_side_packet_whitelist{
    game_info,
    join_accept,
    join_deny,
    new_player,
    players,
    left_game,
    end_game,
    state_info_done,
    chat_line,
    name_change,
    trigger_activate,
    pregame_boolean,
    pregame_glass,
    pregame_remote_charge,
    enter_limbo,
    leave_limbo,
    team_change,
    ping,
    netgame_update,
    rate_change,
    clutter_udate,
    clutter_kill,
    ctf_flag_pick_up,
    ctf_flag_capture,
    ctf_flag_update,
    ctf_flag_return,
    ctf_flag_drop,
    remote_charge_kill,
    item_update,
    obj_update,
    obj_kill,
    item_apply,
    boolean_,
    respawn,
    entity_create,
    item_create,
    reload,
    weapon_fire,
    sound,
    team_score,
    glass_kill,
    pf_player_stats,
    af_ping_location,
    af_damage_notify,
    af_obj_update,
    af_obj_update_delta,
    af_just_spawned_info,
    af_koth_hill_state,
    af_koth_hill_captured,
    af_just_died_info,
    af_server_info,
    af_spectate_notify,
    af_server_msg,
    af_server_req,
    af_server_bot_control,
    af_bagman_state,
    af_pit_roster,
    af_gungame_order,
    af_salvage_state,
    af_crit_shot,
    af_vehicle_state,
    af_vehicle_fire,
    af_vehicle_health,
    af_vehicle_orient,
    af_vehicle_factory_state,
    af_scavenger_state,
    af_payload_state
};
// clang-format on

std::optional<AlpineFactionServerInfo> g_af_server_info;

static inline uint64_t addr_key(const rf::NetAddr& a)
{
    return (uint64_t(a.ip_addr.inner) << 16) | (uint64_t(a.port) & 0xFFFF);
}

static rf::NetAddr addr_from_key(uint64_t key)
{
    return rf::NetAddr{static_cast<uint32_t>(key >> 16), static_cast<uint16_t>(key & 0xFFFF)};
}

static void set_rcon_holder_flag(const rf::NetAddr& addr, bool enabled)
{
    if (auto* player = rf::multi_find_player_by_addr(addr)) {
        if (!player->net_data) {
            return;
        }
        if (enabled) {
            player->net_data->flags |= rf::NetPlayerFlags::NPF_RCON_HOLDER;
        }
        else {
            player->net_data->flags &= ~rf::NetPlayerFlags::NPF_RCON_HOLDER;
        }
    }
}

static inline const char* rcon_player_name(const rf::NetAddr a)
{
    if (auto p = rf::multi_find_player_by_addr(a)) {
        return p->name.empty() ? "<unnamed player>" : p->name.c_str();
    }
    return "<unknown player>";
}

static void send_rcon_feedback(const rf::NetAddr& addr, std::string_view msg)
{
    if (auto* player = rf::multi_find_player_by_addr(addr)) {
        af_send_server_console_msg(msg, player);
    }
}

static void send_rcon_revoked(const rf::NetAddr& addr)
{
    af_send_rcon_state(rf::multi_find_player_by_addr(addr), false, {});
}

static std::vector<std::pair<uint8_t, uint8_t>> g_local_player_roles;

uint8_t player_role_flags(const rf::Player* player)
{
    if (!player->net_data) {
        return 0;
    }
    if (!rf::is_server) {
        for (const auto& [player_id, flags] : g_local_player_roles) {
            if (player_id == player->net_data->player_id) {
                return flags;
            }
        }
        return 0;
    }
    uint8_t flags = 0;
    if (player->net_data->flags & rf::NetPlayerFlags::NPF_RCON_HOLDER) {
        flags |= AF_PLAYER_ROLE_RCON_HOLDER;
    }
    if (player == rf::local_player) {
        flags |= AF_PLAYER_ROLE_SERVER_HOST;
    }
    if (get_ready_status(player)) {
        flags |= AF_PLAYER_ROLE_READY;
    }
    if (server_player_chat_muted(player)) {
        flags |= AF_PLAYER_ROLE_CHAT_MUTED;
    }
    return flags;
}

void set_local_player_roles(std::vector<std::pair<uint8_t, uint8_t>> roles)
{
    g_local_player_roles = std::move(roles);
}

static std::vector<std::pair<uint8_t, uint8_t>> collect_player_roles()
{
    std::vector<std::pair<uint8_t, uint8_t>> roles;
    for (const rf::Player& player : SinglyLinkedList{rf::player_list}) {
        if (const uint8_t flags = player_role_flags(&player); flags != 0) {
            roles.emplace_back(player.net_data->player_id, flags);
        }
    }
    return roles;
}

void send_player_roles_to(rf::Player* player)
{
    af_send_player_roles(player, collect_player_roles());
}

// Diffed per frame because ready state changes in many places, match start among them.
void server_player_roles_do_frame()
{
    if (!rf::is_multi || !rf::is_server) {
        return;
    }
    static std::vector<std::pair<uint8_t, uint8_t>> sent_roles;
    auto roles = collect_player_roles();
    if (roles == sent_roles) {
        return;
    }
    for (rf::Player& player : SinglyLinkedList{rf::player_list}) {
        af_send_player_roles(&player, roles);
    }
    sent_roles = std::move(roles);
}

static bool is_full_admin_only_rcon_command(std::string_view command)
{
    // Commands powerful enough that delegating them to a non-full_admin profile would allow privilege escalation.
    return string_iequals(command, "sv_loadconfig") || string_iequals(command, "sv_loadpackfiles");
}

static bool is_rcon_command_allowed_for_profile(const AlpineRconProfile& profile, std::string_view command)
{
    if (!is_rcon_command_masterlisted(command)) {
        return false;
    }

    if (profile.full_admin) {
        return true;
    }

    // Block delegation of full_admin-only commands to limited profiles even if they appear in allowed_commands.
    if (is_full_admin_only_rcon_command(command)) {
        return false;
    }

    for (const auto& allowed : profile.allowed_commands) {
        if (string_iequals(allowed, command)) {
            return true;
        }
    }

    return false;
}

static RconPasswordLookup lookup_rcon_password(std::string_view password)
{
    const auto& cfg = g_alpine_server_config;
    for (size_t i = 0; i < cfg.rcon_profiles.size(); ++i) {
        if (password == cfg.rcon_profiles[i].password) {
            return RconPasswordLookup{std::optional<size_t>{i}};
        }
    }

    return {};
}

// Per-connection rcon brute-force throttle.
static std::unordered_map<uint64_t, int> g_rcon_failed_attempts_by_addr;
static constexpr int kRconMaxFailedAttempts = 16;

void clear_rcon_profile_sessions()
{
    for (const auto& [key, entry] : g_rcon_access_by_addr) {
        set_rcon_holder_flag(addr_from_key(key), false);
        send_rcon_revoked(addr_from_key(key));
    }
    g_rcon_access_by_addr.clear();
    g_rcon_failed_attempts_by_addr.clear();
}

void clear_rcon_state_for_addr(const rf::NetAddr& addr)
{
    const uint64_t key = addr_key(addr);
    g_rcon_failed_attempts_by_addr.erase(key);
    if (g_rcon_access_by_addr.erase(key) != 0) {
        set_rcon_holder_flag(addr, false);
    }
}

static RconCommandCheckResult check_rcon_command_for_addr(const rf::NetAddr& addr, std::string_view command)
{
    const uint64_t key = addr_key(addr);
    const auto it = g_rcon_access_by_addr.find(key);
    if (it == g_rcon_access_by_addr.end()) {
        return RconCommandCheckResult::NotHolder;
    }

    if (auto* player = rf::multi_find_player_by_addr(addr)) {
        if (!player->net_data || (player->net_data->flags & rf::NetPlayerFlags::NPF_RCON_HOLDER) == 0) {
            g_rcon_access_by_addr.erase(key);
            return RconCommandCheckResult::NotHolder;
        }
    }
    else {
        g_rcon_access_by_addr.erase(key);
        return RconCommandCheckResult::NotHolder;
    }

    const auto& entry = it->second;
    const auto& profile = g_alpine_server_config.rcon_profiles[entry.profile_index];
    return is_rcon_command_allowed_for_profile(profile, command) ? RconCommandCheckResult::Allowed
                                                                 : RconCommandCheckResult::ProfileDenied;
}

static std::optional<std::string_view> extract_rcon_payload_from_packet(const char* data, size_t max_len)
{
    if (!data) {
        return std::nullopt;
    }

    // Bound the scan.
    const size_t len = strnlen(data, max_len);
    if (len == max_len) {
        return std::nullopt;
    }

    return std::string_view{data, len};
}

static void handle_rcon_request_packet(const uint8_t* pkt, size_t len, const rf::NetAddr& addr)
{
    const auto& cfg = g_alpine_server_config;
    if (cfg.rcon_profiles.empty() && cfg.rcon_password.empty()) {
        return;
    }

    if (!pkt || len == 0) {
        return;
    }

    std::string_view password{
        reinterpret_cast<const char*>(pkt),
        strnlen(reinterpret_cast<const char*>(pkt), len)
    };
    if (password.empty()) {
        return;
    }

    const uint64_t attempt_key = addr_key(addr);
    // Non-inserting lookup: querying the throttle must not create a map entry for the address.
    const auto attempt_it = g_rcon_failed_attempts_by_addr.find(attempt_key);
    if (attempt_it != g_rcon_failed_attempts_by_addr.end() && attempt_it->second >= kRconMaxFailedAttempts) {
        send_rcon_feedback(addr, "Too many failed rcon attempts; reconnect to try again.");
        return;
    }

    const auto lookup = lookup_rcon_password(password);
    if (!lookup.profile_index) {
        const int failures = ++g_rcon_failed_attempts_by_addr[attempt_key];
        // A wrong password from a current holder counts toward the lockout but doesn't revoke the live session.
        if (g_rcon_access_by_addr.find(attempt_key) != g_rcon_access_by_addr.end()) {
            rf::console::print("{} sent an incorrect rcon password while already holding rcon access; counted toward lockout, session kept.", rcon_player_name(addr));
            send_rcon_feedback(addr, "Rcon access denied: wrong password (current session kept).");
        }
        else {
            set_rcon_holder_flag(addr, false);
            rf::console::print("{} requested rcon with password '{}', DENIED because the password is not correct for any profile.", rcon_player_name(addr), password);
            send_rcon_feedback(addr, "Rcon access denied: wrong password.");
        }
        if (failures == kRconMaxFailedAttempts) {
            rf::console::print("{} reached {} failed rcon password attempts and is now locked out of rcon until they reconnect.", rcon_player_name(addr), kRconMaxFailedAttempts);
        }
        return;
    }

    const uint64_t key = addr_key(addr);
    // ensure a client can only hold a single rcon profile at a time
    g_rcon_access_by_addr.erase(key);
    set_rcon_holder_flag(addr, false);

    if (lookup.profile_index) {
        const auto& profile = cfg.rcon_profiles[*lookup.profile_index];

        // ensure only a single holder for a given rcon profile (unless multiple allowed)
        if (!profile.allow_multiple) {
            for (auto it = g_rcon_access_by_addr.begin(); it != g_rcon_access_by_addr.end();) {
                if (it->second.profile_index == *lookup.profile_index) {
                    set_rcon_holder_flag(addr_from_key(it->first), false);
                    send_rcon_revoked(addr_from_key(it->first));
                    it = g_rcon_access_by_addr.erase(it);
                } else {
                    ++it;
                }
            }
        }

        g_rcon_access_by_addr[key] = RconAccessEntry{*lookup.profile_index};
        set_rcon_holder_flag(addr, true);
        send_rcon_feedback(addr, std::format("Rcon access granted with profile '{}'.", profile.name));
        std::vector<std::string> commands;
        for (const std::string& command : g_rcon_cmd_masterlist) {
            if (is_rcon_command_allowed_for_profile(profile, command)) {
                commands.push_back(command);
            }
        }
        af_send_rcon_state(rf::multi_find_player_by_addr(addr), true, commands);
        std::string broadcast_msg = std::format("{} was granted rcon with profile '{}'", rcon_player_name(addr), profile.name);
        af_broadcast_automated_chat_msg(broadcast_msg);
    }
}

static void report_rcon_denied(const rf::NetAddr& addr, std::string_view cmd, RconCommandCheckResult check_result)
{
    std::string_view reason = "not allowed";

    if (check_result == RconCommandCheckResult::NotHolder) {
        reason = "not an rcon holder";
    }
    else if (check_result == RconCommandCheckResult::ProfileDenied) {
        reason = "not allowed by rcon profile";
    }

    rf::console::print("{} issued command '{}' via rcon, DENIED because {}", rcon_player_name(addr), cmd, reason);
    send_rcon_feedback(addr, std::format("Rcon command '{}' denied: {}.", cmd, reason));
}

void handle_rcon_player_action(const rf::NetAddr& addr, uint8_t target_player_id, uint8_t action)
{
    if (g_alpine_server_config.rcon_profiles.empty()) {
        return;
    }
    const auto action_cmd = af_rcon_player_action_command(action);
    if (!action_cmd) {
        return;
    }

    const std::string_view cmd = *action_cmd;
    const auto check_result = check_rcon_command_for_addr(addr, cmd);
    if (check_result != RconCommandCheckResult::Allowed) {
        report_rcon_denied(addr, cmd, check_result);
        return;
    }

    rf::Player* const target = rf::multi_find_player_by_id(target_player_id);
    if (!target || !target->net_data || target->is_observer()) {
        send_rcon_feedback(addr, std::format("Rcon command '{}' failed: that player is no longer connected.", cmd));
        return;
    }
    if (target == rf::multi_find_player_by_addr(addr)) {
        send_rcon_feedback(addr, std::format("Rcon command '{}' failed: you cannot target yourself.", cmd));
        return;
    }

    const std::string target_name = target->name.c_str();
    const std::string issued = std::format("{} {}", cmd, target_name);
    if (const auto failure = server_run_player_action(target, action)) {
        send_rcon_feedback(addr, std::format("Rcon command '{}' failed: {}.", issued, *failure));
    }
    else {
        rf::console::print("{} issued command '{}' via rcon, successfully executed", rcon_player_name(addr), issued);
        send_rcon_feedback(addr, std::format("Rcon command '{}' executed successfully.", issued));
    }
}

static std::vector<std::string> g_local_rcon_commands;

void set_local_rcon_commands(std::vector<std::string> commands)
{
    g_local_rcon_commands = std::move(commands);
}

bool local_rcon_command_available(std::string_view command)
{
    return rf::is_server
        || std::ranges::any_of(g_local_rcon_commands, [&](const std::string& available) {
               return string_iequals(available, command);
           });
}

std::vector<uint8_t> af_game_info_ext_v2::serialize_to_wire() const
{
    // Wire layout: [sig][ver*4][flags][filename\0][bot_counts*4]
    std::string fname = level_filename.substr(0, 63);

    std::vector<uint8_t> buf;
    buf.reserve(wire_pre_fname_size + fname.size() + 1 + wire_post_fname_size);

    auto write = [&](const void* data, size_t n) {
        const auto* p = static_cast<const uint8_t*>(data);
        buf.insert(buf.end(), p, p + n);
    };

    // pre-filename fields
    write(&af_signature, sizeof(af_signature));
    write(&version_major, sizeof(version_major));
    write(&version_minor, sizeof(version_minor));
    write(&version_patch, sizeof(version_patch));
    write(&version_type, sizeof(version_type));
    write(&af_flags, sizeof(af_flags));

    // filename
    buf.insert(buf.end(), fname.begin(), fname.end());
    buf.push_back(0);

    // post-filename fields
    write(&num_bots, sizeof(num_bots));
    write(&num_human_players, sizeof(num_human_players));
    write(&num_browsers, sizeof(num_browsers));
    write(&num_total_clients, sizeof(num_total_clients));

    return buf;
}

// Fully replaces the stock process_game_info_packet handler: bounds-checked parsing (the stock code
// overflows its buffers) and the AF extension.
FunHook<MultiIoPacketHandler> process_game_info_packet_hook{
    0x0047B2A0,
    [](char* data, const rf::NetAddr& addr) {
        // Read payload length from the sub-packet header immediately before the payload
        uint16_t payload_len;
        std::memcpy(&payload_len, data - 2, sizeof(payload_len));
        // Validate header.size against both the total datagram length and the bytes remaining after.
        size_t subpkt_remaining;
        if (multi_io_subpacket_remaining(data, subpkt_remaining) && subpkt_remaining < payload_len) {
            payload_len = static_cast<uint16_t>(subpkt_remaining);
        }
        const std::optional<GameInfoAnswer> info =
            parse_game_info({reinterpret_cast<const uint8_t*>(data), payload_len});
        if (info && !info->compatible) {
            rf::multi_join_game_add_server(
                addr.ip_addr.inner, addr.port, rf::strings::incompatible_version, "", "", 0, 0, 0, 0);
        }
        else if (info) {
            rf::multi_join_game_add_server(
                addr.ip_addr.inner, addr.port, info->name.c_str(), info->level.c_str(), info->mod.c_str(),
                info->players, info->max_players, info->game_type, info->flags);
        }
        update_server_browser_extra(addr, info ? &*info : nullptr);

        // Update netgame name if this is from the connected server
        if (info && info->compatible && addr == rf::netgame.server_addr) {
            rf::netgame.name = info->name.c_str();
        }
    },
};

FunHook<MultiIoPacketHandler> process_join_deny_packet_hook{
    0x0047A400,
    [](char* data, const rf::NetAddr& addr) {
        if (rf::multi_is_connecting_to_server(addr)) { // client-side
            process_join_deny_packet_hook.call_target(data, addr);

            // Auto-quit for bots when join is denied (server full, wrong password, level changing, etc.)
            if (client_bot_launch_enabled() && g_alpine_game_config.bot_quit_when_disconnected) {
                xlog::info("Bot join denied by server - auto-quitting (BotQuitWhenDisconnected=1)");
                rf::gameseq_set_state(rf::GS_QUIT_GAME, false);
            }
        }
    },
};

FunHook<MultiIoPacketHandler> process_new_player_packet_hook{
    0x0047A580,
    [] (char* const data, const rf::NetAddr& addr) {
        process_new_player_packet_hook.call_target(data, addr);
        if (!rf::is_server && !is_headless_mode() && GetForegroundWindow() != rf::main_wnd) {
            if (g_alpine_game_config.player_join_beep) {
                try {
                    std::thread{[] {
                        Beep(750, 300);
                    }}
                    .detach();
                }
                catch (const std::exception& e) {
                    xlog::error("Failed to start player join beep thread: {}", e.what());
                }
            }

            if (g_alpine_game_config.player_join_flash) {
                wnd_set_flash(rf::main_wnd);
            }
        }
    },
};

static void verify_player_id_in_packet(char* player_id_ptr, const rf::NetAddr& addr, const char* packet_name)
{
    if (!rf::is_server) {
        // Only server-side checking makes sense because client receives all packets from the server address
        return;
    }
    rf::Player* src_player = rf::multi_find_player_by_addr(addr);
    if (!src_player) {
        // should not happen except for join/game_info packets (protected in rf::multi_io_process_packets)
        assert(false);
        return;
    }
    rf::ubyte received_player_id = static_cast<rf::ubyte>(*player_id_ptr);
    rf::ubyte real_player_id = src_player->net_data->player_id;
    if (received_player_id != real_player_id) {
        xlog::warn("Wrong player ID in {} packet from {} (expected {:02X} but got {:02X})",
            packet_name, src_player->name.c_str(), real_player_id, received_player_id);
        *player_id_ptr = real_player_id; // fix player ID
    }
}

FunHook<MultiIoPacketHandler> process_left_game_packet_hook{
    0x0047BBC0,
    [] (char* const data, const rf::NetAddr& addr) {
        // server-side and client-side
        verify_player_id_in_packet(&data[0], addr, "left_game");

        if (!rf::is_server) {
            rf::Player* const player = rf::multi_find_player_by_id(data[0]);
            if (player) {
                g_local_player_spectators.erase(player);
                build_local_player_spectators_strings();
            }
        }
        else if (rf::Player* const player = rf::multi_find_player_by_id(data[0])) {
            // A left_game packet means the client announced its own departure, so
            // this is a quit rather than a timeout the server had to notice.
            afstats::note_leave_reason(player, data[1] == RF_LeftReason::RF_LR_KICKED
                ? afstats::LeaveReason::kicked
                : afstats::LeaveReason::quit);
        }

        process_left_game_packet_hook.call_target(data, addr);
    },
};

void handle_vote_or_ready_up_msg(const std::string_view msg) {
    // AF 1.4+ servers drive the vote HUD through af_sreq_vote_state and never
    // send us this text, so the sniffing below only serves older servers.
    const bool server_uses_vote_packets = is_server_minimum_af_version(1, 4);

    constexpr std::string_view vote_start_prefix =
        "\n=============== VOTE STARTING ===============\n";

    if (!server_uses_vote_packets && string_istarts_with(msg, vote_start_prefix)) {
        // Move past the prefix to start parsing the actual vote title
        const std::string_view title = msg.substr(vote_start_prefix.size());
        // Find the position of " vote started by"
        const size_t vote_started_by = title.find(" vote started by");
        if (vote_started_by != std::string::npos) {
            // Extract vote type by copying characters up to the found position
            const std::string vote_type{title.substr(0, vote_started_by)};
            // Pass extracted vote type to the handler
            draw_hud_vote_notification(vote_type.c_str());
        }
    }

    // remove ready up prompt if match is cancelled prematurely
    constexpr std::string_view match_canceled_msg = "\xA6 Vote passed: The match has been canceled";
    if (string_istarts_with(msg, match_canceled_msg) || string_istarts_with(msg, match_canceled_msg.substr(2))) {
        if (!server_uses_vote_packets) {
            remove_hud_vote_notification();
        }
        set_local_pre_match_active(false);
        return;
    }

    // possible messages that end a vote
    constexpr std::array<std::string_view, 4> vote_end_messages = {
        "\xA6 Vote failed",
        "\xA6 Vote passed",
        "\xA6 Vote canceled",
        "\xA6 Vote timed out"
    };

    // remove the vote notification if the vote has ended
    if (!server_uses_vote_packets) {
        for (const std::string_view& end_msg : vote_end_messages) {
            if (string_istarts_with(msg, end_msg)
                || string_istarts_with(msg, end_msg.substr(2))) {
                remove_hud_vote_notification();
                return;
            }
        }
    }

    // TODO: remove after AF 1.4 ships — the two ready-up blocks below drive the
    // ready prompt from server chat text for AF 1.3 clients on 1.4 servers.

    // For initial match queue
    if (string_istarts_with(msg, "\n>>>>>>>>>>>>>>>>> ")) {
        set_local_pre_match_active(true);
        return;
    }

    // possible messages that indicate ready up state
    constexpr std::array<std::string_view, 3> ready_messages = {
        "\xA6 You are NOT ready",
        "\xA6 Match is queued and waiting for players",
        "\xA6 You are no longer ready"
    };

    // display the notification if player should ready
    for (const std::string_view& ready_msg : ready_messages) {
        if (string_istarts_with(msg, ready_msg)
            || string_istarts_with(msg, ready_msg.substr(2))) {
            set_local_pre_match_active(true);
            return;
        }
    }
    // --- ready-up compat end ---
}

void handle_sound_msg(const std::string_view msg) {
    constexpr std::string_view normal_prefix = "\xA8 ";
    constexpr std::string_view taunt_prefix = "\xA8[Taunt] ";
    if (string_istarts_with(msg, taunt_prefix)) {
        play_chat_sound(msg.substr(taunt_prefix.size()), true);
    } else if (string_istarts_with(msg, normal_prefix)) {
        play_chat_sound(msg.substr(normal_prefix.size()), false);
    }
}

FunHook<MultiIoPacketHandler> process_chat_line_packet_hook{
    0x00444860,
    [] (char* const data, const rf::NetAddr& addr) {
        // string scan must not run past the datagram length.
        size_t remaining;
        if (multi_io_subpacket_remaining(data, remaining)
            && (remaining < 3 || !std::memchr(data + 2, '\0', remaining - 2))) {
            xlog::warn("Dropping malformed chat_line packet from {}", addr);
            return;
        }

        const char* const msg = data + 2;

        // server-side and client-side
        if (rf::is_server) {
            verify_player_id_in_packet(&data[0], addr, "chat_line");

            rf::Player* const src_player = rf::multi_find_player_by_addr(addr);
            if (!src_player) {
                // shouldnt happen (protected in rf::multi_io_process_packets)
                return;
            }

            const uint8_t team_msg = static_cast<uint8_t>(data[1]);
            // The engine relays only team byte 1 as team chat.
            const bool is_team_chat = team_msg == 1;
            const bool chat_muted = server_player_chat_muted(src_player);
            if (team_msg && rf::is_dedicated_server && !chat_muted) {
                rf::multi_chat_add_msg(src_player, msg, true);
            }

            if (check_server_chat_command(msg, src_player)) {
                return;
            }
            if (chat_muted) {
                rf::console::print("{}{} (MUTED): {}", src_player->name, is_team_chat ? rf::strings::team : "", msg);
                af_send_automated_chat_msg("You are muted on this server.", src_player);
                return;
            }
            server_bots_on_chat_message(*src_player, msg, is_team_chat);

            if (is_team_chat && demo_record_active()) {
                // The stock relay loop team-filters recipients, so the teamless demo
                // recorder never gets team chat; mirror the wire packet (the handler
                // only receives the body) tagged with the sender's team.
                const auto packet = build_chat_line_packet(static_cast<uint8_t>(data[0]), true, msg);
                demo_record_capture_team_scoped(packet.data(), packet.size(), src_player->team);
            }
        }

        if (!rf::is_dedicated_server) {
            const bool msg_from_server = data[0] == -1;
            if (msg_from_server) {
                handle_vote_or_ready_up_msg(msg);
            }
            else {
                handle_sound_msg(msg);
                if (rf::Player* sender = rf::multi_find_player_by_id(static_cast<uint8_t>(data[0]))) {
                    bot_chat_manager_on_remote_chat_message(client_bot_context(), *sender, msg);
                }
            }
        }

        process_chat_line_packet_hook.call_target(data, addr);
    },
};

FunHook<MultiIoPacketHandler> process_name_change_packet_hook{
    0x0046EAE0,
    [](char* data, const rf::NetAddr& addr) {
        // server-side and client-side
        verify_player_id_in_packet(&data[0], addr, "name_change");

        // Snapshot the current name before the stock handler overwrites it in place, so
        // the stats emission can fire only on an actual change (clients can re-send the
        // same name) — the pre-change name is exactly what the stream last reported.
        std::string prev_name;
        if (rf::is_server) {
            if (const rf::Player* const player = rf::multi_find_player_by_id(data[0])) {
                prev_name = player->name.c_str();
            }
        }

        process_name_change_packet_hook.call_target(data, addr);

        if (rf::is_server) {
            // call_target applied the rename server-side (and rebroadcast it); read
            // the finalized name back for the stats stream. data[0] is the player id,
            // corrected by verify_player_id_in_packet above.
            if (rf::Player* const player = rf::multi_find_player_by_id(data[0])) {
                afstats::on_player_rename(player, player->name.c_str(), prev_name);
            }
        }
    },
};

FunHook<MultiIoPacketHandler> process_team_change_packet_hook{
    0x004825B0,
    [](char* data, const rf::NetAddr& addr) {
        // server-side and client-side
        size_t remaining;
        if (multi_io_subpacket_remaining(data, remaining) && remaining < 2) {
            return;
        }
        if (rf::is_server) {
            verify_player_id_in_packet(&data[0], addr, "team_change");
            data[1] = std::clamp(data[1], '\0', '\1'); // team validation (fixes "green team")
            rf::Player* player = rf::multi_find_player_by_id(data[0]);
            //xlog::warn("Player {}, team {}", player->name, player->team);
            if (is_player_ready(player) || is_player_in_match(player)) {
                auto msg = std::format("You can't change teams {}", is_player_ready(player)
                    ? "while ready for a match. Use \"/unready\" first."
                    : "during a match.");
                af_send_automated_chat_msg(msg, player);
                return;
            }
            if (auto_team_balance_blocks_team_change(player, data[1])) {
                af_send_automated_chat_msg(
                    "You can't change teams right now because it would unbalance the teams.", player);
                return;
            }
            // Observers are neither human nor bot, so their team is never forced.
            if (player && humans_vs_bots_active() && !player->is_non_participant()) {
                const rf::ubyte required_team = player->is_bot ? rf::TEAM_BLUE : rf::TEAM_RED;
                if (data[1] != required_team) {
                    af_send_automated_chat_msg(
                        "Humans vs. Bots: humans play on the Red team and bots on the Blue team.", player);
                    return;
                }
            }
        }
        // The stock handler owns the write, and it no-ops on a same-team request, so
        // the transition is only observable by comparing across the call.
        rf::Player* const changing = rf::is_server ? rf::multi_find_player_by_id(data[0]) : nullptr;
        const rf::ubyte team_before = changing ? changing->team : rf::ubyte{};
        process_team_change_packet_hook.call_target(data, addr);
        if (changing && changing->team != team_before) {
            afstats::on_status(changing, changing->team == rf::TEAM_BLUE
                ? afstats::StatusKind::team_blue
                : afstats::StatusKind::team_red);
        }
    },
};

// A listen host gets no team-change packet of his own, so his "You are on team" line is shown here.
FunHook<void(rf::Player*, uint8_t, uint8_t)> send_team_change_packet_hook{
    0x00482520,
    [](rf::Player* target, uint8_t player_id, uint8_t team) {
        send_team_change_packet_hook.call_target(target, player_id, team);
        if (rf::is_server && !rf::is_dedicated_server && multi_is_team_game_type() && rf::local_player
            && rf::local_player->net_data && rf::local_player->net_data->player_id == player_id) {
            const bool red = team == rf::TEAM_RED;
            rf::multi_chat_print(
                rf::String::concat(rf::strings::you_are_on_team, red ? rf::strings::red_caps : rf::strings::blue_caps),
                red ? rf::ChatMsgColor::red_red : rf::ChatMsgColor::blue_blue, {});
        }
    },
};

FunHook<MultiIoPacketHandler> process_rate_change_packet_hook{
    0x004807B0,
    [](char* data, const rf::NetAddr& addr) {
        // server-side and client-side?
        verify_player_id_in_packet(&data[0], addr, "rate_change");
        process_rate_change_packet_hook.call_target(data, addr);
    },
};

FunHook<MultiIoPacketHandler> process_entity_create_packet_hook{
    0x00475420,
    [](char* data, const rf::NetAddr& addr) {
        // Temporary change default player weapon to the weapon type from the received packet
        // Created entity always receives Default Player Weapon (from game.tbl) and if server has it overriden
        // player weapons would be in inconsistent state with server without this change.
        size_t remaining;
        const bool have_remaining = multi_io_subpacket_remaining(data, remaining);

        size_t name_len;
        bool name_terminated;
        if (have_remaining) {
            const void* nul = std::memchr(data, '\0', remaining);
            name_terminated = nul != nullptr;
            name_len = name_terminated ? static_cast<size_t>(static_cast<const char*>(nul) - data) : remaining;
        }
        else {
            // No trustworthy remaining length for this call: preserve prior behavior.
            name_len = std::strlen(data);
            name_terminated = true;
        }
        const size_t name_size = name_len + 1;

        // Alpine's override reads data[name_size + 58] and data[name_size + 63 .. +66].
        const bool fields_fit =
            !have_remaining || (name_terminated && name_size + 63 + sizeof(int) <= remaining);

        if (name_terminated && fields_fit) {
            char player_id = data[name_size + 58];
            // Check if this is not NPC
            if (player_id != '\xFF') {
                int weapon_type;
                std::memcpy(&weapon_type, data + name_size + 63, sizeof(weapon_type));
                // Bounds-check the wire-supplied weapon_type before indexing rf::weapon_types[64].
                if (weapon_type >= 0 && weapon_type < rf::num_weapon_types) {
                    auto old_default_player_weapon = rf::default_player_weapon;
                    rf::default_player_weapon = rf::weapon_types[weapon_type].name;
                    process_entity_create_packet_hook.call_target(data, addr);
                    rf::default_player_weapon = old_default_player_weapon;
                }
                else {
                    process_entity_create_packet_hook.call_target(data, addr);
                }
            }
            else {
                process_entity_create_packet_hook.call_target(data, addr);
            }
        }
        else {
            // Malformed/oversized name for the override: run the stock handler without it.
            process_entity_create_packet_hook.call_target(data, addr);
        }
    },
};

FunHook<MultiIoPacketHandler> process_reload_packet_hook{
    0x00485AB0,
    [](char* data, const rf::NetAddr& addr) {
        if (!rf::is_server) { // client-side
            // Validate against both the total datagram length and the bytes remaining after.
            size_t remaining;
            if (multi_io_subpacket_remaining(data, remaining) && remaining < 16) {
                xlog::warn("Dropping truncated reload packet ({} bytes remaining)", remaining);
                return;
            }
            // Update clip_size and max_ammo if received values are greater than values from local weapons.tbl
            int weapon_type, ammo, clip_ammo;
            std::memcpy(&weapon_type, data + 4, sizeof(weapon_type));

            // Bounds-check the wire-supplied weapon_type before indexing rf::weapon_types[64].
            // Drop the packet entirely (do not run the stock handler, which also has the same vuln).
            if (weapon_type < 0 || weapon_type >= rf::num_weapon_types) {
                xlog::warn("Dropping reload packet with out-of-range weapon_type {}", weapon_type);
                return;
            }

            std::memcpy(&ammo, data + 8, sizeof(ammo));
            std::memcpy(&clip_ammo, data + 12, sizeof(clip_ammo));

            if (rf::weapon_types[weapon_type].clip_size < clip_ammo)
                rf::weapon_types[weapon_type].clip_size = clip_ammo;
            if (rf::weapon_types[weapon_type].max_ammo < ammo)
                rf::weapon_types[weapon_type].max_ammo = ammo;
            xlog::trace("process_reload_packet weapon_type {} clip_ammo {} ammo {}", weapon_type, clip_ammo, ammo);

            // Call original handler
            process_reload_packet_hook.call_target(data, addr);
        }
    },
};

// Don't play the reload deny beep when reload packets are denied locally.
// Stops disjointed deny beeps from playing in Gun Game when server forces
// a "reload" of a weapon without a clip to refresh the displayed ammo count.
CodeInjection entity_reload_packet_deny_sound_injection{
    0x00425466,
    [](auto& regs) {
        const bool is_reload_packet = addr_as_ref<bool>(regs.esp + 0x1C);
        if (is_reload_packet) {
            regs.eip = 0x00425479;
        }
    },
};

FunHook<MultiIoPacketHandler> process_reload_request_packet_hook{
    0x00485A60,
    [](char* data, const rf::NetAddr& addr) {
        if (!rf::is_server) {
            return;
        }
        // Validate against bytes remaining after.
        size_t remaining;
        if (multi_io_subpacket_remaining(data, remaining) && remaining < sizeof(int)) {
            return;
        }
        rf::Player* pp = rf::multi_find_player_by_addr(addr);
        int weapon_type;
        std::memcpy(&weapon_type, data, sizeof(weapon_type));
        if (pp) {
            void multi_reload_weapon_server_side(rf::Player* pp, int weapon_type);
            multi_reload_weapon_server_side(pp, weapon_type);
        }
    },
};

FunHook<MultiIoPacketHandler> process_pong_packet_hook{
    0x00484D50,
    [](char* data, const rf::NetAddr& addr) {
        if (!rf::is_server) {
            process_pong_packet_hook.call_target(data, addr);
            return;
        }
        
        rf::Player* player = rf::multi_find_player_by_addr(addr);

        // last_ping_time holds the outstanding ping's send time; AF's wrap fix defines
        // exactly -1 as "none" (a wrapped negative stamp still measures).
        const bool outstanding = player && player->net_data && player->net_data->stats.last_ping_time != -1;
        
        process_pong_packet_hook.call_target(data, addr);
        
        if (outstanding && player->net_data->stats.last_ping_time == -1) {
            const auto& stats = player->net_data->stats;
            // Only the recording branch of 0x0047CB80 advances the index; a reset without a
            // recorded sample leaves it at 0, which would index ping_array[-1].
            if (stats.current_ping_idx <= 0) {
                return;
            }
            const int newest = stats.current_ping_idx >= 2 ? 1 : stats.current_ping_idx - 1;
            afstats::on_pong_received(player, stats.ping_array[newest]);
        }
    },
};

CodeInjection process_rcon_req_packet_injection{
    0x0046C536,
    [](auto& regs) {
        // skip rcon req logic
        regs.eip = 0x0046C637;

        if (g_alpine_server_config.rcon_profiles.empty()) {
            return;
        }

        auto stack_frame = regs.esp;
        const auto* addr = addr_as_ref<rf::NetAddr*>(stack_frame + 0x114);
        const auto* data = addr_as_ref<const char*>(stack_frame + 0x110);

        if (addr && data) {
            size_t remaining;
            constexpr size_t rcon_payload_scan_cap = 512; // > any real datagram; used only if the sub-packet length is unavailable
            const size_t max_len = multi_io_subpacket_remaining(data, remaining) ? remaining : rcon_payload_scan_cap;
            if (const auto payload = extract_rcon_payload_from_packet(data, max_len)) {
                handle_rcon_request_packet(reinterpret_cast<const uint8_t*>(payload->data()), payload->size() + 1, *addr);
            }
        }
    },
};

CodeInjection process_rcon_packet_injection{
    0x0046C6F7,
    [](auto& regs) {
        // skip rcon command logic
        regs.eip = 0x0046C7F1;

        if (g_alpine_server_config.rcon_profiles.empty()) {
            return;
        }

        auto stack_frame = regs.esp;
        const auto* addr = addr_as_ref<rf::NetAddr*>(stack_frame + 0x418);
        const auto* data = addr_as_ref<const char*>(stack_frame + 0x414);

        if (addr && data) {
            size_t remaining;
            constexpr size_t rcon_payload_scan_cap = 512; // > any real datagram; used only if the sub-packet length is unavailable
            const size_t max_len = multi_io_subpacket_remaining(data, remaining) ? remaining : rcon_payload_scan_cap;
            const auto payload = extract_rcon_payload_from_packet(data, max_len);

            if (payload) { // early return for failures todo
                const auto [cmd, remainder] = split_once_whitespace(*payload);

                if (!cmd.empty()) {
                    std::string cmd_lower = string_to_lower(cmd);
                    const auto check_result = check_rcon_command_for_addr(*addr, cmd_lower);

                    if (check_result == RconCommandCheckResult::Allowed) {
                        std::string payload_str{payload.value()};
                        // Stock kick and ban run through do_command below.
                        const auto player_action = af_rcon_player_action_from_command(cmd_lower);
                        if (player_action && player_action != AF_RCON_PLAYER_KICK
                            && player_action != AF_RCON_PLAYER_BAN) {
                            send_rcon_feedback(*addr, run_player_admin_rcon_command(cmd_lower, remainder));
                            rf::console::print(
                                "{} issued command '{}' via rcon", rcon_player_name(*addr), payload.value());
                            return;
                        }
                        // special handling for status commands, so rcon holder gets server output
                        if (cmd_lower == "info") {
                            send_rcon_feedback(*addr, build_info_command_output());
                        }
                        else if (cmd_lower == "sv_afstats_events_status") {
                            send_rcon_feedback(*addr, afstats::build_afstats_events_status_output());
                        }
                        else if (cmd_lower == "sv_fflink_status") {
                            send_rcon_feedback(*addr, fflink::build_fflink_status_output());
                        }
                        else if (cmd_lower == "sv_bot_list") {
                            send_rcon_feedback(*addr, server_bots_build_list_output());
                        }
                        else if (cmd_lower == "sv_bot_add" || cmd_lower == "sv_bot_remove") {
                            send_rcon_feedback(*addr, run_server_bot_rcon_command(cmd_lower, remainder));
                        }
                        else if (cmd_lower == "sv_loadpackfiles" && rf::is_dedicated_server) {
                            send_rcon_feedback(*addr, vpackfile_load_user_maps_packfiles());
                        }
                        // otherwise just execute it on the server
                        else {
                            rf::console::do_command(payload_str.c_str());
                        }
                        rf::console::print("{} issued command '{}' via rcon, successfully executed", rcon_player_name(*addr), payload.value());
                        send_rcon_feedback(*addr, std::format("Rcon command '{}' executed successfully.", payload.value()));
                    }
                    else {
                        report_rcon_denied(*addr, cmd, check_result);
                    }
                }
            }
        }
    },
};

CodeInjection process_obj_update_check_flags_injection{
        0x0047E058,
        [](auto& regs) {
            auto stack_frame = regs.esp + 0x9C;
            rf::Player* pp = addr_as_ref<rf::Player*>(stack_frame - 0x6C);
            // Only BL carries this row's flags byte; the rest of EBX is stale from the previous row.
            const int ebx = regs.ebx;
            int flags = ebx & 0xFF;
            rf::Entity* ep = regs.edi;
            bool valid = true;
            if (rf::is_server) {
                // server-side
                if (!pp) {
                    // No player associated with this update; reject rather than dereference pp below.
                    valid = false;
                }
                else if (ep && ep->handle != pp->entity_handle) {
                    if (!vehicle_is_driver_obj_update_row(pp, ep, flags)) {
                        xlog::trace("Invalid obj_update entity {:x} {:x} {}", ep->handle, pp->entity_handle,
                            pp->name.c_str());
                        valid = false;
                    }
                }
                else if (flags & (0x4 | 0x20 | 0x80)) { // OUF_WEAPON_TYPE | OUF_HEALTH_ARMOR | OUF_ARMOR_STATE
                    xlog::info("Invalid obj_update flags {:x}", flags);
                    valid = false;
                }
            }
            if (!valid) {
                regs.edi = 0;
            }
        },
    };

// Largest per-packet decrease still treated as a Super Drain rot tick rather than real damage.
static constexpr float SUPER_DRAIN_MAX_STEP = 1.5f;

// Injected at the point in process_obj_update_packet where a health/armor decrease has been
// confirmed (OUF_HEALTH_ARMOR set, new value < entity value) but before the local-player check.
CodeInjection process_obj_update_health_armor_injection{
    0x0047E4DA,
    [](auto& regs) {
        if (rf::is_server)
            return;
        rf::Entity* entity = regs.edi;
        if (!entity)
            return;
        const auto& server_info = get_af_server_info();
        if (server_info.has_value() && server_info->super_drain) {
            const float new_life = *reinterpret_cast<float*>(regs.esp + 0x18);
            const float new_armor = *reinterpret_cast<float*>(regs.esp + 0x10);
            const float max_life = entity->info ? entity->info->max_life : 100.0f;
            const float max_armor = entity->info ? entity->info->max_armor : 100.0f;
            // A drain tick is a small decrease that leaves the stat at or above its normal max.
            const bool life_is_drain = new_life >= entity->life
                || (entity->life - new_life <= SUPER_DRAIN_MAX_STEP && new_life >= max_life);
            const bool armor_is_drain = new_armor >= entity->armor
                || (entity->armor - new_armor <= SUPER_DRAIN_MAX_STEP && new_armor >= max_armor);
            if (life_is_drain && armor_is_drain) {
                // Reload the new values from the stack and store them.
                regs.eip = 0x0047E533;
                return;
            }
        }
        if (!g_alpine_game_config.spectate_damage_screen_flash)
            return;
        rf::Player* spectated = multi_spectate_get_target_player();
        if (!spectated || spectated == rf::local_player || multi_spectate_is_freelook())
            return;
        if (entity == rf::entity_from_handle(spectated->entity_handle))
            player_damage_feedback();
    },
};

CodeInjection process_obj_update_weapon_fire_injection{
    0x0047E2FF,
    [](auto& regs) {
        rf::Entity* entity = regs.edi;
        int flags = regs.ebx;
        auto stack_frame = regs.esp + 0x9C;
        auto* pp = addr_as_ref<rf::Player*>(stack_frame - 0x6C); // null client-side

        constexpr int ouf_fire = 0x40;
        constexpr int ouf_alt_fire = 0x10;

        bool is_on = flags & ouf_fire;
        bool alt_fire = flags & ouf_alt_fire;
        // Vehicle weapon state comes from af_vehicle_fire edges both ways; a sampled bit misses a
        // one-frame burst and a late row could re-arm a stopped gun.
        if (!vehicle_is_synced_entity_type(entity)) {
            if (is_on) {
                multi_turn_weapon_on(entity, pp, alt_fire);
            }
            else {
                multi_turn_weapon_off(entity);
            }
        }
        regs.eip = 0x0047E346;
    },
};

FunHook<uint8_t()> multi_alloc_player_id_hook{
    0x0046EF00,
    []() {
        uint8_t player_id = multi_alloc_player_id_hook.call_target();
        if (player_id == 0xFF)
            player_id = multi_alloc_player_id_hook.call_target();
        return player_id;
    },
};

FunHook<rf::Object*(int32_t)> multi_get_obj_from_server_handle_hook{
    0x00484B00,
    [](int32_t remote_handle) {
        size_t index = static_cast<uint16_t>(remote_handle);
        if (index >= obj_limit)
            return static_cast<rf::Object*>(nullptr);
        return multi_get_obj_from_server_handle_hook.call_target(remote_handle);
    },
};

FunHook<int32_t(int32_t)> multi_get_obj_handle_from_server_handle_hook{
    0x00484B30,
    [](int32_t remote_handle) {
        size_t index = static_cast<uint16_t>(remote_handle);
        if (index >= obj_limit)
            return -1;
        return multi_get_obj_handle_from_server_handle_hook.call_target(remote_handle);
    },
};

FunHook<void(int32_t, int32_t)> multi_set_obj_handle_mapping_hook{
    0x00484B70,
    [](int32_t remote_handle, int32_t local_handle) {
        size_t index = static_cast<uint16_t>(remote_handle);
        if (index >= obj_limit)
            return;
        multi_set_obj_handle_mapping_hook.call_target(remote_handle, local_handle);
    },
};

CodeInjection process_boolean_packet_validate_shape_index_patch{
    0x004765A3,
    [](auto& regs) { regs.ecx = std::clamp<int>(static_cast<int>(regs.ecx), 0, 3); },
};

CodeInjection process_boolean_packet_validate_room_uid_patch{
    0x0047661C,
    [](auto& regs) {
        int num_rooms = rf::level.geometry->all_rooms.size();
        if (regs.edx < 0 || regs.edx >= num_rooms) {
            xlog::warn("Invalid room in Boolean packet - skipping");
            regs.esp += 0x64;
            regs.eip = 0x004766A5;
        }
    },
};

CodeInjection process_pregame_boolean_packet_validate_shape_index_patch{
    0x0047672F,
    [](auto& regs) {
        // only meshes 0 - 3 are supported
        regs.ecx = std::clamp<int>(static_cast<int>(regs.ecx), 0, 3);
    },
};

CodeInjection process_pregame_boolean_packet_validate_room_uid_patch{
    0x00476752,
    [](auto& regs) {
        int num_rooms = rf::level.geometry->all_rooms.size();
        if (regs.edx < 0 || regs.edx >= num_rooms) {
            xlog::warn("Invalid room in PregameBoolean packet - skipping");
            regs.esp += 0x68;
            regs.eip = 0x004767AA;
        }
    },
};

CodeInjection process_glass_kill_packet_check_room_exists_patch{
    0x004723B3,
    [](auto& regs) {
        if (regs.eax == 0)
            regs.eip = 0x004723EC;
    },
};

std::pair<std::unique_ptr<std::byte[]>, size_t> extend_packet_bytes(const std::byte* data, size_t len, const void* add, size_t add_len)
{
    auto passthrough = [&](const char* why) {
        xlog::warn("extend_packet_bytes: passthrough ({})", why);
        auto out = std::make_unique<std::byte[]>(len);
        std::memcpy(out.get(), data, len);
        return std::pair{std::move(out), len};
    };

    if (!data || len < sizeof(RF_GamePacketHeader))
        return passthrough("bad input");
    if (!add || add_len == 0)
        return passthrough("nothing to append");
    if (len > SIZE_MAX - add_len)
        return passthrough("size_t overflow");

    RF_GamePacketHeader hdr;
    std::memcpy(&hdr, data, sizeof(hdr));

    using size_field_t = decltype(hdr.size);
    static_assert(std::is_unsigned_v<size_field_t>, "header.size must be unsigned");

    // prevent header size overflow
    if (add_len > size_t(std::numeric_limits<size_field_t>::max() - hdr.size))
        return passthrough("header.size overflow");

    auto out = std::make_unique<std::byte[]>(len + add_len);

    hdr.size = static_cast<size_field_t>(hdr.size + static_cast<size_field_t>(add_len));

    // header
    std::memcpy(out.get(), &hdr, sizeof(hdr));
    // old payload
    std::memcpy(out.get() + sizeof(hdr), data + sizeof(hdr), len - sizeof(hdr));
    // appended bytes
    std::memcpy(out.get() + len, add, add_len);

    return {std::move(out), len + add_len};
}

// find game_type field inside a game_info packet
static uint8_t* locate_game_type_field(uint8_t* pkt, size_t len)
{
    if (!pkt || len < sizeof(RF_GamePacketHeader) + 1)
        return nullptr;

    const auto* gh = reinterpret_cast<const RF_GamePacketHeader*>(pkt);
    const size_t pkt_payload_len = gh->size;
    if (len < sizeof(*gh) + pkt_payload_len)
        return nullptr;

    uint8_t* payload = pkt + sizeof(*gh);
    uint8_t* end = payload + pkt_payload_len;

    // game_type follows version and server name
    if (payload >= end)
        return nullptr;
    uint8_t* p = payload + 1;       // skip version
    while (p < end && *p != 0) ++p; // scan server name
    if (p >= end)
        return nullptr;
    ++p; // skip NUL
    if (p >= end)
        return nullptr;
    return p; // p = game_type
}

CallHook<int(const rf::NetAddr*, std::byte*, size_t)> send_game_info_packet_hook{
    0x0047B287,
    [](const rf::NetAddr* addr, std::byte* data, size_t len) {
        // purge stale recorded Alpine client game_info_req entries
        constexpr int seen_ttl_ms = 20000;
        const uint64_t key = addr_key(*addr);
        const int64_t now = timer::get_i64(1000);

        for (auto it = g_af_gi_req_seen.begin(); it != g_af_gi_req_seen.end();) {
            if (now - it->second.last_seen_ms > seen_ttl_ms)
                it = g_af_gi_req_seen.erase(it);
            else
                ++it;
        }

        // determine requester capability from their game_info_req
        uint8_t req_ver = 0;
        if (auto it = g_af_gi_req_seen.find(key); it != g_af_gi_req_seen.end()) {
            req_ver = it->second.ver;
        }

        // Tracks the FactionFiles session, which settles after startup and can lapse,
        // so it is refreshed here rather than only at server init.
        g_game_info_server_flags.stats_enabled = fflink::afstats_server_enabled();

        // level filename (null-terminated, used by AF extensions)
        uint8_t fname[64] = {0};
        size_t fname_len = 0;
        if (rf::level.flags & rf::LEVEL_LOADED) {
            auto s = rf::level.filename.substr(0, 63);
            fname_len = s.size() + 1; // includes null terminator
            std::memcpy(fname, s.c_str(), fname_len);
        }

        // extension for modern AF clients (v1.3+)
        if (req_ver >= 4) {
            af_game_info_ext_v2 ext{};
            ext.set_flags(g_game_info_server_flags);

            uint8_t num_bots = 0;
            uint8_t num_human_players = 0;
            uint8_t num_browsers = 0;
            for (const rf::Player& p : SinglyLinkedList{rf::player_list}) {
                // The demo recorder is not a real client - keep it out of every
                // advertised counter (the stock count excludes it too)
                if (p.is_observer())
                    continue;
                if (p.is_browser)
                    ++num_browsers;
                else if (p.is_bot)
                    ++num_bots;
                else
                    ++num_human_players;
            }
            ext.num_bots = num_bots;
            ext.num_human_players = num_human_players;
            ext.num_browsers = num_browsers;
            ext.num_total_clients = static_cast<uint8_t>(num_bots + num_human_players + num_browsers);

            if (fname_len)
                ext.level_filename.assign(reinterpret_cast<const char*>(fname), fname_len - 1);

            auto tail = ext.serialize_to_wire();
            auto [buf, new_len] = extend_packet_bytes(data, len, tail.data(), tail.size());
            return send_game_info_packet_hook.call_target(addr, buf.get(), new_len);
        }
        else if (req_ver >= 1) {
            // v1 extension for older AF clients: [af_sign_packet_ext][fname\0]
            af_sign_packet_ext ext{};
            ext.set_flags(g_game_info_server_flags);

            std::vector<uint8_t> tail;
            tail.reserve(sizeof(ext) + fname_len);
            tail.insert(tail.end(), reinterpret_cast<const uint8_t*>(&ext),
                reinterpret_cast<const uint8_t*>(&ext) + sizeof(ext));
            if (fname_len)
                tail.insert(tail.end(), fname, fname + fname_len);

            auto [buf, new_len] = extend_packet_bytes(data, len, tail.data(), tail.size());
            return send_game_info_packet_hook.call_target(addr, buf.get(), new_len);
        }
        else {
            // Legacy client: no extension, remap gametype > 2 to avoid crashing
            const uint8_t* gt = locate_game_type_field(reinterpret_cast<uint8_t*>(data), len);
            if (gt && *gt > 2) {
                auto buf = std::make_unique<std::byte[]>(len);
                std::memcpy(buf.get(), data, len);
                reinterpret_cast<uint8_t*>(buf.get())[gt - reinterpret_cast<uint8_t*>(data)] = 2;
                return send_game_info_packet_hook.call_target(addr, buf.get(), len);
            }
            return send_game_info_packet_hook.call_target(addr, data, len);
        }
    },
};

std::pair<std::unique_ptr<std::byte[]>, size_t> append_af_tail(const std::byte* pkt, size_t len, const void* core, size_t core_len)
{
    if (!core || core_len == 0) {
        // passthrough
        return extend_packet_bytes(pkt, len, nullptr, 0);
    }

    // tail = [core][footer]
    AFFooter f{};
    f.total_len = static_cast<uint16_t>(core_len);
    f.magic = AF_FOOTER_MAGIC;

    std::vector<uint8_t> tail;
    tail.reserve(core_len + sizeof(f));
    tail.insert(tail.end(),
        reinterpret_cast<const uint8_t*>(core),
        reinterpret_cast<const uint8_t*>(core) + core_len);
    const uint8_t* fptr = reinterpret_cast<const uint8_t*>(&f);
    tail.insert(tail.end(), fptr, fptr + sizeof(f));

    return extend_packet_bytes(pkt, len, tail.data(), tail.size());
}

CallHook<int(const rf::NetAddr*, std::byte*, size_t)> send_game_info_req_packet_hook{
    0x0047B470,
    [](const rf::NetAddr* addr, std::byte* data, size_t len) {
        AFGameInfoReq core{ALPINE_FACTION_SIGNATURE, af_game_info_req_ext_ver};
        auto [buf, new_len] = append_af_tail(data, len, &core, sizeof(core));
        return send_game_info_req_packet_hook.call_target(addr, buf.get(), new_len);
    },
};

std::pair<std::unique_ptr<std::byte[]>, size_t> append_af_v3_tail(
    const std::byte* pkt, size_t len, const AFJoinReq_v2& core_af_ext, const std::vector<uint8_t>& tlvs)
{
    // tail is [core_af_ext][tlvs][footer]
    const uint16_t total_len = static_cast<uint16_t>(sizeof(core_af_ext) + tlvs.size());
    std::vector<uint8_t> tail;
    tail.reserve(total_len + sizeof(AFFooter));

    // core_af_ext
    tail.insert(tail.end(), reinterpret_cast<const uint8_t*>(&core_af_ext), reinterpret_cast<const uint8_t*>(&core_af_ext) + sizeof(core_af_ext));

    // tlvs
    tail.insert(tail.end(), tlvs.begin(), tlvs.end());

    // footer
    AFFooter f{};
    f.total_len = total_len; 
    f.magic = AF_FOOTER_MAGIC;
    const uint8_t* fptr = reinterpret_cast<const uint8_t*>(&f);
    tail.insert(tail.end(), fptr, fptr + sizeof(f));

    return extend_packet_bytes(pkt, len, tail.data(), tail.size());
}

ConsoleCommand2 bot_shared_secret_cmd{
    "bot_shared_secret",
    [] (const std::optional<uint32_t> secret) {
        if (rf::is_dedicated_server) {
            rf::console::print(
                "This console variable is not available on dedicated servers"
            );
            return;
        }

        if (secret.has_value()) {
            g_alpine_game_config.bot_shared_secret = secret.value();
        }

        if (g_alpine_game_config.bot_shared_secret) {
            rf::console::print(
                "Bot shared secret is {}",
                g_alpine_game_config.bot_shared_secret
            );
        } else {
             rf::console::print("Bot shared secret is 0 [disabled]");
        }
    },
    "Set a shared secret to signal your client as a bot",
};

enum JoinReqTlv : uint8_t {
    JR_TLV_BOT_SHARED_SECRET = 0x1,
};

static_assert(sizeof(RF_JoinRequestPacket) == 4);

CallHook<int(const rf::NetAddr*, std::byte*, size_t)> send_join_req_packet_hook{
    0x0047ABFB,
    [] (const rf::NetAddr* const addr, std::byte* const data, const size_t len) {
        // If this server's browser entry says its game type is one we don't
        // recognize, block the join here before any packet goes out.
        if (addr) {
            const AFGameInfoExtra* extra = get_server_browser_extra(*addr);
            if (extra && extra->unknown_game_type) {
                cancel_pending_join();
                show_unsupported_game_type_popup();
                return 0;
            }
            fflink::afstats_client_on_join_req(*addr, extra && (extra->af_flags & AF_GI_FLAG_STATS_ENABLED));

            // name\0, then a u32 entity type, then password\0 follow RF_JoinRequestPacket's fixed part.
            const auto* const name = reinterpret_cast<const char*>(data) + sizeof(RF_JoinRequestPacket);
            const size_t name_space = len > sizeof(RF_JoinRequestPacket) ? len - sizeof(RF_JoinRequestPacket) : 0;
            const auto* const name_end = static_cast<const char*>(std::memchr(name, '\0', name_space));
            const size_t password_offset = name_end
                ? static_cast<size_t>(name_end - reinterpret_cast<const char*>(data)) + 1 + sizeof(uint32_t)
                : len;
            discord_presence_on_join_request(*addr, password_offset >= len || data[password_offset] != std::byte{0});
            std::string password{};
            if (password_offset < len) {
                const char* const text = reinterpret_cast<const char*>(data) + password_offset;
                password.assign(text, strnlen(text, len - password_offset));
            }
            timed_out_rejoin_on_join_request(*addr, std::move(password));
        }

        const bool session_client_bot_mode = client_bot_launch_enabled();

        // Add Alpine Faction info to join_req packet
        AFJoinReq_v2 ext_data{
            .signature = ALPINE_FACTION_SIGNATURE,
            .version_major = VERSION_MAJOR,
            .version_minor = VERSION_MINOR,
            .version_patch = VERSION_PATCH,
            .version_type = VERSION_TYPE,
            .max_rfl_version = MAXIMUM_RFL_VERSION,
            .flags = 0u,
        };
        if (session_client_bot_mode) {
            ext_data.flags |= static_cast<uint32_t>(AlpineFactionJoinReqPacketExt::Flags::client_bot);
        }
        if (is_d3d11()) {
            ext_data.flags |= static_cast<uint32_t>(AlpineFactionJoinReqPacketExt::Flags::client_d3d11);
        }
        ext_data.flags |= static_cast<uint32_t>(AlpineFactionJoinReqPacketExt::Flags::client_delta_obj_update);

        std::vector<uint8_t> tlvs{};
        tlvs.reserve(32);
        TlvWriter<JoinReqTlv> writer{tlvs};
        if (session_client_bot_mode && g_alpine_game_config.bot_shared_secret) {
            writer.write_le(
                JR_TLV_BOT_SHARED_SECRET,
                g_alpine_game_config.bot_shared_secret
            );
        }
        const auto [buf, new_len] = append_af_v3_tail(data, len, ext_data, tlvs);

        return send_join_req_packet_hook.call_target(addr, buf.get(), new_len);
    },
};

FunHook<MultiIoPacketHandler> process_ctf_flag_dropped_packet_hook{
    0x00474D70,
    [](char* data, const rf::NetAddr& addr) {
        process_ctf_flag_dropped_packet_hook.call_target(data, addr);
        if (!data) {
            return;
        }

        RFCtfFlagDroppedPacket packet{};
        // Bound the copy to the bytes actually remaining for this sub-packet.
        size_t remaining;
        if (multi_io_subpacket_remaining(data, remaining) && remaining < sizeof(packet)) {
            return;
        }
        std::memcpy(&packet, data, sizeof(packet));
        waypoints_on_ctf_flag_dropped_packet(packet.is_red == 1, packet.get_flag_position());
    },
};

FunHook<MultiIoPacketHandler> process_ctf_flag_returned_packet_hook{
    0x00474420,
    [](char* data, const rf::NetAddr& addr) {
        process_ctf_flag_returned_packet_hook.call_target(data, addr);
        if (!data) {
            return;
        }

        RFCtfFlagSingleTeamPacket packet{};
        size_t remaining;
        if (multi_io_subpacket_remaining(data, remaining) && remaining < sizeof(packet)) {
            return;
        }
        std::memcpy(&packet, data, sizeof(packet));
        waypoints_on_ctf_flag_returned_packet(packet.is_red == 1);
    },
};

FunHook<MultiIoPacketHandler> process_ctf_flag_captured_packet_hook{
    0x004742E0,
    [](char* data, const rf::NetAddr& addr) {
        process_ctf_flag_captured_packet_hook.call_target(data, addr);
        if (!data) {
            return;
        }

        RFCtfFlagSingleTeamPacket packet{};
        size_t remaining;
        if (multi_io_subpacket_remaining(data, remaining) && remaining < sizeof(packet)) {
            return;
        }
        std::memcpy(&packet, data, sizeof(packet));
        waypoints_on_ctf_flag_captured_packet(packet.is_red == 1);
    },
};

FunHook<MultiIoPacketHandler> process_ctf_flag_picked_up_packet_hook{
    0x00474040,
    [](char* data, const rf::NetAddr& addr) {
        process_ctf_flag_picked_up_packet_hook.call_target(data, addr);
        if (!data) {
            return;
        }

        RFCtfFlagPickedUpPacket packet{};
        size_t remaining;
        if (multi_io_subpacket_remaining(data, remaining) && remaining < sizeof(packet)) {
            return;
        }
        std::memcpy(&packet, data, sizeof(packet));
        waypoints_on_ctf_flag_picked_up_packet(packet.picker_player_id);
    },
};

CallHook<int(const rf::NetAddr*, std::byte*, size_t)> send_join_accept_packet_hook{
    0x0047A825,
    [](const rf::NetAddr* addr, std::byte* data, size_t len) {
        // Add Alpine Faction signature to join_accept packet
        AlpineFactionJoinAcceptPacketExt ext_data;
        if (server_is_saving_enabled()) {
            ext_data.flags |= AlpineFactionJoinAcceptPacketExt::Flags::saving_enabled;
        }
        if (server_allow_fullbright_meshes()) {
            ext_data.flags |= AlpineFactionJoinAcceptPacketExt::Flags::allow_fb_mesh;
        }
        if (server_allow_lightmaps_only()) {
            ext_data.flags |= AlpineFactionJoinAcceptPacketExt::Flags::allow_lmap;
        }
        if (server_allow_disable_screenshake()) {
            ext_data.flags |= AlpineFactionJoinAcceptPacketExt::Flags::allow_no_ss;
        }
        if (server_no_player_collide()) {
            ext_data.flags |= AlpineFactionJoinAcceptPacketExt::Flags::no_player_collide;
        }
        if (!server_exposure_damage()) {
            ext_data.flags |= AlpineFactionJoinAcceptPacketExt::Flags::no_exposure_damage;
        }
        if (server_allow_disable_muzzle_flash()) {
            ext_data.flags |= AlpineFactionJoinAcceptPacketExt::Flags::allow_no_mf;
        }
        if (server_apply_click_limiter()) {
            ext_data.flags |= AlpineFactionJoinAcceptPacketExt::Flags::click_limit;
            ext_data.semi_auto_cooldown = server_get_alpine_config().click_limiter_config.cooldown;
        }
        if (server_gaussian_spread()) {
            ext_data.flags |= AlpineFactionJoinAcceptPacketExt::Flags::gaussian_spread;
        }
        if (server_location_pinging()) {
            ext_data.flags |= AlpineFactionJoinAcceptPacketExt::Flags::location_pinging;
        }
        if (server_delayed_spawns()) {
            ext_data.flags |= AlpineFactionJoinAcceptPacketExt::Flags::delayed_spawns;
        }
        if (server_geo_chunk_physics()) {
            ext_data.flags |= AlpineFactionJoinAcceptPacketExt::Flags::geo_chunk_physics;
        }
        if (server_allow_footsteps()) {
            ext_data.flags |= AlpineFactionJoinAcceptPacketExt::Flags::allow_footsteps;
        }
        if (server_allow_outlines()) {
            ext_data.flags |= AlpineFactionJoinAcceptPacketExt::Flags::allow_outlines;
        }
        if (server_allow_outlines_xray()) {
            ext_data.flags |= AlpineFactionJoinAcceptPacketExt::Flags::allow_outlines_xray;
        }
        // Clients fast-forward relayed projectiles to match the server's advanced copies
        if (g_alpine_server_config.projectile_lag_comp) {
            ext_data.flags |= AlpineFactionJoinAcceptPacketExt::Flags::projectile_lag_comp;
        }
        ext_data.server_netfps = static_cast<uint16_t>(g_alpine_game_config.server_netfps);
        ext_data.projectile_lag_comp_max_ms = static_cast<uint16_t>(g_alpine_server_config.projectile_lag_comp_max_ms);
        if (g_alpine_server_config.delta_obj_update) {
            ext_data.flags |= AlpineFactionJoinAcceptPacketExt::Flags::delta_obj_update;
        }
        if (server_clear_stale_movement_input()) {
            ext_data.flags |= AlpineFactionJoinAcceptPacketExt::Flags::clear_stale_movement_input;
        }
        if (server_sprays_enabled()) {
            ext_data.flags |= AlpineFactionJoinAcceptPacketExt::Flags::allow_sprays;
        }
        if (server_is_match_mode_enabled()) {
            ext_data.flags |= AlpineFactionJoinAcceptPacketExt::Flags::match_mode;
        }
        // Instagib makes the rail a no-clip weapon; deliver it on join so the
        // client's fire/reload prediction matches (only the rail is supported).
        if (g_alpine_server_config_active_rules.mutators.no_featured_reload &&
            g_alpine_server_config_active_rules.mutators.featured_weapon_index == rf::rail_gun_weapon_type) {
            ext_data.flags |= AlpineFactionJoinAcceptPacketExt::Flags::featured_no_clip;
        }
        // Arena: refill the killer's current clip on a frag; the client does this
        // itself without a reload packet.
        if (g_alpine_server_config_active_rules.mutators.reload_weapon_on_kill) {
            ext_data.flags |= AlpineFactionJoinAcceptPacketExt::Flags::reload_on_kill;
        }
        // Super Drain: the client suppresses the stock damage feedback for the
        // server's drain ticks, so it has to know the mutator is active.
        if (g_alpine_server_config_active_rules.mutators.super_drain_enabled) {
            ext_data.flags |= AlpineFactionJoinAcceptPacketExt::Flags::super_drain;
        }
        // Jetpacks: the client owns the entire movement, so it has to know.
        if (g_alpine_server_config_active_rules.mutators.jetpacks_enabled) {
            ext_data.flags |= AlpineFactionJoinAcceptPacketExt::Flags::jetpacks;
        }
        // Low gravity: the client owns the entire movement, so it has to know.
        if (g_alpine_server_config_active_rules.mutators.low_gravity_enabled) {
            ext_data.flags |= AlpineFactionJoinAcceptPacketExt::Flags::low_gravity;
        }
        // Skiing: the client owns the entire movement, so it has to know.
        if (g_alpine_server_config_active_rules.mutators.skiing_enabled) {
            ext_data.flags |= AlpineFactionJoinAcceptPacketExt::Flags::skiing;
        }
        // Dodging: the client owns the entire movement, so it has to know.
        if (g_alpine_server_config_active_rules.mutators.dodging_enabled) {
            ext_data.flags |= AlpineFactionJoinAcceptPacketExt::Flags::dodging;
        }
        // Pogo: the client owns the entire movement, so it has to know.
        if (g_alpine_server_config_active_rules.mutators.pogo_enabled) {
            ext_data.flags |= AlpineFactionJoinAcceptPacketExt::Flags::pogo;
        }
        // Gibbing Scrapyard mode: gibs are spawned client-side, so the client picks the meshes.
        if (g_alpine_server_config_active_rules.gibbing.scrapyard) {
            ext_data.flags |= AlpineFactionJoinAcceptPacketExt::Flags::scrapyard_gibs;
        }
        // Direct connects have no browser game_info entry, so this is the only
        // point at which they learn to run the stats key exchange.
        if (fflink::afstats_server_enabled()) {
            ext_data.flags |= AlpineFactionJoinAcceptPacketExt::Flags::stats_enabled;
            xlog::debug("[afstats] advertising stats-enabled in join_accept");
        }
        // AF 1.3+ clients: use footer-based format for forward compatibility
        // Older clients: use legacy raw struct (they don't know about the footer)
        bool use_footer = g_joining_client_version == ClientSoftware::AlpineFaction
            && (g_joining_player_info.version_major > 1
                || (g_joining_player_info.version_major == 1 && g_joining_player_info.version_minor >= 3));
        auto [buf, new_len] = use_footer
            ? append_af_tail(data, len, &ext_data, sizeof(ext_data))
            : extend_packet_bytes(data, len, &ext_data, sizeof(ext_data));
        // Demo recorder: write the finished bytes (incl. the AF ext that populates
        // g_af_server_info on playback) into the demo instead of a socket
        if (demo_record_capture_join_accept(*addr, buf.get(), new_len)) {
            return static_cast<int>(new_len);
        }
        return send_join_accept_packet_hook.call_target(addr, buf.get(), new_len);
    },
};

// How much of the AF join_accept extension could be read. This trichotomy is
// load-bearing for the stats flag:
//   absent      - no AF extension at all (stock/DF/legacy non-AF). The ONLY state
//                 permitted to clear a browser-derived stats flag to false.
//   unparseable - AF-ish but the stats flag can't be trusted (footer magic without our
//                 signature, or the signature read but the flags field was truncated
//                 before it). Leave the browser-derived flag as-is; never downgrade a
//                 real stats server's player to untracked on a short/corrupt accept.
//   parsed_full - the flags field was positively read; the stats flag is authoritative.
enum class JoinAcceptAf
{
    absent,
    unparseable,
    parsed_full,
};

// Parse AF extension from join_accept payload.
// payload: points to start of payload (past 3-byte RF_GamePacketHeader)
// payload_len: header.size field from the packet header
// ext_offset: offset within payload where AF extension is expected (from stock field parsing)
// Handles both footer-based (AF 1.3+) and legacy (pre-1.3) formats. `out` is populated
// (and af_signature validated) for the parsed_* results.
static JoinAcceptAf parse_join_accept_af_ext(const uint8_t* payload, size_t payload_len, size_t ext_offset,
    AlpineFactionJoinAcceptPacketExt& out)
{
    std::memset(&out, 0, sizeof(out));
    if (!payload || payload_len == 0)
        return JoinAcceptAf::unparseable; // no usable payload: not a positive non-AF signal

    const uint8_t* end = payload + payload_len;

    // The stats flag lives past the signature; count the flag as read only when the copied
    // span reached the end of the flags field. Real AF servers always send the full struct,
    // so a signature-but-flags-truncated accept is a defensive path for a corrupted/short
    // packet, never a normal one — it falls under `unparseable` (flag can't be trusted).
    const size_t flags_end = offsetof(AlpineFactionJoinAcceptPacketExt, flags)
        + sizeof(AlpineFactionJoinAcceptPacketExt::Flags);
    const auto classify = [flags_end](size_t copy_len) {
        return copy_len >= flags_end ? JoinAcceptAf::parsed_full : JoinAcceptAf::unparseable;
    };

    // Try footer-based parsing first (AF 1.3+ server)
    if (payload_len >= sizeof(AFFooter)) {
        AFFooter footer;
        std::memcpy(&footer, end - sizeof(AFFooter), sizeof(AFFooter));
        if (footer.magic == AF_FOOTER_MAGIC) {
            const size_t core_len = footer.total_len;
            if (core_len <= payload_len - sizeof(AFFooter)) {
                const uint8_t* core = end - sizeof(AFFooter) - core_len;
                if (core >= payload) {
                    size_t copy_len = std::min(sizeof(out), core_len);
                    std::memcpy(&out, core, copy_len);
                    if (out.af_signature == ALPINE_FACTION_SIGNATURE) {
                        return classify(copy_len);
                    }
                }
            }
            // Footer magic present but the core did not yield our signature: an AF
            // extension is here, just not one we can read — not a stock/DF server.
            return JoinAcceptAf::unparseable;
        }
    }

    // Fallback: legacy format (pre-1.3 server) — extension appended raw after stock fields
    if (ext_offset >= payload_len) return JoinAcceptAf::absent;
    const uint8_t* p = payload + ext_offset;
    size_t tail_len = end - p;
    if (tail_len == 0) return JoinAcceptAf::absent;

    size_t copy_len = std::min(sizeof(out), tail_len);
    std::memcpy(&out, p, copy_len);
    if (out.af_signature != ALPINE_FACTION_SIGNATURE) {
        return JoinAcceptAf::absent; // stock/DF/other: no AF extension present
    }
    return classify(copy_len);
}

// Gate process_join_accept_packet so the engine never assigns an unknown
// game type to rf::netgame.type. Covers cases the browser-side gate can't.
// Examples: direct connect and stale browser entries.
FunHook<MultiIoPacketHandler> process_join_accept_unsupported_gt_guard{
    0x0047A840,
    [](char* data, const rf::NetAddr& addr) {
        if (data) {
            uint16_t payload_len = 0;
            std::memcpy(&payload_len, data - 2, sizeof(payload_len));
            // Clamp header.size to the bytes actually remaining in the datagram.
            size_t subpkt_remaining;
            if (multi_io_subpacket_remaining(data, subpkt_remaining) && subpkt_remaining < payload_len) {
                payload_len = static_cast<uint16_t>(subpkt_remaining);
            }

            const uint8_t* payload = reinterpret_cast<const uint8_t*>(data);
            const uint8_t* end = payload + payload_len;
            const uint8_t* p = payload;

            // Skip null-terminated level filename
            while (p < end && *p != 0) ++p;
            if (p < end) {
                ++p; // skip null terminator
                if (static_cast<size_t>(end - p) >= sizeof(RF_JoinAcceptRest)) {
                    RF_JoinAcceptRest rest;
                    std::memcpy(&rest, p, sizeof(rest));
                    if (rest.game_type >= RF_GT_UNK) {
                        // Cache the result. The server browser only sends
                        // game_info_req to tracker-discovered servers, so a
                        // server reached via -url / direct-connect won't have
                        // an entry.
                        AFGameInfoExtra cached{};
                        cached.unknown_game_type = true;
                        g_server_browser_extra[addr_key(addr)] = std::move(cached);

                        cancel_pending_join();
                        rf::multi_stop();
                        show_unsupported_game_type_popup();
                        rf::gameseq_set_state(rf::GS_MAIN_MENU, false);
                        return;
                    }
                }
            }
        }
        process_join_accept_unsupported_gt_guard.call_target(data, addr);
    },
};

CodeInjection process_join_accept_injection{
    0x0047A979,
    [](auto& regs) {
        AlpineFactionJoinAcceptPacketExt ext_data{}; // zeroed by parse_join_accept_af_ext before use
        const uint8_t* payload = reinterpret_cast<const uint8_t*>(static_cast<std::byte*>(regs.ebp));
        RF_GamePacketHeader hdr;
        std::memcpy(&hdr, payload - sizeof(RF_GamePacketHeader), sizeof(hdr));
        size_t payload_len = hdr.size;
        // Clamp hdr.size to the bytes actually remaining in the datagram.
        size_t subpkt_remaining;
        if (multi_io_subpacket_remaining(payload, subpkt_remaining) && subpkt_remaining < payload_len) {
            payload_len = subpkt_remaining;
        }
        size_t ext_offset = static_cast<size_t>(regs.esi) + 5;

        JoinAcceptAf af_result = parse_join_accept_af_ext(payload, payload_len, ext_offset, ext_data);
        // Only a fully-read extension drives server_info: a truncated/corrupt accept is
        // untrustworthy, so it is treated like the no-extension case for server_info and
        // handled separately for the stats flag below.
        bool parsed = af_result == JoinAcceptAf::parsed_full;

        xlog::debug("Checking for join_accept AF extension: {:08X} (parsed: {})", ext_data.af_signature, parsed);
        if (parsed) {
            AlpineFactionServerInfo server_info;
            server_info.version_major = ext_data.version_major;
            server_info.version_minor = ext_data.version_minor;
            server_info.version_patch = ext_data.version_patch;
            server_info.version_type = ext_data.version_type;
            xlog::debug("Got AF server info: {} {} {}", ext_data.version_major, ext_data.version_minor,
                static_cast<uint32_t>(ext_data.flags));
            server_info.saving_enabled = !!(ext_data.flags & AlpineFactionJoinAcceptPacketExt::Flags::saving_enabled);
            server_info.allow_fb_mesh = !!(ext_data.flags & AlpineFactionJoinAcceptPacketExt::Flags::allow_fb_mesh);
            server_info.allow_lmap = !!(ext_data.flags & AlpineFactionJoinAcceptPacketExt::Flags::allow_lmap);
            server_info.allow_no_ss = !!(ext_data.flags & AlpineFactionJoinAcceptPacketExt::Flags::allow_no_ss);
            server_info.no_player_collide = !!(ext_data.flags & AlpineFactionJoinAcceptPacketExt::Flags::no_player_collide);
            server_info.allow_no_mf = !!(ext_data.flags & AlpineFactionJoinAcceptPacketExt::Flags::allow_no_mf);
            server_info.click_limit = !!(ext_data.flags & AlpineFactionJoinAcceptPacketExt::Flags::click_limit);
            server_info.gaussian_spread = !!(ext_data.flags & AlpineFactionJoinAcceptPacketExt::Flags::gaussian_spread);
            server_info.location_pinging = !!(ext_data.flags & AlpineFactionJoinAcceptPacketExt::Flags::location_pinging);
            server_info.delayed_spawns = !!(ext_data.flags & AlpineFactionJoinAcceptPacketExt::Flags::delayed_spawns);
            server_info.geo_chunk_physics = !!(ext_data.flags & AlpineFactionJoinAcceptPacketExt::Flags::geo_chunk_physics);
            server_info.allow_footsteps = !!(ext_data.flags & AlpineFactionJoinAcceptPacketExt::Flags::allow_footsteps);
            server_info.allow_outlines = !!(ext_data.flags & AlpineFactionJoinAcceptPacketExt::Flags::allow_outlines);
            server_info.allow_outlines_xray = !!(ext_data.flags & AlpineFactionJoinAcceptPacketExt::Flags::allow_outlines_xray);
            server_info.clear_stale_movement_input = !!(ext_data.flags & AlpineFactionJoinAcceptPacketExt::Flags::clear_stale_movement_input);
            server_info.allow_sprays = !!(ext_data.flags & AlpineFactionJoinAcceptPacketExt::Flags::allow_sprays);
            server_info.match_mode = !!(ext_data.flags & AlpineFactionJoinAcceptPacketExt::Flags::match_mode);
            server_info.reload_on_kill = !!(ext_data.flags & AlpineFactionJoinAcceptPacketExt::Flags::reload_on_kill);
            server_info.super_drain = !!(ext_data.flags & AlpineFactionJoinAcceptPacketExt::Flags::super_drain);
            server_info.jetpacks = !!(ext_data.flags & AlpineFactionJoinAcceptPacketExt::Flags::jetpacks);
            server_info.low_gravity = !!(ext_data.flags & AlpineFactionJoinAcceptPacketExt::Flags::low_gravity);
            server_info.skiing = !!(ext_data.flags & AlpineFactionJoinAcceptPacketExt::Flags::skiing);
            server_info.dodging = !!(ext_data.flags & AlpineFactionJoinAcceptPacketExt::Flags::dodging);
            server_info.pogo = !!(ext_data.flags & AlpineFactionJoinAcceptPacketExt::Flags::pogo);
            server_info.scrapyard_gibs = !!(ext_data.flags & AlpineFactionJoinAcceptPacketExt::Flags::scrapyard_gibs);
            server_info.no_exposure_damage = !!(ext_data.flags & AlpineFactionJoinAcceptPacketExt::Flags::no_exposure_damage);
            server_info.projectile_lag_comp =
                !!(ext_data.flags & AlpineFactionJoinAcceptPacketExt::Flags::projectile_lag_comp);
            server_info.server_netfps = ext_data.server_netfps;
            server_info.projectile_lag_comp_max_ms = ext_data.projectile_lag_comp_max_ms;
            server_info.delta_obj_update =
                !!(ext_data.flags & AlpineFactionJoinAcceptPacketExt::Flags::delta_obj_update);
            // featured_no_clip is intentionally not stored here, it's consumed inline below via mutators_set_no_clip_weapon.

            // parsed_full is the only state reaching this branch, so the stats flag was
            // positively read and is authoritative for settling the session.
            fflink::afstats_client_on_join_accept(
                !!(ext_data.flags & AlpineFactionJoinAcceptPacketExt::Flags::stats_enabled));

            constexpr float default_fov = 90.0f;
            if (!!(ext_data.flags & AlpineFactionJoinAcceptPacketExt::Flags::max_fov) && ext_data.max_fov >= default_fov) {
                server_info.max_fov = ext_data.max_fov;
            }
            if (!!(ext_data.flags & AlpineFactionJoinAcceptPacketExt::Flags::click_limit)) {
                server_info.semi_auto_cooldown = ext_data.semi_auto_cooldown;
            }
            g_af_server_info = std::optional{server_info};

            // Mirror the server's no-clip featured weapon (Instagib rail) on join
            // so client-side fire/reload prediction matches.
            mutators_set_no_clip_weapon(
                !!(ext_data.flags & AlpineFactionJoinAcceptPacketExt::Flags::featured_no_clip)
                    ? rf::rail_gun_weapon_type
                    : -1);

            // Settle local gravity against it.
            mutators_update_low_gravity();

            // Update footstep activation based on server permissions
            evaluate_footsteps();
        }
        else {
            g_af_server_info.reset();
            mutators_set_no_clip_weapon(-1); // non-AF server: ensure no stale override
            mutators_update_low_gravity();   // no stale gravity override
            evaluate_footsteps();
            // Only a confidently non-AF accept clears the browser-derived stats flag: a
            // server with no AF extension at all cannot host stats, and the browser entry
            // we may have latched from is not the server speaking. An AF extension that is
            // present but unreadable is deliberately left alone — hard-clearing it here
            // silently downgrades a real stats server's player to untracked for the whole
            // session..
            if (af_result == JoinAcceptAf::absent) {
                fflink::afstats_client_on_join_accept(false);
            }
            else {
                xlog::debug("[afstats] join_accept AF extension present but unparseable; "
                            "leaving the stats flag as the browser reported it");
            }
        }
    },
};

static bool parse_af_tail_v3(const uint8_t* payload, size_t payload_len, const AFJoinReq_v2*& out_prefix, const uint8_t*& tlv_begin, const uint8_t*& tlv_end)
{
    if (payload_len < sizeof(AFFooter))
        return false;

    const uint8_t* end = payload + payload_len;
    const auto* footer = reinterpret_cast<const AFFooter*>(end - sizeof(AFFooter));
    if (footer->magic != AF_FOOTER_MAGIC) // validate footer
        return false;

    const uint16_t total_len = footer->total_len;
    if (total_len < sizeof(AFJoinReq_v2))
        return false;
    if (total_len > payload_len - sizeof(AFFooter)) // may be a mistake
        return false;

    const uint8_t* af_start = end - sizeof(AFFooter) - total_len;
    if (af_start < payload)
        return false;

    const auto* pre = reinterpret_cast<const AFJoinReq_v2*>(af_start);
    if (pre->signature != ALPINE_FACTION_SIGNATURE) // validate AF extension
        return false;

    out_prefix = pre;
    tlv_begin = af_start + sizeof(AFJoinReq_v2);
    tlv_end = end - sizeof(AFFooter);
    return true;
}

static bool parse_af_join_req_any_tail(const uint8_t* pkt, size_t datalen, size_t rawlen)
{
    g_joining_client_version = ClientSoftware::Unknown;
    g_joining_player_info = {};
    if (!pkt || datalen < sizeof(RF_GamePacketHeader) || rawlen < sizeof(RF_GamePacketHeader))
        return false;

    RF_GamePacketHeader gh{};
    std::memcpy(&gh, pkt, sizeof(gh));
    if (gh.type != RF_GPT_JOIN_REQUEST)
        return false;

    const size_t rf_payload_end = sizeof(RF_GamePacketHeader) + gh.size;

    // is it a browser?
    // Note: RFSB appends its tail after the boundary of the RF header size field
    if (rawlen >= rf_payload_end + sizeof(SBJoinReq_v5_1)) { // rfsb 5.1.4
        SBJoinReq_v5_1 t{};
        std::memcpy(&t, pkt + rf_payload_end, sizeof(t));

        const bool is_rfsb =
            t.sig == 0xEB &&
            t.c1 == 0x05 &&
            t.c2 == 0x00 &&
            t.c3 == 0x01 &&
            t.c4 == 0x03 &&
            t.c5 == 0x8B &&
            t.c6 == 0x05 &&
            t.c7 == 0x01 &&
            t.c8 == 0xBD;

        if (is_rfsb) {
            g_joining_client_version = ClientSoftware::Browser;
            g_joining_player_info.af_signature = t.sig;
            g_joining_player_info.version_major = 5u;
            g_joining_player_info.version_minor = 1u;
            g_joining_player_info.version_patch = 4u;
            g_joining_player_info.version_type = VERSION_TYPE_RELEASE;
            g_joining_player_info.max_rfl_version = MAXIMUM_RFL_VERSION;
            g_joining_player_info.flags = AlpineFactionJoinReqPacketExt::Flags::none;
            return true;
        }
    }

    if (rawlen >= rf_payload_end + sizeof(SBJoinReq_v5_0)) { // rfsb 5.0.1
        SBJoinReq_v5_0 t{};
        std::memcpy(&t, pkt + rf_payload_end, sizeof(t));

        const bool is_rfsb =
            t.sig == 0xEB &&
            t.c0 == 0x05 &&
            t.c1 == 0x00 &&
            t.c2 == 0x01 &&
            t.c3 == 0x03 &&
            t.c4 == 0x8B &&
            t.c5 == 0x05 &&
            t.c6 == 0x00;

        if (is_rfsb) {
            g_joining_client_version = ClientSoftware::Browser;
            g_joining_player_info.af_signature = t.sig;
            g_joining_player_info.version_major = 5u;
            g_joining_player_info.version_minor = 0u;
            g_joining_player_info.version_patch = 1u;
            g_joining_player_info.version_type = VERSION_TYPE_RELEASE;
            g_joining_player_info.max_rfl_version = MAXIMUM_RFL_VERSION;
            g_joining_player_info.flags = AlpineFactionJoinReqPacketExt::Flags::none;
            return true;
        }
    }

    // not a browser, is it a Alpine or Dash client?
    const uint8_t* payload = pkt + sizeof(gh);
    const size_t plen = gh.size;
    if (datalen < sizeof(gh) + plen)
        return false;

    // try to parse as v3 (AF v1.2+)
    const AFJoinReq_v2* pre = nullptr;
    const uint8_t *tlv_b = nullptr, *tlv_e = nullptr;

    if (parse_af_tail_v3(payload, plen, pre, tlv_b, tlv_e)) {
        xlog::debug("matched v3 join_req tail with signature {}", pre->signature);
        g_joining_client_version = ClientSoftware::AlpineFaction;
        g_joining_player_info.af_signature = pre->signature;
        g_joining_player_info.version_major = pre->version_major;
        g_joining_player_info.version_minor = pre->version_minor;
        g_joining_player_info.version_patch = pre->version_patch;
        g_joining_player_info.version_type = pre->version_type;
        g_joining_player_info.max_rfl_version = pre->max_rfl_version;
        g_joining_player_info.flags = static_cast<AlpineFactionJoinReqPacketExt::Flags>(pre->flags);

        TlvReader<JoinReqTlv> reader{tlv_b, tlv_e};
        while (std::optional value = reader.next()) {
            if (value->type == JR_TLV_BOT_SHARED_SECRET) {
                const std::optional<uint32_t> secret = value->read_le<uint32_t>();
                if (secret && *secret) {
                    g_joining_player_info.bot_shared_secret = secret;
                }
            }
        }

        return true;
    }

    // try to parse as v2 (AF v1.1)
    if (plen >= sizeof(AFJoinReq_v2)) {
        const uint8_t* p = payload + plen - sizeof(AFJoinReq_v2);
        const auto* v2 = reinterpret_cast<const AFJoinReq_v2*>(p);
        xlog::debug("matched v2 join_req tail, sig {}", v2->signature);
        if (v2->signature == ALPINE_FACTION_SIGNATURE) {
            g_joining_client_version = ClientSoftware::AlpineFaction;
            g_joining_player_info.af_signature = v2->signature;
            g_joining_player_info.version_major = v2->version_major;
            g_joining_player_info.version_minor = v2->version_minor;
            g_joining_player_info.version_patch = v2->version_patch;
            g_joining_player_info.version_type = v2->version_type;
            g_joining_player_info.max_rfl_version = v2->max_rfl_version;
            g_joining_player_info.flags = static_cast<AlpineFactionJoinReqPacketExt::Flags>(v2->flags);
            return true;
        }
    }

    // try to parse as v1 (AF v1.0)
    if (plen >= sizeof(AFJoinReq_v1)) {        
        const uint8_t* p = payload + plen - sizeof(AFJoinReq_v1);
        const auto* v1 = reinterpret_cast<const AFJoinReq_v1*>(p);
        xlog::debug("matched v1 join_req tail, sig {}", v1->signature);
        if (v1->signature == ALPINE_FACTION_SIGNATURE) {
            g_joining_client_version = ClientSoftware::AlpineFaction;
            g_joining_player_info.af_signature = v1->signature;
            g_joining_player_info.version_major = v1->version_major;
            g_joining_player_info.version_minor = v1->version_minor;
            g_joining_player_info.version_patch = 0u;
            g_joining_player_info.version_type = VERSION_TYPE_RELEASE;
            g_joining_player_info.max_rfl_version = 300u;
            g_joining_player_info.flags = AlpineFactionJoinReqPacketExt::Flags::none;
            return true;
        }
    }

    // try to parse as authentic DF tail
    if (plen >= sizeof(DFJoinReq_v1)) {
        const uint8_t* p = payload + plen - sizeof(DFJoinReq_v1);
        const auto* v2 = reinterpret_cast<const DFJoinReq_v1*>(p);
        xlog::debug("matched df join_req tail, sig {}", v2->signature);
        if (v2->signature == DASH_FACTION_SIGNATURE) {
            g_joining_client_version = ClientSoftware::DashFaction;
            g_joining_player_info.af_signature = v2->signature;
            g_joining_player_info.version_major = v2->version_major;
            g_joining_player_info.version_minor = v2->version_minor;
            g_joining_player_info.version_patch = 0u;
            g_joining_player_info.version_type = VERSION_TYPE_RELEASE;
            g_joining_player_info.max_rfl_version = 200u;
            g_joining_player_info.flags = AlpineFactionJoinReqPacketExt::Flags::none;
            return true;
        }
        // Dash v1.9 clients masquerading as Alpine v1.1 clients
        else if (v2->signature == ALPINE_FACTION_SIGNATURE) {
            g_joining_client_version = ClientSoftware::DashFaction;
            g_joining_player_info.af_signature = v2->signature;
            g_joining_player_info.version_major = 1u;
            g_joining_player_info.version_minor = 9u;
            g_joining_player_info.version_patch = 0u;
            g_joining_player_info.version_type = VERSION_TYPE_BETA;
            g_joining_player_info.max_rfl_version = 200u;
            g_joining_player_info.flags = AlpineFactionJoinReqPacketExt::Flags::none;
            return true;
        }
    }

    // Note: Special case for RFSB 5.1.6, checked last to avoid false positives as much as possible
    // Uses conn rate 12345 but otherwise join_req is indistinguishable from RF 1.2
    // Only remaining false positive is a retail/PF client with rate exactly 12345 (possible but extremely unlikely)
    if (g_conn_rate_stashed.has_value() && g_conn_rate_stashed.value() == 12345) { // rfsb 5.1.6
        g_joining_client_version = ClientSoftware::Browser;
        g_joining_player_info.af_signature = 0u;
        g_joining_player_info.version_major = 5u;
        g_joining_player_info.version_minor = 1u;
        g_joining_player_info.version_patch = 6u;
        g_joining_player_info.version_type = VERSION_TYPE_RELEASE;
        g_joining_player_info.max_rfl_version = MAXIMUM_RFL_VERSION;
        g_joining_player_info.flags = AlpineFactionJoinReqPacketExt::Flags::none;
        return true;
    }

    // nothing identifiable in join_req, assume it's a v1.2 retail client
    // could also be PF, but no way implemented yet to detect that
    g_joining_client_version = ClientSoftware::Unknown;
    g_joining_player_info.af_signature = 0u;
    g_joining_player_info.version_major = 1u;
    g_joining_player_info.version_minor = 2u;
    g_joining_player_info.version_patch = 0u;
    g_joining_player_info.version_type = VERSION_TYPE_RELEASE;
    g_joining_player_info.max_rfl_version = 200u;
    g_joining_player_info.flags = AlpineFactionJoinReqPacketExt::Flags::none;

    // could not match a known tail
    return false;
}

// The stock team pick for a joining player runs inside the join flow, before the
// hook below stamps is_bot/is_browser onto the new Player, so it has to classify
// the client from the same parsed join-req globals this hook reads.
JoiningClientKind get_joining_client_kind()
{
    const bool server_requires_bot_secret = g_alpine_server_config.bot_shared_secret != 0u;
    const bool bot_secret_valid =
        g_joining_player_info.bot_shared_secret.has_value()
        && (g_joining_player_info.bot_shared_secret
            == std::optional{g_alpine_server_config.bot_shared_secret});

    // A configured secret, presented and matching, is the only way in.
    if (server_requires_bot_secret && bot_secret_valid) {
        return JoiningClientKind::Bot;
    }

    if (g_joining_client_version == ClientSoftware::Browser) {
        return JoiningClientKind::Browser;
    }
    return JoiningClientKind::Human;
}

FunHook<void(int, rf::NetAddr*)> process_join_req_packet_hook{
    0x0047AC60,
    [](int pPacket, rf::NetAddr* addr) {
        // The engine denies a request from a connected address and keeps that player, so it is no join
        const bool already_joined = rf::multi_find_player_by_addr(*addr) != nullptr;
        process_join_req_packet_hook.call_target(pPacket, addr);

        rf::Player* valid_player = already_joined ? nullptr : rf::multi_find_player_by_addr(*addr);
        if (valid_player) { // player successfully joined
            if (g_joining_client_version == ClientSoftware::AlpineFaction ||
                g_joining_client_version == ClientSoftware::DashFaction ||
                g_joining_client_version == ClientSoftware::Browser) {
                valid_player->version_info = ClientVersionInfoProfile{
                    .software = g_joining_client_version,
                    .major = g_joining_player_info.version_major,
                    .minor = g_joining_player_info.version_minor,
                    .patch = g_joining_player_info.version_patch,
                    .type = g_joining_player_info.version_type,
                    .max_rfl_ver = g_joining_player_info.max_rfl_version,
                    .is_d3d11 = (g_joining_player_info.flags
                        & AlpineFactionJoinReqPacketExt::Flags::client_d3d11)
                        != AlpineFactionJoinReqPacketExt::Flags::none,
                };
                valid_player->delta_obj_update = g_alpine_server_config.delta_obj_update
                    && (g_joining_player_info.flags & AlpineFactionJoinReqPacketExt::Flags::client_delta_obj_update)
                        != AlpineFactionJoinReqPacketExt::Flags::none;

                const bool bot_mode_requested =
                    (g_joining_player_info.flags
                        & AlpineFactionJoinReqPacketExt::Flags::client_bot)
                    != AlpineFactionJoinReqPacketExt::Flags::none;
                const bool has_bot_secret =
                    g_joining_player_info.bot_shared_secret.has_value();
                const bool server_requires_bot_secret =
                    g_alpine_server_config.bot_shared_secret != 0u;

                // Shared with the join-time team pick so the two cannot disagree.
                const bool should_mark_as_bot =
                    get_joining_client_kind() == JoiningClientKind::Bot;

                // Reject bot clients that did not authenticate with a shared secret
                if (bot_mode_requested && !should_mark_as_bot) {
                    if (!server_requires_bot_secret) {
                        rf::console::print(
                            "Rejecting {} ({}): server has no bot shared secret configured",
                            valid_player->name,
                            *addr
                        );
                    } else if (has_bot_secret) {
                        rf::console::print(
                            "Rejecting {} ({}): invalid bot shared secret provided",
                            valid_player->name,
                            *addr
                        );
                    } else {
                        rf::console::print(
                            "Rejecting {} ({}): no bot shared secret provided",
                            valid_player->name,
                            *addr
                        );
                    }
                    rf::multi_kick_player(valid_player);
                    g_joining_player_info = {};
                    g_joining_client_version = ClientSoftware::Unknown;
                    return;
                }

                if (should_mark_as_bot) {
                    valid_player->is_bot = true;
                    valid_player->bot_skill = 100u;
                    valid_player->is_spawn_disabled = false;
                    rf::console::print(
                        "{}'s bot shared secret was valid",
                        valid_player->name
                    );
                } else if (has_bot_secret) {
                    rf::console::print(
                        "{}'s bot shared secret was invalid",
                        valid_player->name
                    );
                }

                valid_player->is_browser = g_joining_client_version
                    == ClientSoftware::Browser;
                valid_player->is_human_player = !valid_player->is_bot
                    && !valid_player->is_browser;
            }

            if (g_dedicated_launched_from_ads) {
                print_player_info(valid_player, true);
            }

            // Last thing in the join: is_bot / is_browser / version_info are only
            // correct now, and the anti-fake-bot path above already returned.
            afstats::on_player_join(valid_player);

            if (valid_player->is_human_player) {
                demo_record_on_human_join();
            }
        }

        // Reset for safety: the parsed tail describes only this join request.
        g_joining_player_info = {};
        g_joining_client_version = ClientSoftware::Unknown;
    },
};

FunHook<int(const rf::NetAddr&, const rf::JoinRequest&)> check_access_for_new_player_hook {
    0x0047AE10,
    [] (const rf::NetAddr& addr, const rf::JoinRequest& join_req) {
        const int reason = check_access_for_new_player_hook.call_target(addr, join_req);

        if (reason != 0) {
            const RF_JoinDenyReason jdr = static_cast<RF_JoinDenyReason>(reason);
            std::string jdr_str = "unknown";

            if (jdr == RF_JoinDenyReason::RF_JDR_INVALID_PASSWORD) {
                jdr_str = std::format("wrong password '{}'", join_req.password);
            }  else if (jdr == RF_JoinDenyReason::RF_JDR_BANNED) {
                jdr_str = "banned";
            } else if (jdr == RF_JoinDenyReason::RF_JDR_SERVER_IS_FULL) {
                jdr_str = "server full";
            } else if (jdr == RF_JoinDenyReason::RF_JDR_THE_SAME_IP) {
                jdr_str = "same socket as another player";
            } else if (jdr == RF_JoinDenyReason::RF_JDR_DATA_DOESNT_MATCH) {
                jdr_str = "failed data validation";
            }

            rf::console::print(
                "Join request from {} was rejected (reason: {})\n",
                addr,
                jdr_str
            );
        }

        return reason;
    },
};

static std::tuple<AlpineRestrictVerdict, std::string, bool> check_join_request_restrict_status(
    const ClientSoftware cv,
    const AlpineFactionJoinReqPacketExt& info
) {
    const ClientVersionInfoProfile version_info{
        cv,
        info.version_major,
        info.version_minor,
        info.version_patch,
        info.version_type,
        info.max_rfl_version
    };

    const auto [verdict, verdict_string, hard_reject] =
        evaluate_alpine_restrict_status(version_info, true);

    if (verdict == AlpineRestrictVerdict::ok
        && !(rf::multi_server_flags & rf::NG_FLAG_LEVEL_LOADED)
        && (version_info.software != ClientSoftware::AlpineFaction
            || version_is_older(version_info.major, version_info.minor, 1, 4))
        && version_info.software != ClientSoftware::Browser) {
        return {
            version_info.software != ClientSoftware::AlpineFaction
                ? AlpineRestrictVerdict::need_alpine
                : AlpineRestrictVerdict::need_update,
            "Alpine Faction >=1.4.0 is required to join a server between levels",
            true
        };
    }

    return {verdict, verdict_string, hard_reject};
}

// Before the access check (call at 0x0047ADA6), so it and its hooks see this joiner's parsed tail.
CodeInjection process_join_req_parse_injection{
    0x0047AD99,
    [](auto& regs) {
        // RFSB 5.1.6 looks like normal RF 1.2 client except rate is 12345
        int conn_rate = regs.edi;
        if (conn_rate == 12345) {
            g_conn_rate_stashed = conn_rate;
        }

        parse_af_join_req_any_tail(g_join_request_stashed.pkt, g_join_request_stashed.len, g_join_request_stashed.rx_len);
        g_join_request_stashed = {};
        g_conn_rate_stashed.reset();
    },
};

CodeInjection process_join_req_injection{
    0x0047ADAB,
    [](auto& regs) {
        const auto [verdict, reason, hard_reject] = check_join_request_restrict_status(g_joining_client_version, g_joining_player_info);

        if (verdict != AlpineRestrictVerdict::ok && hard_reject) {
            const rf::NetAddr& addr = addr_as_ref<rf::NetAddr>(regs.esi);
            rf::console::print(
                "Join request from {} was rejected (reason: {})\n",
                addr,
                reason
            );
            if (!(rf::multi_server_flags & rf::NG_FLAG_LEVEL_LOADED)) {
                regs.eax = RF_JDR_LEVEL_CHANGING;
            } else {
                regs.eax = RF_JDR_UNSUPPORTED_VERSION;
            }
        }
    },
};

CodeInjection process_join_accept_send_game_info_req_injection{
    0x0047AA00,
    [](auto& regs) {
        // Force game_info update in case we were joining using protocol handler (server list not fully refreshed) or
        // using old fav entry with outdated name
        const rf::NetAddr& server_addr = addr_as_ref<rf::NetAddr>(regs.edi);
        xlog::trace("Sending game_info_req to {}", server_addr);
        rf::send_game_info_req_packet(server_addr);
    },
};

CodeInjection process_entity_create_packet_injection{
    0x0047559B,
    [](auto& regs) {
        rf::Player* player = regs.ebx;
        int mp_character = regs.edx;

        player->multi_character_known = true;

        // save my current character if the server forced me to spawn with a different one
        if (player == rf::local_player && player->settings.multi_character != mp_character) {
            g_desired_multiplayer_character = player->settings.multi_character;
            xlog::debug("Server forced spawn as character {}. Caching current character {}.",
                mp_character, g_desired_multiplayer_character.value_or(-1));
        }
    },
};

CodeInjection process_entity_create_packet_injection2{
    0x0047560E,
    [](auto& regs) {
        rf::Player* player = regs.ebx;

        // after spawning, set my character back to the one I want
        if (player == rf::local_player && g_desired_multiplayer_character.has_value()) {
            xlog::debug("Setting character to cached value {}.", g_desired_multiplayer_character.value());
            player->settings.multi_character = g_desired_multiplayer_character.value();
            g_desired_multiplayer_character.reset();
        }
    },
};

std::optional<std::string> determine_local_ip_address()
{
    ULONG forward_table_size = 0;
    if (GetIpForwardTable(nullptr, &forward_table_size, FALSE) != ERROR_INSUFFICIENT_BUFFER) {
        xlog::error("GetIpForwardTable failed");
        return {};
    }

    std::unique_ptr<MIB_IPFORWARDTABLE> forward_table{ reinterpret_cast<PMIB_IPFORWARDTABLE>(operator new(forward_table_size)) };
    if (GetIpForwardTable(forward_table.get(), &forward_table_size, TRUE) != NO_ERROR) {
        xlog::error("GetIpForwardTable failed");
        return {};
    }
    IF_INDEX default_route_if_index = NET_IFINDEX_UNSPECIFIED;
    for (unsigned i = 0; i < forward_table->dwNumEntries; i++) {
        auto& row = forward_table->table[i];
        if (row.dwForwardDest == 0) {
            // Default route to gateway
            xlog::debug("Found default route: IfIndex {}", row.dwForwardIfIndex);
            default_route_if_index = row.dwForwardIfIndex;
            break;
        }
    }
    if (default_route_if_index == NET_IFINDEX_UNSPECIFIED) {
        xlog::info("No default route found - is this computer connected to internet?");
        return {};
    }

    ULONG ip_table_size = 0;
    if (GetIpAddrTable(nullptr, &ip_table_size, FALSE) != ERROR_INSUFFICIENT_BUFFER) {
        xlog::error("GetIpAddrTable failed");
        return {};
    }
    std::unique_ptr<MIB_IPADDRTABLE> ip_table{ reinterpret_cast<PMIB_IPADDRTABLE>(operator new(ip_table_size)) };
    if (GetIpAddrTable(ip_table.get(), &ip_table_size, FALSE) != NO_ERROR) {
        xlog::error("GetIpAddrTable failed");
        return {};
    }
    for (unsigned i = 0; i < ip_table->dwNumEntries; ++i) {
        auto& row = ip_table->table[i];
        auto* addr_bytes = reinterpret_cast<uint8_t*>(&row.dwAddr);
        auto addr_str = std::format("{}.{}.{}.{}", addr_bytes[0], addr_bytes[1], addr_bytes[2], addr_bytes[3]);
        xlog::debug("IpAddrTable: dwIndex {} dwAddr {}", row.dwIndex, addr_str);
        if (row.dwIndex == default_route_if_index) {
            return {addr_str};
        }
    }
    xlog::debug("Interface {} not found", default_route_if_index);
    return {};
}

bool try_to_auto_forward_port(int port)
{
    xlog::Logger log{"UPnP"};
    log.info("Configuring UPnP port forwarding (port {})", port);

    auto local_ip_addr_opt = determine_local_ip_address();
    if (!local_ip_addr_opt) {
        log.warn("Cannot determine local IP address");
        return false;
    }
    log.info("Local IP address: {}", local_ip_addr_opt.value().c_str());

    HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (FAILED(hr)) {
        log.warn("CoInitializeEx failed: hr {:x}", hr);
        return false;
    }

    ComPtr<IUPnPNAT> nat;
    hr = CoCreateInstance(__uuidof(UPnPNAT), nullptr, CLSCTX_ALL, __uuidof(IUPnPNAT), reinterpret_cast<void**>(&nat));
    if (FAILED(hr)) {
        log.warn("CoCreateInstance IUPnPNAT failed: hr {:x}", hr);
        return false;
    }

    ComPtr<IStaticPortMappingCollection> collection;
    int attempt_num = 0;
    while (true) {
        hr = nat->get_StaticPortMappingCollection(&collection);
        if (FAILED(hr)) {
            log.warn("IUPnPNAT::get_StaticPortMappingCollection failed: hr {:x}", hr);
            return false;
        }
        if (collection) {
            break;
        }

        // get_StaticPortMappingCollection sometimes sets collection to nullptr and returns success
        // It may return a proper collecion pointer after few seconds. See UltraVNC code:
        // https://github.com/veyon/ultravnc/blob/master/uvnc_settings2/uvnc_settings/upnp.cpp
        log.info("IUPnPNAT::get_StaticPortMappingCollection returned hr {:x}, collection {}", hr, static_cast<void*>(&*collection));
        ++attempt_num;
        if (attempt_num == 10) {
            return false;
        }
        Sleep(1000);
    }
    log.info("Got NAT port mapping table after {} tries", attempt_num);

    wchar_t ip_addr_wide_str[256];
    mbstowcs(ip_addr_wide_str, local_ip_addr_opt.value().c_str(), std::size(ip_addr_wide_str));
    auto* proto = SysAllocString(L"UDP");
    auto* desc = SysAllocString(L"Red Faction");
    auto* internal_client = SysAllocString(ip_addr_wide_str);
    ComPtr<IStaticPortMapping> mapping;
    hr = collection->Add(port, proto, port, internal_client, TRUE, desc, &mapping);
    SysFreeString(proto);
    SysFreeString(desc);
    SysFreeString(internal_client);
    if (FAILED(hr)) {
        log.warn("IStaticPortMappingCollection::Add failed: hr {:x}", hr);
        return false;
    }
    log.info("Successfully added UPnP port forwarding (port {})", port);
    return true;
}

// 0 when the game's socket is closed or not bound yet
static unsigned short net_socket_bound_port()
{
    sockaddr_in local{};
    int local_len = sizeof(local);
    if (getsockname(static_cast<SOCKET>(rf::net_udp_socket), reinterpret_cast<sockaddr*>(&local), &local_len) != 0) {
        return 0;
    }
    return ntohs(local.sin_port);
}

FunHook<void(int, rf::NetAddr*)> multi_start_hook{
    0x0046D5B0,
    [](int is_client, rf::NetAddr *serv_addr) {
        menu_scene_stop();
        // A server belongs on the configured port, or 7755 when none was given. A socket elsewhere, not moved yet or
        // fallen back to a free port when that one was taken, is recreated on it.
        const unsigned short server_port = rf::net_configured_port ? rf::net_configured_port : 7755;
        if (!is_client && net_socket_bound_port() != server_port) {
            xlog::info("Recreating socket using UDP port {}", server_port);
            shutdown(rf::net_udp_socket, 1);
            closesocket(rf::net_udp_socket);
            rf::net_init_socket(server_port);
        }
        multi_start_hook.call_target(is_client, serv_addr);
    },
};

static std::array<
    std::deque<std::vector<uint8_t>>,
    rf::NET_MAX_REL_SOCKETS
> g_send_queues_rel{};

// Deferred reliable sends keep RESERVE_SEND_SLOTS free and spend at most QUEUE_FACTOR of
// the free slots above that per frame.
static constexpr int RESERVE_SEND_SLOTS = 32;
static constexpr float QUEUE_FACTOR = .3f;

static int net_rel_free_send_slots(const int socket_id)
{
    int empty_send_slots = 0;
    for (const void* const sbuffers : rf::net_rel_sockets[socket_id].sbuffers) {
        if (!sbuffers) {
            ++empty_send_slots;
        }
    }
    return empty_send_slots;
}

void send_queues_rel_clear_packets(const int socket_id) {
    if (socket_id >= 0 && socket_id < std::size(g_send_queues_rel)) {
        g_send_queues_rel[socket_id].clear();
    }
}

void send_queues_rel_add_packet(
    const int socket_id,
    const uint8_t* const data,
    const size_t len
) {
    // The demo recorder's slot is fabricated - the drain path would net_rel_send for
    // real (retransmitting forever to the phantom address) and bypass the demo capture
    // taps. Vote-options/remote-config streams have no value in a demo anyway.
    if (socket_id >= 0 && socket_id == demo_record_reliable_socket()) {
        return;
    }
    if (socket_id >= 0 && socket_id < std::size(g_send_queues_rel)) {
        g_send_queues_rel[socket_id].emplace_back(data, data + len);
    }
}

FunHook<int(int*, bool)> psnet_rel_close_socket_hook{
    0x0052A750,
    [] (int* const socket_id, const bool send_dis_conn_packet) {
        if (socket_id) {
            send_queues_rel_clear_packets(*socket_id);
        }
        return psnet_rel_close_socket_hook.call_target(socket_id, send_dis_conn_packet);
    },
};

// Newest interp tick already sent per (recipient player, entity handle)
static std::unordered_map<uint64_t, uint16_t> g_sent_obj_update_ticks;

namespace
{
    struct TimedSend
    {
        std::mutex mutex;
        HANDLE handed_over = nullptr; // auto-reset event, signalled with each new pending packet
        std::array<uint8_t, rf::max_packet_size> buf{};
        int len = 0;
        rf::NetAddr addr{};
        int64_t send_at_qpc = 0;
        bool pending = false;
        unsigned cancel_epoch = 0; // bumped by timed_send_cancel so a packet the worker already holds is dropped
    };
    TimedSend* g_timed_send = nullptr; // leaked on purpose: the worker outlives static destruction

    int64_t qpc_now()
    {
        LARGE_INTEGER v;
        QueryPerformanceCounter(&v);
        return v.QuadPart;
    }

    // Returns early when a newer packet is handed over, so a forced fire-state send never queues behind the
    // held one. timer is null under Wine, where kernel-object waits cost wineserver round trips.
    void timed_send_wait(TimedSend* s, const WaitableTimer* timer, int64_t deadline_qpc)
    {
        const int64_t per_ms = g_qpc_frequency.QuadPart / 1000;
        if (!timer) {
            while (qpc_now() < deadline_qpc) {
                Sleep(1);
                std::lock_guard lock{s->mutex};
                if (s->pending) {
                    return;
                }
            }
            return;
        }
        for (int64_t left = deadline_qpc - qpc_now(); left > 0; left = deadline_qpc - qpc_now()) {
            LARGE_INTEGER due{.QuadPart = -left * 10'000 / per_ms}; // relative, 100 ns units
            DWORD result;
            if (timer->handle && SetWaitableTimer(timer->handle, &due, 0, nullptr, nullptr, FALSE)) {
                const HANDLE handles[] = {s->handed_over, timer->handle};
                result = WaitForMultipleObjects(2, handles, FALSE, INFINITE);
            }
            else {
                // Never 0, so a sub-ms remainder still blocks instead of spinning
                result = WaitForSingleObject(s->handed_over, static_cast<DWORD>(std::max<int64_t>(1, left / per_ms)));
            }
            if (result == WAIT_OBJECT_0) {
                std::lock_guard lock{s->mutex};
                if (s->pending) {
                    return; // else stale: signalled for the packet being held
                }
            }
        }
    }

    void timed_send_worker(TimedSend* s)
    {
        // At normal priority the wakes run late while the game thread is busy; the thread nearly always sleeps
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
        const bool on_wine = get_wine_version().has_value();
        const WaitableTimer timer;
        const WaitableTimer* wait_timer = on_wine ? nullptr : &timer;
        if (!wait_timer || !timer.handle) {
            timeBeginPeriod(1); // the sleep and event-timeout paths need 1 ms granularity
        }
        for (;;) {
            WaitForSingleObject(s->handed_over, INFINITE);
            for (;;) {
                std::array<uint8_t, rf::max_packet_size> buf;
                int len;
                rf::NetAddr addr;
                int64_t send_at;
                unsigned epoch;
                {
                    std::lock_guard lock{s->mutex};
                    if (!s->pending) {
                        break;
                    }
                    buf = s->buf;
                    len = s->len;
                    addr = s->addr;
                    send_at = s->send_at_qpc;
                    epoch = s->cancel_epoch;
                    s->pending = false;
                }
                timed_send_wait(s, wait_timer, send_at);
                {
                    std::lock_guard lock{s->mutex};
                    if (s->cancel_epoch != epoch) {
                        continue;
                    }
                }
                // Races the game thread on the psnet send stats; benign, it only miscounts the netmeter KB/s
                rf::net_send(addr, buf.data(), len);
            }
        }
    }

    void timed_send_cancel()
    {
        if (TimedSend* s = g_timed_send) {
            std::lock_guard lock{s->mutex};
            s->pending = false;
            ++s->cancel_epoch;
        }
    }

    bool timed_send_start()
    {
        if (g_timed_send) {
            return true;
        }
        static bool failed = false;
        if (failed) {
            return false;
        }
        TimedSend* s = nullptr;
        try {
            s = new TimedSend;
            s->handed_over = CreateEventA(nullptr, FALSE, FALSE, nullptr);
            if (!s->handed_over) {
                xlog::error("[ObjUpdateSend] Failed to create the send event ({})", GetLastError());
                delete s;
                failed = true;
                return false;
            }
            std::thread{timed_send_worker, s}.detach();
            g_timed_send = s;
            return true;
        }
        catch (const std::exception& e) {
            xlog::error("[ObjUpdateSend] Failed to start the send thread: {}", e.what());
            if (s) {
                if (s->handed_over) {
                    CloseHandle(s->handed_over);
                }
                delete s;
            }
            failed = true;
            return false;
        }
    }
}

// A disconnect asked for, run from the networking frame after its packet loop (multi_io_do_frame_hook), where the
// engine's own connection loss stops the session (0x0046E980). A bot control packet asks in the middle of the packet
// loop, and a typed command after the state's frame, whose flip may still draw outlines from the character data
// multi_stop releases.
static bool g_disconnect_pending = false;

FunHook<void()> multi_stop_hook{
    0x0046E2C0,
    [] {
        // However the session ends, a disconnect asked for in it must not end the next one.
        g_disconnect_pending = false;
        // Clear a stale demo-browser jump latch (M9) on any non-demo stop so it can't
        // stay stuck (while set, rf_state_is_closed_hook forces every state closed). A
        // demo teardown keeps it armed: demo_playback_active() is still true here, the
        // playback context is only reset by demo_playback_on_multi_stop below.
        if (!demo_playback_active()) {
            set_jump_to_demo_browser(false);
        }
        demo_record_on_multi_stop();   // finalize the demo segment + remove the virtual player
        demo_playback_on_multi_stop(); // engine-initiated stop during playback resets the session
        g_af_server_info.reset(); // Clear server info when leaving
        g_local_rcon_commands.clear();
        g_local_player_roles.clear();
        mutators_set_no_clip_weapon(-1); // restore any server weapon-table overrides
        vote_client_reset(); // drop the cached vote options and active vote state
        vote_panel_reset(); // drop the vote form, which describes the server being left
        clear_pending_rotation_preserve(); // server side: no rotation carry survives a session
        af_reset_session_overrides_snapshot();
        g_local_player_spectators.clear();
        g_remote_server_cfg_popup.reset();
        set_local_pre_match_active(false); // clear pre-match state when leaving
        multi_hud_reset_gametype_help(); // show gametype help when joining a server
        reset_local_pending_game_type(); // clear pending game type when leaving
        salvage_on_multi_shutdown(); // put the flag_red item class back to items.tbl
        scavenger_on_multi_shutdown(); // forget the zone and its light handle
        bagman_on_multi_shutdown();  // put the amp aura bitmap back to its stock value
        vehicle_on_multi_shutdown(); // drop the per-level vehicle/turret records
        vehicle_physics_on_multi_shutdown(); // tear down the Bullet world with the session
        gungame_on_multi_shutdown(); // after the vehicle revert: weapons.tbl overrides restore LIFO
        mutators_on_multi_shutdown(); // put the level's own gravity back
        weather_clear_regions(); // weather regions belong to the level being left
        ambience_region_clear_state();
        minimap_level_reset();
        projector_clear_all(); // Display_Projection feeds and their render targets are level-scoped
        riot_shield_on_multi_level_init(); // drop any pending riot shield break suppressions
        entity_rate_limit_clear(); // drop per-entity rate limit and jump state
        afstats::on_shutdown(); // best-effort final flush of the stats event stream
        fflink::afstats_client_reset(); // a stats session key is only ever valid for the join it was minted for
        g_sent_obj_update_ticks.clear(); // per-recipient keyframe-dedup state of the session being left
        obj_update_delta::client_reset();
        timed_send_cancel(); // an obj_update still held for its deadline must not reach the old server
        server_bots_on_multi_stop();
        if (rf::local_player) {
            PlayerAdditionalData* const player_add_data =
                static_cast<PlayerAdditionalData*>(rf::local_player);
            *player_add_data = PlayerAdditionalData{};
        }

        multi_stop_hook.call_target();
        listen_server_on_multi_stop();

        // Re-evaluate footstep state after leaving multiplayer
        evaluate_footsteps();

        // Auto-quit for bots when disconnected from server
        if (client_bot_launch_enabled() && g_alpine_game_config.bot_quit_when_disconnected) {
            xlog::info("Bot disconnected from server - auto-quitting (BotQuitWhenDisconnected=1)");
            rf::gameseq_set_state(rf::GS_QUIT_GAME, false);
        }
    },
};

static void multi_disconnect_now()
{
    g_disconnect_pending = false;
    if (!rf::is_multi) {
        return;
    }
    xlog::info("Disconnecting from server");
    rf::multi_stop();
    // multi_stop_hook may have already set GS_QUIT_GAME for bot auto-quit.
    // Unless a bot is auto-quitting, leave for the menus, forced as at 0x0046E980: GS_END_GAME's game_shutdown closes
    // the level.
    if (!client_bot_launch_enabled() || !g_alpine_game_config.bot_quit_when_disconnected) {
        rf::gameseq_set_state(rf::GS_END_GAME, true);
    }
}

void multi_disconnect_from_server()
{
    if (!rf::is_multi) {
        rf::console::print("Not connected to a server");
        return;
    }
    // It has no menus to leave for, and the rest of the networking frame would take the client's path, which reads
    // the local player a dedicated server lacks.
    if (rf::is_dedicated_server) {
        rf::console::print("A dedicated server cannot disconnect; use quit to stop it");
        return;
    }
    g_disconnect_pending = true;
}

ConsoleCommand2 disconnect_cmd{
    "disconnect",
    [] {
        multi_disconnect_from_server();
    },
    "Disconnect from the current server",
};

const std::optional<AlpineFactionServerInfo>& get_af_server_info()
{
    return g_af_server_info;
}

std::optional<AlpineFactionServerInfo>& get_af_server_info_mutable()
{
    return g_af_server_info;
}

std::vector<std::byte> build_chat_line_packet(const uint8_t player_id, const bool is_team_msg, const std::string_view msg)
{
    const size_t len = std::min(msg.size(), 255uz);
    RF_ChatLinePacket packet;
    packet.header.type = RF_GPT_CHAT_LINE;
    packet.header.size = static_cast<uint16_t>(sizeof(packet) - sizeof(packet.header) + len + 1);
    packet.player_id = player_id;
    packet.is_team_msg = is_team_msg;
    std::vector<std::byte> buf(sizeof(packet) + len + 1);
    std::memcpy(buf.data(), &packet, sizeof(packet));
    std::memcpy(buf.data() + sizeof(packet), msg.data(), len);
    buf.back() = std::byte{0};
    return buf;
}

void send_chat_line_packet(const std::string_view msg, rf::Player* target, rf::Player* sender, bool is_team_msg)
{
    if (!rf::is_server && sender == nullptr) {
        sender = rf::local_player;
    }
    const auto packet = build_chat_line_packet(sender ? sender->net_data->player_id : 0xFF, is_team_msg, msg);
    if (target == nullptr && rf::is_server) {
        rf::multi_io_send_reliable_to_all(packet.data(), static_cast<int>(packet.size()), false);
        rf::console::print("Server: {}", msg);
    }
    else {
        rf::multi_io_send_reliable(target, packet.data(), static_cast<int>(packet.size()), false);
    }
}

// Deadline-based rescheduling: the next deadline is one interval after the previous one, not after
// the send, so the average rate is exact at any frame rate above it. The due check below can
// fire up to one frame early (negative overshoot), and a late frame within the interval keeps
// the anchor too. Only a frame longer than the interval re-anchors to now.
CodeInjection client_update_rate_injection{
    0x0047E5D8,
    [] (auto& regs) {
        const int interval = client_obj_update_send_interval_ms();
        int overshoot = rf::send_obj_update_packet_timestamp.time_since();
        int& send_obj_update_interval = addr_as_ref<int>(regs.esp);
        send_obj_update_interval =
            (overshoot > -interval && overshoot < interval) ? interval - overshoot : interval;
    },
};

// Build on the last frame before the deadline and let the worker send at the deadline itself, so the
// wire cadence does not depend on where frame boundaries fall
CallHook<bool __fastcall(rf::TimestampRealtime*, int)> client_obj_update_due_hook{
    0x0047E5CD,
    [](rf::TimestampRealtime* ts, int edx) FASTCALL_LAMBDA {
        if (client_obj_update_due_hook.call_target(ts, edx)) {
            return true;
        }
        const int interval = client_obj_update_send_interval_ms();
        const int lead = std::clamp(static_cast<int>(std::ceil(rf::frametime * 1000.0f)), 1, interval - 1);
        return ts->time_until() <= lead; // huge for an invalid timestamp, so still false then
    },
};

// The multi_io_send call in send_obj_update_packet (client -> server), reached only on calls that
// actually send. Stock appends to the per-frame unreliable buffer, flushed at the end of the frame;
// this hands the record to the worker for the deadline instead. The delta-stream ack rides in the
// same datagram.
CallHook<void(rf::Player*, const void*, int)> client_obj_update_send_hook{
    0x0047E621,
    [](rf::Player* pp, const void* packet, int len) {
        const int64_t now_us = timer::get_i64(1000000);
        af_obj_update_ack_packet ack;
        const bool has_ack = af_build_obj_update_ack_packet(ack);
        const rf::NetAddr addr = rf::multi_server_addr;
        if (rf::is_server || addr.port == 0 || len <= 0 || len > static_cast<int>(rf::max_packet_size)
            || !timed_send_start()) {
            client_obj_update_send_hook.call_target(pp, packet, len);
            if (has_ack) {
                af_send_packet(pp, &ack, sizeof(ack), false); // same coalesced buffer
            }
            netmeter_record_out(static_cast<int>(now_us / 1000));
            return;
        }
        // An early build (client_update_rate_injection then re-armed more than one interval out) waits for its
        // slot; anything else goes out now and re-anchors, so the schedule never runs ahead of the engine
        static int64_t next_send_us = 0;
        const int interval_ms = client_obj_update_send_interval_ms();
        const int64_t interval_us = 1000 * static_cast<int64_t>(interval_ms);
        const bool early_build = rf::send_obj_update_packet_timestamp.time_until() > interval_ms;
        int64_t target_us = now_us;
        if (early_build && next_send_us > now_us && next_send_us <= now_us + interval_us) {
            target_us = next_send_us;
        }
        next_send_us = target_us + interval_us;
        netmeter_record_out(static_cast<int>(target_us / 1000));

        TimedSend* s = g_timed_send;
        const bool ack_fits = has_ack && static_cast<size_t>(len) + sizeof(ack) <= s->buf.size();
        if (has_ack && !ack_fits) {
            af_send_packet(pp, &ack, sizeof(ack), false);
        }
        {
            // The worker has not picked up the previous hand-over yet: send it now, ahead of this one,
            // rather than drop it
            std::array<uint8_t, rf::max_packet_size> unsent;
            int unsent_len = 0;
            rf::NetAddr unsent_addr;
            {
                std::lock_guard lock{s->mutex};
                if (s->pending) {
                    unsent = s->buf;
                    unsent_len = s->len;
                    unsent_addr = s->addr;
                    s->pending = false;
                }
            }
            if (unsent_len > 0) {
                rf::net_send(unsent_addr, unsent.data(), unsent_len);
            }
        }
        {
            std::lock_guard lock{s->mutex};
            std::memcpy(s->buf.data(), packet, static_cast<size_t>(len));
            s->len = len;
            if (ack_fits) {
                std::memcpy(s->buf.data() + len, &ack, sizeof(ack));
                s->len += static_cast<int>(sizeof(ack));
            }
            s->addr = addr;
            s->send_at_qpc = qpc_now() + (target_us - now_us) * (g_qpc_frequency.QuadPart / 1000) / 1000;
            s->pending = true;
        }
        SetEvent(s->handed_over);
    },
};

// Continuous-fire state travels as level-sampled OUF_FIRE flags in obj_update, which is sent at the
// top of the frame before input runs — a fire press would otherwise wait up to one tick duration plus a frame.
// Force a same-frame send on the on/off transition.
// Note: elapsed() returns false for an invalid timestamp, so set(0), never invalidate().
static void multi_force_fire_state_send()
{
    if (rf::is_multi && !rf::is_server && !demo_playback_active()) {
        // Rate-cap forced sends; a suppressed transition rides the next scheduled send
        static int64_t last_forced_send_ms = 0;
        const int64_t now_ms = timer::get_i64(1000);
        if (now_ms - last_forced_send_ms < client_obj_update_send_interval_ms()) {
            return;
        }
        last_forced_send_ms = now_ms;
        rf::send_obj_update_packet_timestamp.set(0);
        rf::send_obj_update_packet(); // re-arms the timestamp to the normal interval internally
    }
}

static bool is_local_entity(int entity_handle)
{
    return rf::local_player_entity && rf::local_player_entity->handle == entity_handle;
}

FunHook<void __cdecl(int, int, bool)> entity_turn_weapon_on_hook{
    0x0041A870,
    [](int entity_handle, int weapon_type, bool alt_fire) {
        // called every frame while the trigger is held; only the off->on edge matters
        bool was_on = rf::entity_weapon_is_on(entity_handle, weapon_type);
        entity_turn_weapon_on_hook.call_target(entity_handle, weapon_type, alt_fire);
        if (!was_on && rf::entity_weapon_is_on(entity_handle, weapon_type)) {
            if (is_local_entity(entity_handle) && rf::weapon_is_on_off_weapon(weapon_type, alt_fire)) {
                multi_force_fire_state_send();
            }
            vehicle_server_announce_weapon_edge(entity_handle, weapon_type, true, alt_fire);
        }
    },
};

FunHook<void __cdecl(int, int)> entity_turn_weapon_off_hook{
    0x0041AE70,
    [](int entity_handle, int weapon_type) {
        bool was_on = rf::entity_weapon_is_on(entity_handle, weapon_type);
        entity_turn_weapon_off_hook.call_target(entity_handle, weapon_type);
        if (was_on && !rf::entity_weapon_is_on(entity_handle, weapon_type)) {
            if (is_local_entity(entity_handle)) {
                multi_force_fire_state_send();
            }
            vehicle_server_announce_weapon_edge(entity_handle, weapon_type, false, false);
        }
    },
};

// Every client gets the sv_bandwidth tier instead of a rate scaled by its `rate` budget, so the interval
// is always a whole number of ms; legacy clients just receive more than they were built for
FunHook<void(rf::Player*)> update_player_rate_hook{
    0x0047E7D0,
    [](rf::Player* pp) {
        if (!pp || !pp->net_data)
            return;
        pp->net_data->obj_update_interval = static_cast<int>(1000 / g_alpine_game_config.server_netfps);
    },
};

CodeInjection server_obj_update_schedule_injection{
    0x0047E6AA,
    [] (auto& regs) {
        rf::PlayerNetData* pnd = regs.eax;
        int overshoot = pnd->obj_update_timestamp.time_since();
        int interval = regs.ecx;
        // See client_update_rate_injection
        regs.ecx = (overshoot >= 0 && overshoot < interval) ? interval - overshoot : interval;
    },
};

// A remote entity's obj_update record carries a (pos, tick) movement keyframe echoed from the
// source client (get_entity_data 0x0047D9A0) plus its health/armor, weapon, and fire state. When
// the server's send rate exceeds a client's the server re-sends the same keyframe; receivers append
// the duplicates, which halves ObjInterp's average arrival interval and with it the playout delay
// derived from it, causing jitter. Skip the whole record when its keyframe tick
// is unchanged for this recipient; this defers the non-authoritative health/armor/weapon/fire
// fields by at most one client send interval. The recipient's own record carries no keyframe
// (health/armor/weapon only), so it is exempt and stays at full rate.
FunHook<int(rf::Player*, rf::Entity*, void*)> pack_obj_update_data_hook{
    0x0047DB20,
    [] (rf::Player* pp, rf::Entity* ep, void* data) {
        // multi_io_send drops everything for a player without a reliable socket (a server bot).
        if (rf::is_server && pp->net_data && pp->net_data->reliable_socket == static_cast<rf::uint>(-1)) {
            return 0;
        }
        rf::ObjInterp* exposed = nullptr; // ring whose num is lowered to expose an older keyframe
        uint32_t exposed_num = 0;
        if (rf::is_server && ep != rf::local_player_entity && pp->entity_handle != ep->handle
            && ep->obj_interp && ep->obj_interp->num_frames() > 0) {
            const uint16_t tick = ep->obj_interp->newest_frame_time();
            if (g_sent_obj_update_ticks.size() > 8192) {
                // ponytail: cap growth from entity handle churn; a clear only costs one
                // duplicate keyframe per (player, entity) pair
                g_sent_obj_update_ticks.clear();
            }
            const uint64_t key = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(pp)) << 32
                | static_cast<uint32_t>(ep->handle);
            auto [it, inserted] = g_sent_obj_update_ticks.try_emplace(key, tick);
            // Unsynchronized equal-rate clocks give one window two keyframes and the next none: send the older
            // one now, a backlog of at most one. Skipped where it only adds delay (a source sending faster than this
            // server, server-sampled rings).
            rf::ObjInterp& interp = *ep->obj_interp;
            const int n = interp.num_frames();
            int idx = n - 1;
            if (!inserted) {
                if (n >= 2 && wrapped_diff16(interp.time_array[n - 2], it->second) > 0
                    && static_cast<int>(g_alpine_game_config.server_netfps) >= source_client_net_fps(ep)
                    && !vehicle_server_samples_rows(ep) && !server_bot_from_entity(ep)) {
                    idx = n - 2;
                }
                if (it->second == interp.time_array[idx]) {
                    return 0; // no new keyframe since the last send to this player
                }
                it->second = interp.time_array[idx];
            }
            if (idx != n - 1) {
                // get_entity_data packs slot num-1; expose the older slot for this call only
                exposed = &interp;
                exposed_num = interp.num;
                interp.num = static_cast<uint32_t>(idx + 1);
            }
        }
        const int len = pack_obj_update_data_hook.call_target(pp, ep, data);
        if (exposed) {
            exposed->num = exposed_num;
        }
        if (rf::is_server && pp->delta_obj_update && len > 0) {
            // Rewrite the stock record in place as a delta against the newest snapshot this client acked
            return obj_update_delta::server_pack(pp, ep, static_cast<uint8_t*>(data), len);
        }
        return len;
    },
};

// send_players_obj_update_packets builds a stock 0x26 packet per recipient; for delta recipients the
// records inside are already delta-encoded, so re-frame the packet as af_obj_update_delta with a seq.
// The mid-loop flush (buffer full) runs before the just-packed record is copied in; the final send after
// the loop includes it.
CallHook<void(rf::Player*, const void*, int)> obj_update_flush_send_hook{
    0x0047E73E,
    [](rf::Player* pp, const void* packet, int len) {
        if (pp->delta_obj_update)
            obj_update_delta::server_send(pp, static_cast<const uint8_t*>(packet), len, false);
        else
            obj_update_flush_send_hook.call_target(pp, packet, len);
    },
};

CallHook<void(rf::Player*, const void*, int)> obj_update_final_send_hook{
    0x0047E7A1,
    [](rf::Player* pp, const void* packet, int len) {
        if (pp->delta_obj_update)
            obj_update_delta::server_send(pp, static_cast<const uint8_t*>(packet), len, true);
        else
            obj_update_final_send_hook.call_target(pp, packet, len);
    },
};

void server_apply_net_rate()
{
    apply_maximum_fps(); // dedicated fps follows the tier
    // Connected clients follow the new tier now rather than at the next 3.5 s stock refresh
    if (rf::is_server) {
        for (rf::Player& player : SinglyLinkedList{rf::player_list}) {
            rf::update_player_rate(&player);
        }
    }
}

void server_set_net_rate(unsigned netfps)
{
    // Snapped here: anything but an exact tier is medium
    const auto& tier = AlpineGameSettings::net_rate_tier(netfps);
    setting_console_set("server_bandwidth", std::to_string(&tier - AlpineGameSettings::net_rate_tiers));
    // Listen host: the tier lives in alpine_settings.ini (ServerBandwidth). A dedicated server's comes from
    // the `bandwidth` key in its config; a runtime change there lasts until the next load of that config.
    alpine_core_config_save();
    rf::console::print("Server bandwidth: {} ({} netfps, {} fps)",
                       g_alpine_game_config.server_net_rate_tier().name,
                       g_alpine_game_config.server_netfps,
                       g_alpine_game_config.server_net_rate_tier().server_fps);
}

ConsoleCommand2 sv_bandwidth_cmd{
    "sv_bandwidth",
    [] (std::optional<std::string> tier) {
        const auto& tiers = AlpineGameSettings::net_rate_tiers;
        const AlpineGameSettings::NetRateTier* next = nullptr;
        if (tier) {
            const auto it = std::find_if(std::begin(tiers), std::end(tiers),
                                         [&](const auto& t) { return string_iequals(*tier, t.name); });
            if (it == std::end(tiers)) {
                rf::console::print("Usage: sv_bandwidth [low|medium|high]");
                return;
            }
            next = it;
        }
        else {
            const auto* it = &g_alpine_game_config.server_net_rate_tier();
            next = it + 1 == std::end(tiers) ? std::begin(tiers) : it + 1;
        }
        server_set_net_rate(next->netfps);
    },
    "Cycle or set the server bandwidth tier: low (20 net updates/s at 40 fps), medium (40 at 80 fps, "
    "matching 1.4) or high (100 at 200 fps).",
    "sv_bandwidth [low|medium|high]",
};

void apply_client_rate()
{
    rf::client_rate = static_cast<int>(g_alpine_game_config.client_rate);
    if (rf::local_player && rf::local_player->net_data) {
        rf::local_player->net_data->max_update_rate = rf::client_rate;
        if (rf::is_multi && !rf::is_server) {
            rf::send_rate_packet(rf::local_player->net_data->player_id, rf::client_rate);
        }
    }
}

// multi_init's registry read of UpdateRate; the ini holds it now
FunHook<void()> multi_load_client_rate_hook{
    0x004806B0,
    []() {
        apply_client_rate();
    },
};

// Stock refuses the multiplayer menu and dedicated server start until UpdateRate is in the registry
FunHook<int()> multi_rate_configured_hook{
    0x0046F090,
    []() {
        return 1;
    },
};

// The `rate` command's registry write of UpdateRate
CallHook<void(const char*, const char*, int)> rate_cmd_save_hook{
    0x0048062A,
    [](const char*, const char*, int rate) {
        g_alpine_game_config.client_rate = static_cast<unsigned>(std::clamp(rate, 1000, 1000000));
    },
};

// The rate packet carries 16 bits, so stock `rate t1` and `rate lan` (200000) arrived as 3392
FunHook<void(int, int)> send_rate_packet_hook{
    0x00480700,
    [](int player_id, int rate) {
        send_rate_packet_hook.call_target(player_id, std::min(rate, 0xFFFF));
    },
};

// Stock `rate` sets the bytes/s budget a server scales its obj_update frequency by. 1.5 servers send the
// sv_bandwidth tier to every client instead (update_player_rate_hook).
FunHook<void()> dcf_rate_hook{
    0x004803E0,
    []() {
        dcf_rate_hook.call_target();
        if (rf::console::run || rf::console::help) {
            rf::console::print("Note: rate applies only on servers older than Alpine Faction 1.5");
        }
    },
};

// set_next_pos_orient stamps each sample's arrival (last_update_time) and logs the gap into
// arrive_time_diff on the demo interp clock, which follows the timescale and holds while paused
CallHook<int(int)> obj_interp_arrival_timer_get_hook{
    {0x0048339C, 0x004833B5},
    [](int) {
        return static_cast<int>(demo_playback_interp_clock_ms());
    },
};

CodeInjection send_state_info_injection{
    0x0048186F,
    [](auto& regs) {
        rf::Player* player = regs.edi;
        trigger_send_state_info(player);
        sprays_force_state_sync_to(player);
        powerups_send_state_to(player);
        zipline_send_state_to(player);
        af_send_rope_states_to(player, false);
    },
};

CodeInjection process_state_info_req_between_levels_patch{
    0x00481C03,
    [] (auto& regs) {
        rf::Player* const player = regs.ebx;
        rf::send_state_info(player);

        // Set `NETPLAYER_STATE_WAITING` like `mp_change_level`.
        player->net_data->state = rf::NETPLAYER_STATE_WAITING;

        const RF_GamePacketHeader enter_limbo_packet =
            {.type = RF_GPT_ENTER_LIMBO, .size = 0};
        rf::multi_io_send_reliable(
            player,
            &enter_limbo_packet,
            enter_limbo_packet.size + sizeof(RF_GamePacketHeader),
            false
        );

        regs.eip = 0x00481C4B;
    },
    false
};

FunHook<void(rf::Player*)> send_players_packet_hook{
    0x00481C70,
    [](rf::Player *player) {
        {
            // Hide the demo recorder from the packed roster - a real client would
            // otherwise create a phantom "[demo]" player from this packet
            DemoRosterHideGuard roster_guard{player};
            send_players_packet_hook.call_target(player);
        }
        if (rf::is_server) {
            server_reliable_socket_ready(player);
        }
    },
};

FunHook<void(rf::Entity*, int, int, int)> send_reload_packet_hook{
    0x00485B50, [](rf::Entity* ep, int weapon_type, int ammo, int clip_ammo) {
        //xlog::warn("Sending a reload packet for {} with weapon {}, ammo: {}, clip_ammo: {}", ep->name, weapon_type, ammo, clip_ammo);

        send_reload_packet_hook.call_target(ep, weapon_type, ammo, clip_ammo);
    }
};

// Never replicate an item already flagged dead: no kill packet ever follows, so a
// client that got the create would keep the item forever. Every live caller sends
// freshly created items - only the demo recorder's level-init snapshot can hit this,
// where gametype init has removed level items (Salvage/Bagman) that the deferred
// delete has not reaped yet.
FunHook<void(rf::Item*, rf::Player*, int16_t)> send_item_create_packet_hook{
    0x00479A20,
    [](rf::Item* item, rf::Player* recipient, int16_t level_item_index) {
        if (item && (item->obj_flags & rf::OF_DELAYED_DELETE)) {
            return;
        }
        send_item_create_packet_hook.call_target(item, recipient, level_item_index);
    },
};

// The broadcast skips the in-game check item_apply and obj_kill use, so a loading player got the
// create, then again from its join snapshot (send_state_info, which first sets state 2), and kept
// both. Send it only to players in game.
CallHook<void(const void*, int, bool)> send_item_create_packet_broadcast_hook{
    0x00479F0E,
    [](const void* data, int len, [[maybe_unused]] bool require_in_game) {
        send_item_create_packet_broadcast_hook.call_target(data, len, true);
    },
};

static_assert(sizeof(RF_ItemCreatePacketRest) == 68);
static_assert(offsetof(RF_ItemCreatePacketRest, item_handle) == 13);

// Older servers and demos still deliver those duplicate creates. Replace the existing copy of
// the same server object instead of keeping both.
FunHook<MultiIoPacketHandler> process_item_create_packet_hook{
    0x00479F70,
    [](char* data, const rf::NetAddr& addr) {
        size_t remaining;
        const bool have_remaining = multi_io_subpacket_remaining(data, remaining);
        const size_t name_len = have_remaining ? strnlen(data, remaining) : std::strlen(data);
        const size_t name_size = name_len + 1;
        rf::Object* old_obj = nullptr;
        int32_t server_handle = -1;
        if (!have_remaining || name_size + sizeof(RF_ItemCreatePacketRest) <= remaining) {
            RF_ItemCreatePacketRest rest;
            std::memcpy(&rest, data + name_size, sizeof(rest));
            server_handle = static_cast<int32_t>(rest.item_handle);
            old_obj = rf::obj_from_remote_handle(server_handle);
            // The remote handle table is indexed by slot only
            if (old_obj && (old_obj->type != rf::OT_ITEM || old_obj->server_handle != server_handle)) {
                old_obj = nullptr;
            }
        }
        process_item_create_packet_hook.call_target(data, addr);
        if (old_obj) {
            rf::Object* new_obj = rf::obj_from_remote_handle(server_handle);
            if (new_obj && new_obj != old_obj) {
                rf::obj_flag_dead(old_obj);
            }
        }
    },
};

// item_update replicates the level item table as a bitmap, which must fit in one packet.
static constexpr int MAX_ITEM_UPDATE_BITMAP_LEN = (extended_item_limit + 7) / 8;
static_assert(sizeof(RF_GamePacketHeader) + MAX_ITEM_UPDATE_BITMAP_LEN <= rf::max_packet_size);

StaticBufferResizePatch<int> level_item_handles_resize_patch{
    0x006D5DC0,
    stock_item_limit,
    extended_item_limit,
    {
        {0x0045C64B},
        {0x0047A0D5},
        {0x004797F5},
        {0x004817BB},
    },
};

// Replaces the stock append, which stops at 200 and crashes on a failed item_create.
CodeInjection level_load_item_append_injection{
    0x00465191,
    [](auto& regs) {
        const rf::Item* const item = regs.eax;
        if (item && rf::num_level_items < extended_item_limit) {
            level_item_handles_resize_patch[rf::num_level_items++] = item->handle;
        }
        regs.eip = 0x004651C6;
    },
    false
};

static rf::Item* level_item_from_index(const int index)
{
    const int handle = level_item_handles_resize_patch[index];
    return handle >= 0 ? rf::item_from_handle(handle) : nullptr;
}

// Pre-v306 levels are limited to 200 items, so they still get the stock 25-byte bitmap.
FunHook<void()> send_item_update_packet_hook{
    0x0047A0F0,
    [] {
        const int num_items = rf::num_level_items;
        const int bitmap_len = std::max(stock_item_limit, num_items + 7) / 8;

        std::array<uint8_t, sizeof(RF_GamePacketHeader) + MAX_ITEM_UPDATE_BITMAP_LEN> packet{};
        const RF_GamePacketHeader header{
            .type = RF_GPT_ITEM_UPDATE,
            .size = static_cast<uint16_t>(bitmap_len),
        };
        std::memcpy(packet.data(), &header, sizeof(header));
        uint8_t* const bitmap = packet.data() + sizeof(header);
        for (int i = 0; i < num_items; ++i) {
            const rf::Item* const item = level_item_from_index(i);
            if (item && !(item->obj_flags & rf::OF_HIDDEN)) {
                bitmap[i / 8] |= 1 << (i % 8);
            }
        }

        const int packet_len = static_cast<int>(sizeof(header)) + bitmap_len;
        for (rf::Player& player : SinglyLinkedList{rf::player_list}) {
            if (&player != rf::local_player
                && (!player.net_data || player.net_data->state == rf::NETPLAYER_STATE_IN_GAME)) {
                rf::multi_io_send(&player, packet.data(), packet_len);
            }
        }
    },
};

FunHook<MultiIoPacketHandler> process_item_update_packet_hook{
    0x0047A220,
    [](char* data, [[maybe_unused]] const rf::NetAddr& addr) {
        size_t bitmap_len = stock_item_limit / 8;
        multi_io_subpacket_remaining(data, bitmap_len);
        const int num_bits = std::min(
            static_cast<int>(std::min<size_t>(bitmap_len, MAX_ITEM_UPDATE_BITMAP_LEN)) * 8, extended_item_limit);

        const auto* const bitmap = reinterpret_cast<const uint8_t*>(data);
        for (int i = 0; i < num_bits; ++i) {
            rf::Item* const item = level_item_from_index(i);
            if (!item) {
                continue;
            }
            if (bitmap[i / 8] & (1 << (i % 8))) {
                rf::item_unhide(item);
            }
            else {
                if (!(item->obj_flags & rf::OF_HIDDEN)) {
                    rf::item_play_pickup_sound(item);
                }
                rf::obj_hide(item);
            }
        }
        demo_powerup_timers_on_item_update();
    },
};

// Leaves room in the reliable socket for everything send_state_info sends after the items.
static constexpr int JOIN_RESERVE_SEND_SLOTS = 40;

static constexpr int CTF_ITEM_FLAGS =
    rf::IF_RED_FLAG | rf::IF_BLUE_FLAG | rf::IF_RED_BASE | rf::IF_BLUE_BASE | rf::IF_CTF_FLAG;

static bool is_ctf_item(const rf::Item& item)
{
    return (item.item_flags & CTF_ITEM_FLAGS) != 0;
}

// CTF flags and bases go first and are never deferred: the CTF state follows the items.
static void send_level_items_on_join(rf::Player* const player)
{
    const auto socket_id = static_cast<int>(player->net_data->reliable_socket);
    const bool can_defer = socket_id >= 0 && socket_id < rf::NET_MAX_REL_SOCKETS;

    for (const bool ctf_pass : {true, false}) {
        for (int i = 0; i < rf::num_level_items; ++i) {
            rf::Item* const item = level_item_from_index(i);
            if (!item || is_ctf_item(*item) != ctf_pass) {
                continue;
            }
            if (!ctf_pass && can_defer && net_rel_free_send_slots(socket_id) <= JOIN_RESERVE_SEND_SLOTS) {
                player->next_pending_level_item = i;
                return;
            }
            rf::send_item_create_packet(item, player, static_cast<int16_t>(i));
        }
    }
}

CodeInjection send_state_info_level_items_injection{
    0x004817AF,
    [](auto& regs) {
        rf::Player* const player = regs.edi;
        player->next_pending_level_item = -1;
        if (level_allows_extra_items()) {
            send_level_items_on_join(player);
            regs.eip = 0x004817E9;
        }
    },
};

// A level change sets every player WAITING, and send_state_info resets the index before
// making them IN_GAME again, so a pending index never outlives its level.
static void send_pending_level_items()
{
    for (rf::Player& player : SinglyLinkedList{rf::player_list}) {
        if (player.next_pending_level_item < 0 || !player.net_data
            || player.net_data->state != rf::NETPLAYER_STATE_IN_GAME) {
            continue;
        }
        const auto socket_id = static_cast<int>(player.net_data->reliable_socket);
        if (socket_id < 0 || socket_id >= rf::NET_MAX_REL_SOCKETS
            || rf::net_rel_sockets[socket_id].status != rf::NetReliableSocketStatus::CONNECTED) {
            continue;
        }
        const int empty_send_slots = net_rel_free_send_slots(socket_id);
        if (empty_send_slots <= RESERVE_SEND_SLOTS) {
            continue;
        }
        // Budgeted in free send slots rather than packets: item_create packets share the
        // player's reliable buffer, which only takes a slot when it flushes.
        const int min_empty_send_slots = empty_send_slots - static_cast<int>(
            static_cast<float>(empty_send_slots - RESERVE_SEND_SLOTS) * QUEUE_FACTOR);

        int& index = player.next_pending_level_item;
        bool sent = false;
        while (index >= 0 && net_rel_free_send_slots(socket_id) > min_empty_send_slots) {
            rf::Item* const item = index < rf::num_level_items ? level_item_from_index(index) : nullptr;
            if (item && !is_ctf_item(*item)) {
                rf::send_item_create_packet(item, &player, static_cast<int16_t>(index));
                sent = true;
            }
            if (++index >= rf::num_level_items) {
                index = -1;
            }
        }
        if (sent) {
            rf::multi_io_send_buffered_reliable_packets(&player);
        }
    }
}

extern FunHook<void __fastcall(void*, int, int, bool, int)> multi_io_stats_add_hook;

void __fastcall multi_io_stats_add_new(void *this_, int edx, int size, bool is_send, int packet_type)
{
    // Fix memory corruption when sending/processing packets with non-standard type
    if (packet_type < 56) {
        multi_io_stats_add_hook.call_target(this_, edx, size, is_send, packet_type);
    }
}

FunHook<void __fastcall(void*, int, int, bool, int)> multi_io_stats_add_hook{0x0047CAC0, multi_io_stats_add_new};

static void process_custom_packet([[maybe_unused]] const void* data, [[maybe_unused]] int len,
                                  [[maybe_unused]] const rf::NetAddr& addr, [[maybe_unused]] rf::Player* player)
{
    pf_process_packet(data, len, addr);
    af_process_packet(data, len, addr, player);
}

static bool parse_af_gi_req_tail(const uint8_t* pkt, size_t datalen, uint8_t& out_ver)
{
    out_ver = 0;

    if (!pkt || datalen < sizeof(RF_GamePacketHeader))
        return false;

    RF_GamePacketHeader gh{};
    std::memcpy(&gh, pkt, sizeof(gh));
    if (gh.type != RF_GPT_GAME_INFO_REQUEST)
        return false;

    const uint8_t* payload = pkt + sizeof(gh);
    const size_t plen = gh.size;
    if (datalen < sizeof(gh) + plen)
        return false;
    if (plen < sizeof(AFFooter))
        return false;

    const uint8_t* end = payload + plen;
    const auto* foot = reinterpret_cast<const AFFooter*>(end - sizeof(AFFooter));
    if (foot->magic != AF_FOOTER_MAGIC)
        return false;

    const uint16_t total_len = foot->total_len;
    if (total_len < sizeof(AFGameInfoReq))
        return false;
    if (total_len > plen - sizeof(AFFooter))
        return false;

    const uint8_t* af_start = end - sizeof(AFFooter) - total_len;
    if (af_start < payload)
        return false;

    const auto* core = reinterpret_cast<const AFGameInfoReq*>(af_start);
    if (core->signature != ALPINE_FACTION_SIGNATURE)
        return false;

    out_ver = core->gi_req_ext_ver;
    return true;
}

// Clear the sub-packet stash the instant the handler dispatch returns.
CodeInjection multi_io_subpacket_clear_injection{
    0x00479194,
    [](auto&) {
        g_cur_subpkt_data = nullptr;
        g_cur_subpkt_remaining = 0;
    },
};

bool packet_check_whitelist(const int packet_type) {
    bool allowed = false;
    if (rf::is_server) {
        const auto& whitelist = g_server_side_packet_whitelist;
        allowed = std::ranges::find(whitelist, packet_type) != whitelist.end();
    } else {
        const auto& whitelist = g_client_side_packet_whitelist;
        allowed = std::ranges::find(whitelist, packet_type) != whitelist.end();
    }
    return allowed;
}

CodeInjection multi_io_process_packets_injection{
    0x0047918D,
    [] (auto& regs) {
        const int packet_ty = regs.esi;

        if (!packet_check_whitelist(packet_ty)) {
            xlog::warn("Ignoring packet 0x{:x}", packet_ty);
        SKIP_DEFAULT_HANDLER:
            regs.eip = 0x00479194;
            return;
        }

        xlog::trace("Processing packet 0x{:x}", packet_ty);

        const size_t off = regs.ebp;
        const uint8_t* const base = regs.ecx;
        const uint32_t stack_frame = static_cast<uint32_t>(regs.esp) + 0x1C;
        const rf::NetAddr& addr = *addr_as_ref<const rf::NetAddr*>(stack_frame + 0xC);

        // Validate against bytes remaining.
        const int total_len = addr_as_ref<int>(stack_frame + 0x8);
        int len_clamped = static_cast<int>(regs.edi);
        if (total_len > static_cast<int>(off)) {
            // Clamp the declared length down to the bytes actually remaining in the datagram.
            if (total_len - static_cast<int>(off) < len_clamped) {
                len_clamped = total_len - static_cast<int>(off);
            }
        }
        else {
            // Report no bytes remaining so nothing downstream reads past the datagram.
            len_clamped = 0;
        }
        const size_t len = static_cast<size_t>(len_clamped);

        // Stash this sub-packet's payload pointer (base + off + 3, past the 3-byte header)
        // and the bytes actually remaining in the datagram for it (len is header.size + 3
        // already clamped to total_len - off above; drop the 3 header bytes).
        g_cur_subpkt_data = base + off + 3;
        g_cur_subpkt_remaining = (len_clamped > 3) ? static_cast<size_t>(len_clamped - 3) : 0;

        if (packet_ty > 0x37
            || packet_ty == static_cast<int>(pf_packet_type::player_stats))
        {
            rf::Player* const player = addr_as_ref<rf::Player*>(stack_frame + 0x10);
            process_custom_packet(base + off, static_cast<int>(len), addr, player);
            goto SKIP_DEFAULT_HANDLER;
        }

        if (rf::is_server) {
            if (packet_ty == static_cast<int>(packet_type::join_request)) {
                // Bytes remaining in their datagram.
                size_t rx_len = 0;
                if (g_rx_base
                    && g_rx_len
                    && base + off >= g_rx_base
                    && base + off <= g_rx_base + g_rx_len)
                {
                    rx_len = (g_rx_base + g_rx_len) - (base + off);
                }

                // Stash their datagram for later analysis, if this player joins
                // successfully.
                g_join_request_stashed = StashedPacket{
                    addr,
                    base + off,
                    len,
                    rx_len,
                    static_cast<uint8_t>(packet_ty),
                };
            } else if (packet_ty == static_cast<int>(packet_type::game_info_request)) {
                // Analyze their packet, so we can adjust our response, if needed.
                uint8_t version = 0;
                if (parse_af_gi_req_tail(base + off, len, version)) {
                    const int64_t now = timer::get_i64(1000);
                    g_af_gi_req_seen[addr_key(addr)] = AfGiReqSeen{version, now};
                    xlog::debug("AF GI-REQ detected from {} (ver={})", addr, version);
                }
            }
        }
    },
};

CallHook<void(const void*, size_t, const rf::NetAddr&, rf::Player*)> process_unreliable_game_packets_hook{
    0x00479244,
    [](const void* data, size_t len, const rf::NetAddr& addr, rf::Player* player) {
        // stash full UDP datagram
        if (rf::is_server) {
            g_rx_base = static_cast<const uint8_t*>(data);
            g_rx_len = len;
        }

        if (pf_process_raw_unreliable_packet(data, len, addr)) {
            return;
        }
        rf::multi_io_process_packets(data, len, addr, player);

        // clear UDP datagram stash after parsing
        if (rf::is_server) {
            g_rx_base = nullptr;
            g_rx_len = 0;
        }
    },
};

CodeInjection net_rel_work_injection{
    0x005291F7,
    [](auto& regs) {
        // Clear rsocket variable before processing next packet
        regs.ebp = 0;
    },
};

CallHook<int()> game_info_num_players_hook{
    0x0047B141,
    []() {
        int player_count = 0;
        auto player_list = SinglyLinkedList{rf::player_list};
        for (const auto& current_player : player_list) {
            if (current_player.is_non_participant()) continue;
            player_count++;
        }
        return player_count;
    },
};

// The engine's join server-full check (0x0047AE10) counts player_list via 0x00484830,
// which now includes the virtual demo recorder. Exclude ONLY the recorder (Observer) so
// auto-recording never eats a real slot; browsers are left counted.
// Todo: At some point revisit whether browsers need to be counted.
// As-is would present scoreboard problems, possibly crashing legacy clients.
// Potential solution could involve not reporting browser clients to legacy clients,
// and properly handling their display in Alpine. Leaving alone for now.
int multi_num_players_occupying_slots()
{
    int player_count = 0;
    for (const auto& current_player : SinglyLinkedList{rf::player_list}) {
        if (current_player.is_observer()) continue;
        player_count++;
    }
    return player_count;
}

// A joiner holds the flag until his reliable socket attaches or his join times out.
int multi_num_players_waiting_for_reliable_socket()
{
    int count = 0;
    for (const auto& player : SinglyLinkedList{rf::player_list}) {
        if (player.net_data && (player.net_data->flags & rf::NPF_WAITING_FOR_RELIABLE_SOCKET)
            && !player.is_observer()) {
            ++count;
        }
    }
    return count;
}

CallHook<int()> server_full_num_players_hook{
    0x0047AE47,
    []() {
        const int num_occupying = multi_num_players_occupying_slots();
        const int player_count = num_occupying + server_bots_num_reserved_slots();
        // A human may take a server bot's slot while the player list is below the engine's limit.
        if (get_joining_client_kind() == JoiningClientKind::Human && player_count >= rf::netgame.max_players
            && num_occupying < rf::multi_max_player_slots) {
            return player_count - server_bots_num_evictable();
        }
        return player_count;
    },
};

// add af_obj_update packet, send once per player after the entity loop in
CodeInjection send_players_obj_update_packets_injection{
    0x0047E787,
    [](auto& regs) {
        rf::Player* player = regs.esi;
        // use new packet for clients that can process it (Alpine 1.1+); delta recipients get ammo in-stream
        if (player && !player->delta_obj_update) {
            if (is_player_minimum_af_client_version(player, 1, 1, 0)) {
                af_send_obj_update_packet(player);
            }
        }
    },
};

FunHook<void(rf::Player*)> send_netgame_update_packet_hook{
    0x00484DD0,
    [] (rf::Player* const player) {
        const auto send_stats = [] (rf::Player* const player) {
            if (player->version_info.software == ClientSoftware::PureFaction
                || is_player_minimum_af_client_version(player, 1, 2, 0)) {
                send_pf_player_stats_packet(player);
            }
        };

        if (!player) {
            for (rf::Player& p : SinglyLinkedList{rf::player_list}) {
                send_stats(&p);
            }
            // Broadcast: the stock function packs one body from the whole player_list.
            // Hide the recorder so real clients don't receive a phantom stats row for a
            // player id absent from their roster (M7). No-op without a recorder.
            {
                DemoRosterHideGuard roster_guard{nullptr};
                send_netgame_update_packet_hook.call_target(player);
            }
            // The guard also drops the recorder from the broadcast's per-recipient send
            // loop, so after it re-links the recorder deliver a targeted full-roster
            // netgame_update - the sole carrier of net score/ping/caps into the demo (its
            // own row is filtered on playback). call_target hits the original directly so
            // this does not re-enter the hook; send_stats already ran for the recorder in
            // the loop above, so it is not resent here.
            if (rf::Player* rec = demo_record_recorder())
                send_netgame_update_packet_hook.call_target(rec);
        } else {
            send_stats(player);
            send_netgame_update_packet_hook.call_target(player);
        }
    },
};

FunHook<void()> multi_io_do_frame_hook{
    0x004791F0,
    [] {
        multi_io_do_frame_hook.call_target();

        if (g_disconnect_pending) {
            multi_disconnect_now();
            return;
        }
        if (!rf::is_server) {
            demo_playback_do_frame();
            return;
        }

        demo_record_server_do_frame(); // deferred write-failure teardown at a safe point

        // Drain `g_send_queues_rel`.
        for (int i = 0; i < std::size(rf::net_rel_sockets); ++i) {
            if (rf::net_rel_sockets[i].status
                    != rf::NetReliableSocketStatus::CONNECTED) {
                continue;
            }

            std::deque<std::vector<uint8_t>>& queue = g_send_queues_rel[i];
            if (queue.empty()) {
                continue;
            }

            const int empty_send_slots = net_rel_free_send_slots(i);
            if (empty_send_slots <= RESERVE_SEND_SLOTS) {
                continue;
            }

            int send_limit = static_cast<int>(
                static_cast<float>(empty_send_slots - RESERVE_SEND_SLOTS)
                    * QUEUE_FACTOR
            );

            while (!queue.empty() && send_limit) {
                std::vector<uint8_t>& packet = queue.front();
                if (packet.empty()) {
                    queue.pop_front();
                } else {
                    const int res =
                        rf::net_rel_send(i, packet.data(), packet.size());
                    if (res <= 0) {
                        break;
                    }
                    queue.pop_front();
                    --send_limit;
                }
            }
        }

        send_pending_level_items();
    },
};

const AFGameInfoExtra* get_server_browser_extra(const rf::NetAddr& addr)
{
    auto it = g_server_browser_extra.find(addr_key(addr));
    if (it != g_server_browser_extra.end())
        return &it->second;
    return nullptr;
}

void clear_server_browser_extra()
{
    g_server_browser_extra.clear();
}

void update_server_browser_extra(const rf::NetAddr& addr, const GameInfoAnswer* info)
{
    const uint64_t key = addr_key(addr);
    if (info && info->compatible && info->af) {
        g_server_browser_extra[key] = *info->af;
    }
    else if (info && info->compatible && info->unknown_game_type) {
        g_server_browser_extra[key].unknown_game_type = true;
    }
    else {
        g_server_browser_extra.erase(key);
    }
}

std::string server_players_label(const AFGameInfoExtra* af, int players, int max_players)
{
    if (af && af->num_bots > 0) {
        return std::format("{}+{}/{}", af->num_human_players, af->num_bots, max_players);
    }
    return std::format("{}/{}", af ? af->num_human_players : players, max_players);
}

int server_players_compare(const AFGameInfoExtra* a, int players_a, const AFGameInfoExtra* b, int players_b)
{
    // One key for every pair, so the order stays consistent: all players, as a legacy server may count bots of its own,
    // then humans, more first; AF first on a tie.
    const auto key = [](const AFGameInfoExtra* af, int players) -> std::tuple<int, int, int> {
        if (af) {
            return {af->num_human_players + af->num_bots, af->num_human_players, 1};
        }
        return {players, 0, 0};
    };
    const auto key_a = key(a, players_a);
    const auto key_b = key(b, players_b);
    return key_a == key_b ? 0 : (key_a > key_b ? -1 : 1);
}

std::string server_clients_label(const AFGameInfoExtra& af)
{
    const auto plural = [](int n) { return n == 1 ? "" : "s"; };
    const int clients = af.num_total_clients;
    const int humans = af.num_human_players;
    const int bots = af.num_bots;
    const int browsers = af.num_browsers;
    return std::format("{} client{}: {} player{}, {} bot{}, {} browser{}", clients, plural(clients), humans,
                       plural(humans), bots, plural(bots), browsers, plural(browsers));
}

// Kill the zero-timeout select() that stock net_send runs before every sendto.
// No-op for valid traffic. Helps mitigate performance issues on dedicated servers running via
// Wine. Under Wine >= 6.12 each select() is a full wineserver round trip, so returning 1
// (writable) unconditionally removes one RPC per outbound packet with no behavior change.
FunHook<int()> net_select_for_write_hook{
    0x00528780,
    [] { return 1; },
};

// Reimplementation of the stock recv pump that drops the per-packet select(), fixes performance
// issues on dedicated servers running via Wine.
FunHook<void()> net_receive_packets_hook{
    0x00529A80,
    [] {
        rf::net_stats_update();

        uint8_t buf[0x2A8];
        while (true) {
            sockaddr_in from;
            int from_len = sizeof(sockaddr_in);
            const int len = recvfrom(static_cast<SOCKET>(rf::net_udp_socket), reinterpret_cast<char*>(buf),
                sizeof(buf), 0, reinterpret_cast<sockaddr*>(&from), &from_len);
            if (len == -1) {
                // WSAEWOULDBLOCK once drained (or a genuine error); stock also ended the drain
                // on any recvfrom == -1.
                return;
            }
            if (len == 0) {
                // A zero-length UDP datagram is never a valid RF packet (every packet carries a
                // type byte). Stock passed len - 1 == -1 to the queue push, underflowing its copy
                // length into an unbounded REP MOVSD (crash/DoS vector); skip it and keep draining.
                continue;
            }

            rf::NetAddr addr{};
            addr.ip_addr.inner = ntohl(from.sin_addr.s_addr);
            addr.port = ntohs(from.sin_port);

            const unsigned type = buf[0];
            if (type < 3) {
                rf::net_stats_add(len, 0, 0, type == 1);
                rf::net_stats_add(0x1E, 1, 0, type == 1);
                rf::net_packet_queue_push(rf::net_packet_queues[type], buf + 1, len - 1, &addr);
            }
        }
    },
};

// Stock's net_init_socket gives up as soon as bind fails (the port is taken), leaving the socket blocking and unbound
// and the error only in a local buffer. The first send then binds it implicitly, and the receive pump above, which
// relies on the socket being non-blocking, waits for a packet forever. A dedicated server, unreachable on any other
// port, quits; a game binds any free port and runs the setup stock skipped (0x00528FD3 on). A socket that cannot be
// bound at all is closed, so sending and receiving fail instead of blocking.
static void net_socket_recover_failed_bind(unsigned short port)
{
    if (net_socket_bound_port() != 0) {
        return;
    }
    const auto sock = static_cast<SOCKET>(rf::net_udp_socket);
    const auto close_socket = [&] {
        closesocket(sock);
        rf::net_udp_socket = -1;
    };
    if (rf::is_dedicated_server) {
        xlog::error("[Net] UDP port {} is in use; the server cannot start", port);
        rf::console::print("UDP port {} is in use by another program; the server cannot start.", port);
        close_socket();
        rf::close_app_req = 1;
        return;
    }
    sockaddr_in any{};
    any.sin_family = AF_INET;
    any.sin_addr.s_addr = htonl(INADDR_ANY);
    if (bind(sock, reinterpret_cast<const sockaddr*>(&any), sizeof(any)) != 0) {
        xlog::error("[Net] Cannot bind the game's UDP socket ({})", WSAGetLastError());
        close_socket();
        return;
    }
    rf::net_port = net_socket_bound_port();
    xlog::warn("[Net] UDP port {} is in use; using port {}", port, rf::net_port);
    rf::console::print("UDP port {} is in use by another program; using port {}.", port, rf::net_port);
    rf::net_socket_configure(rf::net_udp_socket);
    const BOOL broadcast = TRUE;
    setsockopt(sock, SOL_SOCKET, SO_BROADCAST, reinterpret_cast<const char*>(&broadcast), sizeof(broadcast));
    rf::net_rel_sockets_reset();
    rf::net_initialized = 1;
}

// Stock socket setup caps SO_RCVBUF at 32 KB, which overflows within a few hundred ms
// at 30-player packet rates and triggers reliable-retransmit cascades. Raise it to 256 KB after
// init (deliberately bounded so a post-stall backlog of stale packets stays small). Linux clamps
// the request to net.core.rmem_max, so log what the socket actually accepted.
FunHook<void(unsigned short)> net_init_socket_hook{
    0x00528F10,
    [](unsigned short port) {
        net_init_socket_hook.call_target(port);
        if (rf::net_udp_socket != -1) {
            net_socket_recover_failed_bind(port);
        }
        if (rf::net_udp_socket != -1) {
            int rcvbuf = 0x40000; // 256 KB
            if (setsockopt(static_cast<SOCKET>(rf::net_udp_socket), SOL_SOCKET, SO_RCVBUF,
                    reinterpret_cast<const char*>(&rcvbuf), sizeof(rcvbuf)) != 0) {
                xlog::warn("Failed to raise UDP socket receive buffer ({})", WSAGetLastError());
            }
            int actual = 0;
            int actual_len = sizeof(actual);
            if (getsockopt(static_cast<SOCKET>(rf::net_udp_socket), SOL_SOCKET, SO_RCVBUF,
                    reinterpret_cast<char*>(&actual), &actual_len) == 0) {
                xlog::info("UDP socket receive buffer set to {} bytes", actual);
            }
        }
    },
};

void network_init()
{
    // Support af_obj_update packet
    send_players_obj_update_packets_injection.install();

    // Delta-compressed obj_update stream (af_obj_update_delta / af_obj_update_ack)
    obj_update_flush_send_hook.install();
    obj_update_final_send_hook.install();
    // The re-framed packet carries a 2-byte seq: lower the loop's 0x1FC flush threshold to match so
    // it never exceeds the 512-byte unreliable send buffer
    write_mem<i32>(0x0047E71E, 0x1FA);

    // Improve simultaneous ping
    rf::simultaneous_ping = 32;

    // Change server info timeout to 2s
    write_mem<u32>(0x0044D357 + 2, 2000);

    // Change delay between server info requests
    write_mem<u8>(0x0044D338 + 1, 20);

    // Allow ports < 1023 (especially 0 - any port)
    AsmWriter(0x00528F24).nop(2);

    // Default port: 0
    rf::net_configured_port = 0;
    write_mem<i32>(0x004B159D + 1, 0); // TODO: add setting in launcher

    // Do not overwrite multi_entity in Single Player
    AsmWriter(0x004A415F).nop(10);

    // Show valid info for servers with incompatible version
    write_mem<u8>(0x0047B3CB, asm_opcodes::jmp_rel_short);

    // Change default Server List sort to players count
    write_mem<u32>(0x00599D20, 4);

    // Buffer Overflow fixes
    for (auto& patch : g_buffer_overflow_patches) {
        patch.install();
    }

    // Hook packet handlers
    process_join_deny_packet_hook.install();
    process_new_player_packet_hook.install();
    process_left_game_packet_hook.install();
    process_chat_line_packet_hook.install();
    process_name_change_packet_hook.install();
    process_team_change_packet_hook.install();
    send_team_change_packet_hook.install();
    // multi_spawn_player_server_side: skip the stock per-spawn "You are on team" print for the listen host
    AsmWriter(0x004808EF).jmp(0x004809A9);
    process_rate_change_packet_hook.install();
    process_ctf_flag_picked_up_packet_hook.install();
    process_ctf_flag_captured_packet_hook.install();
    process_ctf_flag_returned_packet_hook.install();
    process_ctf_flag_dropped_packet_hook.install();
    process_entity_create_packet_hook.install();
    process_reload_packet_hook.install();
    process_reload_request_packet_hook.install();
    process_pong_packet_hook.install();
    entity_reload_packet_deny_sound_injection.install();
    process_entity_create_packet_injection.install(); // save char if server forces it
    process_entity_create_packet_injection2.install(); // reset char after server forced it

    // Handle rcon profiles
    process_rcon_req_packet_injection.install();
    process_rcon_packet_injection.install();

    // Fix obj_update packet handling
    process_obj_update_check_flags_injection.install();

    // Spectator damage screen flash via obj_update health/armor
    process_obj_update_health_armor_injection.install();

    // Verify on/off weapons handling
    process_obj_update_weapon_fire_injection.install();

    // Client-side green team fix
    using namespace asm_regs;
    AsmWriter(0x0046CAD7, 0x0046CADA).cmp(al, -1);

    // Hide IP addresses in players packet
    AsmWriter(0x00481D31, 0x00481D33).xor_(eax, eax);
    AsmWriter(0x00481D40, 0x00481D44).xor_(edx, edx);
    // Hide IP addresses in new_player packet
    AsmWriter(0x0047A4A0, 0x0047A4A2).xor_(edx, edx);
    AsmWriter(0x0047A4A6, 0x0047A4AA).xor_(ecx, ecx);

    // Fix "Orion bug" - default 'miner1' entity spawning client-side periodically
    multi_alloc_player_id_hook.install();

    // Fix buffer-overflows in multi handle mapping
    multi_get_obj_from_server_handle_hook.install();
    multi_get_obj_handle_from_server_handle_hook.install();
    multi_set_obj_handle_mapping_hook.install();

    // Replace stock process_game_info_packet with bounds-checked parser + AF extension support
    process_game_info_packet_hook.install();

    // Fix shape_index out of bounds vulnerability in boolean packet
    process_boolean_packet_validate_shape_index_patch.install();

    // Fix room_index out of bounds vulnerability in boolean packet
    process_boolean_packet_validate_room_uid_patch.install();

    // Fix shape_index out of bounds vulnerability in pregame_boolean packet
    process_pregame_boolean_packet_validate_shape_index_patch.install();

    // Fix room_index out of bounds vulnerability in pregame_boolean packet
    process_pregame_boolean_packet_validate_room_uid_patch.install();

    // Reliable socket drop diagnostics (when launched with -debug).
    network_debug_apply_patches();

    // Fix crash if room does not exist in glass_kill packet
    process_glass_kill_packet_check_room_exists_patch.install();

    // Tracker packet filtering, UPnP port forwarding, and tracker hostname DNS refresh
    tracker_do_patch();

    // Add Alpine Faction signature to game_info, game_info_req, join_req, join_accept packets
    send_game_info_packet_hook.install();
    send_game_info_req_packet_hook.install();
    send_join_req_packet_hook.install();
    process_join_req_packet_hook.install();
    process_join_req_parse_injection.install();
    process_join_req_injection.install();
    send_join_accept_packet_hook.install();
    process_join_accept_unsupported_gt_guard.install();
    process_join_accept_injection.install();
    process_join_accept_send_game_info_req_injection.install();
    multi_stop_hook.install();

    bot_shared_secret_cmd.register_cmd();
    disconnect_cmd.register_cmd();

    // Print join denials.
    check_access_for_new_player_hook.install();
    // Do not kick a player, if they join right before limbo.
    process_state_info_req_between_levels_patch.install();
    // Move our limbo check to `check_join_request_restrict_status`.
    AsmWriter{0x0047AE64}.nop(6);

    // Use port 7755 when hosting a server without 'Force port' option
    multi_start_hook.install();

    // Allow changing client and server update rate
    client_update_rate_injection.install();
    client_obj_update_due_hook.install();
    client_obj_update_send_hook.install();
    update_player_rate_hook.install();
    sv_bandwidth_cmd.register_cmd();
    dcf_rate_hook.install();
    multi_load_client_rate_hook.install();
    multi_rate_configured_hook.install();
    rate_cmd_save_hook.install();
    send_rate_packet_hook.install();
    write_mem_ptr(0x004803C6, "Sets multiplayer update rate (bytes per second), only used by servers older than Alpine Faction 1.5");

    netmeter_apply_patches();

    // Make average obj_update send rate framerate-independent (deadline-based rescheduling)
    server_obj_update_schedule_injection.install();

    // Send fire start/stop of continuous weapons same-frame instead of waiting for the next obj_update tick
    entity_turn_weapon_on_hook.install();
    entity_turn_weapon_off_hook.install();

    // Skip obj_update records that carry no new keyframe, so a server sending faster than its
    // clients doesn't flood receivers with duplicate keyframes that degrade interpolation
    pack_obj_update_data_hook.install();

    // Stamp interp sample arrivals on the demo interp clock
    obj_interp_arrival_timer_get_hook.install();

    // Send trigger_activate packets for late joiners
    send_state_info_injection.install();

    // Send more packets after reliable connection has been established
    send_players_packet_hook.install();

    // Handle infinite ammo reloads
    send_reload_packet_hook.install();

    // Never replicate items that are already flagged dead
    send_item_create_packet_hook.install();

    // Fix clients that load slowly keeping a duplicate of each item created during their load
    send_item_create_packet_broadcast_hook.install();
    process_item_create_packet_hook.install();

    // Raise the 200 level item limit for v306+ levels
    level_item_handles_resize_patch.install();
    write_mem<i32>(0x0045C643 + 1, extended_item_limit); // level init clear
    write_mem<i16>(0x0047A0C9 + 2, extended_item_limit); // process_item_create_packet
    level_load_item_append_injection.install();
    send_item_update_packet_hook.install();
    process_item_update_packet_hook.install();
    send_state_info_level_items_injection.install();

    // Use spawnpoint team property in TeamDM game (PF compatible)
    write_mem<u8>(0x00470395 + 4, 0); // change cmp argument: CTF -> DM
    write_mem<u8>(0x0047039A, asm_opcodes::jz_rel_short);  // invert jump condition: jnz -> jz

    // Preserve password case when processing rcon_request command
    write_mem<i8>(0x0046C85A + 1, 1);

    // Fix reliable sockets being incorrectly assigned to clients server-side if two clients with the same IP address
    // connect at the same time. Unpatched game assigns newly connected reliable sockets to a player with the same
    // IP address that the reliable socket uses. This change ensures that the port is also compared.
    write_mem<i8>(0x0046E8DA + 1, 1);

    // Support custom packet types and packet filtering.
    AsmWriter{0x0047916D}.nop(2);
    multi_io_process_packets_injection.install();
    multi_io_subpacket_clear_injection.install();
    multi_io_stats_add_hook.install();
    process_unreliable_game_packets_hook.install();

    // Fix rejecting reliable packets from non-connected clients
    // Fixes players randomly losing connection to the server when some player sends double left game packets
    // when leaving because of missing level file
    net_rel_work_injection.install();

    // Ignore browsers when calculating player count for info requests
    game_info_num_players_hook.install();
    server_full_num_players_hook.install();

    // Send `pf_player_stats_packet` with score.
    send_netgame_update_packet_hook.install();

    // Drain queues of reliable packets.
    multi_io_do_frame_hook.install();
    psnet_rel_close_socket_hook.install();

    // Reduce wineserver RPC load for dedicated servers under Wine: drop the redundant per-packet
    // select() on both the send and receive paths, and raise the receive buffer above 32 KB.
    net_select_for_write_hook.install();
    net_receive_packets_hook.install();
    net_init_socket_hook.install();
}
