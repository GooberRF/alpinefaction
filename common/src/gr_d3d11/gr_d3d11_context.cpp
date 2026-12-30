#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstring>
#include <limits>
#include <xlog/xlog.h>
#include <gr_d3d11_engine.h>
#include <common/gr_d3d11/gr_d3d11_util.h>
#include <common/gr_d3d11/gr_d3d11_context.h>
#include <common/gr_d3d11/gr_d3d11_texture.h>
#include <common/gr_d3d11/gr_d3d11_state.h>
#include <common/gr_d3d11/gr_d3d11_shader.h>

namespace gr::d3d11
{
    namespace
    {
        constexpr UINT dir_lights_cbuffer_slot = 8;
        constexpr UINT light_grid_cbuffer_slot = 11;
        // ViewProjTransformBuffer in standard_ps.hlsl
        constexpr UINT view_cbuffer_slot = 12;
        // detail_tex and detail_samp in standard_ps.hlsl
        constexpr UINT detail_srv_slot = 34;
        constexpr UINT detail_sampler_slot = 8;
        // normal_tex in standard_ps.hlsl
        constexpr UINT normal_srv_slot = 41;
        // glow_tex in standard_ps.hlsl, past the terrain's normal maps
        constexpr UINT glow_srv_slot = 51;
        // height_tex and specular_tex in standard_ps.hlsl
        constexpr UINT height_srv_slot = 52;
        constexpr UINT specular_srv_slot = 53;
        // plane_reflection_tex and plane_reflection_samp in standard_ps.hlsl
        constexpr UINT plane_reflection_srv_slot = 54;
        constexpr UINT plane_reflection_sampler_slot = 11;
        // light_shadow_sampler in standard_ps.hlsl
        constexpr UINT light_shadow_sampler_slot = 10;
        // ReflectionProbeBuffer in standard_ps.hlsl
        constexpr UINT reflection_probe_cbuffer_slot = 13;

        // Must stay byte for byte with DirLightsBuffer (b8) in standard_ps.hlsl
        struct DirLightsBufferData
        {
            struct DirLight
            {
                std::array<float, 3> travel_dir; // also the cylinder's axis
                float shape;                     // alpine_dir_light::Shape
                std::array<float, 3> color;      // premultiplied by intensity
                float mesh_mode;                 // alpine_dir_light::MeshMode
                std::array<float, 3> center;
                float feather;
                std::array<float, 3> box_right;
                float half_x;
                std::array<float, 3> box_forward;
                float half_y;
                float half_z;
                float radius;
                float half_length;
                float _pad;
            };

            float num_dir_lights;
            std::array<float, 3> _pad;
            std::array<DirLight, DirLightsBuffer::max_lights> lights;
        };
        static_assert(offsetof(DirLightsBufferData::DirLight, travel_dir) == 0);
        static_assert(offsetof(DirLightsBufferData::DirLight, shape) == 12);
        static_assert(offsetof(DirLightsBufferData::DirLight, color) == 16);
        static_assert(offsetof(DirLightsBufferData::DirLight, mesh_mode) == 28);
        static_assert(offsetof(DirLightsBufferData::DirLight, center) == 32);
        static_assert(offsetof(DirLightsBufferData::DirLight, feather) == 44);
        static_assert(offsetof(DirLightsBufferData::DirLight, box_right) == 48);
        static_assert(offsetof(DirLightsBufferData::DirLight, half_x) == 60);
        static_assert(offsetof(DirLightsBufferData::DirLight, box_forward) == 64);
        static_assert(offsetof(DirLightsBufferData::DirLight, half_y) == 76);
        static_assert(offsetof(DirLightsBufferData::DirLight, half_z) == 80);
        static_assert(offsetof(DirLightsBufferData::DirLight, radius) == 84);
        static_assert(offsetof(DirLightsBufferData::DirLight, half_length) == 88);
        static_assert(sizeof(DirLightsBufferData::DirLight) == 96);
        static_assert(offsetof(DirLightsBufferData, num_dir_lights) == 0);
        static_assert(offsetof(DirLightsBufferData, lights) == 16);
        static_assert(sizeof(DirLightsBufferData) == 16 + 96 * DirLightsBuffer::max_lights);
    }

    RenderContext::RenderContext(
        ComPtr<ID3D11Device> device, ComPtr<ID3D11DeviceContext> device_context,
        StateManager& state_manager, ShaderManager& shader_manager,
        TextureManager& texture_manager
    ) :
        device_{std::move(device)}, device_context_{std::move(device_context)},
        state_manager_{state_manager}, shader_manager_{shader_manager}, texture_manager_{texture_manager},
        model_transform_cbuffer_{device_},
        view_proj_transform_cbuffer_{device_},
        lights_buffer_{device_},
        light_grid_{device_},
        render_mode_cbuffer_{device_},
        per_frame_buffer_{device_},
        texture_scale_cbuffer_{device_},
        gas_region_buffer_{device_},
        liquid_volume_mask_{device_},
        caustics_renderer_{device_},
        liquid_fx_renderer_{device_},
        dir_lights_buffer_{device_},
        reflection_probe_renderer_{device_}
    {
        bind_cbuffers();

        // The pixel shader expects it even while no light has a shadow map. Nothing else uses the slot.
        ID3D11SamplerState* light_shadow_sampler = state_manager_.get_light_shadow_sampler_state();
        device_context_->PSSetSamplers(light_shadow_sampler_slot, 1, &light_shadow_sampler);
        ID3D11SamplerState* plane_reflection_sampler = state_manager_.get_plane_reflection_sampler_state();
        device_context_->PSSetSamplers(plane_reflection_sampler_slot, 1, &plane_reflection_sampler);
    }

    void RenderContext::bind_cbuffers()
    {
        ID3D11Buffer* vs_cbuffers[] = {
            model_transform_cbuffer_,
            view_proj_transform_cbuffer_,
            per_frame_buffer_,
            nullptr,
        };
        device_context_->VSSetConstantBuffers(0, std::size(vs_cbuffers), vs_cbuffers);

        ID3D11Buffer* ps_cbuffers[] = {
            render_mode_cbuffer_,
            lights_buffer_,
            texture_scale_cbuffer_,
        };
        device_context_->PSSetConstantBuffers(0, std::size(ps_cbuffers), ps_cbuffers);

        // Gas region buffer at b4 (b3 is used by shadow renderer)
        ID3D11Buffer* gas_cbuffer = gas_region_buffer_;
        device_context_->PSSetConstantBuffers(4, 1, &gas_cbuffer);

        // Caustics buffer at b5
        ID3D11Buffer* caustics_cbuffer = caustics_renderer_;
        device_context_->PSSetConstantBuffers(5, 1, &caustics_cbuffer);

        // Liquid buffer at b6
        ID3D11Buffer* liquid_cbuffer = liquid_fx_renderer_;
        device_context_->PSSetConstantBuffers(6, 1, &liquid_cbuffer);

        // Directional lights buffer (b7 is the terrain buffer)
        ID3D11Buffer* dir_lights_cbuffer = dir_lights_buffer_;
        device_context_->PSSetConstantBuffers(dir_lights_cbuffer_slot, 1, &dir_lights_cbuffer);

        ID3D11Buffer* light_grid_cbuffer = light_grid_;
        device_context_->PSSetConstantBuffers(light_grid_cbuffer_slot, 1, &light_grid_cbuffer);

        ID3D11Buffer* view_cbuffer = view_proj_transform_cbuffer_;
        device_context_->PSSetConstantBuffers(view_cbuffer_slot, 1, &view_cbuffer);

        ID3D11Buffer* reflection_probe_cbuffer = reflection_probe_renderer_;
        device_context_->PSSetConstantBuffers(reflection_probe_cbuffer_slot, 1, &reflection_probe_cbuffer);
    }

    void RenderContext::update_detail_texture(int tex_handle, int detail_material)
    {
        current_detail_tex_handle_ = tex_handle;
        current_detail_material_ = detail_material;
        std::optional<engine::DetailTexture> detail = engine::detail_texture(tex_handle, detail_material);
        ID3D11ShaderResourceView* srv = detail ? detail_texture_view(detail->bm) : nullptr;
        if (!srv) {
            detail.reset();
        }
        texture_scale_cbuffer_.update_detail(detail ? detail->texels_per_repeat : 0.0f,
                                             detail ? detail->strength : 0.0f,
                                             detail ? detail->inv_mean : 0.0f, device_context_);
        if (current_detail_srv_ != srv) {
            current_detail_srv_ = srv;
            device_context_->PSSetShaderResources(detail_srv_slot, 1, &srv);
        }
        if (srv) {
            // Minified wherever it shows, so it needs mips; the sprite sampler pins mip 0 under r_picmip
            ID3D11SamplerState* sampler = state_manager_.lookup_sampler_state(rf::gr::TEXTURE_SOURCE_WRAP, 0, true);
            device_context_->PSSetSamplers(detail_sampler_slot, 1, &sampler);
        }
    }

    // Null when the map can't be drawn at the texture's own coordinates: p2t has to have padded both alike
    ID3D11ShaderResourceView* RenderContext::lookup_aligned_map(int tex_handle, int map_bm)
    {
        const auto [base_srv, base_u_scale, base_v_scale] = texture_manager_.lookup_texture_with_scale(tex_handle);
        const auto [map_srv, u_scale, v_scale] = texture_manager_.lookup_texture_with_scale(map_bm);
        return u_scale == base_u_scale && v_scale == base_v_scale ? map_srv : nullptr;
    }

    void RenderContext::update_normal_map(int tex_handle, int detail_material, bool lightmapped)
    {
        current_normal_tex_handle_ = tex_handle;
        current_normal_material_ = detail_material;
        current_normal_lightmapped_ = lightmapped;
        const std::optional<engine::NormalMap> normal_map = engine::normal_map(tex_handle, detail_material);
        const bool automatic = normal_map && normal_map->bm < 0;
        ID3D11ShaderResourceView* srv = nullptr;
        if (normal_map && !automatic) {
            srv = lookup_aligned_map(tex_handle, normal_map->bm);
        }
        const float source = srv ? 1.0f : automatic ? 2.0f : 0.0f;
        texture_scale_cbuffer_.update_normal_map(source, source > 0.0f ? normal_map->strength : 0.0f,
                                                 source > 0.0f && lightmapped, device_context_);
        if (current_normal_srv_ != srv) {
            current_normal_srv_ = srv;
            device_context_->PSSetShaderResources(normal_srv_slot, 1, &srv);
        }
    }

    void RenderContext::update_glow_map(int tex_handle)
    {
        current_glow_tex_handle_ = tex_handle;
        current_glow_map_ = engine::glow_map(tex_handle);
        ID3D11ShaderResourceView* srv = nullptr;
        if (current_glow_map_) {
            srv = lookup_aligned_map(tex_handle, current_glow_map_->bm);
        }
        if (!srv) {
            current_glow_map_.reset();
        }
        if (current_glow_srv_ != srv) {
            current_glow_srv_ = srv;
            device_context_->PSSetShaderResources(glow_srv_slot, 1, &srv);
        }
    }

    void RenderContext::update_glow_constants(float scale)
    {
        AtxSpec::Color glow{};
        if (current_glow_map_) {
            const engine::GlowMap& map = *current_glow_map_;
            float pulse = 0.0f;
            if (map.pulse_speed > 0.0f) {
                const double phase = std::fmod(rf::frametime_total_milliseconds / 1000.0 * map.pulse_speed, 1.0);
                pulse = static_cast<float>(1.0 - std::abs(phase * 2.0 - 1.0));
            }
            for (std::size_t i = 0; i < glow.size(); ++i) {
                glow[i] = std::lerp(map.color[i], map.pulse_color[i], pulse) * scale;
            }
        }
        texture_scale_cbuffer_.update_glow(glow, device_context_);
    }

    void RenderContext::update_specular_map(int tex_handle)
    {
        current_specular_tex_handle_ = tex_handle;
        const std::optional<engine::SpecularMap> specular_map = engine::specular_map(tex_handle);
        ID3D11ShaderResourceView* srv = nullptr;
        if (specular_map && specular_map->bm >= 0) {
            srv = lookup_aligned_map(tex_handle, specular_map->bm);
        }
        const bool has_highlights = specular_map && (srv || specular_map->bm < 0);
        if (!srv && tex_handle >= 0) {
            // Also what a texture without highlights masks its reflection probe with
            srv = texture_manager_.get_white_texture();
        }
        current_specular_strength_ = has_highlights ? specular_map->strength : 0.0f;
        current_specular_gloss_ = has_highlights ? specular_map->gloss : 0.0f;
        if (current_specular_srv_ != srv) {
            current_specular_srv_ = srv;
            device_context_->PSSetShaderResources(specular_srv_slot, 1, &srv);
        }
    }

    void RenderContext::update_height_map(int tex_handle)
    {
        current_height_tex_handle_ = tex_handle;
        const std::optional<engine::HeightMap> height_map = engine::height_map(tex_handle);
        ID3D11ShaderResourceView* srv = nullptr;
        // The coordinates it shifts would run into p2t's padding
        if (height_map && detail_texture_view(tex_handle)) {
            srv = detail_texture_view(height_map->bm);
        }
        texture_scale_cbuffer_.update_height(srv ? height_map->scale : 0.0f, device_context_);
        if (current_height_srv_ != srv) {
            current_height_srv_ = srv;
            device_context_->PSSetShaderResources(height_srv_slot, 1, &srv);
        }
    }

    void RenderContext::set_plane_reflections(std::span<const PlaneReflection> reflections)
    {
        plane_reflections_.assign(reflections.begin(), reflections.end());
        if (reflections.empty()) {
            // The images are about to be drawn to
            update_plane_reflection(-1, -1);
        }
    }

    void RenderContext::set_mirror_plane(const rf::Plane* plane)
    {
        mirror_plane_ = plane ? std::optional{*plane} : std::nullopt;
        current_mode_.reset();
        render_mode_cbuffer_.set_colorblind_allowed(!plane);
    }

    float RenderContext::update_plane_reflection(int plane, int tex_handle)
    {
        float strength = 0.0f;
        float fade = 0.0f;
        float ripples = 0.0f;
        ReflectingSurface surface = ReflectingSurface::opaque;
        ID3D11ShaderResourceView* srv = nullptr;
        if (plane >= 0) {
            const auto it = std::ranges::find(plane_reflections_, plane, &PlaneReflection::plane);
            if (it != plane_reflections_.end()) {
                strength = it->liquid ? it->fade : engine::reflection_strength(tex_handle) * it->fade;
                srv = strength > 0.0f ? texture_manager_.lookup_texture(it->bm) : nullptr;
                fade = srv ? it->fade : 0.0f;
                if (srv && it->liquid) {
                    surface = ReflectingSurface::liquid;
                    ripples = it->ripples;
                }
                else if (srv && current_mode_ && current_mode_->get_alpha_blend() != rf::gr::ALPHA_BLEND_NONE) {
                    surface = ReflectingSurface::blended;
                }
            }
        }
        texture_scale_cbuffer_.update_reflection(srv ? strength : 0.0f, surface, ripples, device_context_);
        if (current_plane_reflection_srv_ != srv) {
            current_plane_reflection_srv_ = srv;
            device_context_->PSSetShaderResources(plane_reflection_srv_slot, 1, &srv);
        }
        return fade;
    }

    // After set_mode, whose blending decides if and how it shows
    void RenderContext::update_probe_reflection(float amount)
    {
        const rf::gr::AlphaBlend blend = current_mode_ ? current_mode_->get_alpha_blend() : rf::gr::ALPHA_BLEND_NONE;
        const bool blended = blend == rf::gr::ALPHA_BLEND_ALPHA;
        if (current_probe_material_ && amount > 0.0f && (blended || blend == rf::gr::ALPHA_BLEND_NONE)) {
            const engine::ProbeMaterial& material = *current_probe_material_;
            const std::optional<engine::ReflectionProbe> probe =
                engine::reflection_probe(probe_room_uid_, probe_object_pos_);
            if (probe && reflection_probe_renderer_.bind(device_context_, *probe)) {
                texture_scale_cbuffer_.update_probe(material.strength * probe->fade * amount, material.metallic,
                                                    reflection_probe_renderer_.mip_for_gloss(material.gloss),
                                                    blended ? ReflectingSurface::blended : ReflectingSurface::opaque,
                                                    device_context_);
                return;
            }
        }
        texture_scale_cbuffer_.update_probe(0.0f, 0.0f, 0.0f, ReflectingSurface::opaque, device_context_);
    }

    // Follows the texture's own lookup, which locks the bitmap when its GPU texture has to be created
    void RenderContext::load_texture_render_params(int tex_handle)
    {
        const AtxSpec::Render* found = engine::texture_render_params(tex_handle);
        AtxSpec::Render render = found ? *found : AtxSpec::Render{};
        if (found) {
            // Past the edge of a texture p2t padded is padding
            const auto [srv, u_scale, v_scale] = texture_manager_.lookup_texture_with_scale(tex_handle);
            if (u_scale != 1.0f || v_scale != 1.0f) {
                render.wrap_u = AtxSpec::Render::Wrap::Repeat;
                render.wrap_v = AtxSpec::Render::Wrap::Repeat;
                render.scroll_u = 0.0f;
                render.scroll_v = 0.0f;
            }
        }
        if (current_tex_render_ != render) {
            current_tex_render_ = render;
            update_sampler_states();
        }
    }

    void RenderContext::update_texture_render_constants()
    {
        const auto scroll_offset = [](float speed) {
            // A mirrored texture repeats every second tile, and the waves of a liquid's reflection every 32nd
            // (liquid_wave_scroll_scale in standard_ps.hlsl)
            constexpr double scroll_wrap = 64.0;
            return speed == 0.0f
                ? 0.0f
                : static_cast<float>(std::fmod(rf::frametime_total_milliseconds / 1000.0 * speed, scroll_wrap));
        };
        texture_scale_cbuffer_.update_render(scroll_offset(current_tex_render_.scroll_u),
                                             scroll_offset(current_tex_render_.scroll_v),
                                             current_tex_render_.self_illumination, current_tex_render_.alpha_test,
                                             current_tex_render_.wrap_u == AtxSpec::Render::Wrap::Mirror,
                                             current_tex_render_.wrap_v == AtxSpec::Render::Wrap::Mirror,
                                             current_tex_render_.color, device_context_);
    }

    void RenderContext::clear()
    {
        // Note: original code clears clip rect only but it is not trivial in D3D11
        if (render_target_view_) {
            float clear_color[4] = {
                rf::gr::screen.current_color.red / 255.0f,
                rf::gr::screen.current_color.green / 255.0f,
                rf::gr::screen.current_color.blue / 255.0f,
                1.0f,
            };
            device_context_->ClearRenderTargetView(render_target_view_, clear_color);
        }
    }

    void RenderContext::zbuffer_clear()
    {
        // Note: original code clears clip rect only but it is not trivial in D3D11
        if (rf::gr::screen.depthbuffer_type != rf::gr::DEPTHBUFFER_NONE && depth_stencil_view_) {
            float depth = rf::gr::screen.depthbuffer_type == rf::gr::DEPTHBUFFER_Z ? 0.0f : 1.0f;
            device_context_->ClearDepthStencilView(depth_stencil_view_, D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, depth, 0);
        }
    }

    void RenderContext::set_clip()
    {
        D3D11_VIEWPORT vp;
        vp.TopLeftX = static_cast<float>(rf::gr::screen.clip_left + rf::gr::screen.offset_x);
        vp.TopLeftY = static_cast<float>(rf::gr::screen.clip_top + rf::gr::screen.offset_y);
        vp.Width = static_cast<float>(rf::gr::screen.clip_width);
        vp.Height = static_cast<float>(rf::gr::screen.clip_height);
        vp.MinDepth = 0.0f;
        vp.MaxDepth = 1.0f;
        device_context_->RSSetViewports(1, &vp);
        light_grid_.set_viewport(vp);
    }

    struct alignas(16) ModelTransformBufferData
    {
        // model to world
        GpuMatrix4x3 world_mat;
        // Added to the vertex UV in standard_vs. Only x/y are read; z/w pad to a whole 16-byte register.
        std::array<float, 4> uv0_offset;
    };
    static_assert(sizeof(ModelTransformBufferData) % 16 == 0);
    static_assert(offsetof(ModelTransformBufferData, uv0_offset) == 48);

    ModelTransformBuffer::ModelTransformBuffer(ID3D11Device* device) :
        current_model_pos_{NAN, NAN, NAN},
        current_model_orient_{{NAN, NAN, NAN}, {NAN, NAN, NAN}, {NAN, NAN, NAN}}
    {
        CD3D11_BUFFER_DESC desc{
            sizeof(ModelTransformBufferData),
            D3D11_BIND_CONSTANT_BUFFER,
            D3D11_USAGE_DYNAMIC,
            D3D11_CPU_ACCESS_WRITE,
        };
        DF_GR_D3D11_CHECK_HR(device->CreateBuffer(&desc, nullptr, &buffer_));
    }

    void ModelTransformBuffer::update_buffer(ID3D11DeviceContext* device_context)
    {
        ModelTransformBufferData data;
        data.world_mat = build_world_matrix(current_model_pos_, current_model_orient_);
        data.uv0_offset = {current_uv0_offset_u_, current_uv0_offset_v_, 0.0f, 0.0f};

        D3D11_MAPPED_SUBRESOURCE mapped_subres;
        DF_GR_D3D11_CHECK_HR(
            device_context->Map(buffer_, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped_subres)
        );
        std::memcpy(mapped_subres.pData, &data, sizeof(data));
        device_context->Unmap(buffer_, 0);
    }

    struct alignas(16) ViewProjTransformBufferData
    {
        GpuMatrix4x3 view_mat;
        GpuMatrix4x4 proj_mat;
        // Only the pixel shader reads it
        std::array<float, 3> eye_pos;
        float _pad;
        std::array<float, 4> mirror_clip;
        std::array<float, 4> screen_to_mirror;
    };
    static_assert(offsetof(ViewProjTransformBufferData, eye_pos) == 112);
    static_assert(offsetof(ViewProjTransformBufferData, mirror_clip) == 128);
    static_assert(offsetof(ViewProjTransformBufferData, screen_to_mirror) == 144);
    static_assert(sizeof(ViewProjTransformBufferData) % 16 == 0);

    ViewProjTransformBuffer::ViewProjTransformBuffer(ID3D11Device* device)
    {
        CD3D11_BUFFER_DESC desc{
            sizeof(ViewProjTransformBufferData),
            D3D11_BIND_CONSTANT_BUFFER,
            D3D11_USAGE_DYNAMIC,
            D3D11_CPU_ACCESS_WRITE,
        };
        DF_GR_D3D11_CHECK_HR(device->CreateBuffer(&desc, nullptr, &buffer_));
    }

    void ViewProjTransformBuffer::update(const Projection& proj, const rf::Vector3& eye_pos,
        const rf::Matrix3& eye_orient, const rf::Plane* clip_plane, ID3D11DeviceContext* device_context)
    {
        ViewProjTransformBufferData data{};
        data.view_mat = build_view_matrix(eye_pos, eye_orient);
        data.proj_mat = proj.matrix();
        data.eye_pos = {eye_pos.x, eye_pos.y, eye_pos.z};
        const auto [origin_x, origin_y] = viewport_origin();
        const float px_x = 1.0f / static_cast<float>(std::max(rf::gr::screen.clip_width, 1));
        const float px_y = 1.0f / static_cast<float>(std::max(rf::gr::screen.clip_height, 1));
        data.screen_to_mirror = {1.0f + origin_x * px_x, -origin_y * px_y, -px_x, px_y};
        if (clip_plane) {
            // In terms of the screen position and view depth, which pre-transformed vertices have too
            const float right = clip_plane->normal.dot_prod(eye_orient.rvec) / proj.scale_x();
            const float up = clip_plane->normal.dot_prod(eye_orient.uvec) / proj.scale_y();
            const float forward = clip_plane->normal.dot_prod(eye_orient.fvec);
            data.mirror_clip = {
                2.0f * right * px_x,
                -2.0f * up * px_y,
                forward - right * (1.0f + 2.0f * origin_x * px_x) + up * (1.0f + 2.0f * origin_y * px_y),
                clip_plane->distance_to_point(eye_pos),
            };
        }

        D3D11_MAPPED_SUBRESOURCE mapped_subres;
        DF_GR_D3D11_CHECK_HR(
            device_context->Map(buffer_, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped_subres)
        );
        std::memcpy(mapped_subres.pData, &data, sizeof(data));
        device_context->Unmap(buffer_, 0);
    }

    struct alignas(16) PerFrameBufferData
    {
        float time;
    };
    static_assert(sizeof(PerFrameBufferData) % 16 == 0);

    PerFrameBuffer::PerFrameBuffer(ID3D11Device* device)
    {
        CD3D11_BUFFER_DESC desc{
            sizeof(PerFrameBufferData),
            D3D11_BIND_CONSTANT_BUFFER,
            D3D11_USAGE_DYNAMIC,
            D3D11_CPU_ACCESS_WRITE,
        };
        DF_GR_D3D11_CHECK_HR(device->CreateBuffer(&desc, nullptr, &buffer_));
    }

    void PerFrameBuffer::update(ID3D11DeviceContext* device_context)
    {
        PerFrameBufferData data{};
        data.time = rf::frametime_total_milliseconds / 1000.0f;

        D3D11_MAPPED_SUBRESOURCE mapped_subres;
        DF_GR_D3D11_CHECK_HR(
            device_context->Map(buffer_, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped_subres)
        );
        std::memcpy(mapped_subres.pData, &data, sizeof(data));
        device_context->Unmap(buffer_, 0);
    }

    // LightsBuffer (b1) in standard_ps.hlsl
    struct LightsBufferData
    {
        std::array<float, 3> ambient_light;
        float num_point_lights;
        std::array<float, 3> sun_travel_dir;
        float sun_scale;
        std::array<float, 3> sun_color;       // premultiplied by sun intensity
        // Alpine lightmap atlas constants
        float af_lm_enabled;
        float af_lm_page_size;
        float af_lm_tile_step;
        float af_lm_gutter;
        float cell_lights;                    // the lights of the pixel's grid cell: 0 none, 1 dynamic, 2 all, -1 relief only
        std::array<float, 3> mesh_center;
        float mesh_radius;                    // negative without mesh bounds
        // Last, so that an upload can stop at the lights it has
        std::array<GpuPointLight, max_point_lights> point_lights;
    };
    static_assert(offsetof(LightsBufferData, sun_travel_dir) == 16);
    static_assert(offsetof(LightsBufferData, sun_color) == 32);
    static_assert(offsetof(LightsBufferData, af_lm_page_size) == 48);
    static_assert(offsetof(LightsBufferData, mesh_center) == 64);
    static_assert(offsetof(LightsBufferData, point_lights) == 80);
    static_assert(sizeof(LightsBufferData) % 16 == 0);

    LightsBuffer::LightsBuffer(ID3D11Device* device)
    {
        CD3D11_BUFFER_DESC desc{
            sizeof(LightsBufferData),
            D3D11_BIND_CONSTANT_BUFFER,
            D3D11_USAGE_DYNAMIC,
            D3D11_CPU_ACCESS_WRITE,
        };
        DF_GR_D3D11_CHECK_HR(device->CreateBuffer(&desc, nullptr, &buffer_));
    }

    void LightsBuffer::update(ID3D11DeviceContext* device_context, PointLights point_lights, bool force_neutral,
        const float* ambient_override, float sun_scale, const rf::Vector3* mesh_center, float mesh_radius)
    {
        LightsBufferData data;
        std::memset(&data, 0, offsetof(LightsBufferData, point_lights));
        int num_point_lights = 0;
        if (force_neutral) {
            data.ambient_light = {1.0f, 1.0f, 1.0f};
        }
        else if (ambient_override) {
            data.ambient_light = {ambient_override[0], ambient_override[1], ambient_override[2]};
        }
        else {
            rf::gr::light_get_ambient(&data.ambient_light[0], &data.ambient_light[1], &data.ambient_light[2]);
        }

        if (point_lights == PointLights::gathered) {
            for (int i = 0; i < std::min(rf::gr::num_relevant_lights, max_point_lights); ++i) {
                const rf::gr::Light& light = *rf::gr::relevant_lights[i];
                // Skip negative-intensity lights at upload time as a safety net
                if (light.r < 0.0f || light.g < 0.0f || light.b < 0.0f) {
                    continue;
                }
                data.point_lights[num_point_lights++] = make_gpu_point_light(light);
            }
            data.num_point_lights = static_cast<float>(num_point_lights);
        }
        else if (point_lights != PointLights::none) {
            data.cell_lights = point_lights == PointLights::relief_only ? -1.0f
                : point_lights == PointLights::all ? 2.0f
                                                   : 1.0f;
        }
        data.mesh_radius = -1.0f;
        if (mesh_center) {
            data.mesh_center = {mesh_center->x, mesh_center->y, mesh_center->z};
            data.mesh_radius = mesh_radius;
        }

        if (sun_scale > 0.0f && !force_neutral) {
            const SunLightState sun = engine::sun_state();
            data.sun_travel_dir = {sun.travel_dir.x, sun.travel_dir.y, sun.travel_dir.z};
            data.sun_scale = sun_scale;
            data.sun_color = {sun.color[0], sun.color[1], sun.color[2]};
        }

        // A neutral upload still has to describe the atlas, because the draws that follow one carry the same charted
        // vertices.
        const AfLightmapConstants af_lm = engine::af_lightmap_constants();
        data.af_lm_enabled = af_lm.enabled;
        data.af_lm_page_size = af_lm.page_size;
        data.af_lm_tile_step = af_lm.tile_step;
        data.af_lm_gutter = af_lm.gutter;

        D3D11_MAPPED_SUBRESOURCE mapped_subres;
        DF_GR_D3D11_CHECK_HR(
            device_context->Map(buffer_, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped_subres)
        );
        std::memcpy(mapped_subres.pData, &data,
                    offsetof(LightsBufferData, point_lights) + num_point_lights * sizeof(GpuPointLight));
        device_context->Unmap(buffer_, 0);
    }

    void RenderContext::update_lights(PointLights point_lights, const float* ambient_override, float sun_scale)
    {
        if (point_lights == PointLights::dynamic || point_lights == PointLights::all) {
            light_grid_.update(device_context_);
            if (!light_grid_.has_lights()) {
                point_lights = PointLights::none;
            }
            else if (point_lights == PointLights::dynamic && !light_grid_.has_dynamic_lights()) {
                point_lights = PointLights::relief_only;
            }
        }
        lights_buffer_.update(device_context_, point_lights, false, ambient_override, sun_scale,
                              has_mesh_bounds_ ? &mesh_bounds_center_ : nullptr, mesh_bounds_radius_);
    }

    void RenderContext::update_neutral_lights()
    {
        lights_buffer_.update(device_context_, PointLights::none, true, nullptr, 0.0f, nullptr, 0.0f);
    }

    DirLightsBuffer::DirLightsBuffer(ID3D11Device* device)
    {
        DirLightsBufferData init_data{};
        D3D11_SUBRESOURCE_DATA subres_data{&init_data, 0, 0};
        CD3D11_BUFFER_DESC desc{
            sizeof(DirLightsBufferData),
            D3D11_BIND_CONSTANT_BUFFER,
            D3D11_USAGE_DYNAMIC,
            D3D11_CPU_ACCESS_WRITE,
        };
        DF_GR_D3D11_CHECK_HR(device->CreateBuffer(&desc, &subres_data, &buffer_));
    }

    // Chosen: lights that are on, reach meshes with a colour, and whose volume's bounding sphere meets
    // the draw's. Past max_lights, unbounded lights win, then the higher intensity, then list order.
    void DirLightsBuffer::update(ID3D11DeviceContext* device_context, const rf::Vector3* center, float radius)
    {
        const auto& all = engine::dir_lights();

        struct Candidate
        {
            int index;
            bool unbounded;
            float intensity;
        };
        std::array<Candidate, max_lights> chosen{};
        int count = 0;
        auto ranks_before = [](const Candidate& a, const Candidate& b) {
            if (a.unbounded != b.unbounded) {
                return a.unbounded;
            }
            if (a.intensity != b.intensity) {
                return a.intensity > b.intensity;
            }
            return a.index < b.index;
        };

        for (int i = 0; i < static_cast<int>(all.size()); ++i) {
            const AlpineDirLight& light = all[i];
            if (!light.on || !light.affects_meshes || !(light.intensity > 0.0f)
                || (light.color[0] <= 0.0f && light.color[1] <= 0.0f && light.color[2] <= 0.0f)) {
                continue;
            }
            const bool unbounded = light.volume.shape == alpine_dir_light::Shape::none;
            if (!unbounded) {
                if (!center) {
                    continue;
                }
                const float dx = light.volume.center.x - center->x;
                const float dy = light.volume.center.y - center->y;
                const float dz = light.volume.center.z - center->z;
                const float reach = light.bounding_radius + std::max(radius, 0.0f);
                if (dx * dx + dy * dy + dz * dz > reach * reach) {
                    continue;
                }
            }
            const Candidate cand{i, unbounded, light.intensity};
            if (count < max_lights) {
                chosen[count++] = cand;
            }
            else {
                // Replace the lowest ranked when this one ranks above it
                auto worst = std::max_element(chosen.begin(), chosen.end(), ranks_before);
                if (ranks_before(cand, *worst)) {
                    *worst = cand;
                }
            }
        }
        std::sort(chosen.begin(), chosen.begin() + count,
                  [](const Candidate& a, const Candidate& b) { return a.index < b.index; });

        const std::uint32_t generation = engine::dir_light_generation();
        if (count == current_count_ && generation == current_generation_
            && std::equal(chosen.begin(), chosen.begin() + count, current_.begin(),
                          [](const Candidate& a, int b) { return a.index == b; })) {
            return;
        }
        current_count_ = count;
        current_generation_ = generation;
        for (int i = 0; i < count; ++i) {
            current_[i] = chosen[i].index;
        }

        DirLightsBufferData data{};
        data.num_dir_lights = static_cast<float>(count);
        for (int i = 0; i < count; ++i) {
            const AlpineDirLight& src = all[chosen[i].index];
            const alpine_dir_light::Volume& v = src.volume;
            DirLightsBufferData::DirLight& dst = data.lights[i];
            dst.travel_dir = {v.axis.x, v.axis.y, v.axis.z};
            dst.shape = static_cast<float>(v.shape);
            dst.color = {src.color[0] * src.intensity, src.color[1] * src.intensity, src.color[2] * src.intensity};
            dst.mesh_mode = static_cast<float>(src.mesh_mode);
            dst.center = {v.center.x, v.center.y, v.center.z};
            dst.feather = v.feather;
            dst.box_right = {v.box_right.x, v.box_right.y, v.box_right.z};
            dst.half_x = v.half_x;
            dst.box_forward = {v.box_forward.x, v.box_forward.y, v.box_forward.z};
            dst.half_y = v.half_y;
            dst.half_z = v.half_z;
            dst.radius = v.radius;
            dst.half_length = v.half_length;
        }

        D3D11_MAPPED_SUBRESOURCE mapped_subres;
        DF_GR_D3D11_CHECK_HR(
            device_context->Map(buffer_, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped_subres)
        );
        std::memcpy(mapped_subres.pData, &data, sizeof(data));
        device_context->Unmap(buffer_, 0);
    }

    struct alignas(16) RenderModeBufferData
    {
        std::array<float, 4> current_color;
        float alpha_test;
        float fog_far;
        float colorblind_mode;
        float disable_textures;
        std::array<float, 3> fog_color;
        float use_dynamic_lighting;
        float self_illumination;
        float light_scale;
        float dynamic_light_ndotl;
        float pixel_light_overbright;
        float emissive_override;
        float gas_fog_allowed;
        float sky_room;
        float draw_room_uid;
        float liquid_surface;
        float fog_near;
        float shoreline_depth;
        float shoreline_foam;
        std::array<float, 3> liquid_waveform_amplitude;
        float shoreline_reach;
        std::array<float, 3> liquid_waveform_phase;
        float shoreline_foam_white;
        std::array<float, 4> shoreline_other_levels;
        std::array<float, 2> viewport_size;
        std::array<float, 2> padding;
        std::array<float, 3> liquid_waveform_turns;
        float liquid_swell_height;
        std::array<float, 3> liquid_swell_phase;
        float padding2;
    };
    static_assert(sizeof(RenderModeBufferData) == 192);
    static_assert(offsetof(RenderModeBufferData, fog_near) == 84);
    static_assert(offsetof(RenderModeBufferData, shoreline_foam) == 92);
    static_assert(offsetof(RenderModeBufferData, shoreline_other_levels) == 128);
    static_assert(offsetof(RenderModeBufferData, liquid_waveform_turns) == 160);
    static_assert(sizeof(RenderModeBufferData) % 16 == 0);

    RenderModeBuffer::RenderModeBuffer(ID3D11Device* device)
    {
        CD3D11_BUFFER_DESC desc{
            sizeof(RenderModeBufferData),
            D3D11_BIND_CONSTANT_BUFFER,
            D3D11_USAGE_DYNAMIC,
            D3D11_CPU_ACCESS_WRITE,
        };
        DF_GR_D3D11_CHECK_HR(device->CreateBuffer(&desc, nullptr, &buffer_));
    }

    struct alignas(16) TextureScaleBufferData
    {
        std::array<float, 2> tex0_uv_scale;
        float ghost_fill_y;
        float ghost_alpha_ratio;
        float detail_texels;
        float detail_strength;
        float detail_inv_mean;
        float tex0_self_illumination;
        std::array<float, 2> tex0_uv_offset;
        float tex0_alpha_test;
        float normal_source;
        float normal_strength;
        float tex1_lightmap;
        std::array<float, 2> tex0_mirror;
        std::array<float, 3> tex0_tint;
        float reflect_strength;
        std::array<float, 3> glow_color;
        float reflect_surface;
        float specular_strength;
        float specular_gloss;
        float height_scale;
        float probe_strength;
        float probe_metallic;
        float probe_mip;
        float probe_surface;
        float reflect_ripples;
    };
    static_assert(sizeof(TextureScaleBufferData) == 128);
    static_assert(offsetof(TextureScaleBufferData, ghost_fill_y) == 8);
    static_assert(offsetof(TextureScaleBufferData, ghost_alpha_ratio) == 12);
    static_assert(offsetof(TextureScaleBufferData, detail_texels) == 16);
    static_assert(offsetof(TextureScaleBufferData, detail_strength) == 20);
    static_assert(offsetof(TextureScaleBufferData, detail_inv_mean) == 24);
    static_assert(offsetof(TextureScaleBufferData, tex0_self_illumination) == 28);
    static_assert(offsetof(TextureScaleBufferData, tex0_uv_offset) == 32);
    static_assert(offsetof(TextureScaleBufferData, tex0_alpha_test) == 40);
    static_assert(offsetof(TextureScaleBufferData, normal_source) == 44);
    static_assert(offsetof(TextureScaleBufferData, normal_strength) == 48);
    static_assert(offsetof(TextureScaleBufferData, tex1_lightmap) == 52);
    static_assert(offsetof(TextureScaleBufferData, tex0_mirror) == 56);
    static_assert(offsetof(TextureScaleBufferData, tex0_tint) == 64);
    static_assert(offsetof(TextureScaleBufferData, reflect_strength) == 76);
    static_assert(offsetof(TextureScaleBufferData, glow_color) == 80);
    static_assert(offsetof(TextureScaleBufferData, reflect_surface) == 92);
    static_assert(offsetof(TextureScaleBufferData, specular_strength) == 96);
    static_assert(offsetof(TextureScaleBufferData, specular_gloss) == 100);
    static_assert(offsetof(TextureScaleBufferData, height_scale) == 104);
    static_assert(offsetof(TextureScaleBufferData, probe_strength) == 108);
    static_assert(offsetof(TextureScaleBufferData, probe_metallic) == 112);
    static_assert(offsetof(TextureScaleBufferData, probe_mip) == 116);
    static_assert(offsetof(TextureScaleBufferData, probe_surface) == 120);
    static_assert(offsetof(TextureScaleBufferData, reflect_ripples) == 124);
    static_assert(sizeof(TextureScaleBufferData) % 16 == 0);

    TextureScaleBuffer::TextureScaleBuffer(ID3D11Device* device)
    {
        TextureScaleBufferData init_data{};
        init_data.tex0_uv_scale = {1.0f, 1.0f};
        init_data.ghost_fill_y = 0.0f;
        init_data.ghost_alpha_ratio = 0.0f;
        init_data.tex0_tint = {1.0f, 1.0f, 1.0f};
        D3D11_SUBRESOURCE_DATA subres_data{&init_data, 0, 0};
        CD3D11_BUFFER_DESC desc{
            sizeof(TextureScaleBufferData),
            D3D11_BIND_CONSTANT_BUFFER,
            D3D11_USAGE_DYNAMIC,
            D3D11_CPU_ACCESS_WRITE,
        };
        DF_GR_D3D11_CHECK_HR(device->CreateBuffer(&desc, &subres_data, &buffer_));
    }

    void TextureScaleBuffer::update_buffer(ID3D11DeviceContext* device_context)
    {
        TextureScaleBufferData data{};
        data.tex0_uv_scale = {current_u_scale_, current_v_scale_};
        data.ghost_fill_y = current_ghost_fill_y_;
        data.ghost_alpha_ratio = current_ghost_alpha_ratio_;
        data.detail_texels = current_detail_texels_;
        data.detail_strength = current_detail_strength_;
        data.detail_inv_mean = current_detail_inv_mean_;
        data.tex0_self_illumination = current_self_illumination_;
        data.tex0_uv_offset = {current_u_offset_, current_v_offset_};
        data.tex0_alpha_test = current_alpha_test_;
        data.normal_source = current_normal_source_;
        data.normal_strength = current_normal_strength_;
        data.tex1_lightmap = current_lightmapped_ ? 1.0f : 0.0f;
        data.tex0_mirror = {current_mirror_u_ ? 1.0f : 0.0f, current_mirror_v_ ? 1.0f : 0.0f};
        data.tex0_tint = current_tint_;
        data.glow_color = current_glow_;
        data.specular_strength = current_specular_strength_;
        data.specular_gloss = current_specular_gloss_;
        data.height_scale = current_height_scale_;
        data.reflect_strength = current_reflect_strength_;
        data.reflect_surface = static_cast<float>(current_reflect_surface_);
        data.probe_strength = current_probe_strength_;
        data.probe_metallic = current_probe_metallic_;
        data.probe_mip = current_probe_mip_;
        data.probe_surface = static_cast<float>(current_probe_surface_);
        data.reflect_ripples = current_reflect_ripples_;

        D3D11_MAPPED_SUBRESOURCE mapped_subres;
        DF_GR_D3D11_CHECK_HR(
            device_context->Map(buffer_, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped_subres)
        );
        std::memcpy(mapped_subres.pData, &data, sizeof(data));
        device_context->Unmap(buffer_, 0);
    }

    struct alignas(16) GasRegionGPUData
    {
        std::array<float, 3> center;  float density;        // 1 float4
        std::array<float, 3> color;   float shape;          // 1 float4 (0=sphere, 1=box)
        std::array<float, 3> extents; float _pad0;          // 1 float4
        std::array<float, 3> orient_r0; float _pad1;        // 1 float4 (transpose row 0)
        std::array<float, 3> orient_r1; float _pad2;        // 1 float4 (transpose row 1)
        std::array<float, 3> orient_r2; float _pad3;        // 1 float4 (transpose row 2)
    };
    static_assert(sizeof(GasRegionGPUData) == 96);
    static_assert(sizeof(GasRegionGPUData) % 16 == 0);

    struct alignas(16) GasRegionBufferData
    {
        std::array<float, 3> eye_pos; int num_gas_regions;          // 1 float4
        // Camera params for reconstructing world pos from screen pos + view depth
        std::array<float, 3> cam_right;   float proj_scale_x;      // 1 float4
        std::array<float, 3> cam_up;      float proj_scale_y;      // 1 float4
        std::array<float, 3> cam_forward; float viewport_w;        // 1 float4
        float viewport_h; float viewport_x; float viewport_y; float _header_pad;  // 1 float4
        GasRegionGPUData regions[GasRegionBuffer::max_gas_regions];
    };
    static_assert(offsetof(GasRegionBufferData, regions) == 80);
    static_assert(sizeof(GasRegionBufferData) == 80 + sizeof(GasRegionGPUData) * GasRegionBuffer::max_gas_regions);
    static_assert(sizeof(GasRegionBufferData) % 16 == 0);

    GasRegionBuffer::GasRegionBuffer(ID3D11Device* device)
    {
        CD3D11_BUFFER_DESC desc{
            sizeof(GasRegionBufferData),
            D3D11_BIND_CONSTANT_BUFFER,
            D3D11_USAGE_DYNAMIC,
            D3D11_CPU_ACCESS_WRITE,
        };
        DF_GR_D3D11_CHECK_HR(device->CreateBuffer(&desc, nullptr, &buffer_));
    }

    void GasRegionBuffer::update(ID3D11DeviceContext* device_context, const Projection& projection)
    {
        const auto& gas_regions = engine::gas_regions();

        // Count enabled regions to allow early-out and shader variant selection
        int enabled_count = 0;
        for (const auto& r : gas_regions) {
            if (r.enabled) ++enabled_count;
        }
        current_gas_count_ = enabled_count;

        if (enabled_count == 0) {
            // Write num_gas_regions=0 so stale gas data never renders if the shader
            // variant selection and buffer update are momentarily out of sync.
            // WRITE_DISCARD invalidates the entire buffer, but the shader checks
            // num_gas_regions before accessing any region data.
            D3D11_MAPPED_SUBRESOURCE mapped_subres;
            DF_GR_D3D11_CHECK_HR(
                device_context->Map(buffer_, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped_subres)
            );
            std::memset(mapped_subres.pData, 0, sizeof(int) * 4); // zero first float4 (includes num_gas_regions)
            device_context->Unmap(buffer_, 0);
            return;
        }

        GasRegionBufferData data{};
        data.eye_pos = {rf::gr::eye_pos.x, rf::gr::eye_pos.y, rf::gr::eye_pos.z};

        // Camera orientation for world pos reconstruction from pre-transformed vertices
        const auto& m = rf::gr::eye_matrix;
        data.cam_right = {m.rvec.x, m.rvec.y, m.rvec.z};
        data.cam_up = {m.uvec.x, m.uvec.y, m.uvec.z};
        data.cam_forward = {m.fvec.x, m.fvec.y, m.fvec.z};
        data.proj_scale_x = projection.scale_x();
        data.proj_scale_y = projection.scale_y();
        const auto origin = viewport_origin();
        data.viewport_x = origin[0];
        data.viewport_y = origin[1];
        data.viewport_w = static_cast<float>(rf::gr::screen.clip_width);
        data.viewport_h = static_cast<float>(rf::gr::screen.clip_height);

        int gpu_index = 0;
        for (size_t i = 0; i < gas_regions.size() && gpu_index < max_gas_regions; i++) {
            const auto& src = gas_regions[i];
            if (!src.enabled) {
                continue;
            }
            auto& dst = data.regions[gpu_index];

            dst.center = {src.pos.x, src.pos.y, src.pos.z};
            dst.density = src.density;
            dst.color = {src.color.red / 255.0f, src.color.green / 255.0f, src.color.blue / 255.0f};
            dst.shape = (src.shape == 2) ? 1.0f : 0.0f; // 0=sphere, 1=box

            if (src.shape == 1) { // sphere
                dst.extents = {src.radius, src.radius, src.radius};
            } else { // box: RFL stores height, width, depth
                dst.extents = {src.width / 2.0f, src.height / 2.0f, src.depth / 2.0f};
            }

            // Store orient transpose (inverse for orthonormal) for world-to-local transform
            // Matrix3 columns: rvec (local X), uvec (local Y), fvec (local Z) in world space
            // Transpose rows = original columns
            const auto& o = src.orient;
            dst.orient_r0 = {o.rvec.x, o.rvec.y, o.rvec.z};
            dst.orient_r1 = {o.uvec.x, o.uvec.y, o.uvec.z};
            dst.orient_r2 = {o.fvec.x, o.fvec.y, o.fvec.z};

            gpu_index++;
        }
        data.num_gas_regions = gpu_index;

        // Sort regions front-to-back by signed distance from camera to nearest
        // surface so the pixel shader's sequential compositing layers correctly.
        // Signed distance: positive = camera outside (distance to surface),
        // negative = camera inside (penetration depth). This gives a natural
        // tiebreak when inside multiple overlapping regions: deeper inside sorts first.
        auto signed_surface_dist = [&](const GasRegionGPUData& r) -> float {
            if (r.shape < 0.5f) {
                // Sphere: dist_to_center - radius (negative when inside)
                float dist_sq = 0.0f;
                for (int k = 0; k < 3; k++) {
                    float v = r.center[k] - data.eye_pos[k];
                    dist_sq += v * v;
                }
                return std::sqrt(dist_sq) - r.extents[0];
            } else {
                // OBB: project camera into local space. If outside, return distance
                // to nearest surface. If inside, return negative penetration depth.
                float delta[3];
                for (int k = 0; k < 3; k++)
                    delta[k] = data.eye_pos[k] - r.center[k];
                const float* rows[3] = {r.orient_r0.data(), r.orient_r1.data(), r.orient_r2.data()};
                float outside_dist_sq = 0.0f;
                float min_penetration = std::numeric_limits<float>::max();
                bool is_inside = true;
                for (int axis = 0; axis < 3; axis++) {
                    float proj = delta[0] * rows[axis][0] + delta[1] * rows[axis][1] + delta[2] * rows[axis][2];
                    float excess = std::abs(proj) - r.extents[axis];
                    if (excess > 0.0f) {
                        is_inside = false;
                        outside_dist_sq += excess * excess;
                    } else {
                        min_penetration = std::min(min_penetration, -excess);
                    }
                }
                return is_inside ? -min_penetration : std::sqrt(outside_dist_sq);
            }
        };
        std::sort(data.regions, data.regions + gpu_index,
            [&](const GasRegionGPUData& a, const GasRegionGPUData& b) {
                return signed_surface_dist(a) < signed_surface_dist(b);
            });

        D3D11_MAPPED_SUBRESOURCE mapped_subres;
        DF_GR_D3D11_CHECK_HR(
            device_context->Map(buffer_, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped_subres)
        );
        std::memcpy(mapped_subres.pData, &data, sizeof(data));
        device_context->Unmap(buffer_, 0);
    }

    void RenderModeBuffer::update_buffer(ID3D11DeviceContext* device_context)
    {
        RenderModeBufferData data{};
        data.current_color = {
            current_color_.red / 255.0f,
            current_color_.green / 255.0f,
            current_color_.blue / 255.0f,
            current_color_.alpha / 255.0f,
        };
        data.alpha_test = current_alpha_test_ ? current_alpha_test_threshold_ : 0.0f;
        if (!current_fog_allowed_ || !rf::gr::screen.fog_mode) {
            data.fog_far = std::numeric_limits<float>::infinity();
            data.fog_near = 0.0f;
            data.fog_color = {0.0f, 0.0f, 0.0f};
        }
        else {
            data.fog_far = rf::gr::screen.fog_far;
            data.fog_near = engine::fog_near_clip();
            data.fog_color = {
                static_cast<float>(rf::gr::screen.fog_color.red) / 255.0f,
                static_cast<float>(rf::gr::screen.fog_color.green) / 255.0f,
                static_cast<float>(rf::gr::screen.fog_color.blue) / 255.0f,
            };
        }
        data.colorblind_mode = static_cast<float>(current_colorblind_mode_);
        data.disable_textures = current_lightmap_only_ ? 1.0f : 0.0f;
        data.use_dynamic_lighting = current_dynamic_lighting_ ? 1.0f : 0.0f;
        data.self_illumination = current_self_illumination_;
        // Mesh lighting scale: matches stock vmesh_update_lighting_data behavior.
        // Stock game applies this scale only to static meshes (clutter/items via
        // vmesh_update_lighting_data), NOT to character meshes (skeletal/v3c).
        // When apply_light_scale is false (character meshes), use 1.0 to skip scaling.
        if (current_apply_light_scale_) {
            if (current_fixed_light_scale_ > 0.0f) {
                data.light_scale = current_fixed_light_scale_;
            } else {
                data.light_scale = engine::static_mesh_light_scale();
            }
        } else {
            data.light_scale = 1.0f;
        }
        data.dynamic_light_ndotl = engine::dynamic_light_ndotl();
        data.pixel_light_overbright = g_level_pixel_light_overbright;
        data.emissive_override = current_emissive_override_ ? 1.0f : 0.0f;
        data.gas_fog_allowed = current_fog_allowed_ ? 1.0f : 0.0f;
        data.sky_room = current_sky_room_ ? 1.0f : 0.0f;
        data.draw_room_uid = static_cast<float>(current_draw_room_uid_);
        data.liquid_surface = current_liquid_surface_ ? 1.0f : 0.0f;
        data.shoreline_depth = current_shoreline_.depth;
        data.shoreline_foam = current_shoreline_.foam;
        data.shoreline_reach = current_shoreline_.reach;
        data.shoreline_foam_white = current_shoreline_.white;
        data.shoreline_other_levels = current_shoreline_.other_levels;
        data.viewport_size = {
            static_cast<float>(rf::gr::screen.clip_width),
            static_cast<float>(rf::gr::screen.clip_height),
        };
        data.liquid_waveform_amplitude = current_liquid_waveform_.amplitude;
        data.liquid_waveform_phase = current_liquid_waveform_.phase;
        data.liquid_waveform_turns = current_liquid_waveform_.turns;
        data.liquid_swell_height = current_liquid_waveform_.swell_height;
        data.liquid_swell_phase = current_liquid_waveform_.swell_phase;

        D3D11_MAPPED_SUBRESOURCE mapped_subres;
        DF_GR_D3D11_CHECK_HR(
            device_context->Map(buffer_, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped_subres)
        );
        std::memcpy(mapped_subres.pData, &data, sizeof(data));
        device_context->Unmap(buffer_, 0);
    }
}
