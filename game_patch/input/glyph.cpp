#include <iterator>
#include <SDL3/SDL.h>
#include "glyph.h"

namespace
{
struct ButtonOverride
{
    int         button_idx;
    const char* name;
};
} // namespace

// Trigger pseudo-buttons follow SDL's buttons.
static constexpr int left_trigger_button = SDL_GAMEPAD_BUTTON_COUNT;
static constexpr int right_trigger_button = SDL_GAMEPAD_BUTTON_COUNT + 1;

template<int N>
static const char* search_overrides(const ButtonOverride (&table)[N], int button_idx)
{
    for (const auto& entry : table)
        if (entry.button_idx == button_idx)
            return entry.name;
    return nullptr;
}

static const char* get_label_name(SDL_GamepadButtonLabel label)
{
    switch (label) {
        case SDL_GAMEPAD_BUTTON_LABEL_A:        return "A";
        case SDL_GAMEPAD_BUTTON_LABEL_B:        return "B";
        case SDL_GAMEPAD_BUTTON_LABEL_X:        return "X";
        case SDL_GAMEPAD_BUTTON_LABEL_Y:        return "Y";
        case SDL_GAMEPAD_BUTTON_LABEL_CROSS:    return "Cross";
        case SDL_GAMEPAD_BUTTON_LABEL_CIRCLE:   return "Circle";
        case SDL_GAMEPAD_BUTTON_LABEL_SQUARE:   return "Square";
        case SDL_GAMEPAD_BUTTON_LABEL_TRIANGLE: return "Triangle";
        default:                                return nullptr;
    }
}

static const ButtonOverride shared_glyphs[] = {
    {SDL_GAMEPAD_BUTTON_LEFT_STICK, "L3"},
    {SDL_GAMEPAD_BUTTON_RIGHT_STICK, "R3"},
    {SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, "L1"},
    {SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, "R1"},
    {SDL_GAMEPAD_BUTTON_MISC1, "M1"},
    {SDL_GAMEPAD_BUTTON_RIGHT_PADDLE1, "R4"},
    {SDL_GAMEPAD_BUTTON_LEFT_PADDLE1, "L4"},
    {SDL_GAMEPAD_BUTTON_RIGHT_PADDLE2, "R5"},
    {SDL_GAMEPAD_BUTTON_LEFT_PADDLE2, "L5"},
    {SDL_GAMEPAD_BUTTON_MISC2, "M2"},
    {SDL_GAMEPAD_BUTTON_MISC3, "M3"},
    {SDL_GAMEPAD_BUTTON_MISC4, "M4"},
    {left_trigger_button, "L2"},
    {right_trigger_button, "R2"},
};

static const ButtonOverride xbox360_overrides[] = {
    {SDL_GAMEPAD_BUTTON_BACK, "Back"},
    {SDL_GAMEPAD_BUTTON_START, "Start"},
};

static const ButtonOverride xboxone_overrides[] = {
    {SDL_GAMEPAD_BUTTON_BACK, "View"},
    {SDL_GAMEPAD_BUTTON_GUIDE, "Xbox"},
    {SDL_GAMEPAD_BUTTON_START, "Menu"},
    {SDL_GAMEPAD_BUTTON_LEFT_STICK, "LS"},
    {SDL_GAMEPAD_BUTTON_RIGHT_STICK, "RS"},
    {SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, "LB"},
    {SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, "RB"},
    {SDL_GAMEPAD_BUTTON_MISC1, "Share"},
    {SDL_GAMEPAD_BUTTON_RIGHT_PADDLE1, "Paddle 1"},
    {SDL_GAMEPAD_BUTTON_RIGHT_PADDLE2, "Paddle 2"},
    {SDL_GAMEPAD_BUTTON_LEFT_PADDLE1, "Paddle 3"},
    {SDL_GAMEPAD_BUTTON_LEFT_PADDLE2, "Paddle 4"},
    {left_trigger_button, "LT"},
    {right_trigger_button, "RT"},
};

static const ButtonOverride ps3_overrides[] = {
    {SDL_GAMEPAD_BUTTON_BACK, "Select"},
    {SDL_GAMEPAD_BUTTON_GUIDE, "PS"},
    {SDL_GAMEPAD_BUTTON_START, "Start"},
};

static const ButtonOverride ps4_overrides[] = {
    {SDL_GAMEPAD_BUTTON_BACK, "Share"},
    {SDL_GAMEPAD_BUTTON_GUIDE, "PS"},
    {SDL_GAMEPAD_BUTTON_START, "Options"},
    {SDL_GAMEPAD_BUTTON_TOUCHPAD, "Touchpad Click"},
};

static const ButtonOverride ps5_overrides[] = {
    {SDL_GAMEPAD_BUTTON_BACK, "Create"},
    {SDL_GAMEPAD_BUTTON_GUIDE, "PS"},
    {SDL_GAMEPAD_BUTTON_START, "Options"},
    {SDL_GAMEPAD_BUTTON_MISC1, "Mic"},
    {SDL_GAMEPAD_BUTTON_RIGHT_PADDLE1, "RB Paddle"},
    {SDL_GAMEPAD_BUTTON_LEFT_PADDLE1, "LB Paddle"},
    {SDL_GAMEPAD_BUTTON_RIGHT_PADDLE2, "Right Fn"},
    {SDL_GAMEPAD_BUTTON_LEFT_PADDLE2, "Left Fn"},
    {SDL_GAMEPAD_BUTTON_TOUCHPAD, "Touchpad Click"},
};

// SDL maps the Switch 2 Pro's C button to MISC2 and its GR/GL grips to the first paddles.
static const ButtonOverride switchpro_overrides[] = {
    {SDL_GAMEPAD_BUTTON_BACK, "-"},
    {SDL_GAMEPAD_BUTTON_GUIDE, "Home"},
    {SDL_GAMEPAD_BUTTON_START, "+"},
    {SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, "L"},
    {SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, "R"},
    {SDL_GAMEPAD_BUTTON_MISC1, "Capture"},
    {SDL_GAMEPAD_BUTTON_MISC2, "C"},
    {SDL_GAMEPAD_BUTTON_RIGHT_PADDLE1, "GR"},
    {SDL_GAMEPAD_BUTTON_LEFT_PADDLE1, "GL"},
    {left_trigger_button, "ZL"},
    {right_trigger_button, "ZR"},
};

static const ButtonOverride joycon_overrides[] = {
    {SDL_GAMEPAD_BUTTON_RIGHT_PADDLE1, "Right SR"},
    {SDL_GAMEPAD_BUTTON_LEFT_PADDLE1, "Left SL"},
    {SDL_GAMEPAD_BUTTON_RIGHT_PADDLE2, "Right SL"},
    {SDL_GAMEPAD_BUTTON_LEFT_PADDLE2, "Left SR"},
};

static const ButtonOverride gamecube_overrides[] = {
    {SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, "Z"},
    {SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, "R"},
    {SDL_GAMEPAD_BUTTON_MISC3, "L Click"},
    {SDL_GAMEPAD_BUTTON_MISC4, "R Click"},
    {left_trigger_button, "L"},
    {right_trigger_button, "R"},
};

static const ButtonOverride steam_overrides[] = {
    {SDL_GAMEPAD_BUTTON_BACK, "View"},
    {SDL_GAMEPAD_BUTTON_GUIDE, "Steam"},
    {SDL_GAMEPAD_BUTTON_START, "Menu"},
    {SDL_GAMEPAD_BUTTON_MISC1, "Quick Access"},
    {SDL_GAMEPAD_BUTTON_TOUCHPAD, "Left Trackpad Click"},
    {SDL_GAMEPAD_BUTTON_MISC2, "Right Trackpad Click"},
    {SDL_GAMEPAD_BUTTON_MISC3, "L2 Click"},
    {SDL_GAMEPAD_BUTTON_MISC4, "R2 Click"},
};

static const char* gamepad_get_button_name(int button_idx)
{
    static const char* names[] = {
        "South",
        "East",
        "West",
        "North",
        "Back",
        "Guide",
        "Start",
        "Left Stick Click",
        "Right Stick Click",
        "Left Shoulder",
        "Right Shoulder",
        "D-Pad Up",
        "D-Pad Down",
        "D-Pad Left",
        "D-Pad Right",
        "Misc 1",
        "Right Paddle 1",
        "Left Paddle 1",
        "Right Paddle 2",
        "Left Paddle 2",
        "Touchpad",
        "Misc 2",
        "Misc 3",
        "Misc 4",
        "Misc 5",
        "Misc 6",
        "Left Trigger",
        "Right Trigger",
    };
    static_assert(std::size(names) == right_trigger_button + 1, "Update when SDL_GAMEPAD_BUTTON_COUNT changes");
    if (button_idx < 0 || button_idx >= static_cast<int>(std::size(names)))
        return "<none>";
    return names[button_idx];
}

static SDL_GamepadType icon_type_to_sdl(ControllerIconType icon)
{
    switch (icon) {
        case ControllerIconType::Xbox360:          return SDL_GAMEPAD_TYPE_XBOX360;
        case ControllerIconType::XboxOne:          return SDL_GAMEPAD_TYPE_XBOXONE;
        case ControllerIconType::PS3:              return SDL_GAMEPAD_TYPE_PS3;
        case ControllerIconType::PS4:              return SDL_GAMEPAD_TYPE_PS4;
        case ControllerIconType::PS5:              return SDL_GAMEPAD_TYPE_PS5;
        case ControllerIconType::NintendoSwitch:   return SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO;
        case ControllerIconType::NintendoGameCube: return SDL_GAMEPAD_TYPE_GAMECUBE;
        case ControllerIconType::Steam:            return SDL_GAMEPAD_TYPE_STEAM;
        default:                                   return SDL_GAMEPAD_TYPE_UNKNOWN;
    }
}

static ControllerIconType sdl_type_to_icon(SDL_GamepadType type)
{
    switch (type) {
        case SDL_GAMEPAD_TYPE_XBOX360:                       return ControllerIconType::Xbox360;
        case SDL_GAMEPAD_TYPE_XBOXONE:                       return ControllerIconType::XboxOne;
        case SDL_GAMEPAD_TYPE_PS3:                           return ControllerIconType::PS3;
        case SDL_GAMEPAD_TYPE_PS4:                           return ControllerIconType::PS4;
        case SDL_GAMEPAD_TYPE_PS5:                           return ControllerIconType::PS5;
        case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO:
        case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_PAIR:
        case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_LEFT:
        case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_RIGHT:  return ControllerIconType::NintendoSwitch;
        case SDL_GAMEPAD_TYPE_GAMECUBE:                      return ControllerIconType::NintendoGameCube;
        case SDL_GAMEPAD_TYPE_STEAM:                         return ControllerIconType::Steam;
        default:                                             return ControllerIconType::Generic;
    }
}

static bool is_joycon_controller(SDL_Gamepad* ctrl)
{
    if (!ctrl)
        return false;
    SDL_GamepadType type = SDL_GetGamepadType(ctrl);
    return type == SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_LEFT
        || type == SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_RIGHT
        || type == SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_PAIR;
}

static bool uses_shared_glyphs(ControllerIconType type)
{
    switch (type) {
        case ControllerIconType::PS3:
        case ControllerIconType::PS4:
        case ControllerIconType::PS5:
        case ControllerIconType::Steam:
            return true;
        default:
            return false;
    }
}

static const char* gamepad_get_button_display_name(ControllerIconType type, int button_idx)
{
    if (button_idx >= SDL_GAMEPAD_BUTTON_SOUTH && button_idx <= SDL_GAMEPAD_BUTTON_NORTH) {
        SDL_GamepadType sdl_type = icon_type_to_sdl(type);
        if (sdl_type != SDL_GAMEPAD_TYPE_UNKNOWN) {
            const char* label = get_label_name(
                SDL_GetGamepadButtonLabelForType(sdl_type, static_cast<SDL_GamepadButton>(button_idx)));
            if (label)
                return label;
        }
    }

    const char* result = nullptr;
    switch (type) {
        case ControllerIconType::Xbox360:
            result = search_overrides(xbox360_overrides, button_idx);
            if (!result) {
                result = search_overrides(xboxone_overrides, button_idx);
            }
            break;
        case ControllerIconType::XboxOne:
            result = search_overrides(xboxone_overrides, button_idx);
            break;
        case ControllerIconType::PS3:
            result = search_overrides(ps3_overrides, button_idx);
            break;
        case ControllerIconType::PS4:
            result = search_overrides(ps4_overrides, button_idx);
            break;
        case ControllerIconType::PS5:
            result = search_overrides(ps5_overrides, button_idx);
            break;
        case ControllerIconType::NintendoSwitch:
            result = search_overrides(switchpro_overrides, button_idx);
            break;
        case ControllerIconType::NintendoGameCube:
            result = search_overrides(gamecube_overrides, button_idx);
            break;
        case ControllerIconType::Steam:
            result = search_overrides(steam_overrides, button_idx);
            break;
        default:
            break;
    }

    if (result)
        return result;

    if (uses_shared_glyphs(type)) {
        const char* mfi = search_overrides(shared_glyphs, button_idx);
        if (mfi)
            return mfi;
    }

    return gamepad_get_button_name(button_idx);
}

const char* gamepad_get_effective_display_name(ControllerIconType icon_pref, SDL_Gamepad* ctrl, int button_idx)
{
    ControllerIconType type;
    if (icon_pref == ControllerIconType::Auto) {
        SDL_GamepadType sdl_type = ctrl ? SDL_GetGamepadType(ctrl) : SDL_GAMEPAD_TYPE_UNKNOWN;
        type = sdl_type_to_icon(sdl_type);
    }
    else {
        type = icon_pref;
    }

    if (type == ControllerIconType::NintendoSwitch && is_joycon_controller(ctrl)) {
        const char* result = search_overrides(joycon_overrides, button_idx);
        if (result)
            return result;
    }

    return gamepad_get_button_display_name(type, button_idx);
}
