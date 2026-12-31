#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <iterator>
#include <gr_d3d11_engine.h>
#include <xlog/xlog.h>
#include <common/gr_d3d11/gr_d3d11_light_grid.h>
#include <common/gr_d3d11/gr_d3d11_util.h>

namespace gr::d3d11
{
    // light_records, light_cells and light_indices in standard_ps.hlsl
    static constexpr UINT light_grid_srv_slot = 36;
    static constexpr int record_texels = sizeof(GpuPointLight) / sizeof(std::array<float, 4>);

    // Far end of the first depth slice
    static constexpr float first_slice_depth = 1.0f;
    // Widens each slice for the shader's own rounding of the depth
    static constexpr float slice_margin = 0.001f;
    // Nearest depth a cell is taken to reach
    static constexpr float min_depth = 1.0e-3f;
    // Stands for no limit, small enough to be squared
    static constexpr float unlimited = 1.0e9f;

    namespace
    {
        // Must stay byte for byte with LightGridBuffer (b11) in standard_ps.hlsl
        struct LightGridBufferData
        {
            std::array<float, 2> origin;
            std::array<float, 2> tile_scale;
            std::array<float, 3> dims;
            float slice_scale;
            float slice_bias;
            std::array<float, 3> _pad;
        };
        static_assert(offsetof(LightGridBufferData, tile_scale) == 8);
        static_assert(offsetof(LightGridBufferData, dims) == 16);
        static_assert(offsetof(LightGridBufferData, slice_scale) == 28);
        static_assert(offsetof(LightGridBufferData, slice_bias) == 32);
        static_assert(sizeof(LightGridBufferData) == 48);
    }

    // MSVC keeps these in registers, unlike std::min and std::max, which take references
    static float min_of(float a, float b)
    {
        return a < b ? a : b;
    }

    static float max_of(float a, float b)
    {
        return a > b ? a : b;
    }

    static float sq(float value)
    {
        return value * value;
    }

    static float distance_to_range(float value, float low, float high)
    {
        return max_of(max_of(low - value, value - high), 0.0f);
    }

    namespace
    {
        struct TileRange
        {
            int first;
            int last;
        };
    }

    // The columns or rows that view space positions from low to high fall in, seen from any depth between the
    // inverses given. Both inverses are 1 in an orthographic view.
    static TileRange tile_range(float low, float high, float scale, float inv_near, float inv_far, int num_tiles)
    {
        const float half = 0.5f * static_cast<float>(num_tiles);
        const float ndc_low = min_of(low * inv_near, low * inv_far) * scale;
        const float ndc_high = max_of(high * inv_near, high * inv_far) * scale;
        const float last_tile = static_cast<float>(num_tiles);
        return {
            static_cast<int>(min_of(max_of((ndc_low + 1.0f) * half, 0.0f), last_tile)),
            static_cast<int>(min_of(max_of((ndc_high + 1.0f) * half, -1.0f), last_tile - 1.0f)),
        };
    }

    static void create_buffer(ID3D11Device* device, DXGI_FORMAT format, UINT num_elements, UINT element_size,
                              ComPtr<ID3D11Buffer>& buffer, ComPtr<ID3D11ShaderResourceView>& srv)
    {
        CD3D11_BUFFER_DESC desc{
            num_elements * element_size,
            D3D11_BIND_SHADER_RESOURCE,
            D3D11_USAGE_DYNAMIC,
            D3D11_CPU_ACCESS_WRITE,
        };
        DF_GR_D3D11_CHECK_HR(device->CreateBuffer(&desc, nullptr, &buffer));
        D3D11_SHADER_RESOURCE_VIEW_DESC srv_desc{};
        srv_desc.Format = format;
        srv_desc.ViewDimension = D3D11_SRV_DIMENSION_BUFFEREX;
        srv_desc.BufferEx.NumElements = num_elements;
        DF_GR_D3D11_CHECK_HR(device->CreateShaderResourceView(buffer, &srv_desc, &srv));
    }

    GpuPointLight make_gpu_point_light(const rf::gr::Light& light)
    {
        GpuPointLight gpu_light{};
        gpu_light.pos = {light.vec.x, light.vec.y, light.vec.z};
        gpu_light.radius = light.rad_2;
        gpu_light.color = {light.r, light.g, light.b};
        gpu_light.atten_algo = static_cast<float>(light.attenuation_algorithm);
        gpu_light.shadow_slot = -1.0f;
        if (light.type == rf::gr::LT_SPOT) {
            gpu_light.light_type = 1.0f;
            gpu_light.spot_dir = {light.spotlight_dir.x, light.spotlight_dir.y, light.spotlight_dir.z};
            gpu_light.spot_fov1_dot = light.spotlight_fov1_dot;
            gpu_light.spot_fov2_dot = light.spotlight_fov2_dot;
            gpu_light.spot_atten = light.spotlight_atten;
            gpu_light.spot_sq_falloff = light.use_squared_fov_falloff ? 1.0f : 0.0f;
        }
        else if (light.type == rf::gr::LT_TUBE) {
            gpu_light.light_type = 2.0f;
            gpu_light.pos2 = {light.vec2.x, light.vec2.y, light.vec2.z};
        }
        return gpu_light;
    }

    float spotlight_reach(const rf::gr::Light& light)
    {
        const float range_scale = 1.0f - light.spotlight_atten;
        return range_scale > light.rad_2 / unlimited ? light.rad_2 / range_scale : unlimited;
    }

    LightGrid::LightGrid(ID3D11Device* device)
    {
        LightGridBufferData init_data{};
        D3D11_SUBRESOURCE_DATA subres_data{&init_data, 0, 0};
        CD3D11_BUFFER_DESC desc{
            sizeof(LightGridBufferData),
            D3D11_BIND_CONSTANT_BUFFER,
            D3D11_USAGE_DYNAMIC,
            D3D11_CPU_ACCESS_WRITE,
        };
        DF_GR_D3D11_CHECK_HR(device->CreateBuffer(&desc, &subres_data, &cbuffer_));

        create_buffer(device, DXGI_FORMAT_R32G32B32A32_FLOAT, max_lights * record_texels, sizeof(std::array<float, 4>),
                      record_buffer_, record_srv_);
        create_buffer(device, DXGI_FORMAT_R32G32_UINT, num_cells, 2 * sizeof(uint32_t), cell_buffer_, cell_srv_);
        create_buffer(device, DXGI_FORMAT_R16_UINT, max_indices, sizeof(uint16_t), index_buffer_, index_srv_);
    }

    void LightGrid::set_view(const Projection& proj, const rf::Vector3& eye_pos, const rf::Matrix3& eye_orient)
    {
        view_.proj = proj;
        view_.eye_pos = eye_pos;
        view_.eye_orient = eye_orient;
    }

    void LightGrid::set_viewport(const D3D11_VIEWPORT& viewport)
    {
        view_.viewport = viewport;
    }

    // Passes that switch the view and back without lights between them do not cost a rebuild
    bool LightGrid::built_for_view() const
    {
        return view_.proj == built_view_.proj
            && std::memcmp(&view_.eye_pos, &built_view_.eye_pos, sizeof(view_.eye_pos)) == 0
            && std::memcmp(&view_.eye_orient, &built_view_.eye_orient, sizeof(view_.eye_orient)) == 0
            && std::memcmp(&view_.viewport, &built_view_.viewport, sizeof(view_.viewport)) == 0;
    }

    rf::Vector3 LightGrid::to_view(const rf::Vector3& dir) const
    {
        const rf::Matrix3& orient = view_.eye_orient;
        return {dir.dot_prod(orient.rvec), dir.dot_prod(orient.uvec), dir.dot_prod(orient.fvec)};
    }

    LightGrid::Bounds LightGrid::light_bounds(const rf::gr::Light& light) const
    {
        const rf::Vector3 pos = to_view(light.vec - view_.eye_pos);
        if (light.type == rf::gr::LT_TUBE) {
            const rf::Vector3 half = to_view(light.vec2 - light.vec) * 0.5f;
            return {pos + half, half.len() + light.rad_2};
        }
        if (light.type != rf::gr::LT_SPOT) {
            return {pos, light.rad_2};
        }

        const float reach = spotlight_reach(light);
        const float cos_angle = -light.spotlight_fov2_dot;
        if (cos_angle <= 0.0f || reach == unlimited) {
            return {pos, reach};
        }
        // Bounding sphere of the cone: around its whole surface while narrow, else around its base circle
        const rf::Vector3 dir = to_view(light.spotlight_dir);
        const float narrow_radius = reach / (2.0f * cos_angle);
        if (cos_angle * cos_angle > 0.5f) {
            return {pos + dir * narrow_radius, narrow_radius};
        }
        return {pos + dir * (reach * cos_angle), reach * std::sqrt(1.0f - cos_angle * cos_angle)};
    }

    bool LightGrid::in_view(const Bounds& bounds) const
    {
        const rf::Vector3& center = bounds.center;
        // Past a side plane by more than the radius
        const auto outside = [&](float offset, float scale) {
            return view_.proj.is_orthographic()
                ? (std::abs(offset) - bounds.radius) * scale > 1.0f
                : std::abs(offset) * scale - center.z > bounds.radius * std::sqrt(1.0f + scale * scale);
        };
        const bool behind = !view_.proj.is_orthographic() && center.z + bounds.radius <= 0.0f;
        return !behind && !outside(center.x, view_.proj.scale_x()) && !outside(center.y, view_.proj.scale_y());
    }

    std::optional<LightGrid::Bounds> LightGrid::visible_bounds(const rf::gr::Light& light) const
    {
        // Subtractive lights have only ever worked in the lightmap bake
        const bool lit = light.on && light.rad_2 > 0.0f && light.r >= 0.0f && light.g >= 0.0f && light.b >= 0.0f
            && light.r + light.g + light.b > 0.0f;
        const bool positional = light.type == rf::gr::LT_POINT || light.type == rf::gr::LT_SPOT
            || light.type == rf::gr::LT_TUBE;
        if (!lit || !positional) {
            return {};
        }
        const Bounds bounds = light_bounds(light);
        if (!in_view(bounds)) {
            return {};
        }
        return bounds;
    }

    bool LightGrid::sphere_in_view(const rf::Vector3& center, float radius) const
    {
        return in_view({to_view(center - view_.eye_pos), radius});
    }

    void LightGrid::set_shadowed_lights(std::span<const ShadowedLight> lights)
    {
        if (!std::ranges::equal(lights, shadowed_lights_)) {
            shadowed_lights_.assign(lights.begin(), lights.end());
            dirty_ = true;
        }
    }

    float LightGrid::shadow_slot(const rf::gr::Light& light) const
    {
        const auto it = std::ranges::find(shadowed_lights_, &light, &ShadowedLight::light);
        if (it == shadowed_lights_.end() || light.type == rf::gr::LT_TUBE || it->pose != ShadowPose{light}) {
            return -1.0f;
        }
        return static_cast<float>(it->slot);
    }

    void LightGrid::gather_lights()
    {
        scene_lights_.clear();
        engine::scene_lights(scene_lights_);

        candidates_.clear();
        for (const rf::gr::Light* light : scene_lights_) {
            if (const std::optional<Bounds> bounds = visible_bounds(*light)) {
                candidates_.push_back({light, *bounds, bounds->center.len() - bounds->radius});
            }
        }
        // Nearest first, so that running out of room drops the farthest
        std::sort(candidates_.begin(), candidates_.end(), [](const Candidate& a, const Candidate& b) {
            return a.distance < b.distance;
        });
    }

    void LightGrid::update_slices()
    {
        slice_depths_.fill(unlimited);
        if (view_.proj.is_orthographic()) {
            slice_scale_ = 0.0f;
            slice_bias_ = 0.0f;
            slice_depths_[0] = -unlimited;
            return;
        }
        float far_depth = 0.0f;
        for (const Candidate& candidate : candidates_) {
            far_depth = std::max(far_depth, candidate.bounds.center.z + candidate.bounds.radius);
        }
        far_depth =
            std::clamp(far_depth, 2.0f * first_slice_depth, std::max(view_.proj.z_far(), 2.0f * first_slice_depth));

        // Slice 1 starts at first_slice_depth and the last one ends at far_depth. The shader puts anything nearer or
        // farther in the first and the last slice.
        slice_scale_ = static_cast<float>(num_slices - 1) / std::log2(far_depth / first_slice_depth);
        slice_bias_ = 1.0f - std::log2(first_slice_depth) * slice_scale_;
        slice_depths_[0] = 0.0f;
        for (int i = 1; i < num_slices; ++i) {
            slice_depths_[i] = std::exp2((static_cast<float>(i) - slice_bias_) / slice_scale_);
        }
    }

    // Lists the light in every cell its bounds touch, or in none when they do not all have room. Returns whether it is
    // listed.
    bool LightGrid::add_to_cells(const Candidate& candidate, int light_index, CellLists& lists)
    {
        const Bounds& bounds = candidate.bounds;
        const rf::Vector3& center = bounds.center;
        const bool ortho = view_.proj.is_orthographic();
        const float radius_sq = sq(bounds.radius);
        // Rows count down the screen
        const float row_height = -2.0f / (num_rows * view_.proj.scale_y());
        const float top = 1.0f / view_.proj.scale_y();
        const std::size_t first_run = lists.runs.size();
        int num_references = 0;

        const auto add_run = [&](int first_cell, int num_run_cells) {
            num_references += num_run_cells;
            lists.runs.push_back({static_cast<uint16_t>(first_cell), static_cast<uint16_t>(num_run_cells),
                                  static_cast<uint16_t>(light_index)});
        };

        for (int slice = 0; slice < (ortho ? 1 : num_slices); ++slice) {
            // The part of the slice the light can reach
            const float near_depth = max_of(slice_depths_[slice] * (1.0f - slice_margin), center.z - bounds.radius);
            const float far_depth = min_of(slice_depths_[slice + 1] * (1.0f + slice_margin), center.z + bounds.radius);
            if (!ortho && near_depth > far_depth) {
                if (slice_depths_[slice] > center.z + bounds.radius) {
                    break;
                }
                continue;
            }
            const float inv_near = ortho ? 1.0f : 1.0f / max_of(near_depth, min_depth);
            const float inv_far = ortho ? 1.0f : 1.0f / max_of(far_depth, min_depth);
            // The light's disc at the depth of the slice where it is widest
            const float disc_sq = radius_sq - (ortho ? 0.0f : sq(distance_to_range(center.z, near_depth, far_depth)));
            if (disc_sq < 0.0f) {
                continue;
            }
            // Lights large enough to cover the whole slice are common
            constexpr int num_slice_cells = num_rows * num_columns;
            const float view_depth = ortho ? 1.0f : far_depth;
            const float corner_sq = sq(std::abs(center.x) + view_depth / view_.proj.scale_x())
                + sq(std::abs(center.y) + view_depth / view_.proj.scale_y());
            if (corner_sq <= disc_sq) {
                add_run(slice * num_slice_cells, num_slice_cells);
                continue;
            }
            const float disc = std::sqrt(disc_sq);
            const TileRange rows = tile_range(-center.y - disc, -center.y + disc, view_.proj.scale_y(), inv_near,
                                              inv_far, num_rows);
            for (int row = rows.first; row <= rows.last; ++row) {
                // How far the row's own band is from the center narrows the disc
                const float edge0 = top + row_height * static_cast<float>(row);
                const float edge1 = edge0 + row_height;
                const float band_low = ortho ? edge1 : min_of(edge1 * near_depth, edge1 * far_depth);
                const float band_high = ortho ? edge0 : max_of(edge0 * near_depth, edge0 * far_depth);
                const float chord_sq = disc_sq - sq(distance_to_range(center.y, band_low, band_high));
                if (chord_sq < 0.0f) {
                    continue;
                }
                const float chord = std::sqrt(chord_sq);
                const TileRange columns = tile_range(center.x - chord, center.x + chord, view_.proj.scale_x(), inv_near,
                                                     inv_far, num_columns);
                if (columns.first <= columns.last) {
                    add_run(slice * num_slice_cells + row * num_columns + columns.first,
                            columns.last - columns.first + 1);
                }
            }
        }
        if (num_references_ + num_references > max_indices) {
            lists.runs.resize(first_run);
            warn_overflow();
            return false;
        }
        num_references_ += num_references;
        for (std::size_t i = first_run; i < lists.runs.size(); ++i) {
            const Run& run = lists.runs[i];
            ++lists.count_changes[run.first_cell];
            --lists.count_changes[run.first_cell + run.num_cells];
        }
        return lists.runs.size() > first_run;
    }

    void LightGrid::warn_overflow()
    {
        if (!overflow_logged_) {
            overflow_logged_ = true;
            xlog::warn("Too many lights in view, some are not drawn");
        }
    }

    void LightGrid::add_lights(bool dynamic, CellLists& lists)
    {
        for (const Candidate& candidate : candidates_) {
            if (candidate.light->dynamic != dynamic) {
                continue;
            }
            if (records_.size() == max_lights) {
                warn_overflow();
                break;
            }
            if (add_to_cells(candidate, static_cast<int>(records_.size()), lists)) {
                records_.push_back(make_gpu_point_light(*candidate.light));
                records_.back().shadow_slot = shadow_slot(*candidate.light);
            }
        }
    }

    void LightGrid::update(ID3D11DeviceContext* device_context)
    {
        if (!dirty_ && built_for_view()) {
            return;
        }
        dirty_ = false;
        built_view_ = view_;

        num_references_ = 0;
        records_.clear();
        for (CellLists* lists : {&dynamic_lists_, &static_lists_}) {
            lists->runs.clear();
            lists->count_changes.fill(0);
            lists->num_lights = 0;
        }

        gather_lights();
        update_slices();
        // Dynamic lights first, so that static ones cannot take their room
        add_lights(true, dynamic_lists_);
        add_lights(false, static_lists_);
        has_dynamic_lights_ = !dynamic_lists_.runs.empty();
        has_static_lights_ = !static_lists_.runs.empty();

        if (has_lights()) {
            upload(device_context);
        }
    }

    int LightGrid::CellLists::reserve(int cell, uint32_t first_index)
    {
        num_lights += count_changes[cell];
        const int count = std::min(num_lights, max_cell_lights);
        next[cell] = first_index;
        end[cell] = first_index + count;
        return count;
    }

    void LightGrid::upload(ID3D11DeviceContext* device_context)
    {
        const auto map = [device_context](ID3D11Buffer* buffer) {
            D3D11_MAPPED_SUBRESOURCE mapped_subres;
            DF_GR_D3D11_CHECK_HR(device_context->Map(buffer, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped_subres));
            return mapped_subres.pData;
        };

        LightGridBufferData data{};
        data.origin = {view_.viewport.TopLeftX, view_.viewport.TopLeftY};
        data.tile_scale = {num_columns / view_.viewport.Width, num_rows / view_.viewport.Height};
        data.dims = {num_columns, num_rows, num_slices};
        data.slice_scale = slice_scale_;
        data.slice_bias = slice_bias_;
        std::memcpy(map(cbuffer_), &data, sizeof(data));
        device_context->Unmap(cbuffer_, 0);

        std::memcpy(map(record_buffer_), records_.data(), records_.size() * sizeof(GpuPointLight));
        device_context->Unmap(record_buffer_, 0);

        // The index list holds a cell's dynamic lights before its static ones
        auto* cells = static_cast<uint32_t*>(map(cell_buffer_));
        uint32_t num_indices = 0;
        for (int i = 0; i < num_cells; ++i) {
            const int num_dynamic = dynamic_lists_.reserve(i, num_indices);
            const int num_static = static_lists_.reserve(i, num_indices + num_dynamic);
            cells[2 * i] = num_indices;
            cells[2 * i + 1] = num_dynamic | num_static << 16;
            num_indices += num_dynamic + num_static;
            if (std::max(dynamic_lists_.num_lights, static_lists_.num_lights) > max_cell_lights) {
                warn_overflow();
            }
        }
        device_context->Unmap(cell_buffer_, 0);

        // Filled out of order, which mapped memory is slow at
        indices_.resize(num_indices);
        for (CellLists* lists : {&dynamic_lists_, &static_lists_}) {
            for (const Run& run : lists->runs) {
                for (int cell = run.first_cell; cell < run.first_cell + run.num_cells; ++cell) {
                    if (lists->next[cell] < lists->end[cell]) {
                        indices_[lists->next[cell]++] = run.light;
                    }
                }
            }
        }
        std::memcpy(map(index_buffer_), indices_.data(), indices_.size() * sizeof(uint16_t));
        device_context->Unmap(index_buffer_, 0);

        ID3D11ShaderResourceView* srvs[] = {record_srv_, cell_srv_, index_srv_};
        device_context->PSSetShaderResources(light_grid_srv_slot, std::size(srvs), srvs);
    }
}
