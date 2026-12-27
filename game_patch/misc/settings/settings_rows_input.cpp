#include <algorithm>
#include "../../input/bind_context.h"
#include "../../input/gamepad.h"
#include "../../input/gyro.h"
#include "../../input/input.h"
#include "../../input/mouse.h"
#include "settings_rows.h"

namespace
{

const char* const labels_mouse_scale[] = {"Classic", "Raw", "Modern"};
const char* const labels_gyro_space[] = {"Yaw", "Roll", "Local", "Player", "World"};
const char* const labels_gyro_autocalibration[] = {"Off", "Menus only", "Always"};
const char* const labels_gyro_ratcheting[] = {"Always", "Off while held", "On while held", "Toggle", "On while touched",
                                              "Off while touched", "On while gripped", "Off while gripped"};
const char* const labels_gyro_gripsense[] = {"Auto", "Any", "Both", "Left", "Right"};
const char* const labels_rumble_filter[] = {"Off", "Auto", "On"};
const char* const labels_touchpad_filter[] = {"Auto", "On", "Off"};

const char* needs_controller()
{
    return gamepad_any_open() ? nullptr : "no controller connected";
}

const char* needs_connected_controller()
{
    return gamepad_any_connected() ? nullptr : "no controller connected";
}

void reconnect_controller()
{
    gamepad_reconnect();
}

const char* needs_motion_sensors()
{
    if (const char* reason = needs_controller()) {
        return reason;
    }
    return gamepad_is_motionsensors_supported() ? nullptr : "this controller has no motion sensors";
}

const char* needs_touchpad()
{
    if (const char* reason = needs_controller()) {
        return reason;
    }
    return gamepad_is_touchpad_supported() ? nullptr : "this controller has no touchpad";
}

const char* needs_capsense_grip()
{
    return gamepad_has_capsense_grip() ? nullptr : "this controller has no grip sensors";
}

bool gyro_ratcheting_offered(int value)
{
    if (value >= static_cast<int>(GyroRatchetMode::GripOn)) {
        return gamepad_has_capsense_grip();
    }
    return value < static_cast<int>(GyroRatchetMode::TouchOn) || gamepad_is_touchpad_supported()
        || gamepad_has_capsense_stick() || gamepad_has_capsense_grip();
}

bool gyro_camera_shown()
{
    return g_alpine_game_config.gamepad_gyro_enabled && gamepad_is_motionsensors_supported();
}

bool flick_stick_shown()
{
    return g_alpine_game_config.gamepad_joy_camera;
}

const char* needs_touchpad_camera()
{
    return g_alpine_game_config.gamepad_touchpad_sensitivity > 0.0f ? nullptr : "touchpad camera sensitivity is off";
}

bool single_touchpad_shown()
{
    return gamepad_is_touchpad_supported() && !gamepad_has_dual_touchpads();
}

const char* needs_gyro_enabled()
{
    if (const char* reason = needs_motion_sensors()) {
        return reason;
    }
    return g_alpine_game_config.gamepad_gyro_enabled ? nullptr : "turn on gyro camera first";
}

const char* needs_gripsense()
{
    if (const char* reason = needs_gyro_enabled()) {
        return reason;
    }
    if (const char* reason = needs_capsense_grip()) {
        return reason;
    }
    return g_alpine_game_config.gamepad_gyro_ratcheting >= static_cast<int>(GyroRatchetMode::TouchOn) ? nullptr
        : "gyro ratcheting is not using touch or grip";
}

const char* needs_trigger_rumble()
{
    if (const char* reason = needs_controller()) {
        return reason;
    }
    return gamepad_is_trigger_rumble_supported() ? nullptr : "this controller has no trigger rumble";
}

const char* needs_led()
{
    if (const char* reason = needs_controller()) {
        return reason;
    }
    return gamepad_is_led_supported() ? nullptr : "this controller has no lightbar";
}

const char* needs_body_rumble()
{
    return g_alpine_game_config.gamepad_rumble_intensity > 0.0f ? nullptr : "rumble intensity is off";
}

const char* needs_weapon_rumble_output()
{
    if (!gamepad_is_trigger_rumble_supported()) {
        return needs_body_rumble();
    }
    return g_alpine_game_config.gamepad_rumble_intensity > 0.0f
        || g_alpine_game_config.gamepad_trigger_rumble_intensity > 0.0f
        ? nullptr : "rumble and trigger rumble intensity are off";
}

const char* needs_flick_stick()
{
    return g_alpine_game_config.gamepad_joy_camera ? nullptr : "turn on flick stick camera first";
}

void describe_standard_stick(std::string& text)
{
    if (g_alpine_game_config.gamepad_joy_camera) {
        text += " With flick stick camera on, only used when driving, in free look, and while zoomed if flick "
                "stick while zoomed is off.";
    }
}

void describe_gyro_ratcheting(std::string& text)
{
    const auto mode = static_cast<GyroRatchetMode>(g_alpine_game_config.gamepad_gyro_ratcheting);
    const bool touch_mode = mode == GyroRatchetMode::TouchOn || mode == GyroRatchetMode::TouchOff;
    const bool binding_mode =
        mode == GyroRatchetMode::HoldOff || mode == GyroRatchetMode::HoldOn || mode == GyroRatchetMode::Toggle;
    const bool grip_mode = mode == GyroRatchetMode::GripOn || mode == GyroRatchetMode::GripOff;
    if (touch_mode && !gyro_ratcheting_offered(static_cast<int>(mode))) {
        text = "(No touch sensing, so the gyro is always on.) " + text;
    }
    else if (grip_mode && needs_capsense_grip()) {
        text = "(No grip sensing, so the gyro is always on.) " + text;
    }
    else if (binding_mode
        && alpine_control_start_index() >= 0
        && static_cast<int>(get_af_control(rf::AlpineControlConfigAction::AF_ACTION_GYRO_RATCHETING))
            < bind_context_binding_count()
        && !gyro_ratcheting_has_binding()) {
        text = "(Bind the Gyro Ratcheting action first.) " + text;
    }
}

const SettingRow rows[] = {
    {
        .id = "skip_cutscene_bind_alias",
        .key = "SkipCutsceneBindAlias",
        .label = "Extra skip cutscene action",
        .tooltip = "Also use this action's key/button to skip cutscenes.",
        .category = Cat::Input,
        .subcategory = "General",
        .widget = Wid::Enum,
        .access = AccInt{&AGS::skip_cutscene_bind_alias, nullptr, -1, 127},
        .flags = SF_SP_ONLY | SF_ACTION_CHOICE | SF_ADVANCED,
    },
    {
        .id = "toggle_crouch",
        .key = "ToggleCrouch",
        .label = "Toggle crouch",
        .tooltip = "Press once to crouch, again to stand.",
        .category = Cat::Input,
        .subcategory = "Movement",
        .widget = Wid::Toggle,
        .access = PS_BOOL(toggle_crouch, false),
        .flags = SF_NEEDS_LOCAL_PLAYER,
        .console_cmd = "cl_togglecrouch",
        .default_str = "0",
    },
    {
        .id = "mouse_linear_pitch",
        .key = "MouseLinearPitch",
        .label = "Linear pitch",
        .tooltip = "Keep vertical mouse speed even when looking far up or down.",
        .category = Cat::Input,
        .subcategory = "Camera",
        .widget = Wid::Toggle,
        .access = AccBool{&AGS::mouse_linear_pitch},
        .console_cmd = "cl_linearpitch",
    },
    {
        .id = "scope_static_sensitivity",
        .key = "StaticScopeSensitivity",
        .label = "Fixed scope sensitivity",
        .tooltip = "Use one fixed scope sensitivity instead of scaling with zoom.",
        .category = Cat::Input,
        .subcategory = "Camera",
        .widget = Wid::Toggle,
        .access = AccBool{&AGS::scope_static_sensitivity},
        .flags = SF_ADVANCED,
        .console_cmd = "cl_staticscopesens",
    },
    {
        .id = "swap_ar_controls",
        .key = "SwapARBinds",
        .label = "Swap AR fire modes",
        .tooltip = "Swap primary and alternate fire for the Assault Rifle.",
        .category = Cat::Input,
        .subcategory = "Weapon fire modes",
        .widget = Wid::Toggle,
        .access = AccBool{&AGS::swap_ar_controls},
        .console_cmd = "cl_swaparcontrols",
    },
    {
        .id = "swap_gn_controls",
        .key = "SwapGNBinds",
        .label = "Swap Grenade fire modes",
        .tooltip = "Swap primary and alternate fire for the Grenade.",
        .category = Cat::Input,
        .subcategory = "Weapon fire modes",
        .widget = Wid::Toggle,
        .access = AccBool{&AGS::swap_gn_controls},
        .console_cmd = "cl_swapgrenadecontrols",
    },
    {
        .id = "swap_sg_controls",
        .key = "SwapSGBinds",
        .label = "Swap Shotgun fire modes",
        .tooltip = "Swap primary and alternate fire for the Shotgun.",
        .category = Cat::Input,
        .subcategory = "Weapon fire modes",
        .widget = Wid::Toggle,
        .access = AccBool{&AGS::swap_sg_controls},
        .console_cmd = "cl_swapsgcontrols",
    },
    {
        .id = "mouse_sensitivity",
        .key = "MouseSensitivity",
        .label = "Mouse sensitivity",
        .tooltip = "How fast the view turns with mouse movement.",
        .category = Cat::Input,
        .subcategory = "Mouse",
        .widget = Wid::Slider,
        .access = AccFnFloat{
            [](rf::Player* p) {
                auto* pl = ctx_player(p);
                return pl ? pl->settings.controls.mouse_sensitivity : 0.2f;
            },
            [](rf::Player* p, float v) {
                // A negative sensitivity would invert the view.
                if (auto* pl = ctx_player(p)) {
                    pl->settings.controls.mouse_sensitivity = std::max(v, 0.0f);
                }
            }},
        .flags = SF_NEEDS_LOCAL_PLAYER,
        .console_cmd = "ms",
        .default_str = "0.2",
        .ui_min = 0.0f,
        .ui_max = 0.5f,
        .ui_nudge = 0.01f,
        .ui_decimals = 5,
        .ui_adjust = [](SettingRow& presentation) {
            if (g_alpine_game_config.mouse_scale == 2) {
                presentation.ui_max = 10.0f;
                presentation.ui_nudge = 0.1f;
                presentation.ui_decimals = 2;
            }
        },
    },
    {
        .id = "mouse_y_invert",
        .key = "MouseYInvert",
        .label = "Invert mouse Y",
        .tooltip = "Invert vertical mouse movement.",
        .category = Cat::Input,
        .subcategory = "Mouse",
        .widget = Wid::Toggle,
        .access = AccFnBool{
            [](rf::Player* p) {
                auto* pl = ctx_player(p);
                return pl ? pl->settings.controls.axes[1].invert : false;
            },
            [](rf::Player* p, bool v) {
                if (auto* pl = ctx_player(p)) {
                    pl->settings.controls.axes[1].invert = v;
                }
            }},
        .flags = SF_NEEDS_LOCAL_PLAYER,
        .default_str = "0",
    },
    {
        .id = "mouse_scale",
        .key = "MouseScale",
        .label = "Mouse input model",
        .tooltip = "How raw mouse motion converts to view rotation.",
        .category = Cat::Input,
        .subcategory = "Mouse",
        .widget = Wid::Enum,
        .access = AccInt{&AGS::mouse_scale, nullptr, 0, 2},
        .apply = apply_mouse_scale,
        ENUM_LABELS(labels_mouse_scale),
        .console_cmd = "ms_scale",
    },
    {
        .id = "direct_input",
        .key = "DirectInput",
        .label = "DirectInput mouse",
        .tooltip = "Read the mouse through DirectInput instead of window messages.",
        .category = Cat::Input,
        .subcategory = "Mouse",
        .widget = Wid::Toggle,
        .access = AccBool{&AGS::direct_input},
        .apply = apply_direct_input,
        .console_cmd = "inputmode",
    },
    {
        .id = "background_mouse",
        .key = "EnableBackgroundMouse",
        .label = "Mouse when unfocused",
        .tooltip = "Keep processing mouse input while the window is unfocused.",
        .category = Cat::Input,
        .subcategory = "Mouse",
        .widget = Wid::Toggle,
        .access = AccBool{&AGS::background_mouse},
        .flags = SF_HIDDEN,
    },
    {
        .id = "scope_sensitivity_modifier",
        .key = "ScopeSensitivityModifier",
        .label = "Scope sensitivity",
        .tooltip = "Mouse sensitivity multiplier while zoomed.",
        .category = Cat::Input,
        .subcategory = "Mouse",
        .widget = Wid::Slider,
        .access = AccFloat{&AGS::scope_sensitivity_modifier, &AGS::set_scope_sens_mod,
            AGS::min_sens_mod, AGS::max_sens_mod},
        .flags = SF_APPLY_ON_LOAD,
        .apply = update_scope_sensitivity,
        .console_cmd = "cl_scopesens",
        .ui_min = 0.1f,
        .ui_max = 3.0f,
        .ui_nudge = 0.05f,
        .ui_decimals = 5,
    },
    {
        .id = "scanner_sensitivity_modifier",
        .key = "ScannerSensitivityModifier",
        .label = "Scanner sensitivity",
        .tooltip = "Mouse sensitivity multiplier in the Rail Driver scanner.",
        .category = Cat::Input,
        .subcategory = "Mouse",
        .widget = Wid::Slider,
        .access = AccFloat{&AGS::scanner_sensitivity_modifier, &AGS::set_scanner_sens_mod,
            AGS::min_sens_mod, AGS::max_sens_mod},
        .flags = SF_APPLY_ON_LOAD,
        .apply = update_scanner_sensitivity,
        .console_cmd = "cl_scannersens",
        .ui_min = 0.1f,
        .ui_max = 3.0f,
        .ui_nudge = 0.05f,
        .ui_decimals = 5,
    },
    {
        .id = "quick_exit",
        .key = "QuickExit",
        .label = "Shift+Esc quits",
        .tooltip = "Allow Shift+Esc to exit the game instantly.",
        .category = Cat::Input,
        .subcategory = "Keyboard",
        .widget = Wid::Toggle,
        .access = AccBool{&AGS::quick_exit},
        .console_cmd = "key_quick_exit",
    },
    {
        .id = "bound_caps_lock_capitalizes",
        .key = "BoundCapsLockCapitalizes",
        .label = "Caps Lock types capitals when bound",
        .tooltip = "Let Caps Lock capitalize typed text even while it is bound to a control.",
        .category = Cat::Input,
        .subcategory = "Keyboard",
        .widget = Wid::Toggle,
        .access = AccBool{&AGS::bound_caps_lock_capitalizes},
        .flags = SF_ADVANCED,
    },
    {
        .id = "mouse_look",
        .label = "Mouse look",
        .tooltip = "Turn the view with the mouse.",
        .category = Cat::Input,
        .subcategory = "Keyboard",
        .widget = Wid::Toggle,
        .access = AccFnBool{
            [](rf::Player* p) {
                auto* pl = ctx_player(p);
                return pl ? pl->settings.controls.mouse_look : true;
            },
            [](rf::Player* p, bool v) {
                if (auto* pl = ctx_player(p)) {
                    pl->settings.controls.mouse_look = v;
                }
            }},
        .flags = SF_HIDDEN | SF_NEEDS_LOCAL_PLAYER,
        .persistence = Pers::None,
        .default_str = "1",
    },
    {
        .id = "gamepad_joy_sensitivity",
        .key = "GamepadCameraSensitivity",
        .label = "Stick sensitivity",
        .tooltip = "How fast the view turns with the stick.",
        .category = Cat::Input,
        .subcategory = "Controller",
        .widget = Wid::Slider,
        .access = AccFloat{&AGS::gamepad_joy_sensitivity, nullptr, 0.0f, 100.0f},
        .console_cmd = "cl_joy_sens",
        .ui_min = 0.0f,
        .ui_max = 10.0f,
        .ui_nudge = 0.1f,
        .ui_decimals = 2,
        .describe = describe_standard_stick,
    },
    {
        .id = "gamepad_joy_scope_sens",
        .key = "GamepadScopeSensitivityModifier",
        .label = "Stick scope sensitivity",
        .tooltip = "Stick sensitivity multiplier while zoomed.",
        .category = Cat::Input,
        .subcategory = "Controller",
        .widget = Wid::Slider,
        .access = AccFloat{&AGS::gamepad_scope_sensitivity_modifier, nullptr,
            AGS::min_sens_mod, AGS::max_sens_mod},
        .console_cmd = "cl_joy_scope_sens",
        .ui_min = 0.1f,
        .ui_max = 3.0f,
        .ui_nudge = 0.05f,
        .ui_decimals = 2,
    },
    {
        .id = "gamepad_joy_scanner_sens",
        .key = "GamepadScannerSensitivityModifier",
        .label = "Stick scanner sensitivity",
        .tooltip = "Stick sensitivity multiplier in the Rail Driver scanner.",
        .category = Cat::Input,
        .subcategory = "Controller",
        .widget = Wid::Slider,
        .access = AccFloat{&AGS::gamepad_scanner_sensitivity_modifier, nullptr,
            AGS::min_sens_mod, AGS::max_sens_mod},
        .console_cmd = "cl_joy_scanner_sens",
        .ui_min = 0.1f,
        .ui_max = 3.0f,
        .ui_nudge = 0.05f,
        .ui_decimals = 2,
    },
    {
        .id = "gamepad_move_deadzone",
        .key = "GamepadMoveDeadzone",
        .label = "Move stick deadzone",
        .tooltip = "Move stick range ignored as drift.",
        .category = Cat::Input,
        .subcategory = "Controller",
        .widget = Wid::Slider,
        .access = AccFloat{&AGS::gamepad_move_deadzone, nullptr, 0.0f, 0.9f},
        .console_cmd = "cl_joy_move_deadzone",
        .ui_nudge = 0.01f,
        .ui_decimals = 2,
    },
    {
        .id = "gamepad_look_deadzone",
        .key = "GamepadLookDeadzone",
        .label = "Camera stick deadzone",
        .tooltip = "Camera stick range ignored as drift.",
        .category = Cat::Input,
        .subcategory = "Controller",
        .widget = Wid::Slider,
        .access = AccFloat{&AGS::gamepad_look_deadzone, nullptr, 0.0f, 0.9f},
        .console_cmd = "cl_joy_camera_deadzone",
        .ui_nudge = 0.01f,
        .ui_decimals = 2,
        .describe = describe_standard_stick,
    },
    {
        .id = "gamepad_joy_invert_x",
        .key = "GamepadJoyInvertX",
        .label = "Invert camera stick X",
        .tooltip = "Invert horizontal stick camera movement.",
        .category = Cat::Input,
        .subcategory = "Controller",
        .widget = Wid::Toggle,
        .access = AccBool{&AGS::gamepad_joy_invert_x},
        .console_cmd = "cl_joy_camera_invert_x",
    },
    {
        .id = "gamepad_joy_invert_y",
        .key = "GamepadJoyInvertY",
        .label = "Invert camera stick Y",
        .tooltip = "Invert vertical stick camera movement.",
        .category = Cat::Input,
        .subcategory = "Controller",
        .widget = Wid::Toggle,
        .access = AccBool{&AGS::gamepad_joy_invert_y},
        .console_cmd = "cl_joy_camera_invert_y",
    },
    {
        .id = "gamepad_swap_sticks",
        .key = "GamepadSwapSticks",
        .label = "Swap sticks",
        .tooltip = "Swap the left and right sticks, in menus too.",
        .category = Cat::Input,
        .subcategory = "Controller",
        .widget = Wid::Toggle,
        .access = AccBool{&AGS::gamepad_swap_sticks},
        .console_cmd = "cl_joy_swap_sticks",
    },
    {
        .id = "gamepad_touchpad_sensitivity",
        .key = "GamepadTouchpadSensitivity",
        .label = "Touchpad camera sensitivity",
        .tooltip = "How many degrees a full swipe turns the view.",
        .category = Cat::Input,
        .subcategory = "Touchpad",
        .widget = Wid::Slider,
        .access = AccFloat{&AGS::gamepad_touchpad_sensitivity, nullptr, 0.0f, 720.0f},
        .console_cmd = "cl_joy_touchpad_sens",
        .ui_min = 0.0f,
        .ui_max = 360.0f,
        .ui_nudge = 5.0f,
        .ui_decimals = 0,
        .ui_zero_label = "Off",
        .shown = gamepad_touchpad_camera_available,
    },
    {
        .id = "gamepad_scope_touchpad_sens",
        .key = "GamepadScopeTouchpadSensitivityModifier",
        .label = "Touchpad scope sensitivity",
        .tooltip = "Touchpad camera sensitivity multiplier while zoomed.",
        .category = Cat::Input,
        .subcategory = "Touchpad",
        .widget = Wid::Slider,
        .access = AccFloat{&AGS::gamepad_scope_touchpad_sensitivity_modifier, &AGS::set_gamepad_scope_touchpad_sens_mod,
            AGS::min_sens_mod, AGS::max_sens_mod},
        .console_cmd = "cl_joy_touchpad_scope_sens",
        .ui_min = 0.1f,
        .ui_max = 3.0f,
        .ui_nudge = 0.05f,
        .ui_decimals = 2,
        .unavailable_reason = needs_touchpad_camera,
        .shown = gamepad_touchpad_camera_available,
    },
    {
        .id = "gamepad_scanner_touchpad_sens",
        .key = "GamepadScannerTouchpadSensitivityModifier",
        .label = "Touchpad scanner sensitivity",
        .tooltip = "Touchpad camera sensitivity multiplier in the Rail Driver scanner.",
        .category = Cat::Input,
        .subcategory = "Touchpad",
        .widget = Wid::Slider,
        .access = AccFloat{&AGS::gamepad_scanner_touchpad_sensitivity_modifier, &AGS::set_gamepad_scanner_touchpad_sens_mod,
            AGS::min_sens_mod, AGS::max_sens_mod},
        .console_cmd = "cl_joy_touchpad_scanner_sens",
        .ui_min = 0.1f,
        .ui_max = 3.0f,
        .ui_nudge = 0.05f,
        .ui_decimals = 2,
        .unavailable_reason = needs_touchpad_camera,
        .shown = gamepad_touchpad_camera_available,
    },
    {
        .id = "gamepad_touchpad_filter",
        .key = "GamepadTouchpadFilter",
        .label = "Touchpad filter",
        .tooltip = "Steady touchpad camera movement. Auto filters controllers with two touchpads.",
        .category = Cat::Input,
        .subcategory = "Touchpad",
        .widget = Wid::Enum,
        .access = AccInt{&AGS::gamepad_touchpad_filter, nullptr, 0, 2},
        .flags = SF_ADVANCED,
        ENUM_LABELS(labels_touchpad_filter),
        .console_cmd = "cl_joy_touchpad_filter",
        .unavailable_reason = needs_touchpad_camera,
        .shown = gamepad_touchpad_camera_available,
    },
    {
        .id = "gamepad_touchpad_smoothing",
        .key = "GamepadTouchpadSmoothing",
        .label = "Touchpad smoothing",
        .tooltip = "How much the touchpad filter smooths the view.",
        .category = Cat::Input,
        .subcategory = "Touchpad",
        .widget = Wid::Slider,
        .access = AccFloat{&AGS::gamepad_touchpad_smoothing, nullptr, 0.0f, 100.0f},
        .console_cmd = "cl_joy_touchpad_smoothing",
        .ui_nudge = 1.0f,
        .ui_decimals = 0,
        .unavailable_reason = needs_touchpad_camera,
        .shown = gamepad_touchpad_camera_available,
    },
    {
        .id = "gamepad_touchpad_invert_y",
        .key = "GamepadTouchpadInvertY",
        .label = "Invert touchpad Y",
        .tooltip = "Invert the vertical touchpad camera direction.",
        .category = Cat::Input,
        .subcategory = "Touchpad",
        .widget = Wid::Toggle,
        .access = AccBool{&AGS::gamepad_touchpad_invert_y},
        .console_cmd = "cl_joy_touchpad_invert_y",
        .unavailable_reason = needs_touchpad_camera,
        .shown = gamepad_touchpad_camera_available,
    },
    {
        .id = "gamepad_swap_touchpads",
        .key = "GamepadSwapTouchpads",
        .label = "Swap touchpads",
        .tooltip = "Swap the camera touchpad and the menu scroll touchpad.",
        .category = Cat::Input,
        .subcategory = "Touchpad",
        .widget = Wid::Toggle,
        .access = AccBool{&AGS::gamepad_swap_touchpads},
        .console_cmd = "cl_joy_swap_touchpads",
        .shown = gamepad_has_dual_touchpads,
    },
    {
        .id = "gamepad_single_touchpad_camera",
        .key = "GamepadSingleTouchpadCamera",
        .label = "Touchpad camera",
        .tooltip = "Turn the view by swiping the touchpad.",
        .category = Cat::Input,
        .subcategory = "Touchpad",
        .widget = Wid::Toggle,
        .access = AccBool{&AGS::gamepad_single_touchpad_camera},
        .flags = SF_ADVANCED,
        .console_cmd = "cl_joy_touchpad_single_camera",
        .shown = single_touchpad_shown,
    },
    {
        .id = "gamepad_gyro_enabled",
        .key = "GamepadGyroEnabled",
        .label = "Gyro camera",
        .tooltip = "Turn the view by tilting the controller. Recommended for multiplayer, which has no aim assist.",
        .category = Cat::Input,
        .subcategory = "Gyro",
        .widget = Wid::Toggle,
        .access = AccBool{&AGS::gamepad_gyro_enabled},
        .apply = gyro_update_calibration_mode,
        .console_cmd = "cl_gyro_camera",
        .unavailable_reason = needs_motion_sensors,
    },
    {
        .id = "gamepad_gyro_vehicle_camera",
        .key = "GamepadGyroVehicleEnabled",
        .label = "Gyro vehicle camera",
        .tooltip = "Use gyro camera in vehicles.",
        .category = Cat::Input,
        .subcategory = "Gyro",
        .widget = Wid::Toggle,
        .access = AccBool{&AGS::gamepad_gyro_vehicle_camera},
        .flags = SF_ADVANCED,
        .console_cmd = "cl_gyro_vehicle_camera",
        .unavailable_reason = needs_gyro_enabled,
        .sub_option_shown = gyro_camera_shown,
    },
    {
        .id = "gamepad_gyro_sensitivity",
        .key = "GamepadGyroCameraSensitivity",
        .label = "Gyro sensitivity",
        .tooltip = "How fast the view turns while tilting the controller.",
        .category = Cat::Input,
        .subcategory = "Gyro",
        .widget = Wid::Slider,
        .access = AccFloat{&AGS::gamepad_gyro_sensitivity, nullptr, 0.0f, 100.0f},
        .console_cmd = "cl_gyro_sens",
        .ui_min = 0.0f,
        .ui_max = 10.0f,
        .ui_nudge = 0.1f,
        .ui_decimals = 2,
        .unavailable_reason = needs_gyro_enabled,
        .sub_option_shown = gyro_camera_shown,
    },
    {
        .id = "gamepad_gyro_acceleration",
        .key = "GamepadGyroAcceleration",
        .label = "Gyro acceleration",
        .tooltip = "Adds sensitivity for fast gyro movements, up to this much at 75 degrees per second.",
        .category = Cat::Input,
        .subcategory = "Gyro",
        .widget = Wid::Slider,
        .access = AccFloat{&AGS::gamepad_gyro_acceleration, nullptr, 0.0f, 10.0f},
        .flags = SF_ADVANCED,
        .console_cmd = "cl_gyro_acceleration",
        .ui_nudge = 0.1f,
        .ui_decimals = 1,
        .unavailable_reason = needs_gyro_enabled,
        .sub_option_shown = gyro_camera_shown,
    },
    {
        .id = "gamepad_gyro_scope_sens",
        .key = "GamepadGyroScopeSensitivityModifier",
        .label = "Gyro scope sensitivity",
        .tooltip = "Gyro sensitivity multiplier while zoomed.",
        .category = Cat::Input,
        .subcategory = "Gyro",
        .widget = Wid::Slider,
        .access = AccFloat{&AGS::gamepad_scope_gyro_sensitivity_modifier, nullptr,
            AGS::min_sens_mod, AGS::max_sens_mod},
        .console_cmd = "cl_gyro_scope_sens",
        .ui_min = 0.1f,
        .ui_max = 3.0f,
        .ui_nudge = 0.05f,
        .ui_decimals = 2,
        .unavailable_reason = needs_gyro_enabled,
        .sub_option_shown = gyro_camera_shown,
    },
    {
        .id = "gamepad_gyro_scanner_sens",
        .key = "GamepadGyroScannerSensitivityModifier",
        .label = "Gyro scanner sensitivity",
        .tooltip = "Gyro sensitivity multiplier in the Rail Driver scanner.",
        .category = Cat::Input,
        .subcategory = "Gyro",
        .widget = Wid::Slider,
        .access = AccFloat{&AGS::gamepad_scanner_gyro_sensitivity_modifier, nullptr,
            AGS::min_sens_mod, AGS::max_sens_mod},
        .console_cmd = "cl_gyro_scanner_sens",
        .ui_min = 0.1f,
        .ui_max = 3.0f,
        .ui_nudge = 0.05f,
        .ui_decimals = 2,
        .unavailable_reason = needs_gyro_enabled,
        .sub_option_shown = gyro_camera_shown,
    },
    {
        .id = "gamepad_gyro_ratcheting",
        .key = "GamepadGyroRatchetingMode",
        .label = "Gyro ratcheting",
        .tooltip = "When the gyro turns the view: always, or as set by the Gyro Ratcheting action, touch or grip sensing.",
        .category = Cat::Input,
        .subcategory = "Gyro",
        .widget = Wid::Enum,
        .access = AccInt{&AGS::gamepad_gyro_ratcheting, nullptr, 0, 7},
        .flags = SF_DROPDOWN,
        ENUM_LABELS(labels_gyro_ratcheting),
        .enum_offered = gyro_ratcheting_offered,
        .console_cmd = "cl_gyro_ratcheting",
        .unavailable_reason = needs_gyro_enabled,
        .describe = describe_gyro_ratcheting,
        .sub_option_shown = gyro_camera_shown,
    },
    {
        .id = "gamepad_gyro_gripsense",
        .key = "GamepadGyroGripsense",
        .label = "Grip sensors",
        .tooltip = "Which grips gyro ratcheting reads. Auto is either grip, and is ignored by the touch modes.",
        .category = Cat::Input,
        .subcategory = "Gyro",
        .widget = Wid::Enum,
        .access = AccInt{&AGS::gamepad_gyro_gripsense, nullptr, 0, 4},
        ENUM_LABELS(labels_gyro_gripsense),
        .console_cmd = "cl_gyro_grip_sensors",
        .unavailable_reason = needs_gripsense,
        .sub_option_shown = [] { return gyro_camera_shown() && gamepad_has_capsense_grip(); },
    },
    {
        .id = "gamepad_gyro_tightening",
        .key = "GamepadGyroTightening",
        .label = "Gyro tightening",
        .tooltip = "Slows small gyro movements to steady aim.",
        .category = Cat::Input,
        .subcategory = "Gyro",
        .widget = Wid::Slider,
        .access = AccFloat{&AGS::gamepad_gyro_tightening, nullptr, 0.0f, 100.0f},
        .console_cmd = "cl_gyro_tightening",
        .ui_nudge = 1.0f,
        .ui_decimals = 1,
        .unavailable_reason = needs_gyro_enabled,
        .sub_option_shown = gyro_camera_shown,
    },
    {
        .id = "gamepad_gyro_smoothing",
        .key = "GamepadGyroSmoothing",
        .label = "Gyro smoothing",
        .tooltip = "Smooths gyro camera input.",
        .category = Cat::Input,
        .subcategory = "Gyro",
        .widget = Wid::Slider,
        .access = AccFloat{&AGS::gamepad_gyro_smoothing, nullptr, 0.0f, 100.0f},
        .console_cmd = "cl_gyro_smoothing",
        .ui_nudge = 1.0f,
        .ui_decimals = 1,
        .unavailable_reason = needs_gyro_enabled,
        .sub_option_shown = gyro_camera_shown,
    },
    {
        .id = "gamepad_gyro_vh_mixer",
        .key = "GamepadGyroVHMixer",
        .label = "Gyro vertical / horizontal ratio",
        .tooltip = "Reduces vertical or horizontal gyro sensitivity. Negative values reduce vertical, positive "
                   "values horizontal.",
        .category = Cat::Input,
        .subcategory = "Gyro",
        .widget = Wid::Slider,
        .access = AccInt{&AGS::gamepad_gyro_vh_mixer, nullptr, -100, 100},
        .console_cmd = "cl_gyro_vh",
        .ui_nudge = 5.0f,
        .ui_suffix = "%",
        .ui_zero_label = "1:1",
        .unavailable_reason = needs_gyro_enabled,
        .sub_option_shown = gyro_camera_shown,
    },
    {
        .id = "gamepad_gyro_space",
        .key = "GamepadGyroSpace",
        .label = "Gyro space",
        .tooltip = "How controller rotation turns the view.",
        .category = Cat::Input,
        .subcategory = "Gyro",
        .widget = Wid::Enum,
        .access = AccInt{&AGS::gamepad_gyro_space, nullptr, 0, 4},
        ENUM_LABELS(labels_gyro_space),
        .console_cmd = "cl_gyro_space",
        .unavailable_reason = needs_gyro_enabled,
        .sub_option_shown = gyro_camera_shown,
    },
    {
        .id = "gamepad_gyro_invert_x",
        .key = "GamepadGyroInvertX",
        .label = "Invert gyro X",
        .tooltip = "Invert horizontal gyro movement.",
        .category = Cat::Input,
        .subcategory = "Gyro",
        .widget = Wid::Toggle,
        .access = AccBool{&AGS::gamepad_gyro_invert_x},
        .console_cmd = "cl_gyro_invert_x",
        .unavailable_reason = needs_gyro_enabled,
        .sub_option_shown = gyro_camera_shown,
    },
    {
        .id = "gamepad_gyro_invert_y",
        .key = "GamepadGyroInvertY",
        .label = "Invert gyro Y",
        .tooltip = "Invert vertical gyro movement.",
        .category = Cat::Input,
        .subcategory = "Gyro",
        .widget = Wid::Toggle,
        .access = AccBool{&AGS::gamepad_gyro_invert_y},
        .console_cmd = "cl_gyro_invert_y",
        .unavailable_reason = needs_gyro_enabled,
        .sub_option_shown = gyro_camera_shown,
    },
    {
        .id = "gamepad_gyro_autocalibration",
        .key = "GamepadGyroAutocalibrationMode",
        .label = "Gyro auto-calibration",
        .tooltip = "Detects motion sensor noise to prevent gyro drift.",
        .category = Cat::Input,
        .subcategory = "Gyro",
        .widget = Wid::Enum,
        .access = AccInt{&AGS::gamepad_gyro_autocalibration_mode, nullptr, 0, 2},
        .apply = gyro_update_calibration_mode,
        ENUM_LABELS(labels_gyro_autocalibration),
        .console_cmd = "cl_gyro_autocalibration",
        .unavailable_reason = needs_motion_sensors,
    },
    {
        .id = "gamepad_joy_camera",
        .key = "GamepadJoyCamera",
        .label = "Flick stick camera",
        .tooltip = "Flick the camera stick to face a direction, then rotate it to turn. Best paired with gyro or "
                   "mouse aiming.",
        .category = Cat::Input,
        .subcategory = "Flick stick",
        .widget = Wid::Toggle,
        .access = AccBool{&AGS::gamepad_joy_camera},
        .console_cmd = "cl_joy_flickstick",
    },
    {
        .id = "gamepad_flickstick_sweep",
        .key = "GamepadFlickstickSweep",
        .label = "Flick stick sweep",
        .tooltip = "How fast the view turns when rotating the stick.",
        .category = Cat::Input,
        .subcategory = "Flick stick",
        .widget = Wid::Slider,
        .access = AccFloat{&AGS::gamepad_flickstick_sweep, nullptr, 0.01f, 6.0f},
        .console_cmd = "cl_joy_flickstick_sweep",
        .ui_nudge = 0.05f,
        .ui_decimals = 2,
        .unavailable_reason = needs_flick_stick,
        .sub_option_shown = flick_stick_shown,
    },
    {
        .id = "gamepad_flickstick_deadzone",
        .key = "GamepadFlickstickDeadzone",
        .label = "Flick stick deadzone",
        .tooltip = "Stick range that must be crossed to start a flick.",
        .category = Cat::Input,
        .subcategory = "Flick stick",
        .widget = Wid::Slider,
        .access = AccFloat{&AGS::gamepad_flickstick_deadzone, nullptr, 0.0f, 0.9f},
        .console_cmd = "cl_joy_flickstick_deadzone",
        .ui_nudge = 0.01f,
        .ui_decimals = 2,
        .unavailable_reason = needs_flick_stick,
        .sub_option_shown = flick_stick_shown,
    },
    {
        .id = "gamepad_flickstick_release_deadzone",
        .key = "GamepadFlickstickReleaseDeadzone",
        .label = "Flick stick release deadzone",
        .tooltip = "Stick range below which a flick ends and the stick is released.",
        .category = Cat::Input,
        .subcategory = "Flick stick",
        .widget = Wid::Slider,
        .access = AccFloat{&AGS::gamepad_flickstick_release_deadzone, nullptr, 0.0f, 0.9f},
        .console_cmd = "cl_joy_flickstick_release_deadzone",
        .ui_nudge = 0.01f,
        .ui_decimals = 2,
        .unavailable_reason = needs_flick_stick,
        .sub_option_shown = flick_stick_shown,
    },
    {
        .id = "gamepad_flickstick_smoothing",
        .key = "GamepadFlickstickSmoothing",
        .label = "Flick stick smoothing",
        .tooltip = "Smooths flick turning.",
        .category = Cat::Input,
        .subcategory = "Flick stick",
        .widget = Wid::Slider,
        .access = AccFloat{&AGS::gamepad_flickstick_smoothing, nullptr, 0.0f, 1.0f},
        .console_cmd = "cl_joy_flickstick_smoothing",
        .ui_nudge = 0.01f,
        .ui_decimals = 2,
        .unavailable_reason = needs_flick_stick,
        .sub_option_shown = flick_stick_shown,
    },
    {
        .id = "gamepad_flickstick_invert",
        .key = "GamepadFlickstickInvert",
        .label = "Invert flick stick",
        .tooltip = "Invert flick stick turning.",
        .category = Cat::Input,
        .subcategory = "Flick stick",
        .widget = Wid::Toggle,
        .access = AccBool{&AGS::gamepad_flickstick_invert},
        .console_cmd = "cl_joy_flickstick_invert",
        .unavailable_reason = needs_flick_stick,
        .sub_option_shown = flick_stick_shown,
    },
    {
        .id = "gamepad_flickstick_allow_scoped",
        .key = "GamepadFlickstickAllowScoped",
        .label = "Flick stick while zoomed",
        .tooltip = "Allow flicking while zoomed or scanning.",
        .category = Cat::Input,
        .subcategory = "Flick stick",
        .widget = Wid::Toggle,
        .access = AccBool{&AGS::gamepad_flickstick_allow_scoped},
        .console_cmd = "cl_joy_flickstick_allow_scoped",
        .unavailable_reason = needs_flick_stick,
        .sub_option_shown = flick_stick_shown,
    },
    {
        .id = "gamepad_joy_menu_cursor_sensitivity",
        .key = "GamepadJoyMenuCursorSensitivity",
        .label = "Stick cursor sensitivity",
        .tooltip = "How fast the stick moves the menu cursor.",
        .category = Cat::Input,
        .subcategory = "Controller menus",
        .widget = Wid::Slider,
        .access = AccFloat{&AGS::gamepad_joy_menu_cursor_sensitivity, nullptr, 0.0f, 3.0f},
        .flags = SF_ADVANCED,
        .console_cmd = "cl_joy_menu_cursor_sens",
        .ui_nudge = 0.05f,
        .ui_decimals = 2,
        .ui_zero_label = "Off",
    },
    {
        .id = "gamepad_gyro_menu_cursor_sens",
        .key = "GamepadGyroCursorSensitivity",
        .label = "Gyro cursor sensitivity",
        .tooltip = "How fast the gyro moves the menu cursor. Click the cursor stick in a menu to turn the gyro "
                   "cursor on or off.",
        .category = Cat::Input,
        .subcategory = "Controller menus",
        .widget = Wid::Slider,
        .access = AccFloat{&AGS::gamepad_gyro_menu_cursor_sensitivity, nullptr, 0.0f, 3.0f},
        .flags = SF_ADVANCED,
        .apply = gyro_update_calibration_mode,
        .console_cmd = "cl_gyro_menu_cursor_sens",
        .ui_nudge = 0.05f,
        .ui_decimals = 2,
        .ui_zero_label = "Off",
        .unavailable_reason = needs_motion_sensors,
    },
    {
        .id = "gamepad_touchpad_menu_cursor_sensitivity",
        .key = "GamepadTouchpadMenuCursorSensitivity",
        .label = "Touchpad cursor sensitivity",
        .tooltip = "How fast the touchpad moves the menu cursor.",
        .category = Cat::Input,
        .subcategory = "Controller menus",
        .widget = Wid::Slider,
        .access = AccFloat{&AGS::gamepad_touchpad_menu_cursor_sensitivity, nullptr, 0.0f, 3.0f},
        .flags = SF_ADVANCED,
        .console_cmd = "cl_joy_touchpad_menu_cursor_sens",
        .ui_nudge = 0.05f,
        .ui_decimals = 2,
        .ui_zero_label = "Off",
        .unavailable_reason = needs_touchpad,
    },
    {
        .id = "gamepad_rumble_intensity",
        .key = "GamepadRumble",
        .label = "Rumble intensity",
        .tooltip = "Strength of controller rumble.",
        .category = Cat::Input,
        .subcategory = "Rumble and lightbar",
        .widget = Wid::Slider,
        .access = AccFloat{&AGS::gamepad_rumble_intensity, nullptr, 0.0f, 1.0f},
        .console_cmd = "cl_joy_rumble",
        .ui_nudge = 0.05f,
        .ui_decimals = 2,
        .ui_zero_label = "Off",
    },
    {
        .id = "gamepad_trigger_rumble_intensity",
        .key = "GamepadTriggerRumble",
        .label = "Trigger rumble intensity",
        .tooltip = "Strength of trigger rumble. Only used for weapons.",
        .category = Cat::Input,
        .subcategory = "Rumble and lightbar",
        .widget = Wid::Slider,
        .access = AccFloat{&AGS::gamepad_trigger_rumble_intensity, nullptr, 0.0f, 1.0f},
        .console_cmd = "cl_joy_rumble_triggers",
        .ui_nudge = 0.05f,
        .ui_decimals = 2,
        .ui_zero_label = "Off",
        .unavailable_reason = needs_trigger_rumble,
    },
    {
        .id = "gamepad_rumble_vibration_filter",
        .key = "GamepadRumbleVibrationFilter",
        .label = "Vibration filter",
        .tooltip = "Reduces low-frequency rumble, which disturbs the gyro camera or simultaneous inputs. Auto applies it while gyro camera"
                   " is on.",
        .category = Cat::Input,
        .subcategory = "Rumble and lightbar",
        .widget = Wid::Enum,
        .access = AccInt{&AGS::gamepad_rumble_vibration_filter, nullptr, 0, 2},
        ENUM_LABELS(labels_rumble_filter),
        .console_cmd = "cl_joy_rumble_vibration_filter",
        .unavailable_reason = needs_body_rumble,
    },
    {
        .id = "gamepad_weapon_rumble_enabled",
        .key = "GamepadWeaponRumble",
        .label = "Weapon rumble",
        .tooltip = "Vibrate when firing weapons.",
        .category = Cat::Input,
        .subcategory = "Rumble and lightbar",
        .widget = Wid::Toggle,
        .access = AccBool{&AGS::gamepad_weapon_rumble_enabled},
        .console_cmd = "cl_joy_rumble_weapon",
        .unavailable_reason = needs_weapon_rumble_output,
    },
    {
        .id = "gamepad_environmental_rumble_enabled",
        .key = "GamepadEnvironmentalRumble",
        .label = "Damage rumble",
        .tooltip = "Vibrate when taking melee, explosive or fire damage. Only in single player and when hosting.",
        .category = Cat::Input,
        .subcategory = "Rumble and lightbar",
        .widget = Wid::Toggle,
        .access = AccBool{&AGS::gamepad_environmental_rumble_enabled},
        .console_cmd = "cl_joy_rumble_environmental",
        .unavailable_reason = needs_body_rumble,
    },
    {
        .id = "gamepad_rumble_when_primary",
        .key = "GamepadRumbleWhenPrimary",
        .label = "Rumble only when using controller",
        .tooltip = "No rumble while the keyboard or mouse was used last. Turn off when using both at once.",
        .category = Cat::Input,
        .subcategory = "Rumble and lightbar",
        .widget = Wid::Toggle,
        .access = AccBool{&AGS::gamepad_rumble_when_primary},
        .console_cmd = "cl_joy_rumble_when_primary",
        .unavailable_reason = needs_weapon_rumble_output,
    },
    {
        .id = "gamepad_lightbar_effects",
        .key = "GamepadLightbarEffect",
        .label = "Lightbar health",
        .tooltip = "Show health on the controller lightbar.",
        .category = Cat::Input,
        .subcategory = "Rumble and lightbar",
        .widget = Wid::Toggle,
        .access = AccBool{&AGS::gamepad_lightbar_effects},
        .flags = SF_ADVANCED,
        .console_cmd = "cl_joy_led",
        .unavailable_reason = needs_led,
    },
    {
        .id = "joy_reset",
        .label = "Reconnect controller",
        .tooltip = "Reconnects the controller.",
        .category = Cat::Input,
        .subcategory = "Controller troubleshooting",
        .widget = Wid::Action,
        .flags = SF_ADVANCED,
        .persistence = Pers::None,
        .apply = reconnect_controller,
        .action_label = "RECONNECT",
        .unavailable_reason = needs_connected_controller,
    },
    {
        .id = "gyro_reset_full",
        .label = "Reset gyro calibration",
        .tooltip = "Clears the learned gyro offset and calibrates again.",
        .category = Cat::Input,
        .subcategory = "Controller troubleshooting",
        .widget = Wid::Action,
        .flags = SF_ADVANCED,
        .persistence = Pers::None,
        .apply = gyro_reset,
        .unavailable_reason = needs_motion_sensors,
    },
    {
        .id = "gyro_reset_partial",
        .label = "Recalibrate gyro (keep offset)",
        .tooltip = "Calibrates the gyro again, starting from the learned offset.",
        .category = Cat::Input,
        .subcategory = "Controller troubleshooting",
        .widget = Wid::Action,
        .flags = SF_ADVANCED,
        .persistence = Pers::None,
        .apply = gyro_recalibrate,
        .unavailable_reason = needs_motion_sensors,
    },
};

} // namespace

std::span<const SettingRow> settings_rows_input()
{
    return {rows, std::size(rows)};
}
