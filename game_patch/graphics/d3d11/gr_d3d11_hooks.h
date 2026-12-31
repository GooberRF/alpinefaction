#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <vector>
#include "../../rf/gr/gr.h"
#include <common/gr_d3d11/gr_d3d11_weather.h>

namespace rf
{
    struct Entity;
    struct GRoom;
    struct MeshRenderParams;
    struct Particle;
    struct ParticleEmitter;
    struct Plane;
}

namespace alpine_lightmap
{
    struct ReadResult;
}

namespace gr::d3d11 {
    struct PlaneReflection;
    struct UiSdfDraw;

    // Cache the level's mesh lighting settings for the core (gr_d3d11_mesh.h) at level load
    void evaluate_mesh_lighting(const std::string& level_filename);
    void evaluate_pixel_light_overbright(const std::string& level_filename);
    void evaluate_alpha_test_threshold(const std::string& level_filename);
    void evaluate_underwater_fx(const std::string& level_filename);
    int underwater_fx_level();
    bool underwater_caustics_enabled();
    bool set_render_target(int bm_handle);
    // Uploads rf::gr::relevant_lights and the ambient light as they are now, for code that changed them outside
    // the renderer's own gather, and forgets the mesh bounds the gather set.
    void clear_mesh_lights();
    // Draws every outline the scene left pending, the portal-culled x-ray ones included, under whatever is drawn next
    // (fpgun, HUD, menus). Call it once the world is drawn: flip() discards what is still queued.
    void flush_scene_outlines();
    // While set, meshes draw with rf::gr::relevant_lights as they are instead of gathering the level's lights at
    // the mesh, for a mesh shown apart from the level such as a menu preview. Returns the previous setting.
    bool set_skip_mesh_light_gather(bool skip);
    // In the vertex lighting modes an entity's static mesh is drawn in its ambient color alone, so it needs the scale
    // and bias character meshes get.
    void apply_entity_static_mesh_ambient(const rf::Entity& ep, rf::MeshRenderParams& params);
    void invalidate_texture_cache();
    // Renderer's functions of the same names; no-ops without one
    void begin_mirror_pass(const rf::Plane& plane, const rf::Vector3& main_eye_pos);
    void end_mirror_pass();
    void set_plane_reflections(std::span<const PlaneReflection> reflections);
    // Renderer's functions of the same names; nothing happens without one
    void begin_probe_capture();
    void end_probe_capture();
    bool store_probe_face(int cube, int face, int bm_handle);
    void finish_probe_cube(int cube);
    void release_probe_cubes();
    int render_target_generation();
    void update_window_mode();
    void bitmap_float(int bitmap_handle, float x, float y, float w, float h,
                      float sx, float sy, float sw, float sh,
                      bool flip_x, bool flip_y, rf::gr::Mode mode);
    void poly_2d(int bitmap_handle, int nv, const rf::gr::Vertex* vertices, rf::gr::Mode mode);
    void update_texture_filtering();
    void texture_flush_non_user_cache();
    void set_pow2_tex_active(bool active);
    bool is_antialiasing_err();
    bool supports_sample_count(uint32_t sample_count);
    void flush_frame_buffers();
    void ui_sdf(const UiSdfDraw& draw, rf::gr::Mode mode);
    bool trigger_damage_vignette(unsigned dir_mask);
    // Frees a carved detail room's render cache; the room builds a new one when next drawn.
    void release_detail_room_render_cache(rf::GRoom* room);
    // Frees every terrain's textures, which the next render cache build creates again.
    void release_terrain_gpu();
    // Builds the liquid volume mask during the load instead of in the first frame.
    void build_liquid_volume_mask();
    // Replaces the Alpine Lightmaps atlas; false, with none held, when there is no renderer or the
    // upload fails.
    bool upload_af_lightmap_atlas(const alpine_lightmap::ReadResult& section, const std::vector<std::uint8_t>& blocks);
    void release_af_lightmap_atlas();
    bool af_lightmap_atlas_live();
    bool render_particle_emitter(rf::ParticleEmitter* emitter, float interp_dt, int* out_drawn, int* out_draws);
    bool batched_billboard(const rf::Vector3& pos, float angle, float radius, rf::gr::Mode mode);
    // Batches a particle drawn by its own room render item; false sends it down the stock path.
    bool batched_particle(const rf::Particle& particle);
    void flush_batched_quads();
    bool upload_weather_seeds(const std::vector<WeatherSeed>& seeds);
    // Writes cells [first, first + cells.size()) of a region's ceiling cache. A cache of a different
    // size is only replaced by a full upload. False when the GPU copy could not be written.
    bool update_weather_columns(int slot, int num_cells, int first, const std::vector<WeatherColumn>& cells);
    void release_weather_columns();
    // Draws one region's weather in place; false when it has to go through the CPU path instead.
    bool draw_weather(const WeatherDraw& draw);
}
