#pragma once

#include <optional>

struct SpecularMap
{
    int bm; // -1: the texture shines evenly
    float strength;
    float gloss;
};

// nullopt for none
std::optional<SpecularMap> specular_map_find(int bm_handle);

// Forgets every handle's specular map; bitmap handles mean other textures in the next level.
void specular_map_level_reset();
