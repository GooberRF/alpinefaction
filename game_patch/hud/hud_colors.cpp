#include <common/utils/string-utils.h>
#include <optional>
#include "../misc/alpine_options.h"
#include "../misc/alpine_settings.h"
#include "../os/console.h"
#include "../misc/settings_registry.h"
#include "hud_internal.h"

void print_hex_color_state(
    const std::string& label,
    const std::optional<uint32_t>& value)
{
    if (value) {
        auto [r, g, b, a] = extract_color_components(*value);
        rf::console::print("{} is {} (RGBA {}, {}, {}, {})", label, format_hex_color_string(*value), r, g, b, a);
    }
    else {
        rf::console::print("{} is not set.", label);
    }
}

bool handle_hex_color_console_command(
    const std::optional<std::string>& input,
    const std::string& label,
    const char* setting_id, // null: write target directly (not a registry row)
    std::optional<uint32_t>& target)
{
    if (!input) {
        print_hex_color_state(label, target);
        return false;
    }

    auto normalized_input = string_to_lower(*input);
    if (normalized_input == "clear" ||
        normalized_input == "default" ||
        normalized_input == "-1") {
        if (setting_id) {
            setting_console_set(setting_id, "clear");
        }
        else {
            target.reset();
        }
        rf::console::print("{} cleared.", label);
        return false;
    }

    auto parsed_color = parse_hex_color_string(*input);
    if (!parsed_color) {
        rf::console::print(
            "Invalid input. Specify 'clear' to remove override. Specify override color as hex RRGGBB / RRGGBBAA or comma-separated RGB[A] values enclosed in quotes."
        );
        return false;
    }

    if (setting_id) {
        setting_console_set(setting_id, *input);
    }
    else {
        target = parsed_color;
    }
    auto [r, g, b, a] = extract_color_components(*parsed_color);
    rf::console::print("{} set to {}, (RGBA {}, {}, {}, {})", label, format_hex_color_string(*parsed_color), r, g, b, a);
    return true;
}

void warn_if_overridden_by_alpine_option(
    const std::string& label,
    std::optional<AlpineOptionID> overriding_option)
{
    if (overriding_option && g_alpine_options_config.is_option_loaded(*overriding_option)) {
        rf::console::print("{} will be ignored because it is already overridden by an installed clientside mod.", label);
    }
}

ConsoleCommand2 sniper_scope_color_cmd{
    "ui_color_sniper_scope",
    [](std::optional<std::string> color_opt) {
        bool set_opt = handle_hex_color_console_command(
            color_opt,
            "Sniper Rifle scope color override",
            "sniper_scope_color",
            g_alpine_game_config.sniper_scope_color_override);

        if (set_opt) {
            warn_if_overridden_by_alpine_option(
                "Sniper Rifle scope color override",
                AlpineOptionID::SniperRifleScopeColor);
        }
    },
    "Set Sniper Rifle scope color override.",
    "ui_color_sniper_scope <RRGGBB|RRGGBBAA|clear>",
};

ConsoleCommand2 precision_scope_color_cmd{
    "ui_color_precision_scope",
    [](std::optional<std::string> color_opt) {
        bool set_opt = handle_hex_color_console_command(
            color_opt,
            "Precision Rifle scope color override",
            "precision_scope_color",
            g_alpine_game_config.precision_scope_color_override);

        if (set_opt) {
            warn_if_overridden_by_alpine_option(
                "Precision Rifle scope color override",
                AlpineOptionID::PrecisionRifleScopeColor);
        }
    },
    "Set precision Rifle scope color override.",
    "ui_color_precision_scope <RRGGBB|RRGGBBAA|clear>",
};

ConsoleCommand2 rail_scope_color_cmd{
    "ui_color_rail_scope",
    [](std::optional<std::string> color_opt) {
        bool set_opt = handle_hex_color_console_command(
            color_opt,
            "Rail Driver scope color override",
            "rail_scope_color",
            g_alpine_game_config.rail_scope_color_override);

        if (set_opt) {
            warn_if_overridden_by_alpine_option(
                "Rail Driver scope color override",
                AlpineOptionID::RailDriverScannerColor);
        }
    },
    "Set Rail Driver scope color override.",
    "ui_color_rail_scope <RRGGBB|RRGGBBAA|clear>",
};

ConsoleCommand2 ar_ammo_color_cmd{
    "ui_color_ar_ammo",
    [](std::optional<std::string> color_opt) {
        bool set_opt = handle_hex_color_console_command(
            color_opt,
            "Assault Rifle ammo digit color override",
            "ar_ammo_digit_color",
            g_alpine_game_config.ar_ammo_digit_color_override);

        if (set_opt) {
            warn_if_overridden_by_alpine_option(
                "Assault Rifle ammo digit color override",
                AlpineOptionID::AssaultRifleAmmoColor);
        }
    },
    "Set assault Rifle ammo digit color override.",
    "ui_color_ar_ammo <RRGGBB|RRGGBBAA|clear>",
};

ConsoleCommand2 damage_notify_color_cmd{
    "ui_color_damage_notify",
    [](std::optional<std::string> color_opt) {
        handle_hex_color_console_command(
            color_opt,
            "Damage notification color override",
            "damage_notify_color",
            g_alpine_game_config.damage_notify_color_override);
    },
    "Set damage notification color override.",
    "ui_color_damage_notify <RRGGBB|RRGGBBAA|clear>",
};

ConsoleCommand2 location_ping_color_cmd{
    "ui_color_location_ping",
    [](std::optional<std::string> color_opt) {
        handle_hex_color_console_command(
            color_opt,
            "Location ping color override",
            "location_ping_color",
            g_alpine_game_config.location_ping_color_override);
    },
    "Set location ping color override.",
    "ui_color_location_ping <RRGGBB|RRGGBBAA|clear>",
};

ConsoleCommand2 multi_timer_color_cmd{
    "ui_color_multi_timer",
    [](std::optional<std::string> color_opt) {
        bool set_opt = handle_hex_color_console_command(
            color_opt,
            "Multiplayer timer color override",
            "multi_timer_color",
            g_alpine_game_config.multi_timer_color_override);

        if (set_opt) {
            warn_if_overridden_by_alpine_option(
                "Multiplayer timer color override",
                AlpineOptionID::MultiTimerColor);
        }
    },
    "Set multiplayer timer color override.",
    "ui_color_multi_timer <RRGGBB|RRGGBBAA|clear>",
};

ConsoleCommand2 teammate_label_color_cmd{
    "ui_color_team_label",
    [](std::optional<std::string> color_opt) {
        handle_hex_color_console_command(
            color_opt,
            "Teammate world label color override",
            "teammate_label_color",
            g_alpine_game_config.teammate_label_color_override);
    },
    "Set teammate world label color override.",
    "ui_color_team_label <RRGGBB|RRGGBBAA|clear>",
};

ConsoleCommand2 reticle_color_cmd{
    "ui_color_reticle",
    [](std::optional<std::string> color_opt) {
        const bool editing_default = reticle_editing_default();
        const std::string label = "Crosshair color override (" + reticle_edit_target_label() + ")";
        handle_hex_color_console_command(color_opt, label, editing_default ? "reticle_color" : nullptr,
                                         reticle_edit_color(false));

        if (reticle_edit_color(false)) {
            rf::console::print("Color override is {}being applied to mod crosshairs. Use ui_colorize_custom_reticles "
                               "to change this behavior.", g_alpine_game_config.colorize_custom_reticles ? "" : "NOT ");
        }
    },
    "Set crosshair color override.",
    "ui_color_reticle <RRGGBB|RRGGBBAA|clear>",
};

ConsoleCommand2 reticle_locked_color_cmd{
    "ui_color_reticle_locked",
    [](std::optional<std::string> color_opt) {
        const bool editing_default = reticle_editing_default();
        const std::string label = "Locked crosshair color override (" + reticle_edit_target_label() + ")";
        handle_hex_color_console_command(color_opt, label, editing_default ? "reticle_locked_color" : nullptr,
                                         reticle_edit_color(true));

        if (reticle_edit_color(true)) {
            rf::console::print("Color override is {}being applied to mod crosshairs. Use ui_colorize_custom_reticles "
                               "to change this behavior.", g_alpine_game_config.colorize_custom_reticles ? "" : "NOT ");
        }
    },
    "Set locked crosshair color override (SP only).",
    "ui_color_reticle_locked <RRGGBB|RRGGBBAA|clear>",
};

ConsoleCommand2 reticle_color_custom_cmd{
    "ui_colorize_custom_reticles",
    [] {
        setting_console_set("colorize_custom_reticles", "toggle");
        rf::console::print(
            "Tinting of mod crosshairs is {}",
            g_alpine_game_config.colorize_custom_reticles ? "enabled" : "disabled"
        );
    },
    "Toggle applying crosshair color overrides to mod crosshairs (looks wrong on non-grayscale crosshair textures).",
    "ui_colorize_custom_reticles",
};

ConsoleCommand2 thermal_entity_color_cmd{
    "ui_color_thermal",
    [](std::optional<std::string> color_opt) {
        handle_hex_color_console_command(
            color_opt,
            "Thermal entity color override",
            "thermal_entity_color",
            g_alpine_game_config.thermal_entity_color_override);
    },
    "Set thermal/IR entity color override for the Rail Driver scanner. (Direct3D 11 renderer only)",
    "ui_color_thermal <RRGGBB|RRGGBBAA|clear>",
};

static void warn_outlines_if_not_d3d11()
{
    if (!is_d3d11()) {
        rf::console::print("Warning: player outlines require the Direct3D 11 renderer.");
    }
}

// helper for always-set (non-optional) color commands
static void handle_required_color_command(
    const std::optional<std::string>& input,
    const std::string& label,
    const char* setting_id, // null: write target directly (not a registry row)
    uint32_t& target,
    std::optional<uint32_t> default_value = std::nullopt)
{
    if (!input) {
        auto [r, g, b, a] = extract_color_components(target);
        rf::console::print("{} is {} (RGBA {}, {}, {}, {})", label, format_hex_color_string(target), r, g, b, a);
        return;
    }

    auto normalized_input = string_to_lower(*input);
    if (normalized_input == "clear" || normalized_input == "default" || normalized_input == "-1") {
        if (default_value) {
            if (setting_id) {
                setting_console_set(setting_id, format_hex_color_string(*default_value));
            }
            else {
                target = *default_value;
            }
            auto [r, g, b, a] = extract_color_components(target);
            rf::console::print("{} reset to default {} (RGBA {}, {}, {}, {})", label, format_hex_color_string(target), r, g, b, a);
        }
        else {
            rf::console::print("This color cannot be cleared. Specify a hex color RRGGBB or RRGGBBAA.");
        }
        return;
    }

    auto parsed_color = parse_hex_color_string(*input);
    if (!parsed_color) {
        rf::console::print(
            "Invalid input. Specify color as hex RRGGBB / RRGGBBAA or comma-separated RGB[A] values enclosed in quotes.");
        return;
    }

    if (setting_id) {
        setting_console_set(setting_id, *input);
    }
    else {
        target = *parsed_color;
    }
    auto [r, g, b, a] = extract_color_components(*parsed_color);
    rf::console::print("{} set to {} (RGBA {}, {}, {}, {})", label, format_hex_color_string(*parsed_color), r, g, b, a);
}

ConsoleCommand2 reticle_outline_color_cmd{
    "ui_color_reticle_outline",
    [](std::optional<std::string> color_opt) {
        uint32_t& outline_color = reticle_edit_target().outline_color;
        const std::string label = "Crosshair outline color (" + reticle_edit_target_label() + ")";
        handle_required_color_command(color_opt, label, nullptr, outline_color, ReticleConfig::default_outline_color);
    },
    "Set the crosshair outline color (clear resets to black).",
    "ui_color_reticle_outline [RRGGBB|RRGGBBAA|clear]",
};

ConsoleCommand2 r_outlines_color_cmd{
    "r_outlines_color",
    [](std::optional<std::string> color_opt) {
        handle_required_color_command(color_opt, "Outline color (non-team)", "outlines_color",
                                      g_alpine_game_config.outlines_color, 0xFF3232FF);
        warn_outlines_if_not_d3d11();
    },
    "Set outline color for non-team game modes (Direct3D 11 renderer only).",
    "r_outlines_color <RRGGBB|RRGGBBAA|clear>",
};

ConsoleCommand2 r_outlines_color_team_r_cmd{
    "r_outlines_color_team_r",
    [](std::optional<std::string> color_opt) {
        handle_required_color_command(color_opt, "Outline color (team red)", "outlines_color_team_r",
                                      g_alpine_game_config.outlines_color_team_r, 0xFF3232FF);
        warn_outlines_if_not_d3d11();
    },
    "Set outline color for red team players (Direct3D 11 renderer only).",
    "r_outlines_color_team_r <RRGGBB|RRGGBBAA|clear>",
};

ConsoleCommand2 r_outlines_color_team_b_cmd{
    "r_outlines_color_team_b",
    [](std::optional<std::string> color_opt) {
        handle_required_color_command(color_opt, "Outline color (team blue)", "outlines_color_team_b",
                                      g_alpine_game_config.outlines_color_team_b, 0x0096FFFF);
        warn_outlines_if_not_d3d11();
    },
    "Set outline color for blue team players (Direct3D 11 renderer only).",
    "r_outlines_color_team_b <RRGGBB|RRGGBBAA|clear>",
};

ConsoleCommand2 r_outlines_color_enemy_cmd{
    "r_outlines_color_enemy",
    [](std::optional<std::string> color_opt) {
        handle_hex_color_console_command(color_opt, "Enemy outline color override", "outlines_color_enemy",
                                        g_alpine_game_config.outlines_color_enemy);
        warn_outlines_if_not_d3d11();
    },
    "Override outline color for enemies (Direct3D 11 renderer only, clear to reset).",
    "r_outlines_color_enemy <RRGGBB|RRGGBBAA|clear>",
};

ConsoleCommand2 r_outlines_color_team_cmd{
    "r_outlines_color_team",
    [](std::optional<std::string> color_opt) {
        handle_hex_color_console_command(color_opt, "Teammate outline color override", "outlines_color_team",
                                        g_alpine_game_config.outlines_color_team);
        warn_outlines_if_not_d3d11();
    },
    "Override outline color for teammates (Direct3D 11 renderer only, clear to reset).",
    "r_outlines_color_team <RRGGBB|RRGGBBAA|clear>",
};

ConsoleCommand2 console_color_cmd{
    "ui_color_console",
    [](std::optional<std::string> color_opt) {
        handle_required_color_command(color_opt, "Console background color", "console_color",
                                      g_alpine_game_config.console_color, AlpineGameSettings::default_console_color);
    },
    "Set the console background color",
    "ui_color_console <RRGGBB|RRGGBBAA|clear>",
};

void hud_colors_apply_patch()
{
    sniper_scope_color_cmd.register_cmd();
    precision_scope_color_cmd.register_cmd();
    rail_scope_color_cmd.register_cmd();
    ar_ammo_color_cmd.register_cmd();
    damage_notify_color_cmd.register_cmd();
    location_ping_color_cmd.register_cmd();
    multi_timer_color_cmd.register_cmd();
    teammate_label_color_cmd.register_cmd();
    reticle_color_cmd.register_cmd();
    reticle_locked_color_cmd.register_cmd();
    reticle_outline_color_cmd.register_cmd();
    reticle_color_custom_cmd.register_cmd();
    thermal_entity_color_cmd.register_cmd();
    r_outlines_color_cmd.register_cmd();
    r_outlines_color_team_r_cmd.register_cmd();
    r_outlines_color_team_b_cmd.register_cmd();
    r_outlines_color_enemy_cmd.register_cmd();
    r_outlines_color_team_cmd.register_cmd();
    console_color_cmd.register_cmd();
}
