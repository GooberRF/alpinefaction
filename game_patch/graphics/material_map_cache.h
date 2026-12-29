#pragma once

#include <optional>
#include <unordered_map>
#include "../bmpman/atx.h"
#include "../bmpman/bmpman.h"
#include "../rf/bmpman.h"
#include "gr.h"

// What each texture's ATX file says about one of its maps (normal, glow, ...), by bitmap handle
template<typename Map>
class MaterialMapCache
{
public:
    // nullopt for none. resolve(bm_handle, cacheable) finds the map of a texture not seen yet; it clears `cacheable`
    // when the answer can still change this level.
    template<typename Resolve>
    std::optional<Map> find(int bm_handle, Resolve&& resolve)
    {
        // A live feed shows a camera, not the texture
        if (bm_handle < 0 || atx_lookup_live_feed(bm_handle) >= 0) {
            return std::nullopt;
        }
        if (auto it = map_by_bm_.find(bm_handle); it != map_by_bm_.end()) {
            return it->second;
        }
        bool cacheable = true;
        std::optional<Map> map = resolve(bm_handle, cacheable);
        if (cacheable) {
            map_by_bm_.emplace(bm_handle, map);
        }
        return map;
    }

    void reset()
    {
        map_by_bm_.clear();
        gr_invalidate_texture_cache();
    }

private:
    std::unordered_map<int, std::optional<Map>> map_by_bm_;
};

// The bitmap's entry, null when it isn't an ATX. Clears `cacheable` while the ATX has no controller.
inline const rf::bm::BitmapEntry* material_map_atx_entry(int bm_handle, bool& cacheable)
{
    const rf::bm::BitmapEntry* entry = bm_find_entry(bm_handle);
    if (!entry || entry->bm_type != rf::bm::TYPE_ATX) {
        return nullptr;
    }
    // An ATX entry kept across a level change gets its controller back on its next lock
    if (!atx_has_controller(atx_canonical_handle(entry->name))) {
        cacheable = false;
    }
    return entry;
}
