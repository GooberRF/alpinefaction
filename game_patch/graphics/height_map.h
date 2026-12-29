#pragma once

#include <optional>

struct HeightMap
{
    int bm;
    float scale; // depth of black, in repeats of the texture
};

// nullopt for none
std::optional<HeightMap> height_map_find(int bm_handle);

// Forgets every handle's height map; bitmap handles mean other textures in the next level.
void height_map_level_reset();

void height_map_register_commands();
