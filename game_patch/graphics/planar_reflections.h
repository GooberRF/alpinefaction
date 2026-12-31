#pragma once

#include <cstddef>

namespace rf
{
    class File;
    struct GFace;
    struct GRoom;
}

// Level faces with the Mirrored flag and liquid surfaces reflect the scene: before each main view the scene is drawn
// as seen from the eye's mirror image behind their plane, for the r_reflections planes of faces and the few of liquids
// that show most (Direct3D 11 renderer only)

void planar_reflections_apply_patch();
// Forgets the level's planes; its render caches have to be gone too.
void planar_reflections_level_reset();
// Reads which rooms' liquids reflect other than by their type.
void planar_reflections_load_liquid_chunk(rf::File& file, std::size_t chunk_len);
// Call when faces of the level solid were added, removed or moved to another room.
void planar_reflections_geometry_changed();
// Frees the render targets, which the next frame that needs some creates again.
void planar_reflections_release_targets();

// The number of the plane a level face reflects the scene in, -1 for a face that doesn't
int planar_reflections_plane(const rf::GFace& face);
// How strongly a texture shows the reflection, 0 = not
float planar_reflections_strength(int bm_handle);
// The number of the plane the room's liquid reflects the scene in, -1 for a room without one
int planar_reflections_liquid_plane(const rf::GRoom* room);
