#include <ctime>
#include <vector>
#include <windows.h>
#include <shellapi.h>
#include <common/config/GameConfig.h>
#include <common/config/BuildConfig.h>
#include <common/utils/os-utils.h>
#include <crash_handler_stub.h>
#include <patch_common/CallHook.h>
#include <patch_common/FunHook.h>
#include <patch_common/CodeInjection.h>
#include <patch_common/AsmWriter.h>
#include <common/version/version.h>
#include <xlog/ConsoleAppender.h>
#include <xlog/FileAppender.h>
#include <xlog/Win32Appender.h>
#include <xlog/xlog.h>
#include "main.h"
#include "../os/console.h"
#include "../os/os.h"
#include "../bmpman/atx.h"
#include "../bmpman/bmpman.h"
#include "../debug/debug.h"
#include "../graphics/gr.h"
#include "../graphics/detail_texture.h"
#include "../graphics/glow_map.h"
#include "../graphics/height_map.h"
#include "../graphics/normal_map.h"
#include "../graphics/planar_reflections.h"
#include "../graphics/reflection_probes.h"
#include "../graphics/specular_map.h"
#include "../graphics/weather.h"
#include "../graphics/scene_capture.h"
#include <common/gr_d3d11/gr_d3d11_mesh.h>
#include "../graphics/d3d11/gr_d3d11_hooks.h"
#include "../hud/hud.h"
#include "../hud/hud_world.h"
#include "../hud/minimap.h"
#include "../hud/multi_scoreboard.h"
#include "../hud/multi_spectate.h"
#include "../object/object.h"
#include "../object/particle_sim.h"
#include "../multi/multi.h"
#include "../multi/demo/demo.h"
#include "../multi/gametype.h"
#include "../multi/mutators.h"
#include "../multi/bagman.h"
#include "../multi/payload.h"
#include "../multi/jetpack.h"
#include "../multi/powerups.h"
#include "../multi/salvage.h"
#include "../multi/vehicles/vehicle.h"
#include "../multi/vehicles/vehicle_markers.h"
#include "../multi/vehicles/vehicle_physics.h"
#include "../multi/vehicles/vehicle_tracers.h"
#include "../multi/haste_trails.h"
#include "../multi/vehicles/vehicle_trails.h"
#include "../multi/server.h"
#include "../multi/server_internal.h"
#include "../multi/alpine_packets.h"
#include "../multi/bots/server_bots.h"
#include "../multi/awards.h"
#include "../fflink/fflink.h"
#include "../fflink/fflink_utils.h"
#include "../misc/misc.h"
#include "../misc/achievements.h"
#include "../misc/discord_presence.h"
#include "../misc/spray_picker.h"
#include "../multi/demo/demo_browser.h"
#include "../misc/alpine_options.h"
#include "../misc/alpine_settings.h"
#include "../misc/vpackfile.h"
#include "../misc/high_fps.h"
#include "../misc/player.h"
#include "../misc/waypoints.h"
#include "../misc/level.h"
#include "../misc/alpine_terrain_decorations.h"
#include "../graphics/af_lightmap.h"
#include "../object/alpine_corona.h"
#include "../object/alpine_rope.h"
#include "../object/zipline.h"
#include "../sound/sound.h"
#include "../input/bind_context.h"
#include "../input/input.h"
#include "../rf/gr/gr.h"
#include "../rf/multi.h"
#include "../rf/level.h"
#include "../rf/os/os.h"
#include "../rf/save_restore.h"
#include "../rf/gameseq.h"

#ifdef HAS_EXPERIMENTAL
#include "../experimental/experimental.h"
#endif

#include "../multi/bots/bot_main.h"
#include "../multi/bots/bot_vehicle_nav.h"
#include "../ui/reference_data.h"
#include "../ui/menu_scene.h"

GameConfig g_game_config;
AlpineCoreConfig g_alpine_system_config;
HMODULE g_hmodule;
std::time_t g_process_startup_time;
static DWORD g_main_thread_id = 0;

std::mt19937 g_rng;

void initialize_random_generator() {
    // seed rng with the current time
    auto seed = std::chrono::steady_clock::now().time_since_epoch().count();
    g_rng.seed(static_cast<unsigned long>(seed));
}

CallHook<void()> rf_init_hook{
    0x004B27CD,
    [] {
        g_main_thread_id = GetCurrentThreadId();
        const uint64_t start_ticks = GetTickCount64();
        xlog::info("Initializing game...");
        initialize_alpine_core_config();
        rf_init_hook.call_target();
        vpackfile_disable_overriding();
        xlog::info("Game initialized ({} ms).", GetTickCount64() - start_ticks);
    },
};

void execute_startup_scripts() {
    for (int i = 0; i < rf::cmdline_num_args; ++i) {
        const rf::CmdArg& cmd_arg = rf::cmdline_args[i];
        if (!cmd_arg.arg || cmd_arg.is_done) {
            continue;
        }
        if (!std::strcmp(cmd_arg.arg, "-script") && i + 1 < rf::cmdline_num_args) {
            const rf::CmdArg& script_arg = rf::cmdline_args[i + 1];
            if (script_arg.arg) {
                console_run_script(script_arg.arg);
            }
            ++i;
        }
    }
}

CodeInjection after_full_game_init_hook{
    0x004B26C6,
    []() {
        multi_spectate_after_full_game_init();
#if !defined(NDEBUG) && defined(HAS_EXPERIMENTAL)
        experimental_init_after_game();
#endif
        console_init();
        discord_presence_init();
        multi_after_full_game_init();
        debug_init();
        if (!is_headless_mode()) {
            load_world_hud_assets();
            if (!rf::is_dedicated_server) {
                // Every table and packfile is in by now, and the lists never change after.
                reference_data_load();
                menu_scene_load_config();
            }
        }
        execute_startup_scripts();

        xlog::info("Game fully initialized");
        xlog::LoggerConfig::get().flush_appenders();
    },
};

CodeInjection cleanup_game_hook{
    0x004B2821,
    []() {
        // Set abort flag so AWP download future exits quickly and doesn't block static destruction
        cancel_awp_download();
        menu_scene_stop();
        discord_presence_shutdown();
        debug_cleanup();
    },
};

static void maybe_autosave()
{
    static int pending_autosave = 0;
    if (rf::gameseq_get_state() == rf::GS_LEVEL_TRANSITION && g_alpine_game_config.autosave) {
        pending_autosave = 5; // wait 5 frames for the game state to fully stabilize
    }
    if (pending_autosave > 0) {
        pending_autosave--;
        if (pending_autosave == 0 && rf::sr::can_save_now() && rf::gameseq_get_state() != rf::GS_BOMB_DEFUSE) {
            xlog::info("Performing autosave");
            auto save_filename = std::string{rf::sr::savegame_path} + "autosave.svl";
            if (!rf::sr::save_game(save_filename.c_str(), rf::local_player)) {
                xlog::error("Autosave failed");
            }
        }
    }
}

FunHook<int()> rf_do_frame_hook{
    0x004B2D90,
    []() {
        debug_do_frame_pre();
        rf::os_poll();
        high_fps_update();
        server_do_frame();
        riot_shield_do_frame();
        client_bot_do_frame();
        koth_do_frame();
        payload_do_frame(); // before the stock frame moves the cart
        bagman_do_frame();
        powerups_do_frame();
        jetpack_do_frame();
        salvage_client_do_frame();      // client-side Salvage carried-flag attachment
        vehicle_client_do_frame();      // vehicle trigger state of the local firing seat owner
        vehicle_physics_do_frame();     // Bullet vehicle sim: body lifecycle (the step runs after the input read)
        hud_pit_queue_auto_spectate();  // client-side Pit auto-spectate
        hud_forced_spectate_do_frame();
        gungame_client_do_frame();      // client-side Gun Game level-up notification watcher
        alpine_mesh_do_frame();
        alpine_rope_do_frame();
        zipline_do_frame();
        item_do_frame();
        atx_do_frame();
        fflink::do_frame();
        int result = rf_do_frame_hook.call_target();
        bind_context_do_frame();
        maybe_autosave();
        debug_do_frame_post();
        multi_level_download_update();
        poll_awp_download();
        waypoints_do_frame();
        world_hud_clock_do_frame();
        discord_presence_do_frame();
        return result;
    },
};

void render_level_world_effects()
{
    weather_render();
    alpine_rope_render();
    alpine_terrain_decorations_render_legacy();
}

CodeInjection after_level_render_hook{
    0x00432375,
    []() {
        if (is_headless_mode()) {
            return;
        }
#if !defined(NDEBUG) && defined(HAS_EXPERIMENTAL)
        experimental_render_in_game();
#endif
        render_level_world_effects();
        crits_client_render();
        vehicle_tracers_render();
        haste_trails_render();
        vehicle_trails_render();
        debug_render();
        waypoints_render_debug();
        client_bot_render_debug();
        vehicle_physics_render_debug();
        bot_vehicle_nav_render_debug();
        vehicle_markers_render();   // 3D phase: leftovers only; the room pass below draws the rest
        // The world is complete: outlines go in now, under everything drawn after it.
        gr::d3d11::flush_scene_outlines();
        hud_world_do_frame();
    },
};

FunHook<void()> game_render_cursor_hook{
    0x00435460,
    [] {
        if (gameseq_is_visible()) {
            game_render_cursor_hook.call_target();
        }
    },
};

CodeInjection after_frame_render_hook{
    0x004B2DC2,
    [] {
        if (!rf::is_dedicated_server) {
            gas_region_transition_do_frame();

            if (gameseq_is_visible() && !is_headless_mode()) {
                // Draw on top (after scene)
                g_solid_render_ui();
                awards_client_do_frame();
                fullscreen_overlay_do_frame();
                achievement_system_do_frame();
                demo_playback_render_seek_overlay();
                frametime_render_ui();
                demo_browser_render();
                spray_picker_render();
#if !defined(NDEBUG) && defined(HAS_EXPERIMENTAL)
                experimental_render();
#endif
                debug_render_ui();
                particle_sim_render_ui();
            }

            // To dim our screen, and display "LOADING...", exit limbo here instead.
            if (g_gameseq_defer_new_level) {
                rf::gameseq_set_state(rf::GS_NEW_LEVEL, false);
            }
        }
    },
};

FunHook<int(rf::String&, rf::String&, char*)> level_load_hook{
    0x0045C540,
    [](rf::String& level_filename, rf::String& save_filename, char* error) {
        xlog::info("Loading level: {}", level_filename);
        evaluate_pow2tex(level_filename);
        waypoints_level_reset();
        projector_clear_all();
        atx_level_reset();
        detail_texture_level_reset();
        normal_map_level_reset();
        glow_map_level_reset();
        specular_map_level_reset();
        height_map_level_reset();
        planar_reflections_level_reset();
        reflection_probes_level_reset();
        particle_sim_level_reset();
        alpine_camera_clear_static_mode();
        if (!save_filename.empty())
            xlog::info("Restoring game from save file: {}", save_filename);

        // attempt to load level_info tbl file
        load_level_info_config(level_filename);
        snd_level_looping_init(g_alpine_level_info_config.looping_sounds);

        // evaluate and cache vertex lighting mode for this level (D3D11 only)
        if (is_d3d11()) {
            gr::d3d11::evaluate_mesh_lighting(level_filename);
            if (g_alpine_level_info_config.is_option_loaded(level_filename, AlpineLevelInfoID::UseVertexLighting)
                && get_level_info_value<bool>(AlpineLevelInfoID::UseVertexLighting)) {
                if (g_alpine_game_config.ignore_tbl_vertex_lighting) {
                    rf::console::print("Ignoring vertex lighting override in mapname_info.tbl for {} (cl_ignore_tbl_vertex_lighting is enabled)", level_filename);
                }
                else {
                    rf::console::print("Applying legacy vertex lighting for {} (per override present in mapname_info.tbl)", level_filename);
                }
            }

            gr::d3d11::evaluate_pixel_light_overbright(level_filename);
            if (g_alpine_level_info_config.is_option_loaded(level_filename, AlpineLevelInfoID::PixelLightOverbright)) {
                if (g_alpine_game_config.ignore_tbl_pixel_light_overbright) {
                    rf::console::print("Ignoring pixel light overbright override in mapname_info.tbl for {} (cl_ignore_tbl_pixel_light_overbright is enabled)", level_filename);
                }
                else {
                    rf::console::print("Pixel light overbright set to {:.2f} for {} (per override present in mapname_info.tbl)",
                        gr::d3d11::g_level_pixel_light_overbright, level_filename);
                }
            }

            gr::d3d11::evaluate_underwater_fx(level_filename);
            auto print_underwater_override = [&](AlpineLevelInfoID id, bool ignored, const char* effect,
                                                 const char* ignore_cmd) {
                if (!g_alpine_level_info_config.is_option_loaded(level_filename, id)
                    || !get_level_info_value<bool>(id)) {
                    return;
                }
                if (ignored) {
                    rf::console::print("Ignoring {} override in mapname_info.tbl for {} ({} is enabled)", effect,
                                       level_filename, ignore_cmd);
                }
                else {
                    rf::console::print("Disabling {} for {} (per override present in mapname_info.tbl)", effect,
                                       level_filename);
                }
            };
            print_underwater_override(AlpineLevelInfoID::DisableCaustics, g_alpine_game_config.ignore_tbl_caustics,
                                      "caustics", "cl_ignore_tbl_caustics");
            print_underwater_override(AlpineLevelInfoID::DisableUnderwaterFog,
                                      g_alpine_game_config.ignore_tbl_underwater_fog, "underwater fog",
                                      "cl_ignore_tbl_underwater_fog");

            gr::d3d11::evaluate_alpha_test_threshold(level_filename);
            if (is_stock_alpha_test_level(level_filename)) {
                rf::console::print("Applying stock alpha test threshold to known affected level {}", level_filename);
            }
        }

        // Notify about lightmap clamping TBL overrides
        if (g_alpine_level_info_config.is_option_loaded(level_filename, AlpineLevelInfoID::LightmapClampFloor)
            || g_alpine_level_info_config.is_option_loaded(level_filename, AlpineLevelInfoID::LightmapClampCeiling)) {
            if (g_alpine_game_config.ignore_tbl_lightmap_clamping) {
                rf::console::print("Ignoring lightmap clamping override in mapname_info.tbl for {} (cl_ignore_tbl_lightmap_clamping is enabled)", level_filename);
            }
            else {
                rf::console::print("Applying lightmap clamping for {} (per override present in mapname_info.tbl)", level_filename);
            }
        }

        int ret = level_load_hook.call_target(level_filename, save_filename, error);
        if (ret != 0) {
            xlog::warn("Loading failed: {}", error);
            // level_init_post never runs on a failed load, so refresh here instead: the advertised
            // flags would otherwise stay as they were for whatever level loaded last.
            if (rf::is_multi && rf::is_server) {
                initialize_game_info_server_flags();
                af_send_server_info_packet_to_all();
            }
        }
        else {
            af_lightmap_resolve_terrains();
            multi_spectate_level_init();
        }
        return ret;
    },
};

FunHook<void(bool)> level_init_post_hook{
    0x00435DF0,
    [](bool transition) {
        level_init_post_hook.call_target(transition);
        xlog::info("Level loaded: {}{}", rf::level.filename, transition ? " (transition)" : "");
        // The menu scene gets the level's own content, not the session, HUD and player state of a game.
        const bool menu_scene = menu_scene_active();

        // Create corona objects (clutter + glare pairs) now that geometry is loaded
        alpine_corona_create_all();

        // Ropes resolve their target uids here, once every level object exists.
        alpine_rope_level_init();
        zipline_level_init();

        if (!menu_scene) {
            // Flow 2A: bots and the spawn route arrows start their AWP download before the waypoints load
            waypoints_level_init_with_awp_download();
            if (is_waypoint_bot_mode_active()) {
                bot_vehicle_nav_level_init();
            }

            // Flow 2B: Normal clients with autodl_download_awps — fire-and-forget AWP download, unless the route
            // arrows already started one
            if (rf::is_multi && !is_waypoint_bot_mode_active() && !rf::is_dedicated_server
                && g_alpine_game_config.autodl_download_awps && !waypoints_awp_download_pending()) {
                start_awp_download_for_installed_map(std::string{rf::level.filename.c_str()}, 1);
            }

            apply_maximum_fps(); // set maximum FPS based on game state
            process_queued_spawn_points_from_items();
            populate_world_hud_sprite_events();
            populate_fullscreen_overlay_events();
            reset_achievement_state_info();
            multi_level_init_post_gametypes();
            // After gametype init so the demo snapshot includes koth/bagman/salvage/pit state
            demo_server_on_level_init_post();
            server_bots_on_level_init();
        }
        gib_flames_level_init();
        shell_casings_level_init();
        // Multiplayer resets the jetpack from its own level-init injection.
        if (!rf::is_multi) {
            jetpack_level_init();
        }
        apply_geoable_flags();
        apply_breakable_materials();
        destruction_level_init_post();

        if (!rf::is_dedicated_server && !is_headless_mode()) {
            alpine_terrain_decorations_level_init();
            explosion_flash_lights_level_init();
            reflection_probes_level_init();
            gr::d3d11::build_liquid_volume_mask();
            evaluate_fullbright_meshes();
            set_levelmod_autotexture_ppm();
            if (!rf::is_multi) {
                update_player_flashlight();
                hud_reticle_prompt_clear();
            }
            else {
                toggle_chat_menu(ChatMenuType::None);
                player_multi_level_post_init();
                multi_hud_level_init();
                powerups_level_init_post();
                minimap_level_init_post();
                // listen server host spawns before this init, so we need to run on_local_spawn for them again
                if (rf::is_server) {
                    payload_greet_listen_host();
                    multi_hud_on_local_spawn();
                }
            }

            if (g_alpine_game_config.try_disable_textures) {
                evaluate_lightmaps_only();
            }
            if (g_alpine_game_config.try_disable_weapon_shake) {
                evaluate_restrict_disable_ss();
            }
            if (g_alpine_game_config.try_disable_muzzle_flash_lights) {
                evaluate_restrict_disable_muzzle_flash();
            }
        }

        if (rf::is_dedicated_server || rf::is_server) {
            if (g_match_info.match_active) {
                af_broadcast_automated_chat_msg(
                    "=========== MATCH LIVE ==========="
                );
            }
            else if (g_match_info.pre_match_queued) {
                start_pre_match();
            }
        }
    },
};

class RfConsoleLogAppender : public xlog::Appender
{
    std::vector<std::pair<std::string, xlog::Level>> m_startup_buf;

public:
    RfConsoleLogAppender()
    {
#ifdef NDEBUG
        set_level(xlog::Level::warn);
#endif
    }

protected:
    void append([[maybe_unused]] xlog::Level level, const std::string& str) override
    {
        static auto& console_inited = addr_as_ref<bool>(0x01775680);
        if (console_inited) {
            rf::Color color = color_from_level(level);
            // Worker threads log too, and the console scrollback is not thread-safe.
            if (g_main_thread_id && GetCurrentThreadId() != g_main_thread_id) {
                fflink::enqueue_main_thread_task([str, color] { rf::console::output(str.c_str(), &color); });
                return;
            }
            flush_startup_buf();
            rf::console::output(str.c_str(), &color);
        }
        else {
            m_startup_buf.emplace_back(str, level);
        }
    }

    void flush() override
    {
        static auto& console_inited = addr_as_ref<bool>(0x01775680);
        if (console_inited) {
            flush_startup_buf();
        }
    }

private:
    [[nodiscard]] static rf::Color color_from_level(xlog::Level level)
    {
        switch (level) {
            case xlog::Level::error:
                return rf::Color{255, 0, 0};
            case xlog::Level::warn:
                return rf::Color{255, 255, 0};
            case xlog::Level::info:
                return rf::Color{195, 195, 195};
            default:
                return rf::Color{127, 127, 127};
        }
    }

    void flush_startup_buf()
    {
        for (auto& p : m_startup_buf) {
            rf::Color color = color_from_level(p.second);
            rf::console::output(p.first.c_str(), &color);
        }
        m_startup_buf.clear();
    }
};

static std::string& get_log_file_path_name()
{
    static std::string log_file_path_name;
    if (log_file_path_name.empty()) {
        std::string dedicated_server_name;
        int argc;
        LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
        for (int i = 1; i < argc; ++i) {
            if (!std::wcscmp(argv[i], L"-dedicated") && i + 1 < argc) {
                LPWSTR next_arg = argv[i + 1];
                dedicated_server_name.resize(std::wcslen(next_arg));
                std::wcstombs(dedicated_server_name.data(), next_arg, dedicated_server_name.size());
            }
            else if (!std::wcscmp(argv[i], L"-ads") && i + 1 < argc) {
                LPWSTR next_arg = argv[i + 1];
                dedicated_server_name.resize(std::wcslen(next_arg));
                std::wcstombs(dedicated_server_name.data(), next_arg, dedicated_server_name.size());
                size_t slash_pos = dedicated_server_name.find_last_of("/\\");
                if (slash_pos != std::string::npos)
                    dedicated_server_name.erase(0, slash_pos + 1);
                size_t dot_pos = dedicated_server_name.find_last_of('.');
                if (dot_pos != std::string::npos)
                    dedicated_server_name.erase(dot_pos);
            }
        }
        LocalFree(argv);

        if (!dedicated_server_name.empty()) {
            log_file_path_name = "logs\\AlpineFaction-dedicated-";
            log_file_path_name += dedicated_server_name;
            log_file_path_name += ".log";
        }
        else {
            log_file_path_name = "logs\\AlpineFaction.log";
        }
    }
    return log_file_path_name;
}

void init_logging()
{
    auto& log_file_path_name = get_log_file_path_name();

    CreateDirectoryA("logs", nullptr);
    xlog::LoggerConfig::get()
        .add_appender<xlog::FileAppender>(log_file_path_name, false, true)
        // .add_appender<xlog::ConsoleAppender>()
        // .add_appender<xlog::Win32Appender>()
        .add_appender<RfConsoleLogAppender>();
    xlog::info("Alpine Faction {} ({}), build date: {} {}", VERSION_STR, VERSION_CODE, __DATE__, __TIME__);

    auto now = std::time(nullptr);
    auto* tm = std::gmtime(&now);
    char time_str[256];
    std::strftime(time_str, sizeof(time_str), "%Y-%m-%d %H:%M:%S", tm);
    xlog::info("Current UTC time: {}", time_str);

    xlog::info("Command line: {}", GetCommandLineA());
}

void log_system_info()
{
    try {
        xlog::info("Real system version: {}", get_real_os_version());
        xlog::info("Emulated system version: {}", get_os_version());
        auto wine_ver = get_wine_version();
        if (wine_ver)
            xlog::info("Running on Wine: {}", wine_ver.value());

        xlog::info("Running as {} (elevation type: {})", is_current_user_admin() ? "admin" : "user", get_process_elevation_type());
        xlog::info("CPU Brand: {}", get_cpu_brand());
        xlog::info("CPU ID: {}", get_cpu_id());
        LARGE_INTEGER qpc_freq;
        QueryPerformanceFrequency(&qpc_freq);
        xlog::info("QPC Frequency: {:08X} {:08X}", static_cast<DWORD>(qpc_freq.HighPart), qpc_freq.LowPart);
    }
    catch (std::exception& e) {
        xlog::error("Failed to read system info: {}", e.what());
    }
}

void load_config()
{
    // Load config
    try {
        if (!g_game_config.load())
            xlog::warn("Configuration has not been found in registry!");
    }
    catch (std::exception& e) {
        xlog::error("Failed to load configuration: {}", e.what());
    }
    // Seed the ini-backed copies so a missing key keeps the registry choice, and so renderer init
    // (before the ini loads) sees it.
    g_alpine_game_config.anisotropic_filtering = g_game_config.anisotropic_filtering;
    g_alpine_game_config.reduced_speed_in_background = g_game_config.reduced_speed_in_background;

    // Log information from config
    xlog::info("Resolution: {}x{}x{}", g_game_config.res_width.value(), g_game_config.res_height.value(), g_game_config.res_bpp.value());
    xlog::info("Window Mode: {}", static_cast<int>(g_game_config.wnd_mode.value()));
    //xlog::info("Max FPS: {}", g_game_config.max_fps.value());
    xlog::info("Allow Overwriting Game Files: {}", g_game_config.allow_overwrite_game_files.value());
}

void init_crash_handler()
{
    char current_dir[MAX_PATH] = ".";
    GetCurrentDirectoryA(std::size(current_dir), current_dir);
    auto& log_file_path_name = get_log_file_path_name();

    CrashHandlerConfig config;
    config.this_module_handle = g_hmodule;
    std::snprintf(config.log_file, std::size(config.log_file), "%s\\%s", current_dir, log_file_path_name.c_str());
    std::snprintf(config.output_dir, std::size(config.output_dir), "%s\\logs", current_dir);
    std::snprintf(config.app_name, std::size(config.app_name), "AlpineFaction");
    config.add_known_module("RF");
    config.add_known_module("AlpineFaction");

    CrashHandlerStubInstall(config);
}

extern "C" void subhook_unk_opcode_handler(uint8_t* opcode)
{
    xlog::error("SubHook unknown opcode 0x{:x} at {}", *opcode, static_cast<void*>(opcode));
}

extern "C" DWORD __declspec(dllexport) Init([[maybe_unused]] void* unused)
{
    g_process_startup_time = std::time(nullptr);
    const uint64_t startup_ticks = GetTickCount64();

    // Init logging and crash dump support first
    init_logging();
    init_crash_handler();

    // Init random number generator
    initialize_random_generator();

    // Enable Data Execution Prevention
    if (!SetProcessDEPPolicy(PROCESS_DEP_ENABLE))
        xlog::warn("SetProcessDEPPolicy failed (error {})", GetLastError());

    log_system_info();
    load_config();

    // General game hooks
    rf_init_hook.install();
    after_full_game_init_hook.install();
    cleanup_game_hook.install();
    rf_do_frame_hook.install();
    after_level_render_hook.install();
    after_frame_render_hook.install();
    game_render_cursor_hook.install();
    level_load_hook.install();
    level_init_post_hook.install();

    // Init modules
    console_apply_patches();
    gr_apply_patch();
    bm_apply_patch();
    os_apply_patch();
    hud_apply_patches();
    multi_do_patch();
    fflink::do_patch();
    multi_scoreboard_apply_patch();
    gametype_do_patch();
    mutators_do_patch();
    vpackfile_apply_patches();
    multi_spectate_appy_patch();
    high_fps_init();
    object_do_patch();
    alpine_rope_apply_patch();
    misc_init();
    server_init();
    dedi_cfg_init();
    mouse_apply_patch();
    key_apply_patch();
    control_input_filter_apply_patch();
#if !defined(NDEBUG) && defined(HAS_EXPERIMENTAL)
    experimental_init();
#endif
    debug_apply_patches();

    xlog::info("Installing hooks took {} ms", GetTickCount64() - startup_ticks);

    return 1; // success
}

BOOL WINAPI DllMain(
    const HINSTANCE instance_handle,
    [[maybe_unused]] const DWORD fdw_reason,
    [[maybe_unused]] const LPVOID lpv_reserved
) {
    g_hmodule = instance_handle;
    DisableThreadLibraryCalls(instance_handle);
    return TRUE;
}
