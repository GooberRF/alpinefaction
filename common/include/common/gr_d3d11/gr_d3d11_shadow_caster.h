#pragma once

#include <array>
#include <d3d11.h>
#include <gr_d3d11_engine.h>
#include "gr_d3d11_shader.h"

namespace gr::d3d11
{
    class RenderContext;
    class StateManager;

    // What a light's shadow map can see, or one face of a point light's: a square pyramid from its position
    class ShadowFrustum
    {
    public:
        // tan_half: tangent of half the field of view, equal both ways
        ShadowFrustum(const rf::Vector3& pos, const rf::Matrix3& orient, float tan_half, float reach);

        bool touches_sphere(const rf::Vector3& center, float radius) const;
        bool touches_box(const rf::Vector3& min, const rf::Vector3& max) const;

    private:
        rf::Vector3 pos_;
        float reach_;
        rf::Vector3 forward_;
        std::array<rf::Vector3, 4> side_normals_; // inward, unit length
    };

    // Draws depth alone into the shadow map the caller bound, cutout surfaces through their texture's alpha.
    // Leaves the render context's state cache in need of RenderContext::invalidate_cached_state().
    class ShadowCasterPass
    {
    public:
        ShadowCasterPass(RenderContext& render_context, ShaderManager& shader_manager, StateManager& state_manager);

        // Before the first draw into a tile
        void begin();
        // Vertices of the standard layout, or of the character one
        void set_character(bool character)
        {
            character_ = character;
        }
        void set_two_sided(bool two_sided);
        void draw_opaque(int num_indices, int start_index, int base_vertex);
        void draw_cutout(int texture, int num_indices, int start_index, int base_vertex);

    private:
        RenderContext& render_context_;
        const VertexShaderAndLayout& standard_vs_;
        const VertexShaderAndLayout& standard_cutout_vs_;
        const VertexShaderAndLayout& character_vs_;
        const VertexShaderAndLayout& character_cutout_vs_;
        ID3D11PixelShader* cutout_ps_;
        ID3D11RasterizerState* one_sided_state_;
        ID3D11RasterizerState* two_sided_state_;
        bool character_ = false;
    };
}
