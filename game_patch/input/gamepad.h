#pragma once
#include <array>
#include <cstdint>
#include "rumble.h"

struct SDL_Gamepad;

// Input state is global, not per pad, so more pads would need per-pad state first.
inline constexpr int k_max_gamepads = 2;
SDL_Gamepad* gamepad_get_primary();
SDL_Gamepad* gamepad_get_last_active();      // the pad that last produced input, else the primary
bool         gamepad_any_open();
bool         gamepad_any_connected();        // also counts a controller that is plugged in but not open
// Closes and reopens the open controllers, or opens the connected ones when none is open. False
// when SDL's gamepad subsystem is not running.
bool         gamepad_reconnect();

void gamepad_apply_patch();
void gamepad_sdl_init();
void gamepad_shutdown();

void gamepad_rumble(uint16_t low_freq, uint16_t high_freq, uint32_t duration_ms, bool ignore_filter = false);
void gamepad_play_rumble(const RumbleEffect& effect, bool is_alt_fire = false);
void gamepad_stop_rumble();

void gamepad_do_frame();
bool gamepad_action_is_down(int action_idx);
bool gamepad_action_just_pressed(int action_idx);
// Polled while a video plays: true when Start was pressed.
bool gamepad_video_skip_requested();
void gamepad_draw_menu_toasts();
void consume_raw_gamepad_deltas(float& pitch_delta, float& yaw_delta);
void consume_vehicle_orbit_gamepad_deltas(float& pitch_delta, float& yaw_delta);
void flush_freelook_gamepad_deltas();

namespace rf { struct ControlConfig; struct Entity; }
enum class BindContextId : uint8_t;
void gamepad_apply_vehicle_driver_input(rf::Entity* vehicle);
bool gamepad_is_motionsensors_supported();
bool gamepad_is_trigger_rumble_supported();
bool gamepad_is_led_supported();
bool gamepad_is_touchpad_supported();
bool gamepad_has_dual_touchpads();
bool gamepad_touchpad_camera_available();
// The camera touchpad or stick is touched, or a grip when the grip sensor setting names one.
bool gamepad_is_gyro_touch_active();
bool gamepad_is_grip_held();
bool gamepad_has_capsense_grip();
bool gamepad_has_capsense_stick();

int         gamepad_get_button_for_action(int action_idx);  // -1 if unbound
int         gamepad_get_trigger_for_action(int action_idx); // 0=LT, 1=RT, -1 if unbound
const char* gamepad_get_action_bind_name(int action_idx);
const char* gamepad_get_scan_code_name(int scan_code);
const char* gamepad_get_start_button_name();
void        gamepad_reset_to_defaults();
std::array<int, 2> gamepad_default_action_codes(int action_idx); // -1 for an empty slot
int         gamepad_context_default_code(BindContextId context, int action_idx); // -1 if none
// Adds each context's default controller code where the context overrides neither controller slot.
// False until the Alpine actions are registered.
bool        gamepad_set_context_defaults(const rf::ControlConfig& controls);

// Controller input codes. They have their own namespace (pad_codes and the gamepad tables) and are
// never stored in ControlConfigItem::scan_codes or passed to the keyboard input path.
inline constexpr int CTRL_GAMEPAD_SCAN_BASE    = 0x59; // SDL button 0
inline constexpr int CTRL_GAMEPAD_LEFT_TRIGGER  = 0x73;
inline constexpr int CTRL_GAMEPAD_RIGHT_TRIGGER = 0x74;

// Menu-only and multiplayer-only actions have their own button tables.
bool gamepad_is_menu_only_action(int action_idx);
bool gamepad_is_multiplayer_action(int action_idx);

// Menu binding capture: after begin, the next button or trigger press is held instead of acting.
void gamepad_bind_capture_begin();
void gamepad_bind_capture_end();
bool gamepad_bind_capture_take(int& code); // true once per captured press

// Two controller inputs per action (slot 0 = BUTTON, 1 = ALT). Codes: CTRL_GAMEPAD_SCAN_BASE +
// button, or a trigger code.
int  gamepad_get_action_code(int action_idx, int slot); // -1 if unbound
// Binds the slot to the code (-1 unbinds). Returns the action that held the code in the same
// table and lost it, or -1. A reserved or out-of-range code changes nothing.
int  gamepad_bind_action(int action_idx, int slot, int code);
// Raw write of one slot, with no exclusivity: for the bind context layer, which resolves
// conflicts itself.
void gamepad_set_action_code(int action_idx, int slot, int code);
// False for START, GUIDE and anything that is not a controller code.
bool gamepad_is_bindable_code(int code);
// Unbinds every slot whose code an earlier action or slot in the same table already holds.
void gamepad_resolve_conflicts();

float gamepad_consume_menu_scroll(); // -1 (up) to 1 (down)
// Swipe distance on the scroll touchpad this frame, in wheel steps.
float gamepad_consume_touchpad_menu_scroll_steps();
