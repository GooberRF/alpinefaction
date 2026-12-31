#include <algorithm>
#include <cmath>
#include <optional>
// GamepadMotion.hpp relies on _USE_MATH_DEFINES, which is too late once <cmath> is in.
#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif
#include <GamepadMotion.hpp>
#include <common/utils/string-utils.h>
#include "gyro.h"
#include "gamepad.h"
#include "input.h"
#include "../misc/alpine_settings.h"
#include "../misc/settings_registry.h"
#include "../os/console.h"
#include "../rf/gameseq.h"
#include "../rf/player/player.h"

static constexpr auto no_calibration_mode = static_cast<GamepadMotionHelpers::CalibrationMode>(-1);

static GamepadMotion g_motion;
static GamepadMotionHelpers::CalibrationMode g_last_calibration_mode = no_calibration_mode;
static float g_smooth_pitch = 0.0f;
static float g_smooth_yaw   = 0.0f;
// False from gyro_clear_output until the next sample, so the rates read zero meanwhile.
static bool  g_has_fresh_sample = false;

void gyro_update_calibration_mode()
{
    using CM = GamepadMotionHelpers::CalibrationMode;
    auto calibration_mode = static_cast<GyroAutocalibrationMode>(
        std::clamp(g_alpine_game_config.gamepad_gyro_autocalibration_mode, 0, 2));

    bool gyro_active = gamepad_is_motionsensors_supported()
        && (g_alpine_game_config.gamepad_gyro_enabled
            || g_alpine_game_config.gamepad_gyro_menu_cursor_sensitivity > 0.0f);
    if (!gyro_active) {
        calibration_mode = GyroAutocalibrationMode::Off;
    }

    CM desired;
    switch (calibration_mode) {
    case GyroAutocalibrationMode::MenuOnly:
        desired = rf::gameseq_in_gameplay() ? CM::Manual : CM::Stillness;
        break;
    case GyroAutocalibrationMode::Always:
        desired = CM::Stillness | CM::SensorFusion;
        break;
    default:
        desired = CM::Manual;
        break;
    }

    if (desired == g_last_calibration_mode)
        return;
    g_last_calibration_mode = desired;
    g_motion.SetCalibrationMode(desired);
    // Always relearns from scratch instead of trusting what the menu-only mode learned.
    if (calibration_mode == GyroAutocalibrationMode::Always) {
        g_motion.SetAutoCalibrationConfidence(0.0f);
    }
}

void gyro_reset()
{
    g_motion.ResetContinuousCalibration();
    g_motion.ResetMotion();
    g_smooth_pitch = 0.0f;
    g_smooth_yaw   = 0.0f;
    gyro_update_calibration_mode();
}

void gyro_reset_full()
{
    g_last_calibration_mode = no_calibration_mode;
    gyro_reset();
}

void gyro_recalibrate()
{
    g_motion.SetAutoCalibrationConfidence(0.0f);
    gyro_update_calibration_mode();
}

void gyro_process_motion(float gyro_x, float gyro_y, float gyro_z,
                         float accel_x, float accel_y, float accel_z, float delta_time)
{
    g_motion.ProcessMotion(gyro_x, gyro_y, gyro_z, accel_x, accel_y, accel_z, delta_time);
    g_has_fresh_sample = true;
}

void gyro_clear_output()
{
    g_has_fresh_sample = false;
    g_smooth_pitch = 0.0f;
    g_smooth_yaw   = 0.0f;
}

static void gyro_get_axis_orientation(float& out_pitch_dps, float& out_yaw_dps)
{
    if (!g_has_fresh_sample) {
        out_pitch_dps = 0.0f;
        out_yaw_dps   = 0.0f;
        return;
    }
    auto space = static_cast<GyroSpace>(g_alpine_game_config.gamepad_gyro_space);
    float x, y, z;

    switch (space) {
    default:
        g_motion.GetCalibratedGyro(x, y, z);
        out_pitch_dps = x;
        out_yaw_dps   = y;
        break;
    case GyroSpace::Roll:
        g_motion.GetCalibratedGyro(x, y, z);
        out_pitch_dps = x;
        out_yaw_dps   = -z;
        break;
    case GyroSpace::LocalSpace:
        // See http://gyrowiki.jibbsmart.com/blog:player-space-gyro-and-alternatives-explained
        g_motion.GetCalibratedGyro(x, y, z);
        out_pitch_dps = x;
        out_yaw_dps   = std::copysign(std::hypot(y, z), y - z);
        break;
    case GyroSpace::PlayerSpace:
        g_motion.GetPlayerSpaceGyro(x, y);
        out_pitch_dps = x;
        out_yaw_dps   = y;
        break;
    case GyroSpace::WorldSpace:
        g_motion.GetWorldSpaceGyro(x, y);
        out_pitch_dps = x;
        out_yaw_dps   = y;
        break;
    }
}

void gyro_get_calibrated_rates(float& out_pitch_dps, float& out_yaw_dps)
{
    if (!g_has_fresh_sample) {
        out_pitch_dps = 0.0f;
        out_yaw_dps   = 0.0f;
        return;
    }
    g_motion.GetWorldSpaceGyro(out_pitch_dps, out_yaw_dps);
}

float gyro_get_sensitivity()
{
    float sensitivity = g_alpine_game_config.gamepad_gyro_sensitivity;
    const float acceleration = g_alpine_game_config.gamepad_gyro_acceleration;
    if (acceleration > 0.0f) {
        float pitch_dps, yaw_dps;
        gyro_get_axis_orientation(pitch_dps, yaw_dps);
        // The full acceleration is added at this speed and above.
        constexpr float fast_speed_dps = 75.0f;
        sensitivity += acceleration * std::clamp(std::hypot(pitch_dps, yaw_dps) / fast_speed_dps, 0.0f, 1.0f);
    }
    return sensitivity;
}

// See http://gyrowiki.jibbsmart.com/blog:good-gyro-controls-part-1:the-gyro-is-a-mouse#toc9
void gyro_apply_tightening(float& pitch_dps, float& yaw_dps)
{
    // The 0-100 setting maps to a 0-50 deg/s threshold.
    float threshold = g_alpine_game_config.gamepad_gyro_tightening * 0.5f;
    if (threshold > 0.0f) {
        float mag = std::hypot(pitch_dps, yaw_dps);
        if (mag > 0.0f && mag < threshold) {
            float scale = mag / threshold;
            pitch_dps *= scale;
            yaw_dps   *= scale;
        }
    }
}

void gyro_update_smoothing(float dt)
{
    float pitch_dps, yaw_dps;
    gyro_get_axis_orientation(pitch_dps, yaw_dps);

    float factor = g_alpine_game_config.gamepad_gyro_smoothing / 100.0f;
    if (factor <= 0.0f) {
        g_smooth_pitch = pitch_dps;
        g_smooth_yaw   = yaw_dps;
        return;
    }
    factor = std::min(factor, 0.99f); // 1 would freeze the output

    // factor is what one 60 fps frame keeps; factor^(dt*60) keeps that decay at any frame rate.
    const float keep = std::pow(factor, dt * 60.0f);
    g_smooth_pitch = pitch_dps * (1.0f - keep) + g_smooth_pitch * keep;
    g_smooth_yaw   = yaw_dps   * (1.0f - keep) + g_smooth_yaw   * keep;
}

void gyro_get_smoothed_orientation(float& out_pitch_dps, float& out_yaw_dps)
{
    out_pitch_dps = g_smooth_pitch;
    out_yaw_dps   = g_smooth_yaw;
}

void gyro_apply_vh_mixer(float& pitch_dps, float& yaw_dps)
{
    int raw = std::clamp(g_alpine_game_config.gamepad_gyro_vh_mixer, -100, 100);
    if (raw == 0) return;
    float mixer = raw / 100.0f;
    float h_scale = mixer >= 0.0f ? (1.0f - mixer) : 1.0f;
    float v_scale = mixer <= 0.0f ? (1.0f + mixer) : 1.0f;
    yaw_dps   *= h_scale;
    pitch_dps *= v_scale;
}

static bool gyro_action_has_binding(rf::ControlConfigAction action)
{
    if (!rf::local_player) return false;
    auto& cc = rf::local_player->settings.controls;
    int idx = static_cast<int>(action);
    if (idx < 0 || idx >= cc.num_bindings) return false;
    const auto& b = cc.bindings[idx];
    return b.scan_codes[0] >= 0 || b.scan_codes[1] >= 0 || b.mouse_btn_id >= 0
        || gamepad_get_button_for_action(idx) >= 0
        || gamepad_get_trigger_for_action(idx) >= 0;
}

bool gyro_ratcheting_has_binding()
{
    return gyro_action_has_binding(get_af_control(rf::AlpineControlConfigAction::AF_ACTION_GYRO_RATCHETING));
}

static bool g_gyro_toggle_state = true;
static bool g_gyro_toggle_prev_down = false;

bool gyro_ratcheting_is_active()
{
    using namespace rf;

    if (!local_player) return true;

    const auto action = get_af_control(AlpineControlConfigAction::AF_ACTION_GYRO_RATCHETING);

    const auto mode = static_cast<GyroRatchetMode>(std::clamp(g_alpine_game_config.gamepad_gyro_ratcheting,
        static_cast<int>(GyroRatchetMode::Always), static_cast<int>(GyroRatchetMode::GripOff)));

    if (mode == GyroRatchetMode::Always)
        return true;

    const bool touch_mode = mode == GyroRatchetMode::TouchOn || mode == GyroRatchetMode::TouchOff;
    if (touch_mode && !gamepad_is_touchpad_supported() && !gamepad_has_capsense_stick() && !gamepad_has_capsense_grip())
        return true;

    const bool grip_mode = mode == GyroRatchetMode::GripOn || mode == GyroRatchetMode::GripOff;
    if (grip_mode && !gamepad_has_capsense_grip())
        return true;

    if (mode == GyroRatchetMode::TouchOn)
        return gamepad_is_gyro_touch_active();

    if (mode == GyroRatchetMode::TouchOff)
        return !gamepad_is_gyro_touch_active();

    if (mode == GyroRatchetMode::GripOn)
        return gamepad_is_grip_held();

    if (mode == GyroRatchetMode::GripOff)
        return !gamepad_is_grip_held();

    if (!gyro_action_has_binding(action))
        return true;

    auto& cc = local_player->settings.controls;

    bool down = control_is_control_down(&cc, action);

    if (mode == GyroRatchetMode::Toggle) {
        if (down && !g_gyro_toggle_prev_down)
            g_gyro_toggle_state = !g_gyro_toggle_state;
        g_gyro_toggle_prev_down = down;
        return g_gyro_toggle_state;
    }

    g_gyro_toggle_prev_down = down;

    if (mode == GyroRatchetMode::HoldOff)
        return !down;

    return down;
}

ConsoleCommand2 gyro_ratcheting_cmd{
    "cl_gyro_ratcheting",
    [](std::optional<int> val) {
        if (val && setting_console_set("gamepad_gyro_ratcheting", std::to_string(*val))) {
            g_gyro_toggle_state = true;
            g_gyro_toggle_prev_down = false;
        }
        rf::console::print("Gyro ratcheting is {} ({})", setting_enum_label("gamepad_gyro_ratcheting"),
                           g_alpine_game_config.gamepad_gyro_ratcheting);
    },
    "Set when the gyro turns the camera. Modes 1-3 use the Gyro Ratcheting action, 4-5 touch sensing, 6-7 grip sensing",
    "cl_gyro_ratcheting <0-7> (0 = always, 1 = off while held, 2 = on while held, 3 = toggle, 4 = on while touched, "
    "5 = off while touched, 6 = on while gripped, 7 = off while gripped)",
};

ConsoleCommand2 gyro_grip_sensors_cmd{
    "cl_gyro_grip_sensors",
    [](std::optional<int> val) {
        if (val) {
            setting_console_set("gamepad_gyro_gripsense", std::to_string(*val));
        }
        rf::console::print("Gyro grip sensors are {} ({})", setting_enum_label("gamepad_gyro_gripsense"),
                           g_alpine_game_config.gamepad_gyro_gripsense);
    },
    "Set which grip sensors gyro ratcheting uses",
    "cl_gyro_grip_sensors <0-4> (0 = either, grip modes only, 1 = either, 2 = both, 3 = left, 4 = right)",
};

ConsoleCommand2 gyro_autocalibration_cmd{
    "cl_gyro_autocalibration",
    [](std::optional<int> val) {
        if (val) {
            setting_console_set("gamepad_gyro_autocalibration", std::to_string(*val));
        }
        rf::console::print("Gyro auto-calibration is {} ({})", setting_enum_label("gamepad_gyro_autocalibration"),
                           g_alpine_game_config.gamepad_gyro_autocalibration_mode);
    },
    "Set when the gyro corrects its own drift",
    "cl_gyro_autocalibration <0|1|2> (0 = off, 1 = menus only, 2 = always)",
};

ConsoleCommand2 gyro_reset_cmd{
    "cl_gyro_reset",
    [](std::optional<std::string> mode) {
        if (mode && string_to_lower(*mode) == "partial") {
            gyro_recalibrate();
            rf::console::print("Gyro recalibrating, offset kept");
        }
        else if (mode && string_to_lower(*mode) == "full") {
            gyro_reset();
            rf::console::print("Gyro calibration reset");
        }
        else {
            rf::console::print("Usage: cl_gyro_reset <partial|full>");
        }
    },
    "Reset gyro calibration (partial keeps the calibrated offset, full clears it)",
    "cl_gyro_reset <partial|full>",
};

ConsoleCommand2 gyro_space_cmd{
    "cl_gyro_space",
    [](std::optional<int> val) {
        if (val && setting_console_set("gamepad_gyro_space", std::to_string(*val))) {
            g_motion.ResetMotion();
        }
        rf::console::print("Gyro space is {} ({})", setting_enum_label("gamepad_gyro_space"),
                           g_alpine_game_config.gamepad_gyro_space);
    },
    "Set how controller rotation maps to camera turning",
    "cl_gyro_space <0-4> (0 = yaw, 1 = roll, 2 = local, 3 = player, 4 = world)",
};

ConsoleCommand2 gyro_invert_y_cmd{
    "cl_gyro_invert_y",
    [](std::optional<bool> enabled) {
        setting_console_set_bool("gamepad_gyro_invert_y", enabled);
        rf::console::print("Gyro Y inversion is {}",
                           g_alpine_game_config.gamepad_gyro_invert_y ? "enabled" : "disabled");
    },
    "Invert vertical gyro camera movement",
    "cl_gyro_invert_y [bool]",
};

ConsoleCommand2 gyro_invert_x_cmd{
    "cl_gyro_invert_x",
    [](std::optional<bool> enabled) {
        setting_console_set_bool("gamepad_gyro_invert_x", enabled);
        rf::console::print("Gyro X inversion is {}",
                           g_alpine_game_config.gamepad_gyro_invert_x ? "enabled" : "disabled");
    },
    "Invert horizontal gyro camera movement",
    "cl_gyro_invert_x [bool]",
};

ConsoleCommand2 gyro_acceleration_cmd{
    "cl_gyro_acceleration",
    [](std::optional<float> val) {
        if (val) {
            setting_console_set("gamepad_gyro_acceleration", std::to_string(*val));
        }
        rf::console::print("Gyro acceleration is {:.1f}", g_alpine_game_config.gamepad_gyro_acceleration);
    },
    "Set how much fast gyro movements add to gyro sensitivity",
    "cl_gyro_acceleration <value> (valid range: 0.0 - 10.0)",
};

ConsoleCommand2 gyro_tightening_cmd{
    "cl_gyro_tightening",
    [](std::optional<float> val) {
        if (val) {
            setting_console_set("gamepad_gyro_tightening", std::to_string(*val));
        }
        rf::console::print("Gyro tightening is {:.1f}",
            g_alpine_game_config.gamepad_gyro_tightening);
    },
    "Set the gyro speed below which camera movement is reduced",
    "cl_gyro_tightening <value> (valid range: 0.0 - 100.0)",
};

ConsoleCommand2 gyro_smoothing_cmd{
    "cl_gyro_smoothing",
    [](std::optional<float> val) {
        if (val) {
            setting_console_set("gamepad_gyro_smoothing", std::to_string(*val));
        }
        rf::console::print("Gyro smoothing is {:.1f}",
            g_alpine_game_config.gamepad_gyro_smoothing);
    },
    "Set how much gyro camera movement is smoothed",
    "cl_gyro_smoothing <value> (valid range: 0.0 - 100.0)",
};

ConsoleCommand2 gyro_vh_cmd{
    "cl_gyro_vh",
    [](std::optional<int> val) {
        if (val) {
            setting_console_set("gamepad_gyro_vh_mixer", std::to_string(*val));
        }
        rf::console::print("Gyro vertical / horizontal ratio is {}", g_alpine_game_config.gamepad_gyro_vh_mixer);
    },
    "Set the balance of vertical and horizontal gyro movement",
    "cl_gyro_vh <-100 to 100> (negative reduces vertical, positive reduces horizontal, 0 = 1:1)",
};

void gyro_apply_patch()
{
    // Half the library defaults, so stillness calibration settles faster.
    g_motion.Settings.MinStillnessCorrectionTime = 1.0f;
    g_motion.Settings.StillnessCalibrationEaseInTime = 1.5f;

    gyro_update_calibration_mode();
    gyro_ratcheting_cmd.register_cmd();
    gyro_grip_sensors_cmd.register_cmd();
    gyro_autocalibration_cmd.register_cmd();
    gyro_reset_cmd.register_cmd();
    gyro_space_cmd.register_cmd();
    gyro_invert_y_cmd.register_cmd();
    gyro_invert_x_cmd.register_cmd();
    gyro_acceleration_cmd.register_cmd();
    gyro_tightening_cmd.register_cmd();
    gyro_smoothing_cmd.register_cmd();
    gyro_vh_cmd.register_cmd();
}
