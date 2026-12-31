#include <optional>
#include <string>
#include "../bmpman/atx.h"
#include "../bmpman/bmpman.h"
#include "../misc/alpine_settings.h"
#include "../misc/settings_registry.h"
#include "../os/console.h"
#include "../rf/bmpman.h"
#include "../rf/physics.h"
#include "detail_texture.h"
#include "material_map_cache.h"
#include "normal_map.h"

// Slope of automatic normal maps (r_normalmaps 2) between black and white texels side by side
static constexpr float auto_strength = 3.5f;

// Apart for draws that take automatic normal maps, as the same texture can have one only there
static MaterialMapCache<NormalMap> g_normal_maps;
static MaterialMapCache<NormalMap> g_auto_normal_maps;

static std::optional<NormalMap> resolve(int bm, bool automatic, bool& cacheable)
{
    // User bitmaps are written at run time: render targets, monitors, fonts
    if (rf::bm::get_type(bm) == rf::bm::TYPE_USER) {
        return std::nullopt;
    }
    if (!bm_find_entry(bm)) {
        return std::nullopt;
    }
    const rf::bm::BitmapEntry* atx_entry = material_map_atx_entry(bm, cacheable);
    if (const AtxSpec::Normal* atx = atx_entry ? atx_normal_map(*atx_entry) : nullptr) {
        if (!atx->enabled || atx->strength <= 0.0f) {
            return std::nullopt;
        }
        const int normal_bm = atx_load_companion_texture(atx->texture.c_str());
        if (normal_bm < 0) {
            return std::nullopt;
        }
        return NormalMap{normal_bm, atx->strength};
    }
    if (!automatic) {
        return std::nullopt;
    }
    const int material = rf::bm_get_surface_material(bm);
    if (material == rf::MATERIAL_WATER || material == rf::MATERIAL_LAVA) {
        return std::nullopt;
    }
    return NormalMap{-1, auto_strength};
}

static ConsoleCommand2 normal_maps_cmd{
    "r_normalmaps",
    [](std::optional<int> mode) {
        if (mode) {
            setting_console_set("normal_maps", std::to_string(mode.value()));
        }
        static constexpr const char* mode_names[] = {"off", "ATX only", "ATX and automatic"};
        rf::console::print("Normal maps: {} (Direct3D 11 renderer only)",
                           mode_names[g_alpine_game_config.normal_maps]);
    },
    "Sets normal maps: 0 off, 1 only those an ATX file names, 2 also automatic ones from texture brightness "
    "(Direct3D 11 renderer only)",
    "r_normalmaps [0|1|2]",
};

std::optional<NormalMap> normal_map_find(int bm_handle, int detail_material)
{
    if (g_alpine_game_config.normal_maps == AlpineGameSettings::normal_maps_off) {
        return std::nullopt;
    }
    const bool automatic = g_alpine_game_config.normal_maps == AlpineGameSettings::normal_maps_auto
        && detail_material != detail_no_auto;
    MaterialMapCache<NormalMap>& maps = automatic ? g_auto_normal_maps : g_normal_maps;
    return maps.find(bm_handle, [automatic](int bm, bool& cacheable) { return resolve(bm, automatic, cacheable); });
}

void normal_map_level_reset()
{
    g_normal_maps.reset();
    g_auto_normal_maps.reset();
}

void normal_map_register_commands()
{
    normal_maps_cmd.register_cmd();
}
