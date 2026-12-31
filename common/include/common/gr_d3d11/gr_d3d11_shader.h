#pragma once

#include <string>
#include <utility>
#include <unordered_map>
#include <d3d11.h>
#include <common/ComPtr.h>
#include "gr_d3d11_vertex.h"

namespace gr::d3d11
{
    class RenderContext;

    struct VertexShaderAndLayout
    {
        ComPtr<ID3D11VertexShader> vertex_shader;
        ComPtr<ID3D11InputLayout> input_layout;
    };

    enum class VertexShaderId
    {
        standard,
        character,
        transformed,
        shadow_standard,
        shadow_character,
        shadow_standard_cutout,
        shadow_character_cutout,
        outline_character,
        outline_standard,
        gamma,
        decoration,
        particle,
        particle_stretched,
        weather,
    };

    enum class PixelShaderId
    {
        standard,
        standard_no_gas,
        ui,
        ui_sdf,
        shadow_debug,
        shadow_cutout,
        outline,
        gamma,
        scenefx,
        depth_resolve,
        depth_resolve_farthest,
        depth_copy,
        terrain,
        terrain_no_gas,
        terrain_mirror,
        decoration,
        decoration_no_gas,
    };

    inline const char* get_vertex_shader_filename(VertexShaderId vertex_shader_id)
    {
        switch (vertex_shader_id) {
            case VertexShaderId::standard:
                return "standard_vs.bin";
            case VertexShaderId::character:
                return "character_vs.bin";
            case VertexShaderId::transformed:
                return "transformed_vs.bin";
            case VertexShaderId::shadow_standard:
                return "shadow_standard_vs.bin";
            case VertexShaderId::shadow_character:
                return "shadow_character_vs.bin";
            case VertexShaderId::shadow_standard_cutout:
                return "shadow_standard_cutout_vs.bin";
            case VertexShaderId::shadow_character_cutout:
                return "shadow_character_cutout_vs.bin";
            case VertexShaderId::outline_character:
                return "outline_character_vs.bin";
            case VertexShaderId::outline_standard:
                return "outline_standard_vs.bin";
            case VertexShaderId::gamma:
                return "gamma_vs.bin";
            case VertexShaderId::decoration:
                return "decoration_vs.bin";
            case VertexShaderId::particle:
                return "particle_vs.bin";
            case VertexShaderId::particle_stretched:
                return "particle_stretched_vs.bin";
            case VertexShaderId::weather:
                return "weather_vs.bin";
            default:
                return nullptr;
        }
    }

    inline VertexLayout get_vertex_shader_layout(VertexShaderId vertex_shader_id)
    {
        switch (vertex_shader_id) {
            case VertexShaderId::standard:
            case VertexShaderId::shadow_standard:
            case VertexShaderId::shadow_standard_cutout:
                return VertexLayout::standard;
            case VertexShaderId::character:
            case VertexShaderId::shadow_character:
            case VertexShaderId::shadow_character_cutout:
                return VertexLayout::character;
            case VertexShaderId::transformed:
                return VertexLayout::transformed;
            case VertexShaderId::outline_character:
                return VertexLayout::character;
            case VertexShaderId::outline_standard:
                return VertexLayout::standard;
            case VertexShaderId::gamma:
                return VertexLayout::standard; // unused — gamma VS uses SV_VertexID, no input layout
            case VertexShaderId::decoration:
                return VertexLayout::standard_instanced;
            case VertexShaderId::particle:
            case VertexShaderId::particle_stretched:
                return VertexLayout::particle_instance;
            case VertexShaderId::weather:
                return VertexLayout::weather_seed;
            default:
                return VertexLayout::standard;
        }
    }

    inline const char* get_pixel_shader_filename(PixelShaderId pixel_shader_id)
    {
        switch (pixel_shader_id) {
            case PixelShaderId::standard:
                return "standard_ps.bin";
            case PixelShaderId::standard_no_gas:
                return "standard_nogas_ps.bin";
            case PixelShaderId::ui:
                return "ui_ps.bin";
            case PixelShaderId::ui_sdf:
                return "ui_sdf_ps.bin";
            case PixelShaderId::shadow_debug:
                return "shadow_debug_ps.bin";
            case PixelShaderId::shadow_cutout:
                return "shadow_cutout_ps.bin";
            case PixelShaderId::outline:
                return "outline_ps.bin";
            case PixelShaderId::gamma:
                return "gamma_ps.bin";
            case PixelShaderId::scenefx:
                return "scenefx_ps.bin";
            case PixelShaderId::depth_resolve:
                return "depth_resolve_ps.bin";
            case PixelShaderId::depth_resolve_farthest:
                return "depth_resolve_farthest_ps.bin";
            case PixelShaderId::depth_copy:
                return "depth_copy_ps.bin";
            case PixelShaderId::terrain:
                return "terrain_ps.bin";
            case PixelShaderId::terrain_no_gas:
                return "terrain_nogas_ps.bin";
            case PixelShaderId::terrain_mirror:
                return "terrain_mirror_ps.bin";
            case PixelShaderId::decoration:
                return "decoration_ps.bin";
            case PixelShaderId::decoration_no_gas:
                return "decoration_nogas_ps.bin";
            default:
                return nullptr;
        }
    }

    class ShaderManager
    {
    public:
        ShaderManager(ComPtr<ID3D11Device> device);

        const VertexShaderAndLayout& get_vertex_shader(const char* filename, VertexLayout vertex_layout)
        {
            auto it = vertex_shaders_.find(filename);
            if (it == vertex_shaders_.end()) {
                it = vertex_shaders_.insert({filename, load_vertex_shader(filename, vertex_layout)}).first;
            }
            return it->second;
        }

        const ComPtr<ID3D11PixelShader>& get_pixel_shader(const char* filename)
        {
            auto it = pixel_shaders_.find(filename);
            if (it == pixel_shaders_.end()) {
                it = pixel_shaders_.insert({filename, load_pixel_shader(filename)}).first;
            }
            return it->second;
        }

        const VertexShaderAndLayout& get_vertex_shader(VertexShaderId vertex_shader_id)
        {
            return get_vertex_shader(
                get_vertex_shader_filename(vertex_shader_id),
                get_vertex_shader_layout(vertex_shader_id)
            );
        }

        ComPtr<ID3D11VertexShader> load_vertex_shader_only(const char* filename);
        VertexShaderAndLayout load_vertex_shader(const char* filename, const D3D11_INPUT_ELEMENT_DESC input_elements[], std::size_t num_input_elements);

        const ComPtr<ID3D11PixelShader>& get_pixel_shader(PixelShaderId pixel_shader_id)
        {
            return get_pixel_shader(get_pixel_shader_filename(pixel_shader_id));
        }

    private:
        VertexShaderAndLayout load_vertex_shader(const char* filename, VertexLayout vertex_layout);
        ComPtr<ID3D11PixelShader> load_pixel_shader(const char* filename);

        ComPtr<ID3D11Device> device_;
        ComPtr<ID3D11VertexShader> transformed_vertex_shader_;
        ComPtr<ID3D11VertexShader> default_vertex_shader_;
        ComPtr<ID3D11VertexShader> character_vertex_shader_;
        ComPtr<ID3D11PixelShader> default_pixel_shader_;
        ComPtr<ID3D11InputLayout> transformed_input_layout_;
        ComPtr<ID3D11InputLayout> default_input_layout_;
        ComPtr<ID3D11InputLayout> character_input_layout_;

        std::unordered_map<std::string, VertexShaderAndLayout> vertex_shaders_;
        std::unordered_map<std::string, ComPtr<ID3D11PixelShader>> pixel_shaders_;
    };
}
