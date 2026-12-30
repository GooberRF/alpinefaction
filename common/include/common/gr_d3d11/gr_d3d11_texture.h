#pragma once

#include <unordered_map>
#include <vector>
#include <d3d11.h>
#include <common/ComPtr.h>
#include <gr_d3d11_engine.h>

namespace gr::d3d11
{
    class TextureManager
    {
    public:
        TextureManager(ComPtr<ID3D11Device> device, ComPtr<ID3D11DeviceContext> device_context);

        struct TextureLookupResult
        {
            ID3D11ShaderResourceView* srv = nullptr;
            float u_scale = 1.0f;
            float v_scale = 1.0f;
        };

        // An ATX with a Display_Projection feed resolves to the feed's render target instead, and in the editor an
        // animated bitmap to its current frame.
        // Done here rather than at batch build time so toggling the event takes effect without
        // rebuilding the static geometry cache, which stores raw bm handles and binds them per
        // draw. A handle that is itself the bound render target is left alone — D3D11 would
        // unbind the SRV, and it is the camera looking at its own screen.
        int resolve_bm_handle(int bm_handle) const
        {
            const int substitute = engine::substitute_bitmap(bm_handle);
            return (substitute < 0 || substitute == active_render_target_) ? bm_handle : substitute;
        }

        void set_active_render_target(int bm_handle)
        {
            active_render_target_ = bm_handle;
        }

        ID3D11ShaderResourceView* lookup_texture(int bm_handle)
        {
            if (bm_handle < 0) {
                return nullptr;
            }
            Texture& texture = get_or_load_texture(resolve_bm_handle(bm_handle), false);
            return texture.get_or_create_texture_view(device_, device_context_);
        }

        TextureLookupResult lookup_texture_with_scale(int bm_handle)
        {
            if (bm_handle < 0) {
                return {};
            }
            Texture& texture = get_or_load_texture(resolve_bm_handle(bm_handle), false);
            return {texture.get_or_create_texture_view(device_, device_context_), texture.u_scale, texture.v_scale};
        }

        ID3D11RenderTargetView* lookup_render_target(const int bm_handle) {
            if (bm_handle < 0) {
                return nullptr;
            }
            const Texture& texture = get_or_load_texture(bm_handle, false);
            return texture.render_target_view;
        }

        void finish_render_target(int bm_handle);
        void save_cache();
        void flush_cache(bool force);
        void flush_non_user_cache();
        void add_ref(int bm_handle);
        void remove_ref(int bm_handle);
        void mark_dirty(int bm_handle);
        bool lock(int bm_handle, int section, rf::gr::LockInfo *lock);
        void unlock(rf::gr::LockInfo *lock);
        void get_texel(int bm_handle, float u, float v, rf::gr::Color *clr);
        rf::bm::Format read_back_buffer(ID3D11Texture2D* back_buffer, int x, int y, int w, int h, rf::ubyte* data);
        ComPtr<ID3D11ShaderResourceView> create_solid_color_texture(float r, float g, float b, float a);

        ID3D11ShaderResourceView* get_white_texture()
        {
            return white_texture_view_;
        }

        ID3D11ShaderResourceView* get_gray_texture()
        {
            return gray_texture_view_;
        }

        ID3D11ShaderResourceView* get_black_texture()
        {
            return black_texture_view_;
        }

        // Paging and refcounting address the engine's own handle. The redirect only decides
        // what a draw samples, so resolving here would land the ref on the feed's slot and
        // leave the raw one unprotected.
        void page_in(int bm_handle)
        {
            if (bm_handle < 0) {
                return;
            }
            Texture& texture = get_or_load_texture(bm_handle, false);
            texture.get_or_create_texture_view(device_, device_context_);
        }

        // Bumped whenever a render target leaves the cache, so owners can notice theirs was
        // dropped and re-render instead of waiting out their update interval.
        int render_target_generation() const
        {
            return render_target_generation_;
        }

        void flush_pow2_padded_textures()
        {
            auto it = texture_cache_.begin();
            while (it != texture_cache_.end()) {
                Texture& texture = it->second;
                if (texture.u_scale != 1.0f || texture.v_scale != 1.0f) {
                    it = texture_cache_.erase(it);
                }
                else {
                    ++it;
                }
            }
        }

        void flush_render_targets() {
            std::vector<int> render_targets{};
            for (const auto& [bm_index, texture] : texture_cache_) {
                if (texture.render_target_view) {
                    render_targets.push_back(texture.bm_handle);
                }
            }
            for (const int bm_handle : render_targets) {
                mark_dirty(bm_handle);
            }
        }

    private:
        struct Texture
        {
            Texture() {}
            Texture(int bm_handle, DXGI_FORMAT format, ComPtr<ID3D11Texture2D> cpu_texture) :
                bm_handle{bm_handle}, format{format}, cpu_texture{cpu_texture}
            {}
            Texture(int bm_handle, DXGI_FORMAT format, ComPtr<ID3D11Texture2D> gpu_texture, ComPtr<ID3D11RenderTargetView> render_target_view) :
                bm_handle{bm_handle}, format{format}, gpu_texture{gpu_texture}, render_target_view{render_target_view}
            {}

            ID3D11ShaderResourceView* get_or_create_texture_view(ID3D11Device* device, ID3D11DeviceContext* device_context)
            {
                if (!shader_resource_view) {
                    init_shader_resource_view(device, device_context);
                }
                return shader_resource_view;
            }

            ID3D11Texture2D* get_or_create_staging_texture(ID3D11Device* device, ID3D11DeviceContext* device_context, bool copy_from_gpu)
            {
                if (!cpu_texture) {
                    init_cpu_texture(device, device_context, copy_from_gpu);
                }
                return cpu_texture;
            }

            int bm_handle = -1;
            DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
            ComPtr<ID3D11Texture2D> cpu_texture;
            // What a write-only lock of a dynamic bitmap hands out, uploaded by the unlock
            std::vector<rf::ubyte> dynamic_pixels;
            ComPtr<ID3D11Texture2D> gpu_texture;
            ComPtr<ID3D11Texture2D> gpu_ms_texture;
            ComPtr<ID3D11RenderTargetView> render_target_view;
            ComPtr<ID3D11ShaderResourceView> shader_resource_view;
            float u_scale = 1.0f;
            float v_scale = 1.0f;
            short save_cache_count = 0;
            short ref_count = 0;
            bool warned_missing = false;

            void init_shader_resource_view(ID3D11Device* device, ID3D11DeviceContext* device_context);
            void init_gpu_texture(ID3D11Device* device, ID3D11DeviceContext* device_context);
            void init_cpu_texture(ID3D11Device* device, ID3D11DeviceContext* device_context, bool copy_from_gpu);
        };

        Texture& get_or_load_texture(int bm_handle, bool staging)
        {
            // Note: bm_index will change for each animation frame but bm_handle will stay the same
            int bm_index = rf::bm::get_cache_slot(bm_handle);
            auto it = texture_cache_.find(bm_index);
            if (it != texture_cache_.end()) {
                return it->second;
            }

            auto insert_result = texture_cache_.emplace(bm_index, load_texture(bm_handle, staging));
            return insert_result.first->second;
        }

        Texture create_texture(int bm_handle, rf::bm::Format fmt, int w, int h, rf::ubyte* bits, rf::ubyte* pal, int mip_levels, bool staging, int src_w = 0, int src_h = 0);
        Texture create_texture_auto_mips(int bm_handle, rf::bm::Format fmt, int w, int h, rf::ubyte* bits, rf::ubyte* pal);
        Texture create_render_target(int bm_handle, int w, int h);
        bool lock_dynamic(int bm_handle, int w, int h, rf::gr::LockInfo* lock);
        void update_auto_mips(int bm_handle, Texture& texture);
        Texture load_texture(int bm_handle, bool staging);
        std::pair<DXGI_FORMAT, rf::bm::Format> determine_supported_texture_format(rf::bm::Format fmt);
        std::pair<DXGI_FORMAT, rf::bm::Format> get_supported_texture_format(rf::bm::Format fmt);
        static rf::bm::Format get_bm_format(DXGI_FORMAT dxgi_fmt);

        ComPtr<ID3D11Device> device_;
        ComPtr<ID3D11DeviceContext> device_context_;
        std::unordered_map<int, Texture> texture_cache_;
        ComPtr<ID3D11Texture2D> back_buffer_staging_texture_;
        std::unordered_map<rf::bm::Format, std::pair<DXGI_FORMAT, rf::bm::Format>> supported_texture_format_cache_;
        int active_render_target_ = -1;
        int render_target_generation_ = 0;
        ComPtr<ID3D11ShaderResourceView> white_texture_view_;
        ComPtr<ID3D11ShaderResourceView> gray_texture_view_;
        ComPtr<ID3D11ShaderResourceView> black_texture_view_;

    };
}
