#include <optional>
#include "../bmpman/atx.h"
#include "glow_map.h"
#include "material_map_cache.h"

static MaterialMapCache<GlowMap> g_glow_maps;

static AtxSpec::Color scaled(const AtxSpec::Color& color, float scale)
{
    return {color[0] * scale, color[1] * scale, color[2] * scale};
}

static std::optional<GlowMap> resolve(int bm, bool& cacheable)
{
    const rf::bm::BitmapEntry* entry = material_map_atx_entry(bm, cacheable);
    if (!entry) {
        return std::nullopt;
    }
    const AtxSpec::Glow* atx = atx_glow_map(*entry);
    if (!atx || !atx->enabled || atx->strength <= 0.0f) {
        return std::nullopt;
    }
    const int glow_bm = atx_load_companion_texture(atx->texture.c_str());
    if (glow_bm < 0) {
        return std::nullopt;
    }
    return GlowMap{glow_bm, scaled(atx->color, atx->strength), scaled(atx->pulse_color, atx->strength),
                   atx->pulse_speed};
}

std::optional<GlowMap> glow_map_find(int bm_handle)
{
    return g_glow_maps.find(bm_handle, resolve);
}

void glow_map_level_reset()
{
    g_glow_maps.reset();
}
