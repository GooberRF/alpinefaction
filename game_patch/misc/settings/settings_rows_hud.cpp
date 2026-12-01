#include <array>
#include "../../hud/hud.h"
#include "../../rf/hud.h"
#include "../misc.h"
#include "../waypoints.h"
#include "settings_rows.h"

int g_reticle_menu_slot = -1;

namespace
{

void apply_big_hud()
{
    // Same guard the bighud command and hud_init apply: big HUD needs at least 1024x768.
    if (g_alpine_game_config.big_hud && is_screen_resolution_too_low_for_big_hud()) {
        return;
    }
    set_big_hud(g_alpine_game_config.big_hud);
}

bool damage_flash_offered(const int value)
{
    return value != 2 || is_d3d11();
}

std::string_view menu_reticle_weapon()
{
    return reticle_weapon_name(g_reticle_menu_slot);
}

ReticleConfig menu_reticle_view()
{
    return g_alpine_game_config.reticle_for_weapon(menu_reticle_weapon());
}

ReticleConfig& menu_reticle_edit()
{
    return g_alpine_game_config.reticle_edit(menu_reticle_weapon());
}

bool menu_reticle_shape_on(int shape)
{
    return (menu_reticle_view().style & shape) != 0;
}

bool menu_reticle_outline_shape_shown(int shape)
{
    const ReticleConfig cfg = menu_reticle_view();
    return cfg.outline > 0 && (cfg.style & shape) != 0;
}

bool reticles_customized()
{
    return g_alpine_game_config.default_reticle() != ReticleConfig{} || !g_alpine_game_config.weapon_reticles.empty()
        || !g_alpine_game_config.weapon_reticle_show.empty();
}

constexpr std::array<char, 12> reticle_int_text(int value)
{
    std::array<char, 12> text{};
    int digits = 1;
    for (int rest = value / 10; rest > 0; rest /= 10) {
        ++digits;
    }
    for (int i = digits - 1, rest = value; i >= 0; --i, rest /= 10) {
        text[i] = static_cast<char>('0' + rest % 10);
    }
    return text;
}

// The default_str of a row whose default is a (non-negative) ReticleConfig field.
template<int value>
constexpr std::array<char, 12> reticle_default_text = reticle_int_text(value);

// Hidden rows drawn only by the crosshair editor; they edit g_reticle_menu_slot's crosshair and are saved in
// [Reticles].
#define RETICLE_BIT_ROW(field, bit, row_id, row_label, row_tooltip, shown)                             \
    {                                                                                                  \
        .id = row_id,                                                                                  \
        .label = row_label,                                                                            \
        .tooltip = row_tooltip,                                                                        \
        .category = Cat::Hud,                                                                          \
        .subcategory = "Crosshair",                                                                    \
        .widget = Wid::Toggle,                                                                         \
        .access = AccFnBool{                                                                           \
            [](rf::Player*) { return (menu_reticle_view().field & (bit)) != 0; },                      \
            [](rf::Player*, bool v) {                                                                  \
                int& bits = menu_reticle_edit().field;                                                 \
                bits = v ? (bits | (bit)) : (bits & ~(bit));                                           \
            }},                                                                                        \
        .flags = SF_HIDDEN | SF_BESPOKE_INI,                                                           \
        .default_str = (ReticleConfig{}.field & (bit)) ? "1" : "0",                                    \
        .sub_option_shown = shown,                                                                     \
    }

#define RETICLE_INT_ROW(field, row_id, row_label, row_tooltip, suffix, zero, shown)                    \
    {                                                                                                  \
        .id = row_id,                                                                                  \
        .label = row_label,                                                                            \
        .tooltip = row_tooltip,                                                                        \
        .category = Cat::Hud,                                                                          \
        .subcategory = "Crosshair",                                                                    \
        .widget = Wid::Slider,                                                                         \
        .access = AccFnInt{                                                                            \
            [](rf::Player*) { return menu_reticle_view().field; },                                     \
            [](rf::Player*, int v) {                                                                   \
                reticle_set_int(menu_reticle_edit(), reticle_int_field(&ReticleConfig::field), v);     \
            },                                                                                         \
            reticle_int_field(&ReticleConfig::field).min,                                              \
            reticle_int_field(&ReticleConfig::field).max},                                             \
        .flags = SF_HIDDEN | SF_BESPOKE_INI,                                                           \
        .default_str = reticle_default_text<ReticleConfig{}.field>.data(),                             \
        .ui_suffix = suffix,                                                                           \
        .ui_zero_label = zero,                                                                         \
        .sub_option_shown = shown,                                                                     \
    }

#define RETICLE_COLOR_ROW(locked, row_id, row_label, row_tooltip, extra_flags)                         \
    {                                                                                                  \
        .id = row_id,                                                                                  \
        .label = row_label,                                                                            \
        .tooltip = row_tooltip,                                                                        \
        .category = Cat::Hud,                                                                          \
        .subcategory = "Crosshair",                                                                    \
        .widget = Wid::OptionalColor,                                                                  \
        .access = AccFnOptColor{                                                                       \
            [](rf::Player*) {                                                                          \
                return (locked) ? menu_reticle_view().locked_color : menu_reticle_view().color;        \
            },                                                                                         \
            [](rf::Player*, std::optional<uint32_t> v) {                                               \
                g_alpine_game_config.reticle_edit_color(menu_reticle_weapon(), locked) = v;            \
            }},                                                                                        \
        .flags = SF_HIDDEN | SF_BESPOKE_INI | (extra_flags),                                           \
        .default_str = "default",                                                                      \
    }

const char* const labels_damage_flash[] = {"Off", "Screen flash", "Edge vignette"};
const char* const labels_scope_glass[] = {"Off", "Light", "Heavy"};
const char* const labels_gamepad_icons[] = {"Auto", "Generic", "Xbox 360", "Xbox One", "DualShock 3", "DualShock 4",
                                            "DualSense", "Nintendo Switch", "GameCube", "Steam"};
const char* const labels_input_prompts[] = {"Auto", "Controller", "Keyboard / Mouse"};

bool big_hud_shown()
{
    return g_alpine_game_config.big_hud;
}

bool crosshair_shown()
{
    return !rf::local_player || rf::local_player->settings.show_crosshair;
}

bool minimap_shown()
{
    return g_alpine_game_config.minimap;
}

bool damage_numbers_shown()
{
    return g_alpine_game_config.world_hud_damage_numbers;
}

bool location_pings_shown()
{
    return g_alpine_game_config.show_location_pings;
}

const SettingRow rows[] = {
    {
        .id = "big_hud",
        .key = "BigHUD",
        .label = "Big HUD",
        .tooltip = "Larger HUD layout for high resolutions.",
        .category = Cat::Hud,
        .subcategory = "Core",
        .widget = Wid::Toggle,
        .access = AccBool{&AGS::big_hud},
        .flags = SF_APPLY_ON_LOAD | SF_NEEDS_LARGE_SCREEN,
        .apply = apply_big_hud,
        .console_cmd = "bighud",
    },
    {
        .id = "big_hud_health",
        .key = "BigHUDHealth",
        .label = "Big HUD health",
        .tooltip = "Use the big HUD layout for health and armor (needs Big HUD).",
        .category = Cat::Hud,
        .subcategory = "Core",
        .widget = Wid::Toggle,
        .access = AccBool{&AGS::big_hud_health},
        .flags = SF_NEEDS_LARGE_SCREEN | SF_ADVANCED,
        .apply = apply_big_hud,
        .console_cmd = "bighud_health",
        .sub_option_shown = big_hud_shown,
    },
    {
        .id = "big_hud_ammo",
        .key = "BigHUDAmmo",
        .label = "Big HUD ammo",
        .tooltip = "Use the big HUD layout for ammo (needs Big HUD).",
        .category = Cat::Hud,
        .subcategory = "Core",
        .widget = Wid::Toggle,
        .access = AccBool{&AGS::big_hud_ammo},
        .flags = SF_NEEDS_LARGE_SCREEN | SF_ADVANCED,
        .apply = apply_big_hud,
        .console_cmd = "bighud_ammo",
        .sub_option_shown = big_hud_shown,
    },
    {
        .id = "show_hud",
        .key = "ShowHUD",
        .label = "Show HUD",
        .tooltip = "Show health, ammo and the rest of the heads-up display.",
        .category = Cat::Hud,
        .subcategory = "Core",
        .widget = Wid::Toggle,
        .access = PS_BOOL(show_hud, true),
        .flags = SF_NEEDS_LOCAL_PLAYER | SF_ADVANCED,
        .default_str = "1",
    },
    {
        .id = "show_hud_ammo",
        .label = "Show ammo",
        .tooltip = "Show the ammo counter.",
        .category = Cat::Hud,
        .subcategory = "Core",
        .widget = Wid::Toggle,
        .access = PS_BOOL(show_hud_ammo, true),
        .flags = SF_HIDDEN | SF_NEEDS_LOCAL_PLAYER,
        .persistence = Pers::None,
        .default_str = "1",
    },
    {
        .id = "show_hud_status",
        .label = "Show health/armor",
        .tooltip = "Show health and armor.",
        .category = Cat::Hud,
        .subcategory = "Core",
        .widget = Wid::Toggle,
        .access = PS_BOOL(show_hud_status, true),
        .flags = SF_HIDDEN | SF_NEEDS_LOCAL_PLAYER,
        .persistence = Pers::None,
        .default_str = "1",
    },
    {
        .id = "show_hud_messages",
        .label = "Show HUD messages",
        .tooltip = "Show HUD text messages.",
        .category = Cat::Hud,
        .subcategory = "Core",
        .widget = Wid::Toggle,
        .access = PS_BOOL(show_hud_messages, true),
        .flags = SF_HIDDEN | SF_NEEDS_LOCAL_PLAYER,
        .persistence = Pers::None,
        .default_str = "1",
    },
    {
        .id = "hud_disabled",
        .label = "Hide HUD (session)",
        .tooltip = "Session-only HUD switch used by the cl_hud command.",
        .category = Cat::Hud,
        .subcategory = "Core",
        .widget = Wid::Toggle,
        .access = AccFnBool{[](rf::Player*) { return static_cast<bool>(rf::hud_disabled); },
            [](rf::Player*, bool v) { rf::hud_disabled = v; }},
        .flags = SF_HIDDEN,
        .persistence = Pers::None,
        .console_cmd = "cl_hud",
        .default_str = "0",
    },
    {
        .id = "fps_counter",
        .key = "ShowFPS",
        .label = "FPS counter",
        .tooltip = "Show the frames-per-second counter.",
        .category = Cat::Hud,
        .subcategory = "Core",
        .widget = Wid::Toggle,
        .access = AccBool{&AGS::fps_counter},
        .console_cmd = "ui_show_fps",
    },
    {
        .id = "fps_counter_average_ms",
        .key = "FPSCounterAverageMs",
        .label = "FPS averaging window",
        .tooltip = "How long the FPS counter averages over.",
        .category = Cat::Hud,
        .subcategory = "Core",
        .widget = Wid::Stepper,
        .access = AccInt{&AGS::fps_counter_average_ms, &AGS::set_fps_counter_average_ms,
            AGS::min_fps_counter_average_ms, AGS::max_fps_counter_average_ms},
        .flags = SF_ADVANCED,
        .console_cmd = "ui_fpsavg",
        .ui_step = 100.0f,
        .ui_suffix = " ms",
        .ui_zero_label = "Per frame",
        .sub_option_shown = [] { return g_alpine_game_config.fps_counter; },
    },
    {
        .id = "speed_display",
        .key = "ShowSpeed",
        .label = "Speed display",
        .tooltip = "Show your movement speed.",
        .category = Cat::Hud,
        .subcategory = "Core",
        .widget = Wid::Toggle,
        .access = AccBool{&AGS::speed_display},
        .console_cmd = "ui_show_speed",
    },
    {
        .id = "ping_display",
        .key = "ShowPing",
        .label = "Ping display",
        .tooltip = "Show your ping to the server.",
        .category = Cat::Hud,
        .subcategory = "Core",
        .widget = Wid::Toggle,
        .access = AccBool{&AGS::ping_display},
        .flags = SF_MP_ONLY,
        .console_cmd = "ui_show_ping",
    },
    {
        .id = "netmeter_display",
        .key = "ShowNetMeter",
        .label = "Net meter",
        .tooltip = "Show connection stats like update rate, jitter and bandwidth.",
        .category = Cat::Hud,
        .subcategory = "Core",
        .widget = Wid::Toggle,
        .access = AccBool{&AGS::netmeter_display},
        .flags = SF_MP_ONLY | SF_ADVANCED,
        .console_cmd = "ui_show_netmeter",
    },
    {
        .id = "real_armor_values",
        .key = "RealArmorValues",
        .label = "Real armor values",
        .tooltip = "Show armor as the damage it absorbs (twice the stock number).",
        .category = Cat::Hud,
        .subcategory = "Core",
        .widget = Wid::Toggle,
        .access = AccBool{&AGS::real_armor_values},
        .flags = SF_ADVANCED,
        .console_cmd = "ui_realarmor",
    },
    {
        .id = "damage_flash",
        .key = "DamageScreenFlash",
        .label = "Damage feedback",
        .tooltip = "How damage is shown. Edge vignette needs Direct3D 11.",
        .category = Cat::Hud,
        .subcategory = "Core",
        .widget = Wid::Enum,
        .access = AccInt{&AGS::damage_flash, &AGS::set_damage_flash, AGS::min_damage_flash, AGS::max_damage_flash},
        ENUM_LABELS(labels_damage_flash),
        .enum_offered = damage_flash_offered,
        .console_cmd = "cl_damageflash",
    },
    {
        .id = "hide_disabled_fall_damage_feedback",
        .key = "HideDisabledFallDamageFeedback",
        .label = "Hide no-damage falls",
        .tooltip = "Skip fall damage hit indicators and screen shake when the server has fall damage disabled.",
        .category = Cat::Hud,
        .subcategory = "Core",
        .widget = Wid::Toggle,
        .access = AccBool{&AGS::hide_disabled_fall_damage_feedback},
        .flags = SF_MP_ONLY | SF_ADVANCED,
        .console_cmd = "cl_hidenofalldamage",
    },
    {
        .id = "death_bars",
        .key = "DeathBars",
        .label = "Death bars",
        .tooltip = "Red bars at the top and bottom of the screen while dead.",
        .category = Cat::Hud,
        .subcategory = "Core",
        .widget = Wid::Toggle,
        .access = AccBool{&AGS::death_bars},
        .flags = SF_MP_ONLY | SF_ADVANCED,
        .console_cmd = "mp_deathbars",
    },
    {
        .id = "display_target_player_names",
        .key = "ShowPlayerNames",
        .label = "Target names",
        .tooltip = "Show the name of the player under your crosshair.",
        .category = Cat::Hud,
        .subcategory = "Core",
        .widget = Wid::Toggle,
        .access = AccBool{&AGS::display_target_player_names},
        .flags = SF_MP_ONLY,
        .console_cmd = "ui_playernames",
    },
    {
        .id = "show_awards",
        .key = "ShowAwards",
        .label = "Award pop-ups",
        .tooltip = "Show a pop-up for each award you earn in multiplayer.",
        .category = Cat::Hud,
        .subcategory = "Core",
        .widget = Wid::Toggle,
        .access = AccBool{&AGS::show_awards},
        .flags = SF_MP_ONLY,
        .console_cmd = "cl_awards",
    },
    {
        .id = "show_gametype_help",
        .key = "ShowGametypeHelp",
        .label = "Game type tips",
        .tooltip = "Show a game type tip when you spawn.",
        .category = Cat::Hud,
        .subcategory = "Core",
        .widget = Wid::Toggle,
        .access = AccBool{&AGS::show_gametype_help},
        .flags = SF_MP_ONLY | SF_ADVANCED,
        .console_cmd = "ui_gametype_help",
    },
    {
        .id = "input_prompt_override",
        .key = "InputPromptMode",
        .label = "Input prompts",
        .tooltip = "Whether prompts show controller or keyboard/mouse glyphs on-screen. Auto detects the last device used.",
        .category = Cat::Hud,
        .subcategory = "Input Prompts",
        .widget = Wid::Enum,
        .access = AccInt{&AGS::input_prompt_override, nullptr, 0, 2},
        .apply = hud_mark_bindings_dirty,
        ENUM_LABELS(labels_input_prompts),
        .console_cmd = "input_prompts",
    },
    {
        .id = "gamepad_icon_override",
        .key = "GamepadIconOverride",
        .label = "Controller glyphs",
        .tooltip = "What type of Controller glyph styles should be shown on-screen.",
        .category = Cat::Hud,
        .subcategory = "Input Prompts",
        .widget = Wid::Enum,
        .access = AccInt{&AGS::gamepad_icon_override, nullptr, 0, 9},
        .apply = hud_mark_bindings_dirty,
        ENUM_LABELS(labels_gamepad_icons),
        .console_cmd = "gamepad_prompts",
    },
    {
        .id = "verbose_time_left_display",
        .key = "VerboseTimer",
        .label = "Verbose timer",
        .tooltip = "Show \"Time Left:\" before the match timer.",
        .category = Cat::Hud,
        .subcategory = "Timers",
        .widget = Wid::Toggle,
        .access = AccBool{&AGS::verbose_time_left_display},
        .flags = SF_MP_ONLY | SF_APPLY_ON_LOAD | SF_ADVANCED,
        .apply = build_time_left_string_format,
        .console_cmd = "ui_verbosetimer",
    },
    {
        .id = "show_run_timer",
        .key = "ShowRunTimer",
        .label = "RUN timer",
        .tooltip = "Show the RUN game type timer.",
        .category = Cat::Hud,
        .subcategory = "Timers",
        .widget = Wid::Toggle,
        .access = AccBool{&AGS::show_run_timer},
        .flags = SF_MP_ONLY,
        .console_cmd = "ui_runtimer",
    },
    {
        .id = "multi_timer_color",
        .key = "MultiTimerColor",
        .label = "Map timer color",
        .tooltip = "Color of the map timer.",
        .category = Cat::Hud,
        .subcategory = "Timers",
        .widget = Wid::OptionalColor,
        .access = AccOptColor{&AGS::multi_timer_color_override},
        .flags = SF_MP_ONLY,
        .apply = multi_hud_update_timer_color,
        .console_cmd = "ui_color_multi_timer",
    },
    {
        .id = "show_crosshair",
        .key = "ShowCrosshair",
        .label = "Show crosshair",
        .tooltip = "Draw the crosshair in the center of the screen.",
        .category = Cat::Hud,
        .subcategory = "Crosshair",
        .widget = Wid::Toggle,
        .access = PS_BOOL(show_crosshair, true),
        .flags = SF_NEEDS_LOCAL_PLAYER,
        .default_str = "1",
    },
    {
        .id = "reticle_scale",
        .key = "ReticleScale",
        .label = "Crosshair size",
        .tooltip = "Size multiplier for stock and mod crosshairs, not custom ones.",
        .category = Cat::Hud,
        .subcategory = "Crosshair",
        .widget = Wid::OptionalScale,
        .access = AccOptFloat{&AGS::reticle_scale, &AGS::set_reticle_scale, &AGS::clear_reticle_scale},
        .console_cmd = "ui_scale_reticle",
        .sub_option_shown = crosshair_shown,
    },
    {
        .id = "reticle_editor",
        .label = "Custom crosshairs",
        .tooltip = "Build crosshairs from shapes, for all weapons or per weapon.",
        .category = Cat::Hud,
        .subcategory = "Crosshair",
        .widget = Wid::Enum,
        .access = AccFnBool{
            [](rf::Player*) { return reticles_customized(); },
            [](rf::Player*, bool v) {
                // Only a reset writes this row; it keeps the saved crosshairs.
                if (!v) {
                    g_alpine_game_config.reset_reticles();
                }
            }},
        .persistence = Pers::None,
        // Search terms for the commands the editor stands in for.
        .console_cmd = "ui_reticle_* ui_color_reticle*",
        .default_str = "0",
        .sub_option_shown = crosshair_shown,
    },
    {
        .id = "reticle_color",
        .key = "ReticleColor",
        .label = "Crosshair color",
        .tooltip = "Tint for the crosshair.",
        .category = Cat::Hud,
        .subcategory = "Crosshair",
        .widget = Wid::OptionalColor,
        .access = AccOptColor{&AGS::reticle_color_override},
        .flags = SF_HIDDEN,
    },
    {
        .id = "reticle_locked_color",
        .key = "ReticleLockedColor",
        .label = "Locked crosshair color",
        .tooltip = "Crosshair color when locked on a target.",
        .category = Cat::Hud,
        .subcategory = "Crosshair",
        .widget = Wid::OptionalColor,
        .access = AccOptColor{&AGS::reticle_locked_color_override},
        .flags = SF_SP_ONLY | SF_HIDDEN,
    },
    {
        .id = "colorize_custom_reticles",
        .key = "ColorizeCustomReticles",
        .label = "Tint mod crosshairs",
        .tooltip = "Also tint mod-supplied crosshair textures.",
        .category = Cat::Hud,
        .subcategory = "Crosshair",
        .widget = Wid::Toggle,
        .access = AccBool{&AGS::colorize_custom_reticles},
        .flags = SF_ADVANCED,
        .console_cmd = "ui_colorize_custom_reticles",
        .sub_option_shown = crosshair_shown,
    },
    {
        .id = "crit_reticle_flash",
        .key = "CritReticleFlash",
        .label = "Crit crosshair flash",
        .tooltip = "Flash the crosshair on critical hits.",
        .category = Cat::Hud,
        .subcategory = "Crosshair",
        .widget = Wid::Toggle,
        .access = AccBool{&AGS::crit_reticle_flash},
        .flags = SF_MP_ONLY | SF_ADVANCED,
        .console_cmd = "mp_crit_flash",
    },
    {
        .id = "reticle_weapon_show",
        .label = "Show crosshair",
        .tooltip = "Draw a crosshair for this weapon. Default follows the stock game.",
        .category = Cat::Hud,
        .subcategory = "Crosshair",
        .widget = Wid::Toggle,
        .access = AccFnBool{
            [](rf::Player*) { return reticle_shown_for_slot(g_reticle_menu_slot); },
            [](rf::Player*, bool v) { reticle_set_shown(g_reticle_menu_slot, v); }},
        .flags = SF_HIDDEN | SF_BESPOKE_INI,
        .default_fn = [] { return reticle_has_bitmap(g_reticle_menu_slot) ? "1" : "0"; },
    },
    {
        .id = "reticle_weapon_override",
        .label = "Own crosshair",
        .tooltip = "Give this weapon its own crosshair instead of the All weapons one.",
        .category = Cat::Hud,
        .subcategory = "Crosshair",
        .widget = Wid::Toggle,
        .access = AccFnBool{
            [](rf::Player*) {
                const std::string_view name = menu_reticle_weapon();
                return !name.empty() && g_alpine_game_config.weapon_reticles.contains(name);
            },
            [](rf::Player*, bool v) {
                const std::string_view name = menu_reticle_weapon();
                if (name.empty()) {
                    return;
                }
                if (v) {
                    menu_reticle_edit();
                }
                else {
                    g_alpine_game_config.weapon_reticles.erase(std::string{name});
                }
            }},
        .flags = SF_HIDDEN | SF_BESPOKE_INI,
        .default_str = "0",
    },
    RETICLE_BIT_ROW(style, reticle_shape_dot, "reticle_shape_dot", "Dot", "A filled square at the center.", nullptr),
    RETICLE_INT_ROW(dot_size, "reticle_dot_size", "Size", "Width of the dot.", " px", nullptr,
                    [] { return menu_reticle_shape_on(reticle_shape_dot); }),
    RETICLE_BIT_ROW(style, reticle_shape_cross, "reticle_shape_cross", "Cross", "Four arms around the center.",
                    nullptr),
    RETICLE_INT_ROW(cross_length, "reticle_cross_length", "Arm length", "Length of each arm.", " px", nullptr,
                    [] { return menu_reticle_shape_on(reticle_shape_cross); }),
    RETICLE_INT_ROW(cross_gap, "reticle_cross_gap", "Center gap",
                    "Space between the center and each arm. 0 joins the arms.", " px", nullptr,
                    [] { return menu_reticle_shape_on(reticle_shape_cross); }),
    RETICLE_INT_ROW(cross_thickness, "reticle_cross_thickness", "Thickness", "Width of each arm.", " px", nullptr,
                    [] { return menu_reticle_shape_on(reticle_shape_cross); }),
    RETICLE_BIT_ROW(style, reticle_shape_square, "reticle_shape_square", "Square",
                    "A square outline around the center.", nullptr),
    RETICLE_INT_ROW(square_size, "reticle_square_size", "Size",
                    "Distance from the center to each side.", " px", nullptr,
                    [] { return menu_reticle_shape_on(reticle_shape_square); }),
    RETICLE_INT_ROW(square_thickness, "reticle_square_thickness", "Thickness",
                    "Line width of the square.", " px", nullptr,
                    [] { return menu_reticle_shape_on(reticle_shape_square); }),
    RETICLE_INT_ROW(square_angle, "reticle_square_angle", "Rotation",
                    "Clockwise turn of the square. 45 makes a diamond.", " deg", nullptr,
                    [] { return menu_reticle_shape_on(reticle_shape_square); }),
    RETICLE_BIT_ROW(style, reticle_shape_circle, "reticle_shape_circle", "Circle", "A ring around the center.",
                    nullptr),
    RETICLE_INT_ROW(circle_size, "reticle_circle_size", "Radius",
                    "Distance from the center to the ring.", " px", nullptr,
                    [] { return menu_reticle_shape_on(reticle_shape_circle); }),
    RETICLE_INT_ROW(circle_thickness, "reticle_circle_thickness", "Thickness",
                    "Line width of the ring.", " px", nullptr,
                    [] { return menu_reticle_shape_on(reticle_shape_circle); }),
    RETICLE_BIT_ROW(style, reticle_shape_triangle, "reticle_shape_triangle", "Triangle",
                    "A triangle outline around the center.", nullptr),
    RETICLE_INT_ROW(triangle_size, "reticle_triangle_size", "Size",
                    "Distance from the center to each tip.", " px", nullptr,
                    [] { return menu_reticle_shape_on(reticle_shape_triangle); }),
    RETICLE_INT_ROW(triangle_thickness, "reticle_triangle_thickness", "Thickness",
                    "Line width of the triangle.", " px", nullptr,
                    [] { return menu_reticle_shape_on(reticle_shape_triangle); }),
    RETICLE_INT_ROW(triangle_angle, "reticle_triangle_angle", "Rotation",
                    "Clockwise turn of the triangle. 0 points a tip up.", " deg", nullptr,
                    [] { return menu_reticle_shape_on(reticle_shape_triangle); }),
    RETICLE_COLOR_ROW(false, "reticle_target_color", "Normal", "Crosshair color. Reset for the stock green.", SF_NONE),
    RETICLE_COLOR_ROW(true, "reticle_target_locked_color", "Locked on",
                      "Color while locked on a target. Reset for the stock red.", SF_SP_ONLY),
    RETICLE_INT_ROW(outline, "reticle_outline", "Outline thickness",
                    "Border around the shapes, so they show on any background.", " px", "Off", nullptr),
    {
        .id = "reticle_outline_color",
        .label = "Color",
        .tooltip = "Color of the outline.",
        .category = Cat::Hud,
        .subcategory = "Crosshair",
        .widget = Wid::Color,
        .access = AccFnOptColor{
            [](rf::Player*) { return std::optional{menu_reticle_view().outline_color}; },
            [](rf::Player*, std::optional<uint32_t> v) {
                menu_reticle_edit().outline_color = v.value_or(ReticleConfig::default_outline_color);
            }},
        .flags = SF_HIDDEN | SF_BESPOKE_INI,
        .default_str = "000000",
        .sub_option_shown = [] { return menu_reticle_view().outline > 0; },
    },
    RETICLE_BIT_ROW(outline_shapes, reticle_shape_dot, "reticle_outline_dot", "Dot", "Outline the dot.",
                    [] { return menu_reticle_outline_shape_shown(reticle_shape_dot); }),
    RETICLE_BIT_ROW(outline_shapes, reticle_shape_cross, "reticle_outline_cross", "Cross", "Outline the cross.",
                    [] { return menu_reticle_outline_shape_shown(reticle_shape_cross); }),
    RETICLE_BIT_ROW(outline_shapes, reticle_shape_square, "reticle_outline_square", "Square", "Outline the square.",
                    [] { return menu_reticle_outline_shape_shown(reticle_shape_square); }),
    RETICLE_BIT_ROW(outline_shapes, reticle_shape_circle, "reticle_outline_circle", "Circle", "Outline the circle.",
                    [] { return menu_reticle_outline_shape_shown(reticle_shape_circle); }),
    RETICLE_BIT_ROW(outline_shapes, reticle_shape_triangle, "reticle_outline_triangle", "Triangle",
                    "Outline the triangle.", [] { return menu_reticle_outline_shape_shown(reticle_shape_triangle); }),
    {
        .id = "sniper_scope_color",
        .key = "SniperScopeColor",
        .label = "Sniper scope tint",
        .tooltip = "Tint of the Sniper Rifle scope overlay.",
        .category = Cat::Hud,
        .subcategory = "Weapons",
        .widget = Wid::OptionalColor,
        .access = AccOptColor{&AGS::sniper_scope_color_override},
        .console_cmd = "ui_color_sniper_scope",
    },
    {
        .id = "precision_scope_color",
        .key = "PrecisionScopeColor",
        .label = "Precision scope tint",
        .tooltip = "Tint of the Precision Rifle scope.",
        .category = Cat::Hud,
        .subcategory = "Weapons",
        .widget = Wid::OptionalColor,
        .access = AccOptColor{&AGS::precision_scope_color_override},
        .console_cmd = "ui_color_precision_scope",
    },
    {
        .id = "rail_scope_color",
        .key = "RailScopeColor",
        .label = "Rail scanner tint",
        .tooltip = "Tint of the Rail Driver scanner.",
        .category = Cat::Hud,
        .subcategory = "Weapons",
        .widget = Wid::OptionalColor,
        .access = AccOptColor{&AGS::rail_scope_color_override},
        .console_cmd = "ui_color_rail_scope",
    },
    {
        .id = "thermal_entity_color",
        .key = "ThermalEntityColor",
        .label = "Thermal view color",
        .tooltip = "Color of characters in the Rail Driver thermal view.",
        .category = Cat::Hud,
        .subcategory = "Weapons",
        .widget = Wid::OptionalColor,
        .access = AccOptColor{&AGS::thermal_entity_color_override},
        .flags = SF_D3D11_ONLY,
        .console_cmd = "ui_color_thermal",
    },
    {
        .id = "scope_glass",
        .key = "ScopeGlass",
        .label = "Scope lens effect",
        .tooltip = "Lens distortion, color fringing and vignetting seen through rifle scopes.",
        .category = Cat::Hud,
        .subcategory = "Weapons",
        .widget = Wid::Enum,
        .access = AccInt{&AGS::scope_glass, &AGS::set_scope_glass, AGS::min_scope_glass, AGS::max_scope_glass},
        .flags = SF_D3D11_ONLY,
        ENUM_LABELS(labels_scope_glass),
        .console_cmd = "r_scopeglass",
    },
    {
        .id = "ar_ammo_digit_color",
        .key = "ArAmmoColor",
        .label = "AR ammo digit color",
        .tooltip = "Color of the Assault Rifle ammo digits.",
        .category = Cat::Hud,
        .subcategory = "Weapons",
        .widget = Wid::OptionalColor,
        .access = AccOptColor{&AGS::ar_ammo_digit_color_override},
        .flags = SF_ADVANCED,
        .console_cmd = "ui_color_ar_ammo",
    },
    {
        .id = "minimap",
        .key = "ShowMinimap",
        .label = "Minimap",
        .tooltip = "Show the minimap on multiplayer levels that provide one.",
        .category = Cat::Hud,
        .subcategory = "Minimap",
        .widget = Wid::Toggle,
        .access = AccBool{&AGS::minimap},
        .console_cmd = "cl_minimap",
    },
    {
        .id = "minimap_rotate",
        .key = "MinimapRotate",
        .label = "Rotate with player",
        .tooltip = "Turn the minimap with your heading instead of keeping north up.",
        .category = Cat::Hud,
        .subcategory = "Minimap",
        .widget = Wid::Toggle,
        .access = AccBool{&AGS::minimap_rotate},
        .console_cmd = "cl_minimap_rotate",
        .sub_option_shown = minimap_shown,
    },
    {
        .id = "minimap_labels",
        .key = "MinimapLabels",
        .label = "Control point names",
        .tooltip = "Show control point names on the minimap.",
        .category = Cat::Hud,
        .subcategory = "Minimap",
        .widget = Wid::Toggle,
        .access = AccBool{&AGS::minimap_labels},
        .console_cmd = "cl_minimap_labels",
        .sub_option_shown = minimap_shown,
    },
    {
        .id = "minimap_size",
        .key = "MinimapSize",
        .label = "Minimap size",
        .tooltip = "Size of the minimap panel; scaled up with the big HUD.",
        .category = Cat::Hud,
        .subcategory = "Minimap",
        .widget = Wid::Slider,
        .access = AccFloat{&AGS::minimap_size, &AGS::set_minimap_size, AGS::min_minimap_size, AGS::max_minimap_size},
        .console_cmd = "cl_minimap_size",
        .ui_min = AGS::min_minimap_size,
        .ui_max = AGS::max_minimap_size,
        .ui_step = 10.0f,
        .ui_decimals = 0,
        .sub_option_shown = minimap_shown,
    },
    {
        .id = "minimap_zoom",
        .key = "MinimapZoom",
        .label = "Minimap view area",
        .tooltip = "Share of the level shown across the minimap; lower values zoom in.",
        .category = Cat::Hud,
        .subcategory = "Minimap",
        .widget = Wid::Slider,
        .access = AccFloat{&AGS::minimap_zoom, &AGS::set_minimap_zoom, AGS::min_minimap_zoom, AGS::max_minimap_zoom},
        .console_cmd = "cl_minimap_zoom",
        .ui_min = AGS::min_minimap_zoom,
        .ui_max = AGS::max_minimap_zoom,
        .ui_step = 0.05f,
        .ui_display_scale = 100.0f,
        .ui_decimals = 0,
        .ui_suffix = "%",
        .sub_option_shown = minimap_shown,
    },
    {
        .id = "world_hud_damage_numbers",
        .key = "WorldHUDDamageNumbers",
        .label = "Hit numbers",
        .tooltip = "Show damage numbers when you hit players.",
        .category = Cat::Hud,
        .subcategory = "Damage numbers",
        .widget = Wid::Toggle,
        .access = AccBool{&AGS::world_hud_damage_numbers},
        .flags = SF_MP_ONLY,
        .console_cmd = "cl_wh_hitnumbers",
    },
    {
        .id = "world_hud_alt_damage_indicators",
        .key = "WorldHUDAltDamageIndicators",
        .label = "Per-hit damage numbers",
        .tooltip = "Show each hit separately instead of a running total.",
        .category = Cat::Hud,
        .subcategory = "Damage numbers",
        .widget = Wid::Toggle,
        .access = AccBool{&AGS::world_hud_alt_damage_indicators},
        .flags = SF_MP_ONLY,
        .console_cmd = "cl_wh_altdmgindicators",
        .sub_option_shown = damage_numbers_shown,
    },
    {
        .id = "world_hud_damage_text_scale",
        .key = "DamageNotifyTextScale",
        .label = "Damage number size",
        .tooltip = "Size of damage numbers.",
        .category = Cat::Hud,
        .subcategory = "Damage numbers",
        .widget = Wid::OptionalScale,
        .access = AccOptFloat{&AGS::world_hud_damage_text_scale, &AGS::set_world_hud_damage_text_scale,
            &AGS::clear_world_hud_damage_text_scale},
        .flags = SF_MP_ONLY,
        .console_cmd = "ui_scale_damage_notify",
        .sub_option_shown = damage_numbers_shown,
    },
    {
        .id = "damage_notify_color",
        .key = "DamageNotifyColor",
        .label = "Damage number color",
        .tooltip = "Color of the damage numbers shown when you hit someone.",
        .category = Cat::Hud,
        .subcategory = "Damage numbers",
        .widget = Wid::OptionalColor,
        .access = AccOptColor{&AGS::damage_notify_color_override},
        .flags = SF_MP_ONLY,
        .console_cmd = "ui_color_damage_notify",
        .sub_option_shown = damage_numbers_shown,
    },
    {
        .id = "world_hud_team_player_labels",
        .key = "WorldHUDTeamLabels",
        .label = "Teammate labels",
        .tooltip = "Show name labels over teammates.",
        .category = Cat::Hud,
        .subcategory = "Player labels",
        .widget = Wid::Toggle,
        .access = AccBool{&AGS::world_hud_team_player_labels},
        .flags = SF_MP_ONLY,
        .console_cmd = "cl_wh_teamplayerlabels",
    },
    {
        .id = "teammate_label_color",
        .key = "TeammateLabelColor",
        .label = "Teammate label color",
        .tooltip = "Color of the name labels over teammates.",
        .category = Cat::Hud,
        .subcategory = "Player labels",
        .widget = Wid::OptionalColor,
        .access = AccOptColor{&AGS::teammate_label_color_override},
        .flags = SF_MP_ONLY,
        .console_cmd = "ui_color_team_label",
        .sub_option_shown = [] { return g_alpine_game_config.world_hud_team_player_labels; },
    },
    {
        .id = "world_hud_label_text_scale",
        .key = "TeammateLabelTextScale",
        .label = "Player label size",
        .tooltip = "Size of player name labels.",
        .category = Cat::Hud,
        .subcategory = "Player labels",
        .widget = Wid::OptionalScale,
        .access = AccOptFloat{&AGS::world_hud_label_text_scale, &AGS::set_world_hud_label_text_scale,
            &AGS::clear_world_hud_label_text_scale},
        .flags = SF_MP_ONLY,
        .console_cmd = "ui_scale_player_label",
    },
    {
        .id = "show_location_pings",
        .key = "ShowLocationPings",
        .label = "Location pings",
        .tooltip = "Show and allow location pings.",
        .category = Cat::Hud,
        .subcategory = "Location pings",
        .widget = Wid::Toggle,
        .access = AccBool{&AGS::show_location_pings},
        .flags = SF_MP_ONLY,
        .console_cmd = "cl_locationpings",
    },
    {
        .id = "world_hud_ping_label_text_scale",
        .key = "PingLabelTextScale",
        .label = "Ping label size",
        .tooltip = "Size of location ping labels.",
        .category = Cat::Hud,
        .subcategory = "Location pings",
        .widget = Wid::OptionalScale,
        .access = AccOptFloat{&AGS::world_hud_ping_label_text_scale, &AGS::set_world_hud_ping_label_text_scale,
            &AGS::clear_world_hud_ping_label_text_scale},
        .flags = SF_MP_ONLY,
        .console_cmd = "ui_scale_ping_label",
        .sub_option_shown = location_pings_shown,
    },
    {
        .id = "location_ping_color",
        .key = "LocationPingColor",
        .label = "Location ping color",
        .tooltip = "Color of location ping markers.",
        .category = Cat::Hud,
        .subcategory = "Location pings",
        .widget = Wid::OptionalColor,
        .access = AccOptColor{&AGS::location_ping_color_override},
        .flags = SF_MP_ONLY,
        .console_cmd = "ui_color_location_ping",
        .sub_option_shown = location_pings_shown,
    },
    {
        .id = "world_hud_ctf_icons",
        .key = "WorldHUDObjIcons",
        .label = "Flag markers",
        .tooltip = "Show flag markers in the world.",
        .category = Cat::Hud,
        .subcategory = "Objectives",
        .widget = Wid::Toggle,
        .access = AccBool{&AGS::world_hud_ctf_icons},
        .flags = SF_MP_ONLY,
        .console_cmd = "cl_wh_ctf",
    },
    {
        .id = "world_hud_flag_overdraw",
        .key = "WorldHUDFlagOverdraw",
        .label = "Flag markers through walls",
        .tooltip = "Draw flag markers through walls.",
        .category = Cat::Hud,
        .subcategory = "Objectives",
        .widget = Wid::Toggle,
        .access = AccBool{&AGS::world_hud_flag_overdraw},
        .flags = SF_MP_ONLY,
        .console_cmd = "cl_wh_flagoverdraw",
        .sub_option_shown = [] { return g_alpine_game_config.world_hud_ctf_icons; },
    },
    {
        .id = "world_hud_hill_overdraw",
        .key = "WorldHUDHillOverdraw",
        .label = "Point markers through walls",
        .tooltip = "Draw control point markers through walls.",
        .category = Cat::Hud,
        .subcategory = "Objectives",
        .widget = Wid::Toggle,
        .access = AccBool{&AGS::world_hud_hill_overdraw},
        .flags = SF_MP_ONLY,
        .console_cmd = "cl_wh_cpoverdraw",
    },
    {
        .id = "world_hud_cp_medallions",
        .key = "WorldHUDCPMedallions",
        .label = "Control point medallions",
        .tooltip = "Show control points as spinning team medallions instead of sprites.",
        .category = Cat::Hud,
        .subcategory = "Objectives",
        .widget = Wid::Toggle,
        .access = AccBool{&AGS::world_hud_cp_medallions},
        .flags = SF_MP_ONLY,
        .console_cmd = "cl_wh_cpmedallions",
    },
    {
        .id = "world_hud_cp_role_text",
        .key = "WorldHUDCPRoleText",
        .label = "Attack/Defend text on points",
        .tooltip = "Show Attack or Defend over control point medallions in Revolt and Escalation.",
        .category = Cat::Hud,
        .subcategory = "Objectives",
        .widget = Wid::Toggle,
        .access = AccBool{&AGS::world_hud_cp_role_text},
        .flags = SF_MP_ONLY,
        .console_cmd = "cl_wh_cproletext",
        .sub_option_shown = [] { return g_alpine_game_config.world_hud_cp_medallions; },
    },
    {
        .id = "world_hud_payload_tethers",
        .key = "WorldHUDPayloadTethers",
        .label = "Payload cart beams",
        .tooltip = "Draw beams from the players pushing the Payload cart.",
        .category = Cat::Hud,
        .subcategory = "Objectives",
        .widget = Wid::Toggle,
        .access = AccBool{&AGS::world_hud_payload_tethers},
        .flags = SF_MP_ONLY,
        .console_cmd = "cl_wh_tethers",
    },
    {
        .id = "world_hud_payload_track_pulse",
        .key = "WorldHUDPayloadTrackPulse",
        .label = "Payload track pulses",
        .tooltip = "Run glowing pulses along the Payload track from the cart to its end.",
        .category = Cat::Hud,
        .subcategory = "Objectives",
        .widget = Wid::Toggle,
        .access = AccBool{&AGS::world_hud_payload_track_pulse},
        .flags = SF_MP_ONLY,
        .console_cmd = "cl_wh_trackpulse",
    },
    {
        .id = "world_hud_payload_push_zone",
        .key = "WorldHUDPayloadPushZone",
        .label = "Payload push zone ring",
        .tooltip = "Show the ring around the Payload cart where players push it.",
        .category = Cat::Hud,
        .subcategory = "Objectives",
        .widget = Wid::Toggle,
        .access = AccBool{&AGS::world_hud_payload_push_zone},
        .flags = SF_MP_ONLY,
        .console_cmd = "cl_wh_pushzone",
    },
    {
        .id = "world_hud_payload_cart_status",
        .key = "WorldHUDPayloadCartStatus",
        .label = "Payload cart status text",
        .tooltip = "Show the Payload cart's status over it, such as its pushers or countdown.",
        .category = Cat::Hud,
        .subcategory = "Objectives",
        .widget = Wid::Toggle,
        .access = AccBool{&AGS::world_hud_payload_cart_status},
        .flags = SF_MP_ONLY,
        .console_cmd = "cl_wh_cartstatus",
    },
    {
        .id = "world_hud_route_arrows",
        .key = "WorldHUDRouteArrows",
        .label = "Spawn route arrows",
        .tooltip = "Arrows from your spawn toward the objective in Payload, KOTH and other objective modes.",
        .category = Cat::Hud,
        .subcategory = "Objectives",
        .widget = Wid::Toggle,
        .access = AccBool{&AGS::world_hud_route_arrows},
        .flags = SF_MP_ONLY,
        .apply = waypoints_on_route_arrows_toggled,
        .console_cmd = "cl_wh_routearrows",
    },
    {
        .id = "world_hud_route_arrow_time",
        .key = "WorldHUDRouteArrowTime",
        .label = "Spawn route arrow time",
        .tooltip = "How long each spawn route arrow stays before it is reeled in.",
        .category = Cat::Hud,
        .subcategory = "Objectives",
        .widget = Wid::Slider,
        .access = AccFloat{&AGS::world_hud_route_arrow_time, &AGS::set_world_hud_route_arrow_time,
            AGS::min_world_hud_route_arrow_time, AGS::max_world_hud_route_arrow_time},
        .flags = SF_MP_ONLY,
        .console_cmd = "cl_wh_routearrows_time",
        .ui_min = AGS::min_world_hud_route_arrow_time,
        .ui_max = AGS::max_world_hud_route_arrow_time,
        .ui_step = 0.5f,
        .ui_decimals = 1,
        .ui_suffix = " s",
        .sub_option_shown = [] { return g_alpine_game_config.world_hud_route_arrows; },
    },
    {
        .id = "world_hud_countdown_text_scale",
        .key = "ObjectiveCountdownTextScale",
        .label = "Objective countdown size",
        .tooltip = "Size of the countdowns over dropped bags, flags and capture zones.",
        .category = Cat::Hud,
        .subcategory = "Objectives",
        .widget = Wid::OptionalScale,
        .access = AccOptFloat{&AGS::world_hud_countdown_text_scale, &AGS::set_world_hud_countdown_text_scale,
            &AGS::clear_world_hud_countdown_text_scale},
        .flags = SF_MP_ONLY,
        .console_cmd = "ui_scale_objective_countdown",
    },
    {
        .id = "control_point_outline_height_scale",
        .key = "CPOutlineHeightScale",
        .label = "Control point ring height",
        .tooltip = "Height of the rings marking control points.",
        .category = Cat::Hud,
        .subcategory = "Objectives",
        .widget = Wid::Slider,
        .access = AccFloat{&AGS::control_point_outline_height_scale, &AGS::set_control_point_outline_height_scale, 0.0f,
            AGS::max_control_point_height_scale},
        .flags = SF_MP_ONLY | SF_ADVANCED,
        .console_cmd = "cl_outlineheightscale",
        .ui_min = 0.0f,
        .ui_max = 20.0f,
        .ui_step = 0.5f,
        .ui_decimals = 1,
    },
    {
        .id = "control_point_outline_segments",
        .key = "CPOutlineSegments",
        .label = "Control point ring detail",
        .tooltip = "Number of segments in control point rings; more is smoother.",
        .category = Cat::Hud,
        .subcategory = "Objectives",
        .widget = Wid::Stepper,
        .access = AccInt{&AGS::control_point_outline_segments, &AGS::set_control_point_outline_segments,
            AGS::min_control_point_segments, AGS::max_control_point_segments},
        .flags = SF_MP_ONLY | SF_ADVANCED,
        .console_cmd = "cl_outlinesegments",
    },
    {
        .id = "control_point_column_segments",
        .key = "CPColumnSegments",
        .label = "Control point column detail",
        .tooltip = "Number of segments in control point light columns; more is smoother.",
        .category = Cat::Hud,
        .subcategory = "Objectives",
        .widget = Wid::Stepper,
        .access = AccInt{&AGS::control_point_column_segments, &AGS::set_control_point_column_segments,
            AGS::min_control_point_segments, AGS::max_control_point_segments},
        .flags = SF_MP_ONLY | SF_ADVANCED,
        .console_cmd = "cl_columnsegments",
    },
    {
        .id = "control_point_column_height_scale",
        .key = "CPColumnHeightScale",
        .label = "Control point column height",
        .tooltip = "Height of control point light columns.",
        .category = Cat::Hud,
        .subcategory = "Objectives",
        .widget = Wid::Slider,
        .access = AccFloat{&AGS::control_point_column_height_scale, &AGS::set_control_point_column_height_scale, 0.0f,
            AGS::max_control_point_height_scale},
        .flags = SF_MP_ONLY | SF_ADVANCED,
        .console_cmd = "cl_columnheightscale",
        .ui_min = 0.0f,
        .ui_max = 10.0f,
        .ui_step = 0.5f,
        .ui_decimals = 1,
    },
    {
        .id = "vehicle_respawn_markers",
        .key = "VehicleRespawnMarkers",
        .label = "Vehicle respawn markers",
        .tooltip = "Show vehicle factory respawn markers and their spawn cues.",
        .category = Cat::Hud,
        .subcategory = "Objectives",
        .widget = Wid::Toggle,
        .access = AccBool{&AGS::vehicle_respawn_markers},
        .flags = SF_MP_ONLY,
        .console_cmd = "cl_vehiclemarkers",
    },
    {
        .id = "vehicle_health_bars",
        .key = "VehicleHealthBars",
        .label = "Vehicle health bars",
        .tooltip = "Show health bars over damaged vehicles and turrets.",
        .category = Cat::Hud,
        .subcategory = "Objectives",
        .widget = Wid::Toggle,
        .access = AccBool{&AGS::vehicle_health_bars},
        .flags = SF_MP_ONLY,
        .console_cmd = "cl_vehiclehealthbars",
    },
    {
        .id = "show_mini_scoreboard_dm",
        .key = "ShowMiniScoreboardDM",
        .label = "DM mini scoreboard",
        .tooltip = "Show the mini scoreboard in deathmatch.",
        .category = Cat::Hud,
        .subcategory = "Scoreboard",
        .widget = Wid::Toggle,
        .access = AccBool{&AGS::show_mini_scoreboard_dm},
        .flags = SF_MP_ONLY,
        .console_cmd = "ui_minisb_dm",
    },
    {
        .id = "always_show_spectators",
        .key = "AlwaysShowSpectators",
        .label = "Always list spectators",
        .tooltip = "Always list the players spectating you, not only while the scoreboard is open.",
        .category = Cat::Hud,
        .subcategory = "Scoreboard",
        .widget = Wid::Toggle,
        .access = AccBool{&AGS::always_show_spectators},
        .flags = SF_MP_ONLY,
        .console_cmd = "ui_always_show_specators",
    },
    {
        .id = "scoreboard_anim",
        .key = "ScoreboardAnimations",
        .label = "Scoreboard animation",
        .tooltip = "Animate the scoreboard opening.",
        .category = Cat::Hud,
        .subcategory = "Scoreboard",
        .widget = Wid::Toggle,
        .access = AccBool{&AGS::scoreboard_anim},
        .flags = SF_MP_ONLY,
    },
    {
        .id = "scoreboard_on_death",
        .key = "ScoreboardOnDeath",
        .label = "Scoreboard when dead",
        .tooltip = "Show the scoreboard while you are dead.",
        .category = Cat::Hud,
        .subcategory = "Scoreboard",
        .widget = Wid::Toggle,
        .access = AccBool{&AGS::scoreboard_on_death},
        .flags = SF_MP_ONLY,
        .console_cmd = "ui_scoreboard_on_death",
    },
    {
        .id = "scoreboard_cursor",
        .key = "ScoreboardCursor",
        .label = "Scoreboard cursor",
        .tooltip = "Allow freeing the cursor on the scoreboard to hover over players and scroll the list.",
        .category = Cat::Hud,
        .subcategory = "Scoreboard",
        .widget = Wid::Toggle,
        .access = AccBool{&AGS::scoreboard_cursor},
        .flags = SF_MP_ONLY,
        .console_cmd = "ui_scoreboard_cursor",
    },
    {
        .id = "scoreboard_cursor_hint",
        .key = "ScoreboardCursorHint",
        .label = "Scoreboard cursor hint",
        .tooltip = "Show the hint text explaining how to free the scoreboard cursor.",
        .category = Cat::Hud,
        .subcategory = "Scoreboard",
        .widget = Wid::Toggle,
        .access = AccBool{&AGS::scoreboard_cursor_hint},
        .flags = SF_MP_ONLY | SF_ADVANCED,
        .console_cmd = "ui_scoreboard_cursor_hint",
        .sub_option_shown = [] { return g_alpine_game_config.scoreboard_cursor; },
    },
    {
        .id = "scoreboard_split_simple",
        .key = "SimpleScoreboardSplit",
        .label = "Simple group layout",
        .tooltip = "Show grouped scoreboard sections in a simplified layout.",
        .category = Cat::Hud,
        .subcategory = "Scoreboard",
        .widget = Wid::Toggle,
        .access = AccBool{&AGS::scoreboard_split_simple},
        .flags = SF_MP_ONLY | SF_ADVANCED,
        .console_cmd = "ui_scoreboard_simplesplit",
    },
    {
        .id = "scoreboard_split_spectators",
        .key = "ScoreboardSplitSpectators",
        .label = "Group spectators",
        .tooltip = "Group spectators separately on the scoreboard.",
        .category = Cat::Hud,
        .subcategory = "Scoreboard",
        .widget = Wid::Toggle,
        .access = AccBool{&AGS::scoreboard_split_spectators},
        .flags = SF_MP_ONLY | SF_ADVANCED,
        .console_cmd = "ui_scoreboard_split_spectators",
    },
    {
        .id = "scoreboard_split_bots",
        .key = "ScoreboardSplitBots",
        .label = "Group bots",
        .tooltip = "Group bots separately on the scoreboard.",
        .category = Cat::Hud,
        .subcategory = "Scoreboard",
        .widget = Wid::Toggle,
        .access = AccBool{&AGS::scoreboard_split_bots},
        .flags = SF_MP_ONLY | SF_ADVANCED,
        .console_cmd = "ui_scoreboard_split_bots",
    },
    {
        .id = "scoreboard_split_browsers",
        .key = "ScoreboardSplitBrowsers",
        .label = "Group browsers",
        .tooltip = "Group browser connections (watching without playing) separately on the scoreboard.",
        .category = Cat::Hud,
        .subcategory = "Scoreboard",
        .widget = Wid::Toggle,
        .access = AccBool{&AGS::scoreboard_split_browsers},
        .flags = SF_MP_ONLY | SF_ADVANCED,
        .console_cmd = "ui_scoreboard_split_browsers",
    },
    {
        .id = "scoreboard_split_idle",
        .key = "ScoreboardSplitIdle",
        .label = "Group idle players",
        .tooltip = "Group idle players separately on the scoreboard.",
        .category = Cat::Hud,
        .subcategory = "Scoreboard",
        .widget = Wid::Toggle,
        .access = AccBool{&AGS::scoreboard_split_idle},
        .flags = SF_MP_ONLY | SF_ADVANCED,
        .console_cmd = "ui_scoreboard_split_idle",
    },
    {
        .id = "af_branding",
        .key = "AlpineBranding",
        .label = "Alpine scoreboard logo",
        .tooltip = "Show the Alpine Faction logo on the scoreboard.",
        .category = Cat::Hud,
        .subcategory = "Scoreboard",
        .widget = Wid::Toggle,
        .access = AccBool{&AGS::af_branding},
        // The scoreboard logo handle is a function-local static in draw_scoreboard_header, so the
        // choice sticks for the life of the process once the scoreboard has been drawn once.
        .flags = SF_MP_ONLY | SF_HIDDEN | SF_RESTART_REQUIRED,
    },
    {
        .id = "killfeed_enabled",
        .key = "KillfeedEnabled",
        .label = "Kill feed",
        .tooltip = "Show game events in a dedicated feed instead of chat.",
        .category = Cat::Hud,
        .subcategory = "Chat & feed",
        .widget = Wid::Toggle,
        .access = AccBool{&AGS::killfeed_enabled},
        .flags = SF_MP_ONLY,
        .console_cmd = "ui_gamefeed",
    },
    {
        .id = "show_assist_names",
        .key = "ShowAssistNames",
        .label = "Assist names",
        .tooltip = "Include assisters in kill messages.",
        .category = Cat::Hud,
        .subcategory = "Chat & feed",
        .widget = Wid::Toggle,
        .access = AccBool{&AGS::show_assist_names},
        .flags = SF_MP_ONLY | SF_ADVANCED,
        .console_cmd = "ui_assist_names",
    },
    {
        .id = "highlight_assisted_kills",
        .key = "HighlightAssistedKills",
        .label = "Highlight assists",
        .tooltip = "Highlight kills you assisted.",
        .category = Cat::Hud,
        .subcategory = "Chat & feed",
        .widget = Wid::Toggle,
        .access = AccBool{&AGS::highlight_assisted_kills},
        .flags = SF_MP_ONLY,
        .console_cmd = "ui_assist_highlight",
    },
    {
        .id = "show_chat",
        .key = "HideChat",
        .label = "Show chat",
        .tooltip = "Show chat messages on screen.",
        .category = Cat::Hud,
        .subcategory = "Chat & feed",
        .widget = Wid::Toggle,
        .access = AccBool{&AGS::hide_chat},
        .flags = SF_INVERTED | SF_MP_ONLY,
        .console_cmd = "cl_chat",
    },
    {
        .id = "simple_server_chat_msgs",
        .key = "SimpleServerChatMsgs",
        .label = "Simple server messages",
        .tooltip = "Show server messages in a simplified style.",
        .category = Cat::Hud,
        .subcategory = "Chat & feed",
        .widget = Wid::Toggle,
        .access = AccBool{&AGS::simple_server_chat_msgs},
        .flags = SF_MP_ONLY,
        .console_cmd = "ui_simple_server_chat_messages",
    },
    {
        .id = "show_domination_msgs",
        .key = "ShowDominationMsgs",
        .label = "Domination messages",
        .tooltip = "Show dominating and revenge server messages in chat.",
        .category = Cat::Hud,
        .subcategory = "Chat & feed",
        .widget = Wid::Toggle,
        .access = AccBool{&AGS::show_domination_msgs},
        .flags = SF_MP_ONLY,
        .console_cmd = "cl_dominationmsgs",
    },
};
#undef RETICLE_BIT_ROW
#undef RETICLE_INT_ROW
#undef RETICLE_COLOR_ROW

} // namespace

std::span<const SettingRow> settings_rows_hud()
{
    return {rows, std::size(rows)};
}
