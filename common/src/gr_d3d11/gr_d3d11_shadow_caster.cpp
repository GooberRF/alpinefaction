#include <cmath>
#include <gr_d3d11_engine.h>
#include <common/gr_d3d11/gr_d3d11_context.h>
#include <common/gr_d3d11/gr_d3d11_shadow_caster.h>
#include <common/gr_d3d11/gr_d3d11_state.h>

namespace gr::d3d11
{
    // Negative, as the depth is reversed
    static constexpr int shadow_depth_bias = -16;
    static constexpr float shadow_slope_scaled_depth_bias = -2.0f;

    static const rf::gr::Mode shadow_caster_mode{
        rf::gr::TEXTURE_SOURCE_WRAP,
        rf::gr::COLOR_SOURCE_TEXTURE,
        rf::gr::ALPHA_SOURCE_TEXTURE,
        rf::gr::ALPHA_BLEND_NONE,
        rf::gr::ZBUFFER_TYPE_FULL,
        rf::gr::FOG_NOT_ALLOWED,
    };

    ShadowFrustum::ShadowFrustum(const rf::Vector3& pos, const rf::Matrix3& orient, float tan_half, float reach) :
        pos_{pos}, reach_{reach}, forward_{orient.fvec}
    {
        const float inv_len = 1.0f / std::sqrt(1.0f + tan_half * tan_half);
        const rf::Vector3 inward = orient.fvec * (tan_half * inv_len);
        const rf::Vector3 right = orient.rvec * inv_len;
        const rf::Vector3 up = orient.uvec * inv_len;
        side_normals_ = {inward + right, inward - right, inward + up, inward - up};
    }

    bool ShadowFrustum::touches_sphere(const rf::Vector3& center, float radius) const
    {
        const rf::Vector3 offset = center - pos_;
        const float depth = offset.dot_prod(forward_);
        if (depth < -radius || depth > reach_ + radius) {
            return false;
        }
        for (const rf::Vector3& normal : side_normals_) {
            if (offset.dot_prod(normal) < -radius) {
                return false;
            }
        }
        return true;
    }

    bool ShadowFrustum::touches_box(const rf::Vector3& min, const rf::Vector3& max) const
    {
        const rf::Vector3 center = (min + max) * 0.5f - pos_;
        const rf::Vector3 half = (max - min) * 0.5f;
        const auto extent = [&half](const rf::Vector3& dir) {
            return std::abs(dir.x) * half.x + std::abs(dir.y) * half.y + std::abs(dir.z) * half.z;
        };
        const float depth = center.dot_prod(forward_);
        const float depth_extent = extent(forward_);
        if (depth < -depth_extent || depth > reach_ + depth_extent) {
            return false;
        }
        for (const rf::Vector3& normal : side_normals_) {
            if (center.dot_prod(normal) < -extent(normal)) {
                return false;
            }
        }
        return true;
    }

    ShadowCasterPass::ShadowCasterPass(RenderContext& render_context, ShaderManager& shader_manager,
                                       StateManager& state_manager) :
        render_context_{render_context},
        standard_vs_{shader_manager.get_vertex_shader(VertexShaderId::shadow_standard)},
        standard_cutout_vs_{shader_manager.get_vertex_shader(VertexShaderId::shadow_standard_cutout)},
        character_vs_{shader_manager.get_vertex_shader(VertexShaderId::shadow_character)},
        character_cutout_vs_{shader_manager.get_vertex_shader(VertexShaderId::shadow_character_cutout)},
        cutout_ps_{shader_manager.get_pixel_shader(PixelShaderId::shadow_cutout)},
        one_sided_state_{state_manager.lookup_rasterizer_state(
            D3D11_CULL_BACK, shadow_depth_bias, true, shadow_slope_scaled_depth_bias)},
        two_sided_state_{state_manager.lookup_rasterizer_state(
            D3D11_CULL_NONE, shadow_depth_bias, true, shadow_slope_scaled_depth_bias)}
    {}

    void ShadowCasterPass::begin()
    {
        render_context_.set_primitive_topology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        render_context_.set_mode(shadow_caster_mode);
        set_two_sided(false);
        character_ = false;
    }

    void ShadowCasterPass::set_two_sided(bool two_sided)
    {
        render_context_.set_rasterizer_state(two_sided ? two_sided_state_ : one_sided_state_);
    }

    void ShadowCasterPass::draw_opaque(int num_indices, int start_index, int base_vertex)
    {
        render_context_.set_vertex_shader(character_ ? character_vs_ : standard_vs_);
        render_context_.set_pixel_shader(nullptr);
        render_context_.draw_indexed(num_indices, start_index, base_vertex);
    }

    void ShadowCasterPass::draw_cutout(int texture, int num_indices, int start_index, int base_vertex)
    {
        render_context_.set_vertex_shader(character_ ? character_cutout_vs_ : standard_cutout_vs_);
        render_context_.set_pixel_shader(cutout_ps_);
        render_context_.set_textures(texture);
        render_context_.draw_indexed(num_indices, start_index, base_vertex);
    }
}
