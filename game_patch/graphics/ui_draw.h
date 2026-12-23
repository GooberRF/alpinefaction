#pragma once

#include "../rf/gr/gr.h"

inline constexpr rf::gr::Mode ui_sdf_mode{
    rf::gr::TEXTURE_SOURCE_NONE,
    rf::gr::COLOR_SOURCE_VERTEX,
    rf::gr::ALPHA_SOURCE_VERTEX,
    rf::gr::ALPHA_BLEND_ALPHA,
    rf::gr::ZBUFFER_TYPE_NONE,
    rf::gr::FOG_NOT_ALLOWED,
};

// Coordinates are clip-relative screen pixels, like rf::gr::bitmap.

void ui_rounded_rect(float x, float y, float w, float h, float radius, rf::Color color);

// The border is drawn inside the rect's footprint.
void ui_rounded_rect_border(float x, float y, float w, float h, float radius, float thickness, rf::Color color);

void ui_aa_line(float x0, float y0, float x1, float y1, float width, rf::Color color);
