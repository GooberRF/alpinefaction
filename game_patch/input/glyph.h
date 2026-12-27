#pragma once

struct SDL_Gamepad;

enum class ControllerIconType {
    Auto = 0,
    Generic,
    Xbox360,
    XboxOne,
    PS3,
    PS4,
    PS5,
    NintendoSwitch,
    NintendoGameCube,
    Steam,
};

// button_idx is an SDL_GamepadButton, or SDL_GAMEPAD_BUTTON_COUNT + 0/1 for the left/right trigger.
const char* gamepad_get_effective_display_name(ControllerIconType icon_pref, SDL_Gamepad* ctrl, int button_idx);
