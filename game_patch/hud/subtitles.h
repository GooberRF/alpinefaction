#pragma once

#include "../rf/math/vector.h"

void subtitles_on_sound_play(int handle, const rf::Vector3* pos);
// A cutscene streams one pre-mixed track, so its subtitles are timed against the start of playback.
void subtitles_cutscene_begin(const char* track);
// Repeat calls within one frame are ignored.
void subtitles_render();
void subtitles_reset();
void subtitles_apply_patches();
