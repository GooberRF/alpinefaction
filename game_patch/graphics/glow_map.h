#pragma once

#include <optional>
#include <common/atx/spec.h>

struct GlowMap
{
    int bm;
    // Scaled by the strength
    AtxSpec::Color color;
    AtxSpec::Color pulse_color;
    float pulse_speed; // pulses per second, 0 = steady
};

// nullopt for none
std::optional<GlowMap> glow_map_find(int bm_handle);

// Forgets every handle's glow map; bitmap handles mean other textures in the next level.
void glow_map_level_reset();
