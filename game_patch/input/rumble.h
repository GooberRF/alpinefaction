#pragma once
#include <cstdint>

namespace rf { struct Entity; }

// Persisted as an int: append only. Auto filters while the gyro camera is on.
enum class RumbleVibrationFilter : int
{
    Off,
    Auto,
    On,
};

struct RumbleEffect
{
    uint16_t lo_motor      = 0;
    uint16_t hi_motor      = 0;
    uint16_t trigger_motor = 0;
    uint32_t duration_ms   = 0;
};

void rumble_do_frame();
void rumble_weapon_reset();
void rumble_on_player_hit(float damage, int damage_type);
void rumble_on_turret_fire(rf::Entity* firer);
