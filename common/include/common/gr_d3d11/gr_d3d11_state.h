#pragma once

#include <unordered_map>
#include <map>
#include <d3d11.h>
#include <common/ComPtr.h>
#include <gr_d3d11_engine.h>

namespace gr::d3d11
{
    class StateManager
    {
    public:
        StateManager(ComPtr<ID3D11Device> device);

        ID3D11RasterizerState* lookup_rasterizer_state(D3D11_CULL_MODE cull_mode, int depth_bias = 0, bool depth_clip_enable = true,
                                                       float slope_scaled_depth_bias = 0.0f)
        {
            auto key = std::make_tuple(cull_mode, depth_bias, depth_clip_enable, slope_scaled_depth_bias);
            auto it = rasterizer_state_cache_.find(key);
            if (it != rasterizer_state_cache_.end()) {
                return it->second;
            }
            auto p = rasterizer_state_cache_.emplace(
                key, create_rasterizer_state(cull_mode, depth_bias, depth_clip_enable, slope_scaled_depth_bias));
            return p.first->second;
        }

        // render: the diffuse texture's own options, used by slot 0 only
        ID3D11SamplerState* lookup_sampler_state(rf::gr::TextureSource ts, int slot, bool picmip_active = false,
                                                 AtxSpec::Render render = {})
        {
            if (ts == rf::gr::TEXTURE_SOURCE_NONE) {
                // we are binding a dummy white textures
                ts = rf::gr::TEXTURE_SOURCE_CLAMP;
            }

            if (slot == 1) {
                ts = rf::gr::TEXTURE_SOURCE_CLAMP;
                render = {};
            }

            // At r_picmip == 1 the two variants are identical — collapse the key so we
            // don't allocate duplicate D3D11 samplers and don't cause no-op PSSetSamplers
            // calls when geometry scopes toggle picmip_active.
            bool needs_variant = picmip_active && engine::picmip() > 1;
            int key = static_cast<int>(ts) | (needs_variant ? 0x10000 : 0) | (render.nearest ? 0x20000 : 0)
                | (static_cast<int>(render.wrap_u) << 18) | (static_cast<int>(render.wrap_v) << 20);
            auto it = sampler_state_cache_.find(key);
            if (it != sampler_state_cache_.end()) {
                return it->second;
            }

            auto p = sampler_state_cache_.emplace(key, create_sampler_state(ts, needs_variant, render));
            return p.first->second;
        }

        // zero_alpha, without blending only: writes 0 for alpha whatever the shader's is
        ID3D11BlendState* lookup_blend_state(rf::gr::AlphaBlend ab, bool zero_alpha = false)
        {
            int key = static_cast<int>(ab) | (zero_alpha ? 1 << 8 : 0);
            auto it = blend_state_cache_.find(key);
            if (it != blend_state_cache_.end()) {
                return it->second;
            }

            auto p = blend_state_cache_.emplace(key, create_blend_state(ab, zero_alpha));
            return p.first->second;
        }

        ID3D11DepthStencilState* lookup_depth_stencil_state(rf::gr::ZbufferType zbt)
        {
            int key = static_cast<int>(zbt) | (static_cast<int>(rf::gr::screen.depthbuffer_type) << 8);
            auto it = depth_stencil_state_cache_.find(key);
            if (it != depth_stencil_state_cache_.end()) {
                return it->second;
            }

            auto p = depth_stencil_state_cache_.emplace(key, create_depth_stencil_state(zbt));
            return p.first->second;
        }

        void clear_sampler_state_cache()
        {
            sampler_state_cache_.clear();
        }

        // Outline rendering states
        ID3D11DepthStencilState* get_outline_stencil_mark_state();
        ID3D11DepthStencilState* get_outline_stencil_mark_xray_state();
        // Without depth writes for a faded outline, which must not hide the liquid drawn after it
        ID3D11DepthStencilState* get_outline_depth_test_state(bool write_depth);
        ID3D11DepthStencilState* get_outline_xray_state();
        ID3D11BlendState* get_no_color_write_blend_state();
        ID3D11BlendState* get_alpha_to_coverage_blend_state();

        // Compares with the reversed depth of a light shadow map
        ID3D11SamplerState* get_light_shadow_sampler_state();
        // Linear and clamped whatever the texture filter
        ID3D11SamplerState* get_plane_reflection_sampler_state();

    private:
        ComPtr<ID3D11RasterizerState> create_rasterizer_state(D3D11_CULL_MODE cull_mode, int depth_bias, bool depth_clip_enable,
                                                              float slope_scaled_depth_bias);
        ComPtr<ID3D11SamplerState> create_sampler_state(rf::gr::TextureSource ts, bool picmip_active,
                                                        const AtxSpec::Render& render);
        ComPtr<ID3D11BlendState> create_blend_state(rf::gr::AlphaBlend ab, bool zero_alpha);
        ComPtr<ID3D11DepthStencilState> create_depth_stencil_state(rf::gr::ZbufferType zbt);

        ComPtr<ID3D11Device> device_;
        std::unordered_map<int, ComPtr<ID3D11SamplerState>> sampler_state_cache_;
        std::unordered_map<int, ComPtr<ID3D11BlendState>> blend_state_cache_;
        std::unordered_map<int, ComPtr<ID3D11DepthStencilState>> depth_stencil_state_cache_;
        std::map<std::tuple<D3D11_CULL_MODE, int, bool, float>, ComPtr<ID3D11RasterizerState>> rasterizer_state_cache_;

        // Outline rendering states (lazily created)
        ComPtr<ID3D11DepthStencilState> outline_stencil_mark_state_;
        ComPtr<ID3D11DepthStencilState> outline_stencil_mark_xray_state_;
        ComPtr<ID3D11DepthStencilState> outline_depth_test_state_;
        ComPtr<ID3D11DepthStencilState> outline_depth_test_no_write_state_;
        ComPtr<ID3D11DepthStencilState> outline_xray_state_;
        ComPtr<ID3D11BlendState> no_color_write_blend_state_;
        ComPtr<ID3D11BlendState> alpha_to_coverage_blend_state_;

        ComPtr<ID3D11SamplerState> light_shadow_sampler_state_;
        ComPtr<ID3D11SamplerState> plane_reflection_sampler_state_;
    };
}
