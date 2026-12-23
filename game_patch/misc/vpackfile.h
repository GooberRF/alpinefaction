#pragma once

#include <functional>
#include <limits>
#include <optional>
#include <string>
#include <common/utils/string-utils.h>

enum GameLang
{
    LANG_EN = 0,
    LANG_GR = 1,
    LANG_FR = 2,
};

void vpackfile_apply_patches();
GameLang get_installed_game_lang();
// The credits table the stock credits load: localized_credits.tbl outside English installs.
const char* credits_tbl_filename();
bool is_modded_game();
void vpackfile_find_matching_files(const StringMatcher& query, std::function<void(const char*)> result_consumer);
void vpackfile_disable_overriding();
// Returns a status message for the console or rcon holder
std::string vpackfile_load_user_maps_packfiles();

// suppress unnecessary missing asset warnings for asset files referenced by but missing
// from the stock game
bool is_known_missing_stock_asset(std::string_view filename);

// Used to normalize supercede checks across extensions for the
// "allow clientside mods from legacy directories" option
bool vpackfile_supercede_allowed(const char* requested_filename, const char* sibling_filename);

// Reads a whole file through rf::File; nullopt if it cannot be opened, is larger than max_size or reads short.
std::optional<std::string> read_game_file(const char* filename, int max_size = std::numeric_limits<int>::max());
