#pragma once

#include "vtypes.h"
#include "textures.h"
#include <string>
#include <vector>
#include <common/atx/spec.h>

// Stock bitmap type
constexpr int EDITOR_BM_TYPE_TGA = 0x2;

// Editor-side bitmap format extensions
constexpr int EDITOR_BM_TYPE_STB = 0x12;
constexpr int EDITOR_BM_TYPE_DDS = 0x10;
constexpr int EDITOR_BM_TYPE_ATX = 0x11;

// Format constants matching the stock engine values
constexpr int EDITOR_BM_FORMAT_8888_ARGB = 7;
constexpr int EDITOR_BM_FORMAT_888_RGB = 6;

void install_editor_bitmap_loader_hooks();

// Parse an ATX file and return the list of texture filenames it references
std::vector<std::string> parse_atx_dependencies(const char* atx_filename);

// Returns the .atx sibling that supercedes a legacy texture name, or an empty string when
// there is none. .atx is first in the supercede chain, so an existing sibling always wins.
std::string find_atx_sibling(const char* requested_name);

// The [render] options of an ATX bitmap, null for any other bitmap or when it has none, without scrolling outside
// editor_texture_animation_begin. Valid until the next call.
const AtxSpec::Render* editor_atx_render_params(int bm_handle);

// ATX textures scroll and animate for the draws in between, if View > Animate Textures is on. End is true when an
// animated texture was drawn. The renderer keeps what it looked up for its last texture, so it has to be told to
// forget it around these.
void editor_texture_animation_begin();
bool editor_texture_animation_end();

// The bitmap to draw instead of an animated one, -1 for none: an ATX's current frame, or a VBM's first with View >
// Animate Textures off, as RED picks a VBM's frame itself.
int editor_animation_frame(int bm_handle);

// Re-reads an ATX bitmap's file. True when it can be read and its first frame is another file than the bitmap was
// loaded with, or no longer has its size, format or mip count.
bool editor_atx_first_frame_changed(const BitmapEntry& entry);

// Clear the editor's ATX preview cache. Safe to call from texture-reload paths to pick up
// edits to .atx files made on disk during a session.
void clear_editor_atx_previews();
