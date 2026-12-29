#pragma once

#include <optional>

struct NormalMap
{
    int bm; // -1: taken from the texture's own brightness
    float strength;
};

// nullopt for none. detail_material is the draw's fallback material for its detail texture (detail_texture.h); a draw
// that takes no automatic detail takes no automatic normal map either.
std::optional<NormalMap> normal_map_find(int bm_handle, int detail_material);

// Forgets every handle's normal map; bitmap handles mean other textures in the next level.
void normal_map_level_reset();

void normal_map_register_commands();
