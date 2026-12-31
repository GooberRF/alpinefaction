#pragma once

#include <cstddef>
#include <optional>
#include "../rf/math/matrix.h"
#include "../rf/math/vector.h"

namespace rf
{
    class File;
    struct GRoom;
}

// Rooms reflect in shiny materials: a room some draw asks for gets a cube map of its surroundings, captured one face a
// frame and shown as if it all were on the room's bounding box, or on the box of a probe the level's author placed
// (Direct3D 11 renderer only)

// How a texture shows a reflection probe
struct ProbeMaterial
{
    float strength; // 0..1, seen straight on
    float metallic; // 0..1, how much the texture's color tints it
    float gloss;    // Blinn-Phong exponent, the lower the more blurred
};

struct ProbeView
{
    int cube;
    rf::Matrix3 axes; // of the box. The rest is given along them.
    rf::Vector3 pos;
    rf::Vector3 box_min;
    rf::Vector3 box_max;
    float fade; // 0..1
};

// nullopt for a texture that shows none
std::optional<ProbeMaterial> reflection_probes_material(int bm_handle);
// The probe the level itself shows in a room, or with object_pos an object that is there. nullopt if there is none, or
// none yet, in which case it is captured if it can be.
std::optional<ProbeView> reflection_probes_request(int room_uid, const std::optional<rf::Vector3>& object_pos);

// Captures the next face that is due. Call between setting up the main view and drawing it.
void reflection_probes_do_frame();
// Call when what a normal room shows of the level changes: it and those next to it are captured again once changes stop
// for a moment.
void reflection_probes_room_changed(const rf::GRoom* room);
// Call for every crater.
void reflection_probes_notify_geomod(const rf::Vector3& pos, float radius);
// Forgets what every probe shows and how textures show them.
void reflection_probes_reset();
// Forgets the level's own probes too. Call before a level is loaded.
void reflection_probes_level_reset();
void reflection_probes_load_chunk(rf::File& file, std::size_t chunk_len);
// Checks the level's own probes, which takes too long for a frame if there are many. Call once a level is loaded.
void reflection_probes_level_init();
void reflection_probes_register_commands();
