#include <optional>
#include "../bmpman/atx.h"
#include "material_map_cache.h"
#include "specular_map.h"

static MaterialMapCache<SpecularMap> g_specular_maps;

static std::optional<SpecularMap> resolve(int bm, bool& cacheable)
{
    const rf::bm::BitmapEntry* entry = material_map_atx_entry(bm, cacheable);
    if (!entry) {
        return std::nullopt;
    }
    const AtxSpec::Specular* atx = atx_specular_map(*entry);
    if (!atx || !atx->enabled || atx->strength <= 0.0f) {
        return std::nullopt;
    }
    int specular_bm = -1;
    if (!atx->texture.empty()) {
        specular_bm = atx_load_companion_texture(atx->texture.c_str());
        if (specular_bm < 0) {
            return std::nullopt;
        }
    }
    return SpecularMap{specular_bm, atx->strength, atx->gloss};
}

std::optional<SpecularMap> specular_map_find(int bm_handle)
{
    return g_specular_maps.find(bm_handle, resolve);
}

void specular_map_level_reset()
{
    g_specular_maps.reset();
}
