#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <memory>
#include <unordered_map>
#include <vector>
#include <cstring>
#include <cassert>
#include <windows.h>
#include <common/ComPtr.h>
#include <xlog/xlog.h>
#include <gr_d3d11_engine.h>
#include <common/gr_d3d11/gr_d3d11_util.h>
#include <common/gr_d3d11/gr_d3d11_mesh.h>
#include <common/gr_d3d11/gr_d3d11_context.h>
#include <common/gr_d3d11/gr_d3d11_shader.h>
#include <common/gr_d3d11/gr_d3d11_shadow_caster.h>

namespace gr::d3d11
{
    bool g_level_vertex_lighting = false;

    namespace
    {
        struct GhostFillState
        {
            bool active = false;
            float fill_y = 0.0f;
            float alpha_ratio = 0.0f;
            bool has_tint = false;
            rf::Color tint{255, 255, 255, 255};
        };
        GhostFillState g_ghost_fill;

        // Bone matrices the character vertex shaders index; vertex bone indices are clamped below this
        constexpr int num_bone_matrices = 50;
    }

    void begin_ghost_fill(float fill_y, float alpha_ratio, const rf::Color* tint)
    {
        g_ghost_fill.active = true;
        g_ghost_fill.fill_y = fill_y;
        g_ghost_fill.alpha_ratio = alpha_ratio;
        g_ghost_fill.has_tint = tint != nullptr;
        if (tint) {
            g_ghost_fill.tint = *tint;
        }
    }

    void end_ghost_fill()
    {
        g_ghost_fill = GhostFillState{};
    }

    float g_level_pixel_light_overbright = 0.5f;
    float g_alpha_test_threshold = 1.0f / 255.0f;

    constexpr unsigned initial_vb_size = 6000;
    constexpr unsigned initial_ib_size = 10000;

    static uint64_t character_vertex_color_generation = 1;
    static uint64_t static_vertex_color_generation = 1;
    static std::vector<MeshRenderer*> mesh_renderers;

    // Per-entity cache of the last valid blended ambient (keyed by MeshRenderParams address).
    // When an entity walks over geometry without lightmaps (ambient_color = white),
    // the cached value is used instead of falling back to global ambient.
    static std::unordered_map<const rf::MeshRenderParams*, std::array<float, 3>> entity_ambient_cache;

    void clear_entity_ambient_cache()
    {
        entity_ambient_cache.clear();
    }

    struct PackedRgb
    {
        rf::ubyte red;
        rf::ubyte green;
        rf::ubyte blue;
    };

    struct VertexColorKey
    {
        const void* source;
        std::array<rf::ubyte, 3> sample;

        bool operator==(const VertexColorKey& other) const
        {
            return source == other.source && sample == other.sample;
        }
    };

    struct VertexColorKeyHasher
    {
        std::size_t operator()(const VertexColorKey& key) const noexcept
        {
            std::size_t hash = std::hash<const void*>{}(key.source);
            std::uint32_t packed_sample = static_cast<std::uint32_t>(key.sample[0])
                | (static_cast<std::uint32_t>(key.sample[1]) << 8)
                | (static_cast<std::uint32_t>(key.sample[2]) << 16);
            return hash ^ (static_cast<std::size_t>(packed_sample) << 1);
        }
    };

    // Character generation helpers
    static uint64_t current_character_vertex_color_generation()
    {
        return character_vertex_color_generation;
    }

    void on_character_fullbright_state_changed()
    {
        ++character_vertex_color_generation;
    }

    // Static-mesh generation helpers
    static uint64_t current_static_vertex_color_generation()
    {
        return static_vertex_color_generation;
    }

    void on_static_vertex_color_state_changed(rf::VifLodMesh* changed_lod_mesh)
    {
        // Vertex color changes invalidate cached vertex color batches
        // bump generation to append new vertex color data to shared buffer
        const auto generation = ++static_vertex_color_generation;

        xlog::debug("D3D11 static vertex colors: bumped generation to {} for {} ({} renderer(s))",
            generation,
            changed_lod_mesh ? "targeted mesh" : "all meshes",
            mesh_renderers.size());

        // If this happens frequently (like rapid Switch_Model use), bumping this generation causes us
        // to keep appending new vertex color data to the shared buffers until we run out of memory.
        // Let each renderer rewind its caches once per generation bump to avoid.
        // Note this uses uint64 for total safety and because there's no real cost to doing so,
        // realistically this will never come remotely close to needing a uint64.
        for (auto* renderer : mesh_renderers) {
            renderer->handle_static_vertex_color_state_change(changed_lod_mesh, generation);
        }
    }

    static bool is_vif_chunk_double_sided(const rf::VifChunk& chunk)
    {
        for (int face_index = 0; face_index < chunk.num_faces; ++face_index) {
            auto& face = chunk.faces[face_index];
            // If any face belonging to a chunk is not double sided mark the chunk as not double sided and
            // duplicate individual faces that have double sided flag
            if (!(face.flags & rf::VIF_FACE_DOUBLE_SIDED)) {
                return false;
            }
        }
        return true;
    }

    class MeshRenderCache : public BaseMeshRenderCache
    {
    public:
        MeshRenderCache(rf::VifLodMesh* lod_mesh, BufferWrapper& vertex_buffer, BufferWrapper& index_buffer, RenderContext& render_context,
            rf::MeshMaterial* materials = nullptr, int num_materials = 0);

        const std::vector<GpuVertex>& vertices() const
        {
            return vertices_;
        }

        const std::vector<BaseMeshRenderCache::Batch>& get_or_create_vertex_color_batches(
            int lod_index,
            const void* source,
            const std::array<rf::ubyte, 3>& sample,
            const PackedRgb* vertex_colors,
            BufferWrapper& vertex_buffer,
            RenderContext& render_context);

        // Model-space box of the LOD 0 vertices, the geometry the shadow pass draws
        const BoundingBox& lod0_box() const
        {
            return lod0_box_;
        }

    private:
        struct VertexColorVariant
        {
            std::vector<BaseMeshRenderCache::Batch> batches;
        };

        std::vector<GpuVertex> vertices_;
        BoundingBox lod0_box_;

        // Per-LOD map of vertex-color variants
        std::vector<std::unordered_map<VertexColorKey, VertexColorVariant, VertexColorKeyHasher>> vertex_color_batches_;

        // Per-LOD generation tracking for static vertex colors
        std::vector<uint64_t> last_vertex_color_generations_;
    };

    MeshRenderCache::MeshRenderCache(
        rf::VifLodMesh* lod_mesh,
        BufferWrapper& vertex_buffer,
        BufferWrapper& index_buffer,
        RenderContext& render_context,
        rf::MeshMaterial* materials,
        int num_materials
    ) :
        BaseMeshRenderCache(lod_mesh),
        vertex_color_batches_(lod_mesh->num_levels),
        last_vertex_color_generations_(lod_mesh->num_levels, 0)
    {
        std::size_t num_verts = 0;
        std::size_t num_inds = 0;
        base_vertex_offset_ = vertex_buffer.size();
        for (int lod_index = 0; lod_index < lod_mesh->num_levels; ++lod_index) {
            rf::VifMesh* mesh = lod_mesh->meshes[lod_index];
            for (int chunk_index = 0; chunk_index < mesh->num_chunks; ++chunk_index) {
                rf::VifChunk& chunk = mesh->chunks[chunk_index];
                num_verts += chunk.num_vecs;
                // Note: we may reserve too little if mesh uses double sided faces but it is fine
                num_inds += chunk.num_faces * 3;
            }
        }

        std::vector<GpuVertex> gpu_verts;
        std::vector<rf::ushort> gpu_inds;
        gpu_verts.reserve(num_verts);
        gpu_inds.reserve(num_inds);
        meshes_.resize(lod_mesh->num_levels);

        for (int lod_index = 0; lod_index < lod_mesh->num_levels; ++lod_index) {
            rf::VifMesh* mesh = lod_mesh->meshes[lod_index];
            meshes_[lod_index].batches.reserve(mesh->num_chunks);
            meshes_[lod_index].vertex_offset = gpu_verts.size();
            for (int chunk_index = 0; chunk_index < mesh->num_chunks; ++chunk_index) {
                rf::VifChunk& chunk = mesh->chunks[chunk_index];
                std::size_t start_index = gpu_inds.size();
                std::size_t base_vertex = vertex_buffer.size() + gpu_verts.size();
                bool double_sided = is_vif_chunk_double_sided(chunk);

                for (int vert_index = 0; vert_index < chunk.num_vecs; ++vert_index) {
                    GpuVertex& gpu_vert = gpu_verts.emplace_back();
                    gpu_vert.x = chunk.vecs[vert_index].x;
                    gpu_vert.y = chunk.vecs[vert_index].y;
                    gpu_vert.z = chunk.vecs[vert_index].z;
                    gpu_vert.norm = {
                        chunk.norms[vert_index].x,
                        chunk.norms[vert_index].y,
                        chunk.norms[vert_index].z,
                    };
                    gpu_vert.diffuse = 0xFFFFFFFF;
                    gpu_vert.u0 = chunk.uvs[vert_index].x;
                    gpu_vert.v0 = chunk.uvs[vert_index].y;
                    gpu_vert.u0_pan_speed = 0.0f;
                    gpu_vert.v0_pan_speed = 0.0f;
                    gpu_vert.u1 = 0.0f;
                    gpu_vert.v1 = 0.0f;
                    gpu_vert.lm_chart = -1.0f;
                }
                for (int face_index = 0; face_index < chunk.num_faces; ++face_index) {
                    auto& face = chunk.faces[face_index];
                    gpu_inds.emplace_back(face.vindex1);
                    gpu_inds.emplace_back(face.vindex2);
                    gpu_inds.emplace_back(face.vindex3);
                    if ((face.flags & rf::VIF_FACE_DOUBLE_SIDED) && !double_sided) {
                        gpu_inds.emplace_back(face.vindex1);
                        gpu_inds.emplace_back(face.vindex3);
                        gpu_inds.emplace_back(face.vindex2);
                    }
                }

                int num_indices = static_cast<int>(gpu_inds.size() - start_index);
                // Read self-illumination from MeshMaterial (0xC8 bytes each).
                // self_illumination is a float* at offset 0xBC; null means no self-illumination.
                float si = 0.0f;
                if (materials && num_materials > 0 && chunk.texture_idx >= 0 && chunk.texture_idx < 7) {
                    int mat_idx = mesh->tex_ids[chunk.texture_idx];
                    if (mat_idx >= 0 && mat_idx < num_materials) {
                        if (materials[mat_idx].self_illumination) {
                            float si_val = materials[mat_idx].self_illumination[0];
                            if (si_val > 0.0f) {
                                si = std::min(si_val, 1.0f);
                            }
                        }
                    }
                }
                meshes_[lod_index].batches.emplace_back(
                    index_buffer.size() + start_index, num_indices, base_vertex,
                    chunk.texture_idx, chunk.mode, double_sided, si);
            }
            meshes_[lod_index].vertex_count = gpu_verts.size() - meshes_[lod_index].vertex_offset;
        }
        xlog::debug("Creating mesh geometry buffers: verts {} inds {}", gpu_verts.size(), gpu_inds.size());

        vertices_ = std::move(gpu_verts);
        if (!meshes_.empty()) {
            for (std::size_t i = 0; i < meshes_[0].vertex_count; ++i) {
                const GpuVertex& v = vertices_[meshes_[0].vertex_offset + i];
                // The GPU never rasterizes a non-finite vertex
                if (std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z)) {
                    lod0_box_.add({v.x, v.y, v.z});
                }
            }
        }
        vertex_buffer.write(vertices_.data(), static_cast<unsigned>(vertices_.size()), render_context);
        index_buffer.write(gpu_inds.data(), static_cast<unsigned>(gpu_inds.size()), render_context);
    }

    const std::vector<BaseMeshRenderCache::Batch>& MeshRenderCache::get_or_create_vertex_color_batches(
        int lod_index,
        const void* source,
        const std::array<rf::ubyte, 3>& sample,
        const PackedRgb* vertex_colors,
        BufferWrapper& vertex_buffer,
        RenderContext& render_context)
    {
        const auto& mesh = get_mesh(lod_index);
        if (mesh.vertex_count == 0) {
            return mesh.batches;
        }

        VertexColorKey key{source, sample};
        auto& variants = vertex_color_batches_[lod_index];

        // Invalidate cached variants for this LOD if the static vertex-color generation has changed
        const auto generation = current_static_vertex_color_generation();
        auto& last_gen = last_vertex_color_generations_[lod_index];
        if (last_gen != generation) {
            variants.clear();
            last_gen = generation;
        }

        auto it = variants.find(key);
        if (it != variants.end()) {
            return it->second.batches;
        }

        // Build a new vertex-color variant for this LOD
        auto start_it = vertices_.begin() + mesh.vertex_offset;
        auto end_it = start_it + mesh.vertex_count;
        std::vector<GpuVertex> updated_vertices(start_it, end_it);

        for (std::size_t i = 0; i < mesh.vertex_count; ++i) {
            const auto& rgb = vertex_colors[i];
            rf::Color color{rgb.red, rgb.green, rgb.blue, 255};
            updated_vertices[i].diffuse = pack_color(color);
        }

        std::size_t vertex_offset = vertex_buffer.size();
        vertex_buffer.write(updated_vertices.data(), static_cast<unsigned>(updated_vertices.size()), render_context);

        auto batches = mesh.batches;

        const std::size_t old_first_vertex = base_vertex_offset_ + mesh.vertex_offset;
        const std::size_t new_first_vertex = vertex_offset;
        const int base_delta = static_cast<int>(new_first_vertex - old_first_vertex);

        for (auto& batch : batches) {
            batch.base_vertex += base_delta;
        }

        return variants
            .emplace(key, VertexColorVariant{std::move(batches)})
            .first->second.batches;
    }

    struct alignas(16) BoneTransformsBufferData
    {
        GpuMatrix4x3 matrices[num_bone_matrices];
    };

    class BoneTransformsBuffer
    {
    public:
        BoneTransformsBuffer(ID3D11Device* device);
        void update(const rf::CharacterInstance* ci, ID3D11DeviceContext* device_context);

        operator ID3D11Buffer*() const
        {
            return buffer_;
        }

    private:
        ComPtr<ID3D11Buffer> buffer_;
    };

    BoneTransformsBuffer::BoneTransformsBuffer(ID3D11Device* device)
    {
        CD3D11_BUFFER_DESC buffer_desc{
            sizeof(BoneTransformsBufferData),
            D3D11_BIND_CONSTANT_BUFFER,
            D3D11_USAGE_DYNAMIC,
            D3D11_CPU_ACCESS_WRITE,
        };
        DF_GR_D3D11_CHECK_HR(
            device->CreateBuffer(&buffer_desc, nullptr, &buffer_)
        );
    }

    static inline GpuMatrix4x3 convert_bone_matrix(const rf::Matrix43& mat)
    {
        return {{
            {mat.orient.rvec.x, mat.orient.uvec.x, mat.orient.fvec.x, mat.origin.x},
            {mat.orient.rvec.y, mat.orient.uvec.y, mat.orient.fvec.y, mat.origin.y},
            {mat.orient.rvec.z, mat.orient.uvec.z, mat.orient.fvec.z, mat.origin.z},
        }};
    }

    void BoneTransformsBuffer::update(const rf::CharacterInstance* ci, ID3D11DeviceContext* device_context)
    {
        // Note: if some matrices that are unused by skeleton are referenced by vertices and not get initialized
        //       bad things can happen even if weight is zero (e.g. in case of NaNs)
        BoneTransformsBufferData data{};

        for (int i = 0; i < ci->base_character->num_bones; ++i) {
            const rf::Matrix43& bone_mat = ci->bone_transforms_final[i];
            data.matrices[i] = convert_bone_matrix(bone_mat);
        }

        D3D11_MAPPED_SUBRESOURCE mapped_subres;
        DF_GR_D3D11_CHECK_HR(
            device_context->Map(buffer_, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped_subres)
        );
        std::memcpy(mapped_subres.pData, &data, sizeof(data));
        device_context->Unmap(buffer_, 0);
    }


    class CharacterMeshRenderCache : public BaseMeshRenderCache
    {
    public:
        CharacterMeshRenderCache(rf::VifLodMesh* lod_mesh, ID3D11Device* device);

        void bind_buffers(RenderContext& render_context, bool morphed)
        {
            render_context.bind_vs_cbuffer(3, bone_transforms_buffer_);

            ID3D11Buffer* vertex_buffer_0 = morphed ? morphed_vertex_buffer_0_ : vertex_buffer_0_;
            render_context.set_vertex_buffer(vertex_buffer_0, sizeof(GpuCharacterVertex0), 0);
            render_context.set_vertex_buffer(vertex_buffer_1_, sizeof(GpuCharacterVertex1), 1);
            render_context.set_index_buffer(index_buffer_);
        }

        void update_bone_transforms_buffer(const rf::CharacterInstance* ci, RenderContext& render_context)
        {
            bone_transforms_buffer_.update(ci, render_context.device_context());
        }

        void update_morphed_vertices_buffer(rf::Skeleton* skeleton, int time, RenderContext& render_context);

        const std::vector<GpuCharacterVertex1>& vertices() const
        {
            return vertices_;
        }

        ID3D11Buffer* get_or_create_vertex_color_buffer(
            int lod_index,
            const void* source,
            const std::array<rf::ubyte, 3>& sample,
            const PackedRgb* vertex_colors,
            uint64_t generation,
            ID3D11Device* device);

        bool missing_vertex_colors_logged(int lod_index) const
        {
            return missing_vertex_colors_logged_[lod_index];
        }

        void mark_missing_vertex_colors_logged(int lod_index) const
        {
            missing_vertex_colors_logged_[lod_index] = true;
        }

        ID3D11Buffer* vertex_buffer_1() const
        {
            return vertex_buffer_1_;
        }

        void add_shadow_bounds(const rf::CharacterInstance* ci, const rf::Vector3& pos, const rf::Matrix3& orient,
                               ShadowCasterBounds& bounds) const;

    private:
        ComPtr<ID3D11Buffer> vertex_buffer_0_;
        ComPtr<ID3D11Buffer> vertex_buffer_1_;
        ComPtr<ID3D11Buffer> morphed_vertex_buffer_0_;
        ComPtr<ID3D11Buffer> index_buffer_;
        BoneTransformsBuffer bone_transforms_buffer_;
        std::vector<GpuCharacterVertex1> vertices_;
        // Model-space box of the LOD 0 vertices each bone has nonzero weight on, the geometry the shadow pass draws
        std::array<BoundingBox, num_bone_matrices> bone_boxes_;
        // Largest weight sum of those vertices, scaled as character_vs scales a skinned position
        float max_weight_scale_ = 0.0f;
        mutable std::vector<bool> missing_vertex_colors_logged_;
        std::vector<std::unordered_map<VertexColorKey, ComPtr<ID3D11Buffer>, VertexColorKeyHasher>> vertex_color_buffers_;
        mutable std::vector<uint64_t> last_vertex_color_generations_;
    };

    CharacterMeshRenderCache::CharacterMeshRenderCache(rf::VifLodMesh* lod_mesh, ID3D11Device* device) :
        BaseMeshRenderCache(lod_mesh), bone_transforms_buffer_{device},
        missing_vertex_colors_logged_(lod_mesh->num_levels, false),
        vertex_color_buffers_(lod_mesh->num_levels),
        last_vertex_color_generations_(lod_mesh->num_levels, 0)
    {
        std::size_t num_verts = 0;
        std::size_t num_inds = 0;
        for (int lod_index = 0; lod_index < lod_mesh->num_levels; ++lod_index) {
            rf::VifMesh* mesh = lod_mesh->meshes[lod_index];
            for (int chunk_index = 0; chunk_index < mesh->num_chunks; ++chunk_index) {
                rf::VifChunk& chunk = mesh->chunks[chunk_index];
                num_verts += chunk.num_vecs;
                // Note: we may reserve too little if mesh uses double sided faces but it is fine
                num_inds += chunk.num_faces * 3;
            }
        }

        std::vector<GpuCharacterVertex0> gpu_verts_0;
        std::vector<GpuCharacterVertex1> gpu_verts_1;
        std::vector<rf::ushort> gpu_inds;
        gpu_verts_0.reserve(num_verts);
        gpu_verts_1.reserve(num_verts);
        gpu_inds.reserve(num_inds);
        meshes_.resize(lod_mesh->num_levels);

        for (int lod_index = 0; lod_index < lod_mesh->num_levels; ++lod_index) {
            rf::VifMesh* mesh = lod_mesh->meshes[lod_index];
            meshes_[lod_index].batches.reserve(mesh->num_chunks);
            meshes_[lod_index].vertex_offset = gpu_verts_1.size();

            for (int chunk_index = 0; chunk_index < mesh->num_chunks; ++chunk_index) {
                rf::VifChunk& chunk = mesh->chunks[chunk_index];

                std::size_t start_index = gpu_inds.size();
                std::size_t base_vertex = gpu_verts_0.size();
                bool double_sided = is_vif_chunk_double_sided(chunk);

                for (int vert_index = 0; vert_index < chunk.num_vecs; ++vert_index) {
                    int pos_vert_index = vert_index;
                    int pos_vert_offset = chunk.same_vertex_offsets[vert_index];
                    // Clamp the file-supplied back-reference so vert_index - offset can't go negative.
                    if (pos_vert_offset > 0 && pos_vert_offset <= vert_index) {
                        pos_vert_index -= pos_vert_offset;
                    }
                    GpuCharacterVertex0& gpu_vert_0 = gpu_verts_0.emplace_back();
                    GpuCharacterVertex1& gpu_vert_1 = gpu_verts_1.emplace_back();
                    gpu_vert_0.x = chunk.vecs[pos_vert_index].x;
                    gpu_vert_0.y = chunk.vecs[pos_vert_index].y;
                    gpu_vert_0.z = chunk.vecs[pos_vert_index].z;
                    gpu_vert_1.norm = {
                        chunk.norms[pos_vert_index].x,
                        chunk.norms[pos_vert_index].y,
                        chunk.norms[pos_vert_index].z,
                    };
                    gpu_vert_1.diffuse = 0xFFFFFFFF;
                    gpu_vert_1.u0 = chunk.uvs[vert_index].x;
                    gpu_vert_1.v0 = chunk.uvs[vert_index].y;
                    if (chunk.wi) {
                        for (int i = 0; i < 4; ++i) {
                            gpu_vert_1.weights[i] = chunk.wi[pos_vert_index].weights[i];
                            gpu_vert_1.indices[i] = chunk.wi[pos_vert_index].indices[i];
                            if (gpu_vert_1.indices[i] >= num_bone_matrices) {
                                gpu_vert_1.indices[i] = num_bone_matrices - 1;
                            }
                        }
                    }
                }
                for (int face_index = 0; face_index < chunk.num_faces; ++face_index) {
                    auto& face = chunk.faces[face_index];
                    gpu_inds.emplace_back(face.vindex1);
                    gpu_inds.emplace_back(face.vindex2);
                    gpu_inds.emplace_back(face.vindex3);
                    if ((face.flags & rf::VIF_FACE_DOUBLE_SIDED) && !double_sided) {
                        gpu_inds.emplace_back(face.vindex1);
                        gpu_inds.emplace_back(face.vindex3);
                        gpu_inds.emplace_back(face.vindex2);
                    }
                }

                int num_indices = gpu_inds.size() - start_index;
                meshes_[lod_index].batches.emplace_back(
                    start_index, num_indices, base_vertex,
                    chunk.texture_idx, chunk.mode, double_sided);
            }
            meshes_[lod_index].vertex_count = gpu_verts_1.size() - meshes_[lod_index].vertex_offset;
        }
        xlog::debug("Creating mesh render buffer - verts {} inds {}", gpu_verts_0.size(), gpu_inds.size());

        if (!meshes_.empty()) {
            for (std::size_t i = 0; i < meshes_[0].vertex_count; ++i) {
                const std::size_t vi = meshes_[0].vertex_offset + i;
                const rf::Vector3 p{gpu_verts_0[vi].x, gpu_verts_0[vi].y, gpu_verts_0[vi].z};
                if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) {
                    continue;
                }
                int weight_sum = 0;
                for (int k = 0; k < 4; ++k) {
                    if (gpu_verts_1[vi].weights[k] != 0) {
                        weight_sum += gpu_verts_1[vi].weights[k];
                        bone_boxes_[gpu_verts_1[vi].indices[k]].add(p);
                    }
                }
                max_weight_scale_ = std::max(max_weight_scale_, weight_sum / 256.0f);
            }
        }

        vertices_ = std::move(gpu_verts_1);

        // clamp to at least 1 byte to avoid D3D11 error when creating empty buffers (should never happen under normal circumstances anyway)
        const UINT vb0_byte_width = std::max<UINT>(1u, static_cast<UINT>(sizeof(gpu_verts_0[0]) * gpu_verts_0.size()));
        const UINT vb1_byte_width = std::max<UINT>(1u, static_cast<UINT>(sizeof(GpuCharacterVertex1) * vertices_.size()));
        const UINT ib_byte_width = std::max<UINT>(1u, static_cast<UINT>(sizeof(gpu_inds[0]) * gpu_inds.size()));

        CD3D11_BUFFER_DESC vb_0_desc{
            vb0_byte_width,
            D3D11_BIND_VERTEX_BUFFER,
            D3D11_USAGE_IMMUTABLE,
        };
        D3D11_SUBRESOURCE_DATA vb_0_subres_data{gpu_verts_0.data(), 0, 0};
        DF_GR_D3D11_CHECK_HR(
            device->CreateBuffer(&vb_0_desc, &vb_0_subres_data, &vertex_buffer_0_)
        );

        CD3D11_BUFFER_DESC vb_1_desc{
            vb1_byte_width,
            D3D11_BIND_VERTEX_BUFFER,
            D3D11_USAGE_DEFAULT,
        };
        D3D11_SUBRESOURCE_DATA vb_1_subres_data{vertices_.data(), 0, 0};
        DF_GR_D3D11_CHECK_HR(
            device->CreateBuffer(&vb_1_desc, &vb_1_subres_data, &vertex_buffer_1_)
        );

        CD3D11_BUFFER_DESC ib_desc{
            ib_byte_width,
            D3D11_BIND_INDEX_BUFFER,
            D3D11_USAGE_IMMUTABLE,
        };
        D3D11_SUBRESOURCE_DATA ib_subres_data{gpu_inds.data(), 0, 0};
        DF_GR_D3D11_CHECK_HR(
            device->CreateBuffer(&ib_desc, &ib_subres_data, &index_buffer_)
        );
    }

    ID3D11Buffer* CharacterMeshRenderCache::get_or_create_vertex_color_buffer(
        int lod_index,
        const void* source,
        const std::array<rf::ubyte, 3>& sample,
        const PackedRgb* vertex_colors,
        uint64_t generation,
        ID3D11Device* device)
    {
        auto& variants = vertex_color_buffers_[lod_index];
        if (last_vertex_color_generations_[lod_index] != generation) {
            variants.clear();
            last_vertex_color_generations_[lod_index] = generation;
        }

        VertexColorKey key{source, sample};
        auto it = variants.find(key);
        if (it != variants.end()) {
            return it->second.get();
        }

        const auto& mesh = get_mesh(lod_index);
        if (mesh.vertex_count == 0) {
            return vertex_buffer_1_;
        }

        auto updated_vertices = vertices_;
        auto start_it = updated_vertices.begin() + mesh.vertex_offset;
        for (std::size_t i = 0; i < mesh.vertex_count; ++i) {
            const auto& rgb = vertex_colors[i];
            rf::Color color{rgb.red, rgb.green, rgb.blue, 255};
            start_it[i].diffuse = pack_color(color);
        }

        const UINT vb1_byte_width = std::max<UINT>(1u, static_cast<UINT>(sizeof(GpuCharacterVertex1) * updated_vertices.size()));

        CD3D11_BUFFER_DESC vb_desc{
            vb1_byte_width,
            D3D11_BIND_VERTEX_BUFFER,
            D3D11_USAGE_DEFAULT,
        };

        D3D11_SUBRESOURCE_DATA vb_subres_data{updated_vertices.data(), 0, 0};
        ComPtr<ID3D11Buffer> vertex_buffer;
        DF_GR_D3D11_CHECK_HR(
            device->CreateBuffer(&vb_desc, &vb_subres_data, &vertex_buffer)
        );

        return variants.emplace(key, std::move(vertex_buffer)).first->second.get();
    }

    void CharacterMeshRenderCache::update_morphed_vertices_buffer(rf::Skeleton* skeleton, int time, RenderContext& render_context)
    {
        rf::VifMesh* mesh = lod_mesh_->meshes[0];
        if (!morphed_vertex_buffer_0_) {
            int num_verts = 0;
            for (int chunk_index = 0; chunk_index < mesh->num_chunks; ++chunk_index) {
                rf::VifChunk& chunk = mesh->chunks[chunk_index];
                num_verts += chunk.num_vecs;
            }

            const UINT morphed_byte_width =
                std::max<UINT>(1u, static_cast<UINT>(sizeof(GpuCharacterVertex0) * std::max(0, num_verts)));

            CD3D11_BUFFER_DESC morphed_vb_0_desc{
                morphed_byte_width,
                D3D11_BIND_VERTEX_BUFFER,
                D3D11_USAGE_DYNAMIC,
                D3D11_CPU_ACCESS_WRITE,
            };
            DF_GR_D3D11_CHECK_HR(
                render_context.device()->CreateBuffer(&morphed_vb_0_desc, nullptr, &morphed_vertex_buffer_0_)
            );
        }

        D3D11_MAPPED_SUBRESOURCE mapped_vb;
        DF_GR_D3D11_CHECK_HR(
            render_context.device_context()->Map(morphed_vertex_buffer_0_, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped_vb)
        );

        for (int chunk_index = 0; chunk_index < mesh->num_chunks; ++chunk_index) {
            int base_vertex = meshes_[0].batches[chunk_index].base_vertex;
            auto* gpu_vecs = reinterpret_cast<rf::Vector3*>(mapped_vb.pData) + base_vertex;
            rf::VifChunk& chunk = mesh->chunks[chunk_index];
            
            // fixes heap corruption when v3c files have mismatched vertex layouts
            int safe_size = std::max<int>(chunk.num_vecs, mesh->num_original_vecs);
            std::vector<rf::Vector3> morphed_vecs(safe_size);
            std::memcpy(morphed_vecs.data(), chunk.vecs, chunk.num_vecs * sizeof(rf::Vector3));
            skeleton->morph(morphed_vecs.data(), chunk.num_vecs, time, chunk.orig_map, mesh->num_original_vecs);
            for (int vert_index = 0; vert_index < chunk.num_vecs; ++vert_index) {
                int pos_vert_offset = chunk.same_vertex_offsets[vert_index];
                // Clamp the file-supplied back-reference so vert_index - offset can't go negative.
                if (pos_vert_offset > 0 && pos_vert_offset <= vert_index) {
                    morphed_vecs[vert_index] = morphed_vecs[vert_index - pos_vert_offset];
                }
            }
            std::memcpy(gpu_vecs, morphed_vecs.data(), chunk.num_vecs * sizeof(rf::Vector3));
            gpu_vecs += chunk.num_vecs;
        }
        render_context.device_context()->Unmap(morphed_vertex_buffer_0_, 0);
    }

    MeshRenderer::MeshRenderer(ComPtr<ID3D11Device> device, ShaderManager& shader_manager,
        [[maybe_unused]] StateManager& state_manager, RenderContext& render_context) :
        device_{std::move(device)}, render_context_{render_context},
        v3d_vb_{initial_vb_size, sizeof(GpuVertex), D3D11_BIND_VERTEX_BUFFER, device_},
        v3d_ib_{initial_ib_size, sizeof(rf::ushort), D3D11_BIND_INDEX_BUFFER, device_},
        last_static_vertex_color_generation_{current_static_vertex_color_generation()}
    {
        standard_vertex_shader_ = shader_manager.get_vertex_shader(VertexShaderId::standard);
        character_vertex_shader_ = shader_manager.get_vertex_shader(VertexShaderId::character);
        pixel_shader_ = shader_manager.get_pixel_shader(PixelShaderId::standard);
        pixel_shader_no_gas_ = shader_manager.get_pixel_shader(PixelShaderId::standard_no_gas);

        mesh_renderers.push_back(this);
    }

    MeshRenderer::~MeshRenderer()
    {
        mesh_renderers.erase(std::remove(mesh_renderers.begin(), mesh_renderers.end(), this), mesh_renderers.end());

        // Note: meshes are already destroyed here
        render_caches_.clear();
    }

    void MeshRenderer::render_v3d_vif(rf::VifLodMesh *lod_mesh, int lod_index, const rf::Vector3& pos, const rf::Matrix3& orient, const rf::MeshRenderParams& params, PointLights point_lights, bool skip_ambient_cache)
    {
        page_in_v3d_mesh(lod_mesh);

        render_context_.set_vertex_shader(standard_vertex_shader_);
        render_context_.set_pixel_shader(render_context_.has_gas_regions() ? pixel_shader_ : pixel_shader_no_gas_);
        render_context_.set_model_transform(pos, orient);
        render_context_.set_vertex_buffer(v3d_vb_.buffer(), sizeof(GpuVertex));
        render_context_.set_index_buffer(v3d_ib_.buffer());

        auto render_cache = reinterpret_cast<MeshRenderCache*>(lod_mesh->render_cache);

        // Null outside an entity_render call, so static meshes and our own ghost draws never scroll.
        UvScroll uv_scroll;
        uv_scroll.active =
            engine::vehicle_tread_scroll_for_draw(uv_scroll.config, uv_scroll.u, uv_scroll.v);

        draw_cached_mesh(lod_mesh, *render_cache, params, lod_index, point_lights, skip_ambient_cache, uv_scroll);
    }

    void MeshRenderer::render_character_vif(rf::VifLodMesh *lod_mesh, int lod_index, const rf::Vector3& pos, const rf::Matrix3& orient, const rf::CharacterInstance *ci, const rf::MeshRenderParams& params, PointLights point_lights, bool skip_ambient_cache)
    {
        page_in_character_mesh(lod_mesh);
        auto render_cache = reinterpret_cast<CharacterMeshRenderCache*>(lod_mesh->render_cache);

        render_context_.set_vertex_shader(character_vertex_shader_);
        render_context_.set_pixel_shader(render_context_.has_gas_regions() ? pixel_shader_ : pixel_shader_no_gas_);
        render_context_.set_model_transform(pos, orient);

        bool morphed = false;
        // Note: morphing data exists only for the most detailed LOD
        if (lod_index == 0) {
            for (int i = 0; i < ci->num_active_anims; ++i) {
                const rf::CiAnimInfo& anim_info = ci->active_anims[i];
                rf::Skeleton* skeleton = ci->base_character->animations[anim_info.anim_index];
                if (skeleton && skeleton->has_morph_vertices()) {
                    morphed = true;
                    render_cache->update_morphed_vertices_buffer(skeleton, anim_info.cur_time, render_context_);
                    break;
                }
            }
        }
        render_cache->update_bone_transforms_buffer(ci, render_context_);
        render_cache->bind_buffers(render_context_, morphed);

        draw_cached_mesh(lod_mesh, *render_cache, params, lod_index, point_lights, skip_ambient_cache, {});
    }

    const std::vector<BaseMeshRenderCache::Batch>* MeshRenderer::prepare_character_for_draw(
        rf::VifLodMesh* lod_mesh, int lod_index,
        const rf::Vector3& pos, const rf::Matrix3& orient,
        const rf::CharacterInstance* ci)
    {
        page_in_character_mesh(lod_mesh);
        auto render_cache = reinterpret_cast<CharacterMeshRenderCache*>(lod_mesh->render_cache);
        if (!render_cache) {
            return nullptr;
        }

        render_context_.set_model_transform(pos, orient);

        bool morphed = false;
        if (lod_index == 0) {
            for (int i = 0; i < ci->num_active_anims; ++i) {
                const rf::CiAnimInfo& anim_info = ci->active_anims[i];
                rf::Skeleton* skeleton = ci->base_character->animations[anim_info.anim_index];
                if (skeleton && skeleton->has_morph_vertices()) {
                    morphed = true;
                    render_cache->update_morphed_vertices_buffer(skeleton, anim_info.cur_time, render_context_);
                    break;
                }
            }
        }
        render_cache->update_bone_transforms_buffer(ci, render_context_);
        render_cache->bind_buffers(render_context_, morphed);

        return &render_cache->get_batches(lod_index);
    }

    const std::vector<BaseMeshRenderCache::Batch>* MeshRenderer::prepare_v3d_for_draw(
        rf::VifLodMesh* lod_mesh, int lod_index,
        const rf::Vector3& pos, const rf::Matrix3& orient)
    {
        const auto* batches = bind_v3d_buffers(lod_mesh, lod_index);
        if (batches) {
            render_context_.set_model_transform(pos, orient);
        }
        return batches;
    }

    const std::vector<BaseMeshRenderCache::Batch>* MeshRenderer::bind_v3d_buffers(
        rf::VifLodMesh* lod_mesh, int lod_index, rf::MeshMaterial* materials, int num_materials)
    {
        page_in_v3d_mesh(lod_mesh, materials, num_materials);
        auto render_cache = reinterpret_cast<MeshRenderCache*>(lod_mesh->render_cache);
        if (!render_cache) {
            return nullptr;
        }

        render_context_.set_vertex_buffer(v3d_vb_.buffer(), sizeof(GpuVertex));
        render_context_.set_index_buffer(v3d_ib_.buffer());

        return &render_cache->get_batches(lod_index);
    }

    void MeshRenderer::clear_vif_cache(rf::VifLodMesh *lod_mesh)
    {
        render_caches_.erase(lod_mesh);
    }

    static inline const int* get_tex_handles(rf::VifLodMesh* lod_mesh, const rf::MeshRenderParams& params, int lod_index)
    {
        if (params.alt_tex) {
            return params.alt_tex;
        }
        return lod_mesh->meshes[lod_index]->tex_handles;
    }


    void MeshRenderer::draw_cached_mesh(rf::VifLodMesh *lod_mesh, BaseMeshRenderCache& cache, const rf::MeshRenderParams& params, int lod_index, PointLights point_lights, bool skip_ambient_cache, const UvScroll& uv_scroll)
    {
        bool is_character_mesh = dynamic_cast<const CharacterMeshRenderCache*>(&cache) != nullptr;
        // picmip does not apply to game objects (entities, items, held weapons, fpgun)
        bool is_fp_weapon = (params.flags & rf::MRF_FIRST_PERSON) != 0;
        bool is_object_mesh = is_character_mesh || is_fp_weapon || ScopedPicmipSkipObject::active();
        RenderContext::ScopedPicmipActive picmip_scope{render_context_, !is_object_mesh};

        const int* tex_handles = get_tex_handles(lod_mesh, params, lod_index);
        render_context_.set_primitive_topology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

        std::optional<rf::gr::Mode> forced_mode;
        bool ir_scanner = (params.flags & rf::MRF_SCANNER_1) != 0;
        if (ir_scanner) {
            // used by rail gun scanner for heat overlays
            forced_mode.emplace(
                rf::gr::TEXTURE_SOURCE_NONE,
                rf::gr::COLOR_SOURCE_VERTEX,
                rf::gr::ALPHA_SOURCE_VERTEX,
                rf::gr::ALPHA_BLEND_ALPHA,
                rf::gr::ZBUFFER_TYPE_FULL,
                rf::gr::FOG_ALLOWED
            );
            static int null_tex_handles[7] = {-1, -1, -1, -1, -1, -1, -1};
            tex_handles = null_tex_handles;
        }
        else if (params.flags & rf::MRF_SCANNER_2) {
            // used by rocket launcher scanner together with flag 1 so this code block seems unused
            assert(false);
        }
        rf::Color color{255, 255, 255};
        auto add_clamped = [](const rf::Color& a, const rf::Color& b) {
            rf::Color sum{};
            sum.red = std::min<int>(a.red + b.red, 255);
            sum.green = std::min<int>(a.green + b.green, 255);
            sum.blue = std::min<int>(a.blue + b.blue, 255);
            sum.alpha = 255;
            return sum;
        };

        bool gpu_dynamic_lighting = false;
        bool use_vtx_lighting = level_uses_vertex_lighting();
        if (!ir_scanner) {
            if (use_vtx_lighting) {
                // Old (master) vertex lighting: approximate lighting via mode color
                if (is_character_mesh || is_fp_weapon) {
                    // Character clutter has baked vertex colors and no custom ambient; its
                    // ambient_color is uninitialized, so fall back to the level ambient
                    color = (params.flags & rf::MeshRenderFlags::MRF_CUSTOM_AMBIENT_COLOR)
                        ? add_clamped(params.ambient_color, {224, 224, 224, 224})
                        : add_clamped(engine::level_ambient_light(), {224, 224, 224, 224});
                } else {
                    if (params.flags & rf::MeshRenderFlags::MRF_CUSTOM_AMBIENT_COLOR) {
                        color = engine::character_meshes_fullbright()
                            ? rf::Color{255, 255, 255, 255}
                            : params.ambient_color;
                    } else {
                        color = add_clamped(engine::level_ambient_light(), {224, 224, 224, 224});
                    }
                }
                gpu_dynamic_lighting = false;
            } else {
                // Enhanced pixel lighting: GPU handles all lighting
                if (is_character_mesh) {
                    color = {255, 255, 255, 255};
                    bool fullbright_character = engine::character_meshes_fullbright() && (params.flags & rf::MRF_FIRST_PERSON) == 0;
                    gpu_dynamic_lighting = !fullbright_character;
                } else {
                    color = {255, 255, 255, 255};
                    gpu_dynamic_lighting = !engine::static_meshes_fullbright();
                }
            }
            color.alpha = static_cast<rf::ubyte>(params.alpha);
        } else {
            // IR render colours:
            // characters are rendered using self_illum (derived from dist + body temp in player_fpgun_render_ir)
            // vehicles are rendered white
            if (is_character_mesh && engine::thermal_entity_color_override()) {
                auto [r, g, b, a] = extract_color_components(*engine::thermal_entity_color_override());
                color = rf::Color{static_cast<rf::ubyte>(r), static_cast<rf::ubyte>(g), static_cast<rf::ubyte>(b), static_cast<rf::ubyte>(a)};
            } else {
                color = is_character_mesh ? params.self_illum : rf::Color{255, 255, 255, 255};
                color.alpha = static_cast<rf::ubyte>(params.alpha);
            }
        }

        if (g_ghost_fill.active && g_ghost_fill.has_tint) {
            color.red = static_cast<rf::ubyte>(color.red * g_ghost_fill.tint.red / 255);
            color.green = static_cast<rf::ubyte>(color.green * g_ghost_fill.tint.green / 255);
            color.blue = static_cast<rf::ubyte>(color.blue * g_ghost_fill.tint.blue / 255);
        }
        if (g_ghost_fill.active) {
            render_context_.set_ghost_fill(g_ghost_fill.fill_y, g_ghost_fill.alpha_ratio);
        }

        bool use_vertex_colors = params.vertex_colors != nullptr;
        if (gpu_dynamic_lighting) {
            // Stock engine uses the per-entity lightmap-sampled ambient_color for
            // directional key/fill lights (FUN_0052dad0), NOT as the flat ambient.
            // The flat ambient base is always the global level ambient.
            // Blend a small amount of the entity's lightmap color for environmental tinting.
            if (params.flags & rf::MRF_CUSTOM_AMBIENT_COLOR) {
                // White (255,255,255) means no lightmap data (e.g. invisible geometry).
                // In that case, reuse the last valid blended ambient for this entity so
                // lighting stays consistent when walking over geometry without lightmaps.
                bool is_white = (params.ambient_color.red == 255 &&
                                 params.ambient_color.green == 255 &&
                                 params.ambient_color.blue == 255);
                if (!is_white) {
                    const float lightmap[3] = {params.ambient_color.red / 255.0f, params.ambient_color.green / 255.0f,
                                               params.ambient_color.blue / 255.0f};
                    float mesh_ambient[3];
                    engine::mesh_blend_ambient(lightmap, mesh_ambient);
                    if (!skip_ambient_cache) {
                        entity_ambient_cache[&params] = {mesh_ambient[0], mesh_ambient[1], mesh_ambient[2]};
                    }
                    render_context_.update_lights(point_lights, mesh_ambient, engine::mesh_sun_scale(mesh_ambient));
                } else {
                    if (!skip_ambient_cache) {
                        auto it = entity_ambient_cache.find(&params);
                        if (it != entity_ambient_cache.end()) {
                            render_context_.update_lights(point_lights, it->second.data(), engine::mesh_sun_scale(it->second.data()));
                        } else {
                            render_context_.update_lights(point_lights, nullptr, engine::mesh_sun_scale(nullptr));
                        }
                    } else {
                        render_context_.update_lights(point_lights, nullptr, engine::mesh_sun_scale(nullptr));
                    }
                }
            } else {
                render_context_.update_lights(point_lights, nullptr, engine::mesh_sun_scale(nullptr));
            }
            render_context_.update_dir_lights();
        } else {
            render_context_.update_lights(point_lights);
        }

        const std::vector<BaseMeshRenderCache::Batch>* batches_ptr = &cache.get_batches(lod_index);
        ID3D11Buffer* character_vertex_buffer_override = nullptr;

        /*
        bool fullbright_character = is_character_mesh && engine::character_meshes_fullbright() && (params.flags & MRF_FIRST_PERSON) == 0;
        if (!use_vertex_colors && is_character_mesh && !fullbright_character) {
            if (auto mesh_cache = dynamic_cast<const CharacterMeshRenderCache*>(&cache)) {
                if (!mesh_cache->missing_vertex_colors_logged(lod_index)) {
                    xlog::warn("Character mesh {} missing vertex colors for LOD {}", static_cast<void*>(lod_mesh), lod_index);
                    mesh_cache->mark_missing_vertex_colors_logged(lod_index);
                }
            }
        }*/

        if (use_vertex_colors) {
            if (auto mesh_cache = dynamic_cast<MeshRenderCache*>(&cache)) {
                const auto& mesh = mesh_cache->get_mesh(lod_index);
                if (mesh.vertex_count > 0) {
                    auto vertex_colors = reinterpret_cast<const PackedRgb*>(params.vertex_colors);
                    std::array<rf::ubyte, 3> first_color{vertex_colors[0].red, vertex_colors[0].green, vertex_colors[0].blue};

                    batches_ptr = &mesh_cache->get_or_create_vertex_color_batches(
                        lod_index, params.vertex_colors, first_color, vertex_colors, v3d_vb_, render_context_);
                }
            }
            else if (auto mesh_cache = dynamic_cast<CharacterMeshRenderCache*>(&cache)) {
                const auto& mesh = mesh_cache->get_mesh(lod_index);
                if (mesh.vertex_count > 0) {
                    auto vertex_colors = reinterpret_cast<const PackedRgb*>(params.vertex_colors);
                    std::array<rf::ubyte, 3> first_color{vertex_colors[0].red, vertex_colors[0].green, vertex_colors[0].blue};
                    uint64_t generation = current_character_vertex_color_generation();

                    character_vertex_buffer_override = mesh_cache->get_or_create_vertex_color_buffer(
                        lod_index, params.vertex_colors, first_color, vertex_colors, generation, render_context_.device());
                }
            }
        }

        if (character_vertex_buffer_override) {
            render_context_.set_vertex_buffer(character_vertex_buffer_override, sizeof(GpuCharacterVertex1), 1);
        }

        const auto& batches = *batches_ptr;

        if (uv_scroll.active) {
            constexpr int max_tex_handles = std::extent_v<decltype(rf::VifMesh::tex_handles)>;
            const int num_tex_handles =
                std::clamp(lod_mesh->meshes[lod_index]->num_textures_handles, 0, max_tex_handles);
            engine::vehicle_tread_resolve_mesh_bitmaps(uv_scroll.config, lod_mesh->meshes[lod_index],
                                               tex_handles, num_tex_handles);
        }

        for (auto& b : batches) {
            // ccrunch tool chunkifies mesh and inits render mode flags
            // 0x110C21 is used for materials with additive blending (except admin_poshlight01.v3d):
            // - TEXTURE_SOURCE_WRAP
            // - COLOR_SOURCE_TEXTURE
            // - ALPHA_SOURCE_VERTEX_TIMES_TEXTURE
            // - ALPHA_BLEND_ALPHA_ADDITIVE
            // - ZBUFFER_TYPE_READ
            // - FOG_ALLOWED
            // 0x518C41 is used for other materials:
            // - TEXTURE_SOURCE_WRAP
            // - COLOR_SOURCE_VERTEX_TIMES_TEXTURE
            // - ALPHA_SOURCE_VERTEX_TIMES_TEXTURE
            // - ALPHA_BLEND_ALPHA
            // - ZBUFFER_TYPE_FULL_ALPHA_TEST
            // - FOG_ALLOWED
            // This information may be useful for simplifying shaders
            render_context_.set_cull_mode(b.double_sided ? D3D11_CULL_NONE : D3D11_CULL_BACK);
            // Bounds-check the file-supplied texture index against the tex_handles array
            constexpr int max_textures = std::extent_v<decltype(rf::VifMesh::tex_handles)>;
            int texture = (b.texture_index >= 0 && b.texture_index < max_textures) ? tex_handles[b.texture_index] : -1;

            // Self-illumination from material emissive_factor (set at cache build time),
            // or force fullbright for COLOR_SOURCE_TEXTURE batches (no vertex color influence).
            float self_illum = 0.0f;
            if (gpu_dynamic_lighting) {
                self_illum = b.self_illumination;
                if (b.mode.get_color_source() == rf::gr::COLOR_SOURCE_TEXTURE) {
                    self_illum = 1.0f;
                }
            }
            // Monitor screens are always fully self-illuminated.
            bool emissive = engine::is_monitor_screen_bitmap(texture);
            if (emissive) {
                self_illum = 1.0f;
            }

            rf::gr::Mode batch_mode = forced_mode.value_or(b.mode);
            if (g_ghost_fill.active) {
                // Depth test stays on, depth write off, so ghosts never occlude each other or the world.
                batch_mode.set_alpha_blend(rf::gr::ALPHA_BLEND_ALPHA);
                batch_mode.set_zbuffer_type(rf::gr::ZBUFFER_TYPE_READ);
            }
            // Static-mesh light scale is skipped for first person meshes too: fpguns are character meshes, and
            // static fpgun attachments (silencer) must match them
            render_context_.set_mode(batch_mode, color, false, gpu_dynamic_lighting, self_illum, !is_character_mesh && !is_fp_weapon, emissive);
            const int detail_material = engine::detail_material(
                is_fp_weapon ? engine::DetailDraw::first_person_mesh : engine::DetailDraw::mesh,
                b.mode.get_alpha_blend(), texture);
            // A ghost's glow would ignore its tint
            const bool show_glow = !emissive && !g_ghost_fill.active;
            const bool show_surface = show_glow && gpu_dynamic_lighting;
            const bool show_shine = show_surface && self_illum < 1.0f;
            render_context_.set_textures(texture, -1, !emissive, detail_material, gpu_dynamic_lighting && !emissive,
                                         show_glow ? 1.0f : 0.0f, show_shine ? 1.0f : 0.0f, show_surface, -1,
                                         show_shine);
            // Per batch, not per mesh: the rest of the hull draws from the atlas and must not scroll.
            if (uv_scroll.active) {
                const bool is_tread = engine::vehicle_is_tread_bitmap(texture, uv_scroll.config);
                render_context_.set_model_uv0_offset(is_tread ? uv_scroll.u : 0.0f,
                                                     is_tread ? uv_scroll.v : 0.0f);
            }
            render_context_.draw_indexed(b.num_indices, b.start_index, b.base_vertex);
        }
        if (uv_scroll.active) {
            // Or the powerup overlay below, and anything queued after this mesh, inherits the offset.
            render_context_.set_model_uv0_offset(0.0f, 0.0f);
        }
        if (params.powerup_bitmaps[0] != -1 && !ir_scanner) {
            rf::gr::Mode powerup_mode{
                rf::gr::TEXTURE_SOURCE_CLAMP,
                rf::gr::COLOR_SOURCE_TEXTURE,
                rf::gr::ALPHA_SOURCE_TEXTURE,
                rf::gr::ALPHA_BLEND_ALPHA_ADDITIVE,
                rf::gr::ZBUFFER_TYPE_READ,
                rf::gr::FOG_NOT_ALLOWED,
            };
            static_assert(std::tuple_size_v<ScopedPowerupOverlayTints::Tints>
                          == std::extent_v<decltype(rf::MeshRenderParams::powerup_bitmaps)>);
            const ScopedPowerupOverlayTints::Tints* overlay_tints = ScopedPowerupOverlayTints::current();
            for (size_t slot = 0; slot < std::size(params.powerup_bitmaps) && params.powerup_bitmaps[slot] != -1;
                 ++slot) {
                const rf::Color* tint = overlay_tints ? (*overlay_tints)[slot] : nullptr;
                render_context_.set_mode(powerup_mode, tint ? *tint : rf::Color{255, 255, 255, 255});
                render_context_.set_textures(params.powerup_bitmaps[slot], -1);
                for (auto& b : batches) {
                    render_context_.set_cull_mode(b.double_sided ? D3D11_CULL_NONE : D3D11_CULL_BACK);
                    render_context_.draw_indexed(b.num_indices, b.start_index, b.base_vertex);
                }
            }
        }
        if (const rf::Color& flash = ScopedMeshFlash::current(); flash.alpha > 0 && !ir_scanner) {
            rf::gr::Mode flash_mode{
                rf::gr::TEXTURE_SOURCE_NONE,
                rf::gr::COLOR_SOURCE_VERTEX,
                rf::gr::ALPHA_SOURCE_VERTEX,
                rf::gr::ALPHA_BLEND_ALPHA,
                rf::gr::ZBUFFER_TYPE_READ,
                rf::gr::FOG_NOT_ALLOWED,
            };
            // Emissive, so the colour is flat whatever lights the mesh
            render_context_.set_mode(flash_mode, flash, false, false, 0.0f, false, true);
            render_context_.set_textures(-1, -1);
            for (auto& b : batches) {
                render_context_.set_cull_mode(b.double_sided ? D3D11_CULL_NONE : D3D11_CULL_BACK);
                render_context_.draw_indexed(b.num_indices, b.start_index, b.base_vertex);
            }
        }
        if (g_ghost_fill.active) {
            render_context_.set_ghost_fill(0.0f, 0.0f);
        }
    }

    void MeshRenderer::page_in_v3d_mesh(rf::VifLodMesh* lod_mesh, rf::MeshMaterial* materials, int num_materials)
    {
        if (!lod_mesh->render_cache) {
            auto p = render_caches_.insert_or_assign(lod_mesh, std::make_unique<MeshRenderCache>(lod_mesh, v3d_vb_, v3d_ib_, render_context_, materials, num_materials));
            lod_mesh->render_cache = p.first->second.get();
        }
    }

    void MeshRenderer::page_in_character_mesh(rf::VifLodMesh* lod_mesh)
    {
        if (!lod_mesh->render_cache) {
            auto p = render_caches_.insert_or_assign(lod_mesh, std::make_unique<CharacterMeshRenderCache>(lod_mesh, device_));
            lod_mesh->render_cache = p.first->second.get();
        }
    }

    void MeshRenderer::flush_caches()
    {
        for (auto& it : render_caches_) {
            it.first->render_cache = nullptr;
        }
        render_caches_.clear();

        v3d_vb_.clear();
        v3d_ib_.clear();

        reset_static_vertex_color_tracking();
    }

    void MeshRenderer::reset_static_vertex_color_tracking()
    {
        static_vertex_color_generation = 1;
        last_static_vertex_color_generation_ = current_static_vertex_color_generation();
        xlog::debug(
            "D3D11 renderer {}: reset static vertex color tracking to generation {}",
            static_cast<const void*>(this),
            last_static_vertex_color_generation_);
    }

    bool MeshRenderer::has_cache(const rf::VifLodMesh* lod_mesh) const
    {
        return render_caches_.find(const_cast<rf::VifLodMesh*>(lod_mesh)) != render_caches_.end();
    }

    void MeshRenderer::handle_static_vertex_color_state_change(rf::VifLodMesh* changed_lod_mesh, uint64_t generation)
    {
        if (last_static_vertex_color_generation_ == generation) {
            return;
        }

        const bool target_cached = changed_lod_mesh && has_cache(changed_lod_mesh);
        const std::size_t cached_count = render_caches_.size();

        std::string cache_action;
        if (cached_count == 0) {
            cache_action = "no cached meshes to flush";
        } else {
            cache_action = "flushing " + std::to_string(cached_count) + " cached mesh(es)";
            flush_caches();
        }

        xlog::debug(
            "D3D11 renderer {}: static vertex colors generation {} -> {} (mesh {} [{}]) - {}",
            static_cast<const void*>(this),
            last_static_vertex_color_generation_,
            generation,
            static_cast<const void*>(changed_lod_mesh),
            target_cached ? "cached" : "not cached",
            cache_action);

        last_static_vertex_color_generation_ = generation;
    }

    BufferWrapper::BufferWrapper(unsigned initial_capacity, unsigned el_size, UINT bind_flag, ID3D11Device* device) :
        bind_flag_(bind_flag), capacity_(initial_capacity), el_size_(el_size)
    {
        create_buffer(device);
    }

    void BufferWrapper::create_buffer(ID3D11Device* device)
    {
        CD3D11_BUFFER_DESC desc{
            el_size_ * capacity_,
            bind_flag_,
            D3D11_USAGE_DEFAULT,
        };
        DF_GR_D3D11_CHECK_HR(
            device->CreateBuffer(&desc, nullptr, &buffer_)
        );
    }

    void BufferWrapper::write(void* data, unsigned n, RenderContext& render_context)
    {
        if (size_ + n > capacity_) {
            unsigned new_cap = std::max(capacity_ * 2, size_ + n);
            xlog::info("Reallocating mesh buffer: {}", new_cap);
            reserve(new_cap, render_context);
        }

        unsigned offset = size_ * el_size_;
        unsigned bytes_to_write = n * el_size_;
        D3D11_BOX box{offset, 0, 0, offset + bytes_to_write, 1, 1};
        render_context.device_context()->UpdateSubresource(buffer_, 0, &box, data, bytes_to_write, bytes_to_write);
        size_ += n;
    }

    void BufferWrapper::reserve(unsigned n, RenderContext& render_context)
    {
        if (n <= capacity_) {
            return;
        }
        capacity_ = n;

        ComPtr<ID3D11Buffer> old_buffer = std::move(buffer_);

        create_buffer(render_context.device());

        D3D11_BOX box{0, 0, 0, size_ * el_size_, 1, 1};
        render_context.device_context()->CopySubresourceRegion(buffer_, 0, 0, 0, 0, old_buffer, 0, &box);
    }

    void ShadowCasterBounds::add(const rf::Vector3& world_pos)
    {
        std::array<float, 4> clip;
        for (int c = 0; c < 4; ++c) {
            clip[c] = world_pos.x * view_proj_[c][0] + world_pos.y * view_proj_[c][1]
                + world_pos.z * view_proj_[c][2] + view_proj_[c][3];
        }
        const rf::Vector3 ndc{clip[0] / clip[3], clip[1] / clip[3], clip[2] / clip[3]};
        // A non-finite vertex is never rasterized
        if (std::isfinite(ndc.x) && std::isfinite(ndc.y) && std::isfinite(ndc.z)) {
            ndc_.add(ndc);
        }
    }

    void ShadowCasterBounds::add_box(const BoundingBox& box, const rf::Vector3& pos, const rf::Matrix3& orient)
    {
        if (box.empty) {
            return;
        }
        for (int corner = 0; corner < 8; ++corner) {
            const rf::Vector3 c{
                (corner & 1) ? box.max.x : box.min.x,
                (corner & 2) ? box.max.y : box.min.y,
                (corner & 4) ? box.max.z : box.min.z,
            };
            add(orient.transform_vector(c) + pos);
        }
    }

    void CharacterMeshRenderCache::add_shadow_bounds(const rf::CharacterInstance* ci, const rf::Vector3& pos,
                                                     const rf::Matrix3& orient, ShadowCasterBounds& bounds) const
    {
        // Conservative: a skinned position is weight_sum/256 times a convex blend of its bones' transforms; bones past
        // num_bones are zero matrices
        BoundingBox skinned;
        skinned.add({0.0f, 0.0f, 0.0f});
        const int num_bones = std::min(ci->base_character->num_bones, num_bone_matrices);
        for (int b = 0; b < num_bones; ++b) {
            const BoundingBox& box = bone_boxes_[b];
            if (box.empty) {
                continue;
            }
            const rf::Matrix43& bone = ci->bone_transforms_final[b];
            const rf::Vector3 center = (box.min + box.max) * 0.5f;
            const rf::Vector3 half = (box.max - box.min) * 0.5f;
            const rf::Vector3 c = bone.orient.transform_vector(center) + bone.origin;
            const rf::Matrix3& m = bone.orient;
            const rf::Vector3 e{
                std::abs(m.rvec.x) * half.x + std::abs(m.uvec.x) * half.y + std::abs(m.fvec.x) * half.z,
                std::abs(m.rvec.y) * half.x + std::abs(m.uvec.y) * half.y + std::abs(m.fvec.y) * half.z,
                std::abs(m.rvec.z) * half.x + std::abs(m.uvec.z) * half.y + std::abs(m.fvec.z) * half.z,
            };
            // A vertex skinned through a non-finite bone is never rasterized
            if (!std::isfinite(c.x + c.y + c.z + e.x + e.y + e.z)) {
                continue;
            }
            skinned.add((c - e) * max_weight_scale_);
            skinned.add((c + e) * max_weight_scale_);
        }
        bounds.add_box(skinned, pos, orient);
    }

    void MeshRenderer::draw_shadow_v3d_mesh(rf::VifLodMesh* lod_mesh, const rf::Vector3& pos, const rf::Matrix3& orient,
                                             const VertexShaderAndLayout& shadow_vs, ID3D11DeviceContext* context,
                                             ShadowCasterBounds& bounds)
    {
        page_in_v3d_mesh(lod_mesh);
        if (!lod_mesh->render_cache) return;

        auto* cache = reinterpret_cast<MeshRenderCache*>(lod_mesh->render_cache);

        // Set shadow VS and input layout
        context->IASetInputLayout(shadow_vs.input_layout);
        context->VSSetShader(shadow_vs.vertex_shader, nullptr, 0);

        // Update model transform
        render_context_.model_transform_cbuffer().update(pos, orient, context);
        ID3D11Buffer* model_cb = render_context_.model_transform_cbuffer();
        context->VSSetConstantBuffers(0, 1, &model_cb);

        // Bind shared V3D VB and IB (through render_context_ to keep state cache in sync
        // with character mesh draws that also use render_context_)
        render_context_.set_vertex_buffer(v3d_vb_.buffer(), sizeof(GpuVertex), 0);
        render_context_.set_index_buffer(v3d_ib_.buffer());

        // Draw LOD 0 batches
        int lod = 0;
        if (lod < lod_mesh->num_levels) {
            const auto& batches = cache->get_batches(lod);
            for (const auto& batch : batches) {
                context->DrawIndexed(batch.num_indices, batch.start_index, batch.base_vertex);
            }
            bounds.add_box(cache->lod0_box(), pos, orient);
        }
    }

    void MeshRenderer::draw_shadow_character_mesh(rf::VifLodMesh* lod_mesh, const rf::Vector3& pos, const rf::Matrix3& orient,
                                                   const rf::CharacterInstance* ci, const VertexShaderAndLayout& shadow_vs,
                                                   ID3D11DeviceContext* context, ShadowCasterBounds& bounds)
    {
        page_in_character_mesh(lod_mesh);
        if (!lod_mesh->render_cache) return;

        auto* cache = reinterpret_cast<CharacterMeshRenderCache*>(lod_mesh->render_cache);

        // Set shadow VS and input layout
        context->IASetInputLayout(shadow_vs.input_layout);
        context->VSSetShader(shadow_vs.vertex_shader, nullptr, 0);

        // Update model transform
        render_context_.model_transform_cbuffer().update(pos, orient, context);
        ID3D11Buffer* model_cb = render_context_.model_transform_cbuffer();
        context->VSSetConstantBuffers(0, 1, &model_cb);

        // Update bone transforms and bind character buffers
        cache->update_bone_transforms_buffer(ci, render_context_);
        cache->bind_buffers(render_context_, false);

        // Draw LOD 0 batches
        int lod = 0;
        if (lod < lod_mesh->num_levels) {
            const auto& batches = cache->get_batches(lod);
            for (const auto& batch : batches) {
                context->DrawIndexed(batch.num_indices, batch.start_index, batch.base_vertex);
            }
            cache->add_shadow_bounds(ci, pos, orient, bounds);
        }
    }

    // Materials that need blending are cut out: a texture with an alpha channel says where they are solid
    static void draw_mesh_shadow_batches(const std::vector<BaseMeshRenderCache::Batch>& batches,
                                         const rf::VifMesh& mesh, ShadowCasterPass& pass)
    {
        for (const BaseMeshRenderCache::Batch& batch : batches) {
            const rf::gr::AlphaBlend blend = batch.mode.get_alpha_blend();
            if (blend != rf::gr::ALPHA_BLEND_NONE && blend != rf::gr::ALPHA_BLEND_ALPHA) {
                continue;
            }
            constexpr int max_textures = std::extent_v<decltype(rf::VifMesh::tex_handles)>;
            const int texture = batch.texture_index >= 0 && batch.texture_index < max_textures
                ? mesh.tex_handles[batch.texture_index] : -1;
            pass.set_two_sided(batch.double_sided);
            if (blend == rf::gr::ALPHA_BLEND_ALPHA && texture != -1) {
                pass.draw_cutout(texture, batch.num_indices, batch.start_index, batch.base_vertex);
            }
            else {
                pass.draw_opaque(batch.num_indices, batch.start_index, batch.base_vertex);
            }
        }
    }

    void MeshRenderer::draw_v3d_shadow_caster(rf::VifLodMesh* lod_mesh, const rf::Vector3& pos,
                                              const rf::Matrix3& orient, ShadowCasterPass& pass)
    {
        if (const auto* batches = prepare_v3d_for_draw(lod_mesh, 0, pos + orient.transform_vector(lod_mesh->center),
                                                       orient)) {
            pass.set_character(false);
            draw_mesh_shadow_batches(*batches, *lod_mesh->meshes[0], pass);
        }
    }

    void MeshRenderer::draw_character_shadow_caster(rf::VifLodMesh* lod_mesh, const rf::Vector3& pos,
                                                    const rf::Matrix3& orient, const rf::CharacterInstance* ci,
                                                    ShadowCasterPass& pass)
    {
        if (const auto* batches = prepare_character_for_draw(lod_mesh, 0, pos, orient, ci)) {
            pass.set_character(true);
            draw_mesh_shadow_batches(*batches, *lod_mesh->meshes[0], pass);
            pass.set_character(false);
        }
    }

    void BaseMeshRenderCache::mark_fullbright_batches(int lod_level, const rf::VifMesh& mesh,
                                                      const rf::ubyte* vertex_colors)
    {
        // The stock CPU code sets vertex colors to exactly (255,255,255) for self-illuminated
        // materials via max(computed_lighting, self_illumination * 255).
        // Check ALL vertices in each chunk to avoid false positives from brightly-lit meshes
        // where a few vertices happen to saturate to white. A truly self-illuminated batch
        // will have every vertex at (255,255,255).
        // Only update batches that don't already have self_illumination set (from v3d_page_in
        // materials path) to avoid overwriting correct values with false positives.
        auto& batches = meshes_[lod_level].batches;
        int vertex_offset = 0;
        for (int ci = 0; ci < mesh.num_chunks && ci < static_cast<int>(batches.size()); ++ci) {
            if (batches[ci].self_illumination == 0.0f) {
                int num_vecs = mesh.chunks[ci].num_vecs;
                if (num_vecs > 0) {
                    const rf::ubyte* vc = vertex_colors + vertex_offset * 3;
                    bool all_white = true;
                    for (int vi = 0; vi < num_vecs; ++vi) {
                        if (vc[vi * 3] != 255 || vc[vi * 3 + 1] != 255 || vc[vi * 3 + 2] != 255) {
                            all_white = false;
                            break;
                        }
                    }
                    if (all_white) {
                        batches[ci].self_illumination = 1.0f;
                    }
                }
            }
            vertex_offset += mesh.chunks[ci].num_vecs;
        }
    }

    int prioritize_mesh_lights(rf::gr::Light** lights, int count, const rf::Vector3& pos, float mesh_radius)
    {
        int total = count;

        // Filter out negative-intensity (subtractive) lights. These are a lightmap
        // baking trick to darken areas and have no physical meaning for real-time
        // point lighting. They waste GPU slots and cause color artifacts.
        {
            int write = 0;
            for (int read = 0; read < total; ++read) {
                const auto* light = lights[read];
                if (light->r >= 0.0f && light->g >= 0.0f && light->b >= 0.0f) {
                    lights[write++] = lights[read];
                }
            }
            total = write;
        }

        // Cull lights that can't reach the mesh (zero attenuation guaranteed).
        // Without this, the shader evaluates all 32 light slots per pixel even
        // for lights far beyond their radius, wasting GPU ALU on zero contributions.
        // Spotlights use a conservative sphere test; the shader handles cone rejection.
        // Tube lights check distance to nearest point on the segment.
        {
            int write = 0;
            for (int read = 0; read < total; ++read) {
                const auto* light = lights[read];
                if (light_reaches_mesh(light->type == rf::gr::LT_TUBE, light->vec, light->vec2, light->rad_2, pos,
                                       mesh_radius)) {
                    lights[write++] = lights[read];
                }
            }
            total = write;
        }

        // Priority sorting for the GPU light limit.
        // Three tiers, each stable-partitioned to the front:
        //   1. Dynamic lights whose sphere overlaps the mesh (muzzle flashes, explosions, fire)
        //   2. Large spotlights (radius >= 30m) whose sphere overlaps the mesh
        //   3. Everything else, sorted by distance to mesh center
        // All overlap tests use sphere-sphere intersection (light radius + mesh radius)
        // to correctly handle large meshes where the origin is far from the nearest surface.
        constexpr float large_spot_radius = 30.0f;
        if (total > 1) {
            auto* begin = lights;
            auto* end = begin + total;

            // Tier 1: dynamic lights overlapping the mesh
            auto* t1_end = std::stable_partition(begin, end,
                [&pos, mesh_radius](const rf::gr::Light* light) {
                    if (!light->dynamic) return false;
                    return light_reaches_mesh(false, light->vec, light->vec, light->rad_2, pos, mesh_radius);
                }
            );

            // Tier 2: large spotlights overlapping the mesh (not already in tier 1)
            auto* t2_end = std::stable_partition(t1_end, end,
                [&pos, mesh_radius](const rf::gr::Light* light) {
                    if (light->type != rf::gr::LT_SPOT) return false;
                    if (light->rad_2 < large_spot_radius) return false;
                    return light_reaches_mesh(false, light->vec, light->vec, light->rad_2, pos, mesh_radius);
                }
            );
            int priority_count = static_cast<int>(t2_end - begin);

            // Sort the remaining (non-priority) lights by distance to mesh center
            int remaining = total - priority_count;
            if (remaining > 1) {
                int slots_left = std::max(max_point_lights - priority_count, 0);
                std::partial_sort(
                    t2_end,
                    t2_end + std::min(remaining, slots_left),
                    end,
                    [&pos](const rf::gr::Light* a, const rf::gr::Light* b) {
                        float da = (a->vec - pos).len_sq();
                        float db = (b->vec - pos).len_sq();
                        return da < db;
                    }
                );
            }
        }
        return total;
    }
}
