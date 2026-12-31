#include <algorithm>
#include <cassert>
#include <dxgi1_4.h>
#include <dxgi1_5.h>
#include <dxgi1_6.h>
#include <xlog/xlog.h>
#include "../../rf/gr/gr.h"
#include "../../rf/v3d.h"
#include "../../rf/gameseq.h"
#include "../../rf/geometry.h"
#include "../../rf/level.h"
#include "../../rf/particle_emitter.h"
#include "../../rf/os/frametime.h"
#include "../../rf/os/os.h"
#include "../../rf/os/timer.h"
#include "../../bmpman/bmpman.h"
#include "../../main/main.h"
#include "../../misc/misc.h"
#include "../../misc/alpine_settings.h"
#include "../../object/object.h"
#include "../../os/os.h"
#include "../gr.h"
#include "gr_d3d11.h"
#include <common/gr_d3d11/gr_d3d11_af_lightmap.h>
#include <common/gr_d3d11/gr_d3d11_context.h>
#include <common/gr_d3d11/gr_d3d11_shader.h>
#include <common/gr_d3d11/gr_d3d11_texture.h>
#include <common/gr_d3d11/gr_d3d11_state.h>
#include <common/gr_d3d11/gr_d3d11_dynamic_geometry.h>
#include <common/gr_d3d11/gr_d3d11_solid.h>
#include <common/gr_d3d11/gr_d3d11_mesh.h>
#include <common/gr_d3d11/gr_d3d11_decoration.h>
#include <common/gr_d3d11/gr_d3d11_vfx.h>
#include "gr_d3d11_entity_shadow.h"
#include "gr_d3d11_outline.h"
#include <common/gr_d3d11/gr_d3d11_gamma.h>
#include "gr_d3d11_scenefx.h"
#include <common/gr_d3d11/gr_d3d11_particle.h>

extern void monitor_refresh_all();

namespace gr::d3d11
{
    constexpr DXGI_FORMAT swap_chain_format = DXGI_FORMAT_B8G8R8A8_UNORM;

    // Post-pass viewport in render-target pixels, inset half a texel so clamped samples stay on
    // texel centres inside the 3D clip.
    static std::array<float, 4> current_viewport_rect()
    {
        const auto origin = viewport_origin();
        const float left = origin[0];
        const float top = origin[1];
        return {
            left + 0.5f,
            top + 0.5f,
            left + rf::gr::screen.clip_width - 0.5f,
            top + rf::gr::screen.clip_height - 0.5f,
        };
    }

    Renderer::Renderer(HWND hwnd) : hwnd_{hwnd}, d3d11_lib_{L"d3d11.dll"}
    {
        if (!d3d11_lib_) {
            rf::fatal_error("Failed to load d3d11.dll");
        }
        init_device();
        // Snapshot settings that must stay consistent across the swap chain / back buffer
        // setup and the flip() path. Changes require a restart to take effect, so the
        // user doesn't end up with a half-applied state mid-session.
        low_frame_latency_ = g_alpine_system_config.low_frame_latency;
        skip_gamma_pass_ = g_alpine_system_config.skip_gamma_pass;
        allow_tearing_ = g_alpine_system_config.allow_tearing;
        init_swap_chain(hwnd);
        // TODO.  `sample_count` is always 1 here, until we load settings earlier.
        frame_buffer_sample_count_ = usable_sample_count();
        init_back_buffer(frame_buffer_sample_count_);
        init_depth_stencil_buffer(frame_buffer_sample_count_);

        state_manager_ = std::make_unique<StateManager>(device_);
        shader_manager_ = std::make_unique<ShaderManager>(device_);
        texture_manager_ = std::make_unique<TextureManager>(device_, context_);
        render_context_ = std::make_unique<RenderContext>(device_, context_, *state_manager_, *shader_manager_, *texture_manager_);
        dyn_geo_renderer_ = std::make_unique<DynamicGeometryRenderer>(device_, *shader_manager_, *render_context_);
        af_lightmap_renderer_ = std::make_unique<AfLightmapRenderer>(device_, context_);
        particle_renderer_ = std::make_unique<ParticleRenderer>(device_, *shader_manager_, *render_context_);
        solid_renderer_ = std::make_unique<SolidRenderer>(device_, *shader_manager_, *state_manager_, *dyn_geo_renderer_, *render_context_, *af_lightmap_renderer_);
        mesh_renderer_ = std::make_unique<MeshRenderer>(device_, *shader_manager_, *state_manager_, *render_context_);
        decoration_renderer_ =
            std::make_unique<DecorationRenderer>(device_, *shader_manager_, *render_context_, *mesh_renderer_);
        vfx_renderer_ = std::make_unique<VfxMeshRenderer>(device_, *shader_manager_, *render_context_);
        entity_shadow_renderer_ = std::make_unique<EntityShadowRenderer>(device_, *shader_manager_, *mesh_renderer_);
        light_shadow_renderer_ = std::make_unique<LightShadowRenderer>(device_, *shader_manager_, *state_manager_,
            *render_context_, *solid_renderer_, *mesh_renderer_);
        outline_renderer_ = std::make_unique<OutlineRenderer>(device_, *shader_manager_, *state_manager_, *render_context_);
        gamma_pass_ = std::make_unique<GammaPass>(device_, *shader_manager_);
        scene_post_pass_ = std::make_unique<ScenePostPass>(device_, *shader_manager_);

        // Flush pending outlines before each dyn_geo draw. This ensures outlines
        // render behind transparent effects (smoke, particles, explosions) that are
        // batched in the dyn_geo renderer during scene rendering. Without this,
        // the dyn_geo batcher can flush particles to the framebuffer mid-scene
        // (on state changes or at explicit flush points like render_alpha_detail_room),
        // and outlines would later render on top of those already-drawn particles.
        dyn_geo_renderer_->set_pre_flush_callback([this]() {
            outline_renderer_->flush(*mesh_renderer_);
        });

        // Anything queued elsewhere has to reach the framebuffer before the quads a batch is
        // about to start collecting, the same pair render_particle_emitter drains by hand.
        particle_renderer_->set_pre_batch_callback([this]() {
            dyn_geo_renderer_->flush();
            outline_renderer_->flush(*mesh_renderer_);
        });

        render_context_->set_render_target(default_render_target_view_, depth_stencil_view_);
        render_context_->set_cull_mode(D3D11_CULL_BACK);

        rf::gr::screen.depthbuffer_type = rf::gr::DEPTHBUFFER_Z;

        // Disable software vertex clipping
        auto& gr_needs_software_clipping = addr_as_ref<bool>(0x005A445A);
        gr_needs_software_clipping = false;
    }

    Renderer::~Renderer()
    {
        if (context_) {
            context_->ClearState();
        }
        if (rf::gr::screen.window_mode == rf::gr::FULLSCREEN) {
            swap_chain_->SetFullscreenState(FALSE, nullptr);
        }
        if (frame_latency_wait_handle_) {
            CloseHandle(frame_latency_wait_handle_);
            frame_latency_wait_handle_ = nullptr;
        }
    }

    void Renderer::window_active()
    {
        if (rf::gr::screen.window_mode == rf::gr::FULLSCREEN) {
            xlog::info("Entering full screen");
            ShowWindow(hwnd_, SW_RESTORE);
            set_fullscreen_state(true);
        }
    }

    void Renderer::window_inactive()
    {
        if (rf::gr::screen.window_mode == rf::gr::FULLSCREEN) {
            xlog::info("Exiting full screen");
            set_fullscreen_state(false);
            ShowWindow(hwnd_, SW_MINIMIZE);
        }
    }

    bool Renderer::set_fullscreen_state(bool fullscreen)
    {
        const HRESULT hr = swap_chain_->SetFullscreenState(fullscreen, nullptr);
        // DXGI can refuse exclusive fullscreen, e.g. on hybrid laptops rendering on a GPU without outputs
        if (FAILED(hr) && fullscreen) {
            xlog::warn("[D3D11] Cannot enter exclusive fullscreen (hr=0x{:08x}); staying windowed",
                       static_cast<unsigned>(hr));
            return false;
        }
        DF_GR_D3D11_CHECK_HR(hr);
        resize_swap_chain_buffers();
        return true;
    }

    void Renderer::resize_swap_chain_buffers()
    {
        // unref swapchain resources before calling ResizeBuffers
        context_->OMSetRenderTargets(0, nullptr, nullptr);
        back_buffer_.release();
        back_buffer_rtv_.release();
        scene_texture_.release();
        scene_texture_srv_.release();
        default_render_target_.release();
        default_render_target_view_.release();
        DF_GR_D3D11_CHECK_HR(
            swap_chain_->ResizeBuffers(0, rf::gr::screen.max_w, rf::gr::screen.max_h, DXGI_FORMAT_UNKNOWN, swap_chain_flags_)
        );
        // get back buffer from the swap chain after it has been resized
        init_back_buffer(frame_buffer_sample_count_);
        render_context_->set_render_target(default_render_target_view_, depth_stencil_view_);
    }

    // The GPU Windows prefers for performance, so hybrid laptops render on the dedicated one.
    // nullptr leaves the choice to Windows.
    static ComPtr<IDXGIAdapter1> get_high_performance_adapter()
    {
        DynamicLinkLibrary dxgi_lib{L"dxgi.dll"};
        const auto pfCreateDXGIFactory1 =
            dxgi_lib.get_proc_address<decltype(CreateDXGIFactory1)*>("CreateDXGIFactory1");
        ComPtr<IDXGIFactory1> factory;
        // IDXGIFactory6 needs Windows 10 1803
        ComPtr<IDXGIFactory6> factory6;
        if (!pfCreateDXGIFactory1
            || FAILED(pfCreateDXGIFactory1(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(&factory)))
            || FAILED(factory->QueryInterface(&factory6))) {
            return {};
        }
        ComPtr<IDXGIAdapter1> adapter;
        DXGI_ADAPTER_DESC1 desc;
        constexpr UINT microsoft_vendor_id = 0x1414;
        if (FAILED(factory6->EnumAdapterByGpuPreference(
                0, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, __uuidof(IDXGIAdapter1), reinterpret_cast<void**>(&adapter)))
            || FAILED(adapter->GetDesc1(&desc))
            || (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)
            || desc.VendorId == microsoft_vendor_id) {
            return {};
        }
        return adapter;
    }

    void Renderer::init_device()
    {
        const PFN_D3D11_CREATE_DEVICE pfD3D11CreateDevice =
            d3d11_lib_.get_proc_address<PFN_D3D11_CREATE_DEVICE>("D3D11CreateDevice");
        if (!pfD3D11CreateDevice) {
            rf::fatal_error("Cannot find D3D11CreateDevice procedure");
        }
 
        // By default, `D3D_FEATURE_LEVEL_11_1` is not requested.
        const D3D_FEATURE_LEVEL feature_levels[] = {
            D3D_FEATURE_LEVEL_11_1,
            D3D_FEATURE_LEVEL_11_0,
            D3D_FEATURE_LEVEL_10_1,
            D3D_FEATURE_LEVEL_10_0,
            D3D_FEATURE_LEVEL_9_3,
            D3D_FEATURE_LEVEL_9_2,
            D3D_FEATURE_LEVEL_9_1
        };

        DWORD flags = raw_command_line_has_switch(L"-d3d11-debug-layer")
            ? D3D11_CREATE_DEVICE_DEBUG
            : 0;

        ComPtr<IDXGIAdapter1> adapter;
        if (g_alpine_system_config.prefer_high_performance_gpu) {
            adapter = get_high_performance_adapter();
        }

    CREATE_DEVICE:
        D3D_FEATURE_LEVEL feature_level_supported{};
        const HRESULT hr = pfD3D11CreateDevice(
            adapter,
            adapter ? D3D_DRIVER_TYPE_UNKNOWN : D3D_DRIVER_TYPE_HARDWARE,
            nullptr,
            flags,
            feature_levels,
            std::size(feature_levels),
            D3D11_SDK_VERSION,
            &device_,
            &feature_level_supported,
            &context_
        );

        if (hr == DXGI_ERROR_SDK_COMPONENT_MISSING &&
            flags & D3D11_CREATE_DEVICE_DEBUG) {
            xlog::warn("The D3D11 debug layer is not available");
            flags &= ~D3D11_CREATE_DEVICE_DEBUG;
            goto CREATE_DEVICE;
        }
        if (FAILED(hr) && adapter) {
            xlog::warn(
                "[D3D11] Device creation failed on the high-performance adapter (0x{:08x}), using the default one",
                static_cast<unsigned>(hr));
            adapter = nullptr;
            goto CREATE_DEVICE;
        }

        check_hr(hr, [] { xlog::error("`D3D11CreateDevice` failed"); });

        init_error(device_);

        ComPtr<IDXGIDevice> dxgi_device;
        ComPtr<IDXGIAdapter> dxgi_adapter;
        DXGI_ADAPTER_DESC desc;
        if (SUCCEEDED(device_->QueryInterface(&dxgi_device))
            && SUCCEEDED(dxgi_device->GetAdapter(&dxgi_adapter))
            && SUCCEEDED(dxgi_adapter->GetDesc(&desc))) {
            char description[std::size(desc.Description)];
            WideCharToMultiByte(CP_ACP, 0, desc.Description, -1, description, sizeof(description), nullptr, nullptr);
            xlog::info(
                "[D3D11] Adapter: {} ({})", description, adapter ? "high-performance preference" : "Windows default");
        }
        xlog::info("D3D11 feature level: 0x{:x}", static_cast<int>(feature_level_supported));
    }

    void Renderer::init_swap_chain(HWND hwnd)
    {
        ComPtr<IDXGIDevice> dxgi_device;
        DF_GR_D3D11_CHECK_HR(
            device_->QueryInterface(&dxgi_device)
        );

        ComPtr<IDXGIAdapter> dxgi_adapter;
        DF_GR_D3D11_CHECK_HR(
            dxgi_device->GetAdapter(&dxgi_adapter)
        );

        ComPtr<IDXGIFactory> dxgi_factory;
        DF_GR_D3D11_CHECK_HR(
            dxgi_adapter->GetParent(__uuidof(IDXGIFactory), reinterpret_cast<void**>(&dxgi_factory))
        );

        ComPtr<IDXGIFactory2> dxgi_factory2;
        ComPtr<IDXGIFactory3> dxgi_factory3;
        ComPtr<IDXGIFactory4> dxgi_factory4;
        dxgi_factory->QueryInterface(&dxgi_factory2);
        dxgi_factory->QueryInterface(&dxgi_factory3);
        dxgi_factory->QueryInterface(&dxgi_factory4);

        swap_chain_flags_ = DXGI_SWAP_CHAIN_FLAG_ALLOW_MODE_SWITCH;
        // Both features require IDXGIFactory2 (flip-model swap chains). Without it
        // we're on the legacy CreateSwapChain path; clear the snapshots so flip()
        // doesn't later pass DXGI_PRESENT_ALLOW_TEARING to a non-tearing swap chain.
        if (!dxgi_factory2) {
            if (low_frame_latency_ || allow_tearing_) {
                xlog::warn("LowFrameLatency and AllowTearing require IDXGIFactory2; disabled");
            }
            low_frame_latency_ = false;
            allow_tearing_ = false;
        }
        if (low_frame_latency_) {
            if (rf::gr::screen.window_mode == rf::gr::FULLSCREEN) {
                low_frame_latency_ = false;
                xlog::warn("LowFrameLatency requires windowed or stretched window mode; disabled in fullscreen");
            }
            else {
                swap_chain_flags_ |= DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT;
            }
        }
        if (allow_tearing_) {
            if (rf::gr::screen.window_mode == rf::gr::FULLSCREEN) {
                allow_tearing_ = false;
                xlog::warn("AllowTearing requires windowed or stretched window mode; disabled in fullscreen");
            }
            else {
                ComPtr<IDXGIFactory5> dxgi_factory5;
                if (SUCCEEDED(dxgi_factory->QueryInterface(&dxgi_factory5))) {
                    BOOL tearing_supported = FALSE;
                    if (SUCCEEDED(dxgi_factory5->CheckFeatureSupport(DXGI_FEATURE_PRESENT_ALLOW_TEARING,
                            &tearing_supported, sizeof(tearing_supported))) && tearing_supported) {
                        swap_chain_flags_ |= DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING;
                        xlog::info("D3D11 ALLOW_TEARING enabled");
                    }
                    else {
                        allow_tearing_ = false;
                        xlog::warn("ALLOW_TEARING requested but the system does not support it; disabled");
                    }
                }
                else {
                    allow_tearing_ = false;
                    xlog::warn("ALLOW_TEARING requires IDXGIFactory5; disabled");
                }
            }
        }

        if (dxgi_factory2) {
            DXGI_SWAP_CHAIN_DESC1 sc_desc1;
            ZeroMemory(&sc_desc1, sizeof(sc_desc1));
            sc_desc1.Width = rf::gr::screen.max_w;
            sc_desc1.Height = rf::gr::screen.max_h;
            sc_desc1.Format = swap_chain_format;
            // Note: flip modes do not support multi-sampling so always use one sample for backbuffer
            // When MSAA is enabled we will create a separate render target with multi-sampling enabled
            sc_desc1.SampleDesc.Count = 1;
            sc_desc1.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
            sc_desc1.BufferCount = 2;
            if (dxgi_factory4) {
                sc_desc1.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
            }
            else if (dxgi_factory3) {
                sc_desc1.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
            }
            else {
                sc_desc1.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
            }
            xlog::info("D3D11 swap effect: {}", static_cast<int>(sc_desc1.SwapEffect));
            sc_desc1.Flags = swap_chain_flags_;

            DXGI_SWAP_CHAIN_FULLSCREEN_DESC sc_fs_desc;
            ZeroMemory(&sc_fs_desc, sizeof(sc_fs_desc));
            sc_fs_desc.Windowed = rf::gr::screen.window_mode == rf::gr::WINDOWED;

            ComPtr<IDXGISwapChain1> swap_chain1;
            DF_GR_D3D11_CHECK_HR(
                dxgi_factory2->CreateSwapChainForHwnd(device_, hwnd, &sc_desc1, &sc_fs_desc, nullptr, &swap_chain1)
            );
            DF_GR_D3D11_CHECK_HR(swap_chain1->QueryInterface(&swap_chain_));

            // Configure the low-latency waitable-object pattern. This is the flip-model-correct
            // way to cap queued frames; the device-level SetMaximumFrameLatency API has known
            // pacing problems on flip-model swap chains with some drivers.
            if (swap_chain_flags_ & DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT) {
                ComPtr<IDXGISwapChain2> swap_chain2;
                if (SUCCEEDED(swap_chain_->QueryInterface(&swap_chain2))) {
                    HRESULT max_latency_hr = swap_chain2->SetMaximumFrameLatency(1);
                    if (FAILED(max_latency_hr)) {
                        xlog::warn("SetMaximumFrameLatency failed (hr=0x{:x}); low frame latency inactive", static_cast<unsigned>(max_latency_hr));
                    }
                    else {
                        frame_latency_wait_handle_ = swap_chain2->GetFrameLatencyWaitableObject();
                        if (frame_latency_wait_handle_) {
                            xlog::info("D3D11 low-latency waitable object acquired");
                        }
                        else {
                            xlog::warn("GetFrameLatencyWaitableObject returned null; low frame latency inactive");
                        }
                    }
                }
                else {
                    xlog::warn("IDXGISwapChain2 not available; low frame latency inactive");
                }
                // The FRAME_LATENCY_WAITABLE_OBJECT flag is baked into the swap chain at
                // creation; we can't strip it after the fact. If we didn't end up with a
                // usable wait handle, fullscreen stays blocked until the user disables
                // D3D11_LowFrameLatency and restarts.
                if (!frame_latency_wait_handle_) {
                    xlog::warn("Exclusive fullscreen will remain unavailable this session; "
                               "set D3D11_LowFrameLatency=0 in alpine_system.ini and restart to restore");
                }
            }
        }
        else {
            DXGI_SWAP_CHAIN_DESC sd;
            ZeroMemory(&sd, sizeof(sd));
            sd.BufferCount = rf::gr::screen.window_mode == rf::gr::FULLSCREEN ? 2 : 1;
            sd.BufferDesc.Width = rf::gr::screen.max_w;
            sd.BufferDesc.Height = rf::gr::screen.max_h;
            sd.BufferDesc.Format = swap_chain_format;
            sd.BufferDesc.RefreshRate.Numerator = 0;
            sd.BufferDesc.RefreshRate.Denominator = 1;
            sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
            sd.OutputWindow = hwnd;
            sd.SampleDesc.Count = 1;
            sd.SampleDesc.Quality = 0;
            sd.Windowed = rf::gr::screen.window_mode == rf::gr::WINDOWED;
            sd.Flags = swap_chain_flags_;

            DF_GR_D3D11_CHECK_HR(
                dxgi_factory->CreateSwapChain(device_, &sd, &swap_chain_)
            );
        }

        // Alpine uses DXGI's flip presentation model, which requires ResizeBuffers
        // after mode transitions
        // Disable DXGI's built-in Alt+Enter fullscreen toggle. DXGI's auto-handling
        // calls SetFullscreenState internally without the app's knowledge, which causes
        // the next Present() call to return DXGI_ERROR_INVALID_CALL and crash. We handle
        // Alt+Enter ourselves via WM_SYSKEYDOWN in the message handler.
        dxgi_factory->MakeWindowAssociation(hwnd, DXGI_MWA_NO_ALT_ENTER);
    }

    void Renderer::init_back_buffer(const uint32_t sample_count)
    {
        // Get a pointer to the back buffer
        DF_GR_D3D11_CHECK_HR(
            swap_chain_->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<LPVOID*>(&back_buffer_))
        );

        msaa_render_target_.release();

        // Always create back buffer RTV (used as gamma pass output, or as the main
        // render target when the gamma pass is skipped)
        DF_GR_D3D11_CHECK_HR(
            device_->CreateRenderTargetView(back_buffer_, nullptr, &back_buffer_rtv_)
        );

        // Create intermediate scene texture for gamma post-processing
        init_scene_texture();

        // Create a render-target view for the main rendering pass
        if (sample_count >= 2 && sample_count <= 8) {
            D3D11_TEXTURE2D_DESC desc;
            back_buffer_->GetDesc(&desc);
            desc.SampleDesc.Count = sample_count;
            DF_GR_D3D11_CHECK_HR(
                device_->CreateTexture2D(&desc, nullptr, &msaa_render_target_)
            );
            default_render_target_ = msaa_render_target_;

            CD3D11_RENDER_TARGET_VIEW_DESC view_desc{D3D11_RTV_DIMENSION_TEXTURE2DMS};
            DF_GR_D3D11_CHECK_HR(
                device_->CreateRenderTargetView(
                    default_render_target_,
                    &view_desc,
                    &default_render_target_view_
                )
            );
        } else {
            // Without MSAA, render directly to the scene texture. Final output to
            // back_buffer_ happens in flip() — either via the gamma pass, or via
            // a CopyResource when the gamma pass is skipped.
            default_render_target_ = scene_texture_;
            DF_GR_D3D11_CHECK_HR(
                device_->CreateRenderTargetView(
                    default_render_target_,
                    nullptr,
                    &default_render_target_view_
                )
            );
        }
    }

    void Renderer::init_scene_texture()
    {
        D3D11_TEXTURE2D_DESC desc;
        back_buffer_->GetDesc(&desc);
        desc.SampleDesc.Count = 1;
        desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;

        DF_GR_D3D11_CHECK_HR(
            device_->CreateTexture2D(&desc, nullptr, &scene_texture_)
        );
        DF_GR_D3D11_CHECK_HR(
            device_->CreateShaderResourceView(scene_texture_, nullptr, &scene_texture_srv_)
        );

        // The post pass's scene copy is allocated on demand, so drop it here and let the next
        // distort frame rebuild it at the new size.
        postfx_source_srv_.release();
        postfx_source_.release();
        rt_width_ = desc.Width;
        rt_height_ = desc.Height;
    }

    bool Renderer::ensure_postfx_source()
    {
        if (postfx_source_) {
            return true;
        }
        if (!back_buffer_) {
            return false;
        }
        // Read and write cannot be the same resource; also the MSAA resolve destination
        D3D11_TEXTURE2D_DESC desc;
        back_buffer_->GetDesc(&desc);
        desc.SampleDesc.Count = 1;
        desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        DF_GR_D3D11_CHECK_HR(
            device_->CreateTexture2D(&desc, nullptr, &postfx_source_)
        );
        DF_GR_D3D11_CHECK_HR(
            device_->CreateShaderResourceView(postfx_source_, nullptr, &postfx_source_srv_)
        );
        return true;
    }

    void Renderer::copy_scene_to_postfx_source()
    {
        // CopyResource forbids the source being bound as a render target, and without MSAA
        // scene_texture_ is exactly that.
        context_->OMSetRenderTargets(0, nullptr, nullptr);
        if (msaa_render_target_) {
            context_->ResolveSubresource(postfx_source_, 0, msaa_render_target_, 0, swap_chain_format);
        }
        else {
            context_->CopyResource(postfx_source_, scene_texture_);
        }
    }

    void Renderer::init_depth_stencil_buffer(const uint32_t sample_count)
    {
        D3D11_TEXTURE2D_DESC depth_stencil_desc;
        ZeroMemory(&depth_stencil_desc, sizeof(depth_stencil_desc));
        depth_stencil_desc.Width = rf::gr::screen.max_w;
        depth_stencil_desc.Height = rf::gr::screen.max_h;
        depth_stencil_desc.MipLevels = 1;
        depth_stencil_desc.ArraySize = 1;
        depth_stencil_desc.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
        const bool use_msaa = sample_count >= 2 && sample_count <= 8;
        if (use_msaa) {
             depth_stencil_desc.SampleDesc.Count = sample_count;
        } else {
             depth_stencil_desc.SampleDesc.Count = 1;
        }
        depth_stencil_desc.SampleDesc.Quality = 0;
        depth_stencil_desc.Usage = D3D11_USAGE_DEFAULT;
        depth_stencil_desc.BindFlags = D3D11_BIND_DEPTH_STENCIL;

        // A depth buffer the liquid pass can read, to resolve it or to copy a part of it.
        ComPtr<ID3D11Texture2D> depth_stencil;
        bool depth_readable = false;
        if (!use_msaa || device_->GetFeatureLevel() >= D3D_FEATURE_LEVEL_10_1) {
            D3D11_TEXTURE2D_DESC readable_desc = depth_stencil_desc;
            readable_desc.Format = DXGI_FORMAT_R24G8_TYPELESS;
            readable_desc.BindFlags |= D3D11_BIND_SHADER_RESOURCE;
            depth_readable =
                SUCCEEDED(device_->CreateTexture2D(&readable_desc, nullptr, &depth_stencil));
        }

        D3D11_DEPTH_STENCIL_VIEW_DESC view_desc{};
        view_desc.ViewDimension = use_msaa
            ? D3D11_DSV_DIMENSION_TEXTURE2DMS
            : D3D11_DSV_DIMENSION_TEXTURE2D;
        if (depth_readable) {
            // A typeless resource has no view format to inherit
            view_desc.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
            const HRESULT hr =
                device_->CreateDepthStencilView(depth_stencil, &view_desc, &depth_stencil_view_);
            if (FAILED(hr)) {
                // The depth buffer itself must not be lost over this, so drop the readable form
                xlog::warn("Failed to create a depth stencil view on the readable depth buffer: {:x}",
                           static_cast<uint32_t>(hr));
                depth_stencil.release();
                depth_readable = false;
                view_desc.Format = DXGI_FORMAT_UNKNOWN;
            }
        }

        if (!depth_readable) {
            DF_GR_D3D11_CHECK_HR(
                device_->CreateTexture2D(&depth_stencil_desc, nullptr, &depth_stencil)
            );
            DF_GR_D3D11_CHECK_HR(
                device_->CreateDepthStencilView(depth_stencil, &view_desc, &depth_stencil_view_)
            );
        }

        scene_depth_.reset(device_, context_, depth_stencil);
    }

    bool Renderer::supports_sample_count(const uint32_t sample_count) {
        switch (sample_count) {
            case 1:
                return true;
            case 2:
            case 4:
            case 8: {
                constexpr DXGI_FORMAT FORMATS[] = {
                    swap_chain_format,
                    DXGI_FORMAT_D24_UNORM_S8_UINT
                };
                for (const DXGI_FORMAT format : FORMATS) {
                    UINT num_quality_levels = 0;
                    const HRESULT hr = device_->CheckMultisampleQualityLevels(
                        format,
                        sample_count,
                        &num_quality_levels
                    );
                    if (FAILED(hr) || num_quality_levels == 0) {
                        return false;
                    }
                }
                return true;
            }
            default:
                return false;
        }
    }

    uint32_t Renderer::usable_sample_count()
    {
        if (supports_sample_count(g_alpine_game_config.sample_count)) {
            return g_alpine_game_config.sample_count;
        }
        xlog::error("MSAAx{} is not supported", g_alpine_game_config.sample_count);
        return 1;
    }

    uint32_t Renderer::get_sample_count() const {
        ComPtr<ID3D11Resource> resource{};
        default_render_target_view_->GetResource(&resource);

        ComPtr<ID3D11Texture2D> render_target{};
        if (FAILED(resource->QueryInterface(&render_target))) {
            return 1;
        }

        D3D11_TEXTURE2D_DESC rt_desc{};
        render_target->GetDesc(&rt_desc);
        return rt_desc.SampleDesc.Count;
    }

    void Renderer::flush_frame_buffers() {
        frame_buffer_sample_count_ = usable_sample_count();
        init_back_buffer(frame_buffer_sample_count_);
        init_depth_stencil_buffer(frame_buffer_sample_count_);
        texture_manager_->flush_render_targets();
        // Their targets are gone, but MF_BM_RENDERED is still latched from the last render.
        monitor_refresh_all();
        render_context_
            ->set_render_target(default_render_target_view_, depth_stencil_view_);
    }

    void Renderer::bitmap(int bm_handle, int x, int y, int w, int h, int sx, int sy, int sw, int sh, bool flip_x, bool flip_y, rf::gr::Mode mode)
    {
        // Flush pending outlines before any 2D bitmap is committed to the framebuffer.
        // In gameplay flush_scene_outlines() has already drained them, so the scope overlay
        // and HUD land on top; this covers 2D drawn after a scene that did not drain them.
        // Because the dyn_geo batcher flushes each batch when the texture/mode changes
        // (see setup()), a bitmap can reach the framebuffer before zbuffer_clear flushes
        // the outlines, which would put them on top of it.
        flush_outlines_before_2d();
        particle_renderer_->flush_batch();
        dyn_geo_renderer_->bitmap(bm_handle,
            static_cast<float>(x), static_cast<float>(y), static_cast<float>(w), static_cast<float>(h),
            static_cast<float>(sx), static_cast<float>(sy), static_cast<float>(sw), static_cast<float>(sh),
            flip_x, flip_y, mode);
    }

    void Renderer::bitmap(int bm_handle, float x, float y, float w, float h, float sx, float sy, float sw, float sh, bool flip_x, bool flip_y, rf::gr::Mode mode)
    {
        flush_outlines_before_2d();
        particle_renderer_->flush_batch();
        dyn_geo_renderer_->bitmap(bm_handle, x, y, w, h, sx, sy, sw, sh, flip_x, flip_y, mode);
    }

    void Renderer::poly_2d(int bm_handle, int nv, const rf::gr::Vertex* vertices, rf::gr::Mode mode)
    {
        flush_outlines_before_2d();
        particle_renderer_->flush_batch();
        dyn_geo_renderer_->poly_2d(bm_handle, nv, vertices, mode);
    }

    void Renderer::flush_outlines_before_2d()
    {
        outline_renderer_->flush(*mesh_renderer_);
        // The .vfx outlines (the salvage flag) are queued at scene setup and have no
        // natural render path, so they drain here, under the saved scene camera: normally
        // when flush_scene_outlines() runs once the world is drawn (gameplay and the menu
        // scene both call it), or, failing that, on the first 2D bitmap drawn after it.
        // flush_vfx() empties the queue, so later calls are no-ops. A drain before the
        // world is drawn would be overwritten (see Renderer::zbuffer_clear).
        //
        // A 2D bitmap can be issued while the rail-gun scanner texture is bound, and an
        // outline must never land there.
        if (render_target_bm_handle_ == -1) {
            outline_renderer_->flush_vfx();
        }
    }

    void Renderer::page_in(int bm_handle)
    {
        texture_manager_->page_in(bm_handle);
    }

    void Renderer::clear()
    {
        particle_renderer_->flush_batch();
        dyn_geo_renderer_->flush();
        render_context_->clear();
    }

    void Renderer::zbuffer_clear()
    {
        // Flush queued outlines before clearing the depth buffer.
        // The fpgun rendering clears zbuffer before its setup_3d call,
        // so outlines must be rendered while scene depth data is still available.
        // Outlines are flushed first so that subsequently flushed dyn_geo draws
        // (player labels, crosshair, world HUD) always render on top of outlines.
        // An outline that isn't fading writes depth (DepthWriteMask = ALL) to prevent
        // liquid surfaces from alpha-blending over outline pixels. This is safe here
        // because the zbuffer is about to be cleared for the fpgun pass, and the
        // written depth values are geometrically correct (at the character's depth).
        // Note: 2D drawn before this point (the scope overlay, the HUD) can reach the
        // framebuffer first via the dyn_geo batcher's state-change flush; outlines are
        // drained before it by flush_scene_outlines() or the bitmap() override, which
        // leaves this flush a no-op there.
        // Note: the .vfx (salvage flag) outlines are deliberately NOT drained here.
        // This hook is not "the end of the scene": the engine's gr_zbuffer_clear also
        // fires from the sky-room render (0x004D3AA3, reached from
        // g_solid_portal_renderer at 0x004D4663), which runs immediately after the
        // scene's gr_setup_3d and *before* any room geometry or objects are drawn.
        // Draining the queue there painted the flag outline onto the sky and let the
        // whole world overwrite it, and because the flush empties the queue every
        // later consumer found nothing left. They drain in flush_outlines_before_2d()
        // instead, once the world is drawn.
        outline_renderer_->flush(*mesh_renderer_);
        particle_renderer_->flush_batch();
        dyn_geo_renderer_->flush();
        render_context_->zbuffer_clear();
    }

    void Renderer::set_clip()
    {
        particle_renderer_->flush_batch();
        dyn_geo_renderer_->flush();
        render_context_->set_clip();
    }

    void Renderer::flip()
    {
        // Pace the CPU against the GPU's presentation queue before we do any
        // end-of-frame work. This is the canonical placement for the frame-latency
        // waitable object (MSFT samples wait at frame-start); it gates Present()
        // on the swap chain being ready to accept the next frame. The handle is
        // auto-reset and starts signaled, so the first wait returns immediately.
        if (frame_latency_wait_handle_) {
            DWORD wait_result = WaitForSingleObject(frame_latency_wait_handle_, 1000);
            if (wait_result == WAIT_TIMEOUT) {
                if (!frame_latency_stall_logged_) {
                    xlog::warn("Frame-latency wait timed out after 1000 ms; GPU may be stalled");
                    frame_latency_stall_logged_ = true;
                }
            }
            else if (wait_result == WAIT_FAILED) {
                xlog::warn("Frame-latency wait failed (GetLastError={}); disabling", GetLastError());
                CloseHandle(frame_latency_wait_handle_);
                frame_latency_wait_handle_ = nullptr;
            }
            else {
                frame_latency_stall_logged_ = false;
            }
        }
        // Last stop for a batch nothing else drained this frame; the ring buffer stays mapped
        // until it is submitted.
        particle_renderer_->flush_batch();
        // Outlines are drawn once the world is complete; anything still queued now would only draw over the HUD,
        // and must not outlive the frame's meshes.
        outline_renderer_->discard_pending();
        dyn_geo_renderer_->flush();
        // They are of this frame's main view
        render_context_->set_plane_reflections({});
        entity_shadow_renderer_->render_debug_overlay(context_);
        entity_shadow_renderer_->unbind_shadow_resources(context_);
        if (msaa_render_target_) {
            // Resolve MSAA into scene_texture_ unconditionally. The final copy to
            // back_buffer_ happens below — either via the gamma pass, or via a
            // CopyResource when the gamma pass is skipped.
            context_->ResolveSubresource(scene_texture_, 0, msaa_render_target_, 0, swap_chain_format);
        }
        if (skip_gamma_pass_) {
            // Straight copy into the back buffer; cheaper than the gamma pixel shader
            // and avoids the state invalidate, while keeping scene_texture_ stable
            // for read_back_buffer. CopyResource forbids src/dst being bound as RTV,
            // and in the no-MSAA path scene_texture_ is bound via default_render_target_view_,
            // so unbind before the copy. set_render_target at end of flip() rebinds.
            context_->OMSetRenderTargets(0, nullptr, nullptr);
            context_->CopyResource(back_buffer_, scene_texture_);
        }
        else {
            // Gamma-corrects scene_texture_ into the back buffer. Runs unconditionally
            // even at gamma == 1.0 (where the shader degenerates to a copy) because
            // the per-frame cost is negligible and skipping the float comparison keeps
            // the hot path branchless.
            gamma_pass_->render(context_, scene_texture_srv_, back_buffer_rtv_, rf::gr::gamma);
            // Restore render context state after gamma pass overwrote shaders/layout/blend/etc.
            render_context_->invalidate_cached_state();
        }
        xlog::trace("Presenting frame {}", rf::frame_count);
        UINT sync_interval = g_alpine_system_config.vsync ? 1 : 0;
        // DXGI_PRESENT_ALLOW_TEARING can only be combined with sync_interval 0, and only
        // works when the swap chain was created with DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING.
        UINT present_flags = 0;
        if (allow_tearing_ && sync_interval == 0) {
            present_flags |= DXGI_PRESENT_ALLOW_TEARING;
        }
        const HRESULT present_hr = swap_chain_->Present(sync_interval, present_flags);
        // DXGI can leave exclusive fullscreen while the window keeps focus, so window_inactive never runs, and a
        // flip-model swap chain then rejects every Present until its buffers are resized. This frame is lost.
        if (present_hr == DXGI_ERROR_INVALID_CALL && rf::gr::screen.window_mode == rf::gr::FULLSCREEN
            && !present_recovered_) {
            BOOL swap_chain_fullscreen = FALSE;
            swap_chain_->GetFullscreenState(&swap_chain_fullscreen, nullptr);
            xlog::warn("[D3D11] Present was rejected in fullscreen (swap chain fullscreen: {}); resizing its buffers",
                       swap_chain_fullscreen != FALSE);
            present_recovered_ = true;
            resize_swap_chain_buffers();
        }
        else {
            DF_GR_D3D11_CHECK_HR(present_hr);
            present_recovered_ = false;
        }
        // Flip swap effect clears render target after Present call
        render_context_->set_render_target(default_render_target_view_, depth_stencil_view_);
        // Note: it would be better to call update_per_frame_constants after frametime_calculate
        render_context_->update_per_frame_constants();
    }

    void Renderer::texture_save_cache()
    {
        texture_manager_->save_cache();
    }

    void Renderer::texture_flush_cache(bool force)
    {
        texture_manager_->flush_cache(force);
    }

    void Renderer::texture_flush_non_user_cache()
    {
        texture_manager_->flush_non_user_cache();
    }

    void Renderer::texture_mark_dirty(int bm_handle)
    {
        texture_manager_->mark_dirty(bm_handle);
        // The context still holds the handle pair that selected the dropped texture, and a texture rewritten in place
        // keeps its handle
        render_context_->invalidate_texture_cache();
    }

    void Renderer::texture_add_ref(int bm_handle)
    {
        texture_manager_->add_ref(bm_handle);
    }

    void Renderer::texture_remove_ref(int bm_handle)
    {
        texture_manager_->remove_ref(bm_handle);
    }

    void Renderer::reset_sampler_states()
    {
        state_manager_->clear_sampler_state_cache();
    }

    bool Renderer::lock(int bm_handle, int section, rf::gr::LockInfo *lock)
    {
        return texture_manager_->lock(bm_handle, section, lock);
    }

    void Renderer::unlock(rf::gr::LockInfo *lock)
    {
        texture_manager_->unlock(lock);
    }

    void Renderer::get_texel(int bm_handle, float u, float v, rf::gr::Color *clr)
    {
        texture_manager_->get_texel(bm_handle, u, v, clr);
    }

    void Renderer::tmapper(int nv, const rf::gr::Vertex **vertices, int vertex_attributes, rf::gr::Mode mode)
    {
        // A pending batch was collected before this poly and has to be drawn before it. No-op
        // unless a batched pass (particles, plankton) is open.
        particle_renderer_->flush_batch();
        std::array<int, 2> tex_handles{rf::gr::screen.current_texture_1, rf::gr::screen.current_texture_2};
        dyn_geo_renderer_->add_poly(nv, vertices, vertex_attributes, tex_handles, mode);
    }

    void Renderer::line_3d(const rf::gr::Vertex& v0, const rf::gr::Vertex& v1, rf::gr::Mode mode)
    {
        particle_renderer_->flush_batch();
        dyn_geo_renderer_->line_3d(v0, v1, mode);
    }

    void Renderer::line_2d(float x1, float y1, float x2, float y2, rf::gr::Mode mode)
    {
        particle_renderer_->flush_batch();
        dyn_geo_renderer_->line_2d(x1, y1, x2, y2, mode);
    }

    void Renderer::ui_sdf(const UiSdfDraw& draw, rf::gr::Mode mode)
    {
        particle_renderer_->flush_batch();
        dyn_geo_renderer_->sdf_shape(draw, mode);
    }

    bool Renderer::poly(int nv, rf::gr::Vertex** vertices, int vertex_attributes, rf::gr::Mode mode, bool constant_sw, float sw)
    {
        rf::ubyte and_code = 0xFF;
        for (int i = 0; i < nv; ++i) {
            and_code &= vertices[i]->codes;
        }
        if (and_code) {
            return false;
        }
        for (int i = 0; i < nv; ++i) {
            auto v = vertices[i];
            if (!(v->flags & rf::gr::VF_PROJECTED)) {
                project_vertex(v);
            }
            if (constant_sw) {
                float unscaled_z = std::max(sw / rf::gr::matrix_scale.z, 0.1f);
                v->sw = render_context_->projection().project_z(unscaled_z);
            }
        }
        tmapper(nv, const_cast<const rf::gr::Vertex**>(vertices), vertex_attributes, mode);
        return true;
    }

    void Renderer::project_vertex(rf::gr::Vertex* v)
    {
        if (v->flags & rf::gr::VF_PROJECTED) {
            return;
        }

        rf::Vector3 unscaled_world_pos = v->world_pos / rf::gr::matrix_scale;
        auto& proj = render_context_->projection();
        auto proj_pos = proj.project(unscaled_world_pos);
        v->sx = rf::gr::screen.clip_width / 2.0f * (proj_pos.x + 1.0f) + rf::gr::screen.offset_x;
        v->sy = rf::gr::screen.clip_height / 2.0f * (1.0f - proj_pos.y) + rf::gr::screen.offset_y;
        v->sw = proj_pos.z;

        v->flags |= rf::gr::VF_PROJECTED;
    }

    bool Renderer::set_render_target(int bm_handle)
    {
        particle_renderer_->flush_batch();
        dyn_geo_renderer_->flush();
        render_context_->set_plane_reflections({});
        if (bm_handle != -1) {
            ID3D11RenderTargetView* const render_target_view =
                texture_manager_->lookup_render_target(bm_handle);
            if (!render_target_view) {
                return false;
            }
            render_context_->set_render_target(render_target_view, depth_stencil_view_);
        } else {
            render_context_->set_render_target(default_render_target_view_, depth_stencil_view_);
        }
        if (render_target_bm_handle_ != -1) {
            texture_manager_->finish_render_target(render_target_bm_handle_);
        }
        // Render-to-texture passes (monitors, rail/IR scanner) draw the world from their own
        // camera, so the player-camera liquid state in b6 has to stand down for their duration.
        if ((bm_handle != -1) != (render_target_bm_handle_ != -1)) {
            if (bm_handle != -1) {
                render_context_->suspend_liquid_fx();
            }
            else {
                render_context_->resume_liquid_fx();
            }
        }
        render_target_bm_handle_ = bm_handle;
        texture_manager_->set_active_render_target(bm_handle);
        // Only a live ATX feed makes a handle's SRV depend on the bound target, so with no feed
        // active this would just force redundant rebinds on every monitor/scanner switch.
        if (atx_any_live_feed()) {
            render_context_->invalidate_texture_cache();
        }
        return true;
    }

    int Renderer::render_target_generation()
    {
        return texture_manager_->render_target_generation();
    }

    void Renderer::invalidate_texture_cache()
    {
        render_context_->invalidate_texture_cache();
    }

    rf::bm::Format Renderer::read_back_buffer([[maybe_unused]] int x, [[maybe_unused]] int y, int w, int h, rf::ubyte *data)
    {
        particle_renderer_->flush_batch();
        dyn_geo_renderer_->flush();
        // Resolve the current scene content into a readable texture.
        // With MSAA the scene lives in msaa_render_target_; without MSAA it is
        // already in scene_texture_ (which is also a non-MSAA texture).
        if (msaa_render_target_) {
            context_->ResolveSubresource(back_buffer_, 0, msaa_render_target_, 0, swap_chain_format);
            return texture_manager_->read_back_buffer(back_buffer_, x, y, w, h, data);
        }
        return texture_manager_->read_back_buffer(scene_texture_, x, y, w, h, data);
    }

    void Renderer::setup_3d(Projection proj)
    {
        // Once per frame: the fpgun's setup_3d must not overwrite the scene camera. Returns the
        // projection to apply, so the widened far plane reaches begin_frame and the frustum setup.
        if (render_target_bm_handle_ == -1 && liquid_update_frame_ != rf::frame_count) {
            liquid_update_frame_ = rf::frame_count;
            // The depth copy is only worth allocating where a liquid surface will read it. The
            // state still holds last frame's answer here, so the frame a liquid room first comes
            // into range runs without the clamp; the buffer is ready from the next one on.
            const LiquidState& prev = render_context_->liquid_state();
            const bool want_depth = underwater_fx_level() >= 2
                && prev.mode != 0 && !prev.eye_under
                && scene_depth_.ensure(device_, context_, *shader_manager_);
            // The capture gate reads this so it can only run when the frame's uploaded
            // depth_mode is non-zero — prev state makes re-deriving it later disagree.
            scene_depth_wanted_ = want_depth;
            proj = render_context_->update_liquid_fx(proj, rf::gr::eye_pos, rf::gr::eye_matrix,
                                                    want_depth ? scene_depth_.mode() : 0.0f);
        }
        render_context_->update_view_proj_transform(proj);
        // Gas is described once per frame from the main eye
        const bool other_eye = in_mirror_pass() || in_probe_capture();
        if (other_eye || gas_regions_of_other_eye_) {
            gas_regions_of_other_eye_ = other_eye;
            if (render_context_->has_gas_regions()) {
                render_context_->update_gas_regions();
            }
        }
        // Only initialize outlines when rendering to the back buffer, and only after the
        // projection is applied: begin_frame saves render_context_->projection() as the scene's.
        // The rail gun scanner calls setup_3d while rendering to a small texture;
        // running begin_frame there would save the wrong projection and cause
        // outlines to be queued (and potentially flushed) into the scanner texture.
        if (render_target_bm_handle_ == -1) {
            outline_renderer_->begin_frame();
        }
    }

    void Renderer::set_far_clip(bool enabled)
    {
        render_context_->set_depth_clip_enabled(enabled);
    }

    void Renderer::render_solid(rf::GSolid* solid, rf::GRoom** rooms, int num_rooms)
    {
        particle_renderer_->flush_batch();
        dyn_geo_renderer_->flush();

        // Generate entity shadow map before rendering the scene
        if (!in_probe_capture()) {
            entity_shadow_renderer_->generate_shadow_map(context_, *render_context_,
                                                         mirror_pass_main_eye_.value_or(rf::gr::eye_pos));
        }

        // Other views use the light shadows of the last main one
        if (render_target_bm_handle_ == -1 && solid == rf::level.geometry) {
            light_shadow_renderer_->update(solid);
        }

        // Restore render target and viewport after shadow pass
        // Use the current render target (may be a security camera/mirror texture, not the backbuffer)
        ID3D11RenderTargetView* current_rtv = default_render_target_view_;
        if (render_target_bm_handle_ != -1) {
            ID3D11RenderTargetView* rt = texture_manager_->lookup_render_target(render_target_bm_handle_);
            if (rt) current_rtv = rt;
        }
        render_context_->set_render_target(current_rtv, depth_stencil_view_);
        render_context_->set_clip();
        render_context_->set_cull_mode(D3D11_CULL_BACK);

        // Bind shadow resources for the scene pixel shader
        if (in_probe_capture()) {
            entity_shadow_renderer_->disable_shadow_rendering(context_);
        }
        else {
            entity_shadow_renderer_->bind_shadow_resources(context_);
        }

        solid_renderer_->render_solid(solid, rooms, num_rooms);
        // With the opaque world, before objects and alpha detail draw over it
        if (solid == rf::level.geometry && !solid_renderer_->decoration_chunks().empty()) {
            const bool multisampled = msaa_render_target_ && render_target_bm_handle_ == -1;
            decoration_renderer_->render(solid_renderer_->decoration_chunks(), DecorationPass::core, multisampled);
        }
    }

    void Renderer::render_room_decoration_edges(rf::GSolid* solid, rf::GRoom* room)
    {
        if (solid != rf::level.geometry) {
            return;
        }
        const auto& chunks = solid_renderer_->room_decoration_chunks(solid, room);
        if (decoration_renderer_->has_soft_edges(chunks)) {
            particle_renderer_->flush_batch();
            dyn_geo_renderer_->flush();
            decoration_renderer_->render(chunks, DecorationPass::edge);
            render_context_->set_draw_room_uid(object_room_uid_);
        }
    }

    void Renderer::render_movable_solid(rf::GSolid* solid, const rf::Vector3& pos, const rf::Matrix3& orient,
        bool include_alpha)
    {
        particle_renderer_->flush_batch();
        dyn_geo_renderer_->flush();
        render_context_->set_probe_room(object_room_uid_);
        solid_renderer_->render_movable_solid(solid, pos, orient, include_alpha);
    }

    bool Renderer::movable_solid_has_alpha(rf::GSolid* solid)
    {
        return solid_renderer_->movable_solid_has_alpha(solid);
    }

    void Renderer::render_movable_solid_alpha(rf::GSolid* solid, const rf::Vector3& pos, const rf::Matrix3& orient)
    {
        // Flush outlines before see-through solid faces render. Those faces write depth
        // (ZBUFFER_TYPE_FULL_ALPHA_TEST), so a depth-tested outline queued during the object
        // phase is rejected wherever they got there first. Draining the queue here instead of
        // leaving it to whichever sorted item happens to flush next keeps outlines in front.
        outline_renderer_->flush(*mesh_renderer_);
        particle_renderer_->flush_batch();
        dyn_geo_renderer_->flush();
        render_context_->set_probe_room(object_room_uid_);
        solid_renderer_->render_movable_solid_alpha(solid, pos, orient);
    }

    void Renderer::render_alpha_detail_room(rf::GRoom *room, rf::GSolid *solid)
    {
        outline_renderer_->flush(*mesh_renderer_);
        particle_renderer_->flush_batch();
        dyn_geo_renderer_->flush();
        render_context_->set_probe_room(object_room_uid_);
        solid_renderer_->render_alpha_detail(room, solid);
    }

    bool Renderer::render_particle_emitter(rf::ParticleEmitter* emitter, float interp_dt, int* out_drawn,
        int* out_draws)
    {
        // Stock 0x00497BF0 draws nothing for an empty list, so nothing has to reach the framebuffer first
        if (emitter->particle_list.next == &emitter->particle_list) {
            if (out_drawn) {
                *out_drawn = 0;
            }
            if (out_draws) {
                *out_draws = 0;
            }
            return true;
        }
        // Draw where stock drew: anything the dyn_geo batcher is still holding, and the outlines
        // queued to render behind it, have to reach the framebuffer before the emitter's quads.
        dyn_geo_renderer_->flush();
        outline_renderer_->flush(*mesh_renderer_);
        return particle_renderer_->render_emitter(emitter, interp_dt, out_drawn, out_draws);
    }

    bool Renderer::batched_billboard(const rf::Vector3& pos, float angle, float radius, rf::gr::Mode mode)
    {
        return particle_renderer_->add_billboard(pos, angle, radius, mode);
    }

    bool Renderer::batched_particle(const rf::Particle& particle)
    {
        return particle_renderer_->add_particle(particle);
    }

    void Renderer::flush_batched_quads()
    {
        particle_renderer_->flush_batch();
    }

    bool Renderer::upload_weather_seeds(const std::vector<WeatherSeed>& seeds)
    {
        return particle_renderer_->upload_weather_seeds(seeds);
    }

    bool Renderer::update_weather_columns(int slot, int num_cells, int first, const std::vector<WeatherColumn>& cells)
    {
        return particle_renderer_->update_weather_columns(slot, num_cells, first, cells);
    }

    void Renderer::release_weather_columns()
    {
        particle_renderer_->release_weather_columns();
    }

    bool Renderer::draw_weather(const WeatherDraw& draw)
    {
        return particle_renderer_->draw_weather(draw);
    }

    void Renderer::begin_mirror_pass(const rf::Plane& plane, const rf::Vector3& main_eye_pos)
    {
        mirror_pass_main_eye_ = main_eye_pos;
        render_context_->set_mirror_plane(&plane);
    }

    void Renderer::end_mirror_pass()
    {
        particle_renderer_->flush_batch();
        dyn_geo_renderer_->flush();
        mirror_pass_main_eye_.reset();
        render_context_->set_mirror_plane(nullptr);
    }

    void Renderer::set_plane_reflections(std::span<const PlaneReflection> reflections)
    {
        render_context_->set_plane_reflections(reflections);
    }

    void Renderer::begin_probe_capture()
    {
        in_probe_capture_ = true;
        render_context_->set_probe_capture(true);
    }

    void Renderer::end_probe_capture()
    {
        particle_renderer_->flush_batch();
        dyn_geo_renderer_->flush();
        in_probe_capture_ = false;
        render_context_->set_probe_capture(false);
    }

    bool Renderer::store_probe_face(int cube, int face, int bm_handle)
    {
        ID3D11ShaderResourceView* const image = texture_manager_->lookup_texture(bm_handle);
        return image && render_context_->reflection_probes().store_face(context_, cube, face, image);
    }

    void Renderer::finish_probe_cube(int cube)
    {
        render_context_->reflection_probes().finish_cube(context_, cube);
    }

    void Renderer::release_probe_cubes()
    {
        render_context_->reflection_probes().release_cubes(context_);
    }

    void Renderer::render_sky_room(rf::GRoom *room, rf::Vector3& out_sky_transform_pos, rf::Matrix3& out_sky_transform_orient)
    {
        particle_renderer_->flush_batch();
        dyn_geo_renderer_->flush();
        // The projection ends at the camera far clip, which must not cut the sky; the far clip set after the sky
        // pass re-enables depth clipping
        if (level_camera_far_clip() > 0.0f) {
            set_far_clip(false);
        }
        solid_renderer_->render_sky_room(room, out_sky_transform_pos, out_sky_transform_orient);
    }

    // What the surface looks like there is up to the shoreline_ constants in standard_ps.hlsl
    static Shoreline liquid_shoreline(const rf::GRoom* room)
    {
        // In meters. A small part of the liquid's own depth where that is less, so that a thin sheet still shows.
        constexpr float max_fade_depth = 0.25f;
        constexpr float max_lava_fade_depth = 0.05f;
        constexpr float max_fade_share = 0.2f;
        // A room that starts to flood isn't covered in foam
        constexpr float no_foam_depth = 0.05f;
        constexpr float full_foam_depth = 0.3f;
        constexpr float foam_reach = 0.45f;
        constexpr float water_foam_white = 1.0f;
        constexpr float thick_foam_white = 0.5f; // on lava and acid
        constexpr float level_with = 0.001f;

        const float surface_y = liquid_depth_update_surface_y(room);
        const float liquid_depth = surface_y - room->bbox_min.y;
        if (!g_alpine_game_config.liquid_shoreline || rf::gr::eye_pos.y <= surface_y || liquid_depth <= 0.0f) {
            return {};
        }
        Shoreline shoreline{
            .depth = std::min(room->liquid_type == rf::LIQUID_LAVA ? max_lava_fade_depth : max_fade_depth,
                              max_fade_share * liquid_depth),
            .reach = foam_reach,
            .foam = std::clamp((liquid_depth - no_foam_depth) / (full_foam_depth - no_foam_depth), 0.0f, 1.0f),
            .white = room->liquid_type == rf::LIQUID_WATER ? water_foam_white : thick_foam_white,
        };
        std::size_t num_levels = 0;
        for (const rf::GPortal* portal : room->portals) {
            const rf::GRoom* other = portal->room1 == room ? portal->room2 : portal->room1;
            if (!other->contains_liquid) {
                continue;
            }
            const float other_y = liquid_depth_update_surface_y(other);
            const float level = other_y - surface_y;
            if (other_y <= other->bbox_min.y || std::abs(level) <= level_with
                || portal->bbox_max.y <= std::min(surface_y, other_y)) {
                continue;
            }
            shoreline.has_other_level = true;
            // Otherwise what holds the higher one back is a shore of this one
            if (portal->bbox_min.y < surface_y && num_levels < shoreline.other_levels.size()
                && std::ranges::find(shoreline.other_levels, level) == shoreline.other_levels.end()) {
                shoreline.other_levels[num_levels++] = level;
            }
        }
        return shoreline;
    }

    // The pixels that the liquid's surface can take up, and those that its shoreline looks at. Empty when out of view.
    static D3D11_RECT liquid_surface_area(const rf::GRoom* room, const Projection& proj, float shoreline_reach)
    {
        // Must match the tap.z test in shoreline_solid_nearby in standard_ps.hlsl
        constexpr float min_view_z = 0.1f;
        const auto [view_left, view_top] = viewport_origin();
        const float view_right = view_left + static_cast<float>(rf::gr::screen.clip_width);
        const float view_bottom = view_top + static_cast<float>(rf::gr::screen.clip_height);
        const float surface_y = liquid_depth_update_surface_y(room);
        float left = view_right;
        float top = view_bottom;
        float right = view_left;
        float bottom = view_top;
        int num_behind = 0;
        bool near_eye = false;
        for (const float x : {room->bbox_min.x - shoreline_reach, room->bbox_max.x + shoreline_reach}) {
            for (const float z : {room->bbox_min.z - shoreline_reach, room->bbox_max.z + shoreline_reach}) {
                const rf::Vector3 from_eye = rf::Vector3{x, surface_y, z} - rf::gr::eye_pos;
                const rf::Vector3 view_pos{from_eye.dot_prod(rf::gr::eye_matrix.rvec),
                                           from_eye.dot_prod(rf::gr::eye_matrix.uvec),
                                           from_eye.dot_prod(rf::gr::eye_matrix.fvec)};
                num_behind += view_pos.z <= 0.0f;
                near_eye |= view_pos.z < min_view_z;
                if (!near_eye) {
                    const rf::Vector3 ndc = proj.project(view_pos);
                    const float pixel_x = view_left + (0.5f + 0.5f * ndc.x) * (view_right - view_left);
                    const float pixel_y = view_top + (0.5f - 0.5f * ndc.y) * (view_bottom - view_top);
                    left = std::min(left, pixel_x);
                    top = std::min(top, pixel_y);
                    right = std::max(right, pixel_x);
                    bottom = std::max(bottom, pixel_y);
                }
            }
        }
        if (num_behind == 4) {
            return {};
        }
        // An allowance for pixels at the surface's edge, where the shader can start from a little past it. Larger the
        // closer the eye is to the surface, as that moves the reach more.
        const float margin = 2.0f + 2.0f * shoreline_reach / std::max(std::abs(rf::gr::eye_pos.y - surface_y), 1e-3f);
        if (near_eye) {
            left = view_left;
            top = view_top;
            right = view_right;
            bottom = view_bottom;
        }
        // Each side on its own: that is how the shader brings what it looks for outside of the view back into it
        D3D11_RECT area{
            static_cast<LONG>(std::floor(std::clamp(left - margin, view_left, view_right))),
            static_cast<LONG>(std::floor(std::clamp(top - margin, view_top, view_bottom))),
            static_cast<LONG>(std::ceil(std::clamp(right + margin, view_left, view_right))),
            static_cast<LONG>(std::ceil(std::clamp(bottom + margin, view_top, view_bottom))),
        };
        if (IsRectEmpty(&area)) {
            return {};
        }
        // The slope of what is behind a pixel comes from the block of 2x2 that it is in
        area.left &= ~1;
        area.top &= ~1;
        area.right = std::min((area.right + 1) & ~1, static_cast<LONG>(rf::gr::screen.max_w));
        area.bottom = std::min((area.bottom + 1) & ~1, static_cast<LONG>(rf::gr::screen.max_h));
        return area;
    }

    // The engine moves every waveform alike. Older levels were made with that.
    static bool has_choppy_look(const rf::GRoom* room)
    {
        constexpr int first_choppy_level_version = 307;
        return room->liquid_waveform == rf::LIQUID_WAVEFORM_CHOPPY
            && (g_alpine_game_config.liquid_choppy_legacy || level_rfl_version_at_least(first_choppy_level_version));
    }

    static LiquidWaveform liquid_waveform(const rf::GRoom* room)
    {
        constexpr float steps_per_turn = 256.0f;
        // Larger and faster than the engine's. Whole multiples of its speeds, as the slide positions wrap. In texels.
        // What shapes the swell is up to the liquid_swell_ constants in standard_ps.hlsl.
        constexpr std::array<float, 3> choppy_amplitude{6.0f, 8.0f, 3.0f};
        constexpr std::array<float, 3> choppy_turns{2.0f, 6.0f, 6.0f};
        constexpr std::array<float, 3> choppy_speed{1.0f, 2.0f, 2.0f};
        constexpr float choppy_swell_height = 0.04f;
        // How long each wave takes to pass. Must divide the time at which the game clock wraps.
        constexpr std::array<int, 3> choppy_swell_ms{2400, 1875, 1440};
        static_assert(rf::timer::game_time_wrap_ms % choppy_swell_ms[0] == 0
            && rf::timer::game_time_wrap_ms % choppy_swell_ms[1] == 0
            && rf::timer::game_time_wrap_ms % choppy_swell_ms[2] == 0);

        const int id = room->liquid_surface_proctex_id;
        if (id < 0 || id >= static_cast<int>(std::size(rf::g_procedural_textures))) {
            return {};
        }
        const rf::GProceduralTexture& tex = rf::g_procedural_textures[id];
        if (tex.width <= 0 || tex.height <= 0) {
            return {};
        }
        // The numbers are the engine's, see 0x004E6780
        LiquidWaveform waveform{
            .animated_bm = tex.user_bm_handle,
            .still_bm = tex.base_bm_handle,
            .amplitude = {2.0f / tex.width, 5.0f / tex.height, 1.3f / tex.height},
            .turns = {6.0f, 10.0f, 10.0f},
            .phase = {tex.slide_pos_xt / steps_per_turn, tex.slide_pos_yc / steps_per_turn,
                      tex.slide_pos_yt / steps_per_turn},
        };
        if (has_choppy_look(room)) {
            waveform.amplitude = {choppy_amplitude[0] / tex.width, choppy_amplitude[1] / tex.height,
                                  choppy_amplitude[2] / tex.height};
            waveform.turns = choppy_turns;
            waveform.swell_height = choppy_swell_height;
            for (int i = 0; i < 3; ++i) {
                waveform.phase[i] *= choppy_speed[i];
                // The same everywhere, so that the swell goes on from room to room
                waveform.swell_phase[i] = static_cast<float>(rf::timer::game_time_ms % choppy_swell_ms[i])
                    / static_cast<float>(choppy_swell_ms[i]);
            }
        }
        return waveform;
    }

    void Renderer::render_room_liquid_surface(rf::GSolid* solid, rf::GRoom* room)
    {
        if (in_mirror_pass()) {
            return;
        }
        // The room's sorted particles drawn ahead of the surface are still batched
        particle_renderer_->flush_batch();
        // Flush outlines before liquid renders. An outline that isn't fading writes
        // depth (DepthWriteMask=ALL), so outline pixels claim depth ownership.
        // When the liquid subsequently depth-tests at those pixels, it fails
        // (outline is closer than liquid), preventing liquid alpha-blend from
        // contaminating outline colors.
        outline_renderer_->flush(*mesh_renderer_);
        dyn_geo_renderer_->flush();
        // Snapshot the depth buffer before the first surface of the frame reads it: the world and
        // the outlines are all in by now, and taking it once keeps a surface from bounding its own
        // column on a surface drawn earlier this frame. A shoreline is also around what stands in
        // the liquid, and a room's objects are drawn just ahead of the room's own surface, after
        // those of the rooms behind. So it takes a new one where anything but surfaces was drawn
        // since the last. Where liquids of different heights meet it always does: whether the other
        // one's surface is in it mustn't depend on what else is in view. It only has what this surface
        // needs of the screen, and grows for every other one until the next: none may draw outside of
        // it, or what is added later would have their surfaces in it.
        const bool to_back_buffer = render_target_bm_handle_ == -1;
        const Shoreline shoreline = to_back_buffer ? liquid_shoreline(room) : Shoreline{};
        const bool has_shoreline = shoreline.depth > 0.0f && scene_depth_.ensure(device_, context_, *shader_manager_);
        const bool first_of_frame = scene_depth_frame_ != rf::frame_count;
        const unsigned num_draws = render_context_->num_depth_draws();
        const D3D11_RECT area = has_shoreline || (to_back_buffer && !first_of_frame)
            ? liquid_surface_area(room, render_context_->projection(), shoreline.reach)
            : D3D11_RECT{};
        // The farthest sample: at the edges of the surfaces already drawn it is still what is below them
        const bool farthest = g_alpine_game_config.liquid_shoreline;
        bool drew_copy = false;
        if (has_shoreline ? first_of_frame || shoreline.has_other_level || scene_depth_draws_ != num_draws
                          : scene_depth_wanted_ && to_back_buffer && first_of_frame) {
            if (!has_shoreline || !IsRectEmpty(&area)) {
                scene_depth_frame_ = rf::frame_count;
                scene_depth_draws_ = num_draws;
                drew_copy = scene_depth_.capture(context_, farthest, has_shoreline ? &area : nullptr);
            }
        }
        else if (!IsRectEmpty(&area)) {
            drew_copy = scene_depth_.extend(context_, farthest, area);
        }
        if (drew_copy) {
            // It drew with its own pipeline state. Only reachable with the back buffer as the
            // target, so the default view is the one to come back to.
            render_context_->invalidate_cached_state();
            render_context_->set_render_target(default_render_target_view_, depth_stencil_view_);
            render_context_->set_clip();
            render_context_->set_cull_mode(D3D11_CULL_BACK);
        }
        // Disable shadows for liquid surfaces — shadows pass through water/lava
        // and land on the solid geometry below
        entity_shadow_renderer_->disable_shadow_rendering(context_);
        if (has_shoreline) {
            render_context_->set_shoreline(shoreline);
        }
        render_context_->set_liquid_waveform(liquid_waveform(room));
        solid_renderer_->render_room_liquid_surface(solid, room);
        render_context_->set_liquid_waveform({});
        render_context_->set_shoreline({});
        scene_depth_draws_ += render_context_->num_depth_draws() - num_draws;
        if (!in_probe_capture()) {
            entity_shadow_renderer_->bind_shadow_resources(context_);
        }
    }

    void Renderer::trigger_damage_vignette(unsigned dir_mask)
    {
        const unsigned mask = dir_mask & 0xF;
        if (mask == 0 || mask == 0xF) {
            damage_vignette_.radial = 1.0f;
            damage_vignette_.radial_frame = rf::frame_count;
            return;
        }
        // The flash arms a radial hit just before the indicator call (0x0047E4E2 then 0x0047E4FC);
        // edges replace it rather than stacking on it.
        if (damage_vignette_.radial_frame == rf::frame_count) {
            damage_vignette_.radial = 0.0f;
        }
        if (mask & 1) {
            damage_vignette_.edges[0] = 1.0f; // front
        }
        if (mask & 2) {
            damage_vignette_.edges[1] = 1.0f; // left
        }
        if (mask & 4) {
            damage_vignette_.edges[2] = 1.0f; // back
        }
        if (mask & 8) {
            damage_vignette_.edges[3] = 1.0f; // right
        }
    }

    bool Renderer::liquid_background_color(rf::Vector3& out) const
    {
        return render_context_->liquid_background_color(out);
    }

    void Renderer::set_sky_room(bool sky_room)
    {
        render_context_->set_sky_room(sky_room);
    }

    void Renderer::set_draw_room_uid(int room_uid)
    {
        render_context_->set_draw_room_uid(room_uid);
    }

    void Renderer::run_damage_vignette_pass()
    {
        // The option can go off mid-decay; the trigger hooks only stop feeding it
        if (g_alpine_game_config.damage_flash != 2) {
            damage_vignette_ = {};
            return;
        }

        // Once per frame: split screen calls screen_flash_render for each player
        if (damage_vignette_decay_frame_ != rf::frame_count) {
            damage_vignette_decay_frame_ = rf::frame_count;
            // Same decay rate and pause behaviour as the stock screen flash (0x004163C0)
            if (!rf::game_paused) {
                const float step = rf::frametime * scenefx_damage_decay_per_sec;
                for (float& edge : damage_vignette_.edges) {
                    edge = std::max(edge - step, 0.0f);
                }
                damage_vignette_.radial = std::max(damage_vignette_.radial - step, 0.0f);
            }
        }

        if (render_target_bm_handle_ != -1 || !damage_vignette_.active()) {
            return;
        }

        SceneFxBufferData data{};
        data.rt_size = {static_cast<float>(rt_width_), static_cast<float>(rt_height_)};
        data.viewport_rect = current_viewport_rect();
        // Overlay only, no liquid flags: the camera fields just have to stay finite
        data.proj_sx = 1.0f;
        data.proj_sy = 1.0f;
        data.near_dist = scenefx_near_dist;
        data.damage_edges = damage_vignette_.edges;
        data.damage = {1.0f, 0.0f, 0.0f, damage_vignette_.radial};
        data.flags = static_cast<float>(scenefx_flag_damage);

        // Drains the batched HUD so the vignette composites on top of it, exactly where the
        // stock flash lands.
        particle_renderer_->flush_batch();
        dyn_geo_renderer_->flush();
        render_context_->set_clip();
        scene_post_pass_->render(context_, nullptr, default_render_target_view_, data);

        render_context_->invalidate_cached_state();
        render_context_->set_render_target(default_render_target_view_, depth_stencil_view_);
        render_context_->set_clip();
    }

    bool Renderer::liquid_post_pass_pending() const
    {
        // Monitors and the rail/IR scanner render to textures before this point
        if (render_target_bm_handle_ != -1 || underwater_fx_level() < 2) {
            return false;
        }
        const LiquidState& liquid = render_context_->liquid_state();
        // The overlay is about the liquid the camera is standing in; a room it can only see into
        // still feeds the fog volumes but must not put a waterline on the screen.
        if (liquid.mode == 0 || !liquid.eye_room_liquid) {
            return false;
        }
        // The near plane reaches near_dist / proj_sy above the eye, so liquid can still cover
        // part of the screen with the eye itself above the surface.
        const float proj_sy = outline_renderer_->scene_projection().scale_y();
        const float near_extent = (proj_sy > 0.0f ? scenefx_near_dist / proj_sy : 0.0f)
            + scenefx_waterline_band;
        return outline_renderer_->scene_eye_pos().y < liquid.surface_y + near_extent;
    }

    void Renderer::run_scene_post_pass()
    {
        if (!liquid_post_pass_pending()) {
            return;
        }

        const LiquidState& liquid = render_context_->liquid_state();

        // rf::gr::eye_* and the context projection are the fpgun's by the time this hook runs
        const Projection& proj = outline_renderer_->scene_projection();
        const rf::Vector3& eye_pos = outline_renderer_->scene_eye_pos();
        const rf::Matrix3& eye_orient = outline_renderer_->scene_eye_orient();
        const float proj_sy = proj.scale_y();

        const bool distort = underwater_fx_level() >= 3 && ensure_postfx_source();

        SceneFxBufferData data{};
        data.rt_size = {static_cast<float>(rt_width_), static_cast<float>(rt_height_)};
        if (distort) {
            // Wrapped hourly: the shader takes time as a float, and an unbounded ms count loses
            // the resolution the wobble needs after a few hours of uptime.
            data.time = static_cast<float>(timer::get_i64(1000) % 3600000) / 1000.0f;
        }
        data.distort_amp = scenefx_distort_amp;
        data.distort_freq = scenefx_distort_freq;
        data.distort_speed = scenefx_distort_speed;
        data.eye_pos = {eye_pos.x, eye_pos.y, eye_pos.z};
        data.surface_y = liquid.surface_y;
        data.cam_right = {eye_orient.rvec.x, eye_orient.rvec.y, eye_orient.rvec.z};
        data.cam_up = {eye_orient.uvec.x, eye_orient.uvec.y, eye_orient.uvec.z};
        data.cam_fwd = {eye_orient.fvec.x, eye_orient.fvec.y, eye_orient.fvec.z};
        data.proj_sx = proj.scale_x();
        data.proj_sy = proj_sy;
        data.near_dist = scenefx_near_dist;

        data.viewport_rect = current_viewport_rect();

        // Replaces the stock pre-HUD rect (skipped at 0x004328FD), so the tint has to use the
        // room's own color and alpha.
        unsigned flags = scenefx_flag_liquid_tint | scenefx_flag_liquid_vignette;
        data.tint = {
            liquid.blended_color.x,
            liquid.blended_color.y,
            liquid.blended_color.z,
            liquid.blended_alpha,
        };
        data.vignette = {
            liquid.blended_color.x * scenefx_vignette_darken,
            liquid.blended_color.y * scenefx_vignette_darken,
            liquid.blended_color.z * scenefx_vignette_darken,
            scenefx_vignette_strength,
        };
        if (distort) {
            flags |= scenefx_flag_distort;
        }
        data.flags = static_cast<float>(flags);

        // Both modes draw over the finished scene, so drain pending 2D geometry first
        particle_renderer_->flush_batch();
        dyn_geo_renderer_->flush();
        render_context_->set_clip();

        if (distort) {
            copy_scene_to_postfx_source();
            scene_post_pass_->render(context_, postfx_source_srv_, default_render_target_view_, data);
        }
        else {
            scene_post_pass_->render(context_, nullptr, default_render_target_view_, data);
        }

        liquid_tint_drawn_frame_ = rf::frame_count;

        render_context_->invalidate_cached_state();
        render_context_->set_render_target(default_render_target_view_, depth_stencil_view_);
        render_context_->set_clip();
    }

    void Renderer::run_scope_glass_pass()
    {
        if (g_alpine_game_config.scope_glass < 1 || render_target_bm_handle_ != -1 || !ensure_postfx_source()) {
            return;
        }

        const ScopeGlassTier& tier = g_alpine_game_config.scope_glass >= 2
            ? scenefx_scope_glass_heavy
            : scenefx_scope_glass_light;

        SceneFxBufferData data{};
        data.rt_size = {static_cast<float>(rt_width_), static_cast<float>(rt_height_)};
        data.flags = static_cast<float>(scenefx_flag_scope_glass);
        data.viewport_rect = current_viewport_rect();
        data.scope_glass = {tier.distortion, tier.rim_distortion, tier.dispersion, tier.vignette};
        data.scope_rim = {tier.rim_start, tier.rim_end, tier.vignette_start, tier.fringe};

        // Runs before the stock scope ring and reticle are drawn, so they stay sharp on top of the lens
        flush_outlines_before_2d();
        particle_renderer_->flush_batch();
        dyn_geo_renderer_->flush();
        render_context_->set_clip();

        copy_scene_to_postfx_source();
        scene_post_pass_->render(context_, postfx_source_srv_, default_render_target_view_, data);

        render_context_->invalidate_cached_state();
        render_context_->set_render_target(default_render_target_view_, depth_stencil_view_);
        render_context_->set_clip();
    }

    void Renderer::clear_solid_cache()
    {
        solid_renderer_->clear_cache();
    }

    void Renderer::release_detail_room_cache(rf::GRoom* room)
    {
        solid_renderer_->release_detail_room_cache(room);
    }

    void Renderer::reset_solid_cache_after_boolean()
    {
        solid_renderer_->reset_cache_after_boolean();
    }

    void Renderer::release_terrain_gpu()
    {
        solid_renderer_->release_terrain_gpu();
        decoration_renderer_->release();
    }

    void Renderer::build_liquid_volume_mask()
    {
        render_context_->rebuild_liquid_volume_mask();
    }

    bool Renderer::upload_af_lightmap_atlas(const alpine_lightmap::ReadResult& section,
                                            const std::vector<std::uint8_t>& blocks)
    {
        return af_lightmap_renderer_->upload(section, blocks);
    }

    void Renderer::release_af_lightmap_atlas()
    {
        af_lightmap_renderer_->release();
    }

    bool Renderer::af_lightmap_atlas_live() const
    {
        return af_lightmap_renderer_->live();
    }

    void Renderer::set_mesh_probe_room(const rf::MeshRenderParams& params, const rf::Vector3& mesh_pos)
    {
        // First person meshes are not drawn as part of a room
        if (params.flags & rf::MRF_FIRST_PERSON) {
            const rf::GRoom* const room = engine::camera_room();
            render_context_->set_probe_room(room ? room->uid : -1, rf::gr::eye_pos);
            return;
        }
        render_context_->set_probe_room(object_room_uid_, object_pos_ ? *object_pos_ : mesh_pos);
    }

    void Renderer::render_v3d_vif(rf::VifLodMesh *lod_mesh, int lod_index, const rf::Vector3& pos, const rf::Matrix3& orient, const rf::MeshRenderParams& params, PointLights point_lights, bool skip_ambient_cache)
    {
        particle_renderer_->flush_batch();
        dyn_geo_renderer_->flush();
        render_context_->set_draw_room_uid(object_room_uid_);
        set_mesh_probe_room(params, pos);
        mesh_renderer_->render_v3d_vif(lod_mesh, lod_index, pos, orient, params, point_lights, skip_ambient_cache);

        // Skip outline queuing when rendering to a texture (e.g. rail gun scanner).
        if (render_target_bm_handle_ != -1) {
            return;
        }

        // Vehicle and turret hulls are static meshes, claimed by the rendering entity handle. A claimed draw must
        // return before the weapon-mesh inheritance below, which would paint a character's outline on it.
        if (outline_renderer_->maybe_queue_static_outline(lod_mesh, lod_index, pos, orient)) {
            return;
        }

        // Queue outline for third-person weapon meshes.
        // The game renders weapon meshes (MRF_CUSTOM_AMBIENT_COLOR) immediately after
        // the owning character mesh, so current_character_outline tracks the association.
        if ((params.flags & rf::MeshRenderFlags::MRF_CUSTOM_AMBIENT_COLOR) &&
            !(params.flags & rf::MeshRenderFlags::MRF_FIRST_PERSON)) {
            if (auto* info = outline_renderer_->current_character_outline()) {
                QueuedV3dOutline entry{};
                entry.lod_mesh = lod_mesh;
                entry.lod_index = lod_index;
                entry.pos = pos;
                entry.orient = orient;
                entry.info = *info;
                outline_renderer_->queue_v3d(std::move(entry));
            }
        }

        outline_renderer_->maybe_queue_bag_outline(lod_mesh, lod_index, pos, orient);
    }

    void Renderer::render_vfx(rf::VfxSfxoRenderObj* obj, float frame, PointLights point_lights)
    {
        // Keep ordering against gr_poly-drawn geometry (billboard vfx chunks, particles)
        particle_renderer_->flush_batch();
        dyn_geo_renderer_->flush();
        render_context_->set_draw_room_uid(object_room_uid_);
        vfx_renderer_->render(obj, frame, point_lights);
    }

    void Renderer::render_character_vif(rf::VifLodMesh *lod_mesh, int lod_index, const rf::Vector3& pos, const rf::Matrix3& orient, const rf::CharacterInstance *ci, const rf::MeshRenderParams& params, PointLights point_lights, bool skip_ambient_cache)
    {
        particle_renderer_->flush_batch();
        dyn_geo_renderer_->flush();
        render_context_->set_draw_room_uid(object_room_uid_);
        set_mesh_probe_room(params, pos);
        mesh_renderer_->render_character_vif(lod_mesh, lod_index, pos, orient, ci, params, point_lights, skip_ambient_cache);

        // Skip outline queuing when rendering to a texture (e.g. rail gun scanner).
        // Outlines use the main depth/stencil buffer and should only render to the back buffer.
        if (render_target_bm_handle_ != -1) {
            return;
        }

        // Queue outline if this character needs one, and track for weapon meshes
        if (auto* info = outline_renderer_->lookup(ci)) {
            outline_renderer_->set_current_character_outline(info);

            QueuedOutline entry{};
            entry.lod_mesh = lod_mesh;
            entry.lod_index = lod_index;
            entry.pos = pos;
            entry.orient = orient;
            entry.ci = ci;
            entry.info = *info;
            outline_renderer_->queue(std::move(entry));
        }
        else {
            outline_renderer_->set_current_character_outline(nullptr);
        }
    }

    void Renderer::clear_vif_cache(rf::VifLodMesh *lod_mesh)
    {
        mesh_renderer_->clear_vif_cache(lod_mesh);
    }

    void Renderer::fog_set()
    {
        particle_renderer_->flush_batch();
        dyn_geo_renderer_->flush();
        render_context_->fog_set();
    }

    void Renderer::page_in_v3d_mesh(rf::VifLodMesh* lod_mesh, rf::MeshMaterial* materials, int num_materials)
    {
        mesh_renderer_->page_in_v3d_mesh(lod_mesh, materials, num_materials);
    }

    void Renderer::page_in_character_mesh(rf::VifLodMesh* lod_mesh)
    {
        mesh_renderer_->page_in_character_mesh(lod_mesh);
    }

    void Renderer::page_in_solid(rf::GSolid* solid)
    {
        solid_renderer_->page_in_solid(solid);
    }

    void Renderer::page_in_movable_solid(rf::GSolid* solid)
    {
        solid_renderer_->page_in_movable_solid(solid);
    }

    void Renderer::flush_caches()
    {
        mesh_renderer_->flush_caches();
        vfx_renderer_->clear_cache();
        // Runs from level_page_out_injection, so it doubles as the level-change reset
        damage_vignette_ = {};
    }

    void Renderer::reset_static_vertex_color_tracking()
    {
        mesh_renderer_->reset_static_vertex_color_tracking();
    }

    void Renderer::flush_scene_outlines()
    {
        // In the order a frame reaches them, so an outline queued by its draw is not drawn again as a culled one.
        flush_outlines_before_2d();
        outline_renderer_->flush_forced_xray(*mesh_renderer_);
    }

    void Renderer::clear_mesh_lights()
    {
        render_context_->update_lights(PointLights::none);
        render_context_->clear_mesh_bounds();
    }

    void Renderer::set_mesh_bounds(const rf::Vector3& center, float radius)
    {
        render_context_->set_mesh_bounds(center, radius);
    }

    float Renderer::z_far() const
    {
        return render_context_->projection().z_far();
    }

    bool Renderer::supports_exclusive_fullscreen() const
    {
        // ALLOW_TEARING and FRAME_LATENCY_WAITABLE_OBJECT are both incompatible with
        // exclusive fullscreen swap chains. If either flag is set, SetFullscreenState(TRUE)
        // may fail. Callers should check this before initiating a fullscreen transition.
        constexpr UINT incompatible = DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING |
                                      DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT;
        return (swap_chain_flags_ & incompatible) == 0;
    }

    void Renderer::set_pow2_tex_active(bool active)
    {
        bool was_active = render_context_->is_pow2_tex_active();
        render_context_->set_pow2_tex_active(active);

        // When transitioning from p2t to non-p2t, evict only pow2-padded textures
        // so they are reloaded at native dimensions. Non-padded textures (fonts,
        // user bitmaps, already-pow2 textures) are preserved.
        if (was_active && !active) {
            texture_manager_->flush_pow2_padded_textures();
        }
    }
}
