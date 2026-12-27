#include <cassert>
#include <algorithm>
#include <functional>
#include <vector>
#include <patch_common/FunHook.h>
#include <patch_common/CodeInjection.h>
#include <patch_common/AsmWriter.h>
#include <xlog/xlog.h>
#include <cstring>
#include <common/utils/string-utils.h>
#include <common/bitmap/formats.h>
#include <common/bitmap/tga.h>
#include <common/scope_guard.h>
#include "../graphics/gr.h"
#include "../hud/minimap.h"
#include "../rf/file/file.h"
#include "../misc/vpackfile.h"
#include "atx.h"
#include "dds.h"
#include "stb_image_loader.h"
#include "bmpman.h"

size_t bm_calculate_total_bytes(int w, int h, rf::bm::Format format)
{
    return bm_calculate_pitch(w, format) * bm_calculate_rows(h, format);
}

// Everything bm_read_header_hook can resolve a texture from, in its own precedence order.
static constexpr const char* g_texture_extensions[] = {
    ".atx", ".dds", ".png", ".jpg", ".jpeg", ".vbm", ".tga", ".pcx", ".vaf", ".m2v",
};

std::string_view bm_strip_texture_ext(std::string_view filename)
{
    for (const char* ext : g_texture_extensions) {
        if (string_iends_with(filename, ext)) {
            return filename.substr(0, filename.size() - std::strlen(ext));
        }
    }
    return filename;
}

std::string bm_resolve_supersede_filename(const char* filename)
{
    std::string base{bm_strip_texture_ext(filename)};
    for (const char* ext : {".atx", ".dds", ".png", ".jpg", ".jpeg"}) {
        auto candidate = base + ext;
        if (vpackfile_supercede_allowed(filename, candidate.c_str())) {
            return candidate;
        }
    }
    return filename;
}

// Applies the stock TGA pixel loaders' (0x0055A6D0, 0x0055ABF0) checks up front, because bm_lock
// allocates the pixel buffer from the header dimensions before those loaders reject the file.
static bool tga_header_loadable(const char* filename, int path_id)
{
    rf::File file;
    if (file.open(filename, rf::File::mode_read, path_id) != 0) {
        return true;
    }
    uint8_t hdr[tga_header_size];
    const int bytes_read = file.read(hdr, sizeof(hdr));
    file.close();
    return bytes_read == sizeof(hdr) && tga_header_supported(hdr);
}

FunHook<rf::bm::Type(const char*, int*, int*, rf::bm::Format*, int*, int*, int*, int*, int*, int*, int)>
bm_read_header_hook{
    0x0050FCB0,
    [](const char* filename, int* width_out, int* height_out, rf::bm::Format *pixel_fmt_out, int *num_levels_out,
    int *num_levels_external_mips_out, int *num_frames_out, int *fps_out, int *total_bytes_m2v_out,
    int *vbm_ver_out, int a11) {

        *num_levels_external_mips_out = 1;
        *num_levels_out = 1;
        *fps_out = 0;
        *num_frames_out = 1;
        *total_bytes_m2v_out = -1;
        *vbm_ver_out = 1;

        std::string filename_without_ext{bm_strip_texture_ext(filename)};

        // ATX supercedes DDS, PNG, JPG, VBM, and TGA. Each candidate sibling is gated by
        // vpackfile_supercede_allowed so user_maps content can't override stock when the
        // "allow overwrite game files" toggle is off — same policy that already gates
        // same-name overrides for every other asset type.
        if (!atx_is_loading_child()) {
            auto atx_filename = filename_without_ext + ".atx";
            if (vpackfile_supercede_allowed(filename, atx_filename.c_str())) {
                rf::File atx_file;
                if (atx_file.open(atx_filename.c_str()) == 0) {
                    atx_file.close();
                    xlog::trace("Loading ATX {} (resolved from {})", atx_filename, filename);
                    auto bm_type = read_atx_header(atx_filename.c_str(), width_out, height_out,
                        pixel_fmt_out, num_levels_out, num_levels_external_mips_out, num_frames_out);
                    if (bm_type != rf::bm::TYPE_NONE) {
                        return bm_type;
                    }
                }
            }
        }

        // DDS supercedes PNG, JPG, VBM, and TGA
        {
            auto dds_filename = filename_without_ext + ".dds";
            if (vpackfile_supercede_allowed(filename, dds_filename.c_str())) {
                rf::File dds_file;
                if (dds_file.open(dds_filename.c_str()) == 0) {
                    xlog::trace("Loading {}", dds_filename);
                    auto bm_type = read_dds_header(dds_file, width_out, height_out, pixel_fmt_out, num_levels_out);
                    if (bm_type != rf::bm::TYPE_NONE) {
                        return bm_type;
                    }
                }
            }
        }

        // PNG/JPG supercedes VBM and TGA
        {
            auto bm_type = read_stb_header(filename, width_out, height_out, pixel_fmt_out, num_levels_out,
                num_levels_external_mips_out);
            if (bm_type != rf::bm::TYPE_NONE) {
                xlog::trace("Loading PNG/JPG sibling for '{}'", filename);
                return bm_type;
            }
        }

        // Avoid a fatal error for non-stock texture formats in headless mode
        if (rf::bm::get_type_from_filename(filename) == rf::bm::TYPE_NONE) {
            if (!is_known_missing_stock_asset(filename)) {
                xlog::warn("Failed to load bitmap header for '{}'", string_escape_control_chars(filename));
            }
            return rf::bm::TYPE_NONE;
        }

        // Precedence chain: ATX > DDS > PNG/JPG > VBM > TGA.
        xlog::trace("Loading bitmap header for '{}'", filename);
        auto bm_type = bm_read_header_hook.call_target(filename, width_out, height_out, pixel_fmt_out, num_levels_out,
            num_levels_external_mips_out, num_frames_out, fps_out, total_bytes_m2v_out, vbm_ver_out, a11);
        xlog::trace("Bitmap header for '{}': type {} size {}x{} pixel_fmt {} levels {} frames {}",
            filename, bm_type, *width_out, *height_out, *pixel_fmt_out, *num_levels_out, *num_frames_out);

        if (bm_type == rf::bm::TYPE_TGA && !tga_header_loadable(filename, a11)) {
            bm_type = rf::bm::TYPE_NONE;
        }

        // Sanity checks
        // Prevents heap corruption when width = 0 or height = 0
        if (*width_out <= 0 || *height_out <= 0 || *pixel_fmt_out == rf::bm::FORMAT_NONE || *num_levels_out < 1 || *num_frames_out < 1) {
            bm_type = rf::bm::TYPE_NONE;
        }

        if (bm_type == rf::bm::TYPE_NONE && !is_known_missing_stock_asset(filename)) {
            xlog::warn("Failed to load bitmap header for '{}'", string_escape_control_chars(filename));
        }

        return bm_type;
    },
};

FunHook<rf::bm::Format(int, void**, void**)> bm_lock_hook{
    0x00510780,
    [](int bmh, void** pixels_out, void** palette_out) {
        auto& bm_entry = rf::bm::bitmaps[rf::bm::get_cache_slot(bmh)];
        if (bm_entry.bm_type == rf::bm::TYPE_DDS) {
            lock_dds_bitmap(bm_entry);
            *pixels_out = bm_entry.locked_data;
            *palette_out = bm_entry.locked_palette;
            // If the load failed, locked_data is left null, report FORMAT_NONE so the
            // caller doesn't dereference null with a "valid" format code.
            return bm_entry.locked_data ? bm_entry.format : rf::bm::FORMAT_NONE;
        }
        if (bm_entry.bm_type == rf::bm::TYPE_STB) {
            lock_stb_bitmap(bm_entry);
            *pixels_out = bm_entry.locked_data;
            *palette_out = bm_entry.locked_palette;
            return bm_entry.locked_data ? bm_entry.format : rf::bm::FORMAT_NONE;
        }
        if (bm_entry.bm_type == rf::bm::TYPE_ATX) {
            return lock_atx_bitmap(bm_entry, pixels_out, palette_out);
        }
        // Lock a TGA with the mip chain it was loaded with: the flag gating generated levels is clear outside levels.
        const bool saved_level_mipmaps = rf::bm::level_mipmaps_enabled;
        if (bm_entry.bm_type == rf::bm::TYPE_TGA && bm_entry.orig_num_levels > bm_entry.num_levels_in_ext_files) {
            rf::bm::level_mipmaps_enabled = true;
        }
        auto pixel_fmt = bm_lock_hook.call_target(bmh, pixels_out, palette_out);
        rf::bm::level_mipmaps_enabled = saved_level_mipmaps;
        if (pixel_fmt == rf::bm::FORMAT_NONE) {
            *pixels_out = nullptr;
            *palette_out = nullptr;
            xlog::warn("bm_lock failed");
        }
        return pixel_fmt;
    },
};

FunHook<void(int, int)> bm_set_resolution_level_hook{
    0x0050EF80,
    [](int bm_handle, int level) {
        if (level != 0) {
            const auto& entry = rf::bm::bitmaps[rf::bm::handle_to_index(bm_handle)];
            // An ATX's pixels are always full size. The minimap's DDS carries mips, so unlike single-level HUD
            // bitmaps it would follow the setting.
            if (entry.bm_type == rf::bm::TYPE_ATX
                || minimap_is_level_bitmap({entry.name, strnlen(entry.name, sizeof(entry.name))})) {
                level = 0;
            }
        }
        bm_set_resolution_level_hook.call_target(bm_handle, level);
    },
};

FunHook<bool(int)> bm_has_alpha_hook{
    0x00510710,
    [](int bm_handle) {
        auto format = rf::bm::get_format(bm_handle);
        switch (format) {
            case rf::bm::FORMAT_4444_ARGB:
            case rf::bm::FORMAT_1555_ARGB:
            case rf::bm::FORMAT_8888_ARGB:
            case rf::bm::FORMAT_DXT1:
            case rf::bm::FORMAT_DXT2:
            case rf::bm::FORMAT_DXT3:
            case rf::bm::FORMAT_DXT4:
            case rf::bm::FORMAT_DXT5:
                return true;
            default:
                return false;
        }
    },
};

// Hooked above the cached material getter (0x00511780), whose zero means unknown and so can't carry "default"
FunHook<int(int)> bm_get_surface_material_hook{
    0x00468700,
    [](int bmh) -> int {
        if (bmh >= 0) {
            auto& bm_entry = rf::bm::bitmaps[rf::bm::get_cache_slot(bmh)];
            if (bm_entry.bm_type == rf::bm::TYPE_ATX) {
                if (auto over = atx_material_override(bm_entry)) {
                    return *over;
                }
            }
        }
        return bm_get_surface_material_hook.call_target(bmh);
    },
};

FunHook<void(int)> bm_unlock_hook{
    0x00511700,
    [](int bmh) {
        auto& bm_entry = rf::bm::bitmaps[rf::bm::get_cache_slot(bmh)];
        if (bm_entry.bm_type == rf::bm::TYPE_ATX) {
            unlock_atx_bitmap(bm_entry);
            return;
        }
        bm_unlock_hook.call_target(bmh);
    },
};

FunHook<void(int)> bm_free_entry_hook{
    0x0050F240,
    [](int bm_index) {
        // Avoid a crash when exiting the game and attempting to free bitmaps already freed.
        if (!rf::bm::bitmaps) {
            return;
        }
        auto& bm_entry = rf::bm::bitmaps[bm_index];
        if (bm_entry.bm_type == rf::bm::TYPE_ATX) {
            atx_free(bm_entry);
        }
        bm_entry.dynamic = false;
        bm_entry.user_mipmap = false;

        if (!bm_entry.prev || !bm_entry.next) {
            return;
        }
        bm_free_entry_hook.call_target(bm_index);
    },
};

// Fix greyscale TGA files (image types 3 and 11) not loading.
// The pixel-loading dispatch only handles types 1/2 (uncompressed) and 9/10 (RLE);
// the validation accepts types 3/11 but they fall through the dispatch with no pixel
// copy performed. Additionally, 8-bit greyscale is classified as FORMAT_8_PALETTED
// but the loader never generates a palette for it.
// Also fails the load when the colormap the loader is about to copy does not fit the palette.
CodeInjection tga_greyscale_fix{
    0x0055A95E,
    [](auto& regs) {
        if (addr_as_ref<uint8_t>(regs.esp + 0x1d)
            && !tga_colormap_fits(addr_as_ref<void*>(regs.esp + 0x36c), regs.si)) {
            regs.eip = 0x0055A980;
            return;
        }
        uint8_t image_type = regs.bl;
        if (image_type != 3 && image_type != 11) {
            return;
        }
        if (addr_as_ref<uint8_t>(regs.esp + 0x2e) != 8) {
            return;
        }
        auto* palette = addr_as_ref<uint8_t*>(regs.esp + 0x36c);
        if (palette) {
            for (int i = 0; i < 256; ++i) {
                palette[i * 3] = palette[i * 3 + 1] = palette[i * 3 + 2] =
                    static_cast<uint8_t>(i);
            }
        }
        regs.bl = static_cast<int8_t>((image_type == 3) ? 2 : 10);
    },
};

CodeInjection tga_greyscale_fix_mipmap{
    0x0055AEAE,
    [](auto& regs) {
        if (addr_as_ref<uint8_t>(regs.esp + 0x2d)
            && !tga_colormap_fits(addr_as_ref<void*>(regs.esp + 0x37c), regs.si)) {
            regs.eip = 0x0055AED0;
            return;
        }
        uint8_t image_type = regs.bl;
        if (image_type != 3 && image_type != 11) {
            return;
        }
        if (addr_as_ref<uint8_t>(regs.esp + 0x3e) != 8) {
            return;
        }
        auto* palette = addr_as_ref<uint8_t*>(regs.esp + 0x37c);
        if (palette) {
            for (int i = 0; i < 256; ++i) {
                palette[i * 3] = palette[i * 3 + 1] = palette[i * 3 + 2] =
                    static_cast<uint8_t>(i);
            }
        }
        regs.bl = static_cast<int8_t>((image_type == 3) ? 2 : 10);
        // The colormap path reloads the image type from here (0x0055AF4B)
        addr_as_ref<uint8_t>(regs.esp + 0x2e) = static_cast<uint8_t>(regs.bl);
    },
};

// Replaces the stock row decode, which trusts the header dimensions and RLE packet lengths.
// Runs right after the file body is read: EDI = buffer, ESI = requested size, EAX = bytes read.
template<typename Regs>
static void tga_decode(Regs& regs, int width, int height, uint8_t bpp, uint8_t descriptor)
{
    const int bytes_read = regs.eax;
    const int requested = regs.esi;
    const uint8_t* src = regs.edi;
    const auto src_size = static_cast<std::size_t>(std::clamp(bytes_read, 0, std::max(requested, 0)));
    tga_decode_pixels(addr_as_ref<uint8_t*>(regs.esp + 0x36c), src, src_size, width, height, bpp >> 3,
        regs.bl, (descriptor & tga_descriptor_top_down) != 0);
}

CodeInjection tga_decode_fix{
    0x0055AA67,
    [](auto& regs) {
        tga_decode(regs, addr_as_ref<int16_t>(regs.esp + 0x2e), addr_as_ref<int16_t>(regs.esp + 0x30),
            addr_as_ref<uint8_t>(regs.esp + 0x32), addr_as_ref<uint8_t>(regs.esp + 0x33));
        regs.eip = 0x0055AB9C;
    },
    // no trampoline: cannot be relocated; the handler always sets eip
    false,
};

CodeInjection tga_decode_fix_mipmap{
    0x0055AFBC,
    [](auto& regs) {
        tga_decode(regs, addr_as_ref<int>(regs.esp + 0x1c), addr_as_ref<int>(regs.esp + 0x14),
            addr_as_ref<uint8_t>(regs.esp + 0x3e), addr_as_ref<uint8_t>(regs.esp + 0x3f));
        regs.eip = 0x0055B0CA;
    },
    // no trampoline: the handler always sets eip
    false,
};

CodeInjection load_tga_alloc_fail_fix{
    0x0051095D,
    [](auto& regs) {
        if (regs.eax == 0) {
            regs.esp += 4;
            unsigned bpp = regs.esi;
            auto num_total_pixels = addr_as_ref<size_t>(regs.ebp + 0x30);
            auto num_bytes = num_total_pixels * bpp;
            xlog::warn("Failed to allocate buffer for a bitmap: {} bytes!", num_bytes);
            regs.eip = 0x00510944;
        }
    },
};

const rf::bm::BitmapEntry* bm_find_entry(int bm_handle)
{
    if (bm_handle < 0 || !rf::bm::bitmaps) {
        return nullptr;
    }
    const int slot = rf::bm::handle_to_index(bm_handle);
    if (slot < 0 || slot >= rf::bm::num_cache_slots || rf::bm::bitmaps[slot].handle != bm_handle) {
        return nullptr;
    }
    return &rf::bm::bitmaps[slot];
}

void bm_set_dynamic(int bm_handle, bool dynamic)
{
    int bm_index = rf::bm::get_cache_slot(bm_handle);
    rf::bm::bitmaps[bm_index].dynamic = dynamic;
}

bool bm_is_dynamic(int bm_handle)
{
    int bm_index = rf::bm::get_cache_slot(bm_handle);
    return rf::bm::bitmaps[bm_index].dynamic;
}

void bm_set_user_mipmap(int bm_handle, bool mipmap)
{
    int bm_index = rf::bm::get_cache_slot(bm_handle);
    if (rf::bm::bitmaps[bm_index].user_mipmap != mipmap) {
        rf::bm::bitmaps[bm_index].user_mipmap = mipmap;
        rf::gr::mark_texture_dirty(bm_handle);
    }
}

bool bm_has_auto_mips(int bm_handle)
{
    const auto& bm_entry = rf::bm::bitmaps[rf::bm::get_cache_slot(bm_handle)];
    if (bm_entry.bm_type == rf::bm::TYPE_STB || bm_entry.bm_type == rf::bm::TYPE_ATX) {
        return bm_entry.num_levels_in_ext_files == 0;
    }
    return bm_entry.user_mipmap;
}

int bm_stb_external_levels()
{
    return rf::bm::level_mipmaps_enabled ? 0 : 1;
}

void bm_change_format(int bm_handle, rf::bm::Format format)
{
    int bm_idx = rf::bm::get_cache_slot(bm_handle);
    auto& bm = rf::bm::bitmaps[bm_idx];
    assert(bm.bm_type == rf::bm::TYPE_USER);
    if (bm.format != format) {
        rf::gr::mark_texture_dirty(bm_handle);
        bm.format = format;
    }
}

// Uncompressed, non-paletted formats bm_bytes_per_pixel and bm_convert_format agree on.
static bool bm_is_blit_format(rf::bm::Format f)
{
    switch (f) {
        case rf::bm::FORMAT_8888_ARGB:
        case rf::bm::FORMAT_888_RGB:
        case rf::bm::FORMAT_565_RGB:
        case rf::bm::FORMAT_1555_ARGB:
        case rf::bm::FORMAT_4444_ARGB:
        case rf::bm::FORMAT_8_ALPHA:
            return true;
        default:
            return false;
    }
}

static bool bm_clip_copy_rect(const rf::gr::LockInfo& dst_lock, int& dst_x, int& dst_y,
                              const rf::gr::LockInfo& src_lock, int& src_x, int& src_y, int& w, int& h)
{
    if (!dst_lock.data || !src_lock.data || dst_lock.bm_handle == src_lock.bm_handle
        || !bm_is_blit_format(dst_lock.format) || !bm_is_blit_format(src_lock.format) || w <= 0 || h <= 0) {
        return false;
    }

    int64_t sx = src_x;
    int64_t sy = src_y;
    int64_t dx = dst_x;
    int64_t dy = dst_y;
    int64_t cw = w;
    int64_t ch = h;
    const int64_t src_w = src_lock.w;
    const int64_t src_h = src_lock.h;
    const int64_t dst_w = dst_lock.w;
    const int64_t dst_h = dst_lock.h;

    if (sx < 0) {
        const int64_t shift = -sx;
        cw -= shift;
        dx += shift;
        sx = 0;
    }
    if (dx < 0) {
        const int64_t shift = -dx;
        cw -= shift;
        sx += shift;
        dx = 0;
    }
    if (sy < 0) {
        const int64_t shift = -sy;
        ch -= shift;
        dy += shift;
        sy = 0;
    }
    if (dy < 0) {
        const int64_t shift = -dy;
        ch -= shift;
        sy += shift;
        dy = 0;
    }

    cw = std::min({cw, src_w - sx, dst_w - dx});
    ch = std::min({ch, src_h - sy, dst_h - dy});

    if (cw <= 0 || ch <= 0) {
        return false;
    }

    src_x = static_cast<int>(sx);
    src_y = static_cast<int>(sy);
    dst_x = static_cast<int>(dx);
    dst_y = static_cast<int>(dy);
    w = static_cast<int>(cw);
    h = static_cast<int>(ch);
    return true;
}

bool bm_blend_pixels(const rf::gr::LockInfo& dst_lock, int dst_x, int dst_y, const rf::gr::LockInfo& src_lock,
                     int src_x, int src_y, int w, int h)
{
    if (!bm_clip_copy_rect(dst_lock, dst_x, dst_y, src_lock, src_x, src_y, w, h)) {
        return false;
    }

    const uint8_t* src_ptr = src_lock.data + (src_x * bm_bytes_per_pixel(src_lock.format))
        + (src_y * src_lock.stride_in_bytes);
    uint8_t* dst_ptr = dst_lock.data + (dst_x * bm_bytes_per_pixel(dst_lock.format))
        + (dst_y * dst_lock.stride_in_bytes);

    std::vector<uint32_t> scratch_src(static_cast<size_t>(w));
    std::vector<uint32_t> scratch_dst(static_cast<size_t>(w));

    for (int y = 0; y < h; ++y) {
        if (!bm_convert_format(scratch_src.data(), rf::bm::FORMAT_8888_ARGB, src_ptr, src_lock.format, w, 1, w * 4,
                               src_lock.stride_in_bytes, nullptr)) {
            return false;
        }
        if (!bm_convert_format(scratch_dst.data(), rf::bm::FORMAT_8888_ARGB, dst_ptr, dst_lock.format, w, 1, w * 4,
                               dst_lock.stride_in_bytes, nullptr)) {
            return false;
        }

        for (size_t i = 0; i < scratch_src.size(); ++i) {
            const uint32_t s = scratch_src[i];
            const int sa = static_cast<int>((s >> 24) & 0xFF);
            const uint32_t d = scratch_dst[i];
            const int da = static_cast<int>((d >> 24) & 0xFF);
            if (sa == 0) {
                if (da == 0) {
                    scratch_dst[i] = s & 0x00FFFFFFu;
                }
                continue;
            }
            const int da_weighted = da * (255 - sa) / 255;
            const int out_a = sa + da_weighted;
            uint32_t out = static_cast<uint32_t>(out_a) << 24;
            for (int shift = 16; shift >= 0; shift -= 8) {
                const int sc = static_cast<int>((s >> shift) & 0xFF);
                const int dc = static_cast<int>((d >> shift) & 0xFF);
                const int oc = (sc * sa + dc * da_weighted) / out_a;
                out |= static_cast<uint32_t>(oc) << shift;
            }
            scratch_dst[i] = out;
        }

        if (!bm_convert_format(dst_ptr, dst_lock.format, scratch_dst.data(), rf::bm::FORMAT_8888_ARGB, w, 1,
                               dst_lock.stride_in_bytes, w * 4, nullptr)) {
            return false;
        }

        src_ptr += src_lock.stride_in_bytes;
        dst_ptr += dst_lock.stride_in_bytes;
    }

    return true;
}

bool bm_fill(int bm_handle, uint32_t argb)
{
    rf::gr::LockInfo lock{};
    if (!rf::gr::lock(bm_handle, 0, &lock, rf::gr::LOCK_READ_ONLY_WRITE)) {
        return false;
    }

    ScopeGuard lock_guard{[&] { rf::gr::unlock(&lock); }};

    if (!bm_is_blit_format(lock.format) || lock.w <= 0 || lock.h <= 0) {
        return false;
    }

    // Source pitch 0 makes every destination row read the same scratch row.
    std::vector<uint32_t> row(static_cast<size_t>(lock.w), argb);
    return bm_convert_format(lock.data, lock.format, row.data(), rf::bm::FORMAT_8888_ARGB,
                             lock.w, lock.h, lock.stride_in_bytes, 0, nullptr);
}

bool bm_write_argb(int bm_handle, const void* argb, int w, int h, int pitch)
{
    if (w <= 0 || h <= 0) {
        return false;
    }
    rf::gr::LockInfo lock{};
    if (!rf::gr::lock(bm_handle, 0, &lock, rf::gr::LOCK_WRITE_ONLY)) {
        return false;
    }

    ScopeGuard lock_guard{[&] { rf::gr::unlock(&lock); }};

    // A legacy texture can be padded past the bitmap, which is fine; a smaller one would overrun.
    if (!bm_is_blit_format(lock.format) || lock.w < w || lock.h < h) {
        return false;
    }
    return bm_convert_format(lock.data, lock.format, argb, rf::bm::FORMAT_8888_ARGB, w, h,
                             lock.stride_in_bytes, pitch, nullptr);
}

static bool bm_fill_procedural(int bm_handle, const std::function<uint32_t(int x, int y)>& argb_at)
{
    rf::gr::LockInfo lock{};
    if (!rf::gr::lock(bm_handle, 0, &lock, rf::gr::LOCK_READ_ONLY_WRITE)) {
        return false;
    }

    ScopeGuard lock_guard{[&] { rf::gr::unlock(&lock); }};

    if (!bm_is_blit_format(lock.format) || lock.w <= 0 || lock.h <= 0) {
        return false;
    }

    std::vector<uint32_t> row(static_cast<size_t>(lock.w));
    for (int y = 0; y < lock.h; ++y) {
        for (int x = 0; x < lock.w; ++x) {
            row[static_cast<size_t>(x)] = argb_at(x, y);
        }
        if (!bm_convert_format(lock.data + y * lock.stride_in_bytes, lock.format, row.data(),
                               rf::bm::FORMAT_8888_ARGB, lock.w, 1, lock.stride_in_bytes, 0, nullptr)) {
            return false;
        }
    }
    return true;
}

int bm_create_procedural(int w, int h, const std::function<uint32_t(int x, int y)>& argb_at)
{
    const int bm = rf::bm::create(rf::bm::FORMAT_8888_ARGB, w, h);
    if (bm == -1) {
        return -1;
    }
    if (!bm_fill_procedural(bm, argb_at)) {
        rf::gr::mark_texture_dirty(bm);
        rf::bm::release(bm);
        return -1;
    }
    rf::bm::texture_add_ref(bm);
    return bm;
}

void bm_apply_patch()
{
    bm_read_header_hook.install();
    bm_lock_hook.install();
    bm_unlock_hook.install();
    bm_set_resolution_level_hook.install();
    bm_get_surface_material_hook.install();
    bm_has_alpha_hook.install();
    bm_free_entry_hook.install();

    // Fix greyscale TGA files not loading (types 3 and 11) and validate TGA colormaps
    tga_greyscale_fix.install();
    tga_greyscale_fix_mipmap.install();

    // Improve TGA pixel data validation
    tga_decode_fix.install();
    tga_decode_fix_mipmap.install();

    // Fix crash when loading very big TGA files
    load_tga_alloc_fail_fix.install();

    // Enable mip-mapping for textures bigger than 256x256 in bm_read_header
    AsmWriter(0x0050FEDA, 0x0050FEE9).nop();
}
