# Controller Support

Alpine Faction reads controllers through SDL3. Controller options are under Options > Input, and controller bindings are in Options > Bindings under the Controller tab. The matching console commands start with `cl_joy_` and `cl_gyro_` (see [Console commands](CONSOLE_COMMANDS.md)). The HUD prompt options are under Options > HUD (`ui_input_prompts`, `ui_gamepad_prompts`).

There is no aim assist, so gyro camera or mouse aiming is recommended for multiplayer. Damage rumble only plays in single player and when hosting.

## Steam Input

If Steam Input is enabled for the controller, including on a Steam Deck or Steam Controller, choose one of Steam's `Gamepad` templates for it. With Steam Input on, Alpine Faction only sees a controller that Steam presents as a gamepad.

Without Steam Client running, Steam Controllers are read directly, with partial support. On these, the right touchpad turns the camera view and moves the menu cursor, and the left touchpad handles menu scrolling (`cl_joy_swap_touchpads` swaps them). Gyro ratcheting can also use the joystick's Capacitive sensor and Grip sensors  (`cl_gyro_ratcheting`, `cl_gyro_grip_sensors`).

## Trigger rumble on Xbox controllers

On Windows, trigger rumble on Xbox controllers needs version 4 of the Microsoft GameInput redistributable. 
Without it the controller still works, but only the body motors rumble.

## Controller and mouse together

The controller and the keyboard and mouse can be used at the same time. Rumble only plays while the controller was the last input used, unless you turn off `Rumble only when using controller` (`cl_joy_rumble_when_primary 0`).

When Steam Input is enabled, Gyro and Trackpad can optionally output as Mouse movements. Set the mouse input model to Modern (`ms_scale 2`) and mouse sensitivity to 2.5 (`ms 2.5`). On the Steam Input Configuration page: set *Gyro/Flick Stick Angles to Mouse Pixels* to `6545px`, or use your preferred sensitivity scale from your own calculations (e.g., using the default `3.0` from id Tech/Source games, and set the pixel values to `5454px`).

A full turn on foot then takes 6545 mouse counts.

## Gyro menu cursor

On a controller with motion sensors, clicking the left stick in a menu turns the gyro cursor on or off (the right stick when `Swap sticks` is on). It starts off. `Gyro cursor sensitivity` (`cl_gyro_menu_cursor_sens`) sets its speed, and 0 disables it.
