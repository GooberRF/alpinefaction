#include <algorithm>
#include <cmath>
#include <cstring>
#include <numbers>
#include <optional>
#include <set>
#include <tuple>
#include <vector>
#include <SDL3/SDL.h>
#include <patch_common/FunHook.h>
#include <patch_common/CodeInjection.h>
#include <common/utils/math-utils.h>
#include <xlog/xlog.h>
#include "gamepad.h"
#include "bind_context.h"
#include "control_input_filter.h"
#include "glyph.h"
#include "gyro.h"
#include "input.h"
#include "mouse.h"
#include "rumble.h"
#include "../hud/multi_scoreboard.h"
#include "../hud/multi_spectate.h"
#include "../main/main.h"
#include "../misc/alpine_settings.h"
#include "../misc/misc.h"
#include "../misc/settings_registry.h"
#include "../multi/multi.h"
#include "../multi/vehicles/vehicle.h"
#include "../multi/vehicles/vehicle_physics.h"
#include "../multi/vehicles/vehicle_view.h"
#include "../os/console.h"
#include "../rf/entity.h"
#include "../rf/gameseq.h"
#include "../rf/input.h"
#include "../rf/multi.h"
#include "../rf/os/frametime.h"
#include "../rf/os/os.h"
#include "../rf/player/camera.h"
#include "../rf/player/control_config.h"
#include "../rf/player/player.h"
#include "../rf/player/player_fpgun.h"
#include "../rf/ui.h"
#include "../rf/vmesh.h"
#include "../rf/weapon.h"
#include "../ui/menu_shell.h"
#include "../ui/settings_menu.h"
#include "../ui/settings_skin.h"

static SDL_Gamepad* g_gamepads[k_max_gamepads] = {};
static bool g_motion_sensors_supported = false;
static bool g_rumble_supported         = false;
static bool g_trigger_rumble_supported = false;
static bool g_led_supported            = false;
static bool g_motion_sensors_enabled   = false;
static int g_led_rgb = -1; // last color written as 0xRRGGBB, -1 when the LED is not driven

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
static int g_trigger_action[2]; // [0] = LT, [1] = RT

// Menu-only actions (spectate, vote, menus) may share buttons with gameplay actions.
static int g_menu_button_map[SDL_GAMEPAD_BUTTON_COUNT];
static int g_menu_trigger_action[2];

// Multiplayer-only actions take priority over gameplay bindings while in multiplayer.
static int g_multiplayer_button_map[SDL_GAMEPAD_BUTTON_COUNT];
static int g_multiplayer_trigger_action[2];
static std::array<int, SDL_GAMEPAD_BUTTON_COUNT> g_button_action_on_press = [] {
    std::array<int, SDL_GAMEPAD_BUTTON_COUNT> actions{};
    actions.fill(-1);
    return actions;
}();
static int g_trigger_action_on_press[2] = {-1, -1};
static std::array<int, SDL_GAMEPAD_BUTTON_COUNT> g_menu_button_action_on_press = g_button_action_on_press;
static int g_menu_trigger_action_on_press[2] = {-1, -1};

static bool g_bind_capture_active = false;
static int g_bind_capture_code = -1;

static_assert(CTRL_GAMEPAD_LEFT_TRIGGER == CTRL_GAMEPAD_SCAN_BASE + SDL_GAMEPAD_BUTTON_COUNT);

static bool g_lt_was_down = false;
static bool g_rt_was_down = false;

static constexpr int k_action_count = 128;
static bool g_action_prev[k_action_count] = {};
static bool g_action_curr[k_action_count] = {};

// Two controller codes per action, -1 for none. The button and trigger tables are rebuilt from it.
static int g_action_pad[k_action_count][2];

static float g_message_log_close_cooldown = 0.0f;
static float g_menu_cursor_accum_x = 0.0f;
static float g_menu_cursor_accum_y = 0.0f;
static bool g_gyro_menu_cursor_active = false;
static UiContext g_gyro_cursor_toasts;

namespace
{
struct MenuNavState
{
    int   deferred_btn_down  = -1;
    int   deferred_btn_up    = -1;
    int   repeat_btn         = -1;
    float repeat_timer       = 0.0f; // seconds
    float scroll_timer       = 0.0f; // seconds
    bool  lclick_held        = false; // WM_LBUTTONUP still owed
    bool  scoreboard_click_held = false;
    bool  scoreboard_trigger_held = false;
    bool  last_nav_was_dpad  = true;
    SDL_JoystickID deferred_btn_down_device = 0;
    SDL_JoystickID deferred_btn_up_device = 0;
    int   camera_click_btn = -1;
    SDL_JoystickID camera_click_device = 0;
};

// 1€ filter, adapted from https://github.com/casiez/OneEuroFilter (cpp/OneEuroFilter.cpp)
// Copyright 2019 Inria, BSD 3-Clause License, see resources/licensing-info.txt
struct LowPassFilter
{
    bool  initialized = false;
    float last_raw = 0.0f;
    float last_filtered = 0.0f;

    float filter(float value, float alpha)
    {
        last_filtered = initialized ? alpha * value + (1.0f - alpha) * last_filtered : value;
        last_raw = value;
        initialized = true;
        return last_filtered;
    }
};

struct OneEuroFilter
{
    static constexpr float default_mincutoff = 1.5f;
    static constexpr float default_beta = 15.0f;
    float mincutoff = default_mincutoff;
    float beta      = default_beta;
    float dcutoff   = 1.0f;

    void reset()
    {
        x = {};
        dx = {};
    }

    float filter(float value, float freq)
    {
        // Upstream now measures speed from the filtered value; the smoothing range is tuned for the raw one.
        float dvalue = x.initialized ? (value - x.last_raw) * freq : 0.0f;
        float edvalue = dx.filter(dvalue, alpha(dcutoff, freq));
        float cutoff = mincutoff + beta * std::abs(edvalue);
        return x.filter(value, alpha(cutoff, freq));
    }

private:
    LowPassFilter x;
    LowPassFilter dx;

    static float alpha(float cutoff, float freq)
    {
        float te = 1.0f / freq;
        float tau = 1.0f / (2.0f * std::numbers::pi_v<float> * cutoff);
        return 1.0f / (1.0f + tau / te);
    }
};

struct TouchpadState
{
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
} // namespace

static MenuNavState g_menu_nav;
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

static float g_move_lx = 0.0f, g_move_ly = 0.0f;
static float g_move_mag = 0.0f;
// The stock control read (0x00430720) is skipped in some states and would leave the last stick
// value in ci.move, so what the stick wrote is cleared once it stops driving.
static bool g_stick_wrote_move = false;

static bool  g_flickstick_was_in_flick_zone = false;
static float g_flickstick_flick_progress    = 0.0f; // seconds
static float g_flickstick_flick_size        = 0.0f; // radians
static float g_flickstick_prev_stick_angle  = 0.0f;
static constexpr int k_turn_smooth_buf_size = 5;
static float g_flickstick_turn_smooth_buf[k_turn_smooth_buf_size] = {};
static int   g_flickstick_turn_smooth_idx   = 0;

static rf::VMesh* g_local_player_body_vmesh = nullptr;
// player_fpgun_process animates more than weapon_mesh_handle, so the hook marks its whole call.
static bool g_scaling_fpgun_vmesh = false;

static SDL_JoystickID g_sensor_gamepad_id = 0;
static Uint64 g_sensor_last_gyro_ts  = 0;
static Uint64 g_sensor_last_accel_ts = 0;
static float  g_sensor_accel[3]      = {};
static float  g_sensor_gyro[3]       = {};

bool gamepad_any_open()
{
    for (auto* gp : g_gamepads) {
        if (gp)
            return true;
    }
    return false;
}

SDL_Gamepad* gamepad_get_primary()
{
    for (auto* gp : g_gamepads) {
        if (gp)
            return gp;
    }
    return nullptr;
}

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
    for (auto* gp : g_gamepads) {
        if (gp && SDL_GetGamepadID(gp) == id)
            return true;
    }
    return false;
}

static bool add_to_gamepad_list(SDL_Gamepad* gp)
{
    for (auto*& slot : g_gamepads) {
        if (!slot) {
            slot = gp;
            return true;
        }
    }
    xlog::warn("[Gamepad] Gamepad list full, closing {}", SDL_GetGamepadName(gp));
    SDL_CloseGamepad(gp);
    return false;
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

static bool gamepad_has_motion_sensors(SDL_Gamepad* gp)
{
    return SDL_GamepadHasSensor(gp, SDL_SENSOR_GYRO) && SDL_GamepadHasSensor(gp, SDL_SENSOR_ACCEL);
}

static void reset_sensor_integration()
{
    g_sensor_gamepad_id    = 0;
    g_sensor_last_gyro_ts  = 0;
    g_sensor_last_accel_ts = 0;
    memset(g_sensor_accel, 0, sizeof(g_sensor_accel));
    memset(g_sensor_gyro,  0, sizeof(g_sensor_gyro));
    gyro_clear_output();
}

static void set_gamepad_sensors_enabled(SDL_Gamepad* gp, bool enabled)
{
    if (!gamepad_has_motion_sensors(gp))
        return;
    if (!SDL_SetGamepadSensorEnabled(gp, SDL_SENSOR_GYRO, enabled)
        || !SDL_SetGamepadSensorEnabled(gp, SDL_SENSOR_ACCEL, enabled)) {
        xlog::warn("[Gamepad] Failed to {} motion sensors: {}", enabled ? "enable" : "disable", SDL_GetError());
    }
}

// Sensors report at hundreds of Hz, so they only run while a gyro feature reads them.
static void update_gamepad_sensors()
{
    const bool wanted = g_motion_sensors_supported
        && (g_alpine_game_config.gamepad_gyro_enabled
            || (g_gyro_menu_cursor_active && g_alpine_game_config.gamepad_gyro_menu_cursor_sensitivity > 0.0f));
    if (wanted == g_motion_sensors_enabled)
        return;
    g_motion_sensors_enabled = wanted;
    for (auto* gp : g_gamepads) {
        if (gp)
            set_gamepad_sensors_enabled(gp, wanted);
    }
    reset_sensor_integration();
}

static bool gamepad_has_capability(SDL_Gamepad* gp, const char* prop_name)
{
    return SDL_GetBooleanProperty(SDL_GetGamepadProperties(gp), prop_name, false);
}

static void try_open_gamepad(SDL_JoystickID id)
{
    SDL_Gamepad* gp = SDL_OpenGamepad(id);
    if (!gp) {
        xlog::warn("[Gamepad] Failed to open gamepad: {}", SDL_GetError());
        return;
    }
    if (!add_to_gamepad_list(gp))
        return;

    const bool rumble = gamepad_has_capability(gp, SDL_PROP_GAMEPAD_CAP_RUMBLE_BOOLEAN);
    const bool trigger_rumble = gamepad_has_capability(gp, SDL_PROP_GAMEPAD_CAP_TRIGGER_RUMBLE_BOOLEAN);
    const bool led = gamepad_has_capability(gp, SDL_PROP_GAMEPAD_CAP_RGB_LED_BOOLEAN);
    const bool motion_sensors = gamepad_has_motion_sensors(gp);
    xlog::info("[Gamepad] Connected {} (rumble: {}, trigger rumble: {}, LED: {}, motion sensors: {})",
               SDL_GetGamepadName(gp), rumble, trigger_rumble, led, motion_sensors);
    g_rumble_supported = g_rumble_supported || rumble;
    g_trigger_rumble_supported = g_trigger_rumble_supported || trigger_rumble;
    g_led_supported = g_led_supported || led;
    g_led_rgb = -1;

    if (motion_sensors) {
        if (!g_motion_sensors_supported) {
            g_motion_sensors_supported = true;
            gyro_reset_full();
        }
        set_gamepad_sensors_enabled(gp, g_motion_sensors_enabled);
    }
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
        const auto filter = static_cast<RumbleVibrationFilter>(g_alpine_game_config.gamepad_rumble_vibration_filter);
        if (filter == RumbleVibrationFilter::On
            || (filter == RumbleVibrationFilter::Auto && g_motion_sensors_supported
                && g_alpine_game_config.gamepad_gyro_enabled))
            low_freq = static_cast<uint16_t>(low_freq * 0.02f);
    }
    for (auto* gp : g_gamepads) {
        if (gp)
            SDL_RumbleGamepad(gp, low_freq, high_freq, duration_ms);
    }
}

void gamepad_play_rumble(const RumbleEffect& effect, bool is_alt_fire)
{
    if (!gamepad_any_open())
        return;
    if (g_alpine_game_config.gamepad_rumble_when_primary && input_active_device() != InputDevice::Gamepad)
        return;

    if (!effect.trigger_motor || g_alpine_game_config.gamepad_trigger_rumble_intensity <= 0.0f) {
        gamepad_rumble(effect.lo_motor, effect.hi_motor, effect.duration_ms);
        return;
    }

    constexpr int primary_idx   = static_cast<int>(rf::CC_ACTION_PRIMARY_ATTACK);
    constexpr int secondary_idx = static_cast<int>(rf::CC_ACTION_SECONDARY_ATTACK);

    bool primary_on_lt   = g_trigger_action[0] == primary_idx;
    bool primary_on_rt   = g_trigger_action[1] == primary_idx;
    bool secondary_on_lt = g_trigger_action[0] == secondary_idx;
    bool secondary_on_rt = g_trigger_action[1] == secondary_idx;

    bool primary_active   = primary_idx < k_action_count
        && (g_action_curr[primary_idx] || g_action_prev[primary_idx]);
    bool secondary_active;
    if (is_alt_fire && (secondary_on_lt || secondary_on_rt)) {
        // The weapon saw the alt fire; the button may already be released.
        secondary_active = true;
    }
    else {
        secondary_active = secondary_idx < k_action_count
            && (g_action_curr[secondary_idx] || g_action_prev[secondary_idx]);
    }

    bool use_lt = (primary_active && primary_on_lt) || (secondary_active && secondary_on_lt);
    bool use_rt = (primary_active && primary_on_rt) || (secondary_active && secondary_on_rt);

    if (!use_lt && !use_rt) {
        gamepad_rumble(effect.lo_motor, effect.hi_motor, effect.duration_ms);
        return;
    }

    const auto trigger_motor =
        static_cast<uint16_t>(effect.trigger_motor * g_alpine_game_config.gamepad_trigger_rumble_intensity);
    uint16_t lt_motor = use_lt ? trigger_motor : 0;
    uint16_t rt_motor = use_rt ? trigger_motor : 0;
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

bool gamepad_is_menu_only_action(int action_idx)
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

bool gamepad_is_multiplayer_action(int action_idx)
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

static bool is_gamepad_scoreboard_cursor_active()
{
    const rf::GameState state = rf::gameseq_get_state();
    return (state == rf::GS_GAMEPLAY || state == rf::GS_MULTI_LIMBO)
        && multi_scoreboard_cursor_active();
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

// Per-axis (cross-shaped) deadzone, rescaled to [-1, 1].
static float get_axis(SDL_GamepadAxis axis, float deadzone)
{
    float best = 0.0f;
    for (auto* gp : g_gamepads) {
        if (!gp) continue;
        float v = gamepad_get_axis(gp, axis);
        if (v > deadzone)
            v = (v - deadzone) / (1.0f - deadzone);
        else if (v < -deadzone)
            v = (v + deadzone) / (1.0f - deadzone);
        else
            v = 0.0f;
        if (std::abs(v) > std::abs(best))
            best = v;
    }
    return best;
}

// Radial deadzone, which keeps the stick direction.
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

static void get_stick_axes(bool is_camera_stick, SDL_GamepadAxis& out_x, SDL_GamepadAxis& out_y, float& out_deadzone)
{
    bool swap = g_alpine_game_config.gamepad_swap_sticks;
    bool use_right = is_camera_stick != swap;
    out_x = use_right ? SDL_GAMEPAD_AXIS_RIGHTX : SDL_GAMEPAD_AXIS_LEFTX;
    out_y = use_right ? SDL_GAMEPAD_AXIS_RIGHTY : SDL_GAMEPAD_AXIS_LEFTY;
    out_deadzone = use_right ? g_alpine_game_config.gamepad_look_deadzone : g_alpine_game_config.gamepad_move_deadzone;
}

static float angle_diff(float target, float current)
{
    return wrap_pi(target - current);
}

static bool action_is_down(rf::ControlConfigAction action)
{
    return gamepad_action_is_down(static_cast<int>(action));
}

bool gamepad_action_is_down(int action_idx)
{
    return action_idx >= 0 && action_idx < k_action_count && g_action_curr[action_idx];
}

bool gamepad_action_just_pressed(int action_idx)
{
    return gamepad_action_is_down(action_idx) && !g_action_prev[action_idx];
}

static void menu_nav_inject_key(int key)
{
    if (rf::console::console_is_visible()) return;
    rf::key_process_event(key, 1, 0);
    rf::key_process_event(key, 0, 0);
}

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

static void menu_nav_press_click()
{
    if (rf::ui::options_controls_waiting_for_key) return;
    POINT pt;
    GetCursorPos(&pt);
    ScreenToClient(rf::main_wnd, &pt);
    SendMessage(rf::main_wnd, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(pt.x, pt.y));
    g_menu_nav.lclick_held = true;
}

static void menu_nav_handle_confirm()
{
    if (rf::ui::options_controls_waiting_for_key) return;

    if (g_menu_nav.last_nav_was_dpad) {
        menu_nav_inject_key(rf::KEY_ENTER);
    }
    else {
        menu_nav_press_click();
    }
}

static void menu_nav_handle_cancel()
{
    rf::GameState current_state = rf::gameseq_get_state();
    if (is_gamepad_cancellable_menu_state(current_state)) {
        if (current_state == rf::GS_MESSAGE_LOG) {
            rf::gameseq_set_state(rf::GS_GAMEPLAY, false);
            g_message_log_close_cooldown = 0.2f;
        }
        else if (current_state != rf::GS_MULTI_LIMBO && current_state != rf::GS_LEVEL_TRANSITION) {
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
    g_menu_nav.scoreboard_click_held = false;
    g_menu_nav.scoreboard_trigger_held = false;
    if (!g_menu_nav.lclick_held) return;
    POINT pt;
    GetCursorPos(&pt);
    ScreenToClient(rf::main_wnd, &pt);
    SendMessage(rf::main_wnd, WM_LBUTTONUP, 0, MAKELPARAM(pt.x, pt.y));
    g_menu_nav.lclick_held = false;
}

static void menu_nav_after_events()
{
    if (g_menu_nav.scoreboard_click_held && !is_gamepad_scoreboard_cursor_active())
        menu_nav_release_click();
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

static void gamepad_capture_bind_input(int16_t code)
{
    g_bind_capture_code = code;
    g_bind_capture_active = false;
}

static bool menu_nav_on_trigger_down(int trigger_idx, SDL_JoystickID which)
{
    if (trigger_idx != 1)
        return false;

    if (is_gamepad_scoreboard_cursor_active()) {
        if (!g_menu_nav.scoreboard_click_held)
            menu_nav_press_click();
        g_menu_nav.scoreboard_click_held = g_menu_nav.lclick_held;
        g_menu_nav.scoreboard_trigger_held = g_menu_nav.lclick_held;
    }
    else if (is_gamepad_menu_navigation_state()) {
        menu_nav_handle_confirm();
    }
    else {
        return false;
    }
    // The click it sends counts as mouse activity.
    input_record_activity(InputDevice::Gamepad, which);
    return true;
}

static void menu_nav_on_trigger_up(int trigger_idx)
{
    if (trigger_idx != 1)
        return;
    if (g_menu_nav.scoreboard_trigger_held) {
        g_menu_nav.scoreboard_trigger_held = false;
        if (g_menu_nav.camera_click_btn < 0)
            menu_nav_release_click();
    }
    else if (!g_menu_nav.scoreboard_click_held) {
        menu_nav_release_click();
    }
}

static void handle_trigger_down(int trigger_idx, SDL_JoystickID which)
{
    if (trigger_idx == 0)
        g_lt_was_down = true;
    else
        g_rt_was_down = true;

    input_record_activity(InputDevice::Gamepad, which);
    if (g_message_log_close_cooldown > 0.0f) return;

    int16_t gp_sc = (trigger_idx == 0) ? static_cast<int16_t>(CTRL_GAMEPAD_LEFT_TRIGGER)
                                        : static_cast<int16_t>(CTRL_GAMEPAD_RIGHT_TRIGGER);
    if (g_bind_capture_active) {
        gamepad_capture_bind_input(gp_sc);
        return;
    }

    if (menu_nav_on_trigger_down(trigger_idx, which))
        return;

    int action = rf::is_multi && g_multiplayer_trigger_action[trigger_idx] >= 0
        ? g_multiplayer_trigger_action[trigger_idx]
        : g_trigger_action[trigger_idx];
    g_trigger_action_on_press[trigger_idx] = action;
    inject_action_key(action, true);
    if (action >= 0 && action < k_action_count)
        g_action_curr[action] = true;
    int menu_action = g_menu_trigger_action[trigger_idx];
    g_menu_trigger_action_on_press[trigger_idx] = menu_action;
    if (menu_action >= 0 && menu_action < k_action_count)
        g_action_curr[menu_action] = true;
}

static void handle_trigger_up(int trigger_idx)
{
    if (trigger_idx == 0)
        g_lt_was_down = false;
    else
        g_rt_was_down = false;

    menu_nav_on_trigger_up(trigger_idx);

    int action = g_trigger_action_on_press[trigger_idx];
    force_release_action_key(action);
    if (action >= 0 && action < k_action_count)
        g_action_curr[action] = false;
    g_trigger_action_on_press[trigger_idx] = -1;
    int menu_action = g_menu_trigger_action_on_press[trigger_idx];
    if (menu_action >= 0 && menu_action < k_action_count)
        g_action_curr[menu_action] = false;
    g_menu_trigger_action_on_press[trigger_idx] = -1;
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

static void menu_nav_toggle_gyro_cursor()
{
    if (g_motion_sensors_supported && g_alpine_game_config.gamepad_gyro_menu_cursor_sensitivity > 0.0f) {
        g_gyro_menu_cursor_active = !g_gyro_menu_cursor_active;
        const std::string text = g_gyro_menu_cursor_active ? "GYRO CURSOR ON" : "GYRO CURSOR OFF";
        if (rf::gameseq_get_state() == rf::GS_OPTIONS_MENU && !legacy_menus_enabled())
            settings_menu_push_toast(text.c_str());
        else
            g_gyro_cursor_toasts.push_toast(text);
    }
}

static bool menu_nav_on_button_down(int btn, SDL_JoystickID which)
{
    if (is_gamepad_scoreboard_cursor_active()) {
        const SDL_GamepadButton gyro_cursor_btn = g_alpine_game_config.gamepad_swap_sticks
            ? SDL_GAMEPAD_BUTTON_LEFT_STICK : SDL_GAMEPAD_BUTTON_RIGHT_STICK;
        if (btn == gyro_cursor_btn) {
            menu_nav_toggle_gyro_cursor();
            return true;
        }
        if (is_cam_pad_button(btn, which)) {
            if (g_menu_nav.camera_click_btn < 0) {
                if (!g_menu_nav.scoreboard_click_held)
                    menu_nav_press_click();
                if (g_menu_nav.lclick_held) {
                    g_menu_nav.scoreboard_click_held = true;
                    g_menu_nav.camera_click_btn = btn;
                    g_menu_nav.camera_click_device = which;
                }
            }
            input_record_activity(InputDevice::Gamepad, which);
            return true;
        }
        return false;
    }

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
        menu_nav_toggle_gyro_cursor();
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
    if (!g_menu_nav.scoreboard_click_held
        && (btn == static_cast<int>(get_menu_confirm_button())
            || (btn == g_menu_nav.camera_click_btn && which == g_menu_nav.camera_click_device)))
        menu_nav_release_click();
}

static void menu_nav_queue_button_up(int btn, SDL_JoystickID which)
{
    // The release may come after the menu has closed. One that shares a poll with its press waits for it.
    if (g_menu_nav.scoreboard_click_held && btn == g_menu_nav.camera_click_btn
        && which == g_menu_nav.camera_click_device) {
        g_menu_nav.camera_click_btn = -1;
        g_menu_nav.camera_click_device = 0;
        if (!g_menu_nav.scoreboard_trigger_held)
            menu_nav_release_click();
    }
    else if (btn == g_menu_nav.deferred_btn_down) {
        g_menu_nav.deferred_btn_up = btn;
        g_menu_nav.deferred_btn_up_device = which;
    }
    else {
        menu_nav_on_button_up(btn, which);
    }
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

// The physics hook leaves ai.ci.move alone in vehicles and freelook, so the stick drives keys there.
static bool movement_uses_digital_fallback()
{
    return (rf::local_player_entity && rf::entity_in_vehicle(rf::local_player_entity))
        || is_freelook_camera();
}

static void set_movement_key(rf::ControlConfigAction action, bool down)
{
    int idx = static_cast<int>(action);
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

    if (is_gamepad_scoreboard_cursor_active()) {
        release_movement_keys();
        return;
    }

    if (!rf::gameseq_in_gameplay() || is_gamepad_menu_state()) {
        if (!is_freelook_camera()) {
            release_movement_keys();
            return;
        }
    }

    if (rf::local_player && rf::local_player->view_from_handle != -1) {
        release_movement_keys();
        return;
    }

    SDL_GamepadAxis mov_x, mov_y;
    float mov_dz;
    get_stick_axes(false, mov_x, mov_y, mov_dz);

    // Slightly enlarged so a resting stick does not move the player.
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
        force_release_action_key(g_button_action_on_press[b]);
        g_button_action_on_press[b] = -1;
    }
    force_release_action_key(g_trigger_action_on_press[0]);
    force_release_action_key(g_trigger_action_on_press[1]);
    g_trigger_action_on_press[0] = g_trigger_action_on_press[1] = -1;
    g_menu_button_action_on_press.fill(-1);
    g_menu_trigger_action_on_press[0] = g_menu_trigger_action_on_press[1] = -1;
    g_lt_was_down = g_rt_was_down = false;
    menu_nav_release_click();
    g_touchpad = {};
    reset_sensor_integration();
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
    reset_gamepad_input_state();
}

static void reset_gamepad_capability_flags()
{
    g_motion_sensors_supported = false;
    g_motion_sensors_enabled   = false;
    g_rumble_supported         = false;
    g_trigger_rumble_supported = false;
    g_led_supported            = false;
}

static void disconnect_all_gamepads()
{
    for (auto*& slot : g_gamepads) {
        if (slot) {
            SDL_CloseGamepad(slot);
            slot = nullptr;
        }
    }
    reset_gamepad_capability_flags();
    release_all_gamepad_inputs();
}

static void open_connected_gamepads()
{
    int count = 0;
    SDL_JoystickID* ids = SDL_GetGamepads(&count);
    if (!ids)
        return;
    for (int i = 0; i < count; ++i) {
        if (!is_open_gamepad_id(ids[i]))
            try_open_gamepad(ids[i]);
    }
    SDL_free(ids);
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

    xlog::info("[Gamepad] Disconnected");
    remove_from_gamepad_list(ev.which);
    release_all_gamepad_inputs();
    g_led_rgb = -1;

    const bool motion_sensors_enabled = g_motion_sensors_enabled;
    reset_gamepad_capability_flags();
    g_motion_sensors_enabled = motion_sensors_enabled;
    for (auto* gp : g_gamepads) {
        if (!gp)
            continue;
        g_rumble_supported = g_rumble_supported || gamepad_has_capability(gp, SDL_PROP_GAMEPAD_CAP_RUMBLE_BOOLEAN);
        g_trigger_rumble_supported = g_trigger_rumble_supported
            || gamepad_has_capability(gp, SDL_PROP_GAMEPAD_CAP_TRIGGER_RUMBLE_BOOLEAN);
        g_led_supported = g_led_supported || gamepad_has_capability(gp, SDL_PROP_GAMEPAD_CAP_RGB_LED_BOOLEAN);
        g_motion_sensors_supported = g_motion_sensors_supported || gamepad_has_motion_sensors(gp);
    }
    open_connected_gamepads(); // one that found the list full can take the free slot
    if (!gamepad_any_open())
        return;
    xlog::info("[Gamepad] Remaining gamepad: {}", SDL_GetGamepadName(gamepad_get_primary()));
}

static void handle_gamepad_button_down(const SDL_GamepadButtonEvent& ev)
{
    if (g_message_log_close_cooldown > 0.0f) return;
    if (!is_gamepad_input_active() || !is_open_gamepad_id(ev.which)) return;

    input_record_activity(InputDevice::Gamepad, ev.which);

    if (g_bind_capture_active) {
        if (ev.button == SDL_GAMEPAD_BUTTON_START || ev.button == SDL_GAMEPAD_BUTTON_GUIDE) {
            menu_nav_inject_key(rf::KEY_ESC);
        }
        else {
            gamepad_capture_bind_input(static_cast<int16_t>(CTRL_GAMEPAD_SCAN_BASE + ev.button));
        }
        return;
    }

    if (ev.button == SDL_GAMEPAD_BUTTON_START) {
        // Unlike the cancel button, Start acts as Esc in every state.
        menu_nav_inject_key(rf::KEY_ESC);
    }

    const bool scoreboard_cursor_active = is_gamepad_scoreboard_cursor_active();
    if (scoreboard_cursor_active && menu_nav_on_button_down(ev.button, ev.which))
        return;

    bool in_menu_nav_state = !scoreboard_cursor_active && is_gamepad_menu_navigation_state();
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
        g_menu_button_action_on_press[ev.button] = menu_mapped;
        if (menu_mapped >= 0)
            g_action_curr[menu_mapped] = true;
    }
}

static void handle_gamepad_button_up(const SDL_GamepadButtonEvent& ev)
{
    if (!is_gamepad_input_active() || !is_open_gamepad_id(ev.which)) return;

    menu_nav_queue_button_up(ev.button, ev.which);

    if (ev.button < SDL_GAMEPAD_BUTTON_COUNT) {
        int mapped = g_button_action_on_press[ev.button];
        if (mapped >= 0) {
            force_release_action_key(mapped);
            g_action_curr[mapped] = false;
        }
        g_button_action_on_press[ev.button] = -1;
        int menu_mapped = g_menu_button_action_on_press[ev.button];
        if (menu_mapped >= 0)
            g_action_curr[menu_mapped] = false;
        g_menu_button_action_on_press[ev.button] = -1;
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
    if (!g_bind_capture_active) return false;
    g_touchpad.active = false;
    g_touchpad_left.active = false;
    reset_touchpad_camera_delta();
    g_touchpad_menu_scroll_steps = 0.0f;
    return true;
}

// Vertical swipe on the scroll pad scrolls menus (dual-touchpad devices only).
static void handle_touchpad_left_scroll(const SDL_GamepadTouchpadEvent& ev)
{
    if (g_message_log_close_cooldown > 0.0f || !is_gamepad_menu_navigation_state()) {
        // Keep up with the finger, so a menu that opens under it does not jump.
        g_touchpad_left.last_y = ev.y;
        g_touchpad_scroll_filter.reset();
        g_touchpad_scroll_last_y = g_touchpad_scroll_filter.filter(ev.y, 125.0f);
        return;
    }
    if (!legacy_menus_enabled()) {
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
    }
    else if (g_touchpad_left_scroll_accum <= -k_touchpad_scroll_step) {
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
    const bool in_menu = is_gamepad_menu_navigation_state() || is_gamepad_scoreboard_cursor_active();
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

static bool is_capsense_touched(SDL_GamepadCapSenseType type)
{
    for (auto* gp : g_gamepads) {
        if (gp && SDL_GetGamepadCapSense(gp, type))
            return true;
    }
    return false;
}

bool gamepad_is_grip_held()
{
    const bool left = is_capsense_touched(SDL_GAMEPAD_CAPSENSE_LEFT_GRIP);
    const bool right = is_capsense_touched(SDL_GAMEPAD_CAPSENSE_RIGHT_GRIP);
    switch (static_cast<GyroGripSensors>(g_alpine_game_config.gamepad_gyro_gripsense)) {
    case GyroGripSensors::Both: return left && right;
    case GyroGripSensors::Left: return left;
    case GyroGripSensors::Right: return right;
    default: return left || right;
    }
}

static bool is_camera_touchpad_touched()
{
    for (auto* gp : g_gamepads) {
        const int touchpads = gp ? SDL_GetNumGamepadTouchpads(gp) : 0;
        bool down = false;
        if (touchpads > 0
            && SDL_GetGamepadTouchpadFinger(gp, touchpads >= 2 ? dual_cam_pad_idx() : 0, 0, &down, nullptr, nullptr, nullptr)
            && down) {
            return true;
        }
    }
    return false;
}

bool gamepad_is_gyro_touch_active()
{
    if (is_camera_touchpad_touched()
        || is_capsense_touched(g_alpine_game_config.gamepad_swap_sticks ? SDL_GAMEPAD_CAPSENSE_LEFT_STICK
                                                                        : SDL_GAMEPAD_CAPSENSE_RIGHT_STICK)) {
        return true;
    }
    // The grips are always held in normal use, so they only count here when picked explicitly.
    return static_cast<GyroGripSensors>(g_alpine_game_config.gamepad_gyro_gripsense) != GyroGripSensors::Auto
        && gamepad_is_grip_held();
}

static void handle_gamepad_sensor_update(const SDL_GamepadSensorEvent& ev)
{
    if (!g_motion_sensors_supported) return;
    // One integrator serves the pad in use; a second pad's samples would corrupt it.
    SDL_Gamepad* active_gp = gamepad_get_last_active();
    if (!active_gp || SDL_GetGamepadID(active_gp) != ev.which) {
        if (g_sensor_gamepad_id == ev.which)
            reset_sensor_integration();
        return;
    }
    if (g_sensor_gamepad_id != ev.which) {
        reset_sensor_integration();
        g_sensor_gamepad_id = ev.which;
    }

    constexpr float rad2deg = 180.0f / std::numbers::pi_v<float>;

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

static void process_gamepad_event(const SDL_Event& ev)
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

static void menu_nav_handle_cursor_frame(bool camera_stick)
{
    if (g_touchpad_left.active || dual_camera_touch_active()) return;
    constexpr float k_menu_stick_deadzone = 0.24f;
    constexpr float k_base_speed          = 1000.0f;
    SDL_GamepadAxis stick_x, stick_y;
    float stick_deadzone;
    get_stick_axes(camera_stick, stick_x, stick_y, stick_deadzone);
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
    // The other menus read gamepad_consume_menu_scroll: their poll overwrites mouse_dz before they see it.
    if (!legacy_menus_enabled())
        return;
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
    return scroll_steps;
}

void gamepad_draw_menu_toasts()
{
    if ((!is_gamepad_menu_navigation_state() && !is_gamepad_scoreboard_cursor_active())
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

static void gamepad_do_menu_frame(bool scoreboard_cursor_active)
{
    if (!scoreboard_cursor_active) {
        if (g_menu_nav.deferred_btn_down != -1) {
            if (menu_nav_on_button_down(g_menu_nav.deferred_btn_down, g_menu_nav.deferred_btn_down_device))
                input_record_activity(InputDevice::Gamepad);
            g_menu_nav.deferred_btn_down = -1;
        }
        if (g_menu_nav.deferred_btn_up != -1) {
            menu_nav_on_button_up(g_menu_nav.deferred_btn_up, g_menu_nav.deferred_btn_up_device);
            g_menu_nav.deferred_btn_up = -1;
        }
    }

    menu_nav_handle_gyro_cursor_frame();
    menu_nav_handle_cursor_frame(scoreboard_cursor_active);
    if (!scoreboard_cursor_active) {
        menu_nav_tick_dpad_repeat();
        menu_nav_tick_scroll();
    }
}

// Percent of max life.
static constexpr float k_led_red_threshold    = 20.0f;
static constexpr float k_led_orange_threshold = 30.0f;
static constexpr uint8_t k_led_menu_color[3] = {180, 60, 0};
// SDL has no call that hands the LED back to its own color, so this writes SDL's player 1 color.
static constexpr uint8_t k_led_default_color[3] = {0, 0, 64};

// Each write is an output report on Bluetooth DualShock 4 / DualSense, so only changes are sent.
static void gamepad_set_led(uint8_t r, uint8_t g, uint8_t b)
{
    const int rgb = (r << 16) | (g << 8) | b;
    if (!g_led_supported || rgb == g_led_rgb)
        return;
    g_led_rgb = rgb;
    for (auto* gp : g_gamepads) {
        if (gp)
            SDL_SetGamepadLED(gp, r, g, b);
    }
}

static void gamepad_restore_led()
{
    if (g_led_rgb < 0)
        return;
    for (auto* gp : g_gamepads) {
        if (gp)
            SDL_SetGamepadLED(gp, k_led_default_color[0], k_led_default_color[1], k_led_default_color[2]);
    }
    g_led_rgb = -1;
}

// -1 when unavailable.
static float get_local_player_health_pct()
{
    auto* ep = rf::local_player_entity;
    if (!ep || !ep->info || ep->info->max_life <= 0.0f)
        return -1.0f;
    return std::clamp(ep->life / ep->info->max_life * 100.0f, 0.0f, 100.0f);
}

static void gamepad_led_do_frame()
{
    if (!g_led_supported)
        return;
    if (!g_alpine_game_config.gamepad_lightbar_effects) {
        gamepad_restore_led();
        return;
    }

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
    if (!SDL_WasInit(SDL_INIT_GAMEPAD))
        return;

    memcpy(g_action_prev, g_action_curr, sizeof(g_action_curr));
    g_touchpad_menu_scroll_steps = 0.0f; // swipes no menu took last frame
    SDL_Event ev;
    while (SDL_PollEvent(&ev))
        process_gamepad_event(ev);
    menu_nav_after_events();
    // Nothing reads the look while dead, so swipes would pile up and turn the view on respawn.
    if (is_gamepad_menu_state())
        reset_touchpad_camera_delta();
    update_gamepad_sensors();
    gyro_update_smoothing(rf::frametime);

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

    const bool scoreboard_cursor_active = is_gamepad_scoreboard_cursor_active();
    if (scoreboard_cursor_active || is_gamepad_menu_navigation_state())
        gamepad_do_menu_frame(scoreboard_cursor_active);

    g_local_player_body_vmesh = rf::local_player ? rf::get_player_entity_parent_vmesh(rf::local_player) : nullptr;

    if (gamepad_any_open()) {
        rumble_do_frame();
        gamepad_led_do_frame();
    }
}

// See http://gyrowiki.jibbsmart.com/blog:good-gyro-controls-part-2:the-flick-stick
static void gamepad_apply_flickstick(SDL_GamepadAxis cam_x, SDL_GamepadAxis cam_y,
                                    float& yaw_delta, float& pitch_delta)
{
    yaw_delta = 0.0f;
    pitch_delta = 0.0f;

    // Raw axes: deadzone remapping would snap the angle toward the quadrants.
    auto* active_gp = gamepad_get_last_active();
    float rx = active_gp ? gamepad_get_axis(active_gp, cam_x) : 0.0f;
    float ry = active_gp ? gamepad_get_axis(active_gp, cam_y) : 0.0f;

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
        }
        else {
            float turn_delta = angle_diff(flick_angle, g_flickstick_prev_stick_angle) * sweep;

            if (smooth > 0.0f) {
                constexpr float k_max_threshold = 0.3f;
                float threshold2 = smooth * k_max_threshold;
                float threshold1 = threshold2 * 0.5f;
                float direct_weight =
                    std::clamp((std::abs(turn_delta) - threshold1) / (threshold2 - threshold1), 0.0f, 1.0f);
                g_flickstick_turn_smooth_idx = (g_flickstick_turn_smooth_idx + 1) % k_turn_smooth_buf_size;
                g_flickstick_turn_smooth_buf[g_flickstick_turn_smooth_idx] = turn_delta * (1.0f - direct_weight);
                float avg = 0.0f;
                for (int i = 0; i < k_turn_smooth_buf_size; ++i)
                    avg += g_flickstick_turn_smooth_buf[i];
                turn_delta = turn_delta * direct_weight + avg / k_turn_smooth_buf_size;
            }

            yaw_delta += turn_delta;
        }
    }
    else if (fully_released && g_flickstick_was_in_flick_zone) {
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
    gyro_get_smoothed_orientation(gyro_pitch, gyro_yaw);
    gyro_apply_tightening(gyro_pitch, gyro_yaw);

    constexpr float deg2rad = std::numbers::pi_v<float> / 180.0f;
    float sens = gyro_get_sensitivity() * deg2rad * rf::frametime;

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

// The vehicle camera (hull-steering and orbit seats) takes gyro only with cl_gyro_vehicle_camera; a
// gunner's turret aim follows the normal gyro settings.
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

    if (!is_gamepad_input_active() || !rf::keep_mouse_centered || (!has_player_entity && !is_freelook)) {
        reset_gamepad_camera_state();
        reset_touchpad_camera_delta();
        return;
    }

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
        }
        else {
            gamepad_apply_joystick(cam_x, cam_y, cam_dz, gamepad_zoom_sens, yaw_delta, pitch_delta);
        }
    }

    // A jeep gunner keeps his own camera.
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
}

// Orbit-view vehicle driver's look: its own read, like consume_vehicle_orbit_mouse_deltas, so no
// flick stick or scope scaling. Gyro follows cl_gyro_vehicle_camera.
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

static bool is_local_controls(rf::ControlConfig* ccp)
{
    return rf::local_player && ccp == &rf::local_player->settings.controls;
}

static bool gamepad_down_injection(rf::ControlConfig* ccp, rf::ControlConfigAction action)
{
    return is_local_controls(ccp) && action_is_down(action);
}

static ControlInputInjection gamepad_press_injection(rf::ControlConfig* ccp, rf::ControlConfigAction action)
{
    if (!is_local_controls(ccp) || !action_is_down(action))
        return {};
    const int idx = static_cast<int>(action);
    const bool just_pressed = !g_action_prev[idx];
    return {ccp->bindings[idx].press_mode != 0 || just_pressed, just_pressed};
}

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

// ci.rot takes -1..1 like keys. pitch_scale converts pitch to the range the consumer expects of ci.rot.x.
// With flight_tuning, the stick and gyro turn the hull at the on-foot rate, capped at the hull's own.
static void apply_vehicle_camera_input(rf::Entity* entity, float pitch_scale = 1.0f,
                                       const VehicleFlightTuning* flight_tuning = nullptr)
{
    if (is_gamepad_scoreboard_cursor_active()) {
        reset_touchpad_camera_delta();
        return;
    }

    SDL_GamepadAxis rot_x, rot_y;
    float rot_dz;
    get_stick_axes(true, rot_x, rot_y, rot_dz);
    constexpr float k_vehicle_dz_multiplier = 1.2f;
    float rx = get_axis(rot_x, rot_dz * k_vehicle_dz_multiplier);
    float ry = get_axis(rot_y, rot_dz * k_vehicle_dz_multiplier);
    float joy_yaw_sign   = g_alpine_game_config.gamepad_joy_invert_x ? -1.0f : 1.0f;
    float joy_pitch_sign = g_alpine_game_config.gamepad_joy_invert_y ? 1.0f : -1.0f;
    // Normalize so that the default sensitivity (2.5) produces 1:1 vehicle scale.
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

    // At default sensitivity, 90 deg/s of gyro is a full key deflection.
    if (gyro_look_allowed(true)) {
        float gyro_pitch, gyro_yaw;
        gyro_get_smoothed_orientation(gyro_pitch, gyro_yaw);
        gyro_apply_tightening(gyro_pitch, gyro_yaw);
        gyro_apply_vh_mixer(gyro_pitch, gyro_yaw);

        constexpr float gyro_to_rot = 1.0f / 90.0f;
        float sens = gyro_get_sensitivity() / k_default_sens;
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

    apply_vehicle_touchpad_input(entity, pitch_scale);
}

// Multiplayer vphys hulls skip physics_simulate_entity, so the seat that steers one gets its stick and
// gyro here, from the vphys step. An orbit-view driver's look is read by the vehicle camera instead.
void gamepad_apply_vehicle_driver_input(rf::Entity* vehicle)
{
    // The engine halves the pitch axis (0x00430BE8) before it lands in ci.rot.x, and the multiplayer
    // flight model doubles it back; mouse and keys arrive halved, so the stick and gyro must too.
    constexpr float engine_pitch_axis_scale = 0.5f;
    if (is_gamepad_input_active() && is_local_player_vehicle(vehicle) && gamepad_driver_steers_hull()
        && !(rf::keep_mouse_centered && vehicle_physics_camera_owns_driver_look())) {
        VehicleFlightTuning tuning;
        const bool has_tuning = vehicle_physics_class_flight_tuning(vehicle_damage_class(vehicle), tuning);
        apply_vehicle_camera_input(vehicle, engine_pitch_axis_scale, has_tuning ? &tuning : nullptr);
    }
}

static FunHook<void(rf::Entity*)> physics_simulate_entity_hook{
    0x0049F3C0,
    [](rf::Entity* entity) {
        if (entity == rf::local_player_entity) {
            if (g_stick_wrote_move && (rf::entity_is_dying(entity) || is_gamepad_menu_state())) {
                entity->ai.ci.move.x = 0.0f;
                entity->ai.ci.move.z = 0.0f;
                g_stick_wrote_move = false;
            }
            else if (is_gamepad_input_active() && g_move_mag > 0.001f && !is_freelook_camera()) {
                g_stick_wrote_move = true;
                if (rf::is_multi) {
                    float inv_mag = 1.0f / g_move_mag;
                    entity->ai.ci.move.x = g_move_lx * inv_mag;
                    entity->ai.ci.move.z = -g_move_ly * inv_mag;
                }
                else {
                    entity->ai.ci.move.x = g_move_lx;
                    entity->ai.ci.move.z = -g_move_ly;
                }
            }
        }
        else if (rf::local_player_entity && entity->handle == rf::local_player_entity->host_handle
            && is_gamepad_input_active() && is_local_player_vehicle(entity)
            && (rf::is_multi || !rf::entity_is_jeep_gunner(rf::local_player_entity))
            && !(rf::keep_mouse_centered && vehicle_physics_camera_owns_driver_look())) {
            apply_vehicle_camera_input(entity);
        }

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
    "cl_joy_sens",
    [](std::optional<float> val) {
        if (val) {
            setting_console_set("gamepad_joy_sensitivity", std::to_string(*val));
        }
        rf::console::print("Stick camera sensitivity is {:.4f}", g_alpine_game_config.gamepad_joy_sensitivity);
    },
    "Set controller stick camera sensitivity",
    "cl_joy_sens <value> (valid range: 0.0 - 100.0)",
};

ConsoleCommand2 joy_camera_invert_x_cmd{
    "cl_joy_camera_invert_x",
    [](std::optional<bool> enabled) {
        setting_console_set_bool("gamepad_joy_invert_x", enabled);
        rf::console::print("Stick camera X inversion is {}",
                           g_alpine_game_config.gamepad_joy_invert_x ? "enabled" : "disabled");
    },
    "Invert horizontal stick camera movement",
    "cl_joy_camera_invert_x [bool]",
};

ConsoleCommand2 joy_camera_invert_y_cmd{
    "cl_joy_camera_invert_y",
    [](std::optional<bool> enabled) {
        setting_console_set_bool("gamepad_joy_invert_y", enabled);
        rf::console::print("Stick camera Y inversion is {}",
                           g_alpine_game_config.gamepad_joy_invert_y ? "enabled" : "disabled");
    },
    "Invert vertical stick camera movement",
    "cl_joy_camera_invert_y [bool]",
};

ConsoleCommand2 swap_sticks_cmd{
    "cl_joy_swap_sticks",
    [](std::optional<bool> enabled) {
        setting_console_set_bool("gamepad_swap_sticks", enabled);
        rf::console::print("Stick swap is {}", g_alpine_game_config.gamepad_swap_sticks ? "enabled" : "disabled");
    },
    "Swap the left and right sticks",
    "cl_joy_swap_sticks [bool]",
};

ConsoleCommand2 joy_move_deadzone_cmd{
    "cl_joy_move_deadzone",
    [](std::optional<float> val) {
        if (val) {
            setting_console_set("gamepad_move_deadzone", std::to_string(*val));
        }
        rf::console::print("Move stick deadzone is {:.2f}", g_alpine_game_config.gamepad_move_deadzone);
    },
    "Set the move stick deadzone",
    "cl_joy_move_deadzone <value> (valid range: 0.0 - 0.9)",
};

ConsoleCommand2 joy_camera_deadzone_cmd{
    "cl_joy_camera_deadzone",
    [](std::optional<float> val) {
        if (val) {
            setting_console_set("gamepad_look_deadzone", std::to_string(*val));
        }
        rf::console::print("Camera stick deadzone is {:.2f}", g_alpine_game_config.gamepad_look_deadzone);
    },
    "Set the camera stick deadzone",
    "cl_joy_camera_deadzone <value> (valid range: 0.0 - 0.9)",
};

ConsoleCommand2 joy_scope_sens_cmd{
    "cl_joy_scope_sens",
    [](std::optional<float> val) {
        if (val) {
            setting_console_set("gamepad_joy_scope_sens", std::to_string(*val));
        }
        rf::console::print("Stick camera scope sensitivity is {:.4f}",
                           g_alpine_game_config.gamepad_scope_sensitivity_modifier);
    },
    "Set the stick camera sensitivity multiplier while zoomed",
    "cl_joy_scope_sens <value> (valid range: 0.01 - 10.0)",
};

ConsoleCommand2 joy_scanner_sens_cmd{
    "cl_joy_scanner_sens",
    [](std::optional<float> val) {
        if (val) {
            setting_console_set("gamepad_joy_scanner_sens", std::to_string(*val));
        }
        rf::console::print("Stick camera scanner sensitivity is {:.4f}",
                           g_alpine_game_config.gamepad_scanner_sensitivity_modifier);
    },
    "Set the stick camera sensitivity multiplier in the Rail Driver scanner",
    "cl_joy_scanner_sens <value> (valid range: 0.01 - 10.0)",
};

ConsoleCommand2 joy_flickstick_cmd{
    "cl_joy_flickstick",
    [](std::optional<bool> enabled) {
        setting_console_set_bool("gamepad_joy_camera", enabled);
        rf::console::print("Flick stick is {}", g_alpine_game_config.gamepad_joy_camera ? "enabled" : "disabled");
    },
    "Use flick stick for the camera on foot",
    "cl_joy_flickstick [bool]",
};

ConsoleCommand2 joy_flickstick_sweep_cmd{
    "cl_joy_flickstick_sweep",
    [](std::optional<float> val) {
        if (val) {
            setting_console_set("gamepad_flickstick_sweep", std::to_string(*val));
        }
        rf::console::print("Flick stick sweep is {:.2f}", g_alpine_game_config.gamepad_flickstick_sweep);
    },
    "Set how fast rotating the stick turns the camera with flick stick",
    "cl_joy_flickstick_sweep <value> (valid range: 0.01 - 6.0)",
};

ConsoleCommand2 joy_flickstick_invert_cmd{
    "cl_joy_flickstick_invert",
    [](std::optional<bool> enabled) {
        setting_console_set_bool("gamepad_flickstick_invert", enabled);
        rf::console::print("Flick stick inversion is {}",
                           g_alpine_game_config.gamepad_flickstick_invert ? "enabled" : "disabled");
    },
    "Invert flick stick turning",
    "cl_joy_flickstick_invert [bool]",
};

ConsoleCommand2 joy_flickstick_smoothing_cmd{
    "cl_joy_flickstick_smoothing",
    [](std::optional<float> val) {
        if (val) {
            setting_console_set("gamepad_flickstick_smoothing", std::to_string(*val));
        }
        rf::console::print("Flick stick smoothing is {:.2f}", g_alpine_game_config.gamepad_flickstick_smoothing);
    },
    "Set flick stick turn smoothing",
    "cl_joy_flickstick_smoothing <value> (valid range: 0.0 - 1.0)",
};

ConsoleCommand2 joy_flickstick_deadzone_cmd{
    "cl_joy_flickstick_deadzone",
    [](std::optional<float> val) {
        if (val) {
            setting_console_set("gamepad_flickstick_deadzone", std::to_string(*val));
        }
        rf::console::print("Flick stick deadzone is {:.2f}", g_alpine_game_config.gamepad_flickstick_deadzone);
    },
    "Set how far the stick must move to start a flick",
    "cl_joy_flickstick_deadzone <value> (valid range: 0.0 - 0.9)",
};

ConsoleCommand2 joy_flickstick_release_deadzone_cmd{
    "cl_joy_flickstick_release_deadzone",
    [](std::optional<float> val) {
        if (val) {
            setting_console_set("gamepad_flickstick_release_deadzone", std::to_string(*val));
        }
        rf::console::print("Flick stick release deadzone is {:.2f}",
                           g_alpine_game_config.gamepad_flickstick_release_deadzone);
    },
    "Set the stick range below which a flick ends",
    "cl_joy_flickstick_release_deadzone <value> (valid range: 0.0 - 0.9)",
};

ConsoleCommand2 joy_flickstick_allow_scoped_cmd{
    "cl_joy_flickstick_allow_scoped",
    [](std::optional<bool> enabled) {
        setting_console_set_bool("gamepad_flickstick_allow_scoped", enabled);
        rf::console::print("Flick stick while zoomed is {}",
                           g_alpine_game_config.gamepad_flickstick_allow_scoped ? "enabled" : "disabled");
    },
    "Allow flick stick while zoomed",
    "cl_joy_flickstick_allow_scoped [bool]",
};

ConsoleCommand2 joy_rumble_cmd{
    "cl_joy_rumble",
    [](std::optional<float> val) {
        if (val) {
            setting_console_set("gamepad_rumble_intensity", std::to_string(*val));
        }
        rf::console::print("Rumble intensity is {:.2f}", g_alpine_game_config.gamepad_rumble_intensity);
    },
    "Set controller rumble intensity",
    "cl_joy_rumble <value> (valid range: 0.0 - 1.0)",
};

ConsoleCommand2 joy_rumble_triggers_cmd{
    "cl_joy_rumble_triggers",
    [](std::optional<float> val) {
        if (val) {
            setting_console_set("gamepad_trigger_rumble_intensity", std::to_string(*val));
        }
        rf::console::print("Trigger rumble intensity is {:.2f}", g_alpine_game_config.gamepad_trigger_rumble_intensity);
    },
    "Set trigger rumble intensity on controllers that have it",
    "cl_joy_rumble_triggers <value> (valid range: 0.0 - 1.0)",
};

ConsoleCommand2 joy_rumble_weapon_cmd{
    "cl_joy_rumble_weapon",
    [](std::optional<bool> enabled) {
        setting_console_set_bool("gamepad_weapon_rumble_enabled", enabled);
        rf::console::print("Weapon rumble is {}",
                           g_alpine_game_config.gamepad_weapon_rumble_enabled ? "enabled" : "disabled");
    },
    "Rumble when firing weapons",
    "cl_joy_rumble_weapon [bool]",
};

ConsoleCommand2 joy_rumble_environmental_cmd{
    "cl_joy_rumble_environmental",
    [](std::optional<bool> enabled) {
        setting_console_set_bool("gamepad_environmental_rumble_enabled", enabled);
        rf::console::print("Damage rumble is {}",
                           g_alpine_game_config.gamepad_environmental_rumble_enabled ? "enabled" : "disabled");
    },
    "Rumble when taking melee, explosive or fire damage",
    "cl_joy_rumble_environmental [bool]",
};

ConsoleCommand2 joy_rumble_when_primary_cmd{
    "cl_joy_rumble_when_primary",
    [](std::optional<bool> enabled) {
        setting_console_set_bool("gamepad_rumble_when_primary", enabled);
        rf::console::print("Rumble only when using controller is {}",
                           g_alpine_game_config.gamepad_rumble_when_primary ? "enabled" : "disabled");
    },
    "Rumble only while the controller is the last used input",
    "cl_joy_rumble_when_primary [bool]",
};

ConsoleCommand2 joy_rumble_vibration_filter_cmd{
    "cl_joy_rumble_vibration_filter",
    [](std::optional<int> val) {
        if (val) {
            setting_console_set("gamepad_rumble_vibration_filter", std::to_string(*val));
        }
        rf::console::print("Rumble vibration filter is {} ({})", setting_enum_label("gamepad_rumble_vibration_filter"),
                           g_alpine_game_config.gamepad_rumble_vibration_filter);
    },
    "Reduce low-frequency rumble, which disturbs the gyro camera (auto applies while gyro camera is on)",
    "cl_joy_rumble_vibration_filter <0|1|2> (0 = off, 1 = auto, 2 = on)",
};

ConsoleCommand2 joy_led_cmd{
    "cl_joy_led",
    [](std::optional<bool> enabled) {
        setting_console_set_bool("gamepad_lightbar_effects", enabled);
        rf::console::print("Lightbar health is {}",
                           g_alpine_game_config.gamepad_lightbar_effects ? "enabled" : "disabled");
    },
    "Show health on the controller lightbar",
    "cl_joy_led [bool]",
};

ConsoleCommand2 touchpad_menu_cursor_sens_cmd{
    "cl_joy_touchpad_menu_cursor_sens",
    [](std::optional<float> val) {
        if (val) {
            setting_console_set("gamepad_touchpad_menu_cursor_sensitivity", std::to_string(*val));
        }
        rf::console::print("Touchpad menu cursor sensitivity is {:.2f}",
                           g_alpine_game_config.gamepad_touchpad_menu_cursor_sensitivity);
    },
    "Set how fast the touchpad moves the menu cursor",
    "cl_joy_touchpad_menu_cursor_sens <value> (valid range: 0.0 - 3.0)",
};

ConsoleCommand2 touchpad_sens_cmd{
    "cl_joy_touchpad_sens",
    [](std::optional<float> val) {
        if (val) {
            setting_console_set("gamepad_touchpad_sensitivity", std::to_string(*val));
        }
        rf::console::print("Touchpad camera sensitivity is {:.1f} degrees",
                           g_alpine_game_config.gamepad_touchpad_sensitivity);
    },
    "Set how many degrees a full touchpad swipe turns the camera",
    "cl_joy_touchpad_sens <value> (valid range: 0.0 - 720.0)",
};

ConsoleCommand2 touchpad_scope_sens_cmd{
    "cl_joy_touchpad_scope_sens",
    [](std::optional<float> val) {
        if (val) {
            setting_console_set("gamepad_scope_touchpad_sens", std::to_string(*val));
        }
        rf::console::print("Touchpad scope sensitivity is {:.4f}",
                           g_alpine_game_config.gamepad_scope_touchpad_sensitivity_modifier);
    },
    "Set the touchpad camera sensitivity multiplier while zoomed",
    "cl_joy_touchpad_scope_sens <value> (valid range: 0.01 - 10.0)",
};

ConsoleCommand2 touchpad_scanner_sens_cmd{
    "cl_joy_touchpad_scanner_sens",
    [](std::optional<float> val) {
        if (val) {
            setting_console_set("gamepad_scanner_touchpad_sens", std::to_string(*val));
        }
        rf::console::print("Touchpad scanner sensitivity is {:.4f}",
                           g_alpine_game_config.gamepad_scanner_touchpad_sensitivity_modifier);
    },
    "Set the touchpad camera sensitivity multiplier while using a scanner",
    "cl_joy_touchpad_scanner_sens <value> (valid range: 0.01 - 10.0)",
};

ConsoleCommand2 touchpad_smoothing_cmd{
    "cl_joy_touchpad_smoothing",
    [](std::optional<float> val) {
        if (val) {
            setting_console_set("gamepad_touchpad_smoothing", std::to_string(*val));
        }
        rf::console::print("Touchpad smoothing is {:.1f}",
                           g_alpine_game_config.gamepad_touchpad_smoothing);
    },
    "Set how much the touchpad filter smooths the camera",
    "cl_joy_touchpad_smoothing <value> (valid range: 0.0 - 100.0)",
};

ConsoleCommand2 touchpad_filter_cmd{
    "cl_joy_touchpad_filter",
    [](std::optional<int> val) {
        if (val) {
            setting_console_set("gamepad_touchpad_filter", std::to_string(*val));
        }
        rf::console::print("Touchpad filter is {} ({})",
                           setting_enum_label("gamepad_touchpad_filter"), g_alpine_game_config.gamepad_touchpad_filter);
    },
    "Set when touchpad camera input is filtered",
    "cl_joy_touchpad_filter <0|1|2> (0 = controllers with two touchpads, 1 = on, 2 = off)",
};

ConsoleCommand2 touchpad_single_camera_cmd{
    "cl_joy_touchpad_single_camera",
    [](std::optional<bool> enabled) {
        setting_console_set_bool("gamepad_single_touchpad_camera", enabled);
        rf::console::print("Single touchpad camera is {}", g_alpine_game_config.gamepad_single_touchpad_camera ? "enabled" : "disabled");
    },
    "Turn the camera with the touchpad on controllers with one touchpad",
    "cl_joy_touchpad_single_camera [bool]",
};

ConsoleCommand2 touchpad_invert_y_cmd{
    "cl_joy_touchpad_invert_y",
    [](std::optional<bool> enabled) {
        setting_console_set_bool("gamepad_touchpad_invert_y", enabled);
        rf::console::print("Touchpad camera Y inversion is {}", g_alpine_game_config.gamepad_touchpad_invert_y ? "enabled" : "disabled");
    },
    "Invert the vertical touchpad camera direction",
    "cl_joy_touchpad_invert_y [bool]",
};

ConsoleCommand2 swap_touchpads_cmd{
    "cl_joy_swap_touchpads",
    [](std::optional<bool> enabled) {
        setting_console_set_bool("gamepad_swap_touchpads", enabled);
        rf::console::print("Touchpad swap is {}", g_alpine_game_config.gamepad_swap_touchpads ? "enabled" : "disabled");
    },
    "Swap the camera and scroll touchpads on controllers with two touchpads",
    "cl_joy_swap_touchpads [bool]",
};

ConsoleCommand2 joy_menu_cursor_sens_cmd{
    "cl_joy_menu_cursor_sens",
    [](std::optional<float> val) {
        if (val) {
            setting_console_set("gamepad_joy_menu_cursor_sensitivity", std::to_string(*val));
        }
        rf::console::print("Stick menu cursor sensitivity is {:.2f}",
                           g_alpine_game_config.gamepad_joy_menu_cursor_sensitivity);
    },
    "Set how fast the stick moves the menu cursor",
    "cl_joy_menu_cursor_sens <value> (valid range: 0.0 - 3.0)",
};

ConsoleCommand2 gyro_menu_cursor_sens_cmd{
    "cl_gyro_menu_cursor_sens",
    [](std::optional<float> val) {
        if (val) {
            setting_console_set("gamepad_gyro_menu_cursor_sens", std::to_string(*val));
        }
        rf::console::print("Gyro menu cursor sensitivity is {:.2f}",
                           g_alpine_game_config.gamepad_gyro_menu_cursor_sensitivity);
    },
    "Set how fast the gyro moves the menu cursor",
    "cl_gyro_menu_cursor_sens <value> (valid range: 0.0 - 3.0)",
};

ConsoleCommand2 gyro_camera_cmd{
    "cl_gyro_camera",
    [](std::optional<bool> enabled) {
        setting_console_set_bool("gamepad_gyro_enabled", enabled);
        rf::console::print("Gyro camera is {}", g_alpine_game_config.gamepad_gyro_enabled ? "enabled" : "disabled");
    },
    "Turn the camera by tilting the controller",
    "cl_gyro_camera [bool]",
};

ConsoleCommand2 gyro_vehicle_camera_cmd{
    "cl_gyro_vehicle_camera",
    [](std::optional<bool> enabled) {
        setting_console_set_bool("gamepad_gyro_vehicle_camera", enabled);
        rf::console::print("Gyro camera in vehicles is {}",
                           g_alpine_game_config.gamepad_gyro_vehicle_camera ? "enabled" : "disabled");
    },
    "Use gyro camera in vehicles",
    "cl_gyro_vehicle_camera [bool]",
};

ConsoleCommand2 gyro_sens_cmd{
    "cl_gyro_sens",
    [](std::optional<float> val) {
        if (val) {
            setting_console_set("gamepad_gyro_sensitivity", std::to_string(*val));
        }
        rf::console::print("Gyro camera sensitivity is {:.4f}", g_alpine_game_config.gamepad_gyro_sensitivity);
    },
    "Set gyro camera sensitivity",
    "cl_gyro_sens <value> (valid range: 0.0 - 100.0)",
};

ConsoleCommand2 gyro_scope_sens_cmd{
    "cl_gyro_scope_sens",
    [](std::optional<float> val) {
        if (val) {
            setting_console_set("gamepad_gyro_scope_sens", std::to_string(*val));
        }
        rf::console::print("Gyro scope sensitivity is {:.4f}",
                           g_alpine_game_config.gamepad_scope_gyro_sensitivity_modifier);
    },
    "Set the gyro sensitivity multiplier while zoomed",
    "cl_gyro_scope_sens <value> (valid range: 0.01 - 10.0)",
};

ConsoleCommand2 gyro_scanner_sens_cmd{
    "cl_gyro_scanner_sens",
    [](std::optional<float> val) {
        if (val) {
            setting_console_set("gamepad_gyro_scanner_sens", std::to_string(*val));
        }
        rf::console::print("Gyro scanner sensitivity is {:.4f}",
                           g_alpine_game_config.gamepad_scanner_gyro_sensitivity_modifier);
    },
    "Set the gyro sensitivity multiplier in the Rail Driver scanner",
    "cl_gyro_scanner_sens <value> (valid range: 0.01 - 10.0)",
};

ConsoleCommand2 input_prompts_cmd{
    "ui_input_prompts",
    [](std::optional<int> val) {
        if (val) {
            setting_console_set("input_prompt_override", std::to_string(*val));
        }
        rf::console::print("Input prompts are {} ({})", setting_enum_label("input_prompt_override"),
                           g_alpine_game_config.input_prompt_override);
    },
    "Set which device HUD prompts show inputs for",
    "ui_input_prompts <0|1|2> (0 = auto, 1 = controller, 2 = keyboard/mouse)",
};

ConsoleCommand2 gamepad_prompts_cmd{
    "ui_gamepad_prompts",
    [](std::optional<int> val) {
        if (val) {
            setting_console_set("gamepad_icon_override", std::to_string(*val));
        }
        rf::console::print("Controller prompts are {} ({})", setting_enum_label("gamepad_icon_override"),
                           g_alpine_game_config.gamepad_icon_override);
    },
    "Set the controller button names HUD prompts use",
    "ui_gamepad_prompts <0-9> (0 = auto, 1 = generic, 2 = Xbox 360, 3 = Xbox One, 4 = DualShock 3, 5 = DualShock 4, "
    "6 = DualSense, 7 = Nintendo Switch, 8 = GameCube, 9 = Steam)",
};

bool gamepad_any_connected()
{
    return gamepad_any_open() || (SDL_WasInit(SDL_INIT_GAMEPAD) && SDL_HasGamepad());
}

bool gamepad_reconnect()
{
    if (!SDL_WasInit(SDL_INIT_GAMEPAD)) {
        return false;
    }
    SDL_JoystickID prev_ids[k_max_gamepads] = {};
    int n = 0;
    for (auto* gp : g_gamepads) {
        if (gp && n < k_max_gamepads)
            prev_ids[n++] = SDL_GetGamepadID(gp);
    }
    disconnect_all_gamepads();
    for (int i = 0; i < n; ++i)
        try_open_gamepad(prev_ids[i]);
    open_connected_gamepads();
    return true;
}

ConsoleCommand2 joy_reset_cmd{
    "cl_joy_reset",
    []() {
        if (!gamepad_reconnect()) {
            rf::console::print("Controller support is not initialized");
            return;
        }
        if (auto* gp = gamepad_get_primary()) {
            rf::console::print("Reconnected {}", SDL_GetGamepadName(gp));
        }
        else {
            rf::console::print("No controller found");
        }
    },
    "Reconnect the controllers",
    "cl_joy_reset",
};

bool gamepad_is_motionsensors_supported()
{
    return g_motion_sensors_supported;
}

bool gamepad_is_trigger_rumble_supported()
{
    return g_trigger_rumble_supported;
}

bool gamepad_is_led_supported()
{
    return g_led_supported;
}

static bool any_gamepad_has_capsense(SDL_GamepadCapSenseType left, SDL_GamepadCapSenseType right)
{
    for (auto* gp : g_gamepads) {
        if (gp && (SDL_GamepadHasCapSense(gp, left) || SDL_GamepadHasCapSense(gp, right)))
            return true;
    }
    return false;
}

bool gamepad_has_capsense_grip()
{
    return any_gamepad_has_capsense(SDL_GAMEPAD_CAPSENSE_LEFT_GRIP, SDL_GAMEPAD_CAPSENSE_RIGHT_GRIP);
}

bool gamepad_has_capsense_stick()
{
    return any_gamepad_has_capsense(SDL_GAMEPAD_CAPSENSE_LEFT_STICK, SDL_GAMEPAD_CAPSENSE_RIGHT_STICK);
}

bool gamepad_has_dual_touchpads()
{
    for (auto* gp : g_gamepads) {
        if (gp && SDL_GetNumGamepadTouchpads(gp) >= 2)
            return true;
    }
    return false;
}

bool gamepad_touchpad_camera_available()
{
    return gamepad_has_dual_touchpads()
        || (gamepad_is_touchpad_supported() && g_alpine_game_config.gamepad_single_touchpad_camera);
}

bool gamepad_is_touchpad_supported()
{
    for (auto* gp : g_gamepads) {
        if (gp && SDL_GetNumGamepadTouchpads(gp) > 0)
            return true;
    }
    return false;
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
        || g_multiplayer_trigger_action[0] == action_idx)
        return 0;
    if (g_trigger_action[1] == action_idx || g_menu_trigger_action[1] == action_idx
        || g_multiplayer_trigger_action[1] == action_idx)
        return 1;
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

const char* gamepad_get_scan_code_name(int scan_code)
{
    auto icon_pref = static_cast<ControllerIconType>(g_alpine_game_config.gamepad_icon_override);
    auto* active_gp = gamepad_get_last_active();
    int offset = scan_code - CTRL_GAMEPAD_SCAN_BASE;
    if (offset >= 0 && offset < SDL_GAMEPAD_BUTTON_COUNT + 2)
        return gamepad_get_effective_display_name(icon_pref, active_gp, offset);
    return "<none>";
}

const char* gamepad_get_start_button_name()
{
    return gamepad_get_scan_code_name(CTRL_GAMEPAD_SCAN_BASE + SDL_GAMEPAD_BUTTON_START);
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

bool gamepad_is_bindable_code(int code)
{
    if (code == CTRL_GAMEPAD_LEFT_TRIGGER || code == CTRL_GAMEPAD_RIGHT_TRIGGER)
        return true;
    const int button = code - CTRL_GAMEPAD_SCAN_BASE;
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
        const bool menu_only = gamepad_is_menu_only_action(a);
        const bool multiplayer_only = gamepad_is_multiplayer_action(a);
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
    if (code >= 0 && !gamepad_is_bindable_code(code))
        return -1;

    // An input serves one action per table. Gameplay, menu-only, and multiplayer-only actions
    // use separate tables, so only actions in the same table compete.
    int displaced = -1;
    if (code >= 0) {
        const bool menu_only = gamepad_is_menu_only_action(action_idx);
        const bool multiplayer_only = gamepad_is_multiplayer_action(action_idx);
        for (int a = 0; a < k_action_count; ++a) {
            if (gamepad_is_menu_only_action(a) != menu_only
                || gamepad_is_multiplayer_action(a) != multiplayer_only)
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
    if (code >= 0 && !gamepad_is_bindable_code(code))
        return;
    g_action_pad[action_idx][slot] = code;
    rebuild_pad_tables();
}

void gamepad_resolve_conflicts()
{
    std::set<std::tuple<bool, bool, int>> used;
    for (int a = 0; a < k_action_count; ++a) {
        for (int s = 0; s < 2; ++s) {
            const int code = g_action_pad[a][s];
            if (code >= 0
                && !used.emplace(gamepad_is_menu_only_action(a), gamepad_is_multiplayer_action(a), code).second) {
                xlog::warn("[Gamepad] Controller input {} already used, unbinding action {}", code, a);
                g_action_pad[a][s] = -1;
            }
        }
    }
    rebuild_pad_tables();
}

static int button_code(SDL_GamepadButton button)
{
    return CTRL_GAMEPAD_SCAN_BASE + static_cast<int>(button);
}

static int af_action(rf::AlpineControlConfigAction action)
{
    return static_cast<int>(get_af_control(action));
}

// (action, code) pairs, in slot order within an action. The Alpine actions are left out until they
// are registered.
static std::vector<std::pair<int, int>> default_pad_bindings()
{
    std::vector<std::pair<int, int>> bindings{
        {rf::CC_ACTION_CROUCH, button_code(SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER)},
        {rf::CC_ACTION_JUMP, button_code(SDL_GAMEPAD_BUTTON_LEFT_SHOULDER)},
        {rf::CC_ACTION_USE, button_code(SDL_GAMEPAD_BUTTON_SOUTH)},
        {rf::CC_ACTION_RELOAD, button_code(SDL_GAMEPAD_BUTTON_NORTH)},
        {rf::CC_ACTION_NEXT_WEAPON, button_code(SDL_GAMEPAD_BUTTON_EAST)},
        {rf::CC_ACTION_PREV_WEAPON, button_code(SDL_GAMEPAD_BUTTON_WEST)},
        {rf::CC_ACTION_HIDE_WEAPON, button_code(SDL_GAMEPAD_BUTTON_DPAD_LEFT)},
        {rf::CC_ACTION_MESSAGES, button_code(SDL_GAMEPAD_BUTTON_DPAD_RIGHT)},
        {rf::CC_ACTION_MP_STATS, button_code(SDL_GAMEPAD_BUTTON_DPAD_RIGHT)},
        {rf::CC_ACTION_SECONDARY_ATTACK, CTRL_GAMEPAD_LEFT_TRIGGER},
        {rf::CC_ACTION_PRIMARY_ATTACK, CTRL_GAMEPAD_RIGHT_TRIGGER},
    };
    if (alpine_control_start_index() >= 0) {
        bindings.insert(bindings.end(), {
            {af_action(rf::AF_ACTION_CENTER_VIEW), button_code(SDL_GAMEPAD_BUTTON_DPAD_DOWN)},
            {af_action(rf::AF_ACTION_SKIP_CUTSCENE), button_code(SDL_GAMEPAD_BUTTON_BACK)},
            {af_action(rf::AF_ACTION_SPECTATE_TOGGLE), button_code(SDL_GAMEPAD_BUTTON_WEST)},
            {af_action(rf::AF_ACTION_BIG_MAP), button_code(SDL_GAMEPAD_BUTTON_BACK)},
        });
    }
    return bindings;
}

namespace
{
struct ContextPadDefault
{
    BindContextId context;
    int action;
    int code;
};
} // namespace

static std::vector<ContextPadDefault> default_context_pad_bindings()
{
    if (alpine_control_start_index() < 0) {
        return {};
    }
    return {
        {BindContextId::Vehicles, af_action(rf::AF_ACTION_SPECTATE_CHANGE_VIEW),
         button_code(SDL_GAMEPAD_BUTTON_DPAD_LEFT)},
        {BindContextId::Spectator, af_action(rf::AF_ACTION_SPECTATE_CHANGE_VIEW),
         button_code(SDL_GAMEPAD_BUTTON_SOUTH)},
        {BindContextId::Spectator, af_action(rf::AF_ACTION_SPECTATE_ATTACH), button_code(SDL_GAMEPAD_BUTTON_EAST)},
        {BindContextId::Spectator, af_action(rf::AF_ACTION_SPECTATE_TOGGLE), button_code(SDL_GAMEPAD_BUTTON_WEST)},
        {BindContextId::Spectator, af_action(rf::AF_ACTION_SPECTATE_MENU), button_code(SDL_GAMEPAD_BUTTON_NORTH)},
    };
}

std::array<int, 2> gamepad_default_action_codes(int action_idx)
{
    std::array<int, 2> codes{-1, -1};
    for (const auto& [action, code] : default_pad_bindings()) {
        if (action == action_idx) {
            codes[codes[0] < 0 ? 0 : 1] = code;
        }
    }
    return codes;
}

int gamepad_context_default_code(BindContextId context, int action_idx)
{
    for (const ContextPadDefault& entry : default_context_pad_bindings()) {
        if (entry.context == context && entry.action == action_idx) {
            return entry.code;
        }
    }
    return -1;
}

bool gamepad_set_context_defaults(const rf::ControlConfig& controls)
{
    const std::vector<ContextPadDefault> defaults = default_context_pad_bindings();
    if (defaults.empty()) {
        return false;
    }
    for (const ContextPadDefault& entry : defaults) {
        if (entry.action < 0 || entry.action >= controls.num_bindings || entry.action >= bind_context_max_bindings) {
            xlog::warn("[Settings] Could not set default controller binding {}: action unavailable.", entry.action);
            continue;
        }
        const BindOverride* existing = bind_context_override(entry.context, entry.action);
        BindOverride value = existing ? *existing : BindOverride{{bind_inherit, bind_inherit}, bind_inherit,
                                                                 {bind_inherit, bind_inherit}};
        if (value.pad_codes[0] == bind_inherit && value.pad_codes[1] == bind_inherit) {
            value.pad_codes[0] = static_cast<int16_t>(entry.code);
            bind_context_set_override(entry.context, entry.action, value);
        }
    }
    return true;
}

void gamepad_reset_to_defaults()
{
    for (int a = 0; a < k_action_count; ++a) {
        const std::array<int, 2> codes = gamepad_default_action_codes(a);
        g_action_pad[a][0] = codes[0];
        g_action_pad[a][1] = codes[1];
    }
    rebuild_pad_tables();
}

void gamepad_apply_patch()
{
    gamepad_reset_to_defaults();

    control_input_filter_add_down_injection(&gamepad_down_injection);
    control_input_filter_add_press_injection(&gamepad_press_injection);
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

// The engine cannot remove a message handler, so this one outlives gamepad_shutdown.
static void gamepad_msg_handler(UINT msg, WPARAM w_param, LPARAM)
{
    if (msg != WM_ACTIVATEAPP || w_param || !SDL_WasInit(SDL_INIT_GAMEPAD))
        return;
    release_all_gamepad_inputs();
}

void gamepad_sdl_init()
{
    if (rf::is_dedicated_server || is_headless_mode())
        return;

    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");

    if (!SDL_InitSubSystem(SDL_INIT_GAMEPAD)) {
        xlog::error("[Gamepad] Failed to initialize SDL gamepad subsystem: {}", SDL_GetError());
        return;
    }

    open_connected_gamepads();
    // The pads opened above also queued ADDED events.
    SDL_FlushEvents(SDL_EVENT_GAMEPAD_ADDED, SDL_EVENT_GAMEPAD_ADDED);

    rf::os_add_msg_handler(gamepad_msg_handler);
    xlog::info("[Gamepad] Initialized");
}

bool gamepad_video_skip_requested()
{
    if (!SDL_WasInit(SDL_INIT_GAMEPAD))
        return false;

    // The main loop does not run during a video, so the queue is drained here. Presses must not act
    // once it ends, and sensor and stick events would otherwise pile up and arrive in one burst.
    SDL_PumpEvents();
    bool skip = false;
    SDL_Event ev;
    while (SDL_PeepEvents(&ev, 1, SDL_GETEVENT, SDL_EVENT_GAMEPAD_BUTTON_DOWN, SDL_EVENT_GAMEPAD_BUTTON_DOWN) > 0) {
        if (ev.gbutton.button == SDL_GAMEPAD_BUTTON_START)
            skip = true;
    }
    SDL_FlushEvent(SDL_EVENT_GAMEPAD_AXIS_MOTION);
    SDL_FlushEvent(SDL_EVENT_GAMEPAD_SENSOR_UPDATE);
    SDL_FlushEvent(SDL_EVENT_GAMEPAD_TOUCHPAD_MOTION);

    // Trigger releases are axis events, so a trigger let go during the video is released here.
    const SDL_GamepadAxis trigger_axes[2] = {SDL_GAMEPAD_AXIS_LEFT_TRIGGER, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER};
    const bool was_down[2] = {g_lt_was_down, g_rt_was_down};
    for (int i = 0; i < 2; ++i) {
        bool down = false;
        for (auto* gp : g_gamepads) {
            if (gp && gamepad_get_axis(gp, trigger_axes[i]) > 0.5f)
                down = true;
        }
        if (was_down[i] && !down)
            handle_trigger_up(i);
    }
    return skip;
}

void gamepad_shutdown()
{
    if (!SDL_WasInit(SDL_INIT_GAMEPAD))
        return;
    gamepad_stop_rumble();
    gamepad_restore_led();
    disconnect_all_gamepads();
    SDL_QuitSubSystem(SDL_INIT_GAMEPAD);
}
