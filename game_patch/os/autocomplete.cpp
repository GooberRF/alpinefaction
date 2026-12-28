#include "console.h"
#include "../main/main.h"
#include "../misc/player.h"
#include "../misc/settings_registry.h"
#include "../misc/vpackfile.h"
#include "../multi/demo/demo_file.h"
#include "../multi/multi.h"
#include "../rf/player/player.h"
#include <patch_common/FunHook.h>
#include <common/utils/string-utils.h>
#include <algorithm>
#include <cstring>

void console_show_cmd_help(rf::console::Command* cmd)
{
    rf::console::run = 0;
    rf::console::help = 1;
    rf::console::status = 0;
    auto handler = reinterpret_cast<void(__thiscall*)(rf::console::Command*)>(cmd->func);
    handler(cmd);
}

int console_auto_complete_get_component(int offset, std::string& result)
{
    const char *begin = rf::console::cmd_line + offset;
    const char *end = nullptr;
    const char *next;

    if (begin[0] == '"') {
        ++begin;
        end = std::strchr(begin, '"');
        next = end ? std::strchr(end, ' ') : nullptr;
    }
    else
        end = next = std::strchr(begin, ' ');

    if (!end)
        end = rf::console::cmd_line + rf::console::cmd_line_len;

    size_t len = end - begin;
    result.assign(begin, len);

    return next ? next + 1 - rf::console::cmd_line : -1;
}

void console_auto_complete_put_component(int offset, const std::string& component, bool finished)
{
    bool quote = component.find(' ') != std::string::npos;
    int max_len = std::size(rf::console::cmd_line);
    int len;
    if (quote) {
        len = snprintf(rf::console::cmd_line + offset, max_len - offset, "\"%s\"", component.c_str());
    }
    else {
        len = snprintf(rf::console::cmd_line + offset, max_len - offset, "%s", component.c_str());
    }
    rf::console::cmd_line_len = offset + len;
    if (finished)
        rf::console::cmd_line_len += snprintf(rf::console::cmd_line + rf::console::cmd_line_len, max_len - rf::console::cmd_line_len, " ");
}

template<typename T, typename F>
void console_auto_complete_print_suggestions(T& suggestions, F mapping_fun)
{
    for (auto& item : suggestions) {
        rf::console::print("{}\n", mapping_fun(item));
    }
}

void console_auto_complete_update_common_prefix(std::string& common_prefix, const std::string& value, bool& first,
                                      bool case_sensitive = false)
{
    if (first) {
        first = false;
        common_prefix = value;
    }
    if (common_prefix.size() > value.size())
        common_prefix.resize(value.size());
    for (size_t i = 0; i < common_prefix.size(); ++i) {
        bool match;
        if (case_sensitive) {
            match = common_prefix[i] == value[i];
        }
        else {
            char l = std::tolower(static_cast<unsigned char>(common_prefix[i]));
            char r = std::tolower(static_cast<unsigned char>(value[i]));
            match = l == r;
        }
        if (!match) {
            common_prefix.resize(i);
            break;
        }
    }
}

void console_auto_complete_level(int offset)
{
    std::string level_name;
    console_auto_complete_get_component(offset, level_name);
    if (level_name.size() < 1)
        return;

    bool first = true;
    std::string common_prefix;
    std::vector<std::string> matches;
    vpackfile_find_matching_files(StringMatcher().prefix(level_name).suffix(".rfl"), [&](const char* name) {
        auto* ext = std::strrchr(name, '.');
        auto name_len = ext ? ext - name : std::strlen(name);
        std::string name_without_ext(name, name_len);
        matches.push_back(name_without_ext);
        console_auto_complete_update_common_prefix(common_prefix, name_without_ext, first);
    });

    if (matches.size() == 1)
        console_auto_complete_put_component(offset, matches[0], true);
    else if (!matches.empty()) {
        console_auto_complete_print_suggestions(matches, [](std::string& name) { return name.c_str(); });
        console_auto_complete_put_component(offset, common_prefix, false);
    }
}

// Short game type names (dm, ctf, scav...), as sv_gametype accepts them. An empty prefix lists them all.
void console_auto_complete_game_type(int offset)
{
    std::string prefix;
    console_auto_complete_get_component(offset, prefix);

    bool first = true;
    std::string common_prefix;
    std::vector<std::string> matches;
    for (int i = 0; i < rf::NG_TYPE_UNK; ++i) {
        std::string name = string_to_lower(multi_game_type_name_short(static_cast<rf::NetGameType>(i)));
        if (!string_istarts_with(name, prefix)) {
            continue;
        }
        console_auto_complete_update_common_prefix(common_prefix, name, first);
        matches.push_back(std::move(name));
    }

    if (matches.size() == 1)
        console_auto_complete_put_component(offset, matches[0], true);
    else if (!matches.empty()) {
        console_auto_complete_print_suggestions(matches, [](std::string& name) { return name.c_str(); });
        console_auto_complete_put_component(offset, common_prefix, false);
    }
}

// Commands of settings cycle can step.  An empty prefix lists them all.
void console_auto_complete_cycle(const int offset)
{
    std::string prefix{};
    console_auto_complete_get_component(offset, prefix);

    bool first = true;
    std::string common_prefix{};
    std::vector<std::string> matches{};
    for (const SettingRow& row : settings_registry_all()) {
        if (setting_can_cycle(row) && string_istarts_with(row.console_cmd, prefix)) {
            matches.emplace_back(row.console_cmd);
            console_auto_complete_update_common_prefix(
                common_prefix,
                matches.back(),
                first
            );
        }
    }

    if (matches.size() == 1) {
        console_auto_complete_put_component(offset, matches[0], true);
    } else if (!matches.empty()) {
        std::ranges::sort(matches);
        console_auto_complete_print_suggestions(
            matches,
            [] (const std::string& name) { return name.c_str(); }
        );
        console_auto_complete_put_component(offset, common_prefix, false);
    }
}

void console_auto_complete_demo_file(int offset)
{
    std::string demo_name;
    console_auto_complete_get_component(offset, demo_name);
    // Empty prefix intentionally lists the whole demos folder

    bool first = true;
    std::string common_prefix;
    std::vector<std::string> matches = demo_file_list_names(demo_name);
    for (const auto& name : matches) {
        console_auto_complete_update_common_prefix(common_prefix, name, first);
    }

    if (matches.size() == 1) {
        // A folder match (trailing backslash) stays unfinished so the next Tab completes inside it
        console_auto_complete_put_component(offset, matches[0], !matches[0].ends_with('\\'));
    }
    else if (!matches.empty()) {
        console_auto_complete_print_suggestions(matches, [](std::string& name) { return name.c_str(); });
        console_auto_complete_put_component(offset, common_prefix, false);
    }
}

void console_auto_complete_player(int offset)
{
    std::string player_name;
    console_auto_complete_get_component(offset, player_name);
    if (player_name.empty())
        return;

    bool first = true;
    std::string common_prefix;
    std::vector<rf::Player*> matching_players;
    find_player(StringMatcher().prefix(player_name), [&](rf::Player* player) {
        matching_players.push_back(player);
        console_auto_complete_update_common_prefix(common_prefix, player->name.c_str(), first);
    });

    if (matching_players.size() == 1)
        console_auto_complete_put_component(offset, matching_players[0]->name.c_str(), true);
    else if (!matching_players.empty()) {
        console_auto_complete_print_suggestions(matching_players, [](rf::Player* player) {
            // Print player names
            return player->name.c_str();
        });
        console_auto_complete_put_component(offset, common_prefix, false);
    }
}

void console_auto_complete_command(int offset)
{
    std::string cmd_name;
    int next_offset = console_auto_complete_get_component(offset, cmd_name);
    if (cmd_name.size() < 1)
        return;

    bool first = true;
    std::string common_prefix;

    std::vector<rf::console::Command*> matching_cmds;
    for (int i = 0; i < rf::console::num_commands; ++i) {
        rf::console::Command* cmd = g_commands_buffer[i];
        if (!_strnicmp(cmd->name, cmd_name.c_str(), cmd_name.size()) &&
            (next_offset == -1 || !cmd->name[cmd_name.size()])) {
            matching_cmds.push_back(cmd);
            console_auto_complete_update_common_prefix(common_prefix, cmd->name, first);
        }
    }

    if (next_offset != -1) {
        if (!_stricmp(cmd_name.c_str(), "level") || !_stricmp(cmd_name.c_str(), "map") ||
            !_stricmp(cmd_name.c_str(), "levelm") || !_stricmp(cmd_name.c_str(), "mapm"))
            console_auto_complete_level(next_offset);
        else if (!_stricmp(cmd_name.c_str(), "gt") || !_stricmp(cmd_name.c_str(), "sv_gametype")) {
            std::string game_type;
            const int level_offset = console_auto_complete_get_component(next_offset, game_type);
            if (level_offset == -1)
                console_auto_complete_game_type(next_offset);
            else if (!game_type.empty())
                console_auto_complete_level(level_offset);
        }
        else if (!_stricmp(cmd_name.c_str(), "kick") || !_stricmp(cmd_name.c_str(), "ban"))
            console_auto_complete_player(next_offset);
        else if (!_stricmp(cmd_name.c_str(), "demo_play") || !_stricmp(cmd_name.c_str(), "demo_info"))
            console_auto_complete_demo_file(next_offset);
        else if (!_stricmp(cmd_name.c_str(), "rcon") || !_stricmp(cmd_name.c_str(), "help"))
            console_auto_complete_command(next_offset);
        else if (!_stricmp(cmd_name.c_str(), "cycle"))
            console_auto_complete_cycle(next_offset);
        else if (matching_cmds.size() != 1)
            return;
        else
            console_show_cmd_help(matching_cmds[0]);
    }
    else if (matching_cmds.size() > 1) {
        rf::console::print("\nAvailable commands starting with \"{}\":", cmd_name);
        for (auto* cmd : matching_cmds) {
            if (cmd->help)
                rf::console::print("{} - {}", cmd->name, cmd->help);
            else
                rf::console::print("{}", cmd->name);
        }
        console_auto_complete_put_component(offset, common_prefix, false);
    }
    else if (matching_cmds.size() == 1)
        console_auto_complete_put_component(offset, matching_cmds[0]->name, true);
}

FunHook<void()> console_auto_complete_input_hook{
    0x0050A620,
    []() {
        // autocomplete on offset 0
        console_auto_complete_command(0);
    },
};

void console_auto_complete_apply_patches()
{
    // Better console autocomplete
    console_auto_complete_input_hook.install();
}
