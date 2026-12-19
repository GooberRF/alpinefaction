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
const char* const labels_gyro_autocalibration[] = {"Off", "Menu only", "Always"};
const char* const labels_gyro_ratcheting[] = {"Always", "Hold (off)", "Hold (on)", "Toggle", "Touch (on)", "Touch (off)", "Grip (on)", "Grip (off)"};
const char* const labels_gyro_gripsense[] = {"Off", "Any", "Both", "Left", "Right"};
const char* const labels_rumble_filter[] = {"Off", "Auto", "On"};
const char* const labels_touchpad_filter[] = {"Auto", "On", "Off"};

const char* needs_motion_sensors()
{
    return gamepad_is_motionsensors_supported() ? nullptr : "controller doesn't detect motion sensors";
}

const char* needs_touchpad()
{
    return gamepad_is_touchpad_supported() ? nullptr : "controller doesn't detect touchpad";
}

const char* needs_capsense_grip()
{
    return gamepad_has_capsense_grip() ? nullptr : "controller doesn't detect grip sensing";
}

bool gyro_ratcheting_offered(int value)
{
    if (value >= 6) {
        return gamepad_has_capsense_grip();
    }
    return value < 4 || gamepad_is_touchpad_supported() || gamepad_has_capsense_stick()
        || gamepad_has_capsense_grip();
}

bool gyro_camera_shown()
{
    return g_alpine_game_config.gamepad_gyro_enabled && gamepad_is_motionsensors_supported();
}

bool flick_stick_shown()
{
    return g_alpine_game_config.gamepad_joy_camera;
}

const char* needs_dual_touchpads()
{
    return gamepad_has_dual_touchpads() ? nullptr : "controller doesn't detect two touchpads";
}

const char* needs_touchpad_camera()
{
    if (!gamepad_touchpad_camera_available())
        return "enable single touchpad camera or connect a dual-touchpad controller";
    return g_alpine_game_config.gamepad_touchpad_sensitivity > 0.0f ? nullptr : "set Touchpad camera sensitivity first";
}

const char* needs_touchpad_camera_device()
{
    return gamepad_touchpad_camera_available() ? nullptr : "enable single touchpad camera or connect a dual-touchpad controller";
}

const char* needs_gyro_enabled()
{
    if (const char* reason = needs_motion_sensors()) {
        return reason;
    }
    return g_alpine_game_config.gamepad_gyro_enabled ? nullptr : "turn on Gyro camera first";
}

const char* needs_gripsense()
{
    if (const char* reason = needs_gyro_enabled()) {
        return reason;
    }
    if (const char* reason = needs_capsense_grip()) {
        return reason;
    }
    return g_alpine_game_config.gamepad_gyro_ratcheting >= 4 ? nullptr
        : "set Gyro ratcheting to either Touch or Grip mode first";
}

const char* needs_trigger_rumble()
{
    return gamepad_is_trigger_rumble_supported() ? nullptr : "controller doesn't detect trigger rumble";
}

const char* needs_body_rumble()
{
    return g_alpine_game_config.gamepad_rumble_intensity > 0.0f ? nullptr : "turn on Rumble intensity first";
}

const char* needs_weapon_rumble_output()
{
    return g_alpine_game_config.gamepad_rumble_intensity > 0.0f
        || (g_alpine_game_config.gamepad_trigger_rumble_intensity > 0.0f && gamepad_is_trigger_rumble_supported())
        ? nullptr : "turn on Rumble or Trigger Rumble intensity first";
}

const char* needs_flick_stick()
{
    return g_alpine_game_config.gamepad_joy_camera ? nullptr : "turn on Flick stick camera first";
}

const char* needs_standard_stick()
{
    return g_alpine_game_config.gamepad_joy_camera ? "not used with Flick stick camera" : nullptr;
}

void describe_camera_sensitivity(std::string& text)
{
    if (g_alpine_game_config.gamepad_joy_camera) {
        text = "Flick Stick is enabled, Camera sensitivity only affects vehicles.";
    }
}

void describe_gyro_ratcheting(std::string& text)
{
    const int mode = g_alpine_game_config.gamepad_gyro_ratcheting;
    if ((mode == 4 || mode == 5) && !gyro_ratcheting_offered(mode)) {
        text = "(No touch sensing detected; Always On is active until touch sensing is available.) " + text;
    }
    else if (mode >= 6 && needs_capsense_grip()) {
        text = "(No grip sensing detected; Always On is now active until a controller with gripsense is available.) " + text;
    }
    else if (g_alpine_game_config.gamepad_gyro_ratcheting >= 1
        && g_alpine_game_config.gamepad_gyro_ratcheting <= 3
        && alpine_control_start_index() >= 0
        && static_cast<int>(get_af_control(rf::AlpineControlConfigAction::AF_ACTION_GYRO_RATCHETING))
            < bind_context_binding_count()
        && !gyro_ratcheting_has_binding()) {
        text = "(Assign the Gyro Ratcheting action in Bindings.) " + text;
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
        .label = "Joystick camera sensitivity",
        .tooltip = "How fast the view turns with joystick",
        .category = Cat::Input,
        .subcategory = "Controller",
        .widget = Wid::Slider,
        .access = AccFloat{&AGS::gamepad_joy_sensitivity, nullptr, 0.0f, 100.0f},
        .console_cmd = "joy_sens",
        .ui_min = 0.0f,
        .ui_max = 10.0f,
        .ui_nudge = 0.1f,
        .ui_decimals = 2,
        .describe = describe_camera_sensitivity,
    },
    {
        .id = "gamepad_joy_scope_sens",
        .key = "GamepadScopeSensitivityModifier",
        .label = "Joystick scope sensitivity",
        .tooltip = "Controller stick sensitivity multiplier while zoomed.",
        .category = Cat::Input,
        .subcategory = "Controller",
        .widget = Wid::Slider,
        .access = AccFloat{&AGS::gamepad_scope_sensitivity_modifier, &AGS::set_gamepad_scope_sens_mod,
            AGS::min_sens_mod, AGS::max_sens_mod},
        .console_cmd = "joy_scope_sens",
        .ui_min = 0.1f,
        .ui_max = 3.0f,
        .ui_nudge = 0.05f,
        .ui_decimals = 2,
    },
    {
        .id = "gamepad_joy_scanner_sens",
        .key = "GamepadScannerSensitivityModifier",
        .label = "Joystick scanner sensitivity",
        .tooltip = "Controller stick sensitivity multiplier in the rail driver scanner.",
        .category = Cat::Input,
        .subcategory = "Controller",
        .widget = Wid::Slider,
        .access = AccFloat{&AGS::gamepad_scanner_sensitivity_modifier, &AGS::set_gamepad_scanner_sens_mod,
            AGS::min_sens_mod, AGS::max_sens_mod},
        .console_cmd = "joy_scanner_sens",
        .ui_min = 0.1f,
        .ui_max = 3.0f,
        .ui_nudge = 0.05f,
        .ui_decimals = 2,
    },
    {
        .id = "gamepad_move_deadzone",
        .key = "GamepadMoveDeadzone",
        .label = "Joystick movement deadzone",
        .tooltip = "Joystick movement range ignored as drift.",
        .category = Cat::Input,
        .subcategory = "Controller",
        .widget = Wid::Slider,
        .access = AccFloat{&AGS::gamepad_move_deadzone, nullptr, 0.0f, 0.9f},
        .console_cmd = "joy_move_deadzone",
        .ui_nudge = 0.01f,
        .ui_decimals = 2,
    },
    {
        .id = "gamepad_look_deadzone",
        .key = "GamepadLookDeadzone",
        .label = "Joystick camera deadzone",
        .tooltip = "Joystick camera range ignored as drift.",
        .category = Cat::Input,
        .subcategory = "Controller",
        .widget = Wid::Slider,
        .access = AccFloat{&AGS::gamepad_look_deadzone, nullptr, 0.0f, 0.9f},
        .console_cmd = "joy_camera_deadzone",
        .ui_nudge = 0.01f,
        .ui_decimals = 2,
        .unavailable_reason = needs_standard_stick,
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
        .console_cmd = "joy_camera_invert_x",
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
        .console_cmd = "joy_camera_invert_y",
    },
    {
        .id = "gamepad_swap_sticks",
        .key = "GamepadSwapSticks",
        .label = "Swap sticks",
        .tooltip = "Swaps joysticks for gameplay and menu cursor/scrolling.",
        .category = Cat::Input,
        .subcategory = "Controller",
        .widget = Wid::Toggle,
        .access = AccBool{&AGS::gamepad_swap_sticks},
        .console_cmd = "joy_swap_sticks",
    },
    {
        .id = "gamepad_touchpad_sensitivity",
        .key = "GamepadTouchpadSensitivity",
        .label = "Touchpad camera sensitivity",
        .tooltip = "How fast the view turns per one full swipe (in camera degrees).",
        .category = Cat::Input,
        .subcategory = "Controller - Touchpad",
        .widget = Wid::Slider,
        .access = AccFloat{&AGS::gamepad_touchpad_sensitivity, nullptr, 0.0f, 720.0f},
        .console_cmd = "touchpad_sens",
        .ui_min = 0.0f,
        .ui_max = 360.0f,
        .ui_nudge = 5.0f,
        .ui_decimals = 0,
        .ui_zero_label = "Off",
        .unavailable_reason = needs_touchpad_camera_device,
    },
    {
        .id = "gamepad_scope_touchpad_sens",
        .key = "GamepadScopeTouchpadSensitivityModifier",
        .label = "Touchpad scope sensitivity",
        .tooltip = "Touchpad camera sensitivity multiplier while zoomed.",
        .category = Cat::Input,
        .subcategory = "Controller - Touchpad",
        .widget = Wid::Slider,
        .access = AccFloat{&AGS::gamepad_scope_touchpad_sensitivity_modifier, &AGS::set_gamepad_scope_touchpad_sens_mod,
            AGS::min_sens_mod, AGS::max_sens_mod},
        .console_cmd = "touchpad_scope_sens",
        .ui_min = 0.1f,
        .ui_max = 3.0f,
        .ui_nudge = 0.05f,
        .ui_decimals = 2,
        .unavailable_reason = needs_touchpad_camera,
    },
    {
        .id = "gamepad_scanner_touchpad_sens",
        .key = "GamepadScannerTouchpadSensitivityModifier",
        .label = "Touchpad scanner sensitivity",
        .tooltip = "Touchpad camera sensitivity multiplier while using the scanner.",
        .category = Cat::Input,
        .subcategory = "Controller - Touchpad",
        .widget = Wid::Slider,
        .access = AccFloat{&AGS::gamepad_scanner_touchpad_sensitivity_modifier, &AGS::set_gamepad_scanner_touchpad_sens_mod,
            AGS::min_sens_mod, AGS::max_sens_mod},
        .console_cmd = "touchpad_scanner_sens",
        .ui_min = 0.1f,
        .ui_max = 3.0f,
        .ui_nudge = 0.05f,
        .ui_decimals = 2,
        .unavailable_reason = needs_touchpad_camera,
    },
    {
        .id = "gamepad_touchpad_filter",
        .key = "GamepadTouchpadFilter",
        .label = "Touchpad Filter",
        .tooltip = "Filter Touchpad input for camera controls. Auto applies filters for dual-touchpad controllers.",
        .category = Cat::Input,
        .subcategory = "Controller - Touchpad",
        .widget = Wid::Enum,
        .access = AccInt{&AGS::gamepad_touchpad_filter, nullptr, 0, 2},
        .flags = SF_ADVANCED,
        ENUM_LABELS(labels_touchpad_filter),
        .console_cmd = "touchpad_filter",
        .unavailable_reason = needs_touchpad_camera,
    },
    {
        .id = "gamepad_touchpad_smoothing",
        .key = "GamepadTouchpadSmoothing",
        .label = "Touchpad smoothing",
        .tooltip = "Smooths touchpad movement.",
        .category = Cat::Input,
        .subcategory = "Controller - Touchpad",
        .widget = Wid::Slider,
        .access = AccFloat{&AGS::gamepad_touchpad_smoothing, nullptr, 0.0f, 100.0f},
        .console_cmd = "touchpad_smoothing",
        .ui_nudge = 1.0f,
        .ui_decimals = 0,
        .unavailable_reason = needs_touchpad_camera,
    },
    {
        .id = "gamepad_touchpad_invert_y",
        .key = "GamepadTouchpadInvertY",
        .label = "Invert touchpad Y",
        .tooltip = "Invert vertical touchpad camera.",
        .category = Cat::Input,
        .subcategory = "Controller - Touchpad",
        .widget = Wid::Toggle,
        .access = AccBool{&AGS::gamepad_touchpad_invert_y},
        .console_cmd = "touchpad_invert_y",
        .unavailable_reason = needs_touchpad_camera,
    },
    {
        .id = "gamepad_swap_touchpads",
        .key = "GamepadSwapTouchpads",
        .label = "Swap touchpads",
        .tooltip = "Swaps Trackpad for gameplay and menu cursor/scrolling.",
        .category = Cat::Input,
        .subcategory = "Controller - Touchpad",
        .widget = Wid::Toggle,
        .access = AccBool{&AGS::gamepad_swap_touchpads},
        .console_cmd = "swap_touchpads",
        .unavailable_reason = needs_dual_touchpads,
    },
    {
        .id = "gamepad_single_touchpad_camera",
        .key = "GamepadSingleTouchpadCamera",
        .label = "Touchpad Camera (single touchpad)",
        .tooltip = "Enables Touchpad Camera using a single-touchpad.",
        .category = Cat::Input,
        .subcategory = "Controller - Touchpad",
        .widget = Wid::Toggle,
        .access = AccBool{&AGS::gamepad_single_touchpad_camera},
        .flags = SF_ADVANCED,
        .console_cmd = "touchpad_single_camera",
        .unavailable_reason = needs_touchpad,
    },
    {
        .id = "gamepad_gyro_enabled",
        .key = "GamepadGyroEnabled",
        .label = "Gyro camera",
        .tooltip = "Move the Camera by tilting the controller.",
        .category = Cat::Input,
        .subcategory = "Controller - Gyro",
        .widget = Wid::Toggle,
        .access = AccBool{&AGS::gamepad_gyro_enabled},
        .apply = gyro_update_calibration_mode,
        .console_cmd = "gyro_camera",
        .unavailable_reason = needs_motion_sensors,
    },
    {
        .id = "gamepad_gyro_vehicle_camera",
        .key = "GamepadGyroVehicleEnabled",
        .label = "Gyro vehicle camera",
        .tooltip = "Enables gyro camera while using vehicle.",
        .category = Cat::Input,
        .subcategory = "Controller - Gyro",
        .widget = Wid::Toggle,
        .access = AccBool{&AGS::gamepad_gyro_vehicle_camera},
        .flags = SF_ADVANCED,
        .console_cmd = "gyro_vehicle_camera",
        .unavailable_reason = needs_gyro_enabled,
        .sub_option_shown = gyro_camera_shown,
    },
    {
        .id = "gamepad_gyro_sensitivity",
        .key = "GamepadGyroCameraSensitivity",
        .label = "Gyro sensitivity",
        .tooltip = "How fast the view turns while tilting the controller.",
        .category = Cat::Input,
        .subcategory = "Controller - Gyro",
        .widget = Wid::Slider,
        .access = AccFloat{&AGS::gamepad_gyro_sensitivity, nullptr, 0.0f, 100.0f},
        .console_cmd = "gyro_sens",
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
        .label = "Gyro camera acceleration",
        .tooltip = "Increase gyro camera's core sensitivity based on movement speed.",
        .category = Cat::Input,
        .subcategory = "Controller - Gyro",
        .widget = Wid::Slider,
        .access = AccFloat{&AGS::gamepad_gyro_acceleration, nullptr, 0.0f, 10.0f},
        .flags = SF_ADVANCED,
        .console_cmd = "gyro_acceleration",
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
        .subcategory = "Controller - Gyro",
        .widget = Wid::Slider,
        .access = AccFloat{&AGS::gamepad_scope_gyro_sensitivity_modifier, &AGS::set_gamepad_scope_gyro_sens_mod,
            AGS::min_sens_mod, AGS::max_sens_mod},
        .console_cmd = "gyro_scope_sens",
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
        .tooltip = "Gyro sensitivity multiplier in the rail driver scanner.",
        .category = Cat::Input,
        .subcategory = "Controller - Gyro",
        .widget = Wid::Slider,
        .access = AccFloat{&AGS::gamepad_scanner_gyro_sensitivity_modifier, &AGS::set_gamepad_scanner_gyro_sens_mod,
            AGS::min_sens_mod, AGS::max_sens_mod},
        .console_cmd = "gyro_scanner_sens",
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
        .tooltip = "When gyro camera is active: can it be always enabled, held, toggled or touched.",
        .category = Cat::Input,
        .subcategory = "Controller - Gyro",
        .widget = Wid::Enum,
        .access = AccInt{&AGS::gamepad_gyro_ratcheting, nullptr, 0, 7},
        ENUM_LABELS(labels_gyro_ratcheting),
        .enum_offered = gyro_ratcheting_offered,
        .console_cmd = "gyro_ratcheting",
        .unavailable_reason = needs_gyro_enabled,
        .describe = describe_gyro_ratcheting,
        .sub_option_shown = gyro_camera_shown,
    },
    {
        .id = "gamepad_gyro_gripsense",
        .key = "GamepadGyroGripsense",
        .label = "Gripsense activation",
        .tooltip = "Choose which gripsense sensors to activate.",
        .category = Cat::Input,
        .subcategory = "Controller - Gyro",
        .widget = Wid::Enum,
        .access = AccInt{&AGS::gamepad_gyro_gripsense, nullptr, 0, 4},
        ENUM_LABELS(labels_gyro_gripsense),
        .unavailable_reason = needs_gripsense,
        .sub_option_shown = [] { return gyro_camera_shown() && gamepad_has_capsense_grip(); },
    },
    {
        .id = "gamepad_gyro_tightening",
        .key = "GamepadGyroTightening",
        .label = "Gyro tightening",
        .tooltip = "Reduces camera speed based on gyro's slower movements.",
        .category = Cat::Input,
        .subcategory = "Controller - Gyro",
        .widget = Wid::Slider,
        .access = AccFloat{&AGS::gamepad_gyro_tightening, nullptr, 0.0f, 100.0f},
        .console_cmd = "gyro_tightening",
        .ui_nudge = 1.0f,
        .ui_decimals = 1,
        .unavailable_reason = needs_gyro_enabled,
        .sub_option_shown = gyro_camera_shown,
    },
    {
        .id = "gamepad_gyro_smoothing",
        .key = "GamepadGyroSmoothing",
        .label = "Gyro smoothing",
        .tooltip = "Smoothes gyro camera movements.",
        .category = Cat::Input,
        .subcategory = "Controller - Gyro",
        .widget = Wid::Slider,
        .access = AccFloat{&AGS::gamepad_gyro_smoothing, nullptr, 0.0f, 100.0f},
        .console_cmd = "gyro_smoothing",
        .ui_nudge = 1.0f,
        .ui_decimals = 1,
        .unavailable_reason = needs_gyro_enabled,
        .sub_option_shown = gyro_camera_shown,
    },
    {
        .id = "gamepad_gyro_vh_mixer",
        .key = "GamepadGyroVHMixer",
        .label = "Gyro vertical / horizontal ratio",
        .tooltip = "Reduces gyro's vertical or horizontal camera sensitivity. Negative values reduce vertical gyro movement, positive values reduce horizontal.",
        .category = Cat::Input,
        .subcategory = "Controller - Gyro",
        .widget = Wid::Slider,
        .access = AccInt{&AGS::gamepad_gyro_vh_mixer, nullptr, -100, 100},
        .console_cmd = "gyro_vh",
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
        .tooltip = "How controller's raw motion input converts to view rotation.",
        .category = Cat::Input,
        .subcategory = "Controller - Gyro",
        .widget = Wid::Enum,
        .access = AccInt{&AGS::gamepad_gyro_space, nullptr, 0, 4},
        ENUM_LABELS(labels_gyro_space),
        .console_cmd = "gyro_space",
        .unavailable_reason = needs_gyro_enabled,
        .sub_option_shown = gyro_camera_shown,
    },
    {
        .id = "gamepad_gyro_invert_x",
        .key = "GamepadGyroInvertX",
        .label = "Invert gyro X",
        .tooltip = "Invert horizontal gyro camera.",
        .category = Cat::Input,
        .subcategory = "Controller - Gyro",
        .widget = Wid::Toggle,
        .access = AccBool{&AGS::gamepad_gyro_invert_x},
        .console_cmd = "gyro_invert_x",
        .unavailable_reason = needs_gyro_enabled,
        .sub_option_shown = gyro_camera_shown,
    },
    {
        .id = "gamepad_gyro_invert_y",
        .key = "GamepadGyroInvertY",
        .label = "Invert gyro Y",
        .tooltip = "Invert vertical gyro camera.",
        .category = Cat::Input,
        .subcategory = "Controller - Gyro",
        .widget = Wid::Toggle,
        .access = AccBool{&AGS::gamepad_gyro_invert_y},
        .console_cmd = "gyro_invert_y",
        .unavailable_reason = needs_gyro_enabled,
        .sub_option_shown = gyro_camera_shown,
    },
    {
        .id = "gamepad_gyro_autocalibration",
        .key = "GamepadGyroAutocalibrationMode",
        .label = "Gyro auto-calibration",
        .tooltip = "Detects motion sensor noise to prevent gyro drift.",
        .category = Cat::Input,
        .subcategory = "Controller - Gyro",
        .widget = Wid::Enum,
        .access = AccInt{&AGS::gamepad_gyro_autocalibration_mode, nullptr, 0, 2},
        .apply = gyro_update_calibration_mode,
        ENUM_LABELS(labels_gyro_autocalibration),
        .console_cmd = "gyro_autocalibration",
        .unavailable_reason = needs_motion_sensors,
    },
    {
        .id = "gamepad_joy_camera",
        .key = "GamepadJoyCamera",
        .label = "Flick stick camera",
        .tooltip = "Control the camera by flicking and rotating the camera stick. Gyro Aiming or Mixed Input is recommended",
        .category = Cat::Input,
        .subcategory = "Controller - Flick Stick",
        .widget = Wid::Toggle,
        .access = AccBool{&AGS::gamepad_joy_camera},
        .console_cmd = "joy_flickstick",
    },
    {
        .id = "gamepad_flickstick_sweep",
        .key = "GamepadFlickstickSweep",
        .label = "Flick stick sweep",
        .tooltip = "How fast the Camera turns when rotating the stick.",
        .category = Cat::Input,
        .subcategory = "Controller - Flick Stick",
        .widget = Wid::Slider,
        .access = AccFloat{&AGS::gamepad_flickstick_sweep, nullptr, 0.01f, 6.0f},
        .console_cmd = "joy_flickstick_sweep",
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
        .subcategory = "Controller - Flick Stick",
        .widget = Wid::Slider,
        .access = AccFloat{&AGS::gamepad_flickstick_deadzone, nullptr, 0.0f, 0.9f},
        .console_cmd = "joy_flickstick_deadzone",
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
        .subcategory = "Controller - Flick Stick",
        .widget = Wid::Slider,
        .access = AccFloat{&AGS::gamepad_flickstick_release_deadzone, nullptr, 0.0f, 0.9f},
        .console_cmd = "joy_flickstick_release_deadzone",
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
        .subcategory = "Controller - Flick Stick",
        .widget = Wid::Slider,
        .access = AccFloat{&AGS::gamepad_flickstick_smoothing, nullptr, 0.0f, 1.0f},
        .console_cmd = "joy_flickstick_smoothing",
        .ui_nudge = 0.01f,
        .ui_decimals = 2,
        .unavailable_reason = needs_flick_stick,
        .sub_option_shown = flick_stick_shown,
    },
    {
        .id = "gamepad_flickstick_invert",
        .key = "GamepadFlickstickInvert",
        .label = "Invert flick stick",
        .tooltip = "Invert the flick turning.",
        .category = Cat::Input,
        .subcategory = "Controller - Flick Stick",
        .widget = Wid::Toggle,
        .access = AccBool{&AGS::gamepad_flickstick_invert},
        .console_cmd = "joy_flickstick_invert",
        .unavailable_reason = needs_flick_stick,
        .sub_option_shown = flick_stick_shown,
    },
    {
        .id = "gamepad_flickstick_allow_scoped",
        .key = "GamepadFlickstickAllowScoped",
        .label = "Flick stick while zoomed",
        .tooltip = "Allow flicking while looking through a scope.",
        .category = Cat::Input,
        .subcategory = "Controller - Flick Stick",
        .widget = Wid::Toggle,
        .access = AccBool{&AGS::gamepad_flickstick_allow_scoped},
        .console_cmd = "joy_flickstick_allow_scoped",
        .unavailable_reason = needs_flick_stick,
        .sub_option_shown = flick_stick_shown,
    },
    {
        .id = "gamepad_joy_menu_cursor_sensitivity",
        .key = "GamepadJoyMenuCursorSensitivity",
        .label = "Stick cursor sensitivity",
        .tooltip = "How fast the Joystick moves the menu cursor.",
        .category = Cat::Input,
        .subcategory = "Controller - Menu",
        .widget = Wid::Slider,
        .access = AccFloat{&AGS::gamepad_joy_menu_cursor_sensitivity, nullptr, 0.0f, 3.0f},
        .flags = SF_ADVANCED,
        .console_cmd = "joy_menu_cursor_sens",
        .ui_nudge = 0.05f,
        .ui_decimals = 2,
        .ui_zero_label = "Off",
    },
    {
        .id = "gamepad_gyro_menu_cursor_sens",
        .key = "GamepadGyroCursorSensitivity",
        .label = "Gyro cursor sensitivity",
        .tooltip = "How fast the gyro moves the menu cursor.",
        .category = Cat::Input,
        .subcategory = "Controller - Menu",
        .widget = Wid::Slider,
        .access = AccFloat{&AGS::gamepad_gyro_menu_cursor_sensitivity, nullptr, 0.0f, 3.0f},
        .flags = SF_ADVANCED,
        .apply = gyro_update_calibration_mode,
        .console_cmd = "gyro_menu_cursor_sens",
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
        .subcategory = "Controller - Menu",
        .widget = Wid::Slider,
        .access = AccFloat{&AGS::gamepad_touchpad_menu_cursor_sensitivity, nullptr, 0.0f, 3.0f},
        .flags = SF_ADVANCED,
        .console_cmd = "touchpad_menu_cursor_sens",
        .ui_nudge = 0.05f,
        .ui_decimals = 2,
        .ui_zero_label = "Off",
        .unavailable_reason = needs_touchpad,
    },
    {
        .id = "gamepad_rumble_intensity",
        .key = "GamepadRumble",
        .label = "Rumble intensity",
        .tooltip = "Vibration strength of controller rumble motors. Zero turns rumbles off.",
        .category = Cat::Input,
        .subcategory = "Controller - Effects",
        .widget = Wid::Slider,
        .access = AccFloat{&AGS::gamepad_rumble_intensity, nullptr, 0.0f, 1.0f},
        .console_cmd = "joy_rumble",
        .ui_nudge = 0.05f,
        .ui_decimals = 2,
        .ui_zero_label = "Off",
    },
    {
        .id = "gamepad_trigger_rumble_intensity",
        .key = "GamepadTriggerRumble",
        .label = "Trigger rumble intensity",
        .tooltip = "Vibration strength of the trigger motors. Only applies to Weapons",
        .category = Cat::Input,
        .subcategory = "Controller - Effects",
        .widget = Wid::Slider,
        .access = AccFloat{&AGS::gamepad_trigger_rumble_intensity, nullptr, 0.0f, 1.0f},
        .console_cmd = "joy_rumble_triggers",
        .ui_nudge = 0.05f,
        .ui_decimals = 2,
        .ui_zero_label = "Off",
        .unavailable_reason = needs_trigger_rumble,
    },
    {
        .id = "gamepad_rumble_vibration_filter",
        .key = "GamepadRumbleVibrationFilter",
        .label = "Vibration filter",
        .tooltip = "Reduces low-frequency rumble intensity. Auto applies when Gyro Camera is active.",
        .category = Cat::Input,
        .subcategory = "Controller - Effects",
        .widget = Wid::Enum,
        .access = AccInt{&AGS::gamepad_rumble_vibration_filter, nullptr, 0, 2},
        ENUM_LABELS(labels_rumble_filter),
        .console_cmd = "joy_rumble_vibration_filter",
        .unavailable_reason = needs_body_rumble,
    },
    {
        .id = "gamepad_weapon_rumble_enabled",
        .key = "GamepadWeaponRumble",
        .label = "Weapon rumble",
        .tooltip = "Vibrate when firing weapons.",
        .category = Cat::Input,
        .subcategory = "Controller - Effects",
        .widget = Wid::Toggle,
        .access = AccBool{&AGS::gamepad_weapon_rumble_enabled},
        .console_cmd = "joy_rumble_weapon",
        .unavailable_reason = needs_weapon_rumble_output,
    },
    {
        .id = "gamepad_environmental_rumble_enabled",
        .key = "GamepadEnvironmentalRumble",
        .label = "Environmental rumble",
        .tooltip = "Vibrate for various environmental effects (explosions, damage)",
        .category = Cat::Input,
        .subcategory = "Controller - Effects",
        .widget = Wid::Toggle,
        .access = AccBool{&AGS::gamepad_environmental_rumble_enabled},
        .console_cmd = "joy_rumble_environmental",
        .unavailable_reason = needs_body_rumble,
    },
    {
        .id = "gamepad_rumble_when_primary",
        .key = "GamepadRumbleWhenPrimary",
        .label = "Rumble priority output",
        .tooltip = "Prioritize gamepad rumble activation based on last active input method. Off is recommended for Mixed Input",
        .category = Cat::Input,
        .subcategory = "Controller - Effects",
        .widget = Wid::Toggle,
        .access = AccBool{&AGS::gamepad_rumble_when_primary},
        .console_cmd = "joy_rumble_when_primary",
        .unavailable_reason = needs_body_rumble,
    },
    {
        .id = "gamepad_lightbar_effects",
        .key = "GamepadLightbarEffect",
        .label = "Controller lightbar effects",
        .tooltip = "[EXPERIMENTAL] Show health status on the controller's lightbar.",
        .category = Cat::Input,
        .subcategory = "Controller - Effects",
        .widget = Wid::Toggle,
        .access = AccBool{&AGS::gamepad_lightbar_effects},
        .flags = SF_ADVANCED,
        .console_cmd = "joy_led",
    },
    {
        .id = "joy_reset",
        .label = "Reset controller",
        .tooltip = "If the controller doesn't respond correctly, this will attempt to reconnect.",
        .category = Cat::Input,
        .subcategory = "Controller - Debug",
        .widget = Wid::Action,
        .flags = SF_ADVANCED,
        .persistence = Pers::None,
    },
    {
        .id = "gyro_reset_full",
        .label = "Gyro Autocalibration reset- Full",
        .tooltip = "Resets gyro auto-calibration system.",
        .category = Cat::Input,
        .subcategory = "Controller - Debug",
        .widget = Wid::Action,
        .flags = SF_ADVANCED,
        .persistence = Pers::None,
    },
    {
        .id = "gyro_reset_partial",
        .label = "Gyro Autocalibration reset - Partial",
        .tooltip = "Will reset gyro auto-calibration system while preserving the past calibrated offset.",
        .category = Cat::Input,
        .subcategory = "Controller - Debug",
        .widget = Wid::Action,
        .flags = SF_ADVANCED,
        .persistence = Pers::None,
    },
    {
        .id = "vr_placeholder",
        .label = "VR",
        .tooltip = "VR input is not available in this build.",
        .category = Cat::Input,
        .subcategory = "VR",
        .widget = Wid::Label,
        .access = AccNone{},
        .flags = SF_READ_ONLY,
        .persistence = Pers::None,
    },
};

    // VR input are planned for 1.6; their sections come back with it.
    // },
    // {
    //     .id = "vr_placeholder",
    //     .label = "VR",
    //     .tooltip = "VR input is not available in this build.",
    //     .category = Cat::Input,
    //     .subcategory = "VR",
    //     .widget = Wid::Label,
    //     .access = AccNone{},
    //     .flags = SF_READ_ONLY,
    //     .persistence = Pers::None,
    // },  

} // namespace

std::span<const SettingRow> settings_rows_input()
{
    return {rows, std::size(rows)};
}
