#include <optional>
#include "../bmpman/atx.h"
#include "../misc/alpine_settings.h"
#include "../misc/settings_registry.h"
#include "../os/console.h"
#include "height_map.h"
#include "material_map_cache.h"

static MaterialMapCache<HeightMap> g_height_maps;

static std::optional<HeightMap> resolve(int bm, bool& cacheable)
{
    const rf::bm::BitmapEntry* entry = material_map_atx_entry(bm, cacheable);
    if (!entry) {
        return std::nullopt;
    }
    const AtxSpec::Height* atx = atx_height_map(*entry);
    if (!atx || !atx->enabled || atx->scale <= 0.0f) {
        return std::nullopt;
    }
    const int height_bm = atx_load_companion_texture(atx->texture.c_str());
    if (height_bm < 0) {
        return std::nullopt;
    }
    return HeightMap{height_bm, atx->scale};
}

static ConsoleCommand2 parallax_cmd{
    "r_parallax",
    [](std::optional<bool> enabled) {
        setting_console_set_bool("parallax", enabled);
        rf::console::print("Parallax is {} (Direct3D 11 renderer only)",
                           g_alpine_game_config.parallax ? "enabled" : "disabled");
    },
    "Toggles the depth that height maps of ATX files give textures (Direct3D 11 renderer only)",
    "r_parallax [0|1]",
};

std::optional<HeightMap> height_map_find(int bm_handle)
{
    if (!g_alpine_game_config.parallax) {
        return std::nullopt;
    }
    return g_height_maps.find(bm_handle, resolve);
}

void height_map_level_reset()
{
    g_height_maps.reset();
}

void height_map_register_commands()
{
    parallax_cmd.register_cmd();
}
