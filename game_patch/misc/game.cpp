#include <windows.h>
#include <ctime>
#include <cstddef>
#include <format>
#include <patch_common/CodeInjection.h>
#include <patch_common/FunHook.h>
#include <patch_common/CallHook.h>
#include <patch_common/AsmWriter.h>
#include <xlog/xlog.h>
#include "../os/console.h"
#include "../bmpman/bmpman.h"
#include "../rf/misc.h"
#include "../rf/file/file.h"
#include "../rf/gr/gr.h"
#include "../rf/ui.h"
#include "../rf/gameseq.h"
#include "../rf/level.h"
#include "../rf/cutscene.h"
#include "../multi/multi.h"
#include "../multi/timed_out_rejoin.h"
#include "../ui/extras_menu.h"
#include "../ui/create_game_menu.h"
#include "../ui/game_menu.h"
#include "../ui/menu_scene.h"
#include "../ui/message_log_menu.h"
#include "../ui/multi_menu.h"
#include "../ui/save_load_menu.h"
#include "../ui/settings_menu.h"
#include "misc.h"

static std::unique_ptr<std::byte* []> g_screenshot_scanlines_buf;

static std::optional<std::string> get_screenshots_dir()
{
    auto full_path = std::format("{}\\screenshots", rf::root_path);
    if (full_path.size() > rf::max_path_len - 20) {
        xlog::error("Screenshots directory path is too long!");
        return {};
    }
    if (CreateDirectoryA(full_path.c_str(), nullptr))
        xlog::info("Created screenshots directory");
    else if (GetLastError() != ERROR_ALREADY_EXISTS) {
        xlog::error("Failed to create screenshots directory {}", GetLastError());
        return {};
    }
    return {full_path};
}

FunHook<void(char*)> game_print_screen_hook{
    0x004366E0,
    [](char *filename_used) {
        static auto& pending_screenshot_filename = addr_as_ref<char[256]>(0x00636F14);
        static auto& dump_tga = addr_as_ref<bool>(0x0063708C);
        static auto& screenshot_pending = addr_as_ref<char>(0x00637085);

        auto now = std::time(nullptr);
        auto* tm = std::localtime(&now);
        char time_str[32];
        std::strftime(time_str, sizeof(time_str), "%Y%m%d_%H%M%S", tm);
        // Only a level the player is in names the shot. The menus' live background isn't one, and stock level_close
        // leaves the filename behind.
        const bool in_level = (rf::level.flags & rf::LEVEL_LOADED) && !menu_scene_active();
        const std::string level_name =
            in_level ? std::string{get_filename_without_ext(rf::level.filename.c_str())} : std::string{};
        const std::string level_suffix = level_name.empty() ? "" : "_" + level_name;
        auto* dot_ext = dump_tga ? ".tga" : ".jpg";
        auto screenshots_dir = get_screenshots_dir();
        if (!screenshots_dir) {
            return;
        }
        int counter = 1;
        rf::File file;

        while (true) {
            if (counter == 1) {
                // Don't include the counter here
                std::snprintf(pending_screenshot_filename, sizeof(pending_screenshot_filename) - 4,
                    "%s\\%s%s", screenshots_dir.value().c_str(), time_str, level_suffix.c_str());
            } else {
                // Filename conflict - include a counter
                std::snprintf(pending_screenshot_filename, sizeof(pending_screenshot_filename) - 4,
                    "%s\\%s_%d%s", screenshots_dir.value().c_str(), time_str, counter, level_suffix.c_str());
            }
            auto filename_with_ext = std::string{pending_screenshot_filename} + dot_ext;
            bool exists = file.find(filename_with_ext.c_str());
            if (!exists) {
                break;
            }
            counter++;
            if (counter == 1000) {
                xlog::error("Cannot find a free filename for a screenshot");
                return;
            }
        }

        screenshot_pending = true;

        if (filename_used) {
            std::strcpy(filename_used, pending_screenshot_filename);
        }
    },
};

CodeInjection jpeg_write_bitmap_overflow_fix1{
    0x0055A066,
    [](auto& regs) {
        g_screenshot_scanlines_buf = std::make_unique<std::byte* []>(rf::gr::screen.max_h);
        regs.ecx = g_screenshot_scanlines_buf.get();
        regs.eip = 0x0055A06D;
    },
};

CodeInjection jpeg_write_bitmap_overflow_fix2{
    0x0055A0DF,
    [](auto& regs) {
        regs.eax = g_screenshot_scanlines_buf.get();
        regs.eip = 0x0055A0E6;
    },
};

int bm_load_if_exists(const char* name, int unk, bool generate_mipmaps)
{
    if (rf::File{}.find(name)) {
        return rf::bm::load(name, unk, generate_mipmaps);
    }
    return -1;
}

CallHook<void(int, int, int, rf::gr::Mode)> game_render_cursor_gr_bitmap_hook{
    0x004354E4,
    [](int bm_handle, int x, int y, rf::gr::Mode mode) {
        if (rf::ui::scale_y >= 2.0f) {
            static int cursor_1_bmh = bm_load_if_exists("cursor_1.tga", -1, false);
            if (cursor_1_bmh != -1) {
                bm_handle = cursor_1_bmh;
            }
        }
        game_render_cursor_gr_bitmap_hook.call_target(bm_handle, x, y, mode);
    },
};

static ConsoleCommand2 screenshot_cmd{
    "screenshot",
    []() {
        auto game_print_screen = addr_as_ref<void(char* filename)>(0x004366E0);
        char buf[MAX_PATH];
        game_print_screen(buf);
        rf::console::print("Screenshot saved in {}", buf);
    },
};

CodeInjection gameplay_render_frame_display_full_screen_image_injection{
    0x00432CAF,
    [](auto& regs) {
        // Change gr mode to one that uses alpha blending for Display_Fullscreen_Image event handling in
        // gameplay_render_frame function. Also ignore current alpha (vertex color).
        static rf::gr::Mode mode{
            rf::gr::TEXTURE_SOURCE_WRAP,
            rf::gr::COLOR_SOURCE_TEXTURE,
            rf::gr::ALPHA_SOURCE_TEXTURE,
            rf::gr::ALPHA_BLEND_ALPHA,
            rf::gr::ZBUFFER_TYPE_NONE,
            rf::gr::FOG_NOT_ALLOWED,
        };
        regs.edx = mode;
    },
};

static FunHook<void(rf::GameState, bool)> rf_do_state_hook{
    0x004B1E70,
    [] (const rf::GameState state, const bool paused) {
        // A transparent state runs the one beneath it too.
        if (state == rf::gameseq_get_state()) {
            menu_scene_do_frame(state);
        }
        // Stock pushes the Multi menu over the main menu as transparent (0x00443C20). The main menu's background
        // beneath would be a second render of the live level, which the Multi menu's own then paints over.
        main_menu_set_background_hidden(state == rf::GS_MAIN_MENU && rf::gameseq_get_state() == rf::GS_MULTI_MENU
                                        && !legacy_menus_enabled());
        if (state == rf::GS_OPTIONS_MENU && !legacy_menus_enabled()) {
            settings_menu_do_frame(paused);
        } else if (state == rf::GS_EXTRAS_MENU && !legacy_menus_enabled()) {
            extras_menu_do_frame(paused);
        } else if ((state == rf::GS_MULTI_MENU || state == rf::GS_MULTI_SERVER_LIST) && !legacy_menus_enabled()) {
            multi_menu_do_frame(paused);
        } else if (state == rf::GS_MULTI_SERVER_LIST) {
            timed_out_rejoin_do_frame(
                rf::ui::popup_is_active() || rf::multi_join_game_is_connecting()
            );
            rf_do_state_hook.call_target(state, paused);
        } else if (state == rf::GS_MULTI_CREATE_GAME && !legacy_menus_enabled()) {
            create_game_menu_do_frame(paused);
        } else if (state == rf::GS_MAIN_MENU && game_menu_is_active()) {
            game_menu_do_frame(paused);
        } else if ((state == rf::GS_SAVE_GAME_MENU || state == rf::GS_LOAD_GAME_MENU) && !legacy_menus_enabled()) {
            save_load_menu_do_frame(paused);
        } else if (state == rf::GS_MESSAGE_LOG && !legacy_menus_enabled()) {
            message_log_menu_do_frame(paused);
        } else if (state == rf::GS_MULTI_LIMBO_JUST_JOINED) {
            multi_limbo_just_joined_do_frame();
        } else if (state == rf::GS_MULTI_LEVEL_DOWNLOAD) {
            multi_level_download_do_frame();
        } else if (state == rf::GS_END_GAME) {
            multi_level_download_abort();
            rf_do_state_hook.call_target(state, paused);
        } else {
            rf_do_state_hook.call_target(state, paused);
        }
        main_menu_set_background_hidden(false);
    },
};

int letterbox_clip_height()
{
    // return std::min(9 * rf::gr::screen_width() / 16, rf::gr::screen_height() * 91 / 100);
    return rf::gr::screen_height() * 3 / 4;
}

CodeInjection gameplay_render_frame_cutscene_letterbox_injection{
    0x00431B30,
    [](auto& regs) {
        regs.esi = letterbox_clip_height();
    },
};

CodeInjection gameplay_render_frame_death_letterbox_injection{
    0x00432A82,
    [](auto& regs) {
        regs.edi = letterbox_clip_height();
    },
};

bool gameseq_is_stacked(const rf::GameState state) {
    for (int i = 0; i <= rf::gameseq_stack_top_index; ++i) {
        if (rf::gameseq_state_stack[i] == state) {
            return true;
        }
    }
    return false;
}

// Does not include `gameseq_state_stack`'s top state.
bool gameseq_is_deep_stacked(const rf::GameState state) {
    for (int i = 0; i < rf::gameseq_stack_top_index; ++i) {
        if (rf::gameseq_state_stack[i] == state) {
            return true;
        }
    }
    return false;
}

bool gameseq_is_visible() {
    const rf::GameState state = rf::gameseq_get_state();
    return state != rf::GS_NONE
        && state != rf::GS_NEW_LEVEL
        && state != rf::GS_QUICK_SAVE
        && state != rf::GS_QUICK_RESTORE
        && state != rf::GS_LEVEL_TRANSITION
        && state != rf::GS_QUIT_GAME
        && state != rf::GS_FRAMERATE_TEST_END
        && state != rf::GS_MULTI_GETTING_STATE_INFO;
}

void game_apply_patch()
{
    // Override screenshot filename and directory
    game_print_screen_hook.install();

    // Fix buffer overflow in screenshot to JPG conversion code
    jpeg_write_bitmap_overflow_fix1.install();
    jpeg_write_bitmap_overflow_fix2.install();

    // Bigger cursor bitmap support
    game_render_cursor_gr_bitmap_hook.install();

    // Support textures with alpha channel in Display_Fullscreen_Image event
    gameplay_render_frame_display_full_screen_image_injection.install();

    // States support
    rf_do_state_hook.install();

    // Adjust letterbox effects for wide screens
    gameplay_render_frame_cutscene_letterbox_injection.install();
    gameplay_render_frame_death_letterbox_injection.install();

    // Commands
    screenshot_cmd.register_cmd();
}
