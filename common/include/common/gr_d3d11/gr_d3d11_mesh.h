#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <unordered_map>
#include <vector>
#include <d3d11.h>
#include <common/ComPtr.h>
#include "gr_d3d11_light_grid.h"
#include "gr_d3d11_shader.h"
#include "gr_d3d11_transform.h"
#include <gr_d3d11_engine.h>

namespace gr::d3d11
{
    class StateManager;
    class RenderContext;
    class ShadowCasterPass;

    // Cached vertex lighting state for the current level, updated at level load.
    // Avoids per-frame string comparisons and hash lookups in hot render paths.
    extern bool g_level_vertex_lighting;

    inline bool level_uses_vertex_lighting()
    {
        return g_level_vertex_lighting;
    }

    // Cached pixel light overbright for the current level, updated at level load.
    // Per-level TBL override takes precedence over the global setting.
    extern float g_level_pixel_light_overbright;

    // Alpha test threshold for ZBUFFER_TYPE_FULL_ALPHA_TEST, updated at level load.
    // Stock D3D8 value is 16/255; default is 1/255 for better gradient rendering.
    extern float g_alpha_test_threshold;

    void on_character_fullbright_state_changed();
    void on_static_vertex_color_state_changed(rf::VifLodMesh* changed_lod_mesh = nullptr);

    void clear_entity_ambient_cache();

    // Whether a light of radius rad_2 at vec, or along a tube from vec to vec2, can reach a mesh's bounding sphere
    inline bool light_reaches_mesh(bool tube, const rf::Vector3& vec, const rf::Vector3& vec2, float rad_2,
                                   const rf::Vector3& pos, float mesh_radius)
    {
        float combined_radius = rad_2 + mesh_radius;
        float combined_sq = combined_radius * combined_radius;
        float dist_sq;
        if (tube) {
            rf::Vector3 seg = vec2 - vec;
            rf::Vector3 delta = pos - vec;
            float seg_len_sq = seg.len_sq();
            if (seg_len_sq > 0.0001f) {
                float t = delta.dot_prod(seg) / seg_len_sq;
                t = std::clamp(t, 0.0f, 1.0f);
                rf::Vector3 closest = vec + seg * t;
                dist_sq = (pos - closest).len_sq();
            } else {
                dist_sq = delta.len_sq();
            }
        } else {
            dist_sq = (vec - pos).len_sq();
        }
        return dist_sq <= combined_sq;
    }

    // Orders the `count` lights gathered for a GPU-lit mesh at `pos` so that the first max_point_lights are the ones
    // to upload, after dropping subtractive lights and lights that cannot reach it. Returns how many are kept.
    int prioritize_mesh_lights(rf::gr::Light** lights, int count, const rf::Vector3& pos, float mesh_radius);

    // Between these, mesh draws render as a ghost filled up to world Y fill_y
    void begin_ghost_fill(float fill_y, float alpha_ratio, const rf::Color* tint);
    void end_ghost_fill();

    // RAII guard: while one of these is alive, the mesh drawn by the stock render
    // function it wraps opts out of r_picmip
    class [[nodiscard]] ScopedPicmipSkipObject
    {
    public:
        ScopedPicmipSkipObject() noexcept { ++depth_; }
        ~ScopedPicmipSkipObject() noexcept { --depth_; }
        ScopedPicmipSkipObject(const ScopedPicmipSkipObject&) = delete;
        ScopedPicmipSkipObject& operator=(const ScopedPicmipSkipObject&) = delete;

        static bool active() noexcept { return depth_ > 0; }

    private:
        static inline int depth_ = 0;
    };

    // RAII guard: while one of these is alive, mesh draws multiply the overlay in each powerup_bitmaps slot of their
    // MeshRenderParams by the matching tint. A null tint leaves that slot as drawn.
    class [[nodiscard]] ScopedPowerupOverlayTints
    {
    public:
        using Tints = std::array<const rf::Color*, 2>;

        explicit ScopedPowerupOverlayTints(const Tints& tints) noexcept : prev_{tints_}
        {
            tints_ = &tints;
        }
        ~ScopedPowerupOverlayTints() noexcept { tints_ = prev_; }
        ScopedPowerupOverlayTints(const ScopedPowerupOverlayTints&) = delete;
        ScopedPowerupOverlayTints& operator=(const ScopedPowerupOverlayTints&) = delete;

        static const Tints* current() noexcept { return tints_; }

    private:
        const Tints* prev_;
        static inline const Tints* tints_ = nullptr;
    };

    // RAII guard: while one of these with a nonzero alpha is alive, mesh draws are covered by a flat, unlit film of
    // its colour, alpha-blended over the whole mesh after any powerup overlays.
    class [[nodiscard]] ScopedMeshFlash
    {
    public:
        explicit ScopedMeshFlash(const rf::Color& color) noexcept : prev_{color_}
        {
            color_ = color;
        }
        ~ScopedMeshFlash() noexcept { color_ = prev_; }
        ScopedMeshFlash(const ScopedMeshFlash&) = delete;
        ScopedMeshFlash& operator=(const ScopedMeshFlash&) = delete;

        static const rf::Color& current() noexcept { return color_; }

    private:
        rf::Color prev_;
        static inline rf::Color color_{0, 0, 0, 0};
    };

    struct BoundingBox
    {
        rf::Vector3 min{};
        rf::Vector3 max{};
        bool empty = true;

        void add(const rf::Vector3& p)
        {
            if (empty) {
                min = p;
                max = p;
                empty = false;
                return;
            }
            min = {std::min(min.x, p.x), std::min(min.y, p.y), std::min(min.z, p.z)};
            max = {std::max(max.x, p.x), std::max(max.y, p.y), std::max(max.z, p.z)};
        }
    };

    // Extent in a shadow map's normalized device space of the points that bound a caster's drawn geometry
    class ShadowCasterBounds
    {
    public:
        explicit ShadowCasterBounds(const GpuMatrix4x4& view_proj) : view_proj_{view_proj}
        {}

        void add(const rf::Vector3& world_pos);
        // The corners of a model-space box placed at pos/orient
        void add_box(const BoundingBox& box, const rf::Vector3& pos, const rf::Matrix3& orient);

        const BoundingBox& ndc() const
        {
            return ndc_;
        }

    private:
        GpuMatrix4x4 view_proj_;
        BoundingBox ndc_;
    };

    class BaseMeshRenderCache
    {
    public:
        struct Batch
        {
            Batch(int start_index, int num_indices, int base_vertex, int texture_index, rf::gr::Mode mode, bool double_sided, float self_illumination = 0.0f) :
                start_index{start_index}, num_indices{num_indices}, base_vertex{base_vertex},
                texture_index{texture_index}, mode{mode}, double_sided{double_sided},
                self_illumination{self_illumination}
            {}

            int start_index;
            int num_indices;
            int base_vertex = 0;
            int texture_index;
            rf::gr::Mode mode;
            bool double_sided = false;
            float self_illumination = 0.0f;
        };

        struct Mesh
        {
            std::vector<Batch> batches;
            std::size_t vertex_offset = 0;
            std::size_t vertex_count = 0;
        };

        virtual ~BaseMeshRenderCache() {}
        BaseMeshRenderCache(rf::VifLodMesh* lod_mesh) :
            lod_mesh_(lod_mesh)
        {}

        const std::vector<Batch>& get_batches(int lod_level) const
        {
            return meshes_[lod_level].batches;
        }

        // Self-illuminated chunks of `mesh`, LOD lod_level of this cache, from the stock CPU lighting's vertex colors
        void mark_fullbright_batches(int lod_level, const rf::VifMesh& mesh, const rf::ubyte* vertex_colors);

        const Mesh& get_mesh(int lod_level) const
        {
            return meshes_[lod_level];
        };

        std::size_t base_vertex_offset() const
        {
            return base_vertex_offset_;
        }

    protected:
        rf::VifLodMesh* lod_mesh_;
        std::vector<Mesh> meshes_;
        std::size_t base_vertex_offset_ = 0;
    };


    class BufferWrapper
    {
    public:
        BufferWrapper(unsigned initial_capacity, unsigned el_size, UINT bind_flag, ID3D11Device* device);
        void write(void* data, unsigned n, RenderContext& render_context);
        void reserve(unsigned n, RenderContext& render_context);

        void clear()
        {
            size_ = 0;
        }

        unsigned size() const
        {
            return size_;
        }

        ID3D11Buffer* buffer()
        {
            return buffer_;
        }

    private:
        ComPtr<ID3D11Buffer> buffer_;
        unsigned size_ = 0;
        UINT bind_flag_;
        unsigned capacity_;
        unsigned el_size_;

        void create_buffer(ID3D11Device* device);
    };

    class MeshRenderer
    {
    public:
        MeshRenderer(ComPtr<ID3D11Device> device, ShaderManager& shader_manager, StateManager& state_manager, RenderContext& render_context);
        ~MeshRenderer();
        void render_v3d_vif(rf::VifLodMesh *lod_mesh, int lod_index, const rf::Vector3& pos, const rf::Matrix3& orient, const rf::MeshRenderParams& params, PointLights point_lights, bool skip_ambient_cache = false);
        void render_character_vif(rf::VifLodMesh *lod_mesh, int lod_index, const rf::Vector3& pos, const rf::Matrix3& orient, const rf::CharacterInstance *ci, const rf::MeshRenderParams& params, PointLights point_lights, bool skip_ambient_cache = false);
        void clear_vif_cache(rf::VifLodMesh *lod_mesh);
        void page_in_v3d_mesh(rf::VifLodMesh* lod_mesh, rf::MeshMaterial* materials = nullptr, int num_materials = 0);
        void page_in_character_mesh(rf::VifLodMesh* lod_mesh);
        void flush_caches();
        void reset_static_vertex_color_tracking();

        bool has_cache(const rf::VifLodMesh* lod_mesh) const;
        void handle_static_vertex_color_state_change(rf::VifLodMesh* changed_lod_mesh, uint64_t generation);

        // Shadow rendering: draws mesh geometry with externally-set shaders (depth-only pass), and adds what it
        // drew to bounds
        void draw_shadow_v3d_mesh(rf::VifLodMesh* lod_mesh, const rf::Vector3& pos, const rf::Matrix3& orient,
                                  const VertexShaderAndLayout& shadow_vs, ID3D11DeviceContext* context,
                                  ShadowCasterBounds& bounds);
        void draw_shadow_character_mesh(rf::VifLodMesh* lod_mesh, const rf::Vector3& pos, const rf::Matrix3& orient,
                                        const rf::CharacterInstance* ci, const VertexShaderAndLayout& shadow_vs,
                                        ID3D11DeviceContext* context, ShadowCasterBounds& bounds);

        // Light shadows: draw a submesh of an object at pos/orient, or its character
        void draw_v3d_shadow_caster(rf::VifLodMesh* lod_mesh, const rf::Vector3& pos, const rf::Matrix3& orient,
                                    ShadowCasterPass& pass);
        void draw_character_shadow_caster(rf::VifLodMesh* lod_mesh, const rf::Vector3& pos, const rf::Matrix3& orient,
                                          const rf::CharacterInstance* ci, ShadowCasterPass& pass);

        // Outline support: prepare character mesh for drawing without actually rendering.
        // Sets up model transform, bone transforms, binds vertex/index buffers, and returns batches.
        const std::vector<BaseMeshRenderCache::Batch>* prepare_character_for_draw(
            rf::VifLodMesh* lod_mesh, int lod_index,
            const rf::Vector3& pos, const rf::Matrix3& orient,
            const rf::CharacterInstance* ci);

        // Outline support: prepare static (v3d) mesh for drawing without actually rendering.
        // Sets up model transform, binds vertex/index buffers, and returns batches.
        const std::vector<BaseMeshRenderCache::Batch>* prepare_v3d_for_draw(
            rf::VifLodMesh* lod_mesh, int lod_index,
            const rf::Vector3& pos, const rf::Matrix3& orient);

        // Pages in a static mesh and binds its vertex and index buffers, without a model transform.
        const std::vector<BaseMeshRenderCache::Batch>* bind_v3d_buffers(
            rf::VifLodMesh* lod_mesh, int lod_index, rf::MeshMaterial* materials = nullptr, int num_materials = 0);

    private:
        // Per-draw UV offset, applied only to batches drawn with the claiming hull's belt texture.
        struct UvScroll
        {
            bool active = false;
            int config = -1; // vehicle tread table row that claimed the draw
            float u = 0.0f;
            float v = 0.0f;
        };

        void draw_cached_mesh(rf::VifLodMesh *lod_mesh, BaseMeshRenderCache& render_cache, const rf::MeshRenderParams& params, int lod_index, PointLights point_lights, bool skip_ambient_cache, const UvScroll& uv_scroll);

        ComPtr<ID3D11Device> device_;
        RenderContext& render_context_;
        std::unordered_map<rf::VifLodMesh*, std::unique_ptr<BaseMeshRenderCache>> render_caches_;
        VertexShaderAndLayout standard_vertex_shader_;
        VertexShaderAndLayout character_vertex_shader_;
        ComPtr<ID3D11PixelShader> pixel_shader_;
        ComPtr<ID3D11PixelShader> pixel_shader_no_gas_;
        BufferWrapper v3d_vb_;
        BufferWrapper v3d_ib_;
        uint64_t last_static_vertex_color_generation_ = 0;
    };
}
