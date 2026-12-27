#pragma once

// These enums are persisted as ints: append only.
enum class GyroSpace : int
{
    Yaw,
    Roll,
    LocalSpace,
    PlayerSpace,
    WorldSpace,
};

enum class GyroAutocalibrationMode : int
{
    Off,
    MenuOnly,
    Always,
};

enum class GyroRatchetMode : int
{
    Always,
    HoldOff,
    HoldOn,
    Toggle,
    TouchOn,
    TouchOff,
    GripOn,
    GripOff,
};

// Auto is either grip, and leaves the grips out of the touch ratcheting modes.
enum class GyroGripSensors : int
{
    Auto,
    Any,
    Both,
    Left,
    Right,
};

void gyro_reset();
void gyro_reset_full();
// Restarts auto-calibration from the current offset.
void gyro_recalibrate();
void gyro_update_calibration_mode();
void gyro_process_motion(float gyro_x, float gyro_y, float gyro_z,
                         float accel_x, float accel_y, float accel_z, float delta_time);
// Once per frame, before any gyro_get_smoothed_orientation.
void gyro_update_smoothing(float dt);
void gyro_clear_output();
void gyro_get_smoothed_orientation(float& out_pitch_dps, float& out_yaw_dps);
void gyro_get_calibrated_rates(float& out_pitch_dps, float& out_yaw_dps);
// Gyro sensitivity plus the acceleration earned by the current gyro speed.
float gyro_get_sensitivity();
void gyro_apply_tightening(float& pitch_dps, float& yaw_dps);
void gyro_apply_vh_mixer(float& pitch_dps, float& yaw_dps);
bool gyro_ratcheting_has_binding();
bool gyro_ratcheting_is_active();
void gyro_apply_patch();
