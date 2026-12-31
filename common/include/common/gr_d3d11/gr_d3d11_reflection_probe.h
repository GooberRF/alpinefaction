#pragma once

#include <optional>
#include <vector>
#include <d3d11.h>
#include <common/ComPtr.h>
#include <gr_d3d11_engine.h>

namespace gr::d3d11
{
    // The cube maps of reflection probes, and what the pixel shader needs to look one up
    class ReflectionProbeRenderer
    {
    public:
        ReflectionProbeRenderer(ID3D11Device* device);

        // Copies the square view `image`, always of one size, into a face of a cube, which is created when it isn't
        // there yet. False if it can't be.
        bool store_face(ID3D11DeviceContext* device_context, int cube, int face, ID3D11ShaderResourceView* image);
        // Call once all six faces are stored
        void finish_cube(ID3D11DeviceContext* device_context, int cube);
        void release_cubes(ID3D11DeviceContext* device_context);
        // Call when others may have changed the shader's slot
        void invalidate()
        {
            bound_.reset();
        }

        // False without the cube
        bool bind(ID3D11DeviceContext* device_context, const engine::ReflectionProbe& probe);

        // The mip as blurred as a reflection is on a surface with this Blinn-Phong exponent
        float mip_for_gloss(float gloss) const;

        operator ID3D11Buffer*() const
        {
            return buffer_;
        }

    private:
        struct Cube
        {
            ComPtr<ID3D11Texture2D> texture;
            ComPtr<ID3D11ShaderResourceView> srv;
        };

        bool create_cube(Cube& cube, UINT size);
        void unbind(ID3D11DeviceContext* device_context);

        ComPtr<ID3D11Device> device_;
        ComPtr<ID3D11Buffer> buffer_;
        std::vector<Cube> cubes_;
        UINT cube_size_ = 0;
        std::optional<engine::ReflectionProbe> bound_; // what buffer_ and the shader's slot hold
    };
}
