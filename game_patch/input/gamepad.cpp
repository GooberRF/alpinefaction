#include "gamepad.h"
#include "gyro.h"
#include "rumble.h"
#include "input.h"
#include "bind_context.h"
#include "glyph.h"
#include "../hud/multi_spectate.h"
#include "../multi/vehicles/vehicle.h"
#include "../multi/vehicles/vehicle_physics.h"
#include "../multi/vehicles/vehicle_view.h"
#include <algorithm>
#include <cmath>
#include <format>
#include <optional>
#include <patch_common/FunHook.h>
#include <patch_common/CodeInjection.h>
#include <xlog/xlog.h>
#include "../os/console.h"
#include "../rf/input.h"
#include "../rf/ui.h"
#include "../rf/player/player.h"
#include "../rf/player/camera.h"
#include "../rf/player/control_config.h"
#include "../rf/player/player_fpgun.h"
#include "../rf/weapon.h"
#include "../rf/vmesh.h"
#include "../rf/entity.h"
#include "../rf/os/frametime.h"
#include "../rf/gameseq.h"
#include "../misc/alpine_settings.h"
#include "../misc/settings_registry.h"
#include "../misc/misc.h"
#include "../main/main.h"
#include "../ui/menu_shell.h"
#include "../ui/settings_menu.h"
#include "../ui/settings_skin.h"
#include <common/utils/os-utils.h>
#include <SDL3/SDL.h>
#include "../rf/os/os.h"

static SDL_Gamepad* g_gamepads[k_max_gamepads] = {};
static bool g_motion_sensors_supported = false;
static bool g_rumble_supported         = false;
static bool g_trigger_rumble_supported = false;
static bool g_led_supported            = false;
static bool g_touchpad_supported        = false;
static bool g_has_dual_touchpads        = false; // 2+ touchpads (Steam Controller, Steam Deck): one steers the camera, the other scrolls menus

static float g_camera_gamepad_dx = 0.0f;
static float g_camera_gamepad_dy = 0.0f;

static float g_gamepad_scope_sensitivity_value = 0.25f;
static float g_gamepad_scanner_sensitivity_value = 0.25f;
static float g_gamepad_scope_gyro_sensitivity_value = 0.25f;
static float g_gamepad_scanner_gyro_sensitivity_value = 0.25f;
static float g_gamepad_scope_applied_dynamic_sensitivity_value = 1.0f;
static float g_gamepad_scope_gyro_applied_dynamic_sensitivity_value = 1.0f;
static float g_gamepad_scope_touchpad_sensitivity_value = 0.25f;
static float g_gamepad_scanner_touchpad_sensitivity_value = 0.25f;
static float g_gamepad_scope_touchpad_applied_dynamic_sensitivity_value = 1.0f;

static int g_button_map[SDL_GAMEPAD_BUTTON_COUNT];
static int g_trigger_action[2] = {rf::CC_ACTION_CROUCH, rf::CC_ACTION_SECONDARY_ATTACK}; // [0] = LT, [1] = RT

// Menu-only maps for context-sensitive AF actions (spectate, vote, menus) that share buttons with gameplay.
static int g_menu_button_map[SDL_GAMEPAD_BUTTON_COUNT];
static int g_menu_trigger_action[2] = {-1, -1};

// Multiplayer-only actions take priority over gameplay bindings while in multiplayer.
static int g_multiplayer_button_map[SDL_GAMEPAD_BUTTON_COUNT];
static int g_multiplayer_trigger_action[2] = {-1, -1};
static std::array<int, SDL_GAMEPAD_BUTTON_COUNT> g_button_action_on_press = [] {
    std::array<int, SDL_GAMEPAD_BUTTON_COUNT> actions{};
    actions.fill(-1);
    return actions;
}();
static int g_trigger_action_on_press[2] = {-1, -1};

// Set while the settings menu waits for a controller input to bind. The next button or trigger
// press is held in g_bind_capture_code instead of acting, and ends the wait.
static bool g_bind_capture_active = false;
static int g_bind_capture_code = -1;

static bool g_lt_was_down = false;
static bool g_rt_was_down = false;

static constexpr int k_action_count = 128;
static bool g_action_prev[k_action_count] = {};
static bool g_action_curr[k_action_count] = {};

// The controller inputs bound to each action, two slots (BUTTON and ALT), -1 for none. This is
// the source of truth; the button and trigger tables above are rebuilt from it.
static int g_action_pad[k_action_count][2];

static float g_message_log_close_cooldown = 0.0f;
static float g_menu_cursor_accum_x = 0.0f;
static float g_menu_cursor_accum_y = 0.0f;
static bool g_gyro_menu_cursor_active = false;
static UiContext g_gyro_cursor_toasts;

struct MenuNavState {
    int   deferred_btn_down  = -1;   // SDL button queued from poll for button-down
    int   deferred_btn_up    = -1;   // SDL button queued from poll for button-up
    SDL_JoystickID deferred_btn_down_device = 0;
    SDL_JoystickID deferred_btn_up_device = 0;
    int   camera_click_btn = -1;
    SDL_JoystickID camera_click_device = 0;
    int   repeat_btn         = -1;   // D-pad button held for auto-repeat, -1 = none
    float repeat_timer       = 0.0f; // seconds until next repeat tick
    float scroll_timer       = 0.0f; // cooldown between stick scroll ticks
    bool  lclick_held        = false; // WM_LBUTTONDOWN sent, WM_LBUTTONUP awaiting release
    bool  last_nav_was_dpad  = true;  // true = D-pad drove focus; false = cursor moved
};
static MenuNavState g_menu_nav;

// 1€ Filter
// https://github.com/casiez/OneEuroFilter - https://gery.casiez.net/1euro/
struct OneEuroFilter {
    static constexpr float default_mincutoff = 1.5f;
    static constexpr float default_beta = 15.0f;
    float mincutoff = default_mincutoff;
    float beta      = default_beta;
    float dcutoff   = 1.0f;

    void reset() { first_time = true; }

    float filter(float x, float rate)
    {
        float dx;
        if (first_time) {
            first_time = false;
            x_hat  = x;
            dx_hat = 0.0f;
            x_prev = x;
            return x;
        }
        dx     = (x - x_prev) * rate;
        float a_d  = alpha(rate, dcutoff);
        dx_hat = a_d * dx + (1.0f - a_d) * dx_hat;
        float a    = alpha(rate, mincutoff + beta * std::abs(dx_hat));
        x_hat  = a * x + (1.0f - a) * x_hat;
        x_prev = x;
        return x_hat;
    }

private:
    bool  first_time = true;
    float x_hat  = 0.0f;
    float dx_hat = 0.0f;
    float x_prev = 0.0f;

    static float alpha(float rate, float cutoff)
    {
        float tau = 1.0f / (6.2831853f * cutoff);
        float te  = 1.0f / rate;
        return 1.0f / (1.0f + tau / te);
    }
};

struct TouchpadState {
    bool  active            = false;
    bool  skip_first_motion = false;
    SDL_JoystickID which = 0;
    int pad = -1;
    float last_x = 0.0f;
    float last_y = 0.0f;

    bool compute_delta(float new_x, float new_y, float& out_dx, float& out_dy)
    {
        if (skip_first_motion) {
            skip_first_motion = false;
            last_x = new_x;
            last_y = new_y;
            out_dx = out_dy = 0.0f;
            return false;
        }
        out_dx = new_x - last_x;
        out_dy = new_y - last_y;
        last_x = new_x;
        last_y = new_y;
        return true;
    }
};

static TouchpadState g_touchpad;       // camera pad (dual-touchpad) or the only pad (single-touchpad)
static TouchpadState g_touchpad_camera_filtered;
static TouchpadState g_touchpad_left;  // scroll pad, dual-touchpad devices only
static float g_touchpad_left_scroll_accum = 0.0f;
static float g_touchpad_menu_scroll_steps = 0.0f;
static constexpr float k_touchpad_scroll_step = 0.05f;
static float g_touchpad_cam_dx = 0.0f;
static float g_touchpad_cam_dy = 0.0f;
static OneEuroFilter g_touchpad_filter_x;
static OneEuroFilter g_touchpad_filter_y;
static OneEuroFilter g_touchpad_scroll_filter;
static bool g_touchpad_filter_active = false;
static Uint64        g_touchpad_cam_last_ts = 0;
static Uint64        g_touchpad_scroll_last_ts = 0;
static float         g_touchpad_scroll_last_y = 0.0f;
static bool is_gamepad_controls_rebind_active();

// Physical touchpad index for camera (1) vs scroll (0), flipped by gamepad_swap_touchpads.
static int  dual_cam_pad_idx()    { return g_alpine_game_config.gamepad_swap_touchpads ? 0 : 1; }
static int  dual_scroll_pad_idx() { return g_alpine_game_config.gamepad_swap_touchpads ? 1 : 0; }
// True if an SDL button press is the click of the camera touchpad. On dual-touchpad hardware the
// first pad's click is SDL_GAMEPAD_BUTTON_TOUCHPAD and the second pad's is SDL_GAMEPAD_BUTTON_MISC2.
static bool is_cam_pad_button(int btn, SDL_JoystickID which)
{
    auto* gp = SDL_GetGamepadFromID(which);
    const bool dual = gp && SDL_GetNumGamepadTouchpads(gp) >= 2;
    return (btn == SDL_GAMEPAD_BUTTON_TOUCHPAD && (!dual || dual_cam_pad_idx() == 0))
        || (btn == SDL_GAMEPAD_BUTTON_MISC2 && dual && dual_cam_pad_idx() == 1);
}

static bool dual_camera_touch_active()
{
    auto* gp = g_touchpad.active ? SDL_GetGamepadFromID(g_touchpad.which) : nullptr;
    return gp && SDL_GetNumGamepadTouchpads(gp) >= 2;
}

static void reset_touchpad_camera_delta()
{
    g_touchpad_cam_dx = 0.0f;
    g_touchpad_cam_dy = 0.0f;
}

// Capacitive sense state (stick touch / grip touch, e.g. Steam Controller 2, Steam Deck)
static bool g_capsense_left_stick  = false;
static bool g_capsense_right_stick = false;
static bool g_capsense_left_grip   = false;
static bool g_capsense_right_grip  = false;
static bool g_capsense_grip_supported  = false; // true if any connected controller has grip capsense
static bool g_capsense_stick_supported = false; // true if any connected controller has stick capsense

static float g_move_lx = 0.0f, g_move_ly = 0.0f;
static float g_move_mag = 0.0f;

static bool  g_flickstick_was_in_flick_zone = false; // stick was past the flick deadzone last frame
static float g_flickstick_flick_progress    = 0.0f;  // seconds into the current flick animation
static float g_flickstick_flick_size        = 0.0f;  // yaw to output over the flick animation (rad)
static float g_flickstick_prev_stick_angle  = 0.0f;  // stick angle from the previous frame
static constexpr int k_turn_smooth_buf_size = 5;     // ring buffer size for turn smoothing
static float g_flickstick_turn_smooth_buf[k_turn_smooth_buf_size] = {};
static int   g_flickstick_turn_smooth_idx   = 0;

static rf::VMesh* g_local_player_body_vmesh = nullptr;
static bool g_scaling_fpgun_vmesh = false;

static Uint64 g_sensor_last_gyro_ts  = 0;
static Uint64 g_sensor_last_accel_ts = 0;
static float  g_sensor_accel[3]      = {};
static float  g_sensor_gyro[3]       = {};

bool gamepad_any_open()
{
    for (auto* gp : g_gamepads) if (gp) return true;
    return false;
}

SDL_Gamepad* gamepad_get_primary()
{
    for (auto* gp : g_gamepads) if (gp) return gp;
    return nullptr;
}

SDL_Gamepad* gamepad_get_slot(int idx)
{
    if (idx < 0 || idx >= k_max_gamepads) return nullptr;
    return g_gamepads[idx];
}

// Returns the gamepad that most recently produced input, falling back to primary.
SDL_Gamepad* gamepad_get_last_active()
{
    SDL_JoystickID last_id = input_recent_gamepad_id();
    if (last_id != 0) {
        for (auto* gp : g_gamepads)
            if (gp && SDL_GetGamepadID(gp) == last_id)
                return gp;
    }
    return gamepad_get_primary();
}

static bool is_open_gamepad_id(SDL_JoystickID id)
{
    for (auto* gp : g_gamepads)
        if (gp && SDL_GetGamepadID(gp) == id) return true;
    return false;
}

static void add_to_gamepad_list(SDL_Gamepad* gp)
{
    for (auto*& slot : g_gamepads) {
        if (!slot) { slot = gp; return; }
    }
    xlog::warn("Gamepad list full, closing excess: {}", SDL_GetGamepadName(gp));
    SDL_CloseGamepad(gp);
}

static void remove_from_gamepad_list(SDL_JoystickID id)
{
    for (auto*& slot : g_gamepads) {
        if (slot && SDL_GetGamepadID(slot) == id) {
            SDL_CloseGamepad(slot);
            slot = nullptr;
            return;
        }
    }
}

static bool try_enable_gamepad_sensors(SDL_Gamepad* gp)
{
    if (!gp) return false;

    if (!SDL_GamepadHasSensor(gp, SDL_SENSOR_GYRO) ||
        !SDL_GamepadHasSensor(gp, SDL_SENSOR_ACCEL)) {
        xlog::info("Motion sensors is not supported");
        return false;
    }

    if (!SDL_SetGamepadSensorEnabled(gp, SDL_SENSOR_GYRO,  true) ||
        !SDL_SetGamepadSensorEnabled(gp, SDL_SENSOR_ACCEL, true)) {
        xlog::warn("Failed to enable motion sensors: {}", SDL_GetError());
        return false;
    }

    xlog::info("Motion sensors is supported");
    if (!g_motion_sensors_supported) {
        g_motion_sensors_supported = true;
        gyro_reset_full();
    }
    return true;
}

// Shared boolean probe for  gamepad capabilities (rumble, trigger rumble, LED).
static bool try_enable_gamepad_capability(SDL_Gamepad* gp, const char* prop_name, const char* label, bool& out_supported)
{
    if (!gp) return false;

    if (!SDL_GetBooleanProperty(SDL_GetGamepadProperties(gp), prop_name, false)) {
        xlog::info("{} is not supported", label);
        return false;
    }

    xlog::info("{} is supported", label);
    out_supported = true;
    return true;
}

static bool try_enable_gamepad_touchpad(SDL_Gamepad* gp, bool& out_supported)
{
    if (!gp) return false;

    if (SDL_GetNumGamepadTouchpads(gp) <= 0) {
        xlog::info("Touchpad is not supported");
        return false;
    }

    xlog::info("Touchpad is supported");
    out_supported = true;
    return true;
}

static void try_open_gamepad(SDL_JoystickID id)
{
    SDL_Gamepad* gp = SDL_OpenGamepad(id);
    if (!gp) {
        xlog::warn("Failed to open gamepad: {}", SDL_GetError());
        return;
    }

    xlog::info("Gamepad connected: {}", SDL_GetGamepadName(gp));
    add_to_gamepad_list(gp);
    if (!g_rumble_supported)
        try_enable_gamepad_capability(gp, SDL_PROP_GAMEPAD_CAP_RUMBLE_BOOLEAN, "Rumble", g_rumble_supported);
    if (!g_trigger_rumble_supported)
        try_enable_gamepad_capability(gp, SDL_PROP_GAMEPAD_CAP_TRIGGER_RUMBLE_BOOLEAN, "Trigger rumble", g_trigger_rumble_supported);
    if (!g_led_supported)
        try_enable_gamepad_capability(gp, SDL_PROP_GAMEPAD_CAP_RGB_LED_BOOLEAN, "Lightbar", g_led_supported);
    if (!g_touchpad_supported)
        try_enable_gamepad_touchpad(gp, g_touchpad_supported);
    try_enable_gamepad_sensors(gp);
    int num_touchpads = SDL_GetNumGamepadTouchpads(gp);
    g_has_dual_touchpads |= (num_touchpads >= 2);
    xlog::info("Gamepad touchpad count: {}", num_touchpads);
    g_capsense_grip_supported  |= SDL_GamepadHasCapSense(gp, SDL_GAMEPAD_CAPSENSE_LEFT_GRIP)
                               || SDL_GamepadHasCapSense(gp, SDL_GAMEPAD_CAPSENSE_RIGHT_GRIP);
    g_capsense_stick_supported |= SDL_GamepadHasCapSense(gp, SDL_GAMEPAD_CAPSENSE_LEFT_STICK)
                               || SDL_GamepadHasCapSense(gp, SDL_GAMEPAD_CAPSENSE_RIGHT_STICK);
    xlog::info("Gamepad capsense grip supported: {}", g_capsense_grip_supported);
    xlog::info("Gamepad capsense stick supported: {}", g_capsense_stick_supported);
}

void gamepad_rumble(uint16_t low_freq, uint16_t high_freq, uint32_t duration_ms, bool ignore_filter)
{
    if (!gamepad_any_open() || !g_rumble_supported)
        return;
    if (g_alpine_game_config.gamepad_rumble_when_primary && input_active_device() != InputDevice::Gamepad)
        return;
    if (g_alpine_game_config.gamepad_rumble_intensity <= 0.0f)
        return;
    low_freq = static_cast<uint16_t>(low_freq * g_alpine_game_config.gamepad_rumble_intensity);
    high_freq = static_cast<uint16_t>(high_freq * g_alpine_game_config.gamepad_rumble_intensity);
    if (!ignore_filter) {
        int filter_mode = g_alpine_game_config.gamepad_rumble_vibration_filter;
        if (filter_mode == 2 || (filter_mode == 1 && g_motion_sensors_supported && g_alpine_game_config.gamepad_gyro_enabled))
            low_freq = static_cast<uint16_t>(low_freq * 0.02f);
    }
    for (auto* gp : g_gamepads)
        if (gp) SDL_RumbleGamepad(gp, low_freq, high_freq, duration_ms);
}

void gamepad_play_rumble(const RumbleEffect& effect, bool is_alt_fire)
{
    if (!gamepad_any_open())
        return;

    // No trigger motor requested — plain body rumble.
    if (!effect.trigger_motor || g_alpine_game_config.gamepad_trigger_rumble_intensity <= 0.0f) {
        gamepad_rumble(effect.lo_motor, effect.hi_motor, effect.duration_ms);
        return;
    }

    constexpr int primary_idx   = static_cast<int>(rf::CC_ACTION_PRIMARY_ATTACK);
    constexpr int secondary_idx = static_cast<int>(rf::CC_ACTION_SECONDARY_ATTACK);

    // Resolve which trigger (if any) each fire action is bound to.
    // g_trigger_action[0] = Left Trigger,  g_trigger_action[1] = Right Trigger.
    bool primary_on_lt   = g_trigger_action[0] == primary_idx;
    bool primary_on_rt   = g_trigger_action[1] == primary_idx;
    bool secondary_on_lt = g_trigger_action[0] == secondary_idx;
    bool secondary_on_rt = g_trigger_action[1] == secondary_idx;

    // Check which fire action is active this frame or was active last frame.
    bool primary_active   = primary_idx   < k_action_count && (g_action_curr[primary_idx]   || g_action_prev[primary_idx]);
    bool secondary_active;
    if (is_alt_fire && (secondary_on_lt || secondary_on_rt)) {
        // Alt-fire confirmed by next_fire_secondary advancement: the secondary attack action
        // is responsible regardless of current button state.
        secondary_active = true;
    } else {
        secondary_active = secondary_idx < k_action_count && (g_action_curr[secondary_idx] || g_action_prev[secondary_idx]);
    }

    bool use_lt = (primary_active && primary_on_lt) || (secondary_active && secondary_on_lt);
    bool use_rt = (primary_active && primary_on_rt) || (secondary_active && secondary_on_rt);

    if (!use_lt && !use_rt) {
        // No fire action is bound to a trigger — fall back to standard body rumble.
        gamepad_rumble(effect.lo_motor, effect.hi_motor, effect.duration_ms);
        return;
    }

    // Route to the trigger motor(s) matching the active fire binding.
    uint16_t lt_motor = use_lt ? static_cast<uint16_t>(effect.trigger_motor * g_alpine_game_config.gamepad_trigger_rumble_intensity) : 0;
    uint16_t rt_motor = use_rt ? static_cast<uint16_t>(effect.trigger_motor * g_alpine_game_config.gamepad_trigger_rumble_intensity) : 0;
    bool triggered = false;
    for (auto* gp : g_gamepads)
        if (gp && SDL_RumbleGamepadTriggers(gp, lt_motor, rt_motor, effect.duration_ms))
            triggered = true;
    if (!triggered)
        gamepad_rumble(effect.lo_motor, effect.hi_motor, effect.duration_ms);
}

void gamepad_stop_rumble()
{
    for (auto* gp : g_gamepads) {
        if (!gp) continue;
        SDL_RumbleGamepad(gp, 0, 0, 0);
        if (g_trigger_rumble_supported)
            SDL_RumbleGamepadTriggers(gp, 0, 0, 0);
    }
}

static bool is_gamepad_input_active()
{
    return gamepad_any_open() && rf::is_main_wnd_active;
}

static bool is_freelook_camera()
{
    return rf::local_player && rf::local_player->cam
        && rf::camera_get_mode(*rf::local_player->cam) == rf::CameraMode::CAMERA_FREELOOK;
}

static void update_gamepad_scoped_sensitivities()
{
    g_gamepad_scope_sensitivity_value = g_alpine_game_config.gamepad_scope_sensitivity_modifier;
    g_gamepad_scanner_sensitivity_value = g_alpine_game_config.gamepad_scanner_sensitivity_modifier;
    g_gamepad_scope_gyro_sensitivity_value = g_alpine_game_config.gamepad_scope_gyro_sensitivity_modifier;
    g_gamepad_scanner_gyro_sensitivity_value = g_alpine_game_config.gamepad_scanner_gyro_sensitivity_modifier;
    g_gamepad_scope_applied_dynamic_sensitivity_value =
        (1.0f / (4.0f * g_alpine_game_config.gamepad_scope_sensitivity_modifier)) * rf::scope_sensitivity_constant;
    g_gamepad_scope_gyro_applied_dynamic_sensitivity_value =
        (1.0f / (4.0f * g_alpine_game_config.gamepad_scope_gyro_sensitivity_modifier)) * rf::scope_sensitivity_constant;
    g_gamepad_scope_touchpad_sensitivity_value = g_alpine_game_config.gamepad_scope_touchpad_sensitivity_modifier;
    g_gamepad_scanner_touchpad_sensitivity_value = g_alpine_game_config.gamepad_scanner_touchpad_sensitivity_modifier;
    g_gamepad_scope_touchpad_applied_dynamic_sensitivity_value =
        (1.0f / (4.0f * g_alpine_game_config.gamepad_scope_touchpad_sensitivity_modifier)) * rf::scope_sensitivity_constant;
}

static bool is_menu_only_action(int action_idx)
{
    if (action_idx < 0) return false;
    if (action_idx == static_cast<int>(rf::CC_ACTION_CHAT)
     || action_idx == static_cast<int>(rf::CC_ACTION_TEAM_CHAT)
     || action_idx == static_cast<int>(rf::CC_ACTION_MP_STATS))
        return true;
    using rf::AlpineControlConfigAction;
    return action_idx == static_cast<int>(get_af_control(AlpineControlConfigAction::AF_ACTION_VOTE_YES))
        || action_idx == static_cast<int>(get_af_control(AlpineControlConfigAction::AF_ACTION_VOTE_NO))
        || action_idx == static_cast<int>(get_af_control(AlpineControlConfigAction::AF_ACTION_READY))
        || action_idx == static_cast<int>(get_af_control(AlpineControlConfigAction::AF_ACTION_CHAT_MENU))
        || action_idx == static_cast<int>(get_af_control(AlpineControlConfigAction::AF_ACTION_TAUNT_MENU))
        || action_idx == static_cast<int>(get_af_control(AlpineControlConfigAction::AF_ACTION_COMMAND_MENU))
        || action_idx == static_cast<int>(get_af_control(AlpineControlConfigAction::AF_ACTION_SPECTATE_MENU))
        || action_idx == static_cast<int>(get_af_control(AlpineControlConfigAction::AF_ACTION_REMOTE_SERVER_CFG))
        || action_idx == static_cast<int>(get_af_control(AlpineControlConfigAction::AF_ACTION_VOTE_MENU))
        || action_idx == static_cast<int>(get_af_control(AlpineControlConfigAction::AF_ACTION_SPECTATE_ATTACH))
        || action_idx == static_cast<int>(get_af_control(AlpineControlConfigAction::AF_ACTION_SPECTATE_CHANGE_VIEW))
        || action_idx == static_cast<int>(get_af_control(AlpineControlConfigAction::AF_ACTION_SPECTATE_TOGGLE));
}

static bool is_multiplayer_actions(int action_idx)
{
    if (action_idx < 0) return false;
    return action_idx == static_cast<int>(
        get_af_control(rf::AlpineControlConfigAction::AF_ACTION_BIG_MAP));
}

static bool is_gamepad_menu_state()
{
    if (!rf::gameseq_in_gameplay()) return true;
    if (!rf::keep_mouse_centered) return true;
    if (is_freelook_camera()) return false;
    return !rf::local_player_entity || rf::entity_is_dying(rf::local_player_entity);
}

static bool is_gamepad_menu_navigation_state()
{
    const rf::GameState state = rf::gameseq_get_state();
    if (state == rf::GS_MULTI_LIMBO || state == rf::GS_LEVEL_TRANSITION || state == rf::GS_NEW_LEVEL)
        return false;
    if (rf::is_multi && rf::gameseq_in_gameplay())
        return false;
    return is_gamepad_menu_state();
}

static void inject_action_key(int action, bool down)
{
    if (!rf::gameseq_in_gameplay()) return;
    if (down && rf::console::console_is_visible()) return;
    if (!rf::local_player || action < 0 || action >= rf::local_player->settings.controls.num_bindings)
        return;
    int16_t sc = rf::local_player->settings.controls.bindings[action].scan_codes[0];
    if (sc > 0)
        rf::key_process_event(sc, down ? 1 : 0, 0);
}

static void force_release_action_key(int action)
{
    if (!rf::local_player || action < 0 || action >= rf::local_player->settings.controls.num_bindings)
        return;
    int16_t sc = rf::local_player->settings.controls.bindings[action].scan_codes[0];
    if (sc > 0)
        rf::key_process_event(sc, 0, 0);
}

static void reset_gamepad_camera_state()
{
    g_camera_gamepad_dx = 0.0f;
    g_camera_gamepad_dy = 0.0f;
    g_flickstick_was_in_flick_zone = false;
    g_flickstick_flick_progress    = 0.0f;
    g_flickstick_flick_size        = 0.0f;
    g_flickstick_prev_stick_angle  = 0.0f;
    memset(g_flickstick_turn_smooth_buf, 0, sizeof(g_flickstick_turn_smooth_buf));
    g_flickstick_turn_smooth_idx   = 0;
}

static void reset_gamepad_input_state()
{
    reset_gamepad_camera_state();
    reset_touchpad_camera_delta();
    memset(g_action_curr, 0, sizeof(g_action_curr));
    g_move_lx = g_move_ly = 0.0f;
    g_move_mag = 0.0f;
    g_menu_nav = {};
    g_menu_cursor_accum_x = 0.0f;
    g_menu_cursor_accum_y = 0.0f;
    g_gyro_menu_cursor_active = false;
    g_gyro_cursor_toasts.reset();
    input_clear_recent_gamepad();
}

static float gamepad_get_axis(SDL_Gamepad* gp, SDL_GamepadAxis axis)
{
    return SDL_GetGamepadAxis(gp, axis) / static_cast<float>(SDL_JOYSTICK_AXIS_MAX);
}

// Normalize an axis value, strip the deadzone band, and rescale the remainder to [-1, 1].
// Per-axis (cross-shaped) deadzone: each axis is independently deadzoned and rescaled.
static float get_axis(SDL_GamepadAxis axis, float deadzone)
{
    float best = 0.0f;
    for (auto* gp : g_gamepads) {
        if (!gp) continue;
        float v = gamepad_get_axis(gp, axis);
        if (v >  deadzone) v = (v - deadzone) / (1.0f - deadzone);
        else if (v < -deadzone) v = (v + deadzone) / (1.0f - deadzone);
        else v = 0.0f;
        if (std::abs(v) > std::abs(best)) best = v;
    }
    return best;
}

// Radial (circular) deadzone: deadzone applied to stick magnitude; preserves direction.
static void get_axis_circular(SDL_GamepadAxis axis_x, SDL_GamepadAxis axis_y, float deadzone,
                              float& out_x, float& out_y)
{
    float best_x = 0.0f, best_y = 0.0f, best_mag = 0.0f;
    for (auto* gp : g_gamepads) {
        if (!gp) continue;
        float raw_x = gamepad_get_axis(gp, axis_x);
        float raw_y = gamepad_get_axis(gp, axis_y);
        float mag = std::hypot(raw_x, raw_y);
        float remapped = (mag > deadzone) ? (mag - deadzone) / (1.0f - deadzone) : 0.0f;
        if (remapped > best_mag) {
            float scale = mag > 0.0f ? remapped / mag : 0.0f;
            best_x = raw_x * scale;
            best_y = raw_y * scale;
            best_mag = remapped;
        }
    }
    out_x = best_x;
    out_y = best_y;
}

// Get the appropriate stick axes and deadzone based on whether it's the camera stick or not.
static void get_stick_axes(bool is_camera_stick, SDL_GamepadAxis& out_x, SDL_GamepadAxis& out_y, float& out_deadzone)
{
    bool swap = g_alpine_game_config.gamepad_swap_sticks;
    bool use_right = is_camera_stick != swap;
    out_x = use_right ? SDL_GAMEPAD_AXIS_RIGHTX : SDL_GAMEPAD_AXIS_LEFTX;
    out_y = use_right ? SDL_GAMEPAD_AXIS_RIGHTY : SDL_GAMEPAD_AXIS_LEFTY;
    out_deadzone = use_right ? g_alpine_game_config.gamepad_look_deadzone : g_alpine_game_config.gamepad_move_deadzone;
}

static float wrap_angle_pi(float a)
{
    while (a > 3.14159265f) a -= 2.0f * 3.14159265f;
    while (a <= -3.14159265f) a += 2.0f * 3.14159265f;
    return a;
}

static float angle_diff(float target, float current)
{
    return wrap_angle_pi(target - current);
}

static bool action_is_down(rf::ControlConfigAction action)
{
    int i = static_cast<int>(action);
    return i >= 0 && i < k_action_count && g_action_curr[i];
}

static void menu_nav_inject_key(int key)
{
    if (rf::console::console_is_visible()) return;
    rf::key_process_event(key, 1, 0);
    rf::key_process_event(key, 0, 0);
}

// Returns true if `state` is a UI overlay where Cancel should be handled by the gamepad menu
// system (close/escape) rather than injecting a raw ESC into gameplay.
static bool is_gamepad_cancellable_menu_state(rf::GameState state)
{
    return state == rf::GS_MESSAGE_LOG
        || state == rf::GS_OPTIONS_MENU
        || state == rf::GS_MULTI_MENU
        || state == rf::GS_HELP
        || state == rf::GS_EXTRAS_MENU
        || state == rf::GS_MULTI_SERVER_LIST
        || state == rf::GS_SAVE_GAME_MENU
        || state == rf::GS_LOAD_GAME_MENU
        || state == rf::GS_MAIN_MENU
        || state == rf::GS_LEVEL_TRANSITION
        || state == rf::GS_MULTI_LIMBO
        || state == rf::GS_FRAMERATE_TEST_END
        || state == rf::GS_CREDITS
        || state == rf::GS_BOMB_DEFUSE;
}

static void menu_nav_handle_confirm()
{
    if (rf::ui::options_controls_waiting_for_key) return;

    if (g_menu_nav.last_nav_was_dpad) {
        menu_nav_inject_key(rf::KEY_ENTER);
    } else {
        POINT pt;
        GetCursorPos(&pt);
        ScreenToClient(rf::main_wnd, &pt);
        SendMessage(rf::main_wnd, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(pt.x, pt.y));
        g_menu_nav.lclick_held = true;
    }
}

static void menu_nav_handle_cancel()
{
    rf::GameState current_state = rf::gameseq_get_state();
    if (is_gamepad_cancellable_menu_state(current_state)) {
        if (current_state == rf::GS_MESSAGE_LOG) {
            rf::gameseq_set_state(rf::GS_GAMEPLAY, false);
            g_message_log_close_cooldown = 0.2f;
        } else if (current_state == rf::GS_MULTI_LIMBO
                || current_state == rf::GS_LEVEL_TRANSITION
                || current_state == rf::GS_NEW_LEVEL) {
        } else {
            menu_nav_inject_key(rf::KEY_ESC);
        }
        return;
    }

    if ((rf::local_player_entity && rf::entity_is_dying(rf::local_player_entity))
        || (rf::local_player && rf::player_is_dead(rf::local_player))) {
        return;
    }

    menu_nav_inject_key(rf::KEY_ESC);
}

static void menu_nav_release_click()
{
    g_menu_nav.camera_click_btn = -1;
    g_menu_nav.camera_click_device = 0;
    if (!g_menu_nav.lclick_held) return;
    POINT pt;
    GetCursorPos(&pt);
    ScreenToClient(rf::main_wnd, &pt);
    SendMessage(rf::main_wnd, WM_LBUTTONUP, 0, MAKELPARAM(pt.x, pt.y));
    g_menu_nav.lclick_held = false;
}

static void menu_nav_move_cursor(int dx, int dy)
{
    POINT pt;
    GetCursorPos(&pt);

    RECT rc;
    GetClientRect(rf::main_wnd, &rc);
    POINT tl{rc.left, rc.top}, br{rc.right - 1, rc.bottom - 1};
    ClientToScreen(rf::main_wnd, &tl);
    ClientToScreen(rf::main_wnd, &br);
    pt.x = std::clamp(pt.x + dx, tl.x, br.x);
    pt.y = std::clamp(pt.y + dy, tl.y, br.y);
    SetCursorPos(pt.x, pt.y);

    POINT client = pt;
    ScreenToClient(rf::main_wnd, &client);
    SendMessage(rf::main_wnd, WM_MOUSEMOVE, 0, MAKELPARAM(client.x, client.y));
}

static void menu_nav_apply_cursor_delta(float dx, float dy)
{
    if (dx == 0.0f && dy == 0.0f) return;
    g_menu_cursor_accum_x += dx;
    g_menu_cursor_accum_y += dy;
    int ix = static_cast<int>(g_menu_cursor_accum_x);
    int iy = static_cast<int>(g_menu_cursor_accum_y);
    g_menu_cursor_accum_x -= static_cast<float>(ix);
    g_menu_cursor_accum_y -= static_cast<float>(iy);
    if (ix == 0 && iy == 0) return;
    menu_nav_move_cursor(ix, iy);
    g_menu_nav.last_nav_was_dpad = false;
    input_record_activity(InputDevice::Gamepad);
}

static int dpad_btn_to_navkey(int btn)
{
    switch (btn) {
    case SDL_GAMEPAD_BUTTON_DPAD_UP:    return rf::KEY_UP;
    case SDL_GAMEPAD_BUTTON_DPAD_DOWN:  return rf::KEY_DOWN;
    case SDL_GAMEPAD_BUTTON_DPAD_LEFT:  return rf::KEY_LEFT;
    case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: return rf::KEY_RIGHT;
    default: return 0;
    }
}

static void sync_extra_actions_for_scancode(int16_t sc, bool down, int primary_action)
{
    if (!rf::local_player) return;
    auto& cc = rf::local_player->settings.controls;
    for (int i = 0; i < cc.num_bindings && i < k_action_count; ++i) {
        if (i == primary_action) continue;
        if (cc.bindings[i].scan_codes[0] == sc || cc.bindings[i].scan_codes[1] == sc)
            g_action_curr[i] = down;
    }
}

static void gamepad_capture_bind_input(int16_t code)
{
    g_bind_capture_code = code;
    g_bind_capture_active = false;
}

static void handle_trigger_down(int trigger_idx, SDL_JoystickID which)
{
    if (trigger_idx == 0) g_lt_was_down = true;
    else g_rt_was_down = true;

    input_record_activity(InputDevice::Gamepad, which);
    if (g_message_log_close_cooldown > 0.0f) return;

    int16_t gp_sc = (trigger_idx == 0) ? static_cast<int16_t>(CTRL_GAMEPAD_LEFT_TRIGGER)
                                        : static_cast<int16_t>(CTRL_GAMEPAD_RIGHT_TRIGGER);
    if (g_bind_capture_active) {
        gamepad_capture_bind_input(gp_sc);
        return;
    }

    if (trigger_idx == 1 && is_gamepad_menu_navigation_state()) {
        menu_nav_handle_confirm();
        return;
    }

    int action = rf::is_multi && g_multiplayer_trigger_action[trigger_idx] >= 0
        ? g_multiplayer_trigger_action[trigger_idx]
        : g_trigger_action[trigger_idx];
    g_trigger_action_on_press[trigger_idx] = action;
    inject_action_key(action, true);
    if (action >= 0 && action < k_action_count)
        g_action_curr[action] = true;
    int menu_action = g_menu_trigger_action[trigger_idx];
    if (menu_action >= 0 && menu_action < k_action_count)
        g_action_curr[menu_action] = true;
    sync_extra_actions_for_scancode(gp_sc, true, action);
}

static void handle_trigger_up(int trigger_idx)
{
    if (trigger_idx == 0) g_lt_was_down = false;
    else g_rt_was_down = false;
    if (g_message_log_close_cooldown > 0.0f) return;

    if (trigger_idx == 1)
        menu_nav_release_click();

    int16_t gp_sc = (trigger_idx == 0) ? static_cast<int16_t>(CTRL_GAMEPAD_LEFT_TRIGGER)
                                        : static_cast<int16_t>(CTRL_GAMEPAD_RIGHT_TRIGGER);
    int action = g_trigger_action_on_press[trigger_idx];
    force_release_action_key(action);
    if (action >= 0 && action < k_action_count)
        g_action_curr[action] = false;
    g_trigger_action_on_press[trigger_idx] = -1;
    int menu_action = g_menu_trigger_action[trigger_idx];
    if (menu_action >= 0 && menu_action < k_action_count)
        g_action_curr[menu_action] = false;
    sync_extra_actions_for_scancode(gp_sc, false, action);
}

static SDL_GamepadButton get_menu_confirm_button()
{
    auto* gp = gamepad_get_primary();
    if (gp && SDL_GetGamepadButtonLabel(gp, SDL_GAMEPAD_BUTTON_EAST) == SDL_GAMEPAD_BUTTON_LABEL_A)
        return SDL_GAMEPAD_BUTTON_EAST;
    return SDL_GAMEPAD_BUTTON_SOUTH;
}

static SDL_GamepadButton get_menu_cancel_button()
{
    auto* gp = gamepad_get_primary();
    if (gp && SDL_GetGamepadButtonLabel(gp, SDL_GAMEPAD_BUTTON_SOUTH) == SDL_GAMEPAD_BUTTON_LABEL_B)
        return SDL_GAMEPAD_BUTTON_SOUTH;
    return SDL_GAMEPAD_BUTTON_EAST;
}

static bool menu_nav_on_button_down(int btn, SDL_JoystickID which)
{
    const SDL_GamepadButton confirm_btn      = get_menu_confirm_button();
    const SDL_GamepadButton cancel_btn       = get_menu_cancel_button();

    if (btn == static_cast<int>(confirm_btn)) {
        menu_nav_handle_confirm();
        return true;
    }
    if (btn == static_cast<int>(cancel_btn)) {
        menu_nav_handle_cancel();
        return true;
    }
    const SDL_GamepadButton gyro_cursor_btn = g_alpine_game_config.gamepad_swap_sticks
        ? SDL_GAMEPAD_BUTTON_RIGHT_STICK : SDL_GAMEPAD_BUTTON_LEFT_STICK;
    if (btn == gyro_cursor_btn) {
        if (g_motion_sensors_supported && g_alpine_game_config.gamepad_gyro_menu_cursor_sensitivity > 0.0f) {
            g_gyro_menu_cursor_active = !g_gyro_menu_cursor_active;
            const std::string text = g_gyro_menu_cursor_active
                ? std::format("Gyro Cursor is enabled. Press {} to disable Gyro Cursor.",
                    gamepad_get_scan_code_name(CTRL_GAMEPAD_SCAN_BASE + static_cast<int>(gyro_cursor_btn)))
                : "Gyro Cursor is disabled.";
            if (rf::gameseq_get_state() == rf::GS_OPTIONS_MENU && !legacy_menus_enabled())
                settings_menu_push_toast(text.c_str());
            else
                g_gyro_cursor_toasts.push_toast(text);
        }
        return true;
    }
    switch (btn) {
    case SDL_GAMEPAD_BUTTON_TOUCHPAD:
        if (!is_cam_pad_button(SDL_GAMEPAD_BUTTON_TOUCHPAD, which)) return true;
        g_menu_nav.last_nav_was_dpad = false;
        menu_nav_handle_confirm();
        g_menu_nav.camera_click_btn = btn;
        g_menu_nav.camera_click_device = which;
        return true;
    case SDL_GAMEPAD_BUTTON_MISC2:
        if (!is_cam_pad_button(SDL_GAMEPAD_BUTTON_MISC2, which)) return false;
        g_menu_nav.last_nav_was_dpad = false;
        menu_nav_handle_confirm();
        g_menu_nav.camera_click_btn = btn;
        g_menu_nav.camera_click_device = which;
        return true;
    case SDL_GAMEPAD_BUTTON_DPAD_UP:
    case SDL_GAMEPAD_BUTTON_DPAD_DOWN:
    case SDL_GAMEPAD_BUTTON_DPAD_LEFT:
    case SDL_GAMEPAD_BUTTON_DPAD_RIGHT:
        if (!rf::ui::options_controls_waiting_for_key) {
            menu_nav_inject_key(dpad_btn_to_navkey(btn));
            g_menu_nav.last_nav_was_dpad = true;
            g_menu_nav.repeat_btn        = btn;
            g_menu_nav.repeat_timer      = 0.4f;
        }
        return true;
    default:
        return false;
    }
}

static void menu_nav_on_button_up(int btn, SDL_JoystickID which)
{
    if (btn == g_menu_nav.repeat_btn)
        g_menu_nav.repeat_btn = -1;
    if (btn == static_cast<int>(get_menu_confirm_button())
        || (btn == g_menu_nav.camera_click_btn && which == g_menu_nav.camera_click_device))
        menu_nav_release_click();
}

static bool is_action_held_by_button(int action_idx)
{
    for (auto* gp : g_gamepads) {
        if (!gp) continue;
        for (int b = 0; b < SDL_GAMEPAD_BUTTON_COUNT; ++b) {
            if (g_button_action_on_press[b] == action_idx
                && SDL_GetGamepadButton(gp, static_cast<SDL_GamepadButton>(b)))
                return true;
        }
    }
    if (g_trigger_action_on_press[0] == action_idx && g_lt_was_down) return true;
    if (g_trigger_action_on_press[1] == action_idx && g_rt_was_down) return true;
    return false;
}

// Vehicles and freelook have no analog movement path (physics hook skips ai.ci.move for
// both), so they drive off the real key-down state instead — we're injecting key events.
static bool movement_uses_digital_fallback()
{
    return (rf::local_player_entity && rf::entity_in_vehicle(rf::local_player_entity))
        || is_freelook_camera();
}

static void set_movement_key(rf::ControlConfigAction action, bool down)
{
    int idx = static_cast<int>(action);
    // A digital button binding takes priority: don't clear the action while a button holds it.
    bool in_gameplay = rf::gameseq_in_gameplay();
    if (in_gameplay)
        down = down || is_action_held_by_button(idx);

    if (in_gameplay && movement_uses_digital_fallback()
        && g_action_curr[idx] != down && rf::local_player
        && (!down || !rf::console::console_is_visible())) {
        int16_t sc = rf::local_player->settings.controls.bindings[idx].scan_codes[0];
        if (sc > 0)
            rf::key_process_event(sc, down ? 1 : 0, 0);
    }
    g_action_curr[idx] = down;
}

static void release_movement_keys(bool force_key_release = false)
{
    g_move_lx = g_move_ly = 0.0f;
    g_move_mag = 0.0f;

    static constexpr rf::ControlConfigAction k_move_actions[] = {
        rf::CC_ACTION_FORWARD,
        rf::CC_ACTION_BACKWARD,
        rf::CC_ACTION_SLIDE_LEFT,
        rf::CC_ACTION_SLIDE_RIGHT,
    };
    bool needs_key_release = force_key_release || movement_uses_digital_fallback();
    for (rf::ControlConfigAction action : k_move_actions) {
        int idx = static_cast<int>(action);
        if (needs_key_release && g_action_curr[idx] && rf::local_player) {
            int16_t sc = rf::local_player->settings.controls.bindings[idx].scan_codes[0];
            if (sc > 0)
                rf::key_process_event(sc, 0, 0);
        }
        g_action_curr[idx] = false;
    }
}

static void update_stick_movement()
{
    static bool previous_fallback_active = false;

    if (!rf::local_player)
        return;

    const bool fallback_active = movement_uses_digital_fallback();
    if (fallback_active != previous_fallback_active) {
        release_movement_keys(true);
        previous_fallback_active = fallback_active;
    }

    if (!rf::gameseq_in_gameplay() || is_gamepad_menu_state()) {
        if (!is_freelook_camera()) {
            release_movement_keys();
            return;
        }
    }

    // Suppress movement input while viewing a security camera
    if (rf::local_player && rf::local_player->view_from_handle != -1) {
        release_movement_keys();
        return;
    }

    SDL_GamepadAxis mov_x, mov_y;
    float mov_dz;
    get_stick_axes(false, mov_x, mov_y, mov_dz);

    // Cross-shaped deadzone for movement; slightly enlarged to tighten the neutral zone.
    constexpr float k_movement_dz_multiplier = 1.1f;
    float lx = get_axis(mov_x, mov_dz * k_movement_dz_multiplier);
    float ly = get_axis(mov_y, mov_dz * k_movement_dz_multiplier);

    g_move_lx = lx;
    g_move_ly = ly;
    g_move_mag = std::min(1.0f, std::sqrt(lx * lx + ly * ly));

    set_movement_key(rf::CC_ACTION_FORWARD,     ly < 0.0f);
    set_movement_key(rf::CC_ACTION_BACKWARD,    ly > 0.0f);
    set_movement_key(rf::CC_ACTION_SLIDE_LEFT,  lx < 0.0f);
    set_movement_key(rf::CC_ACTION_SLIDE_RIGHT, lx > 0.0f);
}

static void release_all_gamepad_inputs()
{
    release_movement_keys();
    for (int b = 0; b < SDL_GAMEPAD_BUTTON_COUNT; ++b) {
        inject_action_key(g_button_action_on_press[b], false);
        g_button_action_on_press[b] = -1;
    }
    inject_action_key(g_trigger_action_on_press[0], false);
    inject_action_key(g_trigger_action_on_press[1], false);
    g_trigger_action_on_press[0] = g_trigger_action_on_press[1] = -1;
    menu_nav_release_click();
    g_touchpad = {};
    g_touchpad_camera_filtered = {};
    g_touchpad_left = {};
    g_touchpad_left_scroll_accum = 0.0f;
    g_touchpad_menu_scroll_steps = 0.0f;
    reset_touchpad_camera_delta();
    g_touchpad_filter_x.reset();
    g_touchpad_filter_y.reset();
    g_touchpad_filter_active = false;
    g_touchpad_scroll_filter.reset();
    g_touchpad_cam_last_ts = 0;
    g_touchpad_scroll_last_ts = 0;
    g_capsense_left_stick  = false;
    g_capsense_right_stick = false;
    g_capsense_left_grip   = false;
    g_capsense_right_grip  = false;
    g_sensor_last_gyro_ts  = 0;
    g_sensor_last_accel_ts = 0;
    memset(g_sensor_accel, 0, sizeof(g_sensor_accel));
    memset(g_sensor_gyro,  0, sizeof(g_sensor_gyro));
    reset_gamepad_input_state();
}

static void reset_gamepad_capability_flags()
{
    g_motion_sensors_supported = false;
    g_rumble_supported         = false;
    g_trigger_rumble_supported = false;
    g_led_supported            = false;
    g_touchpad_supported       = false;
    g_has_dual_touchpads       = false;
    g_capsense_grip_supported  = false;
    g_capsense_stick_supported = false;
}

static void disconnect_all_gamepads()
{
    for (auto*& slot : g_gamepads) {
        if (slot) { SDL_CloseGamepad(slot); slot = nullptr; }
    }
    reset_gamepad_capability_flags();
    release_all_gamepad_inputs();
}

static void handle_gamepad_added(const SDL_GamepadDeviceEvent& ev)
{
    if (is_open_gamepad_id(ev.which))
        return;
    try_open_gamepad(ev.which);
}

static void handle_gamepad_removed(const SDL_GamepadDeviceEvent& ev)
{
    if (!is_open_gamepad_id(ev.which))
        return;

    xlog::info("Gamepad disconnected");
    remove_from_gamepad_list(ev.which);
    release_all_gamepad_inputs();

    if (!gamepad_any_open()) {
        reset_gamepad_capability_flags();
        return;
    }

    // Clear sensor flag if no remaining controller has sensors enabled
    bool any_sensor = false, any_capsense_grip = false, any_capsense_stick = false;
    bool any_touchpad = false, any_dual_touchpad = false;
    for (auto* gp : g_gamepads) {
        if (!gp) continue;
        const int touchpads = SDL_GetNumGamepadTouchpads(gp);
        if (touchpads >= 1) any_touchpad = true;
        if (touchpads >= 2) any_dual_touchpad = true;
        if (SDL_GamepadSensorEnabled(gp, SDL_SENSOR_GYRO)) any_sensor = true;
        if (SDL_GamepadHasCapSense(gp, SDL_GAMEPAD_CAPSENSE_LEFT_GRIP)
         || SDL_GamepadHasCapSense(gp, SDL_GAMEPAD_CAPSENSE_RIGHT_GRIP))   any_capsense_grip = true;
        if (SDL_GamepadHasCapSense(gp, SDL_GAMEPAD_CAPSENSE_LEFT_STICK)
         || SDL_GamepadHasCapSense(gp, SDL_GAMEPAD_CAPSENSE_RIGHT_STICK))  any_capsense_stick = true;
    }
    if (!any_sensor)         g_motion_sensors_supported = false;
    if (!any_capsense_grip)  g_capsense_grip_supported  = false;
    if (!any_capsense_stick) g_capsense_stick_supported = false;
    if (!any_touchpad)       g_touchpad_supported        = false;
    if (!any_dual_touchpad)  g_has_dual_touchpads       = false;
    xlog::info("Remaining gamepad: '{}'", SDL_GetGamepadName(gamepad_get_primary()));
}

static void handle_gamepad_button_down(const SDL_GamepadButtonEvent& ev)
{
    if (g_message_log_close_cooldown > 0.0f) return;
    if (!is_gamepad_input_active() || !is_open_gamepad_id(ev.which)) return;

    input_record_activity(InputDevice::Gamepad, ev.which);

    if (g_bind_capture_active) {
        if (ev.button == SDL_GAMEPAD_BUTTON_START || ev.button == SDL_GAMEPAD_BUTTON_GUIDE) {
            menu_nav_inject_key(rf::KEY_ESC);
        } else {
            gamepad_capture_bind_input(static_cast<int16_t>(CTRL_GAMEPAD_SCAN_BASE + ev.button));
        }
        return;
    }

    if (ev.button == SDL_GAMEPAD_BUTTON_START) {
        // START always behaves exactly like ESC — unconditionally, in any state.
        // The Cancel face button has its own restricted logic via menu_nav_handle_cancel().
        menu_nav_inject_key(rf::KEY_ESC);
    }

    bool in_menu_nav_state = is_gamepad_menu_navigation_state();
    bool in_spectate_state = multi_spectate_is_spectating();
    if (in_menu_nav_state) {
        g_menu_nav.deferred_btn_down = ev.button;
        g_menu_nav.deferred_btn_down_device = ev.which;
    }

    bool is_menu_nav_button = in_menu_nav_state && !in_spectate_state
        && (ev.button == static_cast<int>(get_menu_confirm_button())
            || ev.button == static_cast<int>(get_menu_cancel_button())
            || ev.button == SDL_GAMEPAD_BUTTON_TOUCHPAD
            || is_cam_pad_button(ev.button, ev.which));

    if (!is_menu_nav_button && ev.button < SDL_GAMEPAD_BUTTON_COUNT) {
        int mapped = rf::is_multi && g_multiplayer_button_map[ev.button] >= 0
            ? g_multiplayer_button_map[ev.button]
            : g_button_map[ev.button];
        g_button_action_on_press[ev.button] = mapped;
        if (mapped >= 0) {
            inject_action_key(mapped, true);
            g_action_curr[mapped] = true;
        }
        int menu_mapped = g_menu_button_map[ev.button];
        if (menu_mapped >= 0)
            g_action_curr[menu_mapped] = true;
        int16_t gp_sc = static_cast<int16_t>(CTRL_GAMEPAD_SCAN_BASE + ev.button);
        sync_extra_actions_for_scancode(gp_sc, true, mapped);
    }
}

static void handle_gamepad_button_up(const SDL_GamepadButtonEvent& ev)
{
    if (!is_gamepad_input_active() || !is_open_gamepad_id(ev.which)) return;

    if (is_gamepad_menu_navigation_state()) {
        g_menu_nav.deferred_btn_up = ev.button;
        g_menu_nav.deferred_btn_up_device = ev.which;
    }

    if (ev.button < SDL_GAMEPAD_BUTTON_COUNT) {
        int mapped = g_button_action_on_press[ev.button];
        if (mapped >= 0) {
            force_release_action_key(mapped);
            g_action_curr[mapped] = false;
        }
        g_button_action_on_press[ev.button] = -1;
        int menu_mapped = g_menu_button_map[ev.button];
        if (menu_mapped >= 0)
            g_action_curr[menu_mapped] = false;
        int16_t gp_sc = static_cast<int16_t>(CTRL_GAMEPAD_SCAN_BASE + ev.button);
        sync_extra_actions_for_scancode(gp_sc, false, mapped);
    }
}

static void handle_gamepad_axis_motion(const SDL_GamepadAxisEvent& ev)
{
    if (!is_gamepad_input_active() || !is_open_gamepad_id(ev.which)) return;

    float v = ev.value / static_cast<float>(SDL_JOYSTICK_AXIS_MAX);
    switch (static_cast<SDL_GamepadAxis>(ev.axis)) {
    case SDL_GAMEPAD_AXIS_LEFTX:
    case SDL_GAMEPAD_AXIS_LEFTY:
        if (g_message_log_close_cooldown <= 0.0f && std::abs(v) > g_alpine_game_config.gamepad_move_deadzone)
            input_record_activity(InputDevice::Gamepad, ev.which);
        break;
    case SDL_GAMEPAD_AXIS_RIGHTX:
    case SDL_GAMEPAD_AXIS_RIGHTY:
        if (g_message_log_close_cooldown <= 0.0f && std::abs(v) > g_alpine_game_config.gamepad_look_deadzone)
            input_record_activity(InputDevice::Gamepad, ev.which);
        break;
    case SDL_GAMEPAD_AXIS_LEFT_TRIGGER:
        if ((v > 0.5f) != g_lt_was_down)
            (v > 0.5f) ? handle_trigger_down(0, ev.which) : handle_trigger_up(0);
        break;
    case SDL_GAMEPAD_AXIS_RIGHT_TRIGGER:
        if ((v > 0.5f) != g_rt_was_down)
            (v > 0.5f) ? handle_trigger_down(1, ev.which) : handle_trigger_up(1);
        break;
    default:
        break;
    }
}

static bool touchpad_input_blocked()
{
    if (!is_gamepad_controls_rebind_active()) return false;
    g_touchpad.active = false;
    g_touchpad_left.active = false;
    reset_touchpad_camera_delta();
    g_touchpad_menu_scroll_steps = 0.0f;
    return true;
}

// Vertical swipe on the scroll pad scrolls menus (dual-touchpad devices only).
static void handle_touchpad_left_scroll(const SDL_GamepadTouchpadEvent& ev)
{
    if (g_message_log_close_cooldown > 0.0f) return;
    if (!is_gamepad_menu_navigation_state()) return;
    if (rf::gameseq_get_state() == rf::GS_OPTIONS_MENU && !legacy_menus_enabled()) {
        float rate = 125.0f;
        if (g_touchpad_scroll_last_ts > 0 && ev.timestamp > g_touchpad_scroll_last_ts) {
            float dt = static_cast<float>(ev.timestamp - g_touchpad_scroll_last_ts) * 1e-9f;
            if (dt > 0.001f && dt < 0.1f)
                rate = 1.0f / dt;
        }
        g_touchpad_scroll_last_ts = ev.timestamp;
        float filtered_y = g_touchpad_scroll_filter.filter(ev.y, rate);
        float dy = filtered_y - g_touchpad_scroll_last_y;
        g_touchpad_scroll_last_y = filtered_y;
        g_touchpad_menu_scroll_steps += dy / k_touchpad_scroll_step;
        return;
    }
    float dy = ev.y - g_touchpad_left.last_y;
    g_touchpad_left.last_y = ev.y;
    g_touchpad_left_scroll_accum += dy;
    if (g_touchpad_left_scroll_accum >= k_touchpad_scroll_step) {
        g_touchpad_left_scroll_accum -= k_touchpad_scroll_step;
        rf::mouse_dz = -1;
        if (rf::gameseq_get_state() == rf::GS_MESSAGE_LOG)
            rf::ui::message_log_down_on_click(-1, -1);
    } else if (g_touchpad_left_scroll_accum <= -k_touchpad_scroll_step) {
        g_touchpad_left_scroll_accum += k_touchpad_scroll_step;
        rf::mouse_dz = 1;
        if (rf::gameseq_get_state() == rf::GS_MESSAGE_LOG)
            rf::ui::message_log_up_on_click(-1, -1);
    }
}

static void handle_gamepad_touchpad_down(const SDL_GamepadTouchpadEvent& ev)
{
    if (!is_gamepad_input_active() || !is_open_gamepad_id(ev.which)) return;
    if (ev.finger != 0) return;
    if (touchpad_input_blocked()) return;
    auto* gp = SDL_GetGamepadFromID(ev.which);
    const bool dual = gp && SDL_GetNumGamepadTouchpads(gp) >= 2;
    if (dual && ev.touchpad == dual_scroll_pad_idx()) {
        g_touchpad_left.active = true;
        g_touchpad_left.which = ev.which;
        g_touchpad_left.pad = ev.touchpad;
        g_touchpad_left.last_y = ev.y;
        g_touchpad_left_scroll_accum = 0.0f;
        g_touchpad_scroll_filter.reset();
        g_touchpad_scroll_last_ts = ev.timestamp;
        g_touchpad_scroll_last_y = g_touchpad_scroll_filter.filter(ev.y, 125.0f);
        input_record_activity(InputDevice::Gamepad, ev.which);
        return;
    }
    if (ev.touchpad != (dual ? dual_cam_pad_idx() : 0)) return;
    if (g_message_log_close_cooldown > 0.0f) return;
    g_touchpad.active            = true;
    g_touchpad.which             = ev.which;
    g_touchpad.pad               = ev.touchpad;
    g_touchpad.last_x            = ev.x;
    g_touchpad.last_y            = ev.y;
    g_touchpad_camera_filtered.skip_first_motion = true;
    g_touchpad_filter_x.reset();
    g_touchpad_filter_y.reset();
    g_touchpad_filter_active = false;
    g_touchpad_cam_last_ts = ev.timestamp;
    g_menu_cursor_accum_x = 0.0f;
    g_menu_cursor_accum_y = 0.0f;
    input_record_activity(InputDevice::Gamepad, ev.which);
}

static void handle_gamepad_touchpad_motion(const SDL_GamepadTouchpadEvent& ev)
{
    if (!is_gamepad_input_active() || !is_open_gamepad_id(ev.which)) return;
    if (ev.finger != 0) return;
    if (touchpad_input_blocked()) return;

    auto* gp = SDL_GetGamepadFromID(ev.which);
    const bool dual = gp && SDL_GetNumGamepadTouchpads(gp) >= 2;

    // Scroll pad (dual-touchpad devices): scroll only.
    if (g_touchpad_left.active && ev.which == g_touchpad_left.which && ev.touchpad == g_touchpad_left.pad) {
        if (!dual || ev.touchpad != dual_scroll_pad_idx()) {
            g_touchpad_left.active = false;
            return;
        }
        handle_touchpad_left_scroll(ev);
        return;
    }

    // Camera pad (dual-touchpad) or only pad (single-touchpad): menu cursor or camera.
    if (!g_touchpad.active || ev.which != g_touchpad.which || ev.touchpad != g_touchpad.pad) return;
    if (ev.touchpad != (dual ? dual_cam_pad_idx() : 0)) {
        g_touchpad.active = false;
        reset_touchpad_camera_delta();
        return;
    }

    float dx = ev.x - g_touchpad.last_x;
    float dy = ev.y - g_touchpad.last_y;
    g_touchpad.last_x = ev.x;
    g_touchpad.last_y = ev.y;
    const bool in_menu = is_gamepad_menu_navigation_state();
    const int filter_mode = g_alpine_game_config.gamepad_touchpad_filter;
    const bool use_filter = in_menu ? dual : (filter_mode == 1 || (filter_mode == 0 && dual));
    if (use_filter != g_touchpad_filter_active) {
        g_touchpad_filter_x.reset();
        g_touchpad_filter_y.reset();
        g_touchpad_camera_filtered.skip_first_motion = true;
        g_touchpad_filter_active = use_filter;
    }
    if (use_filter) {
        float rate = 125.0f;
        if (g_touchpad_cam_last_ts > 0 && ev.timestamp > g_touchpad_cam_last_ts) {
            float dt = static_cast<float>(ev.timestamp - g_touchpad_cam_last_ts) * 1e-9f;
            if (dt > 0.001f && dt < 0.1f)
                rate = 1.0f / dt;
        }
        g_touchpad_cam_last_ts = ev.timestamp;
        float smooth = in_menu ? 0.0f : g_alpine_game_config.gamepad_touchpad_smoothing / 100.0f;
        // Exponential scaling: effect is perceptible across the full 0 to 1 range
        g_touchpad_filter_x.mincutoff = g_touchpad_filter_y.mincutoff = OneEuroFilter::default_mincutoff * std::pow(0.013f, smooth); // 0: 1.5 Hz, 0.5: 0.17 Hz, 1: 0.02 Hz
        g_touchpad_filter_x.beta      = g_touchpad_filter_y.beta      = OneEuroFilter::default_beta * std::pow(0.067f, smooth); // 0: 15,     0.5: 3.9,     1: 1
        float fx = g_touchpad_filter_x.filter(ev.x, rate);
        float fy = g_touchpad_filter_y.filter(ev.y, rate);
        if (!g_touchpad_camera_filtered.compute_delta(fx, fy, dx, dy)) return;
    }

    if (g_message_log_close_cooldown > 0.0f) return;
    if (in_menu) {
        float sensitivity = g_alpine_game_config.gamepad_touchpad_menu_cursor_sensitivity;
        float fdx = dx * static_cast<float>(rf::gr::screen_width()) * sensitivity;
        float fdy = dy * static_cast<float>(rf::gr::screen_height()) * sensitivity;
        menu_nav_apply_cursor_delta(fdx, fdy);
    } else if (dual || g_alpine_game_config.gamepad_single_touchpad_camera) {
        g_touchpad_cam_dx += dx;
        g_touchpad_cam_dy += dy;
    }
}

static void handle_gamepad_touchpad_up(const SDL_GamepadTouchpadEvent& ev)
{
    if (!is_gamepad_input_active() || !is_open_gamepad_id(ev.which)) return;
    if (ev.finger != 0) return;
    if (touchpad_input_blocked()) return;
    if (g_touchpad_left.active && ev.which == g_touchpad_left.which && ev.touchpad == g_touchpad_left.pad) {
        g_touchpad_left.active = false;
        g_touchpad_left_scroll_accum = 0.0f;
        g_touchpad_scroll_filter.reset();
        g_touchpad_scroll_last_ts = 0;
        return;
    }
    if (g_touchpad.active && ev.which == g_touchpad.which && ev.touchpad == g_touchpad.pad)
        g_touchpad.active = false;
}

static void handle_gamepad_capsense(const SDL_GamepadCapSenseEvent& ev)
{
    if (!is_gamepad_input_active() || !is_open_gamepad_id(ev.which)) return;
    g_capsense_left_stick = g_capsense_right_stick = false;
    g_capsense_left_grip = g_capsense_right_grip = false;
    for (auto* gp : g_gamepads) {
        if (!gp) continue;
        g_capsense_left_stick |= SDL_GetGamepadCapSense(gp, SDL_GAMEPAD_CAPSENSE_LEFT_STICK);
        g_capsense_right_stick |= SDL_GetGamepadCapSense(gp, SDL_GAMEPAD_CAPSENSE_RIGHT_STICK);
        g_capsense_left_grip |= SDL_GetGamepadCapSense(gp, SDL_GAMEPAD_CAPSENSE_LEFT_GRIP);
        g_capsense_right_grip |= SDL_GetGamepadCapSense(gp, SDL_GAMEPAD_CAPSENSE_RIGHT_GRIP);
    }
}

bool gamepad_is_grip_held()
{
    switch (g_alpine_game_config.gamepad_gyro_gripsense) {
    case 1: return g_capsense_left_grip || g_capsense_right_grip; // Any
    case 2: return g_capsense_left_grip && g_capsense_right_grip; // Both
    case 3: return g_capsense_left_grip;                          // Left
    case 4: return g_capsense_right_grip;                         // Right
    default: return false;                                        // Off
    }
}

bool gamepad_is_touchpad_touched()
{
    // Camera stick is the right stick unless sticks are swapped
    bool cam_stick_capsense = g_alpine_game_config.gamepad_swap_sticks
        ? g_capsense_left_stick
        : g_capsense_right_stick;
    return g_touchpad.active || cam_stick_capsense || gamepad_is_grip_held();
}

static void handle_gamepad_sensor_update(const SDL_GamepadSensorEvent& ev)
{
    if (!g_motion_sensors_supported) return;
    if (!is_open_gamepad_id(ev.which)) return;

    constexpr float rad2deg = 180.0f / 3.14159265f;

    switch (ev.sensor) {
    case SDL_SENSOR_GYRO:
        g_sensor_gyro[0] = ev.data[0] * rad2deg;
        g_sensor_gyro[1] = ev.data[1] * rad2deg;
        g_sensor_gyro[2] = ev.data[2] * rad2deg;
        break;
    case SDL_SENSOR_ACCEL:
        g_sensor_accel[0] = ev.data[0] / SDL_STANDARD_GRAVITY;
        g_sensor_accel[1] = ev.data[1] / SDL_STANDARD_GRAVITY;
        g_sensor_accel[2] = ev.data[2] / SDL_STANDARD_GRAVITY;
        g_sensor_last_accel_ts = ev.sensor_timestamp;
        break;
    default:
        break;
    }

    if (ev.sensor == SDL_SENSOR_GYRO && g_sensor_last_gyro_ts && g_sensor_last_accel_ts) {
        float dt = static_cast<float>(ev.sensor_timestamp - g_sensor_last_gyro_ts) * 1e-9f;
        if (dt > 0.0f && dt < 0.1f) {
            gyro_process_motion(
                g_sensor_gyro[0], g_sensor_gyro[1], g_sensor_gyro[2],
                g_sensor_accel[0], g_sensor_accel[1], g_sensor_accel[2],
                dt);
        }
    }

    if (ev.sensor == SDL_SENSOR_GYRO)
        g_sensor_last_gyro_ts = ev.sensor_timestamp;
}

void process_gamepad_event(const SDL_Event& ev)
{
    switch (ev.type) {
    case SDL_EVENT_GAMEPAD_AXIS_MOTION:
        handle_gamepad_axis_motion(ev.gaxis);
        break;
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
        handle_gamepad_button_down(ev.gbutton);
        break;
    case SDL_EVENT_GAMEPAD_BUTTON_UP:
        handle_gamepad_button_up(ev.gbutton);
        break;
    case SDL_EVENT_GAMEPAD_ADDED:
        handle_gamepad_added(ev.gdevice);
        break;
    case SDL_EVENT_GAMEPAD_REMOVED:
        handle_gamepad_removed(ev.gdevice);
        break;
    case SDL_EVENT_GAMEPAD_TOUCHPAD_DOWN:
        handle_gamepad_touchpad_down(ev.gtouchpad);
        break;
    case SDL_EVENT_GAMEPAD_TOUCHPAD_MOTION:
        handle_gamepad_touchpad_motion(ev.gtouchpad);
        break;
    case SDL_EVENT_GAMEPAD_TOUCHPAD_UP:
        handle_gamepad_touchpad_up(ev.gtouchpad);
        break;
    case SDL_EVENT_GAMEPAD_SENSOR_UPDATE:
        handle_gamepad_sensor_update(ev.gsensor);
        break;
    case SDL_EVENT_GAMEPAD_CAPSENSE_TOUCH:
    case SDL_EVENT_GAMEPAD_CAPSENSE_RELEASE:
        handle_gamepad_capsense(ev.gcapsense);
        break;
    default:
        break;
    }
}

static void menu_nav_handle_gyro_cursor_frame()
{
    if (!g_gyro_menu_cursor_active) return;
    if (!g_motion_sensors_supported) return;
    float sensitivity = g_alpine_game_config.gamepad_gyro_menu_cursor_sensitivity;
    if (sensitivity <= 0.0f) return;

    float pitch_dps, yaw_dps;
    gyro_get_calibrated_rates(pitch_dps, yaw_dps);
    if (pitch_dps == 0.0f && yaw_dps == 0.0f) return;

    float scale = sensitivity * 10.0f * (static_cast<float>(rf::gr::screen_height()) / 600.0f) * rf::frametime;
    float dx = -yaw_dps   * scale;
    float dy = -pitch_dps * scale;
    menu_nav_apply_cursor_delta(dx, dy);
}

static void menu_nav_handle_cursor_frame()
{
    if (g_touchpad_left.active || dual_camera_touch_active()) return;
    constexpr float k_menu_stick_deadzone = 0.24f;
    constexpr float k_base_speed          = 1000.0f;
    SDL_GamepadAxis stick_x, stick_y;
    float stick_deadzone;
    get_stick_axes(false, stick_x, stick_y, stick_deadzone);
    float sx, sy;
    get_axis_circular(stick_x, stick_y, k_menu_stick_deadzone, sx, sy);
    if (sx == 0.0f && sy == 0.0f) return;
    float speed = k_base_speed * (static_cast<float>(rf::gr::screen_height()) / 600.0f)
        * g_alpine_game_config.gamepad_joy_menu_cursor_sensitivity;
    float dx = sx * speed * rf::frametime;
    float dy = sy * speed * rf::frametime;
    menu_nav_apply_cursor_delta(dx, dy);
}

static void menu_nav_tick_dpad_repeat()
{
    if (g_menu_nav.repeat_btn < 0 || rf::ui::options_controls_waiting_for_key) return;
    g_menu_nav.repeat_timer -= rf::frametime;
    if (g_menu_nav.repeat_timer <= 0.0f) {
        menu_nav_inject_key(dpad_btn_to_navkey(g_menu_nav.repeat_btn));
        g_menu_nav.repeat_timer = 0.12f;
    }
}

static float menu_nav_scroll_axis()
{
    SDL_GamepadAxis stick_x, stick_y;
    float stick_deadzone;
    get_stick_axes(true, stick_x, stick_y, stick_deadzone);
    constexpr float k_scroll_deadzone = 0.24f;
    return get_axis(stick_y, k_scroll_deadzone);
}

static void menu_nav_tick_scroll()
{
    if (dual_camera_touch_active()) return;
    if (rf::gameseq_get_state() == rf::GS_OPTIONS_MENU && !legacy_menus_enabled()) {
        g_menu_nav.scroll_timer = 0.0f;
        return;
    }
    float ry = menu_nav_scroll_axis();
    if (ry == 0.0f) {
        g_menu_nav.scroll_timer = 0.0f;
        return;
    }
    g_menu_nav.scroll_timer -= rf::frametime;
    if (g_menu_nav.scroll_timer > 0.0f) return;
    rf::mouse_dz = (ry < 0.0f) ? 1 : -1;
    if (rf::gameseq_get_state() == rf::GS_MESSAGE_LOG) {
        if (ry < 0.0f)
            rf::ui::message_log_up_on_click(-1, -1);
        else
            rf::ui::message_log_down_on_click(-1, -1);
    }
    g_menu_nav.scroll_timer = 0.12f;
}

float gamepad_consume_menu_scroll()
{
    if (g_message_log_close_cooldown > 0.0f || !is_gamepad_input_active()
        || !is_gamepad_menu_navigation_state()) {
        return 0.0f;
    }
    if (dual_camera_touch_active()) return 0.0f;
    return std::clamp(menu_nav_scroll_axis(), -1.0f, 1.0f);
}

float gamepad_consume_touchpad_menu_scroll_steps()
{
    const float scroll_steps = g_touchpad_menu_scroll_steps;
    g_touchpad_menu_scroll_steps = 0.0f;
    if (g_message_log_close_cooldown > 0.0f || !is_gamepad_input_active()
        || rf::gameseq_get_state() != rf::GS_OPTIONS_MENU || legacy_menus_enabled()) {
        return 0.0f;
    }
    return scroll_steps;
}

void gamepad_draw_menu_toasts()
{
    if (!is_gamepad_menu_navigation_state()
        || (rf::gameseq_get_state() == rf::GS_OPTIONS_MENU && !legacy_menus_enabled())) {
        g_gyro_cursor_toasts.reset();
        return;
    }
    if (!g_gyro_cursor_toasts.has_toasts())
        return;

    g_gyro_cursor_toasts.begin_pass(UiPass::Draw);
    g_gyro_cursor_toasts.style = settings_menu_style();
    const float scale = menu_screen_scale();
    g_gyro_cursor_toasts.set_scale(scale);
    g_gyro_cursor_toasts.draw_toasts(menu_font(false, 17.0f, scale));
    rf::gr::reset_clip();
}

static void gamepad_do_menu_frame()
{
    if (g_menu_nav.deferred_btn_down != -1) {
        if (menu_nav_on_button_down(g_menu_nav.deferred_btn_down, g_menu_nav.deferred_btn_down_device))
            input_record_activity(InputDevice::Gamepad);
        g_menu_nav.deferred_btn_down = -1;
    }
    if (g_menu_nav.deferred_btn_up != -1) {
        menu_nav_on_button_up(g_menu_nav.deferred_btn_up, g_menu_nav.deferred_btn_up_device);
        g_menu_nav.deferred_btn_up = -1;
    }

    menu_nav_handle_gyro_cursor_frame();
    menu_nav_handle_cursor_frame();
    menu_nav_tick_dpad_repeat();
    menu_nav_tick_scroll();
}

// Health-indicator LED thresholds/colors, expressed as a percentage of max life.
static constexpr float k_led_red_threshold    = 20.0f; // at/below -> red
static constexpr float k_led_orange_threshold = 30.0f; // at/below -> orange
// Rust-orange used while a menu/pause overlay is up, matching the game's Mars color palette.
static constexpr uint8_t k_led_menu_color[3] = {180, 60, 0};

static void gamepad_set_led(uint8_t r, uint8_t g, uint8_t b)
{
    if (!g_led_supported)
        return;
    for (auto* gp : g_gamepads)
        if (gp) SDL_SetGamepadLED(gp, r, g, b);
}

// Returns current health as a percentage of max life, or -1.0f if unavailable.
static float get_local_player_health_pct()
{
    auto* ep = rf::local_player_entity;
    if (!ep || !ep->info || ep->info->max_life <= 0.0f)
        return -1.0f;
    return std::clamp(ep->life / ep->info->max_life * 100.0f, 0.0f, 100.0f);
}

// Drives the gamepad LED from local player health while in gameplay:
// green (>30%), orange (21-30%), red (1-20%), off (0% / dead, until a menu appears).
// Outside of active gameplay (menus, limbo, etc.) the LED shows the menu color instead.
static void gamepad_led_do_frame()
{
    if (!g_led_supported || !g_alpine_game_config.gamepad_lightbar_effects)
        return;

    if (rf::gameseq_get_state() != rf::GS_GAMEPLAY || !rf::keep_mouse_centered) {
        gamepad_set_led(k_led_menu_color[0], k_led_menu_color[1], k_led_menu_color[2]);
        return;
    }

    auto* ep = rf::local_player_entity;
    if (!ep || rf::entity_is_dying(ep)) {
        gamepad_set_led(0, 0, 0);
        return;
    }

    float pct = get_local_player_health_pct();
    if (pct < 0.0f)
        return;

    if (pct <= 0.0f)
        gamepad_set_led(0, 0, 0);
    else if (pct <= k_led_red_threshold)
        gamepad_set_led(200, 0, 0);
    else if (pct <= k_led_orange_threshold)
        gamepad_set_led(255, 140, 0);
    else
        gamepad_set_led(0, 220, 0);
}

void gamepad_do_frame()
{
    memcpy(g_action_prev, g_action_curr, sizeof(g_action_curr));
    sdl_input_poll();

    if (g_message_log_close_cooldown > 0.0f) {
        g_message_log_close_cooldown -= rf::frametime;
        if (g_message_log_close_cooldown < 0.0f)
            g_message_log_close_cooldown = 0.0f;
        return;
    }

    gyro_update_calibration_mode();

    if (!is_gamepad_input_active())
        return;

    update_stick_movement();

    if (is_gamepad_menu_navigation_state())
        gamepad_do_menu_frame();

    g_local_player_body_vmesh = rf::local_player ? rf::get_player_entity_parent_vmesh(rf::local_player) : nullptr;

    if (gamepad_any_open()) {
        rumble_do_frame();
        gamepad_led_do_frame();
    }
}

// Flick stick is based on GyroWiki documents
// http://gyrowiki.jibbsmart.com/blog:good-gyro-controls-part-2:the-flick-stick
static void gamepad_apply_flickstick(SDL_GamepadAxis cam_x, SDL_GamepadAxis cam_y,
                                    float& yaw_delta, float& pitch_delta)
{
    yaw_delta = 0.0f;
    pitch_delta = 0.0f;

    // Raw axes — no deadzone remapping to avoid quadrant snapping in the angle math.
    auto* primary_gp = gamepad_get_primary();
    float rx = primary_gp ? gamepad_get_axis(primary_gp, cam_x) : 0.0f;
    float ry = primary_gp ? gamepad_get_axis(primary_gp, cam_y) : 0.0f;

    float stick_mag      = std::hypot(rx, ry);
    bool  in_flick_zone  = stick_mag >  g_alpine_game_config.gamepad_flickstick_deadzone;
    bool  fully_released = stick_mag <= g_alpine_game_config.gamepad_flickstick_release_deadzone;
    float smooth         = g_alpine_game_config.gamepad_flickstick_smoothing;
    float sweep          = g_alpine_game_config.gamepad_flickstick_sweep;

    float flick_angle = std::atan2(rx, -ry);

    if (in_flick_zone) {
        if (!g_flickstick_was_in_flick_zone) {
            g_flickstick_flick_progress = 0.0f;
            g_flickstick_flick_size     = flick_angle * sweep;
        } else {
            float turn_delta = angle_diff(flick_angle, g_flickstick_prev_stick_angle) * sweep;

            if (smooth > 0.0f) {
                constexpr float k_max_threshold = 0.3f;
                float threshold2 = smooth * k_max_threshold;
                float threshold1 = threshold2 * 0.5f;
                float direct_weight = std::clamp((std::abs(turn_delta) - threshold1) / (threshold2 - threshold1), 0.0f, 1.0f);
                g_flickstick_turn_smooth_idx = (g_flickstick_turn_smooth_idx + 1) % k_turn_smooth_buf_size;
                g_flickstick_turn_smooth_buf[g_flickstick_turn_smooth_idx] = turn_delta * (1.0f - direct_weight);
                float avg = 0.0f;
                for (int i = 0; i < k_turn_smooth_buf_size; ++i) avg += g_flickstick_turn_smooth_buf[i];
                turn_delta = turn_delta * direct_weight + avg / k_turn_smooth_buf_size;
            }

            yaw_delta += turn_delta;
        }
    } else if (fully_released && g_flickstick_was_in_flick_zone) {
        memset(g_flickstick_turn_smooth_buf, 0, sizeof(g_flickstick_turn_smooth_buf));
        g_flickstick_turn_smooth_idx = 0;
    }

    g_flickstick_prev_stick_angle  = flick_angle;
    g_flickstick_was_in_flick_zone = in_flick_zone || (g_flickstick_was_in_flick_zone && !fully_released);

    constexpr float k_flick_time = 0.1f;
    if (g_flickstick_flick_progress < k_flick_time) {
        float last_t = g_flickstick_flick_progress / k_flick_time;
        g_flickstick_flick_progress = std::min(g_flickstick_flick_progress + rf::frametime, k_flick_time);
        float this_t = g_flickstick_flick_progress / k_flick_time;
        auto warp_ease_out = [](float t) -> float { float f = 1.0f - t; return 1.0f - f * f; };
        yaw_delta += (warp_ease_out(this_t) - warp_ease_out(last_t)) * g_flickstick_flick_size;
    }

    if (g_alpine_game_config.gamepad_flickstick_invert)
        yaw_delta = -yaw_delta;
}

static void gamepad_apply_joystick(SDL_GamepadAxis cam_x, SDL_GamepadAxis cam_y, float cam_dz,
                                   float zoom_sens, float& yaw_delta, float& pitch_delta)
{
    float rx, ry;
    get_axis_circular(cam_x, cam_y, cam_dz, rx, ry);

    float joy_yaw_sign   = g_alpine_game_config.gamepad_joy_invert_x ? -1.0f : 1.0f;
    float joy_pitch_sign = g_alpine_game_config.gamepad_joy_invert_y ? 1.0f : -1.0f;
    // Reset flickstick state so switching back to flickstick always starts a fresh flick.
    g_flickstick_was_in_flick_zone = false;
    g_flickstick_flick_size        = 0.0f;
    memset(g_flickstick_turn_smooth_buf, 0, sizeof(g_flickstick_turn_smooth_buf));
    g_flickstick_turn_smooth_idx   = 0;
    yaw_delta   = joy_yaw_sign * rf::frametime * g_alpine_game_config.gamepad_joy_sensitivity * rx * zoom_sens;
    pitch_delta = joy_pitch_sign * rf::frametime * g_alpine_game_config.gamepad_joy_sensitivity * ry * zoom_sens;
}

// Shared zoom-based sensitivity scaling for scanning/scoped weapons (joystick and gyro camera input).
static float compute_zoom_sensitivity_scale(bool has_player_entity, float scanner_sens_value,
                                            float scope_sens_value, float scope_dynamic_sens_value)
{
    if (!has_player_entity)
        return 1.0f;

    if (rf::local_player->fpgun_data.scanning_for_target)
        return scanner_sens_value;

    // Same zoom the mouse uses: a vehicle turret's zoom has no fpgun zoom_factor behind it.
    float zoom = std::max(rf::local_player->fpgun_data.zoom_factor, vehicle_gun_zoom_fov_scale());
    if (zoom <= 1.0f)
        return 1.0f;

    if (g_alpine_game_config.scope_static_sensitivity)
        return scope_sens_value;

    constexpr float zoom_scale = 30.0f;
    float divisor = (zoom - 1.0f) * scope_dynamic_sens_value * zoom_scale;
    return divisor > 1.0f ? 1.0f / divisor : 1.0f;
}

static void gamepad_apply_gyro(bool has_player_entity, float& yaw_delta, float& pitch_delta)
{
    float gyro_pitch, gyro_yaw;
    gyro_get_axis_orientation(gyro_pitch, gyro_yaw);
    float gyro_sensitivity = gyro_get_acceleration(gyro_pitch, gyro_yaw);
    gyro_apply_smoothing(gyro_pitch, gyro_yaw);
    gyro_apply_tightening(gyro_pitch, gyro_yaw);

    constexpr float deg2rad = 3.14159265f / 180.0f;
    float sens = gyro_sensitivity * deg2rad * rf::frametime;

    float gyro_zoom_sens = compute_zoom_sensitivity_scale(has_player_entity,
        g_gamepad_scanner_gyro_sensitivity_value, g_gamepad_scope_gyro_sensitivity_value,
        g_gamepad_scope_gyro_applied_dynamic_sensitivity_value);

    float out_yaw   = -gyro_yaw   * sens * gyro_zoom_sens;
    float out_pitch =  gyro_pitch * sens * gyro_zoom_sens;

    if (g_alpine_game_config.gamepad_gyro_invert_x)
        out_yaw = -out_yaw;
    if (g_alpine_game_config.gamepad_gyro_invert_y)
        out_pitch = -out_pitch;
    gyro_apply_vh_mixer(out_pitch, out_yaw);

    yaw_delta   += out_yaw;
    pitch_delta += out_pitch;
}

// Camera pad swipe, scaled like the other look inputs while zoomed.
static void gamepad_apply_touchpad(bool has_player_entity, float& yaw_delta, float& pitch_delta)
{
    if (g_touchpad_cam_dx == 0.0f && g_touchpad_cam_dy == 0.0f) return;

    float touchpad_zoom_sens = compute_zoom_sensitivity_scale(has_player_entity,
        g_gamepad_scanner_touchpad_sensitivity_value, g_gamepad_scope_touchpad_sensitivity_value,
        g_gamepad_scope_touchpad_applied_dynamic_sensitivity_value);

    constexpr float deg2rad = 3.14159265f / 180.0f;
    float sens = g_alpine_game_config.gamepad_touchpad_sensitivity * deg2rad;
    float invert = g_alpine_game_config.gamepad_touchpad_invert_y ? 1.0f : -1.0f;
    yaw_delta   += g_touchpad_cam_dx * sens * touchpad_zoom_sens;
    pitch_delta += g_touchpad_cam_dy * sens * touchpad_zoom_sens * invert;
    reset_touchpad_camera_delta();
}

// Multiplayer vehicle look follows the same two diversions as mouse_get_delta_hook.
static bool gamepad_vehicle_look_is_external()
{
    if (!rf::is_multi)
        return false;
    if (rf::keep_mouse_centered && vehicle_physics_camera_owns_driver_look())
        return true;
    rf::Entity* ep = rf::local_player_entity;
    return ep && rf::entity_in_vehicle(ep) && !vehicle_rider_keeps_own_orient(ep);
}

static bool gamepad_driver_steers_hull()
{
    return rf::is_multi && rf::local_player_entity
        && rf::entity_in_vehicle(rf::local_player_entity)
        && !vehicle_rider_keeps_own_orient(rf::local_player_entity);
}

// Gyro look. The vehicle camera (hull-steering and orbit seats) is opt-in via gyro_vehicle_camera; a gunner's
// turret aim and everything on the entity route follow the normal gyro settings.
static bool gyro_look_allowed(bool vehicle_camera)
{
    return g_motion_sensors_supported
        && g_alpine_game_config.gamepad_gyro_enabled
        && g_alpine_game_config.gamepad_gyro_sensitivity > 0.0f
        && (!vehicle_camera || g_alpine_game_config.gamepad_gyro_vehicle_camera)
        && gyro_ratcheting_is_active();
}

void consume_raw_gamepad_deltas(float& pitch_delta, float& yaw_delta)
{
    pitch_delta = 0.0f;
    yaw_delta   = 0.0f;

    if (g_message_log_close_cooldown > 0.0f) {
        reset_touchpad_camera_delta();
        return;
    }

    const bool has_player_entity = rf::local_player_entity && !rf::entity_is_dying(rf::local_player_entity);
    const bool freelook_camera_active = is_freelook_camera();
    const bool is_freelook = !has_player_entity && freelook_camera_active;
    
    // Early exit: clear camera state when not in active gameplay
    if (!is_gamepad_input_active() || !rf::keep_mouse_centered || (!has_player_entity && !is_freelook)) {
        reset_gamepad_camera_state();
        reset_touchpad_camera_delta();
        return;
    }

    // Suppress camera input while viewing a security camera
    if (rf::local_player && rf::local_player->view_from_handle != -1) {
        release_movement_keys();
        reset_gamepad_camera_state();
        reset_touchpad_camera_delta();
        return;
    }

    // The seats that steer the hull or orbit get their look elsewhere, as the mouse's do.
    if (!freelook_camera_active && gamepad_vehicle_look_is_external()) {
        reset_gamepad_camera_state();
        return;
    }

    SDL_GamepadAxis cam_x, cam_y;
    float cam_dz;
    get_stick_axes(true, cam_x, cam_y, cam_dz);

    bool is_scoped_or_scanning = has_player_entity
        && (rf::player_fpgun_is_zoomed(rf::local_player) || rf::local_player->fpgun_data.scanning_for_target);

    update_gamepad_scoped_sensitivities();

    float gamepad_zoom_sens = compute_zoom_sensitivity_scale(has_player_entity,
        g_gamepad_scanner_sensitivity_value, g_gamepad_scope_sensitivity_value,
        g_gamepad_scope_applied_dynamic_sensitivity_value);

    // The stick stands down while a finger is on the camera pad.
    auto* touchpad_gp = g_touchpad.active ? SDL_GetGamepadFromID(g_touchpad.which) : nullptr;
    const bool cam_pad_active = touchpad_gp
        && (SDL_GetNumGamepadTouchpads(touchpad_gp) >= 2 || g_alpine_game_config.gamepad_single_touchpad_camera);
    bool allow_flickstick = g_alpine_game_config.gamepad_joy_camera && !freelook_camera_active
        && (!is_scoped_or_scanning || g_alpine_game_config.gamepad_flickstick_allow_scoped);
    if (!cam_pad_active) {
        if (allow_flickstick) {
            gamepad_apply_flickstick(cam_x, cam_y, yaw_delta, pitch_delta);
            yaw_delta   *= gamepad_zoom_sens;
            pitch_delta *= gamepad_zoom_sens;
        } else {
            gamepad_apply_joystick(cam_x, cam_y, cam_dz, gamepad_zoom_sens, yaw_delta, pitch_delta);
        }
    }

    // A jeep gunners keeps the camera, turret aim also follows gyro camera.
    const bool sp_vehicle = !rf::is_multi && has_player_entity && rf::entity_in_vehicle(rf::local_player_entity)
        && !rf::entity_is_jeep_gunner(rf::local_player_entity);
    if (!freelook_camera_active && gyro_look_allowed(sp_vehicle))
        gamepad_apply_gyro(has_player_entity, yaw_delta, pitch_delta);

    // Single-player vehicles take the swipe through ci.rot in apply_vehicle_camera_input instead.
    if (!sp_vehicle) {
        if (gamepad_touchpad_camera_available())
            gamepad_apply_touchpad(has_player_entity, yaw_delta, pitch_delta);
        else
            reset_touchpad_camera_delta();
    }

    g_camera_gamepad_dx += pitch_delta;
    g_camera_gamepad_dy += yaw_delta;
    pitch_delta = g_camera_gamepad_dx;
    yaw_delta = g_camera_gamepad_dy;
    g_camera_gamepad_dx = 0.0f;
    g_camera_gamepad_dy = 0.0f;
}

// Orbit-view vehicle driver's look: its own read, like consume_vehicle_orbit_mouse_deltas, so no
// flick stick or scope scaling. Gyro follows gyro_vehicle_camera.
void consume_vehicle_orbit_gamepad_deltas(float& pitch_delta, float& yaw_delta)
{
    pitch_delta = 0.0f;
    yaw_delta   = 0.0f;

    if (g_message_log_close_cooldown > 0.0f || !is_gamepad_input_active() || !rf::keep_mouse_centered
        || !rf::local_player_entity || rf::entity_is_dying(rf::local_player_entity)) {
        return;
    }

    SDL_GamepadAxis cam_x, cam_y;
    float cam_dz;
    get_stick_axes(true, cam_x, cam_y, cam_dz);
    gamepad_apply_joystick(cam_x, cam_y, cam_dz, 1.0f, yaw_delta, pitch_delta);

    if (gyro_look_allowed(true)) {
        gamepad_apply_gyro(false, yaw_delta, pitch_delta); // false: no scope/scanner scaling, like the mouse
    }

    if (gamepad_touchpad_camera_available())
        gamepad_apply_touchpad(false, yaw_delta, pitch_delta);
}

void flush_freelook_gamepad_deltas()
{
    if (!is_freelook_camera() || !rf::local_player || !rf::local_player->cam)
        return;
    rf::Entity* cam_entity = rf::local_player->cam->camera_entity;
    if (!cam_entity)
        return;

    float gamepad_pitch = 0.0f, gamepad_yaw = 0.0f;
    consume_raw_gamepad_deltas(gamepad_pitch, gamepad_yaw);
    if (gamepad_pitch == 0.0f && gamepad_yaw == 0.0f)
        return;

    cam_entity->control_data.eye_phb.x += gamepad_pitch;
    cam_entity->control_data.phb.y += gamepad_yaw;
}

static bool is_gamepad_controls_rebind_active()
{
    return g_bind_capture_active;
}

FunHook<bool(rf::ControlConfig*, rf::ControlConfigAction)> control_is_control_down_hook{
    0x00430F40,
    [](rf::ControlConfig* ccp, rf::ControlConfigAction action) -> bool {
        return control_is_control_down_hook.call_target(ccp, action) || action_is_down(action);
    },
};

FunHook<bool(rf::ControlConfig*, rf::ControlConfigAction, bool*)> control_config_check_pressed_hook{
    0x0043D4F0,
    [](rf::ControlConfig* ccp, rf::ControlConfigAction action, bool* just_pressed) -> bool {
        bool result = control_config_check_pressed_hook.call_target(ccp, action, just_pressed);
        if (result) return true;

        int idx = static_cast<int>(action);
        if (idx < 0 || idx >= k_action_count || !g_action_curr[idx])
            return false;

        bool is_just_pressed = !g_action_prev[idx];
        if (ccp->bindings[idx].press_mode != 0 || is_just_pressed) {
            if (just_pressed) *just_pressed = is_just_pressed;
            return true;
        }
        return false;
    },
};

static bool is_local_player_vehicle(rf::Entity* entity)
{
    if (!rf::local_player_entity || !rf::entity_in_vehicle(rf::local_player_entity))
        return false;
    rf::Entity* vehicle = rf::entity_from_handle(rf::local_player_entity->host_handle);
    return vehicle == entity;
}

// Camera pad swipe rate (delta / frametime) mapped to ci.rot, the same ±1.0 range as keyboard input.
static void apply_vehicle_touchpad_input(rf::Entity* entity, float pitch_scale)
{
    if (!gamepad_touchpad_camera_available()) return;
    if (rf::frametime > 0.0f) {
        constexpr float k_touchpad_vehicle_deadzone = 0.0015f;
        float mag = std::sqrt(g_touchpad_cam_dx * g_touchpad_cam_dx + g_touchpad_cam_dy * g_touchpad_cam_dy);
        if (mag >= k_touchpad_vehicle_deadzone) {
            constexpr float deg2rad = 3.14159265f / 180.0f;
            constexpr float touchpad_to_rot = 2.0f / 3.14159265f; // pi/2 rad = 1.0 rot unit
            constexpr float k_default_touchpad_sens = 2.0f;       // 180 degrees * deg2rad * touchpad_to_rot
            float sens = g_alpine_game_config.gamepad_touchpad_sensitivity * deg2rad * touchpad_to_rot / k_default_touchpad_sens;
            float invert = g_alpine_game_config.gamepad_touchpad_invert_y ? 1.0f : -1.0f;
            entity->ai.ci.rot.y += std::clamp(g_touchpad_cam_dx / rf::frametime * sens, -1.0f, 1.0f);
            entity->ai.ci.rot.x += std::clamp(invert * g_touchpad_cam_dy / rf::frametime * sens, -1.0f, 1.0f) * pitch_scale;
        }
    }
    reset_touchpad_camera_delta();
}

// Inject stick + gyro into vehicle rotation (ci.rot, range ±1.0 like keyboard input).
// pitch_scale maps the pitch axis into the range the consumer expects of ci.rot.x.
static void apply_vehicle_camera_input(rf::Entity* entity, float pitch_scale = 1.0f,
                                       const VehicleFlightTuning* flight_tuning = nullptr)
{
    SDL_GamepadAxis rot_x, rot_y;
    float rot_dz;
    get_stick_axes(true, rot_x, rot_y, rot_dz);
    constexpr float k_vehicle_dz_multiplier = 1.2f;
    float rx = get_axis(rot_x, rot_dz * k_vehicle_dz_multiplier);
    float ry = get_axis(rot_y, rot_dz * k_vehicle_dz_multiplier);
    float joy_yaw_sign   = g_alpine_game_config.gamepad_joy_invert_x ? -1.0f : 1.0f;
    float joy_pitch_sign = g_alpine_game_config.gamepad_joy_invert_y ? 1.0f : -1.0f;
    // Without flight tuning, default sensitivity (2.5) will scale vehicle input to match expected scale.
    constexpr float k_default_sens = 2.5f;
    float joy_sens = g_alpine_game_config.gamepad_joy_sensitivity / k_default_sens;
    float joy_yaw_scale = 1.0f;
    float joy_pitch_scale = 1.0f;
    if (flight_tuning) {
        joy_yaw_scale = flight_tuning->yaw_rate > 0.0f ? k_default_sens / flight_tuning->yaw_rate : 0.0f;
        joy_pitch_scale = flight_tuning->pitch_rate > 0.0f ? k_default_sens / flight_tuning->pitch_rate : 0.0f;
    }
    entity->ai.ci.rot.y += std::clamp(joy_yaw_sign * rx * joy_sens * joy_yaw_scale, -1.0f, 1.0f);
    entity->ai.ci.rot.x += std::clamp(joy_pitch_sign * ry * joy_sens * joy_pitch_scale, -1.0f, 1.0f) * pitch_scale;

    // Normalized by k_default_sens so input method's camera sensitivity values are equalized.
    if (gyro_look_allowed(true)) {
        float gyro_pitch, gyro_yaw;
        gyro_get_axis_orientation(gyro_pitch, gyro_yaw);
        float gyro_sensitivity = gyro_get_acceleration(gyro_pitch, gyro_yaw);
        gyro_apply_smoothing(gyro_pitch, gyro_yaw);
        gyro_apply_tightening(gyro_pitch, gyro_yaw);
        gyro_apply_vh_mixer(gyro_pitch, gyro_yaw);

        constexpr float gyro_to_rot = 1.0f / 90.0f;
        float sens = gyro_sensitivity / k_default_sens;
        float yaw_sign = g_alpine_game_config.gamepad_gyro_invert_x ? -1.0f : 1.0f;
        float pitch_sign = g_alpine_game_config.gamepad_gyro_invert_y ? -1.0f : 1.0f;
        float gyro_yaw_scale = 1.0f;
        float gyro_pitch_scale = 1.0f;
        if (flight_tuning) {
            constexpr float gyro_rate_scale = k_default_sens * 90.0f * vehicle_deg_to_rad;
            gyro_yaw_scale = flight_tuning->yaw_rate > 0.0f ? gyro_rate_scale / flight_tuning->yaw_rate : 0.0f;
            gyro_pitch_scale = flight_tuning->pitch_rate > 0.0f ? gyro_rate_scale / flight_tuning->pitch_rate : 0.0f;
        }
        entity->ai.ci.rot.y += std::clamp(yaw_sign * -gyro_yaw * gyro_to_rot * sens * gyro_yaw_scale, -1.0f, 1.0f);
        entity->ai.ci.rot.x += std::clamp(pitch_sign * gyro_pitch * gyro_to_rot * sens * gyro_pitch_scale, -1.0f, 1.0f) * pitch_scale;
    }

    if (rf::is_multi || !rf::entity_is_jeep_gunner(rf::local_player_entity))
        apply_vehicle_touchpad_input(entity, pitch_scale);
}

// Multiplayer vphys hulls skip physics_simulate_entity, so the seat that steers one gets its stick and
// gyro here, from the vphys step. An orbit-view driver's look is read by the vehicle camera instead.
void gamepad_apply_vehicle_driver_input(rf::Entity* vehicle)
{
    // The engine halves the pitch axis (0x00430BE8) before it lands in ci.rot.x, and the multiplayer
    // flight model doubles it back; mouse and keys arrive halved, so the stick and gyro must too.
    constexpr float engine_pitch_axis_scale = 0.5f;
    if (is_gamepad_input_active() && is_local_player_vehicle(vehicle)
        && gamepad_driver_steers_hull() && !vehicle_physics_camera_owns_driver_look()) {
        VehicleFlightTuning tuning;
        if (vehicle_damage_class(vehicle) == VDC_FIGHTER && vehicle->info->name == "Fighter01"
            && vehicle_physics_class_flight_tuning(VDC_FIGHTER, tuning)) {
            apply_vehicle_camera_input(vehicle, engine_pitch_axis_scale, &tuning);
        } else {
            apply_vehicle_camera_input(vehicle, engine_pitch_axis_scale);
        }
    }
}

FunHook<void(rf::Entity*)> physics_simulate_entity_hook{
    0x0049F3C0,
    [](rf::Entity* entity) {
        if (entity == rf::local_player_entity && (rf::entity_is_dying(entity) || is_gamepad_menu_state())) {
            entity->ai.ci.move.x = 0.0f;
            entity->ai.ci.move.z = 0.0f;
        } else if (is_gamepad_input_active() && entity == rf::local_player_entity
            && g_move_mag > 0.001f && !is_freelook_camera()) {
            if (rf::is_multi) {
                float inv_mag = 1.0f / g_move_mag;
                entity->ai.ci.move.x = g_move_lx * inv_mag;
                entity->ai.ci.move.z = -g_move_ly * inv_mag;
            } else {
                entity->ai.ci.move.x = g_move_lx;
                entity->ai.ci.move.z = -g_move_ly;
            }
        }

        if (is_gamepad_input_active() && is_local_player_vehicle(entity)
            && (!rf::is_multi || !vehicle_physics_camera_owns_driver_look()))
            apply_vehicle_camera_input(entity);

        physics_simulate_entity_hook.call_target(entity);
    },
};

static bool fpgun_should_scale(rf::Player* player)
{
    if (player != rf::local_player || rf::is_multi)
        return false;
    if (!(g_move_mag > 0.001f && g_move_mag < 0.999f))
        return false;
    if (!(rf::player_fpgun_is_in_state_anim(player, rf::WS_IDLE)
          || rf::player_fpgun_is_in_state_anim(player, rf::WS_RUN)))
        return false;

    if (rf::player_fpgun_action_anim_is_playing(player, rf::WA_FIRE)
        || rf::player_fpgun_action_anim_is_playing(player, rf::WA_ALT_FIRE)
        || rf::player_fpgun_action_anim_is_playing(player, rf::WA_FIRE_FAIL)
        || rf::player_fpgun_action_anim_is_playing(player, rf::WA_DRAW)
        || rf::player_fpgun_action_anim_is_playing(player, rf::WA_HOLSTER)
        || rf::player_fpgun_action_anim_is_playing(player, rf::WA_RELOAD)
        || rf::player_fpgun_action_anim_is_playing(player, rf::WA_JUMP)
        || rf::player_fpgun_action_anim_is_playing(player, rf::WA_CUSTOM_START)
        || rf::player_fpgun_action_anim_is_playing(player, rf::WA_CUSTOM_LEAVE))
    {
        return false;
    }

    return true;
}

static FunHook<void(rf::Player*)> player_fpgun_process_hook{
    0x004AA6D0,
    [](rf::Player* player) {
        bool scale = fpgun_should_scale(player);
        if (scale)
            g_scaling_fpgun_vmesh = true;

        player_fpgun_process_hook.call_target(player);

        if (scale)
            g_scaling_fpgun_vmesh = false;
    },
};

static FunHook<void(rf::VMesh*, float, int, rf::Vector3*, rf::Matrix3*, int)> vmesh_process_hook{
    0x00503360,
    [](rf::VMesh* vmesh, float frametime, int increment_only, rf::Vector3* pos, rf::Matrix3* orient, int lod_level) {
        bool is_player_body = vmesh == g_local_player_body_vmesh;
        if (!rf::is_multi && g_move_mag > 0.001f && g_move_mag < 0.999f
                && (is_player_body || g_scaling_fpgun_vmesh))
            frametime *= g_move_mag;
        vmesh_process_hook.call_target(vmesh, frametime, increment_only, pos, orient, lod_level);
    },
};

ConsoleCommand2 joy_sens_cmd{
    "joy_sens",
    [](std::optional<float> val) {
        if (val) g_alpine_game_config.gamepad_joy_sensitivity = std::max(0.0f, val.value());
        rf::console::print("Gamepad sensitivity: {:.4f}", g_alpine_game_config.gamepad_joy_sensitivity);
    },
    "Set gamepad look sensitivity",
    "joy_sens <value>",
};

ConsoleCommand2 joy_camera_invert_x_cmd{
    "joy_camera_invert_x",
    [](std::optional<int> val) {
        if (val) g_alpine_game_config.gamepad_joy_invert_x = val.value() != 0;
        rf::console::print("Joy invert X: {}", g_alpine_game_config.gamepad_joy_invert_x ? "on" : "off");
    },
    "Toggle Joystick Camera X-axis invert",
    "joy_camera_invert_x <0|1>",
};

ConsoleCommand2 joy_camera_invert_y_cmd{
    "joy_camera_invert_y",
    [](std::optional<int> val) {
        if (val) g_alpine_game_config.gamepad_joy_invert_y = val.value() != 0;
        rf::console::print("Joy invert Y: {}", g_alpine_game_config.gamepad_joy_invert_y ? "on" : "off");
    },
    "Toggle Joystick Camera Y-axis invert",
    "joy_camera_invert_y <0|1>",
};

ConsoleCommand2 swap_sticks_cmd{
    "joy_swap_sticks",
    [](std::optional<float> val) {
        if (val) g_alpine_game_config.gamepad_swap_sticks = *val != 0;
        rf::console::print("Swap sticks: {}", g_alpine_game_config.gamepad_swap_sticks ? "enabled" : "disabled");
    },
    "Swap left and right analog sticks",
    "joy_swap_sticks <0|1>",
};

ConsoleCommand2 joy_move_deadzone_cmd{
    "joy_move_deadzone",
    [](std::optional<float> val) {
        if (val) g_alpine_game_config.gamepad_move_deadzone = std::clamp(val.value(), 0.0f, 0.9f);
        rf::console::print("Gamepad move deadzone: {:.2f}", g_alpine_game_config.gamepad_move_deadzone);
    },
    "Set movement stick deadzone",
    "joy_move_deadzone <value> (valid range: 0.0 - 0.9)",
};

ConsoleCommand2 joy_camera_deadzone_cmd{
    "joy_camera_deadzone",
    [](std::optional<float> val) {
        if (val) g_alpine_game_config.gamepad_look_deadzone = std::clamp(val.value(), 0.0f, 0.9f);
        rf::console::print("Gamepad look deadzone: {:.2f}", g_alpine_game_config.gamepad_look_deadzone);
    },
    "Set camera stick deadzone",
    "joy_camera_deadzone <value> (valid range: 0.0 - 0.9)",
};

ConsoleCommand2 joy_scope_sens_cmd{
    "joy_scope_sens",
    [](std::optional<float> val) {
        if (val) g_alpine_game_config.set_gamepad_scope_sens_mod(val.value());
        rf::console::print("Gamepad scope sensitivity modifier: {:.4f}", g_alpine_game_config.gamepad_scope_sensitivity_modifier);
    },
    "Set gamepad scope sensitivity modifier",
    "joy_scope_sens <value>",
};

ConsoleCommand2 joy_scanner_sens_cmd{
    "joy_scanner_sens",
    [](std::optional<float> val) {
        if (val) g_alpine_game_config.set_gamepad_scanner_sens_mod(val.value());
        rf::console::print("Gamepad scanner sensitivity modifier: {:.4f}", g_alpine_game_config.gamepad_scanner_sensitivity_modifier);
    },
    "Set gamepad scanner sensitivity modifier",
    "joy_scanner_sens <value>",
};

ConsoleCommand2 joy_flickstick_cmd{
    "joy_flickstick",
    [](std::optional<int> val) {
        if (val) g_alpine_game_config.gamepad_joy_camera = val.value() != 0;
        rf::console::print("Joy flick-stick: {}", g_alpine_game_config.gamepad_joy_camera ? "enabled" : "disabled");
    },
    "Enable/disable flick stick for on-foot camera",
    "joy_flickstick <0|1>",
};

ConsoleCommand2 joy_flickstick_sweep_cmd{
    "joy_flickstick_sweep",
    [](std::optional<float> val) {
        if (val) g_alpine_game_config.gamepad_flickstick_sweep = std::clamp(val.value(), 0.01f, 6.0f);
        rf::console::print("Gamepad flickstick sweep: {:.2f}", g_alpine_game_config.gamepad_flickstick_sweep);
    },
    "Set flick stick sweep sensitivity",
    "joy_flickstick_sweep <value> (valid range: 0.01 - 6.0)",
};

ConsoleCommand2 joy_flickstick_invert_cmd{
    "joy_flickstick_invert",
    [](std::optional<int> val) {
        if (val) g_alpine_game_config.gamepad_flickstick_invert = val.value() != 0;
        rf::console::print("Flickstick invert: {}", g_alpine_game_config.gamepad_flickstick_invert ? "on" : "off");
    },
    "Toggle flick stick invert",
    "joy_flickstick_invert <0|1>",
};

ConsoleCommand2 joy_flickstick_smoothing_cmd{
    "joy_flickstick_smoothing",
    [](std::optional<float> val) {
        if (val) g_alpine_game_config.gamepad_flickstick_smoothing = std::clamp(val.value(), 0.0f, 1.0f);
        rf::console::print("Gamepad flickstick smoothing: {:.2f}", g_alpine_game_config.gamepad_flickstick_smoothing);
    },
    "Set flick stick smoothing factor",
    "joy_flickstick_smoothing <value> (valid range: 0.0 - 1.0)",
};

ConsoleCommand2 joy_flickstick_deadzone_cmd{
    "joy_flickstick_deadzone",
    [](std::optional<float> val) {
        if (val) g_alpine_game_config.gamepad_flickstick_deadzone = std::clamp(val.value(), 0.0f, 0.9f);
        rf::console::print("Gamepad flickstick deadzone: {:.2f}", g_alpine_game_config.gamepad_flickstick_deadzone);
    },
    "Set flick stick activation deadzone",
    "joy_flickstick_deadzone <value> (valid range: 0.0 - 0.9)",
};

ConsoleCommand2 joy_flickstick_release_deadzone_cmd{
    "joy_flickstick_release_deadzone",
    [](std::optional<float> val) {
        if (val) g_alpine_game_config.gamepad_flickstick_release_deadzone = std::clamp(val.value(), 0.0f, 0.9f);
        rf::console::print("Gamepad flickstick release deadzone: {:.2f}", g_alpine_game_config.gamepad_flickstick_release_deadzone);
    },
    "Set flick stick release deadzone",
    "joy_flickstick_release_deadzone <value> (valid range: 0.0 - 0.9)",
};

ConsoleCommand2 joy_flickstick_allow_scoped_cmd{
    "joy_flickstick_allow_scoped",
    [](std::optional<int> val) {
        if (val) g_alpine_game_config.gamepad_flickstick_allow_scoped = val.value() != 0;
        rf::console::print("Joy flick-stick in scopes: {}", g_alpine_game_config.gamepad_flickstick_allow_scoped ? "enabled" : "disabled");
    },
    "Allow flick stick to be used when scoped",
    "joy_flickstick_allow_scoped <0|1>",
};

ConsoleCommand2 joy_rumble_cmd{
    "joy_rumble",
    [](std::optional<float> val) {
        if (val) g_alpine_game_config.gamepad_rumble_intensity = std::clamp(val.value(), 0.0f, 1.0f);
        rf::console::print("Gamepad rumble intensity: {:.2f}", g_alpine_game_config.gamepad_rumble_intensity);
    },
    "Set gamepad rumble intensity",
    "joy_rumble <value> (valid range: 0.0 - 1.0)",
};

ConsoleCommand2 joy_rumble_triggers_cmd{
    "joy_rumble_triggers",
    [](std::optional<float> val) {
        if (!g_trigger_rumble_supported) {
            rf::console::print("Value blocked, gamepad does not support Trigger Rumbles");
            return;
        }
        if (val)
            g_alpine_game_config.gamepad_trigger_rumble_intensity = std::clamp(val.value(), 0.0f, 1.0f);
        rf::console::print("Trigger rumble intensity: {:.2f}", g_alpine_game_config.gamepad_trigger_rumble_intensity);
    },
    "Set gamepad trigger rumble intensity (if supported by controller)",
    "joy_rumble_triggers <value> (valid range: 0.0 - 1.0)",
};

ConsoleCommand2 joy_rumble_weapon_cmd{
    "joy_rumble_weapon",
    [](std::optional<int> val) {
        if (val) g_alpine_game_config.gamepad_weapon_rumble_enabled = val.value() != 0;
        rf::console::print("Weapon rumble: {}", g_alpine_game_config.gamepad_weapon_rumble_enabled ? "enabled" : "disabled");
    },
    "Enable/disable weapon rumble",
    "joy_rumble_weapon <0|1>",
};

ConsoleCommand2 joy_rumble_environmental_cmd{
    "joy_rumble_environmental",
    [](std::optional<int> val) {
        if (val) g_alpine_game_config.gamepad_environmental_rumble_enabled = val.value() != 0;
        rf::console::print("Environmental rumble: {}", g_alpine_game_config.gamepad_environmental_rumble_enabled ? "enabled" : "disabled");
    },
    "Enable/disable environmental rumble",
    "joy_rumble_environmental <0|1>",
};

ConsoleCommand2 joy_rumble_when_primary_cmd{
    "joy_rumble_when_primary",
    [](std::optional<int> val) {
        if (val) g_alpine_game_config.gamepad_rumble_when_primary = val.value() != 0;
        rf::console::print("Gamepad rumble only when gamepad is primary input: {}", g_alpine_game_config.gamepad_rumble_when_primary ? "enabled" : "disabled");
    },
    "Enable/disable rumble only when gamepad is the primary input device",
    "joy_rumble_when_primary <0|1>",
};

ConsoleCommand2 joy_rumble_vibration_filter_cmd{
    "joy_rumble_vibration_filter",
    [](std::optional<int> val) {
        if (val) g_alpine_game_config.gamepad_rumble_vibration_filter = std::clamp(val.value(), 0, 2);
        auto mode_name = g_alpine_game_config.gamepad_rumble_vibration_filter == 0 ? "Off" : 
                        g_alpine_game_config.gamepad_rumble_vibration_filter == 1 ? "Auto (when gyro is active)" : "On";
        rf::console::print("Gamepad rumble vibration filter: {} ({})", g_alpine_game_config.gamepad_rumble_vibration_filter, mode_name);
    },
    "Set vibration filter mode (reduces low-frequency rumble, best for gyro aiming)",
    "joy_rumble_vibration_filter <0|1|2> (valid values: 0=Off, 1=Auto, 2=On)",
};

ConsoleCommand2 joy_led_cmd{
    "joy_led",
    [](std::optional<int> val) {
        if (!g_led_supported) {
            rf::console::print("Value blocked, gamepad does not support lightbar");
            return;
        }
        if (val) {
            g_alpine_game_config.gamepad_lightbar_effects = val.value() != 0;
        }
        rf::console::print("Gamepad lightbar health indicator: {}", g_alpine_game_config.gamepad_lightbar_effects ? "enabled" : "disabled");
        if (val && !g_alpine_game_config.gamepad_lightbar_effects)
            rf::console::print("Restart game or use \"joy_reset\" cmd to take effect");
    },
    "[experimental] Enable/disable the gamepad lightbar health indicator",
    "joy_led <0|1>",
};

ConsoleCommand2 touchpad_menu_cursor_sens_cmd{
    "touchpad_menu_cursor_sens",
    [](std::optional<float> val) {
        if (val && !setting_console_set("gamepad_touchpad_menu_cursor_sensitivity", std::to_string(*val))) return;
        rf::console::print("Touchpad menu cursor sensitivity: {:.2f}", g_alpine_game_config.gamepad_touchpad_menu_cursor_sensitivity);
    },
    "Set touchpad cursor sensitivity for menus",
    "touchpad_menu_cursor_sens <value> (valid range: 0.0 - 3.0)",
};

ConsoleCommand2 touchpad_sens_cmd{
    "touchpad_sens",
    [](std::optional<float> val) {
        if (val && !setting_console_set("gamepad_touchpad_sensitivity", std::to_string(*val))) return;
        rf::console::print("Touchpad camera turn per full swipe: {:.1f} degrees", g_alpine_game_config.gamepad_touchpad_sensitivity);
    },
    "Set touchpad camera turn per full swipe (default 180)",
    "touchpad_sens [degrees]",
};

ConsoleCommand2 touchpad_scope_sens_cmd{
    "touchpad_scope_sens",
    [](std::optional<float> val) {
        if (val && !setting_console_set("gamepad_scope_touchpad_sens", std::to_string(*val))) return;
        rf::console::print("Touchpad scope sensitivity modifier: {:.4f}", g_alpine_game_config.gamepad_scope_touchpad_sensitivity_modifier);
    },
    "Set touchpad scope sensitivity modifier (default 0.25)",
    "touchpad_scope_sens [value]",
};

ConsoleCommand2 touchpad_scanner_sens_cmd{
    "touchpad_scanner_sens",
    [](std::optional<float> val) {
        if (val && !setting_console_set("gamepad_scanner_touchpad_sens", std::to_string(*val))) return;
        rf::console::print("Touchpad scanner sensitivity modifier: {:.4f}", g_alpine_game_config.gamepad_scanner_touchpad_sensitivity_modifier);
    },
    "Set touchpad scanner sensitivity modifier (default 0.25)",
    "touchpad_scanner_sens [value]",
};

ConsoleCommand2 touchpad_smoothing_cmd{
    "touchpad_smoothing",
    [](std::optional<float> val) {
        if (val && !setting_console_set("gamepad_touchpad_smoothing", std::to_string(*val))) return;
        rf::console::print("Touchpad smoothing: {:.1f}", g_alpine_game_config.gamepad_touchpad_smoothing);
    },
    "Set touchpad smoothing 0.0-100.0 (default 8.0, higher is smoother)",
    "touchpad_smoothing [value]",
};

ConsoleCommand2 touchpad_filter_cmd{
    "touchpad_filter",
    [](std::optional<int> val) {
        if (val && !setting_console_set("gamepad_touchpad_filter", std::to_string(*val))) return;
        rf::console::print("Touchpad filter: {} (0=Auto, 1=On, 2=Off)", g_alpine_game_config.gamepad_touchpad_filter);
    },
    "Set gameplay touchpad filter mode (default Auto)",
    "touchpad_filter [0|1|2] (0=Auto, 1=On, 2=Off)",
};

ConsoleCommand2 touchpad_single_camera_cmd{
    "touchpad_single_camera",
    [](std::optional<int> val) {
        if (!setting_console_set_bool("gamepad_single_touchpad_camera", val ? std::optional<bool>(*val != 0) : std::nullopt)) return;
        rf::console::print("Single touchpad camera: {}", g_alpine_game_config.gamepad_single_touchpad_camera ? "enabled" : "disabled");
    },
    "Toggle camera control on single-touchpad controllers (default off)",
    "touchpad_single_camera [0|1]",
};

ConsoleCommand2 touchpad_invert_y_cmd{
    "touchpad_invert_y",
    [](std::optional<int> val) {
        if (!setting_console_set_bool("gamepad_touchpad_invert_y", val ? std::optional<bool>(*val != 0) : std::nullopt)) return;
        rf::console::print("Touchpad invert Y: {}", g_alpine_game_config.gamepad_touchpad_invert_y ? "on" : "off");
    },
    "Toggle touchpad camera Y-axis inversion (default 0)",
    "touchpad_invert_y [0|1]",
};

ConsoleCommand2 swap_touchpads_cmd{
    "swap_touchpads",
    [](std::optional<int> val) {
        if (!setting_console_set_bool("gamepad_swap_touchpads", val ? std::optional<bool>(*val != 0) : std::nullopt)) return;
        rf::console::print("Swap touchpads: {}", g_alpine_game_config.gamepad_swap_touchpads ? "enabled" : "disabled");
    },
    "Swap camera and scroll touchpads on dual-touchpad devices (default 0)",
    "swap_touchpads [0|1]",
};

ConsoleCommand2 joy_menu_cursor_sens_cmd{
    "joy_menu_cursor_sens",
    [](std::optional<float> val) {
        if (val && !setting_console_set("gamepad_joy_menu_cursor_sensitivity", std::to_string(*val))) return;
        rf::console::print("Stick menu cursor sensitivity: {:.2f}", g_alpine_game_config.gamepad_joy_menu_cursor_sensitivity);
    },
    "Set stick cursor sensitivity for menus",
    "joy_menu_cursor_sens <value> (valid range: 0.0 - 3.0)",
};

ConsoleCommand2 gyro_menu_cursor_sens_cmd{
    "gyro_menu_cursor_sens",
    [](std::optional<float> val) {
        if (val && !setting_console_set("gamepad_gyro_menu_cursor_sens", std::to_string(*val))) return;
        rf::console::print("Gyro menu cursor sensitivity: {:.2f}", g_alpine_game_config.gamepad_gyro_menu_cursor_sensitivity);
    },
    "Set gyro cursor sensitivity for menus",
    "gyro_menu_cursor_sens <value> (valid range: 0.0 - 3.0)",
};

ConsoleCommand2 gyro_camera_cmd{
    "gyro_camera",
    [](std::optional<int> val) {
        if (val) g_alpine_game_config.gamepad_gyro_enabled = val.value() != 0;
        rf::console::print("Gyro camera: {}", g_alpine_game_config.gamepad_gyro_enabled ? "enabled" : "disabled");
    },
    "Enable/disable gyro camera",
    "gyro_camera <0|1>",
};

ConsoleCommand2 gyro_vehicle_camera_cmd{
    "gyro_vehicle_camera",
    [](std::optional<int> val) {
        if (val) g_alpine_game_config.gamepad_gyro_vehicle_camera = val.value() != 0;
        rf::console::print("Gyro camera for vehicles: {}", g_alpine_game_config.gamepad_gyro_vehicle_camera ? "enabled" : "disabled");
    },
    "Enable/disable gyro camera while in vehicles",
    "gyro_vehicle_camera <0|1>",
};

ConsoleCommand2 gyro_sens_cmd{
    "gyro_sens",
    [](std::optional<float> val) {
        if (val) g_alpine_game_config.gamepad_gyro_sensitivity = std::max(val.value(), 0.0f);
        rf::console::print("Gyro sensitivity: {:.4f}", g_alpine_game_config.gamepad_gyro_sensitivity);
    },
    "Set gyro sensitivity",
    "gyro_sens <value>",
};

ConsoleCommand2 gyro_scope_sens_cmd{
    "gyro_scope_sens",
    [](std::optional<float> val) {
        if (val) g_alpine_game_config.set_gamepad_scope_gyro_sens_mod(val.value());
        rf::console::print("Gamepad scope gyro sensitivity modifier: {:.4f}", g_alpine_game_config.gamepad_scope_gyro_sensitivity_modifier);
    },
    "Set gamepad scope gyro sensitivity modifier",
    "gyro_scope_sens <value>",
};

ConsoleCommand2 gyro_scanner_sens_cmd{
    "gyro_scanner_sens",
    [](std::optional<float> val) {
        if (val) g_alpine_game_config.set_gamepad_scanner_gyro_sens_mod(val.value());
        rf::console::print("Gamepad scanner gyro sensitivity modifier: {:.4f}", g_alpine_game_config.gamepad_scanner_gyro_sensitivity_modifier);
    },
    "Set gamepad scanner gyro sensitivity modifier",
    "gyro_scanner_sens <value>",
};

ConsoleCommand2 input_prompts_cmd{
    "input_prompts",
    [](std::optional<int> val) {
        if (val) {
            g_alpine_game_config.input_prompt_override = std::clamp(*val, 0, 2);
            hud_mark_bindings_dirty();
        }
        static const char* modes[] = {"Auto", "Controller", "Keyboard/Mouse"};
        rf::console::print("Input prompts: {} ({})", modes[g_alpine_game_config.input_prompt_override], g_alpine_game_config.input_prompt_override);
    },
    "Set input prompts displayed within the hud",
    "input_prompts <0|1|2> (valid values: 0=Auto, 1=Controller, 2=Keyboard/Mouse)",
};

ConsoleCommand2 gamepad_prompts_cmd{
    "gamepad_prompts",
    [](std::optional<int> val) {
        static const char* icon_names[] = {
            "Auto", "Generic", "Xbox 360 Controller", "Xbox Wireless Controller",
            "DualShock 3", "DualShock 4", "DualSense", "Nintendo Switch Controller", "Nintendo GameCube Controller",
            "Steam",
        };
        if (val) {
            g_alpine_game_config.gamepad_icon_override = std::clamp(val.value(), 0, 9);
            hud_mark_bindings_dirty();
        }
        rf::console::print("Gamepad icons: {} ({})",
            icon_names[g_alpine_game_config.gamepad_icon_override],
            g_alpine_game_config.gamepad_icon_override);
    },
    "Set gamepad button icon style within the hud",
    "gamepad_prompts <0-9> (valid values: 0=Auto, 1=Generic, 2=Xbox 360, 3=Xbox One/Series, 4=DualShock 3, 5=DualShock 4, 6=DualSense, 7=Nintendo Switch, 8=Nintendo GameCube, 9=Steam)",
};

ConsoleCommand2 joy_reset_cmd{
    "joy_reset",
    [](std::optional<int>) {
        if (!gamepad_any_open()) {
            // No gamepad open — try to pick up any connected one.
            if (SDL_HasGamepad()) {
                int count = 0;
                SDL_JoystickID* ids = SDL_GetGamepads(&count);
                if (ids) {
                    for (int i = 0; i < count; ++i)
                        try_open_gamepad(ids[i]);
                    SDL_free(ids);
                }
            }
            auto* gp = gamepad_get_primary();
            if (gp)
                rf::console::print("Gamepad reset: opened {}", SDL_GetGamepadName(gp));
            else
                rf::console::print("Gamepad reset: no gamepad found");
            return;
        }

        SDL_JoystickID prev_ids[k_max_gamepads] = {};
        int n = 0;
        for (auto* gp : g_gamepads)
            if (gp && n < k_max_gamepads) prev_ids[n++] = SDL_GetGamepadID(gp);
        disconnect_all_gamepads();
        for (int i = 0; i < n; ++i)
            try_open_gamepad(prev_ids[i]);

        auto* gp = gamepad_get_primary();
        if (gp)
            rf::console::print("Gamepad reset: reopened {}", SDL_GetGamepadName(gp));
        else
            rf::console::print("Gamepad reset: failed to reopen gamepad");
    },
    "Close and reopen the SDL gamepad (re-enables sensors, resets gyro state)",
};

bool gamepad_is_motionsensors_supported()
{
    return g_motion_sensors_supported;
}

bool gamepad_is_trigger_rumble_supported()
{
    return g_trigger_rumble_supported;
}

bool gamepad_has_capsense_grip()
{
    return g_capsense_grip_supported;
}

bool gamepad_has_capsense_stick()
{
    return g_capsense_stick_supported;
}

bool gamepad_has_dual_touchpads()
{
    return g_has_dual_touchpads;
}

bool gamepad_touchpad_camera_available()
{
    return g_has_dual_touchpads || (g_touchpad_supported && g_alpine_game_config.gamepad_single_touchpad_camera);
}

bool gamepad_is_touchpad_supported()
{
    for (auto* gp : g_gamepads)
        if (gp && SDL_GetNumGamepadTouchpads(gp) > 0) return true;
    return false;
}

bool gamepad_is_menu_only_action(int action_idx)
{
    return is_menu_only_action(action_idx);
}

bool gamepad_is_multiplayer_action(int action_idx)
{
    return is_multiplayer_actions(action_idx);
}

int gamepad_get_button_for_action(int action_idx)
{
    for (int b = 0; b < SDL_GAMEPAD_BUTTON_COUNT; ++b)
        if (g_button_map[b] == action_idx || g_menu_button_map[b] == action_idx
            || g_multiplayer_button_map[b] == action_idx)
            return b;
    return -1;
}

int gamepad_get_trigger_for_action(int action_idx)
{
    if (g_trigger_action[0] == action_idx || g_menu_trigger_action[0] == action_idx
        || g_multiplayer_trigger_action[0] == action_idx) return 0;
    if (g_trigger_action[1] == action_idx || g_menu_trigger_action[1] == action_idx
        || g_multiplayer_trigger_action[1] == action_idx) return 1;
    return -1;
}

const char* gamepad_get_action_bind_name(int action_idx)
{
    int button = gamepad_get_button_for_action(action_idx);
    if (button >= 0)
        return gamepad_get_scan_code_name(CTRL_GAMEPAD_SCAN_BASE + button);
    int trigger = gamepad_get_trigger_for_action(action_idx);
    if (trigger == 0) return gamepad_get_scan_code_name(CTRL_GAMEPAD_LEFT_TRIGGER);
    if (trigger == 1) return gamepad_get_scan_code_name(CTRL_GAMEPAD_RIGHT_TRIGGER);
    return nullptr;
}

int gamepad_get_button_count()
{
    return SDL_GAMEPAD_BUTTON_COUNT;
}

const char* gamepad_get_scan_code_name(int scan_code)
{
    auto icon_pref = static_cast<ControllerIconType>(g_alpine_game_config.gamepad_icon_override);
    auto* active_gp = gamepad_get_last_active();
    int menu_offset = scan_code - CTRL_GAMEPAD_MENU_BASE;
    if (menu_offset >= 0 && menu_offset < SDL_GAMEPAD_BUTTON_COUNT)
        return gamepad_get_effective_display_name(icon_pref, active_gp, menu_offset);
    int offset = scan_code - CTRL_GAMEPAD_SCAN_BASE;
    if (offset >= 0 && offset < SDL_GAMEPAD_BUTTON_COUNT + 2)
        return gamepad_get_effective_display_name(icon_pref, active_gp, offset);
    return "<none>";
}

const char* gamepad_get_menu_cancel_button_name()
{
    return gamepad_get_scan_code_name(CTRL_GAMEPAD_SCAN_BASE + static_cast<int>(get_menu_cancel_button()));
}

void gamepad_bind_capture_begin()
{
    g_bind_capture_code = -1;
    g_bind_capture_active = true;
}

void gamepad_bind_capture_end()
{
    g_bind_capture_active = false;
    g_bind_capture_code = -1;
}

bool gamepad_bind_capture_take(int& code)
{
    if (g_bind_capture_code < 0)
        return false;
    code = g_bind_capture_code;
    g_bind_capture_code = -1;
    return true;
}

static bool is_bindable_gamepad_code(int code)
{
    if (code == CTRL_GAMEPAD_LEFT_TRIGGER || code == CTRL_GAMEPAD_RIGHT_TRIGGER)
        return true;
    const int button = code - CTRL_GAMEPAD_SCAN_BASE;
    // START and GUIDE are reserved for the menu and never rebindable.
    return button >= 0 && button < SDL_GAMEPAD_BUTTON_COUNT
        && button != SDL_GAMEPAD_BUTTON_START && button != SDL_GAMEPAD_BUTTON_GUIDE;
}

static void rebuild_pad_tables()
{
    memset(g_button_map, -1, sizeof(g_button_map));
    memset(g_menu_button_map, -1, sizeof(g_menu_button_map));
    memset(g_multiplayer_button_map, -1, sizeof(g_multiplayer_button_map));
    g_trigger_action[0] = g_trigger_action[1] = -1;
    g_menu_trigger_action[0] = g_menu_trigger_action[1] = -1;
    g_multiplayer_trigger_action[0] = g_multiplayer_trigger_action[1] = -1;

    for (int a = 0; a < k_action_count; ++a) {
        const bool menu_only = is_menu_only_action(a);
        const bool multiplayer_only = is_multiplayer_actions(a);
        int* buttons = menu_only ? g_menu_button_map
            : multiplayer_only ? g_multiplayer_button_map : g_button_map;
        int* triggers = menu_only ? g_menu_trigger_action
            : multiplayer_only ? g_multiplayer_trigger_action : g_trigger_action;
        for (const int code : g_action_pad[a]) {
            if (code == CTRL_GAMEPAD_LEFT_TRIGGER)
                triggers[0] = a;
            else if (code == CTRL_GAMEPAD_RIGHT_TRIGGER)
                triggers[1] = a;
            else if (code >= CTRL_GAMEPAD_SCAN_BASE && code - CTRL_GAMEPAD_SCAN_BASE < SDL_GAMEPAD_BUTTON_COUNT)
                buttons[code - CTRL_GAMEPAD_SCAN_BASE] = a;
        }
    }
}

int gamepad_get_action_code(int action_idx, int slot)
{
    if (action_idx < 0 || action_idx >= k_action_count || slot < 0 || slot > 1)
        return -1;
    return g_action_pad[action_idx][slot];
}

int gamepad_bind_action(int action_idx, int slot, int code)
{
    if (action_idx < 0 || action_idx >= k_action_count || slot < 0 || slot > 1)
        return -1;
    if (code >= 0 && !is_bindable_gamepad_code(code))
        return -1;

    // An input serves one action per table. Gameplay, menu-only, and multiplayer-only actions
    // use separate tables, so only actions in the same table compete.
    int displaced = -1;
    if (code >= 0) {
        const bool menu_only = is_menu_only_action(action_idx);
        const bool multiplayer_only = is_multiplayer_actions(action_idx);
        for (int a = 0; a < k_action_count; ++a) {
            if (is_menu_only_action(a) != menu_only
                || is_multiplayer_actions(a) != multiplayer_only)
                continue;
            for (int s = 0; s < 2; ++s) {
                if (g_action_pad[a][s] != code || (a == action_idx && s == slot))
                    continue;
                g_action_pad[a][s] = -1;
                if (a != action_idx)
                    displaced = a;
            }
        }
    }
    g_action_pad[action_idx][slot] = code;
    rebuild_pad_tables();
    return displaced;
}

void gamepad_set_action_code(int action_idx, int slot, int code)
{
    if (action_idx < 0 || action_idx >= k_action_count || slot < 0 || slot > 1)
        return;
    if (code >= 0 && !is_bindable_gamepad_code(code))
        return;
    g_action_pad[action_idx][slot] = code;
    rebuild_pad_tables();
}

// Legacy per-input setters: the input joins the action's first free slot, or replaces its ALT.
static void bind_legacy_input(int code, int action_idx)
{
    if (action_idx < 0 || action_idx >= k_action_count) {
        for (auto& slots : g_action_pad) {
            for (int& slot_code : slots) {
                if (slot_code == code)
                    slot_code = -1;
            }
        }
        rebuild_pad_tables();
        return;
    }
    gamepad_bind_action(action_idx, g_action_pad[action_idx][0] < 0 ? 0 : 1, code);
}

void gamepad_set_button_binding(int button_idx, int action_idx)
{
    if (button_idx < 0 || button_idx >= SDL_GAMEPAD_BUTTON_COUNT) return;
    bind_legacy_input(CTRL_GAMEPAD_SCAN_BASE + button_idx, action_idx);
}

void gamepad_set_trigger_action(int trigger_idx, int action_idx)
{
    if (trigger_idx < 0 || trigger_idx > 1) return;
    bind_legacy_input(trigger_idx == 0 ? CTRL_GAMEPAD_LEFT_TRIGGER : CTRL_GAMEPAD_RIGHT_TRIGGER, action_idx);
}

static void bind_default_code(int code, int action_idx)
{
    if (action_idx < 0 || action_idx >= k_action_count)
        return;
    const int slot = g_action_pad[action_idx][0] < 0 ? 0 : 1;
    g_action_pad[action_idx][slot] = code;
}

static void bind_default(int button, int action_idx)
{
    bind_default_code(CTRL_GAMEPAD_SCAN_BASE + button, action_idx);
}

int gamepad_vehicle_change_view_default_code()
{
    return CTRL_GAMEPAD_SCAN_BASE + SDL_GAMEPAD_BUTTON_DPAD_LEFT;
}

std::array<std::pair<int, int>, 4> gamepad_spectator_default_bindings()
{
    return {{
        {static_cast<int>(get_af_control(rf::AF_ACTION_SPECTATE_CHANGE_VIEW)), CTRL_GAMEPAD_SCAN_BASE + SDL_GAMEPAD_BUTTON_SOUTH},
        {static_cast<int>(get_af_control(rf::AF_ACTION_SPECTATE_ATTACH)), CTRL_GAMEPAD_SCAN_BASE + SDL_GAMEPAD_BUTTON_EAST},
        {static_cast<int>(get_af_control(rf::AF_ACTION_SPECTATE_TOGGLE)), CTRL_GAMEPAD_SCAN_BASE + SDL_GAMEPAD_BUTTON_WEST},
        {static_cast<int>(get_af_control(rf::AF_ACTION_SPECTATE_MENU)), CTRL_GAMEPAD_SCAN_BASE + SDL_GAMEPAD_BUTTON_NORTH},
    }};
}

void gamepad_set_context_defaults(const rf::ControlConfig& controls)
{
    const auto set_default = [&](BindContextId ctx, int action, int code) {
        if (alpine_control_start_index() < 0 || action < 0 || action >= controls.num_bindings
            || action >= bind_context_max_bindings) {
            xlog::warn("[Settings] Could not set default controller binding {}: action unavailable.", action);
            return;
        }
        if (!bind_context_override(ctx, action)) {
            bind_context_set_override(
                ctx, action,
                BindOverride{{bind_inherit, bind_inherit}, bind_inherit,
                             {static_cast<int16_t>(code), bind_inherit}});
        }
    };

    set_default(BindContextId::Vehicles, static_cast<int>(get_af_control(rf::AF_ACTION_SPECTATE_CHANGE_VIEW)),
                gamepad_vehicle_change_view_default_code());
    for (const auto& [action, code] : gamepad_spectator_default_bindings()) {
        set_default(BindContextId::Spectator, action, code);
    }
}

void gamepad_reset_to_defaults(const rf::ControlConfig* new_profile_controls)
{
    for (auto& slots : g_action_pad)
        slots[0] = slots[1] = -1;

    bind_default(SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, rf::CC_ACTION_CROUCH);
    bind_default(SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, rf::CC_ACTION_JUMP);
    bind_default(SDL_GAMEPAD_BUTTON_SOUTH, rf::CC_ACTION_USE);
    bind_default(SDL_GAMEPAD_BUTTON_NORTH, rf::CC_ACTION_RELOAD);
    bind_default(SDL_GAMEPAD_BUTTON_EAST, rf::CC_ACTION_NEXT_WEAPON);
    bind_default(SDL_GAMEPAD_BUTTON_WEST, rf::CC_ACTION_PREV_WEAPON);
    bind_default(SDL_GAMEPAD_BUTTON_DPAD_LEFT, rf::CC_ACTION_HIDE_WEAPON);
    bind_default(SDL_GAMEPAD_BUTTON_DPAD_RIGHT, rf::CC_ACTION_MESSAGES);
    bind_default(SDL_GAMEPAD_BUTTON_DPAD_DOWN, static_cast<int>(get_af_control(rf::AlpineControlConfigAction::AF_ACTION_CENTER_VIEW)));
    bind_default(SDL_GAMEPAD_BUTTON_DPAD_RIGHT, rf::CC_ACTION_MP_STATS);
    bind_default(SDL_GAMEPAD_BUTTON_BACK, static_cast<int>(get_af_control(rf::AlpineControlConfigAction::AF_ACTION_SKIP_CUTSCENE)));

    // Multiplayer mode toggle
    bind_default(SDL_GAMEPAD_BUTTON_WEST, static_cast<int>(get_af_control(rf::AlpineControlConfigAction::AF_ACTION_SPECTATE_TOGGLE)));
    bind_default(SDL_GAMEPAD_BUTTON_BACK, static_cast<int>(get_af_control(rf::AlpineControlConfigAction::AF_ACTION_BIG_MAP)));

    // Trigger defaults (gameplay action)
    bind_default_code(CTRL_GAMEPAD_LEFT_TRIGGER, rf::CC_ACTION_SECONDARY_ATTACK);
    bind_default_code(CTRL_GAMEPAD_RIGHT_TRIGGER, rf::CC_ACTION_PRIMARY_ATTACK);
    rebuild_pad_tables();

    if (new_profile_controls) {
        gamepad_set_context_defaults(*new_profile_controls);
    }
}

void gamepad_apply_patch()
{
    gamepad_reset_to_defaults();

    control_is_control_down_hook.install();
    control_config_check_pressed_hook.install();
    physics_simulate_entity_hook.install();
    player_fpgun_process_hook.install();
    vmesh_process_hook.install();
    joy_sens_cmd.register_cmd();
    joy_move_deadzone_cmd.register_cmd();
    joy_camera_deadzone_cmd.register_cmd();
    joy_scope_sens_cmd.register_cmd();
    joy_scanner_sens_cmd.register_cmd();
    joy_camera_invert_x_cmd.register_cmd();
    joy_camera_invert_y_cmd.register_cmd();
    gyro_scope_sens_cmd.register_cmd();
    gyro_scanner_sens_cmd.register_cmd();
    touchpad_sens_cmd.register_cmd();
    touchpad_scope_sens_cmd.register_cmd();
    touchpad_scanner_sens_cmd.register_cmd();
    touchpad_smoothing_cmd.register_cmd();
    touchpad_filter_cmd.register_cmd();
    touchpad_single_camera_cmd.register_cmd();
    touchpad_invert_y_cmd.register_cmd();
    swap_touchpads_cmd.register_cmd();
    joy_flickstick_cmd.register_cmd();
    joy_flickstick_sweep_cmd.register_cmd();
    joy_flickstick_invert_cmd.register_cmd();
    joy_flickstick_smoothing_cmd.register_cmd();
    joy_flickstick_deadzone_cmd.register_cmd();
    joy_flickstick_release_deadzone_cmd.register_cmd();
    joy_flickstick_allow_scoped_cmd.register_cmd();
    joy_rumble_cmd.register_cmd();
    joy_rumble_triggers_cmd.register_cmd();
    joy_rumble_weapon_cmd.register_cmd();
    joy_rumble_environmental_cmd.register_cmd();
    joy_rumble_when_primary_cmd.register_cmd();
    joy_rumble_vibration_filter_cmd.register_cmd();
    joy_led_cmd.register_cmd();
    gyro_sens_cmd.register_cmd();
    touchpad_menu_cursor_sens_cmd.register_cmd();
    joy_menu_cursor_sens_cmd.register_cmd();
    gyro_menu_cursor_sens_cmd.register_cmd();
    gyro_camera_cmd.register_cmd();
    gyro_vehicle_camera_cmd.register_cmd();
    input_prompts_cmd.register_cmd();
    gamepad_prompts_cmd.register_cmd();
    swap_sticks_cmd.register_cmd();
    joy_reset_cmd.register_cmd();
    gyro_apply_patch();
}

static void gamepad_msg_handler(UINT msg, WPARAM w_param, LPARAM)
{
    if (msg != WM_ACTIVATEAPP || w_param)
        return;
    // Focus lost: release all gamepad input so nothing stays held while unfocused.
    release_all_gamepad_inputs();
}

void gamepad_sdl_init()
{
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    SDL_SetHint(SDL_HINT_JOYSTICK_HIDAPI_PS3, "1");
    SDL_SetHint(SDL_HINT_JOYSTICK_HIDAPI_PS3_SIXAXIS_DRIVER, "1");

    if (!SDL_InitSubSystem(SDL_INIT_GAMEPAD)) {
        xlog::error("Failed to initialize SDL gamepad subsystem: {}", SDL_GetError());
        return;
    }

    // Load SDL_GameControllerDB
    // note: this might not work right now...
    for (const auto& dir : {get_module_dir(g_hmodule), get_module_dir(nullptr)}) {
        std::string path = dir + "gamecontrollerdb.txt";
        if (GetFileAttributesA(path.c_str()) == INVALID_FILE_ATTRIBUTES)
            continue;
        int n = SDL_AddGamepadMappingsFromFile(path.c_str());
        if (n < 0)
            xlog::warn("SDL_GameControllerDB: failed to load {}: {}", path, SDL_GetError());
        else
            xlog::info("SDL_GameControllerDB: loaded {} mappings from {}", n, path);
        break;
    }

    if (SDL_HasGamepad()) {
        int count = 0;
        SDL_JoystickID* ids = SDL_GetGamepads(&count);
        if (ids) {
            for (int i = 0; i < count; ++i) {
                xlog::info("Gamepad found: {}", SDL_GetGamepadNameForID(ids[i]));
                try_open_gamepad(ids[i]);
            }
            SDL_free(ids);
        }
    }
    // Flush ADDED events from subsystem init during gamepad connection
    SDL_FlushEvents(SDL_EVENT_GAMEPAD_ADDED, SDL_EVENT_GAMEPAD_ADDED);

    rf::os_add_msg_handler(gamepad_msg_handler);
    xlog::info("Gamepad support initialized");
}
