#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>
#include <common/ComPtr.h>
#include <d3d11.h>
#include <gr_d3d11_engine.h>
#include "gr_d3d11_transform.h"

namespace gr::d3d11
{
    // Which point lights a draw takes
    enum class PointLights
    {
        none,
        relief_only, // none, but the grid has static ones that normal mapped level geometry reads
        gathered, // rf::gr::relevant_lights as they are, up to max_point_lights
        dynamic,  // the dynamic lights around each pixel
        all,      // the dynamic and the static ones
    };

    // Must stay byte for byte with PointLight in standard_ps.hlsl
    struct GpuPointLight
    {
        std::array<float, 3> pos;
        float radius;
        std::array<float, 3> color;
        float light_type;                 // 0=omni, 1=spot, 2=tube
        std::array<float, 3> spot_dir;    // spotlight direction (0,0,0 for omni)
        float spot_fov1_dot;              // -cos(fov1/2): inner cone threshold (negated)
        float spot_fov2_dot;              // -cos(fov2/2): outer cone threshold (negated)
        float spot_atten;                 // spotlight distance attenuation modifier
        float spot_sq_falloff;            // 1.0 if squared cone falloff, 0.0 for linear
        float atten_algo;                 // distance attenuation: 0=linear, 1=squared, 2=cosine, 3=sqrt
        std::array<float, 3> pos2;        // tube light second endpoint
        float shadow_slot;                // first of the light's shadow records, -1 casts no shadows
    };
    static_assert(offsetof(GpuPointLight, radius) == 12);
    static_assert(offsetof(GpuPointLight, color) == 16);
    static_assert(offsetof(GpuPointLight, spot_dir) == 32);
    static_assert(offsetof(GpuPointLight, spot_fov2_dot) == 48);
    static_assert(offsetof(GpuPointLight, pos2) == 64);
    static_assert(sizeof(GpuPointLight) == 80);

    GpuPointLight make_gpu_point_light(const rf::gr::Light& light);

    // How far a spotlight reaches: the shader scales the distance by 1 - atten before it compares it with the radius
    float spotlight_reach(const rf::gr::Light& light);

    // What the shadow map of a spotlight or a point light depends on
    struct ShadowPose
    {
        explicit ShadowPose(const rf::gr::Light& light) :
            is_spot{light.type == rf::gr::LT_SPOT}, pos{light.vec}, reach{light.rad_2}
        {
            if (is_spot) {
                dir = light.spotlight_dir;
                outer_cone_dot = light.spotlight_fov2_dot;
                reach = spotlight_reach(light);
            }
        }

        bool operator==(const ShadowPose&) const = default;

        bool is_spot;
        rf::Vector3 pos;
        float reach;
        // Of a spotlight
        rf::Vector3 dir{0.0f, 0.0f, 0.0f};
        float outer_cone_dot = 0.0f; // negated, as the light has it
    };

    // A spotlight or a point light with a shadow map
    struct ShadowedLight
    {
        bool operator==(const ShadowedLight&) const = default;

        const rf::gr::Light* light;
        ShadowPose pose;
        int slot; // of its first shadow record
    };

    // Clustered lights: every light that reaches the view, listed per cell of a grid over its volume, so that a pixel
    // only visits the lights around it. Built when a draw first asks for it after the view or the frame changes.
    class LightGrid
    {
    public:
        struct Bounds
        {
            rf::Vector3 center; // in view space
            float radius;
        };

        LightGrid(ID3D11Device* device);

        void set_view(const Projection& proj, const rf::Vector3& eye_pos, const rf::Matrix3& eye_orient);
        void set_viewport(const D3D11_VIEWPORT& viewport);

        // The lights may have changed
        void invalidate()
        {
            dirty_ = true;
        }

        void update(ID3D11DeviceContext* device_context);

        // The lights that have a shadow map until the next call. One that has moved since then casts none.
        void set_shadowed_lights(std::span<const ShadowedLight> lights);

        // None when the light is off, subtractive or not in view
        std::optional<Bounds> visible_bounds(const rf::gr::Light& light) const;

        // Whether the view reaches a sphere in the world
        bool sphere_in_view(const rf::Vector3& center, float radius) const;

        const Projection& projection() const
        {
            return view_.proj;
        }

        // Whether any light reaches the view, once updated
        bool has_dynamic_lights() const
        {
            return has_dynamic_lights_;
        }

        bool has_lights() const
        {
            return has_dynamic_lights_ || has_static_lights_;
        }

        operator ID3D11Buffer*() const
        {
            return cbuffer_;
        }

    private:
        static constexpr int num_columns = 16;
        static constexpr int num_rows = 9;
        static constexpr int num_slices = 24;
        static constexpr int num_cells = num_columns * num_rows * num_slices;
        static constexpr int max_lights = 4096;
        static constexpr int max_cell_lights = 512; // of each kind
        static constexpr int max_indices = 0x80000;

        struct View
        {
            Projection proj;
            rf::Vector3 eye_pos;
            rf::Matrix3 eye_orient;
            D3D11_VIEWPORT viewport;
        };

        struct Candidate
        {
            const rf::gr::Light* light;
            Bounds bounds;
            float distance;
        };

        // A light in the lists of consecutive cells
        struct Run
        {
            uint16_t first_cell;
            uint16_t num_cells;
            uint16_t light;
        };

        struct CellLists
        {
            // Gives a cell its place in the index list and returns how many lights it keeps. Takes the cells in order.
            int reserve(int cell, uint32_t first_index);

            std::vector<Run> runs;
            std::array<int16_t, num_cells + 1> count_changes; // from the cell before
            int num_lights; // in the cell last reserved
            std::array<uint32_t, num_cells> next;
            std::array<uint32_t, num_cells> end;
        };

        rf::Vector3 to_view(const rf::Vector3& dir) const;
        Bounds light_bounds(const rf::gr::Light& light) const;
        bool in_view(const Bounds& bounds) const;
        bool built_for_view() const;
        void gather_lights();
        void add_lights(bool dynamic, CellLists& lists);
        float shadow_slot(const rf::gr::Light& light) const;
        void update_slices();
        bool add_to_cells(const Candidate& candidate, int light_index, CellLists& lists);
        void warn_overflow();
        void upload(ID3D11DeviceContext* device_context);

        ComPtr<ID3D11Buffer> cbuffer_;
        ComPtr<ID3D11Buffer> record_buffer_;
        ComPtr<ID3D11Buffer> cell_buffer_;
        ComPtr<ID3D11Buffer> index_buffer_;
        ComPtr<ID3D11ShaderResourceView> record_srv_;
        ComPtr<ID3D11ShaderResourceView> cell_srv_;
        ComPtr<ID3D11ShaderResourceView> index_srv_;

        View view_{};
        View built_view_{}; // what the grid was last built for
        bool dirty_ = true;
        bool overflow_logged_ = false;

        bool has_dynamic_lights_ = false;
        bool has_static_lights_ = false;
        float slice_scale_ = 0.0f;
        float slice_bias_ = 0.0f;
        std::array<float, num_slices + 1> slice_depths_{};
        std::vector<ShadowedLight> shadowed_lights_;
        std::vector<const rf::gr::Light*> scene_lights_;
        std::vector<Candidate> candidates_;
        std::vector<GpuPointLight> records_;
        CellLists dynamic_lists_;
        CellLists static_lists_;
        int num_references_ = 0;
        std::vector<uint16_t> indices_;
    };
}
