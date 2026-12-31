#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <numbers>
#include <xlog/xlog.h>
#include <gr_d3d11_engine.h>
#include <common/gr_d3d11/gr_d3d11_reflection_probe.h>
#include <common/gr_d3d11/gr_d3d11_util.h>

namespace gr::d3d11
{
    namespace
    {
        // probe_tex in standard_ps.hlsl
        constexpr UINT probe_srv_slot = 55;
        constexpr UINT num_cube_faces = 6;

        // Must stay byte for byte with ReflectionProbeBuffer (b13) in standard_ps.hlsl
        struct alignas(16) ReflectionProbeBufferData
        {
            std::array<float, 3> pos;
            float texels_per_radian;
            std::array<float, 3> box_min;
            float _pad0;
            std::array<float, 3> box_max;
            float _pad1;
            std::array<std::array<float, 4>, 3> axes;
        };
        static_assert(offsetof(ReflectionProbeBufferData, texels_per_radian) == 12);
        static_assert(offsetof(ReflectionProbeBufferData, box_min) == 16);
        static_assert(offsetof(ReflectionProbeBufferData, box_max) == 32);
        static_assert(offsetof(ReflectionProbeBufferData, axes) == 48);
        static_assert(sizeof(ReflectionProbeBufferData) == 96);
    }

    ReflectionProbeRenderer::ReflectionProbeRenderer(ID3D11Device* device) : device_{device}
    {
        const CD3D11_BUFFER_DESC desc{
            sizeof(ReflectionProbeBufferData),
            D3D11_BIND_CONSTANT_BUFFER,
            D3D11_USAGE_DYNAMIC,
            D3D11_CPU_ACCESS_WRITE,
        };
        const ReflectionProbeBufferData init_data{};
        const D3D11_SUBRESOURCE_DATA subres_data{&init_data, 0, 0};
        DF_GR_D3D11_CHECK_HR(device_->CreateBuffer(&desc, &subres_data, &buffer_));
    }

    bool ReflectionProbeRenderer::create_cube(Cube& cube, UINT size)
    {
        CD3D11_TEXTURE2D_DESC desc{
            DXGI_FORMAT_R8G8B8A8_UNORM,
            size,
            size,
            num_cube_faces,
            0, // mipLevels = full chain
            D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET,
        };
        desc.MiscFlags = D3D11_RESOURCE_MISC_TEXTURECUBE | D3D11_RESOURCE_MISC_GENERATE_MIPS;
        Cube created;
        D3D11_SHADER_RESOURCE_VIEW_DESC srv_desc{};
        srv_desc.Format = desc.Format;
        srv_desc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURECUBE;
        srv_desc.TextureCube.MipLevels = static_cast<UINT>(-1); // full chain
        if (FAILED(device_->CreateTexture2D(&desc, nullptr, &created.texture))
            || FAILED(device_->CreateShaderResourceView(created.texture, &srv_desc, &created.srv))) {
            xlog::warn("Failed to create a {}x{} cube map for a reflection probe", size, size);
            return false;
        }
        cube = std::move(created);
        return true;
    }

    void ReflectionProbeRenderer::unbind(ID3D11DeviceContext* device_context)
    {
        bound_.reset();
        ID3D11ShaderResourceView* const srv = nullptr;
        device_context->PSSetShaderResources(probe_srv_slot, 1, &srv);
    }

    bool ReflectionProbeRenderer::store_face(ID3D11DeviceContext* device_context, int cube, int face,
                                             ID3D11ShaderResourceView* image)
    {
        ComPtr<ID3D11Resource> resource;
        image->GetResource(&resource);
        ComPtr<ID3D11Texture2D> texture;
        if (FAILED(resource->QueryInterface(__uuidof(ID3D11Texture2D), texture.put_void()))) {
            return false;
        }
        D3D11_TEXTURE2D_DESC desc;
        texture->GetDesc(&desc);
        cube_size_ = desc.Width;
        unbind(device_context);
        if (static_cast<std::size_t>(cube) >= cubes_.size()) {
            cubes_.resize(cube + 1);
        }
        Cube& target = cubes_[cube];
        if (!target.srv && !create_cube(target, cube_size_)) {
            return false;
        }
        target.texture->GetDesc(&desc);
        device_context->CopySubresourceRegion(target.texture, D3D11CalcSubresource(0, face, desc.MipLevels), 0, 0, 0,
                                              texture, 0, nullptr);
        return true;
    }

    void ReflectionProbeRenderer::finish_cube(ID3D11DeviceContext* device_context, int cube)
    {
        device_context->GenerateMips(cubes_[cube].srv);
    }

    void ReflectionProbeRenderer::release_cubes(ID3D11DeviceContext* device_context)
    {
        unbind(device_context);
        cubes_.clear();
    }

    bool ReflectionProbeRenderer::bind(ID3D11DeviceContext* device_context, const engine::ReflectionProbe& probe)
    {
        if (static_cast<std::size_t>(probe.cube) >= cubes_.size() || !cubes_[probe.cube].srv) {
            return false;
        }
        if (bound_ == probe) {
            return true;
        }
        bound_ = probe;
        ID3D11ShaderResourceView* const srv = cubes_[probe.cube].srv;
        device_context->PSSetShaderResources(probe_srv_slot, 1, &srv);

        ReflectionProbeBufferData data{};
        data.pos = {probe.pos.x, probe.pos.y, probe.pos.z};
        data.texels_per_radian = static_cast<float>(cube_size_) * 2.0f / std::numbers::pi_v<float>;
        data.box_min = {probe.box_min.x, probe.box_min.y, probe.box_min.z};
        data.box_max = {probe.box_max.x, probe.box_max.y, probe.box_max.z};
        const rf::Matrix3& axes = probe.axes;
        data.axes = {{{axes.rvec.x, axes.rvec.y, axes.rvec.z}, {axes.uvec.x, axes.uvec.y, axes.uvec.z},
                      {axes.fvec.x, axes.fvec.y, axes.fvec.z}}};
        D3D11_MAPPED_SUBRESOURCE mapped_subres;
        DF_GR_D3D11_CHECK_HR(
            device_context->Map(buffer_, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped_subres)
        );
        std::memcpy(mapped_subres.pData, &data, sizeof(data));
        device_context->Unmap(buffer_, 0);
        return true;
    }

    float ReflectionProbeRenderer::mip_for_gloss(float gloss) const
    {
        return std::sqrt(2.0f / (gloss + 2.0f)) * std::log2(static_cast<float>(std::max(cube_size_, 1u)));
    }
}
