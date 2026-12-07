#pragma once

#include <vector>
#include "mfc_types.h"

struct BrushNode;
struct CDedLevel;
struct GSolid;
enum class BrushPanelShape : int;

// Alpine's shapes in the Brush panel's Shape list, after Wedge: Stairs, Arch and Pyramid. Their settings show in the
// panel in place of a stock shape's, and they build the panel's cookie cutter, so the outline at the brush cursor and
// Create Brush work for them as for the stock shapes. Their settings last until RED is closed.

// A shape's corners and faces in its own frame, centered on its bounds: X its width, Y its height, Z its depth (the
// Stairs climbing toward +Z, the Arch's vault at +Y, the Pyramid's top at +Y). Each face is a convex planar loop of
// corner indices, wound as the stock shape builders wind theirs (Newell's normal into the shape).
struct BrushPrimitiveMesh
{
    std::vector<Vector3> positions;
    std::vector<std::vector<int>> faces;
};

bool brush_primitive_shape(BrushPanelShape shape);

// The shape `size` large with the panel's other settings (the Stairs' steps or rise, the Arch's sides, the Pyramid's
// top), as Draw Brush makes it.
bool brush_primitive_mesh(BrushPanelShape shape, const Vector3& size, BrushPrimitiveMesh& mesh);
GSolid* brush_primitive_build(BrushPanelShape shape, const Vector3& size);

// With Collision ramp on, after `stairs` (Stairs `size` large, Solid) was inserted with its undo record: adds the
// ramp brush, selected, to the same undo step.
void brush_primitive_add_ramp(CDedLevel& level, BrushNode& stairs, const Vector3& size);

void ApplyBrushPrimitivesPatches();
