#include <windows.h>
#include <common/version/version.h>
#include <common/config/BuildConfig.h>
#include <xlog/xlog.h>
#include <patch_common/AsmOpcodes.h>
#include <patch_common/AsmWriter.h>
#include <patch_common/CallHook.h>
#include <patch_common/CodeInjection.h>
#include <patch_common/FunHook.h>
#include <cstring>
#include <iostream>
#include <fstream>
#include <string>
#include <algorithm>
#include <sstream>
#include "alpine_options.h"
#include "alpine_settings.h"
#include "misc.h"
#include "string.h"
#include "level.h"
#include "../sound/sound.h"
#include "../os/console.h"
#include "../main/main.h"
#include "../multi/multi.h"
#include "../multi/demo/demo.h"
#include "../multi/demo/demo_browser.h"
#include "../multi/listen_server_setup.h"
#include "../multi/server_browser_data.h"
#include "../multi/server.h"
#include "../multi/timed_out_rejoin.h"
#include "../rf/gr/gr.h"
#include "../rf/player/player.h"
#include "../rf/multi.h"
#include "../rf/gameseq.h"
#include "../rf/os/os.h"
#include "../rf/misc.h"
#include "../rf/parse.h"
#include "../rf/geometry.h"
#include "../rf/vmesh.h"
#include "../rf/level.h"
#include "../rf/localize.h"
#include "../rf/ui.h"
#include "../rf/file/file.h"
#include "../object/object.h"
#include "../fflink/afstats_client.h"
#include "waypoints.h"
#include "settings_registry.h"
#include "../ui/column_menu.h"
#include "../ui/create_game_menu.h"
#include "../ui/extras_menu.h"
#include "../ui/game_menu.h"
#include "../ui/message_log_menu.h"
#include "../ui/multi_menu.h"
#include "../ui/menu_scene.h"
#include "../ui/menu_popup.h"
#include "../ui/reference_menu.h"
#include "../ui/save_load_menu.h"
#include "../ui/settings_menu.h"

void achievements_apply_patch();
void apply_main_menu_patches();
void apply_save_restore_patches();
void apply_sound_patches();
void register_sound_commands();
void player_do_patch();
void player_fpgun_do_patch();
void g_solid_do_patch();
void destruction_do_patch();
void camera_do_patch();
void ui_apply_patch();
void vote_panel_apply_patch();
void game_apply_patch();
void character_apply_patch();
void level_apply_patch();
void alpine_settings_apply_patch();

struct JoinMpGameData
{
    rf::NetAddr addr;
    std::string password;
};

bool g_in_mp_game = false;
bool g_jump_to_multi_server_list = false;
bool g_jump_to_demo_browser = false;
bool g_jump_to_create_game = false;
std::optional<JoinMpGameData> g_join_mp_game_seq_data;
std::optional<std::string> g_levelm_filename;
std::optional<rf::NetGameType> g_levelm_game_type;
std::optional<rf::NetGameType> g_local_pending_game_type; // used for pending gt received from server. I don't like this being here, todo: refactor
std::optional<int> g_local_pending_win_condition;

void set_local_pending_game_type(rf::NetGameType game_type, int win_condition) {
    g_local_pending_game_type = game_type;
    g_local_pending_win_condition = win_condition;
}

void reset_local_pending_game_type() {
    g_local_pending_game_type.reset();
    g_local_pending_win_condition.reset();
}

bool tc_mod_is_loaded()
{
    return rf::mod_param.found();
}

bool af_rfl_version(int version)
{
    return version >= 300 && version <= MAXIMUM_RFL_VERSION;
}

// check if the currently loaded level is at least X version
bool rfl_version_minimum(int check_version)
{
    if (rf::level.flags & rf::LEVEL_LOADED) {
        return rf::level.version >= check_version;
    }
    else {
        return false;
    }
}

bool level_rfl_version_at_least(int check_version)
{
    return rf::level.version >= check_version;
}

// check if we're currently in an Alpine level
bool af_rfl_is_loaded()
{
    if (rf::level.flags & rf::LEVEL_LOADED) {
        return rf::level.version >= 300 && rf::level.version <= MAXIMUM_RFL_VERSION;
    }
    else {
        return false;
    }    
}

CodeInjection critical_error_hide_main_wnd_patch{
    0x0050BA90,
    []() {
        rf::gr::close();
        if (rf::main_wnd)
            ShowWindow(rf::main_wnd, SW_HIDE);
    },
};

CodeInjection critical_error_log_injection{
    0x0050BAE8,
    [](auto& regs) {
        const char* text = regs.ecx;
        xlog::error("Critical error:\n{}", text);
    },
};

void set_jump_to_multi_server_list(bool jump)
{
    g_jump_to_multi_server_list = jump;
}

void set_jump_to_demo_browser(bool jump)
{
    g_jump_to_demo_browser = jump;
}

void start_join_multi_game_sequence(const rf::NetAddr& addr, const std::string& password)
{
    g_jump_to_multi_server_list = true;
    g_join_mp_game_seq_data = {JoinMpGameData{addr, password}};
}

void start_levelm_load_sequence(std::string filename, std::optional<rf::NetGameType> game_type)
{
    g_jump_to_multi_server_list = true;
    g_levelm_filename = filename;
    g_levelm_game_type = game_type;
}

bool start_sequence_pending()
{
    return g_join_mp_game_seq_data || g_levelm_filename || demo_playback_restart_pending();
}

bool multi_join_game(const rf::NetAddr& addr, const std::string& password)
{
    auto multi_set_current_server_addr = addr_as_ref<void(const rf::NetAddr& addr)>(0x0044B380);
    auto send_join_req_packet = addr_as_ref<void(const rf::NetAddr& addr, rf::String::Pod name, rf::String::Pod password, int max_rate)>(0x0047AA40);

    if (rf::gameseq_get_state() != rf::GS_MULTI_SERVER_LIST) {
        return false;
    }

    g_join_mp_game_seq_data.reset();
    // As stock's JOIN button, so the session has the server's name until its game info answer arrives.
    if (!demo_playback_active()) {
        rf::netgame.name = server_browser_display_name(addr).c_str();
    }
    multi_set_current_server_addr(addr);
    send_join_req_packet(addr, rf::local_player->name, rf::String{password}, rf::local_player->net_data->max_update_rate);
    return true;
}

FunHook<void(rf::GameState, rf::GameState, bool)> rf_close_state_hook{
    0x004B1BF0,
    [] (const rf::GameState state, const rf::GameState new_state, const bool immediately) {
        const bool discarded = immediately || !rf::gameseq_pending_push;
        if (discarded
            && (state == rf::GS_MULTI_LEVEL_DOWNLOAD
                || state == rf::GS_MULTI_LIMBO_JUST_JOINED
                || state == rf::GS_MULTI_LIMBO))
        {
            g_gameseq_defer_new_level = false;
        }

        if (state == rf::GS_MULTI_SERVER_LIST) {
            timed_out_rejoin_cancel();
        }
        if (immediately && state == rf::GS_MAIN_MENU && game_menu_is_active()) {
            game_menu_release();
        }
        // Stock's close would write ListLAN from a screen it never built, and slide its panels.
        if (!legacy_menus_enabled() && state == rf::GS_MULTI_CREATE_GAME) {
            create_game_menu_on_close(immediately);
            return;
        }
        if (!legacy_menus_enabled() && (state == rf::GS_MULTI_MENU || state == rf::GS_MULTI_SERVER_LIST)) {
            multi_menu_on_close(state, new_state);
            // The column stays on into the browser's state, so stock's slide-out would be wrong.
            if (state == rf::GS_MULTI_MENU && new_state == rf::GS_MULTI_SERVER_LIST) {
                return;
            }
        }
        rf_close_state_hook.call_target(state, new_state, immediately);
    }
};

// Stock's Multi menu close plays its slide-out; a jump passing through has had the screen it started from play one.
CallHook<int(int, int, float, float)> multi_menu_close_slide_out_sound_hook{
    0x00448EB1,
    [](int handle, int group, float pan, float volume) {
        if (!legacy_menus_enabled() && multi_menu_passed_by_jump()) {
            return -1;
        }
        return multi_menu_close_slide_out_sound_hook.call_target(handle, group, pan, volume);
    },
};

// Stock's server list close would write ListLAN, the legacy screens' choice, from a screen it never built.
CallHook<void(const char*, const char*, unsigned)> multi_join_game_close_write_list_lan_hook{
    0x0044D0DF,
    [](const char* folder, const char* name, unsigned value) {
        if (legacy_menus_enabled()) {
            multi_join_game_close_write_list_lan_hook.call_target(folder, name, value);
        }
    },
};

// The stock inits of the menus Alpine draws itself would build panels that are never shown. Stock's server list
// init would also load its own lists and query the tracker.
static bool enter_alpine_menu(rf::GameState state, rf::GameState old_state)
{
    if (legacy_menus_enabled()) {
        return false;
    }
    if (state == rf::GS_OPTIONS_MENU) {
        settings_menu_enter();
        return true;
    }
    if (state == rf::GS_EXTRAS_MENU) {
        extras_menu_enter();
        return true;
    }
    if (state == rf::GS_MULTI_MENU) {
        multi_menu_enter(old_state);
        return true;
    }
    if (state == rf::GS_MULTI_SERVER_LIST) {
        multi_menu_enter_server_list();
        return true;
    }
    if (state == rf::GS_MULTI_CREATE_GAME) {
        create_game_menu_enter();
        return true;
    }
    if (state == rf::GS_SAVE_GAME_MENU || state == rf::GS_LOAD_GAME_MENU) {
        save_load_menu_enter(state);
        return true;
    }
    if (state == rf::GS_MESSAGE_LOG) {
        message_log_menu_enter();
        return true;
    }
    return false;
}

static void menu_jump_step(rf::GameState& state, rf::GameState& old_state, void (*open_next)());

FunHook<void(rf::GameState, rf::GameState)> rf_init_state_hook{
    0x004B1AC0,
    [] (rf::GameState state, rf::GameState old_state) {
        if (!menu_scene_state(state)) {
            menu_scene_stop();
        }
        // A jump runs only within the menus, so one left once the game is back, as after a level change, is stale.
        if (state == rf::GS_GAMEPLAY) {
            column_menu_cancel_jump();
        }
        if (enter_alpine_menu(state, old_state)) {
            demo_playback_on_state_init(std::to_underlying(state));
            return;
        }

        if (state == rf::GS_MAIN_MENU && !start_sequence_pending()) {
            menu_scene_maybe_start();
        }
        rf_init_state_hook.call_target(state, old_state);

        xlog::trace(
            "state: {}, old_state: {}, g_jump_to_multi_server_list: {}",
            std::to_underlying(state),
            std::to_underlying(old_state),
            g_jump_to_multi_server_list
        );

        const bool exiting_game = state == rf::GS_MAIN_MENU
            && (old_state == rf::GS_END_GAME || old_state == rf::GS_NEW_LEVEL);
        // Taken at every main menu, so it cannot outlive the end of the session that set it.
        const bool hosted_session_ended = state == rf::GS_MAIN_MENU && listen_server_take_return_to_create_game();
        if (exiting_game && hosted_session_ended && !legacy_menus_enabled() && !g_jump_to_multi_server_list
            && !g_jump_to_demo_browser) {
            g_in_mp_game = false;
            g_jump_to_create_game = true;
        }
        if (exiting_game && g_in_mp_game) {
            g_in_mp_game = false;
            // Exiting demo playback lands on the demo browser (flag set by the demo
            // system at teardown) instead of the multiplayer server list
            if (!g_jump_to_demo_browser) {
                g_jump_to_multi_server_list = true;
            }
        }

        // Only the server list runs the countdown, so one that is not on its way there must not wait for a later visit.
        if (state == rf::GS_MAIN_MENU && !g_jump_to_multi_server_list) {
            timed_out_rejoin_cancel();
        }

        // After the jumps are known: a jump leaves the main menu within this init.
        if (state == rf::GS_MAIN_MENU) {
            game_menu_on_main_menu_init(g_jump_to_multi_server_list || g_jump_to_demo_browser
                                        || g_jump_to_create_game);
        }

        if (g_jump_to_multi_server_list) {
            if (state == rf::GS_MAIN_MENU) {
                xlog::trace("jump to mp menu!");
                set_sound_enabled(false);
                menu_jump_step(state, old_state, rf::ui::mainmenu_open_multi_menu);
            }

            if (state == rf::GS_MULTI_MENU) {
                menu_jump_step(state, old_state, rf::ui::multi_menu_join_game_on_click);
            }

            if (state == rf::GS_MULTI_SERVER_LIST) {
                g_jump_to_multi_server_list = false;
                set_sound_enabled(true);

                if (g_join_mp_game_seq_data) {
                    const std::optional data = std::exchange(g_join_mp_game_seq_data, {});
                    multi_join_game(data->addr, data->password);
                } else if (g_levelm_filename.has_value()) {
                    start_level_in_multi(g_levelm_filename.value(), g_levelm_game_type);
                    g_levelm_filename.reset();
                    g_levelm_game_type.reset();
                }
            }
        }

        if (g_jump_to_create_game) {
            if (state == rf::GS_MAIN_MENU) {
                set_sound_enabled(false);
                menu_jump_step(state, old_state, rf::ui::mainmenu_open_multi_menu);
            }

            if (state == rf::GS_MULTI_MENU) {
                menu_jump_step(state, old_state, [] {
                    rf::gameseq_push_state(rf::GS_MULTI_CREATE_GAME, false, false);
                });
            }

            if (state == rf::GS_MULTI_CREATE_GAME) {
                g_jump_to_create_game = false;
                set_sound_enabled(true);
            }
        }

        // The server list jump's machinery, landing on the Extras menu with the demo browser open (demo playback
        // exit)
        if (g_jump_to_demo_browser) {
            if (state == rf::GS_MAIN_MENU) {
                set_sound_enabled(false);
                menu_jump_step(state, old_state, [] {
                    // The MULTIPLAYER button's cleanup of a post-game main menu, which EXTRAS lacks.
                    if (!rf::ui::mainmenu_game_beneath) {
                        rf::game_shutdown();
                    }
                    rf::ui::mainmenu_open_extras();
                });
            }

            if (state == rf::GS_EXTRAS_MENU) {
                g_jump_to_demo_browser = false;
                set_sound_enabled(true);
                demo_browser_open();
            }
        }

        // Deferred demo-playback restart (backward seek) once a menu state is reached
        demo_playback_on_state_init(std::to_underlying(state));
    },
};

// One step of a menu jump: `open_next` queues the next state, and this frame closes into it.
static void menu_jump_step(rf::GameState& state, rf::GameState& old_state, void (*open_next)())
{
    open_next();
    rf::rf_close_state(state, rf::gameseq_get_pending_state(), false);
    old_state = state;
    state = rf::gameseq_process_deferred_change();
    if (!enter_alpine_menu(state, old_state)) {
        rf_init_state_hook.call_target(state, old_state);
    }
}

FunHook<bool(int)> rf_state_is_closed_hook{
    0x004B1DD0,
    [](int state) {
        const bool alpine_options = state == rf::GS_OPTIONS_MENU && !legacy_menus_enabled();
        if (g_jump_to_multi_server_list || g_jump_to_demo_browser || g_jump_to_create_game) {
            if (alpine_options) {
                settings_menu_abandon();
            }
            if (state == rf::GS_EXTRAS_MENU) {
                reference_menu_release();
            }
            if (state == rf::GS_MAIN_MENU && game_menu_is_active()) {
                game_menu_release();
            }
            return true;
        }
        if (alpine_options) {
            return settings_menu_is_closed();
        }
        if (state == rf::GS_MAIN_MENU && game_menu_is_active()) {
            return game_menu_is_closed();
        }
        if ((state == rf::GS_SAVE_GAME_MENU || state == rf::GS_LOAD_GAME_MENU) && !legacy_menus_enabled()) {
            return save_load_menu_is_closed();
        }
        if (state == rf::GS_EXTRAS_MENU && !legacy_menus_enabled()) {
            return extras_menu_is_closed();
        }
        if ((state == rf::GS_MULTI_MENU || state == rf::GS_MULTI_SERVER_LIST) && !legacy_menus_enabled()) {
            return multi_menu_is_closed();
        }
        if (state == rf::GS_MULTI_CREATE_GAME && !legacy_menus_enabled()) {
            return create_game_menu_is_closed();
        }
        return rf_state_is_closed_hook.call_target(state);
    },
};

FunHook<void()> multi_after_players_packet_hook{
    0x00482080,
    []() {
        multi_after_players_packet_hook.call_target();
        g_in_mp_game = true;
        mp_send_handicap_request(true);
        fflink::afstats_client_on_entered_game();
    },
};

CodeInjection parser_xstr_oob_fix{
    0x0051212E,
    [](auto& regs) {
        if (regs.edi >= 1000) {
            xlog::warn("XSTR index is out of bounds: {}!", static_cast<int>(regs.edi));
            regs.edi = -1;
        }
    }
};

CodeInjection ammo_tbl_buffer_overflow_fix{
    0x004C218E,
    [](auto& regs) {
        constexpr int max_ammo_types = 32;
        auto num_ammo_types = addr_as_ref<int>(0x0085C760);
        if (num_ammo_types == max_ammo_types) {
            xlog::warn("ammo.tbl limit of {} definitions has been reached!", max_ammo_types);
            regs.eip = 0x004C21B8;
        }
    },
};

CodeInjection clutter_tbl_buffer_overflow_fix{
    0x0040F49E,
    [](auto& regs) {
        constexpr int max_clutter_types = 450;
        if (regs.ecx == max_clutter_types) {
            xlog::warn("clutter.tbl limit of {} definitions has been reached!", max_clutter_types);
            regs.eip = 0x0040F4B0;
        }
    },
};

CodeInjection vclip_tbl_buffer_overflow_fix{
    0x004C1401,
    [](auto& regs) {
        constexpr int max_vclips = 64;
        auto num_vclips = addr_as_ref<int>(0x008568AC);
        if (num_vclips == max_vclips) {
            xlog::warn("vclip.tbl limit of {} definitions has been reached!", max_vclips);
            regs.eip = 0x004C1420;
        }
    },
};

CodeInjection items_tbl_buffer_overflow_fix{
    0x00458AD1,
    [](auto& regs) {
        constexpr int max_item_types = 96;
        auto num_item_types = addr_as_ref<int>(0x00644EA0);
        if (num_item_types == max_item_types) {
            xlog::warn("items.tbl limit of {} definitions has been reached!", max_item_types);
            regs.eip = 0x00458AFB;
        }
    },
};

CodeInjection explosion_tbl_buffer_overflow_fix{
    0x0048E0F3,
    [](auto& regs) {
        constexpr int max_explosion_types = 12;
        auto num_explosion_types = addr_as_ref<int>(0x0075EC44);
        if (num_explosion_types == max_explosion_types) {
            xlog::warn("explosion.tbl limit of {} definitions has been reached!", max_explosion_types);
            regs.eip = 0x0048E112;
        }
    },
};

CodeInjection weapons_tbl_primary_buffer_overflow_fix{
    0x004C6855,
    [](auto& regs) {
        constexpr int max_weapon_types = 64;
        auto num_weapon_types = addr_as_ref<int>(0x00872448);
        if (num_weapon_types == max_weapon_types) {
            xlog::warn("weapons.tbl limit of {} definitions has been reached!", max_weapon_types);
            regs.eip = 0x004C68D9;
        }
    },
};

CodeInjection weapons_tbl_secondary_buffer_overflow_fix{
    0x004C68AD,
    [](auto& regs) {
        constexpr int max_weapon_types = 64;
        auto num_weapon_types = addr_as_ref<int>(0x00872448);
        if (num_weapon_types == max_weapon_types) {
            xlog::warn("weapons.tbl limit of {} definitions has been reached!", max_weapon_types);
            regs.eip = 0x004C68D9;
        }
    },
};

CodeInjection pc_multi_tbl_buffer_overflow_fix{
    0x00475B50,
    [](auto& regs) {
        constexpr int max_multi_characters = 31;
        auto num_multi_characters = addr_as_ref<int>(0x006C9C60);
        if (num_multi_characters == max_multi_characters) {
            xlog::warn("pc_multi.tbl limit of {} definitions has been reached!", max_multi_characters);
            regs.eip = 0x0047621F;
        }
    },
};

CodeInjection emitters_tbl_buffer_overflow_fix{
    0x00496E76,
    [](auto& regs) {
        constexpr int max_emitter_types = 64;
        auto num_emitter_types = addr_as_ref<int>(0x007BD99C);
        if (num_emitter_types == max_emitter_types) {
            xlog::warn("emitters.tbl limit of {} definitions has been reached!", max_emitter_types);
            regs.eip = 0x00496F1A;
        }
    },
};

// v3d/v3m/v3c mesh parser hardening
// Cap the v3d top-level element counts so count*element_size cannot overflow 32 bits and
// yield an undersized allocation.
CodeInjection v3d_element_count_overflow_fix{
    0x0053BA22,
    [](auto& regs) {
        constexpr int max_count = 0x800000; // 8,388,608 — headroom for high-poly meshes
        const uintptr_t v3d = addr_as_ref<uintptr_t>(regs.ebp - 0x1D4);
        for (int off : {0x48, 0x68, 0x70, 0x80, 0x78, 0x58, 0x60}) {
            if (addr_as_ref<int>(v3d + off) > max_count) {
                xlog::warn("Rejecting v3d mesh: element count at +0x{:x} exceeds {} (possible integer overflow)", off, max_count);
                regs.eip = 0x0053B8F2;
                return;
            }
        }
    },
};

// A mesh with more SUBM chunks than declared overflows the array.
CodeInjection v3d_submesh_count_overflow_fix{
    0x0053C025,
    [](auto& regs) {
        const uintptr_t v3d = addr_as_ref<uintptr_t>(regs.ebp - 0x1D4);
        const int submesh_index = addr_as_ref<int>(regs.ebp - 0x20);
        const int num_meshes = addr_as_ref<int>(v3d + 0x48);
        if (submesh_index >= num_meshes) {
            xlog::warn("Truncating v3d mesh: more SUBM chunks than declared num_meshes ({})", num_meshes);
            regs.eip = 0x0053C0BE;
        }
    },
};

CodeInjection v3d_csphere_count_overflow_fix{
    0x0053C082,
    [](auto& regs) {
        const uintptr_t v3d = addr_as_ref<uintptr_t>(regs.ebp - 0x1D4);
        const int csphere_index = addr_as_ref<int>(regs.ebp - 0x1C);
        const int num_cspheres = addr_as_ref<int>(v3d + 0x60);
        if (csphere_index >= num_cspheres) {
            xlog::warn("Truncating v3d mesh: more CSPH chunks than declared num_cspheres ({})", num_cspheres);
            regs.esp += 4;
            regs.eip = 0x0053C0BE;
        }
    },
};

FunHook<int(int, void*, unsigned*)> vif_chunk_reader_hook{
    0x00569920,
    [](int param_1, void* param_2, unsigned* param_3) -> int {
        const unsigned num_faces = static_cast<unsigned short>(param_3[2]);
        const unsigned data_block_size = param_3[3];
        if (static_cast<uint64_t>(num_faces) * 0x38 > data_block_size) {
            xlog::warn("Rejecting mesh chunk: num_faces {} * 0x38 exceeds data_block_size {}", num_faces, data_block_size);
            return 0;
        }
        return vif_chunk_reader_hook.call_target(param_1, param_2, param_3);
    },
};

CodeInjection vif_chunk_tex_count_overflow_fix{
    0x00569C79,
    [](auto& regs) {
        auto& num_textures = addr_as_ref<int>(regs.ebp + 0x3C);
        if (num_textures > 7) {
            xlog::warn("Clamping mesh texture count {} to 7", num_textures);
            num_textures = 7;
        }
    },
};

// A .vfx ribbon (CHNE) chunk's vertices are copied into a 16-entry stack buffer when drawn (0x0053EF90).
CodeInjection vfx_ribbon_vertex_count_overflow_fix{
    0x0053E53F,
    [](auto& regs) {
        const int num_vertices = regs.eax;
        if (num_vertices < 0 || num_vertices > 16) {
            xlog::warn("Clamping vfx ribbon vertex count {} to 16", num_vertices);
            regs.eax = std::clamp(num_vertices, 0, 16);
        }
    },
};

FunHook<void(const char*, int)> lcl_add_message_bof_fix{
    0x004B0720,
    [](const char* str, int id) {
        constexpr int xstr_size = 1000;
        if (id < xstr_size) {
            lcl_add_message_bof_fix.call_target(str, id);
        }
        else {
            xlog::warn("strings.tbl index is out of bounds: {}", id);
        }
    },
};

// stock strings.tbl has no entry 889, used as the left_game reason 6 suffix
FunHook<void(int)> lcl_init_missing_string_fix{
    0x004B08E0,
    [](int lang_id) {
        lcl_init_missing_string_fix.call_target(lang_id);
        if (!rf::strings::array[889]) {
            static char timed_out_joining[] = " timed out joining the game";
            const_cast<char*&>(rf::strings::array[889]) = timed_out_joining;
        }
    },
};

CodeInjection glass_shard_level_init_fix{
    0x00435A90,
    []() {
        rf::glass_shard_level_init();
    },
};

int debug_print_hook(char* buf, const char *fmt, ...) {
    va_list vl;
    va_start(vl, fmt);
    int ret = std::vsprintf(buf, fmt, vl);
    va_end(vl);
    xlog::warn("{}", buf);
    return ret;
}

CallHook<int(char*, const char*)> skeleton_pagein_debug_print_patch{
    0x0053AA73,
    reinterpret_cast<int(*)(char*, const char*)>(debug_print_hook),
};

CodeInjection vmesh_col_fix{
    0x00499BCF,
    [](auto& regs) {
        auto stack_frame = regs.esp + 0xC8;
        auto& col_in = addr_as_ref<rf::VMeshCollisionInput>(regs.eax);
        // Reset flags field so start_pos/dir always gets transformed into mesh space
        // Note: MeshCollide function adds flag 2 after doing transformation into mesh space
        // If start_pos/dir is being updated for next call, flags must be reset as well
        col_in.flags = 0;
        // Reset dir field
        col_in.dir = addr_as_ref<rf::Vector3>(stack_frame - 0xAC);
    },
};

CodeInjection explosion_crash_fix{
    0x00436594,
    [](auto& regs) {
        rf::Player* player = regs.edx;
        if (player == nullptr) {
            regs.esp += 4;
            regs.eip = 0x004365EC;
        }
    },
};

CodeInjection camera_get_pos_null_crash_fix{
    0x0040D760,
    [](auto& regs) {
        uintptr_t cp = *reinterpret_cast<uintptr_t*>(regs.esp + 8);
        if (cp == 0) {
            regs.eip = 0x0040D779;
        }
    },
};

CodeInjection camera_get_orient_null_crash_fix{
    0x0040D780,
    [](auto& regs) {
        uintptr_t cp = *reinterpret_cast<uintptr_t*>(regs.esp + 8);
        if (cp == 0) {
            regs.eip = 0x0040D79C;
        }
    },
};

CodeInjection camera_set_pos_null_crash_fix{
    0x0040D7A0,
    [](auto& regs) {
        uintptr_t cp = *reinterpret_cast<uintptr_t*>(regs.esp + 4);
        if (cp == 0) {
            regs.eip = 0x0040D7D5;
        }
    },
};

CodeInjection camera_set_orient_null_crash_fix{
    0x0040D7E0,
    [](auto& regs) {
        uintptr_t cp = *reinterpret_cast<uintptr_t*>(regs.esp + 4);
        if (cp == 0) {
            regs.eip = 0x0040D813;
        }
    },
};

CodeInjection vfile_read_stack_corruption_fix{
    0x0052D0E0,
    [](auto& regs) {
        regs.esi = regs.eax;
    },
};

FunHook<bool __fastcall(rf::File*, int, const char*, int)> file_find_ext_tail_guard_hook{
    0x00523CE0,
    [](rf::File* this_, int edx, const char* filename, int path_id) FASTCALL_LAMBDA -> bool {
        if (filename) {
            const char* dot = std::strrchr(filename, '.');
            if (dot && std::strlen(dot) > max_file_ext_tail) {
                return false;
            }
        }
        return file_find_ext_tail_guard_hook.call_target(this_, edx, filename, path_id);
    },
};

CodeInjection game_set_file_paths_injection{
    0x004B1810,
    []() {
        std::string client_mods_dir = "client_mods\\";
        rf::file_add_path(client_mods_dir.c_str(), ".bik", false);

        if (tc_mod_is_loaded()) {
            std::string mod_dir = "mods\\";
            mod_dir += rf::mod_param.get_arg();
            rf::file_add_path(mod_dir.c_str(), ".bik" "bluebeard.bty", false);
        }
    },
};

CallHook level_init_pre_console_output_hook{
    0x00435ABB,
    []() {
        if (rf::is_multi) {
            // server delayed gametype swap
            if (server_config_active()) {
                apply_game_type_for_current_level();
                rf::netgame.type = get_upcoming_game_type();
                clear_explicit_upcoming_game_type_request();
            }

            // local client delayed gametype swap
            if (!rf::is_server) {
                if (g_local_pending_game_type.has_value()) {
                    rf::netgame.type = g_local_pending_game_type.value();

                    if (g_local_pending_win_condition.has_value() && get_af_server_info_mutable().has_value()) {
                        auto& server_info = get_af_server_info_mutable().value();
                        switch (rf::netgame.type) {
                        case rf::NetGameType::NG_TYPE_CTF:
                        case rf::NetGameType::NG_TYPE_SAL:
                        case rf::NetGameType::NG_TYPE_SCAV:
                            rf::netgame.max_captures = g_local_pending_win_condition.value();
                            break;
                        case rf::NetGameType::NG_TYPE_KOTH:
                            server_info.koth_score_limit = g_local_pending_win_condition.value();
                            break;
                        case rf::NetGameType::NG_TYPE_DC:
                            server_info.dc_score_limit = g_local_pending_win_condition.value();
                            break;
                        case rf::NetGameType::NG_TYPE_ESC:
                        case rf::NetGameType::NG_TYPE_REV:
                        case rf::NetGameType::NG_TYPE_PAY:
                            break;
                        case rf::NetGameType::NG_TYPE_RUN:
                            break;
                        default:
                            rf::netgame.max_kills = g_local_pending_win_condition.value();
                            break;
                        }
                    }
                }

                reset_local_pending_game_type();
            }

            rf::console::print("-- Level Initializing: {} ({}) --", rf::level_filename_to_load, multi_game_type_name_short(rf::netgame.type));
            apply_rules_for_current_level();
        }
        else { // SP
            rf::console::print("-- Level Initializing: {} --", rf::level_filename_to_load);
        }
    },
};

CodeInjection game_boot_load_alpine_options_injection{
    0x004B21B2,
    []() {
        load_af_options_config();
    }
};

CodeInjection level_read_header_patch{
    0x004615BF, [](auto& regs) {
        int version = regs.eax;
        xlog::debug("Attempting to load level with version: {}", version);

        // only needs to handle 300+, < 40 and 201 - 299 are denied by original code
        if (version >= 300 && version <= MAXIMUM_RFL_VERSION) {
            regs.eip = 0x004615DF;
        }
    }
};

CodeInjection static_bomb_code_patch{
    0x0043B4C7,
    [](auto& regs) {
        if (g_alpine_game_config.static_bomb_code) {
            // Set bomb_defuse_code1 (4-digit code)
            auto& code1 = addr_as_ref<std::array<int32_t, 4>>(0x0063914C);
            code1 = {1, 2, 3, 0};

            // Set bomb_defuse_code2 (7-digit code)
            auto& code2 = addr_as_ref<std::array<int32_t, 7>>(0x006390D8);
            code2 = {3, 2, 1, 0, 0, 2, 1};

            regs.eip = 0x0043B632; // skip RNG bomb calculation
        }
    },
};

ConsoleCommand2 static_bomb_code_cmd{
    "sp_staticbombcode",
    []() {
        setting_console_set("static_bomb_code", "toggle");
        rf::console::print("Static bomb code is {}", g_alpine_game_config.static_bomb_code ? "enabled" : "disabled");
    },
    "Toggle bomb code between randomized (default) and static.",
};

ConsoleCommand2 geo_chunk_physics_cmd{
    "sp_geochunkphysics",
    []() {
        setting_console_set("geo_chunk_physics", "toggle");
        rf::console::print("GeoMod chunk physics is {}", g_alpine_game_config.geo_chunk_physics ? "enabled" : "disabled");
    },
    "Toggle whether isolated geomod chunks fall as physics objects or disappear.",
};

static void reduced_speed_in_background_do_patch()
{
    // Stock sleeps a second per frame, when our window is out of focus.
    // Use `MsgWaitForMultipleObjects` instead of `os_sleep` to avoid window
    // activation delay.
    AsmWriter{0x004353D8}.call(+[](const uint32_t ms) {
        // Do not throttle headless bot clients, because netcode and simulation need to
        // be stable.
        const bool reduce_speed = g_alpine_game_config.reduced_speed_in_background
            && !is_headless_mode();
        if (reduce_speed) {
            MsgWaitForMultipleObjects(0, nullptr, FALSE, ms, QS_ALLINPUT);
        }
    });
}

// Latched once: the launcher config is reloaded mid-session (FactionFiles link), and the menus in
// use must not change under a running game.
static bool g_legacy_menus = false;

bool legacy_menus_enabled()
{
    return g_legacy_menus;
}

void misc_init()
{
    g_legacy_menus = g_game_config.legacy_menus;

    // Static bomb code
    static_bomb_code_patch.install();
    static_bomb_code_cmd.register_cmd();

    // GeoMod chunk physics
    geo_chunk_physics_cmd.register_cmd();

    // Allow loading of rfl files with supported AF-specific versions
    level_read_header_patch.install();
    AsmWriter{0x004461BF}.jmp(0x00446200); // load Level Name from all rfls (any version) on listen server create panel

    // Display a more informative message to user if they try to load an unsupported rfl
    static char new_unsupported_version_message[] =
        "Unsupported version (%d).\nVisit alpinefaction.com to find a compatible client version.\n";
    AsmWriter{0x004615C6}.push(reinterpret_cast<int32_t>(new_unsupported_version_message));

    // Window title (client and server)
    write_mem_ptr(0x004B2790, PRODUCT_NAME);
    write_mem_ptr(0x004B27A4, PRODUCT_NAME);

#if NO_CD_FIX
    // No-CD fix
    write_mem<u8>(0x004B31B6, asm_opcodes::jmp_rel_short);
#endif // NO_CD_FIX

    // Disable thqlogo.bik
    if (g_game_config.fast_start) {
        write_mem<u8>(0x004B208A, asm_opcodes::jmp_rel_short);
        write_mem<u8>(0x004B24FD, asm_opcodes::jmp_rel_short);
    }

    // Crash-fix... (probably argument for function is invalid); Page Heap is needed
    write_mem<u32>(0x0056A28C + 1, 0);

    // Fix crash in shadows rendering
    write_mem<u8>(0x0054A3C0 + 2, 16);

    // Disable broken optimization of segment vs geometry collision test
    // Fixes hitting objects if mover is in the line of the shot
    AsmWriter(0x00499055).jmp(0x004990B4);

    // Disable Flamethower debug sphere drawing (optimization)
    // It is not visible in game because other things are drawn over it
    AsmWriter(0x0041AE47, 0x0041AE4C).nop();

    rf_close_state_hook.install();
    multi_menu_close_slide_out_sound_hook.install();
    multi_join_game_close_write_list_lan_hook.install();

    // Open server list menu instead of main menu when leaving multiplayer game
    rf_init_state_hook.install();
    rf_state_is_closed_hook.install();
    multi_after_players_packet_hook.install();

    // Hide main window when displaying critical error message box
    critical_error_hide_main_wnd_patch.install();

    // Log critical error message
    critical_error_log_injection.install();

    // Fix crash in LEGO_MP mod caused by XSTR(1000, "RL"); for some reason it does not crash in PF...
    parser_xstr_oob_fix.install();

    // Fix crashes caused by too many records in tbl files
    ammo_tbl_buffer_overflow_fix.install();
    clutter_tbl_buffer_overflow_fix.install();
    vclip_tbl_buffer_overflow_fix.install();
    items_tbl_buffer_overflow_fix.install();
    explosion_tbl_buffer_overflow_fix.install();
    weapons_tbl_primary_buffer_overflow_fix.install();
    weapons_tbl_secondary_buffer_overflow_fix.install();
    pc_multi_tbl_buffer_overflow_fix.install();
    emitters_tbl_buffer_overflow_fix.install();
    lcl_add_message_bof_fix.install();
    lcl_init_missing_string_fix.install();

    // Fix heap overflows in the stock v3d/v3m/v3c mesh parser
    v3d_element_count_overflow_fix.install();
    v3d_submesh_count_overflow_fix.install();
    v3d_csphere_count_overflow_fix.install();
    vif_chunk_reader_hook.install();
    vif_chunk_tex_count_overflow_fix.install();
    vfx_ribbon_vertex_count_overflow_fix.install();

    // Fix killed glass restoration from a save file
    AsmWriter(0x0043604A).nop(5);
    glass_shard_level_init_fix.install();

    // Log error when RFA cannot be loaded
    skeleton_pagein_debug_print_patch.install();

    // Fix col-spheres vs mesh collisions
    vmesh_col_fix.install();

    // Fix crash caused by explosion near dying player-controlled entity (entity->local_player is null)
    explosion_crash_fix.install();

    // Fix crash in camera functions when Camera pointer is null
    camera_get_pos_null_crash_fix.install();
    camera_get_orient_null_crash_fix.install();
    camera_set_pos_null_crash_fix.install();
    camera_set_orient_null_crash_fix.install();

    reduced_speed_in_background_do_patch();

    // Fix stack corruption when packfile has lower size than expected
    vfile_read_stack_corruption_fix.install();

    // Reject over-long filename extensions that would overflow File::find's stack buffer
    file_find_ext_tail_guard_hook.install();

    // Improve parse error message
    // For some reason RF replaces all characters with code lower than 0x20 (space) by character with code 0x16 (SYN)
    // in "Found this text" and "Prior text" sections. This makes all new line characters (CRLF) and tabs to be
    // replaced by ugly squeres. After this change only zero character is replaced.
    write_mem<char>(0x00512389 + 2, '\1');
    write_mem<char>(0x005123B6 + 2, '\1');

    // Do not render the level twice when Message Log is open (GS_MESSAGE_LOG game state is marked as transparent)
    AsmWriter{0x0045514E}.nop(5);
    AsmWriter{0x0045515B}.nop(5);

    // Add support for Bink videos and bluebeard.bty in mods
    game_set_file_paths_injection.install();

    // Add level name to "-- Level Initializing --" message
    level_init_pre_console_output_hook.install();

    // Load alpine_options files (alpine_options.cpp)
    game_boot_load_alpine_options_injection.install();

    // Apply patches from other files
    achievements_apply_patch();
    alpine_settings_apply_patch();
    apply_main_menu_patches();
    apply_save_restore_patches();
    apply_sound_patches();
    player_do_patch();
    player_fpgun_do_patch();
    g_solid_do_patch();
    destruction_do_patch();
    register_sound_commands();
    camera_do_patch();
    ui_apply_patch();
    vote_panel_apply_patch();
    game_apply_patch();
    character_apply_patch();
    level_apply_patch();
    menu_scene_apply_patch();
    menu_popup_apply_patch();
    misc_string_apply_patch();
    waypoints_init();
}
