#include "input.h"
#include "../misc/alpine_settings.h"

static InputDevice g_active_device = InputDevice::KeyboardMouse;
static uint32_t g_recent_gamepad_id = 0;

void input_record_activity(InputDevice device, uint32_t gamepad_id)
{
    if (device == InputDevice::Gamepad && gamepad_id != 0)
        g_recent_gamepad_id = gamepad_id;
    g_active_device = device;
}

InputDevice input_active_device()
{
    return g_active_device;
}

InputDevice input_prompt_device()
{
    switch (static_cast<InputPromptOverride>(g_alpine_game_config.input_prompt_override)) {
    case InputPromptOverride::Gamepad:
        return InputDevice::Gamepad;
    case InputPromptOverride::KeyboardMouse:
        return InputDevice::KeyboardMouse;
    default:
        return g_active_device;
    }
}

uint32_t input_recent_gamepad_id()
{
    return g_recent_gamepad_id;
}

void input_clear_recent_gamepad()
{
    g_recent_gamepad_id = 0;
}
