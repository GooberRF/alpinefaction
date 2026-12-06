#pragma once

#include <cstddef>
#include <vector>
#include "mfc_types.h"
#include "level.h"

// Mesh serialization (called from level.cpp injection points)
void mesh_serialize_chunk(CDedLevel& level, rf::File& file);
void mesh_deserialize_chunk(CDedLevel& level, rf::File& file, std::size_t chunk_len, int content_version);

// Mesh property dialog
void ShowMeshPropertiesDialog(DedMesh* mesh);
void ShowMeshPropertiesForSelection(CDedLevel* level);

// Mesh object lifecycle
// The mesh a Mesh object created from the object tree starts with.
inline constexpr const char* mesh_object_default_filename = "barrel.v3m";
DedMesh* PlaceNewMeshObject(const char* filename, const Vector3& pos, const Matrix3& orient);
DedMesh* CloneMeshObject(DedMesh* source, bool add_to_level = true);
void DeleteMeshObject(DedMesh* mesh);
void DestroyDedMesh(DedMesh* mesh);

// VMesh loading
struct EditorVMesh;
EditorVMesh* mesh_load_vmesh_file(const char* filename);
void mesh_load_vmesh(DedMesh* mesh);
void mesh_release_vmesh(DedMesh* mesh);

// Looping playback of a one-shot .rfa action. An animation's own ramp_in_time/ramp_out_time
// envelope is exactly zero at both ends of its span, and a zero weighted action is left out of
// the pose blend entirely, which leaves the bone at its bind transform. So a frame must never be
// drawn at either endpoint: advance first, and when that advance finishes the action, restart and
// step past the seam before the caller paints.
void mesh_play_v3c_action_looping(EditorVMesh* vmesh, int action_index);
bool mesh_v3c_action_finished(EditorVMesh* vmesh);

// Stock v3d/v3m/v3c parser overflow hardening
void apply_mesh_parser_hardening();

// A missing .vfx or .v3c loads as a null mesh, with null guards for the stock paths that then run
void apply_mesh_missing_file_patches();

// Animation preview pose fixes
void ApplyMeshAnimationPatches();

// Rendering (called from alpine_obj.cpp render hook)
void mesh_render(CDedLevel* level);

// vmesh_render with an orient already multiplied by `scale`, for static and character meshes (a .vfx draws as
// given; its part hook handles the scaled orient). Placement is exact, but with a scale other than 1 the Direct3D 8
// renderer picks LOD and lights from a moved position, so those are approximate there.
struct EditorRenderParams;
void vmesh_render_scaled(EditorVMesh* vm, const Vector3& pos, const Matrix3& orient, float scale,
                         const EditorRenderParams& params);

// The texture a v3d chunk draws: its loaded handle, else the one its material names, if that file exists; -1 for none.
struct EditorV3dMesh;
struct EditorVifMesh;
struct EditorVifChunk;
int vmesh_chunk_bitmap(const EditorV3dMesh& sub, const EditorVifMesh& vm, const EditorVifChunk& chunk);

// Handlers called from shared hook points in alpine_obj.cpp
DedMesh* mesh_click_pick(CDedLevel* level, float click_x, float click_y, float* out_dist_sq);
void mesh_pick(CDedLevel* level, int param1, int param2);
void mesh_tree_populate(EditorTreeCtrl* tree, int master_groups, CDedLevel* level);
void mesh_tree_add_object_type(EditorTreeCtrl* tree);
bool mesh_copy_object(DedObject* source);
void mesh_paste_objects(CDedLevel* level);
void mesh_clear_clipboard();
// Swaps the staged clones with `other`, so a duplicate can copy and paste with the user's clipboard set aside.
void mesh_swap_clipboard(std::vector<DedMesh*>& other);
void mesh_handle_delete_or_cut(DedObject* obj);
void mesh_ensure_uid(int& uid);
