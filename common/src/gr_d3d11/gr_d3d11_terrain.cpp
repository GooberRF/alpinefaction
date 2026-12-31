#include <algorithm>
#include <array>
#include <cstddef>
#include <cstring>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>
#include <d3d11.h>
#include <common/ComPtr.h>
#include <xlog/xlog.h>
#include <gr_d3d11_engine.h>
#include <common/gr_d3d11/gr_d3d11_util.h>
#include <common/gr_d3d11/gr_d3d11_context.h>
#include <common/gr_d3d11/gr_d3d11_terrain.h>

namespace at = alpine_terrain;

namespace
{
    // One detail texture per layer, then the underside
    constexpr UINT num_detail_textures = at::max_layers + 1;

    // Mirror of TerrainBuffer (b7) in standard_ps.hlsl
    struct alignas(16) TerrainBufferData
    {
        std::array<float, 3> origin;
        float cell_size;
        std::array<float, 2> extent;
        float height_min;
        float height_range;
        std::array<float, 2> grid_size;
        float layer_count;
        float underside_uv_scale;
        std::array<float, 3> sun_travel_dir;
        float debug;
        std::array<float, 3> sun_color;
        float lm_chart;
        std::array<float, at::max_layers> layer_uv_scale;
        std::array<float, at::max_layers> layer_triplanar;
        std::array<float, 2> lm_origin;
        float lm_texel_size;
        float overlay_count;
        std::array<float, at::max_overlays> overlay_uv_scale;
        std::array<float, at::max_overlays> overlay_triplanar;
        std::array<float, at::max_overlays> overlay_break_tiling;
        // 0 for an overlay whose texture did not load, which then draws nothing
        std::array<float, at::max_overlays> overlay_enabled;
        // 1 where the bound texture is create_premultiplied's copy
        std::array<float, at::max_overlays> overlay_premultiplied;
        float fullbright;
        std::array<float, 3> pad;
        // texels per repeat (0: none), strength, 1 / mean, normal map strength (0: none, below 0: automatic)
        std::array<std::array<float, 4>, num_detail_textures> detail;
    };
    static_assert(offsetof(TerrainBufferData, extent) == 16);
    static_assert(offsetof(TerrainBufferData, grid_size) == 32);
    static_assert(offsetof(TerrainBufferData, sun_travel_dir) == 48);
    static_assert(offsetof(TerrainBufferData, debug) == 60);
    static_assert(offsetof(TerrainBufferData, sun_color) == 64);
    static_assert(offsetof(TerrainBufferData, layer_uv_scale) == 80);
    static_assert(offsetof(TerrainBufferData, lm_chart) == 76);
    static_assert(offsetof(TerrainBufferData, layer_triplanar) == 112);
    static_assert(offsetof(TerrainBufferData, lm_origin) == 144);
    static_assert(offsetof(TerrainBufferData, overlay_count) == 156);
    static_assert(offsetof(TerrainBufferData, overlay_uv_scale) == 160);
    static_assert(offsetof(TerrainBufferData, overlay_triplanar) == 176);
    static_assert(offsetof(TerrainBufferData, overlay_break_tiling) == 192);
    static_assert(offsetof(TerrainBufferData, overlay_enabled) == 208);
    static_assert(offsetof(TerrainBufferData, overlay_premultiplied) == 224);
    static_assert(offsetof(TerrainBufferData, fullbright) == 240);
    static_assert(offsetof(TerrainBufferData, detail) == 256);
    static_assert(sizeof(TerrainBufferData) == 256 + 16 * num_detail_textures);
    static_assert(at::max_overlays == 4, "the shader holds the overlays in float4s");

    constexpr UINT first_srv_slot = 7;
    constexpr UINT first_sampler_slot = 6;
    constexpr UINT cbuffer_slot = 7;
    // weights 0 and 1, height, 8 layers, underside, crater; then the overlays and their coverage map
    constexpr UINT num_base_srvs = 3 + at::max_layers + 2;
    constexpr UINT crater_srv_slot = first_srv_slot + num_base_srvs - 1;
    constexpr UINT overlay_srv_slot = first_srv_slot + num_base_srvs;
    constexpr UINT num_overlay_srvs = at::max_overlays + 1;
    constexpr UINT detail_srv_slot = overlay_srv_slot + num_overlay_srvs;
    constexpr UINT num_srvs = num_base_srvs + num_overlay_srvs + num_detail_textures;
    // Past normal_tex, which craters use
    constexpr UINT normal_srv_slot = 42;
    static_assert(overlay_srv_slot == 20 && detail_srv_slot == 25 && first_srv_slot + num_srvs - 1 == 33);

    // `out_tex`, when given, receives the texture and makes it updatable (UpdateSubresource)
    ComPtr<ID3D11ShaderResourceView> create_map(ID3D11Device* device, DXGI_FORMAT format, UINT w, UINT h,
                                                const void* data, UINT row_pitch,
                                                ComPtr<ID3D11Texture2D>* out_tex = nullptr)
    {
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = w;
        desc.Height = h;
        desc.MipLevels = 1;
        desc.ArraySize = 1;
        desc.Format = format;
        desc.SampleDesc.Count = 1;
        desc.Usage = out_tex ? D3D11_USAGE_DEFAULT : D3D11_USAGE_IMMUTABLE;
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA init{data, row_pitch, 0};
        ComPtr<ID3D11Texture2D> tex;
        ComPtr<ID3D11ShaderResourceView> srv;
        if (FAILED(device->CreateTexture2D(&desc, &init, &tex)) ||
            FAILED(device->CreateShaderResourceView(tex, nullptr, &srv))) {
            return {};
        }
        if (out_tex) {
            *out_tex = tex;
        }
        return srv;
    }

    // `data` is the whole map, w texels per row, not just the box
    void update_map(ID3D11DeviceContext* context, ID3D11Texture2D* tex, const uint8_t* data, UINT w, UINT bpp,
                    UINT x0, UINT y0, UINT x1, UINT y1)
    {
        if (!tex || x0 >= x1 || y0 >= y1) {
            return;
        }
        const D3D11_BOX box{x0, y0, 0, x1, y1, 1};
        context->UpdateSubresource(tex, 0, &box, data + (static_cast<std::size_t>(y0) * w + x0) * bpp, w * bpp, 0);
    }

    int load_bitmap(const char* name)
    {
        return !name || !*name ? -1 : rf::bm::load(name, -1, true);
    }

    gr::d3d11::TerrainSource level_terrain_source(const AlpineTerrain& t)
    {
        gr::d3d11::TerrainSource s;
        s.header = t.header;
        s.heights = t.heights;
        s.weights = t.weights;
        s.overlay_coverage = t.overlay_coverage;
        s.num_layers = std::min<std::size_t>(t.layers.size(), at::max_layers);
        for (std::size_t l = 0; l < s.num_layers; l++) {
            s.layers[l] = {t.layers[l].texture.c_str(), t.layers[l].uv_scale, t.layers[l].triplanar, false};
        }
        s.num_overlays = std::min<std::size_t>(t.overlays.size(), at::max_overlays);
        for (std::size_t o = 0; o < s.num_overlays; o++) {
            s.overlays[o] = {t.overlays[o].texture.c_str(), t.overlays[o].uv_scale, t.overlays[o].triplanar,
                             t.overlays[o].break_tiling};
        }
        s.underside_texture = t.underside_texture.c_str();
        s.fullbright = t.fullbright();
        return s;
    }

    bool same_name(const std::string& held, const char* name)
    {
        return held == (name ? name : "");
    }

    // Largest overlay texture given a premultiplied copy: its mip chain is built in memory first.
    constexpr int max_premultiplied_texels = 2048 * 2048;

    // Animated, ATX and dynamic bitmaps change after load, which a copy made at load would not follow.
    bool bitmap_can_change(int bm)
    {
        const int slot = rf::bm::handle_to_index(bm);
        if (!rf::bm::bitmaps || slot < 0 || slot >= rf::bm::num_cache_slots) return true;
        const rf::bm::BitmapEntry& e = rf::bm::bitmaps[slot];
        return e.bm_type == rf::bm::TYPE_ATX || e.num_frames > 1 || e.dynamic;
    }

    // Top level of bitmap `bm` as B8G8R8A8 with colour premultiplied by alpha (bm_read_8888); user and
    // changing bitmaps are refused.
    bool read_premultiplied(int bm, int w, int h, std::vector<std::uint8_t>& out)
    {
        if (rf::bm::get_type(bm) == rf::bm::TYPE_USER || bitmap_can_change(bm)) return false;
        if (!bm_read_8888(bm, w, h, out)) return false;
        for (std::size_t i = 0; i < out.size(); i += 4) {
            const unsigned a = out[i + 3];
            for (int c = 0; c < 3; c++) out[i + c] = static_cast<std::uint8_t>((out[i + c] * a + 127) / 255);
        }
        return true;
    }

    // Overlay bitmap `bm` premultiplied per texel, with a 2x2 box-filtered mip chain of the premultiplied
    // texels, so filtering never mixes in the colour of transparent ones. Null when the bitmap cannot be
    // read (see read_premultiplied), is over max_premultiplied_texels, or memory runs out; the overlay then
    // samples the bitmap's own texture and premultiplies after filtering.
    ComPtr<ID3D11ShaderResourceView> create_premultiplied(ID3D11Device* device, int bm)
    {
        int w = 0, h = 0, num_pixels = 0, levels = 0;
        rf::bm::get_mipmap_info(bm, &w, &h, &num_pixels, &levels);
        if (w <= 0 || h <= 0 || static_cast<std::int64_t>(w) * h > max_premultiplied_texels) return {};
        UINT support = 0;
        if (FAILED(device->CheckFormatSupport(DXGI_FORMAT_B8G8R8A8_UNORM, &support)) ||
            !(support & D3D11_FORMAT_SUPPORT_SHADER_SAMPLE) || !(support & D3D11_FORMAT_SUPPORT_MIP)) {
            return {};
        }
        try {
            std::vector<std::vector<std::uint8_t>> mips(1);
            if (!read_premultiplied(bm, w, h, mips[0])) return {};
            std::vector<D3D11_SUBRESOURCE_DATA> init{{mips[0].data(), static_cast<UINT>(w * 4), 0}};
            for (int mw = w, mh = h; mw > 1 || mh > 1;) {
                const int nw = std::max(mw / 2, 1), nh = std::max(mh / 2, 1);
                const std::vector<std::uint8_t>& src = mips.back();
                std::vector<std::uint8_t> dst(static_cast<std::size_t>(nw) * nh * 4);
                for (int y = 0; y < nh; y++) {
                    const int y0 = std::min(2 * y, mh - 1), y1 = std::min(2 * y + 1, mh - 1);
                    for (int x = 0; x < nw; x++) {
                        const int x0 = std::min(2 * x, mw - 1), x1 = std::min(2 * x + 1, mw - 1);
                        for (int c = 0; c < 4; c++) {
                            const unsigned sum = src[(static_cast<std::size_t>(y0) * mw + x0) * 4 + c] +
                                                 src[(static_cast<std::size_t>(y0) * mw + x1) * 4 + c] +
                                                 src[(static_cast<std::size_t>(y1) * mw + x0) * 4 + c] +
                                                 src[(static_cast<std::size_t>(y1) * mw + x1) * 4 + c];
                            dst[(static_cast<std::size_t>(y) * nw + x) * 4 + c] =
                                static_cast<std::uint8_t>((sum + 2) / 4);
                        }
                    }
                }
                mips.push_back(std::move(dst));
                mw = nw;
                mh = nh;
            }
            for (std::size_t m = 1; m < mips.size(); m++) {
                init.push_back({mips[m].data(), static_cast<UINT>(std::max(w >> m, 1) * 4), 0});
            }
            D3D11_TEXTURE2D_DESC desc{};
            desc.Width = static_cast<UINT>(w);
            desc.Height = static_cast<UINT>(h);
            desc.MipLevels = static_cast<UINT>(mips.size());
            desc.ArraySize = 1;
            desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
            desc.SampleDesc.Count = 1;
            desc.Usage = D3D11_USAGE_IMMUTABLE;
            desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            ComPtr<ID3D11Texture2D> tex;
            ComPtr<ID3D11ShaderResourceView> srv;
            if (FAILED(device->CreateTexture2D(&desc, init.data(), &tex)) ||
                FAILED(device->CreateShaderResourceView(tex, nullptr, &srv))) {
                return {};
            }
            return srv;
        }
        catch (const std::bad_alloc&) {
            return {};
        }
    }
}

namespace gr::d3d11
{
    bool g_terrain_tint_batches = false;

    struct TerrainRenderer::TerrainGpu
    {
        enum class State
        {
            unknown,
            ready,
            failed,
        };

        State state = State::unknown;
        ComPtr<ID3D11ShaderResourceView> weights[2];
        ComPtr<ID3D11ShaderResourceView> height;
        ComPtr<ID3D11ShaderResourceView> overlay_coverage;
        // create_premultiplied, or null where the overlay samples its bitmap's own texture
        ComPtr<ID3D11ShaderResourceView> overlay_premultiplied[at::max_overlays];
        int layer_bm[at::max_layers] = {-1, -1, -1, -1, -1, -1, -1, -1};
        int underside_bm = -1;
        int overlay_bm[at::max_overlays] = {-1, -1, -1, -1};
        // Keyed terrains only: the maps' textures, for update, and what the maps and bitmaps were made from
        ComPtr<ID3D11Texture2D> weight_tex[2];
        ComPtr<ID3D11Texture2D> height_tex;
        ComPtr<ID3D11Texture2D> overlay_coverage_tex;
        uint32_t nx = 0, nz = 0, weight_res_mul = 0;
        std::vector<std::string> layer_names;
        std::vector<std::string> overlay_names;
        std::string underside_name;
        bool has_overlay_coverage = false;

        bool create(ID3D11Device* device, const TerrainSource& t, bool updatable);
        void record_shape(const TerrainSource& t);
        bool same_shape(const TerrainSource& t) const;
    };

    bool TerrainRenderer::TerrainGpu::create(ID3D11Device* device, const TerrainSource& t, bool updatable)
    {
        const at::Header& h = t.header;
        // Every texture format the shader samples has to filter, or the blend and normals step.
        for (DXGI_FORMAT format : {DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_FORMAT_R16_UNORM}) {
            UINT support = 0;
            if (FAILED(device->CheckFormatSupport(format, &support)) ||
                !(support & D3D11_FORMAT_SUPPORT_TEXTURE2D) || !(support & D3D11_FORMAT_SUPPORT_SHADER_SAMPLE)) {
                return false;
            }
        }
        const UINT ww = at::weight_width(h.nx, h.weight_res_mul);
        const UINT wh = at::weight_height(h.nz, h.weight_res_mul);
        const std::size_t map_bytes = at::weight_map_bytes(h.nx, h.nz, h.weight_res_mul);
        if (t.weights.size() != map_bytes * 2) return false;
        if (t.heights.size() < static_cast<std::size_t>(h.nx) * h.nz) return false;
        for (int m = 0; m < 2; m++) {
            weights[m] = create_map(device, DXGI_FORMAT_R8G8B8A8_UNORM, ww, wh, t.weights.data() + m * map_bytes,
                                    ww * 4, updatable ? std::addressof(weight_tex[m]) : nullptr);
            if (!weights[m]) return false;
        }
        height = create_map(device, DXGI_FORMAT_R16_UNORM, h.nx, h.nz, t.heights.data(), h.nx * 2,
                            updatable ? std::addressof(height_tex) : nullptr);
        if (!height) return false;
        if (t.num_overlays > 0 && t.overlay_coverage.size() == at::overlay_map_bytes(h.nx, h.nz, h.weight_res_mul)) {
            overlay_coverage = create_map(device, DXGI_FORMAT_R8G8B8A8_UNORM, ww, wh, t.overlay_coverage.data(),
                                          ww * 4, updatable ? std::addressof(overlay_coverage_tex) : nullptr);
            if (!overlay_coverage) return false;
            for (std::size_t o = 0; o < t.num_overlays; o++) {
                overlay_bm[o] = load_bitmap(t.overlays[o].texture);
                if (overlay_bm[o] >= 0) {
                    overlay_premultiplied[o] = create_premultiplied(device, overlay_bm[o]);
                }
            }
        }

        for (std::size_t l = 0; l < t.num_layers; l++) {
            layer_bm[l] = load_bitmap(t.layers[l].texture);
        }
        underside_bm = load_bitmap(t.underside_texture);
        if (updatable) {
            record_shape(t);
        }
        return true;
    }

    void TerrainRenderer::TerrainGpu::record_shape(const TerrainSource& t)
    {
        nx = t.header.nx;
        nz = t.header.nz;
        weight_res_mul = t.header.weight_res_mul;
        layer_names.clear();
        overlay_names.clear();
        for (std::size_t l = 0; l < t.num_layers; l++) layer_names.emplace_back(t.layers[l].texture);
        for (std::size_t o = 0; o < t.num_overlays; o++) overlay_names.emplace_back(t.overlays[o].texture);
        underside_name = t.underside_texture;
        has_overlay_coverage = t.num_overlays > 0 && !t.overlay_coverage.empty();
    }

    bool TerrainRenderer::TerrainGpu::same_shape(const TerrainSource& t) const
    {
        if (nx != t.header.nx || nz != t.header.nz || weight_res_mul != t.header.weight_res_mul ||
            layer_names.size() != t.num_layers || overlay_names.size() != t.num_overlays ||
            !same_name(underside_name, t.underside_texture) ||
            has_overlay_coverage != (t.num_overlays > 0 && !t.overlay_coverage.empty())) {
            return false;
        }
        for (std::size_t l = 0; l < t.num_layers; l++) {
            if (!same_name(layer_names[l], t.layers[l].texture)) return false;
        }
        for (std::size_t o = 0; o < t.num_overlays; o++) {
            if (!same_name(overlay_names[o], t.overlays[o].texture)) return false;
        }
        return true;
    }

    TerrainRenderer::TerrainRenderer(ComPtr<ID3D11Device> device) : device_{std::move(device)} {}

    TerrainRenderer::~TerrainRenderer() = default;

    bool TerrainRenderer::create_shared()
    {
        if (!cbuffer_) {
            CD3D11_BUFFER_DESC desc{
                sizeof(TerrainBufferData),
                D3D11_BIND_CONSTANT_BUFFER,
                D3D11_USAGE_DYNAMIC,
                D3D11_CPU_ACCESS_WRITE,
            };
            if (FAILED(device_->CreateBuffer(&desc, nullptr, &cbuffer_))) {
                return false;
            }
        }
        if (!map_sampler_) {
            CD3D11_SAMPLER_DESC desc{CD3D11_DEFAULT()};
            desc.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
            desc.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
            desc.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
            if (FAILED(device_->CreateSamplerState(&desc, &map_sampler_))) {
                return false;
            }
        }
        return true;
    }

    bool TerrainRenderer::prepare(int index)
    {
        const auto& terrains = engine::terrains();
        if (index < 0 || static_cast<std::size_t>(index) >= terrains.size()) {
            return false;
        }
        if (gpu_.size() != terrains.size()) {
            gpu_.resize(terrains.size());
        }
        TerrainGpu& gpu = gpu_[index];
        if (gpu.state == TerrainGpu::State::unknown) {
            const bool ok = create_shared() && gpu.create(device_, level_terrain_source(terrains[index]), false);
            gpu.state = ok ? TerrainGpu::State::ready : TerrainGpu::State::failed;
            if (!ok) {
                xlog::warn("[AlpineTerrain] Terrain {} renders as plain geometry: its textures could not be created",
                           terrains[index].uid);
            }
        }
        return gpu.state == TerrainGpu::State::ready;
    }

    bool TerrainRenderer::bind(ID3D11DeviceContext* context, RenderContext& render_context, int index)
    {
        const auto& terrains = engine::terrains();
        if (index < 0 || static_cast<std::size_t>(index) >= terrains.size() ||
            static_cast<std::size_t>(index) >= gpu_.size() || gpu_[index].state != TerrainGpu::State::ready) {
            return false;
        }
        AfTerrainChart chart;
        std::optional<AfTerrainChart> found;
        if (engine::af_lightmap_terrain_chart(index, chart)) {
            found = chart;
        }
        return bind_gpu(context, render_context, gpu_[index], level_terrain_source(terrains[index]), found,
                        engine::sun_state());
    }

    bool TerrainRenderer::prepare(const void* key, const TerrainSource& source)
    {
        std::unique_ptr<TerrainGpu>& gpu = keyed_[key];
        if (gpu && gpu->state == TerrainGpu::State::ready && gpu->same_shape(source)) {
            return true;
        }
        // A failed shape is not retried until it changes
        if (gpu && gpu->state == TerrainGpu::State::failed && gpu->same_shape(source)) {
            return false;
        }
        gpu = std::make_unique<TerrainGpu>();
        if (!create_shared() || !gpu->create(device_, source, true)) {
            // Only the shape is kept, so the failure is not retried every draw
            gpu = std::make_unique<TerrainGpu>();
            gpu->record_shape(source);
            gpu->state = TerrainGpu::State::failed;
            xlog::warn("[AlpineTerrain] A terrain cannot draw with the terrain shader: its textures could not be "
                       "created");
            return false;
        }
        gpu->state = TerrainGpu::State::ready;
        return true;
    }

    bool TerrainRenderer::bind(ID3D11DeviceContext* context, RenderContext& render_context, const void* key,
                               const TerrainSource& source)
    {
        const auto it = keyed_.find(key);
        if (it == keyed_.end() || !it->second || it->second->state != TerrainGpu::State::ready) {
            return false;
        }
        return bind_gpu(context, render_context, *it->second, source, source.chart,
                        source.sun ? *source.sun : engine::sun_state());
    }

    const TerrainRenderer::TerrainGpu* TerrainRenderer::updatable(const void* key, const TerrainSource& source) const
    {
        const auto it = keyed_.find(key);
        if (it == keyed_.end() || !it->second || it->second->state != TerrainGpu::State::ready ||
            !it->second->same_shape(source)) {
            return nullptr;
        }
        return it->second.get();
    }

    void TerrainRenderer::update_heights(ID3D11DeviceContext* context, const void* key, const TerrainSource& source,
                                         uint32_t x0, uint32_t z0, uint32_t x1, uint32_t z1)
    {
        const TerrainGpu* gpu = updatable(key, source);
        const at::Header& h = source.header;
        if (!gpu || source.heights.size() < static_cast<std::size_t>(h.nx) * h.nz) {
            return;
        }
        update_map(context, gpu->height_tex, reinterpret_cast<const uint8_t*>(source.heights.data()), h.nx, 2,
                   std::min(x0, h.nx), std::min(z0, h.nz), std::min(x1, h.nx), std::min(z1, h.nz));
    }

    void TerrainRenderer::update_maps(ID3D11DeviceContext* context, const void* key, const TerrainSource& source,
                                      uint32_t x0, uint32_t z0, uint32_t x1, uint32_t z1)
    {
        const TerrainGpu* gpu = updatable(key, source);
        if (!gpu) {
            return;
        }
        const at::Header& h = source.header;
        const UINT ww = at::weight_width(h.nx, h.weight_res_mul);
        const UINT wh = at::weight_height(h.nz, h.weight_res_mul);
        const UINT tx0 = std::min(x0 * h.weight_res_mul, ww), tx1 = std::min(x1 * h.weight_res_mul, ww);
        const UINT ty0 = std::min(z0 * h.weight_res_mul, wh), ty1 = std::min(z1 * h.weight_res_mul, wh);
        const std::size_t map_bytes = at::weight_map_bytes(h.nx, h.nz, h.weight_res_mul);
        if (source.weights.size() == map_bytes * 2) {
            for (int m = 0; m < 2; m++) {
                update_map(context, gpu->weight_tex[m], source.weights.data() + m * map_bytes, ww, 4, tx0, ty0, tx1,
                           ty1);
            }
        }
        if (source.overlay_coverage.size() == at::overlay_map_bytes(h.nx, h.nz, h.weight_res_mul)) {
            update_map(context, gpu->overlay_coverage_tex, source.overlay_coverage.data(), ww, 4, tx0, ty0, tx1, ty1);
        }
    }

    void TerrainRenderer::release(const void* key)
    {
        keyed_.erase(key);
    }

    bool TerrainRenderer::bind_gpu(ID3D11DeviceContext* context, RenderContext& render_context,
                                   const TerrainGpu& gpu, const TerrainSource& t,
                                   const std::optional<AfTerrainChart>& chart, const SunLightState& sun)
    {
        const at::Header& h = t.header;

        TerrainBufferData data{};
        std::memcpy(data.origin.data(), h.origin, sizeof(data.origin));
        data.cell_size = h.cell_size;
        data.extent[0] = at::extent(h.nx, h.cell_size);
        data.extent[1] = at::extent(h.nz, h.cell_size);
        data.height_min = h.height_min;
        data.height_range = h.height_range;
        data.grid_size[0] = static_cast<float>(h.nx);
        data.grid_size[1] = static_cast<float>(h.nz);
        data.layer_count = static_cast<float>(h.layer_count);
        data.sun_travel_dir[0] = sun.travel_dir.x;
        data.sun_travel_dir[1] = sun.travel_dir.y;
        data.sun_travel_dir[2] = sun.travel_dir.z;
        std::memcpy(data.sun_color.data(), sun.color, sizeof(data.sun_color));
        data.debug = g_terrain_tint_batches ? 1.0f : 0.0f;
        data.fullbright = t.fullbright ? 1.0f : 0.0f;
        for (std::size_t l = 0; l < at::max_layers; l++) {
            const bool has = l < t.num_layers;
            data.layer_uv_scale[l] = has ? t.layers[l].uv_scale : at::default_uv_scale;
            data.layer_triplanar[l] = has && t.layers[l].triplanar ? 1.0f : 0.0f;
        }
        data.underside_uv_scale = data.layer_uv_scale[0];
        ID3D11ShaderResourceView* detail_srvs[num_detail_textures] = {};
        ID3D11ShaderResourceView* normal_srvs[num_detail_textures] = {};
        for (std::size_t d = 0; d < num_detail_textures; d++) {
            const int bm = d < at::max_layers ? gpu.layer_bm[d] : gpu.underside_bm;
            const int detail_material =
                engine::detail_material(engine::DetailDraw::terrain, rf::gr::ALPHA_BLEND_NONE, bm);
            const std::optional<engine::DetailTexture> detail = engine::detail_texture(bm, detail_material);
            detail_srvs[d] = detail ? render_context.detail_texture_view(detail->bm) : nullptr;
            if (detail_srvs[d]) {
                data.detail[d] = {detail->texels_per_repeat, detail->strength, detail->inv_mean, 0.0f};
            }
            const std::optional<engine::NormalMap> normal_map = engine::normal_map(bm, detail_material);
            normal_srvs[d] = normal_map && normal_map->bm >= 0 ? render_context.detail_texture_view(normal_map->bm)
                                                               : nullptr;
            if (normal_srvs[d]) {
                data.detail[d][3] = normal_map->strength;
            }
            else if (normal_map && normal_map->bm < 0) {
                data.detail[d][3] = -normal_map->strength;
            }
        }
        ID3D11ShaderResourceView* overlay_srvs[num_overlay_srvs] = {};
        if (gpu.overlay_coverage) {
            data.overlay_count = static_cast<float>(t.num_overlays);
            overlay_srvs[at::max_overlays] = gpu.overlay_coverage;
        }
        for (std::size_t o = 0; o < at::max_overlays; o++) {
            const bool has = o < t.num_overlays;
            data.overlay_uv_scale[o] = has ? t.overlays[o].uv_scale : at::default_uv_scale;
            data.overlay_triplanar[o] = has && t.overlays[o].triplanar ? 1.0f : 0.0f;
            data.overlay_break_tiling[o] = has && t.overlays[o].break_tiling ? 1.0f : 0.0f;
            data.overlay_premultiplied[o] = gpu.overlay_premultiplied[o] ? 1.0f : 0.0f;
            overlay_srvs[o] = gpu.overlay_premultiplied[o] ? gpu.overlay_premultiplied[o].get()
                              : gpu.overlay_bm[o] >= 0 ? render_context.texture_view(gpu.overlay_bm[o])
                                                       : nullptr;
            data.overlay_enabled[o] = static_cast<float>(o) < data.overlay_count && overlay_srvs[o] ? 1.0f : 0.0f;
        }
        if (chart) {
            data.lm_chart = static_cast<float>(chart->chart);
            data.lm_origin[0] = chart->origin_x;
            data.lm_origin[1] = chart->origin_z;
            data.lm_texel_size = chart->texel_size;
        }
        else {
            data.lm_chart = -1.0f;
            data.lm_texel_size = 1.0f;
        }

        D3D11_MAPPED_SUBRESOURCE mapped;
        DF_GR_D3D11_CHECK_HR(context->Map(cbuffer_, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped));
        std::memcpy(mapped.pData, &data, sizeof(data));
        context->Unmap(cbuffer_, 0);

        // A missing layer shows layer 0, and a missing layer 0 the neutral white
        auto view = [&](int bm) -> ID3D11ShaderResourceView* {
            ID3D11ShaderResourceView* v = bm >= 0 ? render_context.texture_view(bm) : nullptr;
            if (!v && gpu.layer_bm[0] >= 0) v = render_context.texture_view(gpu.layer_bm[0]);
            return v ? v : render_context.texture_view(-1);
        };
        ID3D11ShaderResourceView* srvs[num_base_srvs] = {gpu.weights[0], gpu.weights[1], gpu.height};
        for (std::size_t l = 0; l < at::max_layers; l++) {
            srvs[3 + l] = view(gpu.layer_bm[l]);
        }
        srvs[3 + at::max_layers] = view(gpu.underside_bm);
        context->PSSetShaderResources(first_srv_slot, num_base_srvs - 1, srvs);
        context->PSSetShaderResources(overlay_srv_slot, num_overlay_srvs, overlay_srvs);
        context->PSSetShaderResources(detail_srv_slot, num_detail_textures, detail_srvs);
        context->PSSetShaderResources(normal_srv_slot, num_detail_textures, normal_srvs);

        ID3D11SamplerState* samplers[] = {render_context.wrap_sampler_state(), map_sampler_};
        context->PSSetSamplers(first_sampler_slot, 2, samplers);
        ID3D11Buffer* cbuffer = cbuffer_;
        context->PSSetConstantBuffers(cbuffer_slot, 1, &cbuffer);
        return true;
    }

    void TerrainRenderer::bind_crater(ID3D11DeviceContext* context, RenderContext& render_context, int bm)
    {
        ID3D11ShaderResourceView* srv = render_context.texture_view(bm);
        if (!srv) srv = render_context.texture_view(-1);
        context->PSSetShaderResources(crater_srv_slot, 1, &srv);
    }

    void TerrainRenderer::unbind(ID3D11DeviceContext* context)
    {
        ID3D11ShaderResourceView* srvs[num_srvs] = {};
        context->PSSetShaderResources(first_srv_slot, num_srvs, srvs);
        context->PSSetShaderResources(normal_srv_slot, num_detail_textures, srvs);
    }

    void TerrainRenderer::release()
    {
        gpu_.clear();
        keyed_.clear();
        cbuffer_.release();
        map_sampler_.release();
    }

}
