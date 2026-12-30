#pragma once

#include <cstddef>
#include <vector>
#include "mfc_types.h"
#include "level.h"

// Reflection probe serialization (called from level.cpp injection points and the .rfg group hooks)
void reflection_probe_serialize_chunk(CDedLevel& level, rf::File& file);
void reflection_probe_deserialize_chunk(CDedLevel& level, rf::File& file, std::size_t chunk_len);

// Reflection probe property dialog
void ShowReflectionProbePropertiesDialog(CDedLevel* level);

// Reflection probe object lifecycle
void PlaceNewReflectionProbeObject();
DedReflectionProbe* CloneReflectionProbeObject(DedReflectionProbe* source, bool add_to_level = true);

// Handlers called from shared hook points in alpine_obj.cpp
void reflection_probe_render(CDedLevel* level);
void reflection_probe_pick(CDedLevel* level, int param1, int param2);
DedReflectionProbe* reflection_probe_click_pick(CDedLevel* level, float click_x, float click_y);
void reflection_probe_tree_populate(EditorTreeCtrl* tree, int master_groups, CDedLevel* level);
void reflection_probe_tree_add_object_type(EditorTreeCtrl* tree);
bool reflection_probe_copy_object(DedObject* source);
void reflection_probe_paste_objects(CDedLevel* level);
void reflection_probe_clear_clipboard();
// Swaps the staged clones with `other`, so a duplicate can copy and paste with the user's clipboard set aside.
void reflection_probe_swap_clipboard(std::vector<DedReflectionProbe*>& other);
void reflection_probe_handle_delete_or_cut(DedObject* obj);
void reflection_probe_ensure_uid(int& uid);
