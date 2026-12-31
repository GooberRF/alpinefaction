#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <d3d11.h>
#include <common/ComPtr.h>
#include "gr_d3d11_liquid_mask.h"
#include "gr_d3d11_transform.h"
#include <gr_d3d11_engine.h>

namespace gr::d3d11
{
    class ShaderManager;

    // Matches the caustics gather: the cull bound now reaches the engine far clip above water and
    // collects from the whole level, so long water bodies routinely span more than eight rooms.
    constexpr int max_liquid_volumes = 16;

    // Never below stock's value, and only up to the far clip each frame starts with.
    // Zero/negative/NaN pass through to the engine's own handling.
    constexpr float liquid_far_clip_scale = 4.0f;
    inline float liquid_far_clip(float liquid_visibility)
    {
        if (!(liquid_visibility > 0.0f)) {
            return liquid_visibility;
        }
        return std::max(liquid_visibility, std::min(liquid_visibility * liquid_far_clip_scale, engine::level_default_far_clip()));
    }

    // Box arrives pre-expanded and already capped at the surface plane
    struct alignas(16) LiquidVolumeGPUData
    {
        std::array<float, 3> bbox_min; float _pad0;
        std::array<float, 3> bbox_max; float _pad1;
        LiquidMaskGPUData mask;
    };
    static_assert(sizeof(LiquidVolumeGPUData) == 96);
    static_assert(offsetof(LiquidVolumeGPUData, mask) == 32);

    struct alignas(16) LiquidBufferData
    {
        std::array<float, 3> eye_pos;        float mode;
        std::array<float, 3> cam_right;      float proj_sx;
        std::array<float, 3> cam_up;         float proj_sy;
        std::array<float, 3> cam_forward;    float viewport_w;
        float viewport_h; float surface_y; float visibility; float eye_under;
        std::array<float, 3> color;          float viewport_x;
        std::array<float, 3> over_fog_color; float over_fog_far;
        std::array<float, 4> params;
        float far_clip; float num_volumes; float dark_surface_y; float viewport_y;
        LiquidVolumeGPUData volumes[max_liquid_volumes];
        float depth_sz; float depth_tz; float depth_mode; float over_fog_near;
    };
    static_assert(sizeof(LiquidBufferData) == 160 + 96 * max_liquid_volumes);
    static_assert(offsetof(LiquidBufferData, volumes) == 144);
    static_assert(offsetof(LiquidBufferData, depth_sz) == 144 + 96 * max_liquid_volumes);
    static_assert(offsetof(LiquidBufferData, over_fog_near) == 156 + 96 * max_liquid_volumes);
    static_assert(sizeof(LiquidBufferData) % 16 == 0);

    struct LiquidState
    {
        int mode = 0;               // 0 = camera room has no liquid, else GRoom::liquid_type (1 water, 2 lava, 3 acid)
        float surface_y = 0.0f;
        float dark_surface_y = 0.0f;    // surface_y capped at the room's top, which a filled room's depth can overshoot
        rf::Vector3 color{1.0f, 1.0f, 1.0f};
        float alpha = 0.0f;
        float visibility = 1.0f;
        bool eye_under = false;
        bool eye_room_liquid = false;   // the camera's own room holds the liquid, not a room it can see into
        rf::Vector3 over_fog_color{0.0f, 0.0f, 0.0f};
        float over_fog_far = 0.0f;  // <= 0 means the level applies no distance fog
        float over_fog_near = 0.0f; // static per level, so it is not blended

        // Consumers want these, not the raw targets above
        rf::Vector3 blended_color{1.0f, 1.0f, 1.0f};
        float blended_alpha = 0.0f;
        float blended_visibility = 1.0f;
        float blended_surface_y = 0.0f;   // depth darkening only
        rf::Vector3 blended_over_fog_color{0.0f, 0.0f, 0.0f};
        float blended_over_fog_far = 0.0f;
    };

    class SceneDepthCapture
    {
    public:
        void reset(ID3D11Device* device, ID3D11DeviceContext* device_context, ID3D11Texture2D* depth_texture);
        // Allocates the full-size copy on first use; levels without liquid never pay for it
        bool ensure(ID3D11Device* device, ID3D11DeviceContext* device_context, ShaderManager& shader_manager);
        // Copies at least this area, or all of it for null. The farthest sample of a multisampled depth buffer, or
        // sample 0. True when a pass drew it and left its own state on the pipeline
        bool capture(ID3D11DeviceContext* device_context, bool farthest, const D3D11_RECT* area);
        // Adds this area to the last capture, as if that had been larger from the start: what was drawn since has to be
        // inside of it. Same result.
        bool extend(ID3D11DeviceContext* device_context, bool farthest, const D3D11_RECT& area);

        // 0 none, 1 Texture2D, matching LiquidBufferData::depth_mode
        float mode() const
        {
            return copy_srv_ ? 1.0f : 0.0f;
        }

    private:
        void bind(ID3D11DeviceContext* device_context);
        bool create_resolve_objects(ID3D11Device* device, ShaderManager& shader_manager);
        void release_copy();
        void draw_copy(ID3D11DeviceContext* device_context, bool farthest, const D3D11_RECT& area);

        ComPtr<ID3D11Texture2D> depth_texture_;
        ComPtr<ID3D11Texture2D> copy_texture_;
        ComPtr<ID3D11ShaderResourceView> copy_srv_;
        ComPtr<ID3D11Texture2D> stand_in_texture_;
        ComPtr<ID3D11ShaderResourceView> stand_in_srv_;
        // Only where the depth buffer can be read
        ComPtr<ID3D11DepthStencilView> copy_dsv_;
        ComPtr<ID3D11ShaderResourceView> depth_srv_;
        ComPtr<ID3D11VertexShader> resolve_vs_;
        ComPtr<ID3D11PixelShader> resolve_ps_;
        ComPtr<ID3D11PixelShader> resolve_farthest_ps_;
        ComPtr<ID3D11DepthStencilState> resolve_depth_state_;
        ComPtr<ID3D11RasterizerState> resolve_rasterizer_state_;
        D3D11_TEXTURE2D_DESC depth_desc_{};
        D3D11_RECT captured_{};
        bool multisampled_ = false;
        bool readable_ = false;
        bool copy_failed_ = false;
    };

    class LiquidFxRenderer
    {
    public:
        explicit LiquidFxRenderer(ID3D11Device* device);

        // Must be given the main scene's camera, not the globals at flip time. Returns the
        // projection to apply: submerged, the far plane is widened to the engine's cull distance.
        Projection update(ID3D11DeviceContext* device_context, const Projection& projection,
                          const rf::Vector3& eye_pos, const rf::Matrix3& eye_orient,
                          float scene_depth_mode, const LiquidVolumeMask& mask);

        // b6 must not stay live while the engine renders from another camera into a texture
        void write_disabled(ID3D11DeviceContext* device_context);
        void rewrite(ID3D11DeviceContext* device_context);

        // Colour the underwater fog converges to at long range, for a pixel at eye height
        bool background_color(rf::Vector3& out) const;

        const LiquidState& state() const
        {
            return state_;
        }

        operator ID3D11Buffer*() const
        {
            return buffer_;
        }

    private:
        void upload(ID3D11DeviceContext* device_context, const LiquidBufferData& data);
        void snap_blend();

        ComPtr<ID3D11Buffer> buffer_;
        LiquidState state_;
        LiquidBufferData data_{};
        rf::Vector3 eye_pos_{};   // scene camera the current state was built from
        bool disabled_uploaded_ = true;   // buffer was created zeroed
        int64_t last_update_ms_ = -1;
    };
}
