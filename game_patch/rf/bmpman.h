#pragma once

#include <cstddef>
#include <patch_common/MemUtils.h>
#include "os/vtypes.h"

namespace rf::bm
{
    enum Format
    {
        // All formats are listed from left to right, most-significant bit to least-significant bit as in D3DFORMAT
        FORMAT_NONE = 0x0,
        FORMAT_8_PALETTED = 0x1,
        FORMAT_8_ALPHA = 0x2,
        FORMAT_565_RGB = 0x3,
        FORMAT_4444_ARGB = 0x4,
        FORMAT_1555_ARGB = 0x5,
        FORMAT_888_RGB = 0x6,
        FORMAT_8888_ARGB = 0x7,
        FORMAT_88_BUMPDUDV = 0x8, // not supported by D3D routines
#ifdef ALPINE_FACTION
        // custom formats
        FORMAT_888_BGR = 0x9,        // used by lightmaps
        FORMAT_RENDER_TARGET = 0x10, // texture is used as render target
        FORMAT_DXT1 = 0x11,
        FORMAT_DXT2 = 0x12,
        FORMAT_DXT3 = 0x13,
        FORMAT_DXT4 = 0x14,
        FORMAT_DXT5 = 0x15,
#endif
    };

    enum Type
    {
        TYPE_NONE = 0x0,
        TYPE_PCX = 0x1,
        TYPE_TGA = 0x2,
        TYPE_USER = 0x3,
        TYPE_VAF = 0x4,
        TYPE_VBM = 0x5,
        TYPE_M2V = 0x6,
#ifdef ALPINE_FACTION
        // Custom bitmap types
        TYPE_DDS = 0x10,
        TYPE_ATX = 0x11,
        TYPE_STB = 0x12, // PNG/JPEG via stb_image
#endif
    };

    struct BitmapEntry
    {
        char name[32];
        int name_checksum;
        int handle;
        ushort orig_width;
        ushort orig_height;
        ushort width;
        ushort height;
        int num_pixels_in_all_levels;
        Type bm_type;
        int animated_entry_type;
        Format format;
        ubyte num_levels;
        ubyte orig_num_levels;
        ubyte num_levels_in_ext_files;
        ubyte num_frames;
        ubyte vbm_version;
        void* locked_data;
        float frames_per_ms;
        void* locked_palette;
        BitmapEntry* next;
        BitmapEntry* prev;
        char field_5C;
        ubyte cached_material_idx;
#ifdef ALPINE_FACTION
        bool dynamic;
        bool user_mipmap;
#endif
        int total_bytes_for_all_levels;
        int file_open_unk_arg;
        int resolution_level;
    };
    static_assert(sizeof(BitmapEntry) == 0x6C);
    static_assert(offsetof(BitmapEntry, num_levels) == 0x40);
    static_assert(offsetof(BitmapEntry, orig_num_levels) == 0x41);
    static_assert(offsetof(BitmapEntry, num_levels_in_ext_files) == 0x42);

    static auto& load = addr_as_ref<int(const char *filename, int a2, bool generate_mipmaps)>(0x0050F6A0);
    // -1 when the name is not resident; lets a caller tell a fresh load from a handout of an existing entry
    static auto& find_by_filename = addr_as_ref<int(const char *filename)>(0x0050F580);
    static auto& create = addr_as_ref<int(Format format, int w, int h)>(0x005119C0);
    static auto& convert_format = addr_as_ref<void(void *dst_bits, Format dst_fmt, const void *src_bits, Format src_fmt, int num_pixels)>(0x0055DD20);
    static auto& get_dimensions = addr_as_ref<void(int bm_handle, int *w, int *h)>(0x00510630);
    static auto& get_filename = addr_as_ref<const char*(int bm_handle)>(0x00511710);
    static auto& get_format = addr_as_ref<Format(int bm_handle)>(0x005106F0);
    static auto& get_type = addr_as_ref<Type(int bm_handle)>(0x0050F350);
    static auto& get_type_from_filename = addr_as_ref<Type(const char* filename)>(0x0050FBF0);
    static auto& get_cache_slot = addr_as_ref<int(int bm_handle)>(0x0050F440);
    // Handle to cache slot WITHOUT resolving an animated bitmap's current frame, which
    // get_cache_slot does for an animated head entry. Frame k of such a head lives at slot + 1 + k.
    static auto& handle_to_index = addr_as_ref<int(int bm_handle)>(0x0050EEE0);
    static auto& release = addr_as_ref<void(int bm_handle)>(0x00511960);
    static auto& clear_user_bitmap = addr_as_ref<void(int bm_handle)>(0x00511C30);
    static auto& texture_add_ref = addr_as_ref<void(int bm_handle)>(0x0050E850);
    static auto& get_mipmap_info = addr_as_ref<void(int bm_handle, int *w, int *h, int *num_pixels, int *mip_levels)>(0x00510680);
    static auto& lock = addr_as_ref<Format(int handle, ubyte **data, ubyte **pal)>(0x00510780);
    static auto& unlock = addr_as_ref<void(int)>(0x00511700);
    static auto& has_alpha = addr_as_ref<bool(int bm_handle)>(0x00510710);

    // required for realtime bitmap generation, set in gr_d3d_init_device for DX8/9
    static auto& max_d3d_texture_resolution_h = addr_as_ref<int>(0x017C7C00);
    static auto& max_d3d_texture_resolution_w = addr_as_ref<int>(0x017C7BFC);

    static auto& bm_set_resolution_level_for_all = addr_as_ref<void(int level)>(0x0050EF10);
    // Drops that many of the largest levels of a bitmap with a mip chain (0-2)
    static auto& set_resolution_level = addr_as_ref<void(int bm_handle, int level)>(0x0050EF80);
    // The texture resolution setting, applied to each bitmap as it loads and again as a TGA locks
    static auto& resolution_level = addr_as_ref<int>(0x017E2798);

    // Set while a level loads and plays: a power-of-two TGA loaded then gets a generated mip chain (0x0050FCB0; stock
    // stops at 256 px, bm_apply_patch lifts that), which its lock (0x00510860) fills only while this is set.
    static auto& level_mipmaps_enabled = addr_as_ref<bool>(0x017E2790);

    static auto& bitmaps = addr_as_ref<BitmapEntry*>(0x017C80C4);

    // Slot count handle_to_index (0x0050EEE0) reduces a non-user handle against - it returns
    // `handle % this`, and bm_get_cache_slot (0x0050F440) indexes `bitmaps` with the result, so the
    // table is exactly this many entries. The bound for walking an animated head's frame slots.
    static auto& num_cache_slots = addr_as_ref<int>(0x005A4554);
}
