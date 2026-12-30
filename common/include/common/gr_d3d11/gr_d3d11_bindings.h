#pragma once

// What the shared Direct3D 11 core needs from the binary it is built into. Each binary's
// <gr_d3d11_engine.h> includes its engine and Alpine declarations, then this header, then an inline
// definition of every function below. Core files include <gr_d3d11_engine.h>, never this header.
//
// The core also uses, by name, the engine declarations in namespace rf (gr, bm, geometry, vmesh,
// vfx, particles, lights) and these Alpine types and helpers, which the shim provides:
//   AlpineTerrain, AlpineTerrainRoomRef, alpine_terrain::*, alpine_dir_light::*, TerrainDecorations, DecorationChunk,
//   DecorationMesh, DecorationFrameStats, GpuDecorationInstance, AlpineDirLight, GasRegionInfo,
//   SunLightState, AfLightmapFace, AfOverflowFace, AfLightmapConstants, AfTerrainChart,
//   the bm_* format helpers, extract_color_components, timer::get_i64.

#include <cstddef>
#include <cstdint>
#include <optional>
#include <source_location>
#include <string>
#include <vector>
#include <common/atx/spec.h>

namespace gr::d3d11::engine
{
    // Settings
    int colorblind_mode();
    float dynamic_light_ndotl();
    int picmip();
    // Effective for the current level, which may turn caustics or fog off; caustics imply underwater_fx() >= 1
    int underwater_fx();
    bool underwater_caustics();
    bool nearest_texture_filtering();
    bool anisotropic_filtering();
    uint32_t sample_count();
    bool precache_rooms();
    std::optional<uint32_t> thermal_entity_color_override();

    // Level
    rf::GSolid* level_solid();
    bool rfl_version_minimum(int version);
    rf::Color level_ambient_light();
    // The light scale a static mesh's custom ambient gets
    float static_mesh_light_scale();
    bool is_sky_fix_level();
    float fog_near_clip();
    float level_default_far_clip();
    float level_dry_far_clip();
    // The height the room's liquid surface is drawn at, which trails the liquid level while it is moving
    float liquid_surface_y(const rf::GRoom* room);
    // True with the height the surface is at while the room's liquid is moving and the renderer is to draw the
    // surface itself, because the engine's face is not rebuilt until the movement ends
    bool liquid_surface_moving(const rf::GRoom* room, float& out_y);
    // The highest the room's liquid surface can rise during the level, for what has to be ready before it does
    float liquid_max_surface_y(const rf::GRoom* room);

    struct DistanceFog
    {
        rf::Color color;
        float near_clip;
        // 0 when the level has no distance fog
        float far_clip;
    };
    DistanceFog level_distance_fog();

    // The room the view camera is in, null with no camera
    rf::GRoom* camera_room();
    // Zero with no camera
    rf::Vector3 camera_pos();

    // Null when the binary has no mover brushes
    rf::MoverBrush* mover_brush_list();

    SunLightState sun_state();
    const std::vector<GasRegionInfo>& gas_regions();
    const std::vector<AlpineDirLight>& dir_lights();
    uint32_t dir_light_generation();

    // Appends the lights in the scene, without the kinds the game or its settings leave out
    void scene_lights(std::vector<const rf::gr::Light*>& out);

    // Alpine lightmap atlas charts
    AfLightmapConstants af_lightmap_constants();
    int af_lightmap_synthesized_page_bm();
    bool af_lightmap_face_setup(rf::GSolid* solid, int surface_index, AfLightmapFace& out);
    void af_lightmap_face_texel(const AfLightmapFace& face, const rf::Vector3& pos, float& out_u, float& out_v);
    bool af_lightmap_overflow_face(const rf::GSolid* solid, const rf::GFace* face, AfOverflowFace& out);
    bool af_lightmap_overflow_texel(const AfOverflowFace& face, const rf::Vector3& pos, float& out_u, float& out_v);
    bool af_lightmap_terrain_chart(int terrain_index, AfTerrainChart& out);

    // Terrain and its decorations
    const std::vector<AlpineTerrain>& terrains();
    const AlpineTerrainRoomRef* terrain_find_room(const rf::GRoom* room);
    bool terrain_is_separate_chunk(const rf::GRoom* parent, const rf::GRoom* detail_room);
    alpine_terrain::GridView terrain_grid(const AlpineTerrain& terrain);
    alpine_terrain::FaceKind terrain_face_kind(const alpine_terrain::GridView& grid, const rf::GFace& face);
    bool decorations_active();
    std::vector<TerrainDecorations>& decorations();
    const DecorationChunk* decoration_chunk(const AlpineTerrainRoomRef& ref);
    const DecorationMesh& decoration_mesh(int slot);
    DecorationFrameStats& decoration_frame_stats();

    // Meshes
    bool character_meshes_fullbright();
    // Static (v3d) meshes drawn unlit, as character meshes are while character_meshes_fullbright is set
    bool static_meshes_fullbright();
    // The mesh ambient for a custom ambient (a lightmap colour 0..1)
    void mesh_blend_ambient(const float (&lightmap)[3], float (&out)[3]);
    // The sun's scale on a mesh lit by `ambient`, or by the level ambient when null
    float mesh_sun_scale(const float* ambient);
    bool is_monitor_screen_bitmap(int bm_handle);
    bool vehicle_tread_scroll_for_draw(int& config_out, float& u_out, float& v_out);
    bool vehicle_is_tread_bitmap(int bm_handle, int config_index);
    void vehicle_tread_resolve_mesh_bitmaps(int config_index, const void* mesh_key, const int* tex_handles,
                                            int num_tex_handles);

    // Bitmaps: what draws show instead of the bitmap, -1 for none (called per draw): an ATX live feed's render target
    // in the game, the current animation frame in the editor
    int substitute_bitmap(int bm_handle);
    // True when the bitmap's mip chain is to be built on the GPU
    bool bitmap_auto_mips(int bm_handle);
    // An ATX texture's [render] options, null for none (called per texture change)
    const AtxSpec::Render* texture_render_params(int bm_handle);

    // Detail textures. A draw's detail material is what automatic detail falls back to for a texture without a
    // material of its own.
    struct DetailTexture
    {
        int bm;
        float texels_per_repeat; // base texels one repeat of the detail texture spans
        float strength;
        float inv_mean;
    };
    enum class DetailDraw
    {
        level_face,
        liquid_surface,
        terrain,
        mesh,
        first_person_mesh,
        decoration,
    };
    bool detail_textures_enabled();
    int detail_material(DetailDraw draw, rf::gr::AlphaBlend blend, int bm_handle);
    std::optional<DetailTexture> detail_texture(int bm_handle, int detail_material);

    struct NormalMap
    {
        int bm; // -1: taken from the texture's own brightness
        float strength;
    };
    std::optional<NormalMap> normal_map(int bm_handle, int detail_material);

    struct GlowMap
    {
        int bm;
        // Scaled by the strength
        AtxSpec::Color color;
        AtxSpec::Color pulse_color;
        float pulse_speed; // pulses per second, 0 = steady
    };
    std::optional<GlowMap> glow_map(int bm_handle);

    struct SpecularMap
    {
        int bm; // -1: the texture shines evenly
        float strength;
        float gloss;
    };
    std::optional<SpecularMap> specular_map(int bm_handle);

    struct HeightMap
    {
        int bm;
        float scale; // depth of black, in repeats of the texture
    };
    std::optional<HeightMap> height_map(int bm_handle);

    // The plane a level face mirrors the scene in, -1 for a face that doesn't. Faces on one plane share its number,
    // which stays the plane's for the whole level.
    int reflection_plane(const rf::GFace& face);
    // How strongly a texture shows the mirror image, 0 = not
    float reflection_strength(int bm_handle);
    // The plane the room's liquid surface mirrors the scene in, -1 for none
    int liquid_reflection_plane(const rf::GRoom* room);

    // How a texture shows a reflection probe
    struct ProbeMaterial
    {
        float strength; // 0..1, seen straight on
        float metallic; // 0..1, how much the texture's color tints it
        float gloss;    // Blinn-Phong exponent, the lower the more blurred
    };
    std::optional<ProbeMaterial> probe_material(int bm_handle);

    // A cube map of the scene around pos, shown as if it all were on the box. Both are given along the box's axes.
    struct ReflectionProbe
    {
        int cube; // of ReflectionProbeRenderer
        rf::Matrix3 axes;
        rf::Vector3 pos;
        rf::Vector3 box_min;
        rf::Vector3 box_max;
        float fade; // 0..1

        bool operator==(const ReflectionProbe&) const = default;
    };
    // What the level itself shows in a room, or with object_pos an object that is there. nullopt for nothing. Asking is
    // what gets a probe captured, so only draws that show it may.
    std::optional<ReflectionProbe> reflection_probe(int room_uid, const std::optional<rf::Vector3>& object_pos);

    // Reads a whole packfile or loose file; false when it cannot be opened
    bool read_file(const char* filename, std::vector<std::byte>& out);
    [[noreturn]] void fatal_error(const std::string& text, const std::source_location& loc);
}
