#pragma once

// Client-side headlights for multiplayer vehicles, one shadow-casting spotlight per driven hull (Direct3D 11 renderer
// only). Derived from the hull's own pose and seats, so nothing is sent on the wire.

// Deletes every headlight, e.g. when a level closes or a demo seek jumps the hulls.
void vehicle_headlights_clear();
void vehicle_headlights_do_frame();
// Before a frame is rendered: moves the lights with the hulls, which the frame's simulation has moved.
void vehicle_headlights_follow_hulls();
void vehicle_headlights_install();
