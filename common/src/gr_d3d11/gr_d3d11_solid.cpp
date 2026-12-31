#define NO_D3D8
#undef NDEBUG

#include <windows.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <vector>
#include <unordered_map>
#include <map>
#include <memory>
#include <common/ComPtr.h>
#include <xlog/xlog.h>
#include <gr_d3d11_engine.h>
#include <common/utils/list-utils.h>
#include <common/gr_d3d11/gr_d3d11_util.h>
#include <common/gr_d3d11/gr_d3d11_af_lightmap.h>
#include <common/gr_d3d11/gr_d3d11_shadow_caster.h>
#include <common/gr_d3d11/gr_d3d11_solid.h>
#include <common/gr_d3d11/gr_d3d11_shader.h>
#include <common/gr_d3d11/gr_d3d11_context.h>
#include <common/gr_d3d11/gr_d3d11_dynamic_geometry.h>
#include <common/gr_d3d11/gr_d3d11_terrain.h>

namespace gr::d3d11
{
    class RoomRenderCache;
    class GRenderCache;

    static rf::gr::Mode sky_room_opaque_mode{
        rf::gr::TEXTURE_SOURCE_WRAP,
        rf::gr::COLOR_SOURCE_TEXTURE,
        rf::gr::ALPHA_SOURCE_TEXTURE,
        rf::gr::ALPHA_BLEND_NONE,
        rf::gr::ZBUFFER_TYPE_FULL,
        rf::gr::FOG_NOT_ALLOWED,
    };

    static rf::gr::Mode sky_room_alpha_mode{
        rf::gr::TEXTURE_SOURCE_WRAP,
        rf::gr::COLOR_SOURCE_TEXTURE,
        rf::gr::ALPHA_SOURCE_TEXTURE,
        rf::gr::ALPHA_BLEND_ALPHA,
        rf::gr::ZBUFFER_TYPE_READ,
        rf::gr::FOG_NOT_ALLOWED,
    };

    static rf::gr::Mode alpha_detail_fullbright_mode{
        rf::gr::TEXTURE_SOURCE_WRAP,
        rf::gr::COLOR_SOURCE_TEXTURE,
        rf::gr::ALPHA_SOURCE_TEXTURE,
        rf::gr::ALPHA_BLEND_ALPHA,
        rf::gr::ZBUFFER_TYPE_FULL_ALPHA_TEST,
        rf::gr::FOG_ALLOWED,
    };

    static inline bool should_render_face(rf::GFace* face, const SolidCacheOptions& options = {})
    {
        return (options.portal_faces_drawn || !face->attributes.is_portal()) &&
            (options.invisible_faces_drawn || !face->attributes.is_invisible()) &&
            !face->attributes.is_show_sky() &&
            !(options.hides_face && options.hides_face(*face));
    }

    // The editor's flat display modes: an untextured colour per face (stock FUN_0049b550)
    static inline bool is_flat_display_mode(SolidDisplayMode display_mode)
    {
        return display_mode == SolidDisplayMode::room_colors || display_mode == SolidDisplayMode::see_through;
    }

    static rf::gr::Mode flat_display_face_mode(SolidDisplayMode display_mode)
    {
        if (display_mode == SolidDisplayMode::see_through) {
            return {rf::gr::TEXTURE_SOURCE_NONE, rf::gr::COLOR_SOURCE_VERTEX, rf::gr::ALPHA_SOURCE_VERTEX,
                    rf::gr::ALPHA_BLEND_ALPHA_ADDITIVE, rf::gr::ZBUFFER_TYPE_NONE, rf::gr::FOG_ALLOWED};
        }
        return {rf::gr::TEXTURE_SOURCE_NONE, rf::gr::COLOR_SOURCE_VERTEX, rf::gr::ALPHA_SOURCE_VERTEX,
                rf::gr::ALPHA_BLEND_NONE, rf::gr::ZBUFFER_TYPE_FULL, rf::gr::FOG_ALLOWED};
    }

    // A face's vertex colour: white but in the flat display modes, where the room colours spread the bits of the
    // room index over the channels
    static int display_face_diffuse(SolidDisplayMode display_mode, const rf::GFace* face)
    {
        if (display_mode == SolidDisplayMode::see_through) {
            return pack_color(rf::Color{0x7F, 0x7F, 0x7F, 0x3F});
        }
        if (display_mode != SolidDisplayMode::room_colors) {
            return 0xFFFFFFFF;
        }
        if (!face->which_room) {
            return pack_color(rf::Color{0x7F, 0x7F, 0x7F, 0xFF});
        }
        const unsigned i = static_cast<unsigned>(face->which_room->room_index);
        const auto channel = [](unsigned bits) {
            return static_cast<rf::ubyte>(bits * 0x2B);
        };
        const rf::ubyte r = channel((i & 0x40) + (i & 0x8) + (i & 0x1));
        const rf::ubyte g = channel((i & ~0x7Fu) + (i & 0x10) + (i & 0x2));
        const rf::ubyte b = channel((i & 0x20) + (i & 0x4));
        if (r + g + b <= 0x10) {
            return pack_color(rf::Color{0x30, 0x30, 0x30, 0xFF});
        }
        return pack_color(rf::Color{r, g, b, 0xFF});
    }

    static inline rf::gr::Mode determine_face_mode(FaceRenderType render_type, bool has_lightmap, bool is_sky)
    {
        if (is_sky) {
            if (render_type == FaceRenderType::opaque) {
                return sky_room_opaque_mode;
            }
            return sky_room_alpha_mode;
        }
        if (render_type == FaceRenderType::opaque) {
            return rf::gr::solid_mode;
        }
        if (render_type == FaceRenderType::alpha && has_lightmap) {
            return rf::gr::solid_alpha_mode;
        }
        return alpha_detail_fullbright_mode;
    }

    template<int N>
    inline void link_faces_to_texture_movers(rf::VList<rf::GFace, N>& face_list, rf::GSolid* solid)
    {
        // Note: this is normally done by geo_cache_prepare
        for (rf::GFace& face : face_list) {
            face.attributes.texture_mover = nullptr;
        }
        for (rf::GTextureMover* texture_mover : solid->texture_movers) {
            for (rf::GFace* face : texture_mover->faces) {
                face->attributes.texture_mover = texture_mover;
            }
        }
    }

    class SolidGeometryBuffers
    {
    public:
        SolidGeometryBuffers(const std::vector<GpuVertex>& vb_data, const std::vector<uint32_t>& ib_data,
            ID3D11Device* device);

        void bind_buffers(RenderContext& render_context)
        {
            render_context.set_vertex_buffer(vertex_buffer_, sizeof(GpuVertex));
            render_context.set_index_buffer(index_buffer_, DXGI_FORMAT_R32_UINT);
        }

    private:
        ComPtr<ID3D11Buffer> vertex_buffer_;
        ComPtr<ID3D11Buffer> index_buffer_;
    };

    SolidGeometryBuffers::SolidGeometryBuffers(const std::vector<GpuVertex>& vb_data,
        const std::vector<uint32_t>& ib_data, ID3D11Device* device)
    {
        if (vb_data.empty() || ib_data.empty()) {
            return;
        }

        CD3D11_BUFFER_DESC vb_desc{
            sizeof(vb_data[0]) * vb_data.size(),
            D3D11_BIND_VERTEX_BUFFER,
            D3D11_USAGE_IMMUTABLE,
        };
        D3D11_SUBRESOURCE_DATA vb_subres_data{vb_data.data(), 0, 0};
        DF_GR_D3D11_CHECK_HR(
            device->CreateBuffer(&vb_desc, &vb_subres_data, &vertex_buffer_)
        );

        CD3D11_BUFFER_DESC ib_desc{
            sizeof(ib_data[0]) * ib_data.size(),
            D3D11_BIND_INDEX_BUFFER,
            D3D11_USAGE_IMMUTABLE,
        };
        D3D11_SUBRESOURCE_DATA ib_subres_data{ib_data.data(), 0, 0};
        DF_GR_D3D11_CHECK_HR(
            device->CreateBuffer(&ib_desc, &ib_subres_data, &index_buffer_)
        );
    }

    // One terrain's faces in a chunk room: top and underside together, told apart per vertex, and
    // crater faces batched by their own texture.
    struct TerrainBatch
    {
        int start_index;
        int num_indices;
        int base_vertex;
        int terrain;
        int crater_texture; // no_crater_texture: top and underside
    };

    struct SolidBatch
    {
        SolidBatch(int start_index, int num_indices, int base_vertex, std::array<int, 2> textures, rf::gr::Mode mode,
                   bool detail, int reflection_plane = -1) :
            start_index{start_index}, num_indices{num_indices}, base_vertex{base_vertex}, textures{textures},
            mode{mode}, detail{detail}, reflection_plane{reflection_plane}
        {}

        int start_index;
        int num_indices;
        int base_vertex = 0;
        std::array<int, 2> textures;
        rf::gr::Mode mode;
        bool detail; // false for level decals
        int reflection_plane;
    };

    // What of a cache casts light shadows. The indices are absolute: base vertex 0.
    struct ShadowCasterBatches
    {
        struct Range
        {
            int start_index;
            int num_indices;
        };

        struct Cutout
        {
            Range range;
            int texture;
        };

        void add_opaque(int start_index, int num_indices)
        {
            if (!opaque.empty() && opaque.back().start_index + opaque.back().num_indices == start_index) {
                opaque.back().num_indices += num_indices;
            }
            else {
                opaque.push_back({start_index, num_indices});
            }
        }

        std::vector<Range> opaque;
        std::vector<Cutout> cutouts;
    };

    class SolidBatches
    {
    public:
        std::vector<SolidBatch>& get_batches(FaceRenderType render_type)
        {
            if (render_type == FaceRenderType::alpha) {
                return alpha_batches_;
            }
            else if (render_type == FaceRenderType::liquid) {
                return liquid_batches_;
            }
            else {
                return opaque_batches_;
            }
        }

        std::vector<TerrainBatch>& get_terrain_batches()
        {
            return terrain_batches_;
        }

    private:
        std::vector<SolidBatch> opaque_batches_;
        std::vector<TerrainBatch> terrain_batches_;
        std::vector<SolidBatch> alpha_batches_;
        std::vector<SolidBatch> liquid_batches_;
    };

    // The edge lines of the faces with one face id, from first_index up to the next run's
    struct SolidEdgeRun
    {
        int face_id;
        int first_index;
    };

    // A cache's SolidOverlay geometry over its vertex buffer: the edge lines, grouped by face id in ascending runs,
    // then the portal plane triangles
    struct SolidOverlayIndices
    {
        ComPtr<ID3D11Buffer> index_buffer;
        int num_edge_indices = 0;
        int num_portal_plane_indices = 0;
        std::vector<SolidEdgeRun> edge_runs;
    };

    class GRenderCache
    {
    public:
        GRenderCache(SolidBatches batches, ShadowCasterBatches shadow_casters, SolidGeometryBuffers geometry_buffers,
                     SolidOverlayIndices overlay) :
            batches_{batches}, shadow_casters_{std::move(shadow_casters)}, geometry_buffers_{geometry_buffers},
            overlay_{std::move(overlay)}
        {}

        void render(FaceRenderType what, RenderContext& context);
        void render_overlay(SolidOverlay what, RenderContext& context, std::span<const int> hidden_edge_face_ids);
        void draw_shadow_casters(RenderContext& render_context, ShadowCasterPass& pass);

        bool has_batches(FaceRenderType what)
        {
            return !batches_.get_batches(what).empty();
        }

        bool has_terrain_batches()
        {
            return !batches_.get_terrain_batches().empty();
        }

        // bind(batch) readies the terrain shader's inputs for a batch; false skips its draw.
        template<typename F>
        void render_terrain(RenderContext& render_context, F&& bind)
        {
            geometry_buffers_.bind_buffers(render_context);
            for (const TerrainBatch& b : batches_.get_terrain_batches()) {
                if (bind(b)) {
                    render_context.draw_indexed(b.num_indices, b.start_index, b.base_vertex);
                }
            }
        }

    private:
        SolidBatches batches_;
        ShadowCasterBatches shadow_casters_;
        SolidGeometryBuffers geometry_buffers_;
        SolidOverlayIndices overlay_;
    };

    void GRenderCache::render(FaceRenderType what, RenderContext& render_context)
    {
        auto& batches = batches_.get_batches(what);

        if (batches.empty()) {
            return;
        }

        geometry_buffers_.bind_buffers(render_context);
        // World geometry UVs are authored for pow2 texture dimensions on old GPUs,
        // so suppress UV scaling for this entire pass
        render_context.set_suppress_texture_uv_scale(true);
        // Exempt glass, grating, and other see-through textures from picmip.
        RenderContext::ScopedPicmipActive picmip_scope{render_context,
            render_context.picmip_active() && what != FaceRenderType::alpha};
        // A level with no stock lightmaps section leaves every stock page handle pointing at the
        // engine's synthesised page, whose texture it never writes. -1 resolves to the neutral
        // grey the shader doubles to 1, so what has no alpine chart there renders fullbright.
        const int synth_page_bm = engine::af_lightmap_synthesized_page_bm();
        for (SolidBatch& b : batches) {
            bool lightmap_only = rf::gr::show_lightmaps && what != FaceRenderType::alpha;
            render_context.set_mode(b.mode, {255, 255, 255, 255}, lightmap_only);
            const int lightmap_bm = synth_page_bm != -1 && b.textures[1] == synth_page_bm ? -1 : b.textures[1];
            const int detail_material = engine::detail_material(
                what == FaceRenderType::liquid ? engine::DetailDraw::liquid_surface : engine::DetailDraw::level_face,
                b.mode.get_alpha_blend(), b.textures[0]);
            const bool solid_surface = b.detail && what != FaceRenderType::liquid;
            render_context.set_textures(b.textures[0], lightmap_bm, b.detail, detail_material, solid_surface,
                                        b.detail ? 1.0f : 0.0f, solid_surface ? 1.0f : 0.0f, solid_surface,
                                        what == FaceRenderType::liquid ? render_context.liquid_reflection_plane()
                                                                       : b.reflection_plane, solid_surface);
            render_context.draw_indexed(b.num_indices, b.start_index, b.base_vertex);
        }
        render_context.set_suppress_texture_uv_scale(false);
    }

    void GRenderCache::draw_shadow_casters(RenderContext& render_context, ShadowCasterPass& pass)
    {
        if (shadow_casters_.opaque.empty() && shadow_casters_.cutouts.empty()) {
            return;
        }
        geometry_buffers_.bind_buffers(render_context);
        // A lamp set into the surface it lights shines out through the back of its faces
        pass.set_two_sided(false);
        for (const ShadowCasterBatches::Range& range : shadow_casters_.opaque) {
            pass.draw_opaque(range.num_indices, range.start_index, 0);
        }
        if (!shadow_casters_.cutouts.empty()) {
            render_context.set_suppress_texture_uv_scale(true);
            pass.set_two_sided(true);
            for (const ShadowCasterBatches::Cutout& cutout : shadow_casters_.cutouts) {
                pass.draw_cutout(cutout.texture, cutout.range.num_indices, cutout.range.start_index, 0);
            }
            render_context.set_suppress_texture_uv_scale(false);
        }
    }

    void GRenderCache::render_overlay(SolidOverlay what, RenderContext& render_context,
                                      std::span<const int> hidden_edge_face_ids)
    {
        const bool edges = what == SolidOverlay::edges;
        const int num_indices = edges ? overlay_.num_edge_indices : overlay_.num_portal_plane_indices;
        if (num_indices == 0) {
            return;
        }
        geometry_buffers_.bind_buffers(render_context);
        render_context.set_index_buffer(overlay_.index_buffer, DXGI_FORMAT_R32_UINT);
        render_context.set_primitive_topology(edges ? D3D11_PRIMITIVE_TOPOLOGY_LINELIST
                                                    : D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        if (!edges) {
            render_context.draw_indexed(num_indices, overlay_.num_edge_indices, 0);
            return;
        }
        // Both ascend, so the edges left drawn are the gaps between the hidden runs
        const std::vector<SolidEdgeRun>& runs = overlay_.edge_runs;
        int start = 0;
        const auto hide = [&](std::vector<SolidEdgeRun>::const_iterator run) {
            if (run->first_index > start) {
                render_context.draw_indexed(run->first_index - start, start, 0);
            }
            start = std::next(run) == runs.end() ? num_indices : std::next(run)->first_index;
        };
        if (hidden_edge_face_ids.size() < runs.size()) {
            auto run = runs.begin();
            for (int face_id : hidden_edge_face_ids) {
                run = std::lower_bound(run, runs.end(), face_id,
                    [](const SolidEdgeRun& r, int id) { return r.face_id < id; });
                if (run == runs.end()) {
                    break;
                }
                if (run->face_id == face_id) {
                    hide(run);
                }
            }
        }
        else {
            for (auto run = runs.begin(); run != runs.end(); ++run) {
                if (std::binary_search(hidden_edge_face_ids.begin(), hidden_edge_face_ids.end(), run->face_id)) {
                    hide(run);
                }
            }
        }
        if (num_indices > start) {
            render_context.draw_indexed(num_indices - start, start, 0);
        }
    }

    class GRenderCacheBuilder
    {
    private:
        // render_type, texture_1, texture_2, reflection plane
        using FaceBatchKey = std::tuple<FaceRenderType, int, int, int>;
        // render_type, texture_1, texture_2, mode
        using DecalPolyBatchKey = std::tuple<FaceRenderType, int, int, rf::gr::Mode>;

        int num_verts_ = 0;
        int num_inds_ = 0;
        std::map<FaceBatchKey, std::vector<rf::GFace*>> batched_faces_;
        std::map<DecalPolyBatchKey, std::vector<rf::DecalPoly*>> batched_decal_polys_;
        // (terrain index, crater texture or no_crater_texture) -> its faces in this room with their kind
        std::map<std::pair<int, int>, std::vector<std::pair<rf::GFace*, alpine_terrain::FaceKind>>> terrain_faces_;
        // The portal faces left out that SolidCacheOptions::portal_planes_built keeps as planes
        std::vector<rf::GFace*> portal_plane_faces_;
        SolidCacheOptions options_;
        // Set only for caches that may draw terrain batches
        TerrainRenderer* terrain_renderer_ = nullptr;
        const AlpineTerrainRoomRef* terrain_room_ = nullptr;
        alpine_terrain::GridView terrain_grid_{};
        bool is_sky_ = false;
        bool is_sky_fix_ = engine::is_sky_fix_level();
        rf::GSolid* solid_ = nullptr;
        // The surface index of each face add_face() found an alpine chart for, so build() cannot reach a
        // different answer if is_sky_ flips between them.
        std::unordered_map<rf::GFace*, int> af_surfaces_;
        // Likewise the overflow chart of each surfaceless face add_face() found one for.
        std::unordered_map<rf::GFace*, AfOverflowFace> af_overflow_;

        // The alpine chart placement of `face` as add_face() decided it; none keeps its stock lightmap UVs.
        struct AfFacePlacement
        {
            enum class Kind
            {
                none,
                surface,
                overflow,
            };
            Kind kind = Kind::none;
            AfLightmapFace surface;
            AfOverflowFace overflow;
        };
        AfFacePlacement af_face_placement(rf::GFace* face);
        static void af_vertex_lightmap(const AfFacePlacement& placement, const rf::GFaceVertex* fvert,
                                       GpuVertex& gpu_vert);

    public:
        explicit GRenderCacheBuilder(const SolidCacheOptions& options) :
            options_{options}
        {}

        void enable_terrain(TerrainRenderer& terrain_renderer)
        {
            terrain_renderer_ = &terrain_renderer;
        }

        void add_solid(rf::GSolid* solid);
        void add_room(rf::GRoom* room, rf::GSolid* solid, bool with_detail_rooms = false);
        void add_face(rf::GFace* face, rf::GSolid* solid, bool can_reflect = false);
        GRenderCache build(ID3D11Device* device);

        int get_num_verts() const
        {
            return num_verts_;
        }

        int get_num_inds() const
        {
            return num_inds_;
        }

        int get_num_batches() const
        {
            return batched_faces_.size() + batched_decal_polys_.size() + terrain_faces_.size();
        }

        friend class GRenderCache;
    };

    static rf::Vector3 calculate_face_vertex_normal(rf::GFaceVertex* fvert, rf::GFace* face)
    {
        rf::Vector3 normal = face->plane.normal;
        bool normalize = false;
        for (rf::GFace* adj_face : fvert->vertex->adjacent_faces) {
            if (adj_face != face && (adj_face->attributes.group_id & face->attributes.group_id) != 0) {
                normal += adj_face->plane.normal;
                normalize = true;
            }
        }
        if (normalize) {
            normal.normalize();
        }
        return normal;
    }

    void GRenderCacheBuilder::add_solid(rf::GSolid* solid)
    {
        solid_ = solid;
        link_faces_to_texture_movers(solid->face_list, solid);
        for (rf::GFace& face : solid->face_list) {
            add_face(&face, solid);
        }
    }

    void GRenderCacheBuilder::add_room(rf::GRoom* room, rf::GSolid* solid, bool with_detail_rooms)
    {
        solid_ = solid;
        if (room->is_sky) {
            is_sky_ = true;
        }
        terrain_room_ = nullptr;
        if (terrain_renderer_ && !is_sky_ && room->is_detail) {
            const AlpineTerrainRoomRef* ref = engine::terrain_find_room(room);
            if (ref && terrain_renderer_->prepare(ref->terrain)) {
                terrain_room_ = ref;
                terrain_grid_ = engine::terrain_grid(engine::terrains()[ref->terrain]);
            }
        }
        link_faces_to_texture_movers(room->face_list, solid);
        for (rf::GFace& face : room->face_list) {
            add_face(&face, solid, !is_sky_);
        }
        // Only iterate detail_rooms for non-detail rooms. Detail rooms should never
        // have sub-detail rooms in Red Faction. After RF2-style geomod, the boolean
        // engine may corrupt the detail_rooms VArray on detail rooms, causing infinite
        // recursion if we iterate it unconditionally.
        if (with_detail_rooms && !room->is_detail) {
            for (rf::GRoom* detail_room : room->detail_rooms) {
                if (detail_room->face_list.empty()) {
                    continue; // skip destroyed breakable detail rooms
                }
                if (engine::terrain_is_separate_chunk(room, detail_room)) {
                    continue;
                }
                add_room(detail_room, solid);
            }
        }
    }

    static inline FaceRenderType determine_face_render_type(rf::GFace* face)
    {
        if (face->attributes.is_liquid()) {
            return FaceRenderType::liquid;
        }
        if (face->attributes.is_see_thru()) {
            return FaceRenderType::alpha;
        }
        return FaceRenderType::opaque;
    }

    void GRenderCacheBuilder::add_face(rf::GFace* face, rf::GSolid* solid, bool can_reflect)
    {
        // Drop "Show Sky" flag from skybox faces in levels where it causes issues
        if (is_sky_ && face->attributes.is_show_sky() && is_sky_fix_) {
            face->attributes.flags &= ~rf::FACE_SHOW_SKY;
        }
        if (!should_render_face(face, options_)) {
            if (options_.portal_planes_built && face->attributes.is_portal()) {
                SolidCacheOptions as_drawn = options_;
                as_drawn.portal_faces_drawn = true;
                if (should_render_face(face, as_drawn)) {
                    portal_plane_faces_.push_back(face);
                }
            }
            return;
        }
        FaceRenderType render_type = determine_face_render_type(face);
        int face_tex = face->attributes.bitmap_id;
        int lightmap_tex = -1;
        int af_chart = -1;
        const bool lightmapped = options_.display_mode == SolidDisplayMode::normal;
        if (!is_sky_ && render_type != FaceRenderType::liquid && face->attributes.surface_index >= 0) {
            if (face->attributes.surface_index >= solid->surfaces.size()) {
                xlog::warn("add_face: surface_index {} out of bounds (size {}), skipping face",
                    face->attributes.surface_index, solid->surfaces.size());
                return;
            }
            rf::GSurface* surface = solid->surfaces[face->attributes.surface_index];
            if (!surface || !surface->lightmap) {
                xlog::warn("add_face: null surface or lightmap at surface_index {}, skipping face",
                    face->attributes.surface_index);
                return;
            }
            lightmap_tex = lightmapped ? surface->lightmap->bm_handle : -1;
            AfLightmapFace af_face;
            if (lightmapped && engine::af_lightmap_face_setup(solid, face->attributes.surface_index, af_face)) {
                af_chart = af_face.chart;
                af_surfaces_[face] = face->attributes.surface_index;
            }
        }
        else if (lightmapped && !is_sky_ && render_type != FaceRenderType::liquid && face->attributes.surface_index < 0
            && !(terrain_room_ && render_type == FaceRenderType::opaque)) {
            AfOverflowFace overflow;
            if (engine::af_lightmap_overflow_face(solid, face, overflow)) {
                af_chart = overflow.chart;
                af_overflow_[face] = overflow;
            }
        }
        const bool flat = is_flat_display_mode(options_.display_mode);
        if (flat) {
            face_tex = -1;
        }
        // Charted faces all sample the same atlas, so the stock page they were derived from does
        // not have to split them into batches. The key stays negative-but-not--1 so the alpha
        // render mode a face gets is still the one it would have had.
        FaceBatchKey key = std::make_tuple(render_type, face_tex,
                                           af_chart >= 0 ? af_lightmap_batch_key : lightmap_tex,
                                           can_reflect ? engine::reflection_plane(*face) : -1);
        // Terrain shading covers the chunk's faces with no surface: the ones Build Geometry emitted and
        // the crater faces RF2 carving adds. Anything else in a chunk room keeps the ordinary batches.
        std::vector<std::pair<rf::GFace*, alpine_terrain::FaceKind>>* terrain_list = nullptr;
        if (terrain_room_ && render_type == FaceRenderType::opaque && face->attributes.surface_index < 0) {
            const alpine_terrain::FaceKind kind = engine::terrain_face_kind(terrain_grid_, *face);
            const int crater_texture =
                kind == alpine_terrain::FaceKind::crater ? std::max(face_tex, -1) : no_crater_texture;
            terrain_list = &terrain_faces_[{terrain_room_->terrain, crater_texture}];
            terrain_list->emplace_back(face, kind);
        }
        else {
            batched_faces_[key].push_back(face);
        }
        auto remove_face = [&]() {
            if (terrain_list) {
                terrain_list->pop_back();
            }
            else {
                batched_faces_[key].pop_back();
            }
        };
        auto fvert = face->edge_loop;
        int num_fverts = 0;
        while (fvert) {
            ++num_fverts;
            if (num_fverts > rf::max_face_vertices) {
                xlog::error("add_face: edge_loop exceeds {} vertices, likely corrupted", rf::max_face_vertices);
                remove_face();
                return;
            }
            fvert = fvert->next;
            if (fvert == face->edge_loop) {
                break;
            }
        }
        if (num_fverts < 3) {
            // Degenerate face, remove from batch
            remove_face();
            return;
        }
        // A flat display mode colours the face, not what lies on it
        rf::DecalPoly* dp = flat || options_.level_decals_hidden ? nullptr : face->decal_list;
        int num_dp = 0;
        while (dp) {
            if (dp->my_decal->flags & rf::DF_LEVEL_DECAL) {
                rf::gr::Mode mode = determine_decal_mode(dp->my_decal);
                // a level decal is lit by the chart of the face it lies on, when its mode takes a lightmap at all
                std::array<int, 2> textures = normalize_texture_handles_for_mode(
                    mode, {dp->my_decal->bitmap_id, af_chart >= 0 ? af_lightmap_batch_key : lightmap_tex});
                DecalPolyBatchKey dp_key = std::make_tuple(render_type, textures[0], textures[1], mode);
                batched_decal_polys_[dp_key].push_back(dp);
                ++num_dp;
            }
            dp = dp->next_for_face;
        }
        num_verts_ += (1 + num_dp) * num_fverts;
        num_inds_ += (1 + num_dp) * (num_fverts - 2) * 3;
    }

    GRenderCacheBuilder::AfFacePlacement GRenderCacheBuilder::af_face_placement(rf::GFace* face)
    {
        AfFacePlacement placement;
        if (auto it = af_surfaces_.find(face); it != af_surfaces_.end()) {
            if (engine::af_lightmap_face_setup(solid_, it->second, placement.surface)) {
                placement.kind = AfFacePlacement::Kind::surface;
            }
        }
        else if (auto it = af_overflow_.find(face); it != af_overflow_.end()) {
            placement.overflow = it->second;
            placement.kind = AfFacePlacement::Kind::overflow;
        }
        return placement;
    }

    void GRenderCacheBuilder::af_vertex_lightmap(const AfFacePlacement& placement, const rf::GFaceVertex* fvert,
                                                 GpuVertex& gpu_vert)
    {
        const rf::Vector3& pos = fvert->vertex->pos;
        if (placement.kind == AfFacePlacement::Kind::surface) {
            // Re-projected from the surface's own affine: the per-vertex UVs the RFL stores are clamped into
            // the stock fragment and would shear a refined chart.
            engine::af_lightmap_face_texel(placement.surface, pos, gpu_vert.u1, gpu_vert.v1);
            gpu_vert.lm_chart = static_cast<float>(placement.surface.chart);
            return;
        }
        if (placement.kind == AfFacePlacement::Kind::overflow
            && engine::af_lightmap_overflow_texel(placement.overflow, pos, gpu_vert.u1, gpu_vert.v1)) {
            gpu_vert.lm_chart = static_cast<float>(placement.overflow.chart);
            return;
        }
        gpu_vert.u1 = fvert->lightmap_u;
        gpu_vert.v1 = fvert->lightmap_v;
        gpu_vert.lm_chart = -1.0f;
    }

    static void report_long_edge_loop()
    {
        xlog::error("build: edge_loop exceeds {} vertices", rf::max_face_vertices);
    }

    // Appends `face` as a triangle fan: fill(vertex, fvert, index) sets each vertex. A loop longer than
    // max_verts calls on_overflow and keeps the fan emitted so far.
    template<typename Overflow, typename Fill>
    static void emit_face_fan(rf::GFace* face, std::vector<GpuVertex>& vb_data, std::vector<uint32_t>& ib_data,
        std::size_t base_vertex, int max_verts, Overflow&& on_overflow, Fill&& fill)
    {
        auto face_start_index = static_cast<uint32_t>(vb_data.size() - base_vertex);
        int fvert_index = 0;
        auto fvert = face->edge_loop;
        while (fvert) {
            if (fvert_index >= max_verts) {
                on_overflow();
                break;
            }
            fill(vb_data.emplace_back(), fvert, fvert_index);
            if (fvert_index >= 2) {
                ib_data.emplace_back(face_start_index);
                ib_data.emplace_back(face_start_index + fvert_index - 1);
                ib_data.emplace_back(face_start_index + fvert_index);
            }
            ++fvert_index;

            fvert = fvert->next;
            if (fvert == face->edge_loop) {
                break;
            }
        }
    }

    // A level decal poly holds UVs for at most 25 face vertices and a longer face gets none, so derive them as stock's
    // decal clip does, tiling shift included. Returns false when the poly holds them.
    static bool derive_level_decal_uvs(const rf::DecalPoly& dp, std::vector<rf::Vector2>& uvs)
    {
        const rf::GDecal& decal = *dp.my_decal;
        float u_scale = 1.0f;
        float v_scale = 1.0f;
        if (decal.flags & rf::DF_TILING_U) {
            u_scale = decal.width.x / decal.width.y * decal.tiling_scale;
        }
        else if (decal.flags & rf::DF_TILING_V) {
            v_scale = decal.width.y / decal.width.x * decal.tiling_scale;
        }
        uvs.clear();
        auto fvert = dp.face->edge_loop;
        while (fvert && static_cast<int>(uvs.size()) < rf::max_face_vertices) {
            const rf::Vector3& pos = fvert->vertex->pos;
            uvs.push_back({-decal.decal_poly_planes[5].distance_to_point(pos) / decal.width.x * u_scale,
                           -decal.decal_poly_planes[0].distance_to_point(pos) / decal.width.y * v_scale});
            fvert = fvert->next;
            if (fvert == dp.face->edge_loop) {
                break;
            }
        }
        if (uvs.size() <= std::size(dp.uvs)) {
            return false;
        }
        // Stock shifts only v when both tilings are set
        const int tiling = decal.flags & (rf::DF_TILING_U | rf::DF_TILING_V);
        if (tiling) {
            const bool shift_u = tiling == rf::DF_TILING_U;
            float min_coord = std::numeric_limits<float>::max();
            bool out_of_range = false;
            for (const rf::Vector2& uv : uvs) {
                const float coord = shift_u ? uv.x : uv.y;
                out_of_range = out_of_range || !(coord >= 0.0f && coord <= 1.0f);
                min_coord = std::min(min_coord, coord);
            }
            if (out_of_range) {
                const float shift = static_cast<float>(static_cast<int>(std::floor(min_coord)));
                for (rf::Vector2& uv : uvs) {
                    (shift_u ? uv.x : uv.y) -= shift;
                }
            }
        }
        return true;
    }

    // The edge lines of the face fan just appended at vb_data[first, end), as absolute vertex indices
    static void append_face_edges(std::vector<uint32_t>& edge_ib, std::size_t first, std::size_t end)
    {
        const std::size_t num_verts = end - first;
        if (num_verts < 3) {
            return;
        }
        for (std::size_t i = 0; i < num_verts; ++i) {
            edge_ib.push_back(static_cast<uint32_t>(first + i));
            edge_ib.push_back(static_cast<uint32_t>(first + (i + 1) % num_verts));
        }
    }

    GRenderCache GRenderCacheBuilder::build(ID3D11Device* device)
    {
        SolidBatches batches;
        ShadowCasterBatches shadow_casters;
        std::vector<GpuVertex> vb_data;
        std::vector<uint32_t> ib_data;
        vb_data.reserve(num_verts_);
        ib_data.reserve(num_inds_);
        std::vector<uint32_t> overlay_ib;
        struct EdgeLoop
        {
            int face_id;
            std::size_t first_vertex;
            std::size_t end_vertex;
        };
        std::vector<EdgeLoop> edge_loops;

        for (auto& e : batched_faces_) {
            const GRenderCacheBuilder::FaceBatchKey& key = e.first;
            auto& faces = e.second;
            auto [render_type, texture_1, texture_2, reflection_plane] = key;
            std::size_t start_index = ib_data.size();
            constexpr std::size_t base_vertex = 0;

            for (rf::GFace* face : faces) {
                if (!face->edge_loop) continue;
                rf::GTextureMover* texture_mover = face->attributes.texture_mover;
                float u_pan_speed = texture_mover ? texture_mover->u_pan_speed : 0.0f;
                float v_pan_speed = texture_mover ? texture_mover->v_pan_speed : 0.0f;
                const AfFacePlacement placement = af_face_placement(face);
                const int diffuse = display_face_diffuse(options_.display_mode, face);
                const std::size_t first_vertex = vb_data.size();
                emit_face_fan(face, vb_data, ib_data, base_vertex, rf::max_face_vertices, report_long_edge_loop,
                    [&](GpuVertex& gpu_vert, rf::GFaceVertex* fvert, int) {
                        gpu_vert.x = fvert->vertex->pos.x;
                        gpu_vert.y = fvert->vertex->pos.y;
                        gpu_vert.z = fvert->vertex->pos.z;
                        rf::Vector3 normal = calculate_face_vertex_normal(fvert, face);
                        gpu_vert.norm = {normal.x, normal.y, normal.z};
                        gpu_vert.diffuse = diffuse;
                        gpu_vert.u0 = fvert->texture_u;
                        gpu_vert.v0 = fvert->texture_v;
                        af_vertex_lightmap(placement, fvert, gpu_vert);
                        gpu_vert.u0_pan_speed = u_pan_speed;
                        gpu_vert.v0_pan_speed = v_pan_speed;
                    });
                if (options_.edges_built) {
                    edge_loops.push_back({face->attributes.face_id, first_vertex, vb_data.size()});
                }
            }
            std::size_t num_indices = ib_data.size() - start_index;
            if (num_indices > 0) {
                std::array<int, 2> textures = {texture_1, texture_2};
                rf::gr::Mode mode = is_flat_display_mode(options_.display_mode)
                    ? flat_display_face_mode(options_.display_mode)
                    : determine_face_mode(render_type, texture_2 != -1, is_sky_);
                batches.get_batches(render_type).emplace_back(
                    start_index, num_indices, base_vertex, textures, mode, true, reflection_plane
                );
                if (!options_.shadow_casters_left_out) {
                    const AtxSpec::Render* render = engine::texture_render_params(texture_1);
                    const bool grate = render_type == FaceRenderType::alpha
                        && std::ranges::all_of(faces, [](const rf::GFace* face) {
                               return face->attributes.is_shoot_thru();
                           });
                    const int start = static_cast<int>(start_index);
                    const int count = static_cast<int>(num_indices);
                    if (grate || (render_type == FaceRenderType::opaque && render && render->alpha_test > 0.0f)) {
                        shadow_casters.cutouts.push_back({{start, count}, texture_1});
                    }
                    else if (render_type == FaceRenderType::opaque) {
                        shadow_casters.add_opaque(start, count);
                    }
                }
            }
        }
        std::vector<rf::Vector2> derived_uvs;
        for (auto& e : batched_decal_polys_) {
            const GRenderCacheBuilder::DecalPolyBatchKey& key = e.first;
            auto& dps = e.second;
            auto [render_type, texture_1, texture_2, mode] = key;
            std::size_t start_index = ib_data.size();
            std::size_t base_vertex = vb_data.size();

            for (rf::DecalPoly* dp : dps) {
                rf::GDecal* decal = dp->my_decal;
                rf::ubyte alpha = engine::rfl_version_minimum(304) ? decal->alpha : 255;
                int diffuse = pack_color(rf::Color{255, 255, 255, alpha});
                auto face = dp->face;
                if (!face->edge_loop) continue;
                const AfFacePlacement placement = texture_2 != -1 ? af_face_placement(face) : AfFacePlacement{};
                const bool derived = derive_level_decal_uvs(*dp, derived_uvs);
                const rf::Vector2* uvs = derived ? derived_uvs.data() : dp->uvs;
                const int num_uvs = static_cast<int>(derived ? derived_uvs.size() : std::size(dp->uvs));
                emit_face_fan(face, vb_data, ib_data, base_vertex, num_uvs,
                    [num_uvs] {
                        xlog::error("build decal: face has more vertices than decal uvs capacity ({})", num_uvs);
                    },
                    [&](GpuVertex& gpu_vert, rf::GFaceVertex* fvert, int fvert_index) {
                        gpu_vert.x = fvert->vertex->pos.x;
                        gpu_vert.y = fvert->vertex->pos.y;
                        gpu_vert.z = fvert->vertex->pos.z;
                        rf::Vector3 normal = calculate_face_vertex_normal(fvert, face);
                        gpu_vert.norm = {normal.x, normal.y, normal.z};
                        gpu_vert.diffuse = diffuse;
                        gpu_vert.u0 = uvs[fvert_index].x;
                        gpu_vert.v0 = uvs[fvert_index].y;
                        gpu_vert.u0_pan_speed = 0.0f;
                        gpu_vert.v0_pan_speed = 0.0f;
                        af_vertex_lightmap(placement, fvert, gpu_vert);
                    });
            }
            std::size_t num_indices = ib_data.size() - start_index;
            if (num_indices > 0) {
                std::array<int, 2> textures = {texture_1, texture_2};
                batches.get_batches(render_type).emplace_back(
                    start_index, num_indices, base_vertex, textures, mode, false
                );
            }
        }
        for (auto& [key, faces] : terrain_faces_) {
            const auto [terrain, crater_texture] = key;
            std::size_t start_index = ib_data.size();
            constexpr std::size_t base_vertex = 0;

            for (auto [face, kind] : faces) {
                if (!face->edge_loop) continue;
                emit_face_fan(face, vb_data, ib_data, base_vertex, rf::max_face_vertices, report_long_edge_loop,
                    [&](GpuVertex& gpu_vert, rf::GFaceVertex* fvert, int) {
                        gpu_vert.x = fvert->vertex->pos.x;
                        gpu_vert.y = fvert->vertex->pos.y;
                        gpu_vert.z = fvert->vertex->pos.z;
                        // Crater faces take the flat face normal like the CPU sampler: carving leaves group_id
                        // -1, so smoothing would blend in adjacent top and wall faces.
                        rf::Vector3 normal = kind == alpine_terrain::FaceKind::crater
                            ? face->plane.normal
                            : calculate_face_vertex_normal(fvert, face);
                        gpu_vert.norm = {normal.x, normal.y, normal.z};
                        gpu_vert.diffuse = 0xFFFFFFFF;
                        gpu_vert.u0 = fvert->texture_u;
                        gpu_vert.v0 = fvert->texture_v;
                        gpu_vert.u0_pan_speed = 0.0f;
                        gpu_vert.v0_pan_speed = 0.0f;
                        gpu_vert.u1 = 0.0f;
                        gpu_vert.v1 = 0.0f;
                        // The terrain shader's face kind: 0 top, 1 underside, 2 crater
                        static_assert(static_cast<int>(alpine_terrain::FaceKind::top) == 0
                            && static_cast<int>(alpine_terrain::FaceKind::underside) == 1
                            && static_cast<int>(alpine_terrain::FaceKind::crater) == 2);
                        gpu_vert.lm_chart = static_cast<float>(kind);
                    });
            }
            std::size_t num_indices = ib_data.size() - start_index;
            if (num_indices > 0) {
                batches.get_terrain_batches().push_back({static_cast<int>(start_index),
                    static_cast<int>(num_indices), static_cast<int>(base_vertex), terrain, crater_texture});
                if (!options_.shadow_casters_left_out) {
                    shadow_casters.add_opaque(static_cast<int>(start_index), static_cast<int>(num_indices));
                }
            }
        }
        SolidOverlayIndices overlay;
        std::stable_sort(edge_loops.begin(), edge_loops.end(),
            [](const EdgeLoop& a, const EdgeLoop& b) { return a.face_id < b.face_id; });
        for (const EdgeLoop& loop : edge_loops) {
            if (overlay.edge_runs.empty() || overlay.edge_runs.back().face_id != loop.face_id) {
                overlay.edge_runs.push_back({loop.face_id, static_cast<int>(overlay_ib.size())});
            }
            append_face_edges(overlay_ib, loop.first_vertex, loop.end_vertex);
        }
        overlay.num_edge_indices = static_cast<int>(overlay_ib.size());
        for (rf::GFace* face : portal_plane_faces_) {
            if (!face->edge_loop) continue;
            emit_face_fan(face, vb_data, overlay_ib, 0, rf::max_face_vertices, report_long_edge_loop,
                [face](GpuVertex& gpu_vert, rf::GFaceVertex* fvert, int) {
                    gpu_vert.x = fvert->vertex->pos.x;
                    gpu_vert.y = fvert->vertex->pos.y;
                    gpu_vert.z = fvert->vertex->pos.z;
                    gpu_vert.norm = {face->plane.normal.x, face->plane.normal.y, face->plane.normal.z};
                    gpu_vert.diffuse = 0xFFFFFFFF;
                });
        }
        overlay.num_portal_plane_indices = static_cast<int>(overlay_ib.size()) - overlay.num_edge_indices;

        SolidGeometryBuffers geometry_buffers{vb_data, ib_data, device};
        // Without solid indices there is no vertex buffer either
        if (!overlay_ib.empty() && !ib_data.empty()) {
            CD3D11_BUFFER_DESC desc{
                static_cast<UINT>(sizeof(overlay_ib[0]) * overlay_ib.size()),
                D3D11_BIND_INDEX_BUFFER,
                D3D11_USAGE_IMMUTABLE,
            };
            D3D11_SUBRESOURCE_DATA subres_data{overlay_ib.data(), 0, 0};
            DF_GR_D3D11_CHECK_HR(device->CreateBuffer(&desc, &subres_data, &overlay.index_buffer));
        }
        else {
            overlay = {};
        }
        return GRenderCache{batches, std::move(shadow_casters), geometry_buffers, std::move(overlay)};
    }

    class RoomRenderCache
    {
    public:
        RoomRenderCache(rf::GSolid* solid, rf::GRoom* room, const SolidCacheOptions& options, bool holds_detail_rooms,
                        ID3D11Device* device);
        ~RoomRenderCache() {}
        void render(FaceRenderType render_type, ID3D11Device* device, RenderContext& context);
        // The cache render() would draw, rebuilt first as it would be
        GRenderCache* current(ID3D11Device* device);
        void mark_after_boolean();
        void add_detail_rooms(ID3D11Device* device);

        rf::GRoom* room() const
        {
            return room_;
        }

        // Changes with each rebuild; none while one is due
        std::optional<int> build_id() const
        {
            return state_ == 2 ? std::nullopt : std::optional{build_id_};
        }

        bool holds_detail_rooms() const
        {
            return holds_detail_rooms_;
        }

    private:
        char padding_[0x20];
        int state_ = 0; // modified by the game engine during geomod operation
        rf::GRoom* room_;
        rf::GSolid* solid_;
        SolidCacheOptions options_;
        bool holds_detail_rooms_;
        std::optional<GRenderCache> cache_;
        int build_id_ = 0;

        void update(ID3D11Device* device);
        bool invalid() const;
    };

    inline bool RoomRenderCache::invalid() const
    {
        static_assert(offsetof(RoomRenderCache, state_) == offsetof(rf::GCache, state), "Bad state_ offset");
        if (state_ != 0) {
            xlog::trace("room {} state {}", room_->room_index, state_);
        }
        return state_ == 2;
    }

    RoomRenderCache::RoomRenderCache(rf::GSolid* solid, rf::GRoom* room, const SolidCacheOptions& options,
        bool holds_detail_rooms, ID3D11Device* device) :
        room_(room), solid_(solid), options_(options), holds_detail_rooms_(holds_detail_rooms)
    {
        update(device);
    }


    void RoomRenderCache::update(ID3D11Device* device)
    {
        xlog::debug("RoomRenderCache::update room {} start (faces: {})",
            room_->room_index, room_->face_list.size());
        ++build_id_;
        GRenderCacheBuilder builder{options_};
        builder.add_room(room_, solid_, holds_detail_rooms_);

        if (builder.get_num_batches() == 0) {
            state_ = 0;
            xlog::debug("Skipping empty room {}", room_->room_index);
            return;
        }

        xlog::debug("Building render cache for room {} - verts {} inds {} batches {}", room_->room_index,
            builder.get_num_verts(), builder.get_num_inds(), builder.get_num_batches());

        cache_ = std::optional{builder.build(device)};
        xlog::debug("RoomRenderCache::update room {} complete", room_->room_index);

        state_ = 0;
    }

    void RoomRenderCache::render(FaceRenderType render_type, ID3D11Device* device, RenderContext& context)
    {
        if (invalid()) {
            xlog::debug("Room {} render cache invalidated! state={}", room_->room_index, state_);
            cache_.reset();
            update(device);
        }

        if (cache_) {
            cache_.value().render(render_type, context);
        }
    }

    GRenderCache* RoomRenderCache::current(ID3D11Device* device)
    {
        if (invalid()) {
            cache_.reset();
            update(device);
        }
        return cache_ ? &cache_.value() : nullptr;
    }

    void RoomRenderCache::mark_after_boolean()
    {
        if (state_ == 1) {
            state_ = 2;
        }
    }

    void RoomRenderCache::add_detail_rooms(ID3D11Device* device)
    {
        holds_detail_rooms_ = true;
        const bool boolean_pending = state_ == 1;
        cache_.reset();
        update(device);
        // The boolean in progress can still change the faces, so the rebuild at its end stays pending
        if (boolean_pending) {
            state_ = 1;
        }
    }

    // The surface of a room whose liquid is moving, cut out of the room's own faces each frame. The engine's face is
    // only rebuilt when the movement ends: that is a boolean over the level, followed by a rebuild of the room's cache.
    class MovingLiquidSurface
    {
    public:
        // Takes the material from the room's liquid face; invalid when it has none
        explicit MovingLiquidSurface(rf::GRoom* room);
        bool valid() const
        {
            return valid_;
        }
        // Fills the vertices for the surface at height y; false when it is too large to draw this way
        bool build(rf::GRoom* room, float y);
        bool empty() const
        {
            return inds_.empty();
        }
        bool upload(ID3D11Device* device, ID3D11DeviceContext* context);
        void render(RenderContext& render_context);

    private:
        // Where the plane cuts a face, from lower z to higher
        struct Segment
        {
            float x0, z0, x1, z1;
        };
        struct XZ
        {
            float x, z;
        };
        struct Crossing
        {
            float bottom, top;
        };

        static constexpr size_t max_vertices = 1 << 20;
        // Slabs thinner than this are skipped: nothing is visible between them and the next
        static constexpr float min_slab = 1e-5f;

        void add_face_segments(const rf::GFace& face, float y);
        void fill_slabs(float y);
        void emit_trapezoid(float y, float z_bottom, float z_top, const Crossing& left, const Crossing& right);
        void emit_vertex(float x, float y, float z, float normal_sign);
        static float x_at(const Segment& s, float z);
        static void ensure_buffer(ID3D11Device* device, ComPtr<ID3D11Buffer>& buffer, size_t& capacity,
                                  size_t needed, size_t element_size, UINT bind_flag);

        bool valid_ = false;
        int bitmap_ = -1;
        rf::gr::Mode mode_ = determine_face_mode(FaceRenderType::liquid, false, false);
        rf::Vector3 normal_{};
        // The face's texture coordinates as an affine function of (x, z) from (origin_x_, origin_z_)
        float origin_x_ = 0.0f, origin_z_ = 0.0f;
        float u_origin_ = 0.0f, v_origin_ = 0.0f;
        float u_dx_ = 0.0f, u_dz_ = 0.0f, v_dx_ = 0.0f, v_dz_ = 0.0f;
        // The face's winding in (x, z)
        bool flip_ = false;

        std::vector<XZ> points_;
        std::vector<Segment> segments_;
        std::vector<float> slab_zs_;
        std::vector<size_t> active_;
        std::vector<Crossing> crossings_;
        std::vector<GpuVertex> verts_;
        std::vector<uint32_t> inds_;
        ComPtr<ID3D11Buffer> vertex_buffer_;
        ComPtr<ID3D11Buffer> index_buffer_;
        size_t vertex_capacity_ = 0;
        size_t index_capacity_ = 0;
    };

    MovingLiquidSurface::MovingLiquidSurface(rf::GRoom* room)
    {
        const rf::GFace* liquid_face = nullptr;
        for (rf::GFace& face : room->face_list) {
            if (face.attributes.is_liquid() && face.edge_loop) {
                liquid_face = &face;
                break;
            }
        }
        if (!liquid_face) {
            return;
        }
        bitmap_ = liquid_face->attributes.bitmap_id;
        normal_ = liquid_face->plane.normal;

        std::vector<const rf::GFaceVertex*> loop;
        const rf::GFaceVertex* fvert = liquid_face->edge_loop;
        while (fvert && static_cast<int>(loop.size()) < rf::max_face_vertices) {
            loop.push_back(fvert);
            fvert = fvert->next;
            if (fvert == liquid_face->edge_loop) {
                break;
            }
        }
        if (loop.size() < 3) {
            return;
        }

        // The winding the face has, so the triangles are culled as the face's would be
        double area = 0.0;
        for (size_t i = 0; i < loop.size(); ++i) {
            const rf::Vector3& a = loop[i]->vertex->pos;
            const rf::Vector3& b = loop[(i + 1) % loop.size()]->vertex->pos;
            area += static_cast<double>(a.x) * b.z - static_cast<double>(b.x) * a.z;
        }
        flip_ = area < 0.0;

        // The texture coordinates are planar over the surface: fit them to the farthest vertex from the first, and
        // the one furthest off the line between them
        const rf::GFaceVertex* v0 = loop[0];
        const rf::Vector3& p0 = v0->vertex->pos;
        const rf::GFaceVertex* v1 = nullptr;
        float best_dist = 0.0f;
        for (const rf::GFaceVertex* v : loop) {
            const float dx = v->vertex->pos.x - p0.x;
            const float dz = v->vertex->pos.z - p0.z;
            const float dist = dx * dx + dz * dz;
            if (dist > best_dist) {
                best_dist = dist;
                v1 = v;
            }
        }
        if (!v1) {
            return;
        }
        const float ax = v1->vertex->pos.x - p0.x;
        const float az = v1->vertex->pos.z - p0.z;
        const rf::GFaceVertex* v2 = nullptr;
        float det = 0.0f;
        for (const rf::GFaceVertex* v : loop) {
            const float cross = ax * (v->vertex->pos.z - p0.z) - az * (v->vertex->pos.x - p0.x);
            if (std::abs(cross) > std::abs(det)) {
                det = cross;
                v2 = v;
            }
        }
        if (!v2 || std::abs(det) < 1e-6f) {
            return;
        }
        const float bx = v2->vertex->pos.x - p0.x;
        const float bz = v2->vertex->pos.z - p0.z;
        const auto solve = [&](float c0, float c1, float c2, float& d_dx, float& d_dz) {
            const float da = c1 - c0;
            const float db = c2 - c0;
            d_dx = (da * bz - az * db) / det;
            d_dz = (ax * db - da * bx) / det;
        };
        solve(v0->texture_u, v1->texture_u, v2->texture_u, u_dx_, u_dz_);
        solve(v0->texture_v, v1->texture_v, v2->texture_v, v_dx_, v_dz_);
        origin_x_ = p0.x;
        origin_z_ = p0.z;
        u_origin_ = v0->texture_u;
        v_origin_ = v0->texture_v;
        valid_ = true;
    }

    float MovingLiquidSurface::x_at(const Segment& s, float z)
    {
        // The endpoints exactly, so faces that share one meet there in every slab
        if (z == s.z0) {
            return s.x0;
        }
        if (z == s.z1) {
            return s.x1;
        }
        return s.x0 + (s.x1 - s.x0) * (z - s.z0) / (s.z1 - s.z0);
    }

    // Where the horizontal plane at y cuts the face. A vertex at y counts as above it, so a vertex on the plane never
    // makes a crossing of its own, and an edge shared by two faces is cut the same way by both.
    void MovingLiquidSurface::add_face_segments(const rf::GFace& face, float y)
    {
        points_.clear();
        const rf::GFaceVertex* const first = face.edge_loop;
        if (!first) {
            return;
        }
        const rf::GFaceVertex* fvert = first;
        int num_fverts = 0;
        do {
            const rf::GFaceVertex* next = fvert->next;
            if (!next) {
                break;
            }
            rf::Vector3 a = fvert->vertex->pos;
            rf::Vector3 b = next->vertex->pos;
            if ((a.y >= y) != (b.y >= y)) {
                // Lower end first, so both faces compute the same point
                if (a.y > b.y || (a.y == b.y && (a.x > b.x || (a.x == b.x && a.z > b.z)))) {
                    std::swap(a, b);
                }
                const float t = (y - a.y) / (b.y - a.y);
                points_.push_back({a.x + (b.x - a.x) * t, a.z + (b.z - a.z) * t});
            }
            fvert = next;
        } while (fvert != first && ++num_fverts < rf::max_face_vertices);

        if (points_.size() < 2) {
            return;
        }
        if (points_.size() > 2) {
            // A concave face is cut in several pieces: pair the crossings along the line the plane cuts it on
            float dir_x = face.plane.normal.z;
            float dir_z = -face.plane.normal.x;
            if (std::abs(dir_x) + std::abs(dir_z) < 1e-6f) {
                dir_x = 1.0f;
                dir_z = 0.0f;
            }
            std::sort(points_.begin(), points_.end(), [&](const XZ& l, const XZ& r) {
                return l.x * dir_x + l.z * dir_z < r.x * dir_x + r.z * dir_z;
            });
        }
        for (size_t i = 0; i + 1 < points_.size(); i += 2) {
            Segment s{points_[i].x, points_[i].z, points_[i + 1].x, points_[i + 1].z};
            if (s.z0 == s.z1) {
                continue;
            }
            if (s.z0 > s.z1) {
                std::swap(s.x0, s.x1);
                std::swap(s.z0, s.z1);
            }
            segments_.push_back(s);
        }
    }

    void MovingLiquidSurface::emit_vertex(float x, float y, float z, float normal_sign)
    {
        GpuVertex& v = verts_.emplace_back();
        v.x = x;
        v.y = y;
        v.z = z;
        v.norm = {normal_.x * normal_sign, normal_.y * normal_sign, normal_.z * normal_sign};
        v.diffuse = -1;
        const float dx = x - origin_x_;
        const float dz = z - origin_z_;
        v.u0 = u_origin_ + u_dx_ * dx + u_dz_ * dz;
        v.v0 = v_origin_ + v_dx_ * dx + v_dz_ * dz;
        v.u0_pan_speed = 0.0f;
        v.v0_pan_speed = 0.0f;
        v.u1 = 0.0f;
        v.v1 = 0.0f;
        v.lm_chart = -1.0f;
    }

    void MovingLiquidSurface::emit_trapezoid(float y, float z_bottom, float z_top, const Crossing& left,
                                             const Crossing& right)
    {
        // Counter-clockwise in (x, z) here, which is the unflipped winding
        const uint32_t order[6] = {0, 1, 2, 0, 2, 3};
        const uint32_t flipped[6] = {0, 2, 1, 0, 3, 2};
        // The engine keeps a flipped copy of the face, which is what shows the surface from below
        for (const bool back : {false, true}) {
            const auto base = static_cast<uint32_t>(verts_.size());
            const float sign = back ? -1.0f : 1.0f;
            emit_vertex(left.bottom, y, z_bottom, sign);
            emit_vertex(right.bottom, y, z_bottom, sign);
            emit_vertex(right.top, y, z_top, sign);
            emit_vertex(left.top, y, z_top, sign);
            for (uint32_t i : flip_ != back ? flipped : order) {
                inds_.push_back(base + i);
            }
        }
    }

    // The even-odd fill of the segments, one trapezoid between each pair of neighbouring crossings of a slab: the
    // region the room's walls enclose at this height, with no loops to chain
    void MovingLiquidSurface::fill_slabs(float y)
    {
        std::sort(segments_.begin(), segments_.end(), [](const Segment& l, const Segment& r) { return l.z0 < r.z0; });
        slab_zs_.clear();
        for (const Segment& s : segments_) {
            slab_zs_.push_back(s.z0);
            slab_zs_.push_back(s.z1);
        }
        std::sort(slab_zs_.begin(), slab_zs_.end());
        slab_zs_.erase(std::unique(slab_zs_.begin(), slab_zs_.end()), slab_zs_.end());

        active_.clear();
        size_t next = 0;
        for (size_t i = 0; i + 1 < slab_zs_.size(); ++i) {
            const float z_bottom = slab_zs_[i];
            const float z_top = slab_zs_[i + 1];
            while (next < segments_.size() && segments_[next].z0 <= z_bottom) {
                active_.push_back(next++);
            }
            // Every segment still active spans the slab, as the z values are all segments' ends
            active_.erase(std::remove_if(active_.begin(), active_.end(),
                                         [&](size_t s) { return segments_[s].z1 <= z_bottom; }),
                          active_.end());
            if (z_top - z_bottom < min_slab || active_.size() < 2) {
                continue;
            }
            crossings_.clear();
            for (size_t s : active_) {
                crossings_.push_back({x_at(segments_[s], z_bottom), x_at(segments_[s], z_top)});
            }
            std::sort(crossings_.begin(), crossings_.end(), [](const Crossing& l, const Crossing& r) {
                return l.bottom + l.top < r.bottom + r.top;
            });
            for (size_t c = 0; c + 1 < crossings_.size(); c += 2) {
                emit_trapezoid(y, z_bottom, z_top, crossings_[c], crossings_[c + 1]);
            }
            if (verts_.size() > max_vertices) {
                return;
            }
        }
    }

    bool MovingLiquidSurface::build(rf::GRoom* room, float y)
    {
        verts_.clear();
        inds_.clear();
        segments_.clear();
        for (rf::GFace& face : room->face_list) {
            if (!face.attributes.is_liquid()) {
                add_face_segments(face, y);
            }
        }
        fill_slabs(y);
        return verts_.size() <= max_vertices;
    }

    void MovingLiquidSurface::ensure_buffer(ID3D11Device* device, ComPtr<ID3D11Buffer>& buffer, size_t& capacity,
                                            size_t needed, size_t element_size, UINT bind_flag)
    {
        if (buffer && capacity >= needed) {
            return;
        }
        capacity = std::max({needed, capacity * 2, static_cast<size_t>(1024)});
        CD3D11_BUFFER_DESC desc{static_cast<UINT>(element_size * capacity), bind_flag, D3D11_USAGE_DYNAMIC,
                                D3D11_CPU_ACCESS_WRITE};
        DF_GR_D3D11_CHECK_HR(device->CreateBuffer(&desc, nullptr, &buffer));
    }

    bool MovingLiquidSurface::upload(ID3D11Device* device, ID3D11DeviceContext* context)
    {
        ensure_buffer(device, vertex_buffer_, vertex_capacity_, verts_.size(), sizeof(GpuVertex),
                      D3D11_BIND_VERTEX_BUFFER);
        ensure_buffer(device, index_buffer_, index_capacity_, inds_.size(), sizeof(uint32_t),
                      D3D11_BIND_INDEX_BUFFER);
        const auto write = [&](ID3D11Buffer* buffer, const void* data, size_t size) {
            D3D11_MAPPED_SUBRESOURCE mapped{};
            if (FAILED(context->Map(buffer, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
                return false;
            }
            std::memcpy(mapped.pData, data, size);
            context->Unmap(buffer, 0);
            return true;
        };
        return write(vertex_buffer_, verts_.data(), verts_.size() * sizeof(GpuVertex))
            && write(index_buffer_, inds_.data(), inds_.size() * sizeof(uint32_t));
    }

    // As GRenderCache::render draws a liquid batch
    void MovingLiquidSurface::render(RenderContext& render_context)
    {
        render_context.set_vertex_buffer(vertex_buffer_, sizeof(GpuVertex));
        render_context.set_index_buffer(index_buffer_, DXGI_FORMAT_R32_UINT);
        render_context.set_suppress_texture_uv_scale(true);
        RenderContext::ScopedPicmipActive picmip_scope{render_context, render_context.picmip_active()};
        render_context.set_mode(mode_, {255, 255, 255, 255}, rf::gr::show_lightmaps);
        const int detail_material =
            engine::detail_material(engine::DetailDraw::liquid_surface, mode_.get_alpha_blend(), bitmap_);
        render_context.set_textures(bitmap_, -1, true, detail_material, false, 1.0f, 0.0f, false,
                                    render_context.liquid_reflection_plane());
        render_context.draw_indexed(static_cast<int>(inds_.size()), 0, 0);
        render_context.set_suppress_texture_uv_scale(false);
    }

    SolidRenderer::SolidRenderer(ComPtr<ID3D11Device> device, ShaderManager& shader_manager,
        [[maybe_unused]] StateManager& state_manager, DynamicGeometryRenderer& dyn_geo_renderer,
        RenderContext& render_context, AfLightmapRenderer& af_lightmap_renderer) :
        device_{std::move(device)}, context_{render_context.device_context()}, terrain_renderer_{device_},
        dyn_geo_renderer_{dyn_geo_renderer}, render_context_(render_context),
        af_lightmap_renderer_{af_lightmap_renderer}
    {
        vertex_shader_ = shader_manager.get_vertex_shader(VertexShaderId::standard);
        pixel_shader_ = shader_manager.get_pixel_shader(PixelShaderId::standard);
        pixel_shader_no_gas_ = shader_manager.get_pixel_shader(PixelShaderId::standard_no_gas);
        terrain_pixel_shader_ = shader_manager.get_pixel_shader(PixelShaderId::terrain);
        terrain_pixel_shader_no_gas_ = shader_manager.get_pixel_shader(PixelShaderId::terrain_no_gas);
        terrain_pixel_shader_mirror_ = shader_manager.get_pixel_shader(PixelShaderId::terrain_mirror);
    }

    SolidRenderer::~SolidRenderer()
    {}

    static rf::gr::Mode dynamic_decal_mode{
        rf::gr::TEXTURE_SOURCE_CLAMP,
        rf::gr::COLOR_SOURCE_VERTEX,
        rf::gr::ALPHA_SOURCE_VERTEX_TIMES_TEXTURE,
        rf::gr::ALPHA_BLEND_ALPHA,
        rf::gr::ZBUFFER_TYPE_READ,
        rf::gr::FOG_ALLOWED,
    };

    static void render_face_dynamic_decals(rf::GFace* face)
    {
        constexpr int max_decal_poly_vertices = 25;
        static rf::Vector3 verts[max_decal_poly_vertices];
        static rf::Vector2 uvs[max_decal_poly_vertices];

        auto dp = face->decal_list;
        while (dp) {
            rf::GDecal* decal = dp->my_decal;
            if (!(decal->flags & rf::DF_LEVEL_DECAL)) {
                int nv = std::min(dp->nv, max_decal_poly_vertices);
                for (int i = 0; i < nv; ++i) {
                    verts[i] = dp->verts[i].pos;
                    uvs[i] = dp->verts[i].uv;
                }
                rf::Color color{255, 255, 255, decal->alpha};
                // TODO: lightmap_uv
                rf::gr::world_poly(decal->bitmap_id, nv, verts, uvs, dynamic_decal_mode, color);
            }
            dp = dp->next_for_face;
        }
    }

    // Calls visit(room) for the room of each face a dynamic decal is clipped to, until visit returns true.
    template<typename F>
    static bool visit_dynamic_decal_rooms(F&& visit)
    {
        rf::GDecal* const decal_head = rf::g_decal_list;
        for (rf::GDecal* decal = decal_head; decal;) {
            if (!(decal->flags & rf::DF_LEVEL_DECAL)) {
                rf::DecalPoly* const dp_head = decal->poly_list;
                for (rf::DecalPoly* dp = dp_head; dp;) {
                    if (dp->face && visit(dp->face->which_room)) {
                        return true;
                    }
                    dp = dp->next;
                    if (dp == dp_head) {
                        break;
                    }
                }
            }
            decal = decal->next;
            if (decal == decal_head) {
                break;
            }
        }
        return false;
    }

    void SolidRenderer::render_dynamic_decals(rf::GRoom** rooms, int num_rooms)
    {
        before_render_decals();

        dynamic_decal_rooms_.clear();
        visit_dynamic_decal_rooms([this](rf::GRoom* room) {
            dynamic_decal_rooms_.push_back(room);
            return false;
        });
        std::sort(dynamic_decal_rooms_.begin(), dynamic_decal_rooms_.end());
        auto has_dynamic_decals = [this](rf::GRoom* room) {
            return std::binary_search(dynamic_decal_rooms_.begin(), dynamic_decal_rooms_.end(), room);
        };

        for (int i = 0; i < num_rooms; ++i) {
            rf::GRoom* room = rooms[i];
            if (has_dynamic_decals(room)) {
                for (rf::GFace& face: room->face_list) {
                    if (should_render_face(&face) && !face.attributes.is_see_thru()) {
                        render_face_dynamic_decals(&face);
                    }
                }
            }
            for (rf::GRoom* detail_room : room->detail_rooms) {
                const bool draw = engine::terrain_is_separate_chunk(room, detail_room)
                    ? terrain_chunk_drawn(detail_room) && claim_detail_room(terrain_decals_drawn_, detail_room)
                    : detail_room->room_to_render_with == room;
                if (draw && has_dynamic_decals(detail_room)) {
                    for (rf::GFace& face: detail_room->face_list) {
                        if (should_render_face(&face) && !face.attributes.is_see_thru()) {
                            render_face_dynamic_decals(&face);
                        }
                    }
                }
            }
        }
        after_render_decals();
    }

    void SolidRenderer::render_alpha_detail_dynamic_decals(rf::GRoom* detail_room)
    {
        before_render_decals();
        if (visit_dynamic_decal_rooms([detail_room](rf::GRoom* room) { return room == detail_room; })) {
            for (rf::GFace& face: detail_room->face_list) {
                if (should_render_face(&face) && face.attributes.is_see_thru()) {
                    render_face_dynamic_decals(&face);
                }
            }
        }
        after_render_decals();
    }

    void SolidRenderer::render_movable_solid_dynamic_decals(rf::GSolid* solid, const rf::Vector3& pos,
        const rf::Matrix3& orient, bool opaque_faces, bool alpha_faces)
    {
        rf::gr::start_instance(pos, orient);
        before_render_decals();
        for (rf::GFace& face: solid->face_list) {
            bool wanted = determine_face_render_type(&face) == FaceRenderType::alpha ? alpha_faces : opaque_faces;
            if (wanted && should_render_face(&face)) {
                render_face_dynamic_decals(&face);
            }
        }
        after_render_decals();
        rf::gr::stop_instance();
    }

    void SolidRenderer::before_render_decals()
    {
        constexpr int decal_zbias = 1000;
        render_context_.set_zbias(decal_zbias);
        dyn_geo_renderer_.set_cull_mode(D3D11_CULL_BACK);
    }

    void SolidRenderer::after_render_decals()
    {
        dyn_geo_renderer_.flush();
        dyn_geo_renderer_.set_cull_mode(D3D11_CULL_NONE);
        render_context_.set_zbias(0);
    }

    void SolidRenderer::render_room_faces(rf::GSolid* solid, rf::GRoom* room, FaceRenderType render_type)
    {
        const int room_uid = room->is_detail ? -1 : room->uid;
        render_context_.set_draw_room_uid(room_uid);
        // Also for the detail rooms render_solid draws after it
        render_context_.set_probe_room(room_uid);
        auto cache = get_or_create_normal_room_cache(solid, room);
        cache->render(render_type, device_, render_context_);
    }

    RoomRenderCache* SolidRenderer::get_or_create_normal_room_cache(rf::GSolid* solid, rf::GRoom* room,
                                                                    bool with_detail_rooms)
    {
        auto cache = reinterpret_cast<RoomRenderCache*>(room->geo_cache);
        if (!cache) {
            xlog::debug("Creating render cache for room {}", room->room_index);
            room_cache_.push_back(
                std::make_unique<RoomRenderCache>(solid, room, cache_options_, with_detail_rooms, device_));
            cache = room_cache_.back().get();
            room->geo_cache = reinterpret_cast<rf::GCache*>(cache);
            geo_cache_rooms_.push_back(room);
        }
        else if (with_detail_rooms && !cache->holds_detail_rooms()) {
            cache->add_detail_rooms(device_);
        }
        return cache;
    }

    void SolidRenderer::render_detail(rf::GSolid* solid, rf::GRoom* room, bool alpha)
    {
        // A detail brush sits inside whatever normal room contains it, so its own uid would not
        // match the water room's; fall back to the bbox test.
        render_context_.set_draw_room_uid(-1);
        GRenderCache* cache = get_or_create_detail_room_cache(solid, room);
        if (!cache) return;
        // Terrain first: the room's level decals are in its opaque batches and have to land on top.
        if (!alpha && cache->has_terrain_batches()) {
            render_terrain(*cache);
        }
        FaceRenderType render_type = alpha ? FaceRenderType::alpha : FaceRenderType::opaque;
        cache->render(render_type, render_context_);
    }

    void SolidRenderer::render_terrain(GRenderCache& cache)
    {
        render_context_.set_mode(determine_face_mode(FaceRenderType::opaque, false, false),
                                 {255, 255, 255, 255}, rf::gr::show_lightmaps);
        const bool gas = render_context_.has_gas_regions();
        render_context_.set_pixel_shader(render_context_.has_mirror_plane() ? terrain_pixel_shader_mirror_
                                         : gas                              ? terrain_pixel_shader_
                                                                            : terrain_pixel_shader_no_gas_);
        cache.render_terrain(render_context_, [this](const TerrainBatch& b) {
            if (b.terrain != bound_terrain_) {
                if (!terrain_renderer_.bind(context_, render_context_, b.terrain)) {
                    return false;
                }
                bound_terrain_ = b.terrain;
            }
            if (b.crater_texture != no_crater_texture && b.crater_texture != bound_crater_texture_) {
                terrain_renderer_.bind_crater(context_, render_context_, b.crater_texture);
                bound_crater_texture_ = b.crater_texture;
            }
            // Face batches drawn between terrain chunks rebind the detail texture and the maps, so they are not cached
            // with t19
            if (b.crater_texture != no_crater_texture) {
                const int detail_material =
                    engine::detail_material(engine::DetailDraw::terrain, rf::gr::ALPHA_BLEND_NONE, b.crater_texture);
                render_context_.bind_detail_texture(b.crater_texture, detail_material);
                render_context_.bind_normal_map(b.crater_texture, detail_material, false);
                render_context_.bind_glow_map(b.crater_texture, 1.0f);
                render_context_.bind_specular_map(b.crater_texture, 1.0f);
                render_context_.bind_height_map(b.crater_texture);
            }
            else {
                // The only one of them the shader looks at outside craters
                render_context_.bind_specular_map(-1, 0.0f);
            }
            return true;
        });
        render_context_.set_pixel_shader(gas ? pixel_shader_ : pixel_shader_no_gas_);
    }

    // True the first time this pass
    bool SolidRenderer::claim_detail_room(std::vector<int>& stamps, const rf::GRoom* room)
    {
        const auto idx = static_cast<std::size_t>(room->room_index);
        if (idx >= stamps.size()) {
            stamps.resize(idx + 1, 0);
        }
        if (stamps[idx] == draw_pass_) {
            return false;
        }
        stamps[idx] = draw_pass_;
        return true;
    }

    // Decorations reach past their chunk's faces, so they are culled by their own box, once per pass.
    void SolidRenderer::collect_decoration_chunk(const rf::GRoom* room, const rf::GRoom* portal_room)
    {
        const AlpineTerrainRoomRef* ref = engine::terrain_find_room(room);
        const DecorationChunk* chunk = ref ? engine::decoration_chunk(*ref) : nullptr;
        if (!chunk) {
            return;
        }
        if (!rf::gr::cull_bounding_box(chunk->lo_vec(), chunk->hi_vec()) &&
            claim_detail_room(terrain_decorations_seen_, room)) {
            decoration_chunks_.push_back(*ref);
            decoration_chunk_rooms_.push_back(portal_room);
        }
    }

    const std::vector<AlpineTerrainRoomRef>& SolidRenderer::room_decoration_chunks(const rf::GSolid* solid,
                                                                                  const rf::GRoom* room)
    {
        room_decoration_chunks_.clear();
        if (solid->current_frame != decoration_chunks_frame_) {
            return room_decoration_chunks_;
        }
        for (std::size_t i = 0; i < decoration_chunks_.size(); i++) {
            // The core pass drops a terrain's chunks if its instance buffer cannot be created
            if (decoration_chunk_rooms_[i] == room && engine::decoration_chunk(decoration_chunks_[i])) {
                room_decoration_chunks_.push_back(decoration_chunks_[i]);
            }
        }
        return room_decoration_chunks_;
    }

    // Whether render_solid drew terrain chunk `room` this pass.
    bool SolidRenderer::terrain_chunk_drawn(const rf::GRoom* room) const
    {
        const auto idx = static_cast<std::size_t>(room->room_index);
        return idx < detail_rooms_drawn_.size() && detail_rooms_drawn_[idx] == draw_pass_;
    }

    // Sentinel value stored in room->geo_cache to mark detail rooms that have been checked
    // but have no renderable batches. Avoids rebuilding the cache builder every frame.
    // clear_cache() resets all geo_cache to nullptr, which properly clears this sentinel.
    static const auto k_empty_detail_sentinel = reinterpret_cast<rf::GCache*>(uintptr_t(1));

    GRenderCache* SolidRenderer::get_or_create_detail_room_cache(rf::GSolid* solid, rf::GRoom* room)
    {
        if (room->geo_cache == k_empty_detail_sentinel) {
            return nullptr;
        }
        auto cache = reinterpret_cast<GRenderCache*>(room->geo_cache);
        if (!cache) {
            xlog::debug("Creating render cache for detail room {} (faces: {})",
                room->room_index, room->face_list.size());
            GRenderCacheBuilder builder{cache_options_};
            if (terrain_pixel_shader_ && terrain_pixel_shader_no_gas_ && terrain_pixel_shader_mirror_) {
                builder.enable_terrain(terrain_renderer_);
            }
            builder.add_room(room, solid);
            xlog::debug("Detail room {} builder: verts={} inds={} batches={}",
                room->room_index, builder.get_num_verts(), builder.get_num_inds(), builder.get_num_batches());
            if (builder.get_num_batches() > 0) {
                detail_render_cache_.push_back(std::make_unique<GRenderCache>(builder.build(device_)));
                cache = detail_render_cache_.back().get();
                room->geo_cache = reinterpret_cast<rf::GCache*>(cache);
            }
            else {
                room->geo_cache = k_empty_detail_sentinel;
            }
            xlog::debug("Detail room {} cache creation complete", room->room_index);
        }
        return cache;
    }

    void SolidRenderer::clear_cache()
    {
        ++geometry_version_;
        xlog::debug("Room render cache clear (rooms={}, detail={}, movers={})",
            room_cache_.size(), detail_render_cache_.size(), mover_render_cache_.size());

        if (engine::level_solid()) {
            for (rf::GRoom* room: engine::level_solid()->all_rooms) {
                room->geo_cache = nullptr;
            }
        }

        room_cache_.clear();
        detail_render_cache_.clear();
        mover_render_cache_.clear();
        geo_cache_rooms_.clear();
        moving_liquid_.clear();
        rf::geo_cache_num_rooms = 0;
        decoration_chunks_.clear();
        decoration_chunk_rooms_.clear();
        xlog::debug("Room render cache clear complete");
    }

    void SolidRenderer::release_detail_room_cache(rf::GRoom* room)
    {
        rf::GCache* const cache = room->geo_cache;
        room->geo_cache = nullptr;
        if (!cache || cache == k_empty_detail_sentinel) {
            return;
        }
        ++geometry_version_;
        auto it = std::find_if(detail_render_cache_.begin(), detail_render_cache_.end(), [cache](const auto& c) {
            return reinterpret_cast<rf::GCache*>(c.get()) == cache;
        });
        if (it != detail_render_cache_.end()) {
            detail_render_cache_.erase(it);
        }
    }

    void SolidRenderer::reset_cache_after_boolean()
    {
        xlog::debug("reset_cache_after_boolean ({} rooms)", geo_cache_rooms_.size());
        ++geometry_version_;
        for (rf::GRoom* room : geo_cache_rooms_) {
            auto cache = reinterpret_cast<RoomRenderCache*>(room->geo_cache);
            if (cache) {
                cache->mark_after_boolean();
            }
        }
    }

    // Maps the sky room's world coords to camera-relative coords
    static void sky_room_transform(rf::Vector3& out_pos, rf::Matrix3& out_orient)
    {
        if (const rf::Matrix3* skybox_orient = rf::sky_room_orient) {
            out_orient = *skybox_orient;
            out_orient.inverse();
            const rf::Vector3 rotated_center = out_orient.transform_vector(rf::sky_room_center);
            out_pos = rf::sky_room_offset + rf::sky_room_center - rotated_center;
        }
        else {
            out_pos = rf::sky_room_offset;
            out_orient = rf::identity_matrix;
        }
    }

    void SolidRenderer::render_sky_room(rf::GRoom *room, rf::Vector3& out_sky_transform_pos, rf::Matrix3& out_sky_transform_orient)
    {
        // Sky room; picmip applies.
        RenderContext::ScopedPicmipActive picmip_scope{render_context_, true};

        xlog::trace("Rendering sky room {} cache {}", room->room_index, room->geo_cache);
        render_context_.set_sky_room(true);
        render_context_.update_neutral_lights();

        sky_room_transform(out_sky_transform_pos, out_sky_transform_orient);

        before_render(out_sky_transform_pos, out_sky_transform_orient);
        get_or_create_normal_room_cache(engine::level_solid(), room, true);
        render_room_faces(engine::level_solid(), room, FaceRenderType::opaque);
        render_room_faces(engine::level_solid(), room, FaceRenderType::alpha);
        render_room_faces(engine::level_solid(), room, FaceRenderType::liquid);

        // Render mover brushes that are in the sky room being projected
        if (rf::MoverBrush* const mover_brush_list = engine::mover_brush_list()) {
            for (auto& mb : DoublyLinkedList{*mover_brush_list}) {
                if (!mb.geometry || mb.room != room) {
                    continue;
                }
                if (mb.obj_flags & rf::OF_HIDDEN) {
                    continue;
                }
                // Transform mover position and orientation by the sky room transform
                rf::Vector3 transformed_pos = out_sky_transform_orient.transform_vector(mb.pos) + out_sky_transform_pos;
                rf::Matrix3 transformed_orient = out_sky_transform_orient;
                transformed_orient.mul(mb.orient);

                GRenderCache* cache = get_or_create_movable_solid_cache(mb.geometry);
                before_render(transformed_pos, transformed_orient);
                cache->render(FaceRenderType::opaque, render_context_);
                cache->render(FaceRenderType::alpha, render_context_);
            }
        }

        render_context_.update_lights(PointLights::none);
    }

    void SolidRenderer::render_movable_solid(rf::GSolid* solid, const rf::Vector3& pos, const rf::Matrix3& orient,
        bool include_alpha)
    {
        // Mover brush geometry; picmip applies.
        RenderContext::ScopedPicmipActive picmip_scope{render_context_, true};

        xlog::trace("Rendering movable solid {}", solid);
        render_context_.set_draw_room_uid(-1);
        // The static lights are baked into the mover's lightmap
        render_context_.update_lights(PointLights::dynamic);
        GRenderCache* cache = get_or_create_movable_solid_cache(solid);
        before_render(pos, orient);
        cache->render(FaceRenderType::opaque, render_context_);
        if (include_alpha) {
            cache->render(FaceRenderType::alpha, render_context_);
        }
        if (rf::gr::decals_enabled) {
            // Decals on mover brushes; picmip doesn't apply.
            RenderContext::ScopedPicmipActive decal_scope{render_context_, false};
            render_movable_solid_dynamic_decals(solid, pos, orient, true, include_alpha);
        }
        render_context_.update_lights(PointLights::none);
    }

    bool SolidRenderer::movable_solid_has_alpha(rf::GSolid* solid)
    {
        return get_or_create_movable_solid_cache(solid)->has_batches(FaceRenderType::alpha);
    }

    void SolidRenderer::render_movable_solid_alpha(rf::GSolid* solid, const rf::Vector3& pos, const rf::Matrix3& orient)
    {
        // Mover brush geometry; picmip applies.
        RenderContext::ScopedPicmipActive picmip_scope{render_context_, true};

        xlog::trace("Rendering movable solid alpha {}", solid);
        render_context_.set_draw_room_uid(-1);
        render_context_.update_lights(PointLights::dynamic);
        GRenderCache* cache = get_or_create_movable_solid_cache(solid);
        before_render(pos, orient);
        cache->render(FaceRenderType::alpha, render_context_);
        if (rf::gr::decals_enabled) {
            // Decals on mover brushes; picmip doesn't apply.
            RenderContext::ScopedPicmipActive decal_scope{render_context_, false};
            render_movable_solid_dynamic_decals(solid, pos, orient, false, true);
        }
        render_context_.update_lights(PointLights::none);
    }

    GRenderCache* SolidRenderer::get_or_create_movable_solid_cache(rf::GSolid* solid)
    {
        auto it = mover_render_cache_.find(solid);
        if (it == mover_render_cache_.end()) {
            xlog::debug("Creating render cache for a mover {}", static_cast<void*>(solid));
            GRenderCacheBuilder cache_builder{cache_options_};
            cache_builder.add_solid(solid);
            GRenderCache cache = cache_builder.build(device_);
            auto p =
                mover_render_cache_.emplace(std::make_pair(solid, std::make_unique<GRenderCache>(std::move(cache))));
            it = p.first;
        }
        return it->second.get();
    }

    void SolidRenderer::render_alpha_detail(rf::GRoom *room, rf::GSolid *solid)
    {
        // Alpha-detail CSG geometry; picmip applies.
        RenderContext::ScopedPicmipActive picmip_scope{render_context_, true};

        xlog::trace("Rendering alpha detail room {}", room->room_index);
        if (room->face_list.empty()) {
            // Happens when glass is killed
            return;
        }
        // Alpha detail takes no point lights
        render_context_.update_lights(PointLights::none);
        before_render(rf::zero_vector, rf::identity_matrix);
        render_detail(solid, room, true);
        if (rf::gr::decals_enabled) {
            // Decals on alpha detail geometry; picmip doesn't apply.
            RenderContext::ScopedPicmipActive decal_scope{render_context_, false};
            render_alpha_detail_dynamic_decals(room);
        }
    }

    void SolidRenderer::render_room_liquid_surface(rf::GSolid* solid, rf::GRoom* room)
    {
        // Liquid surfaces; picmip applies.
        RenderContext::ScopedPicmipActive picmip_scope{render_context_, true};

        // determine_face_mode gives every liquid batch alpha_detail_fullbright_mode, so the pass is
        // always alpha blended with fog allowed - what the shader's distance opacity assumes.
        render_context_.set_liquid_surface(true);
        render_context_.set_liquid_reflection_plane(engine::liquid_reflection_plane(room));
        render_context_.update_lights(PointLights::none);
        before_render(rf::zero_vector, rf::identity_matrix);
        float surface_y = 0.0f;
        if (engine::liquid_surface_moving(room, surface_y)) {
            if (!render_moving_liquid_surface(room, surface_y)) {
                render_room_faces(solid, room, FaceRenderType::liquid);
            }
        }
        else {
            if (!moving_liquid_.empty()) {
                moving_liquid_.erase(room);
            }
            render_room_faces(solid, room, FaceRenderType::liquid);
        }
        render_context_.set_liquid_surface(false);
        render_context_.set_liquid_reflection_plane(-1);
    }

    bool SolidRenderer::render_moving_liquid_surface(rf::GRoom* room, float surface_y)
    {
        // Kept for as long as the liquid moves, so the face the material comes from is looked up once
        std::unique_ptr<MovingLiquidSurface>& surface = moving_liquid_[room];
        if (!surface) {
            surface = std::make_unique<MovingLiquidSurface>(room);
        }
        if (!surface->valid() || !surface->build(room, surface_y)) {
            return false;
        }
        if (surface->empty()) {
            return true;
        }
        render_context_.set_draw_room_uid(room->is_detail ? -1 : room->uid);
        if (!surface->upload(device_, context_)) {
            return false;
        }
        surface->render(render_context_);
        return true;
    }

    void SolidRenderer::render_solid(rf::GSolid* solid, rf::GRoom** rooms, int num_rooms)
    {
        // CSG level geometry; picmip applies.
        RenderContext::ScopedPicmipActive picmip_scope{render_context_, true};

        xlog::trace("Rendering level solid");
        // Terrain bindings are re-established once per pass
        bound_terrain_ = -1;
        bound_crater_texture_ = no_crater_texture;
        ++draw_pass_;
        decoration_chunks_.clear();
        decoration_chunk_rooms_.clear();
        decoration_chunks_frame_ = solid->current_frame;
        const bool decorations = engine::decorations_active();
        render_context_.set_sky_room(false);
        render_context_.set_draw_room_uid(-1);
        render_context_.update_lights(PointLights::dynamic);

        before_render(rf::zero_vector, rf::identity_matrix);

        for (int i = 0; i < num_rooms; ++i) {
            auto room = rooms[i];

            render_room_faces(solid, room, FaceRenderType::opaque);
            const bool holds_detail_rooms = get_or_create_normal_room_cache(solid, room)->holds_detail_rooms();

            // Note: calling set_currently_rendered_room could improve culling here but it breaks some levels
            // if a detail brush is contained in multiple normal rooms
            for (rf::GRoom* detail_room : room->detail_rooms) {
                const bool separate_chunk = engine::terrain_is_separate_chunk(room, detail_room);
                if (decorations && separate_chunk) {
                    collect_decoration_chunk(detail_room, room);
                }
                if (detail_room->face_list.empty()) {
                    // Happens when a breakable detail brush is destroyed
                    continue;
                }
                // A room also drawn as the sky has them in its cache, but unlit if it is a sky room
                if (holds_detail_rooms && !separate_chunk && !room->is_sky) {
                    continue;
                }
                // room_to_render_with is fixed by the frame's first portal pass (a monitor, say), so detail
                // rooms go by this pass's own rooms instead.
                if (!rf::gr::cull_bounding_box(detail_room->bbox_min, detail_room->bbox_max)
                    && claim_detail_room(detail_rooms_drawn_, detail_room)) {
                    render_detail(solid, detail_room, false);
                }
            }
        }
        if (bound_terrain_ >= 0) {
            terrain_renderer_.unbind(context_);
            bound_terrain_ = -1;
            bound_crater_texture_ = no_crater_texture;
        }

        if (rf::gr::decals_enabled) {
            // Decals on level geometry; picmip doesn't apply.
            RenderContext::ScopedPicmipActive decal_scope{render_context_, false};
            render_dynamic_decals(rooms, num_rooms);
        }

        render_context_.update_lights(PointLights::none);
    }

    void SolidRenderer::draw_shadow_casters(rf::GSolid* solid, const ShadowFrustum& frustum, ShadowCasterPass& pass,
                                            SolidShadowCasters& drawn)
    {
        // A pass of its own, for claim_detail_room
        ++draw_pass_;
        drawn.geometry_version = geometry_version_;
        drawn.rooms.clear();
        render_context_.set_model_transform(rf::zero_vector, rf::identity_matrix);
        const auto in_reach = [&frustum](const rf::GRoom* room) {
            return frustum.touches_box(room->bbox_min, room->bbox_max);
        };
        for (rf::GRoom* room : solid->all_rooms) {
            if (room->is_detail || room->is_sky) {
                continue;
            }
            bool draw_room = in_reach(room);
            for (rf::GRoom* detail_room : room->detail_rooms) {
                if (detail_room->face_list.empty() || !in_reach(detail_room)) {
                    continue;
                }
                if (!engine::terrain_is_separate_chunk(room, detail_room)) {
                    // Also when its cache lacks the detail room: a change to that shows in the build of this one
                    draw_room = true;
                    if (get_or_create_normal_room_cache(solid, room)->holds_detail_rooms()) {
                        continue;
                    }
                }
                if (!claim_detail_room(detail_rooms_drawn_, detail_room)) {
                    continue;
                }
                if (GRenderCache* cache = get_or_create_detail_room_cache(solid, detail_room)) {
                    cache->draw_shadow_casters(render_context_, pass);
                }
            }
            if (!draw_room) {
                continue;
            }
            RoomRenderCache* room_cache = get_or_create_normal_room_cache(solid, room);
            if (GRenderCache* cache = room_cache->current(device_)) {
                cache->draw_shadow_casters(render_context_, pass);
            }
            drawn.rooms.emplace_back(room_cache, *room_cache->build_id());
        }
    }

    bool SolidRenderer::shadow_casters_current(const SolidShadowCasters& drawn) const
    {
        // The room caches live as long as the version lasts
        return drawn.geometry_version == geometry_version_
            && std::ranges::all_of(drawn.rooms, [](const auto& room) { return room.first->build_id() == room.second; });
    }

    void SolidRenderer::draw_movable_shadow_casters(rf::GSolid* solid, const rf::Vector3& pos,
                                                    const rf::Matrix3& orient, ShadowCasterPass& pass)
    {
        GRenderCache* cache = get_or_create_movable_solid_cache(solid);
        render_context_.set_model_transform(pos, orient);
        cache->draw_shadow_casters(render_context_, pass);
    }

    void SolidRenderer::before_render(const rf::Vector3& pos, const rf::Matrix3& orient)
    {
        render_context_.set_vertex_shader(vertex_shader_);
        render_context_.set_pixel_shader(render_context_.has_gas_regions() ? pixel_shader_ : pixel_shader_no_gas_);
        render_context_.set_model_transform(pos, orient);
        render_context_.set_cull_mode(cull_mode_);
        render_context_.set_primitive_topology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        af_lightmap_renderer_.bind();
    }

    void SolidRenderer::render_overlay(SolidOverlay what, rf::GSolid* solid, rf::GRoom** rooms, int num_rooms,
                                       std::span<const int> hidden_edge_face_ids)
    {
        // A pass of its own: it is called per overlay, and without render_solid when the fills are off
        ++draw_pass_;
        render_context_.set_model_transform(rf::zero_vector, rf::identity_matrix);
        for (int i = 0; i < num_rooms; ++i) {
            rf::GRoom* room = rooms[i];
            RoomRenderCache* room_cache = get_or_create_normal_room_cache(solid, room);
            if (GRenderCache* cache = room_cache->current(device_)) {
                cache->render_overlay(what, render_context_, hidden_edge_face_ids);
            }
            // The detail rooms the room's cache lacks
            for (rf::GRoom* detail_room : room->detail_rooms) {
                const bool in_room_cache = room_cache->holds_detail_rooms()
                    && !engine::terrain_is_separate_chunk(room, detail_room);
                const bool draw = !in_room_cache && !detail_room->face_list.empty()
                    && !rf::gr::cull_bounding_box(detail_room->bbox_min, detail_room->bbox_max)
                    && claim_detail_room(detail_rooms_drawn_, detail_room);
                if (!draw) {
                    continue;
                }
                if (GRenderCache* cache = get_or_create_detail_room_cache(solid, detail_room)) {
                    cache->render_overlay(what, render_context_, hidden_edge_face_ids);
                }
            }
        }
    }

    void SolidRenderer::render_sky_room_overlay(SolidOverlay what, rf::GRoom* room)
    {
        rf::Vector3 pos;
        rf::Matrix3 orient;
        sky_room_transform(pos, orient);
        render_context_.set_model_transform(pos, orient);
        // Moved with the eye, so nothing of it lies under the selection's outlines
        RoomRenderCache* room_cache = get_or_create_normal_room_cache(engine::level_solid(), room, true);
        if (GRenderCache* cache = room_cache->current(device_)) {
            cache->render_overlay(what, render_context_, {});
        }
    }

    void SolidRenderer::page_in_solid(rf::GSolid* solid)
    {
        if (engine::precache_rooms()) {
            for (rf::GRoom* room : solid->cached_normal_room_list) {
                get_or_create_normal_room_cache(solid, room);
            }
        }
        for (rf::GRoom* room: solid->cached_detail_room_list) {
            get_or_create_detail_room_cache(solid, room);
        }
    }

}
