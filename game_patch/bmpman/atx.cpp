#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstring>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <toml++/toml.hpp>
#include <xlog/xlog.h>
#include <common/bitmap/formats.h>
#include <common/atx/parse.h>
#include <common/atx/playback.h>
#include <common/utils/string-utils.h>

#include "atx.h"
#include "bmpman.h"
#include "../main/main.h"
#include "../rf/bmpman.h"
#include "../rf/file/file.h"
#include "../rf/gameseq.h"
#include "../rf/gr/gr.h"
#include "../rf/os/frametime.h"

static_assert(ATX_MAX_FILENAME_LEN + 1 == sizeof(rf::bm::BitmapEntry::name));

namespace
{
    // The stock release frees a bitmap whatever else still uses it, so only a child this file loaded is released
    void unload_child(int bm_handle, bool locked, bool owned)
    {
        if (!bm_find_entry(bm_handle)) {
            return;
        }
        if (locked) {
            rf::bm::unlock(bm_handle);
        }
        if (owned) {
            rf::bm::release(bm_handle);
        }
    }

    struct AtxFrame
    {
        std::string filename;
        int bm_handle = -1;
        bool owned = false;   // see unload_child
        int same_as = -1;     // an earlier frame with the same image, whose pixels this one shows
        int frame_time_ms = -1; // -1 means inherit base_frame_time_ms
        uint8_t* locked_pixels = nullptr;
        uint8_t* locked_palette = nullptr;
        // Owned per-frame buffer used when the ATX applies format coercion or alpha-masking.
        // When non-null, locked_pixels points into this buffer and bm_handle has already been
        // unloaded. When null, locked_pixels points into the source child's locked pages.
        std::unique_ptr<uint8_t[]> owned_buffer;
        // Per-frame material override (e.g. frame is metal even though the ATX is wood).
        // Falls back to the controller's header_material if unset.
        std::optional<uint8_t> material_override;
    };

    struct AtxController : AtxPlayback
    {
        std::string handle_str; // lowercase basename (filename without extension or path)

        std::vector<AtxFrame> frames;
        int base_frame_time_ms = 100;

        // Cached metadata (matches frame[0])
        int width = 0;
        int height = 0;
        rf::bm::Format format = rf::bm::FORMAT_NONE;
        int num_levels = 1;
        // A child is a PNG/JPG, which has no mip chain of its own
        bool has_stb_frame = false;

        // FORMAT_RENDER_TARGET bitmap displayed instead of the current frame, or -1.
        int live_feed_bm = -1;

        // Every bm cache entry currently backed by this controller. Multiple entries can
        // co-exist when the same ATX is referenced under different extensions in one level
        // (e.g. brushes via .tga, meshes via .dds), each producing a separate bm_handle that
        // resolves to the same controller via basename. dirty_atx must mark all of them so
        // every GPU surface re-uploads; populated on lock, removed on atx_free.
        std::unordered_set<int> bm_handles;

        // ATX-wide material override (applied when a frame doesn't have its own).
        std::optional<uint8_t> header_material;
        // True if any override (header or per-frame) is configured. Used as a fast early-out
        // in the material-getter hook so non-override ATXes pay zero overhead.
        bool has_material_override = false;

        std::optional<AtxSpec::Detail> detail;
        std::optional<AtxSpec::Normal> normal;
        std::optional<AtxSpec::Glow> glow;
        std::optional<AtxSpec::Specular> specular;
        std::optional<AtxSpec::Height> height_map;
        std::optional<AtxSpec::Reflect> reflect;
        std::optional<AtxSpec::Render> render;

        AtxController() = default;
        AtxController(const AtxController&) = delete;
        AtxController& operator=(const AtxController&) = delete;

        // Release every child handle this controller owns.
        ~AtxController()
        {
            for (auto& f : frames) {
                unload_child(f.bm_handle, f.locked_pixels != nullptr, f.owned);
            }
        }
    };

    // RAII guard for the alpha mask child bm during parse_and_load's transform block.
    struct MaskHandleGuard
    {
        int handle = -1;
        bool owned = false;
        bool locked = false;
        ~MaskHandleGuard()
        {
            unload_child(handle, locked, owned);
        }
    };

    // Single registry keyed by lowercase basename. With ATX supercede in effect a caller may
    // load the same file under any extension (foo.tga, foo.dds, foo.atx, foo) — they all
    // resolve to the same controller, so basename is the right key.
    std::unordered_map<std::string, std::unique_ptr<AtxController>> g_controllers;

    // Basenames whose .atx file has been seen this level and failed to parse/validate. Cached so
    // we don't re-run the failing parse on every subsequent load of any extension that supercedes
    // to this name (each retry would log spam and could re-disturb the bm cache).
    std::unordered_set<std::string> g_failed;

    // bm entries whose cached shape a rebuilt controller could not satisfy. Kept per handle so
    // one stale entry can't take the whole texture name down with it.
    std::unordered_set<int> g_failed_handles;

    // Hot-path lookup: bm_handle → controller. Populated lazily on first lock/material query so
    // bm_get_surface_material_hook (called for every footstep/impact/decal — many per frame) can
    // avoid a `to_lower` heap allocation + name-keyed map lookup per call. Cleared on
    // atx_level_reset and on per-entry atx_free.
    std::unordered_map<int, AtxController*> g_by_handle;

    bool g_loading_child = false;
    // Load and lock a child within its scope: the frames and mask are used at full size whatever the texture resolution
    // setting, and a child that is also drawn directly gets its reduced size back afterwards.
    struct ChildLoadGuard
    {
        const int saved_resolution_level = rf::bm::resolution_level;
        int handle = -1;
        bool was_resident = false;

        ChildLoadGuard()
        {
            g_loading_child = true;
            rf::bm::resolution_level = 0;
        }
        ChildLoadGuard(const ChildLoadGuard&) = delete;
        ChildLoadGuard& operator=(const ChildLoadGuard&) = delete;
        ~ChildLoadGuard()
        {
            rf::bm::resolution_level = saved_resolution_level;
            g_loading_child = false;
            if (handle >= 0) {
                rf::bm::set_resolution_level(handle, saved_resolution_level);
            }
        }

        int load(const char* filename)
        {
            was_resident = rf::bm::find_by_filename(filename) >= 0;
            if (!was_resident && string_iends_with(filename, ".tga")) {
                // The stock load hands out a .vbm of the same name instead (0x0050F6E0)
                const std::string vbm_filename = std::string{bm_strip_texture_ext(filename)} + ".vbm";
                was_resident = rf::bm::find_by_filename(vbm_filename.c_str()) >= 0;
            }
            handle = rf::bm::load(filename, -1, true);
            if (handle >= 0) {
                rf::bm::set_resolution_level(handle, 0);
            }
            return handle;
        }
    };

    // String helpers come from common/utils/string-utils.h (string_to_lower, string_iends_with).

    // Basename, lowercased, with a recognized texture extension removed — the same strip the
    // supersede probes use, so the key a texture registers under is the key it is found under.
    std::string handle_from_filename(const char* filename)
    {
        std::string_view s{filename};
        auto last_slash = s.find_last_of("/\\");
        if (last_slash != std::string_view::npos) s = s.substr(last_slash + 1);
        return string_to_lower(std::string{bm_strip_texture_ext(s)});
    }

    bool read_atx_text(const char* filename, std::string& content_out)
    {
        rf::File file;
        if (file.open(filename) != 0) {
            return false;
        }

        // 16MB ATX filesize limit
        constexpr int max_atx_file_size = 16 * 1024 * 1024;
        const int file_size = file.size();
        if (file_size <= 0 || file_size > max_atx_file_size) {
            if (file_size > max_atx_file_size) {
                xlog::warn("atx: '{}' rejected (declared size {} exceeds {}-byte cap)",
                           filename, file_size, max_atx_file_size);
            }
            file.close();
            return false;
        }
        content_out.assign(static_cast<size_t>(file_size), '\0');
        const int bytes_read = file.read(content_out.data(), file_size);
        file.close();
        return bytes_read == file_size;
    }

    int frame_time_for(const AtxController& c, int idx)
    {
        if (idx < 0 || idx >= static_cast<int>(c.frames.size())) {
            return c.base_frame_time_ms;
        }
        const int ft = c.frames[idx].frame_time_ms;
        return ft > 0 ? ft : c.base_frame_time_ms;
    }

    void dirty_atx(AtxController& c)
    {
        // Mark every bm_handle that maps to this controller. Without this, only the
        // most-recently-locked handle would re-upload to the GPU, freezing animation on any
        // other in-world instance that references this ATX through a different extension.
        for (int h : c.bm_handles) {
            rf::gr::mark_texture_dirty(h);
        }
    }

    // Registry lookup with no transformation. The argument must already be a canonical key.
    AtxController* find_by_key(const std::string& canonical_key)
    {
        auto it = g_controllers.find(canonical_key);
        return it == g_controllers.end() ? nullptr : it->second.get();
    }

    // The canonicalizing entry, for raw strings straight off a mapper-authored field. This is the
    // only place a lookup transforms its argument, so no path can strip twice.
    AtxController* get_by_handle(const std::string& handle)
    {
        return find_by_key(handle_from_filename(handle.c_str()));
    }

    // Map a bm_entry name (which may carry any extension or none, depending on what the caller
    // originally requested) to the controller key.
    std::string key_from_bm_name(const char* bm_name)
    {
        return handle_from_filename(bm_name);
    }

    // Stock RF material indices (array at 0x0059CB10). Names are case-insensitive in the TOML;
    // we normalise to lowercase before lookup.
    std::optional<uint8_t> parse_material_name(std::string s)
    {
        s = string_to_lower(s);
        if (s == "default") return 0;
        if (s == "rock")    return 1;
        if (s == "metal")   return 2;
        if (s == "flesh")   return 3;
        if (s == "water")   return 4;
        if (s == "lava")    return 5;
        if (s == "solid")   return 6;
        if (s == "sand")    return 7;
        if (s == "ice")     return 8;
        if (s == "glass")   return 9;
        return std::nullopt;
    }

    // Total bytes for a full mip chain at (w, h) in `fmt` over `num_levels`. Stays game-side
    // because bm_calculate_total_bytes is a game_patch helper not yet promoted to common.
    size_t mip_chain_bytes(int w, int h, rf::bm::Format fmt, int num_levels)
    {
        size_t total = 0;
        int mw = w, mh = h;
        for (int i = 0; i < num_levels; ++i) {
            total += bm_calculate_total_bytes(mw, mh, fmt);
            mw = std::max(mw / 2, 1);
            mh = std::max(mh / 2, 1);
        }
        return total;
    }

    // The stock mip generator (0x00510860) has no 8-bit case and fills those levels with 0xFF
    void fill_generated_mask_mips(uint8_t* mask, int w, int h, int num_external_levels, int num_levels)
    {
        for (int level = 1; level < num_levels; ++level) {
            const uint8_t* src = mask;
            const int src_w = w, src_h = h;
            mask += w * h;
            w = std::max(w / 2, 1);
            h = std::max(h / 2, 1);
            if (level < num_external_levels) {
                continue;
            }
            for (int y = 0; y < h; ++y) {
                const uint8_t* row0 = src + 2 * y * src_w;
                const uint8_t* row1 = src_h > 1 ? row0 + src_w : row0;
                for (int x = 0; x < w; ++x) {
                    const int x0 = 2 * x;
                    const int x1 = src_w > 1 ? x0 + 1 : x0;
                    mask[y * w + x] = static_cast<uint8_t>((row0[x0] + row0[x1] + row1[x0] + row1[x1]) / 4);
                }
            }
        }
    }

    std::unique_ptr<AtxController> parse_and_load(const char* filename)
    {
        std::string content;
        if (!read_atx_text(filename, content)) {
            xlog::warn("ATX: failed to open '{}'", filename);
            return nullptr;
        }

        // Parse the TOML and validate format-internal constraints via the shared parser.
        // Engine-specific concerns (material name → material index, format token → bm::Format,
        // and child texture loading) are still handled below.
        auto spec = parse_atx(content, filename);
        if (!spec) {
            return nullptr; // parser already logged the cause
        }

        auto c = std::make_unique<AtxController>();
        c->handle_str = handle_from_filename(filename);
        c->base_frame_time_ms = spec->header.frame_time_ms;
        c->detail = std::move(spec->detail);
        c->normal = std::move(spec->normal);
        c->glow = std::move(spec->glow);
        c->specular = std::move(spec->specular);
        c->height_map = std::move(spec->height);
        c->reflect = spec->reflect;
        c->render = spec->render;

        std::optional<rf::bm::Format> target_format;
        std::optional<std::string> alpha_mask_filename = spec->header.alpha_mask;

        if (spec->header.format) {
            if (auto fmt = atx_parse_format_token(*spec->header.format)) {
                target_format = static_cast<rf::bm::Format>(*fmt);
            }
            else {
                xlog::error("ATX '{}': unrecognized format '{}'", filename, *spec->header.format);
                return nullptr;
            }
        }
        if (spec->header.material) {
            auto mat = parse_material_name(*spec->header.material);
            if (!mat) {
                xlog::error("ATX '{}': unrecognized material '{}' in [header]",
                            filename, *spec->header.material);
                return nullptr;
            }
            c->header_material = mat;
            c->has_material_override = true;
        }

        c->frames.reserve(spec->frames.size());
        for (auto& src : spec->frames) {
            AtxFrame f;
            f.filename = std::move(src.filename);
            if (src.frame_time_ms) {
                f.frame_time_ms = *src.frame_time_ms;
            }
            if (src.material) {
                auto mat = parse_material_name(*src.material);
                if (!mat) {
                    xlog::error("ATX '{}': unrecognized material '{}' in [[frame]]",
                                filename, *src.material);
                    return nullptr;
                }
                f.material_override = mat;
                c->has_material_override = true;
            }
            c->frames.push_back(std::move(f));
        }

        for (size_t i = 0; i < c->frames.size(); ++i) {
            auto& f = c->frames[i];
            ChildLoadGuard guard;
            f.bm_handle = guard.load(f.filename.c_str());
            if (f.bm_handle < 0) {
                xlog::error("ATX '{}': failed to load child '{}'", filename, f.filename);
                return nullptr;
            }
            for (size_t j = 0; j < i && f.same_as < 0; ++j) {
                if (c->frames[j].bm_handle == f.bm_handle) {
                    f.same_as = static_cast<int>(j);
                }
            }
            if (f.same_as >= 0) {
                f.bm_handle = -1;
                f.locked_pixels = c->frames[f.same_as].locked_pixels;
                f.locked_palette = c->frames[f.same_as].locked_palette;
                continue;
            }
            f.owned = !guard.was_resident;

            int w = 0, h = 0, num_pixels = 0, num_levels = 0;
            rf::bm::get_mipmap_info(f.bm_handle, &w, &h, &num_pixels, &num_levels);
            const rf::bm::Format fmt = rf::bm::get_format(f.bm_handle);
            c->has_stb_frame |= rf::bm::get_type(f.bm_handle) == rf::bm::TYPE_STB;

            if (i == 0) {
                c->width = w;
                c->height = h;
                c->format = fmt;
                c->num_levels = num_levels;
            }
            else if (w != c->width || h != c->height || fmt != c->format || num_levels != c->num_levels) {
                xlog::error("ATX '{}': frame {} '{}' mismatch {}x{} fmt={} mips={}, expected {}x{} fmt={} mips={}",
                    filename, i, f.filename, w, h, static_cast<int>(fmt), num_levels,
                    c->width, c->height, static_cast<int>(c->format), c->num_levels);
                return nullptr;
            }

            // Lock the child once and keep it resident for fast frame swaps.
            uint8_t* px = nullptr;
            uint8_t* pal = nullptr;
            const rf::bm::Format locked_fmt = rf::bm::lock(f.bm_handle, &px, &pal);
            if (locked_fmt == rf::bm::FORMAT_NONE || px == nullptr) {
                xlog::error("ATX '{}': failed to lock child '{}'", filename, f.filename);
                return nullptr;
            }
            f.locked_pixels = px;
            f.locked_palette = pal;
        }

        // Optional transform pass — format coercion and/or alpha mask overlay.
        // Skipped entirely (zero overhead) when both `format` and `alpha_mask` are absent.
        // Also skipped if `format` is set but matches the source and there's no mask.
        bool format_change = target_format && *target_format != c->format;
        if (format_change || alpha_mask_filename) {
            rf::bm::Format effective = target_format.value_or(c->format);
            if (alpha_mask_filename) {
                effective = static_cast<rf::bm::Format>(bm_promote_to_alpha(effective));
            }

            if (!bm_format_is_uncompressed_rgb(c->format)) {
                xlog::error("ATX '{}': source format {} cannot be transformed (uncompressed RGB/RGBA only)",
                    filename, static_cast<int>(c->format));
                return nullptr;
            }
            if (!bm_format_is_uncompressed_rgb(effective)) {
                xlog::error("ATX '{}': target format {} not supported (uncompressed RGB/RGBA only)",
                    filename, static_cast<int>(effective));
                return nullptr;
            }

            // Load and validate the alpha mask if one was specified.
            MaskHandleGuard mask_guard;
            uint8_t* mask_pixels = nullptr;
            rf::bm::Format mask_fmt = rf::bm::FORMAT_NONE;
            if (alpha_mask_filename) {
                ChildLoadGuard guard;
                const int mask_handle = guard.load(alpha_mask_filename->c_str());
                if (mask_handle < 0) {
                    xlog::error("ATX '{}': failed to load alpha mask '{}'", filename, *alpha_mask_filename);
                    return nullptr;
                }
                mask_guard.handle = mask_handle;
                mask_guard.owned = !guard.was_resident;
                int mw = 0, mh = 0, mnp = 0, mml = 0;
                rf::bm::get_mipmap_info(mask_handle, &mw, &mh, &mnp, &mml);
                if (mw != c->width || mh != c->height || mml != c->num_levels) {
                    xlog::error("ATX '{}': alpha mask '{}' dimensions/mips don't match frames "
                                "(got {}x{} mips={}, expected {}x{} mips={})",
                        filename, *alpha_mask_filename, mw, mh, mml,
                        c->width, c->height, c->num_levels);
                    return nullptr;
                }
                mask_fmt = rf::bm::get_format(mask_handle);
                if (mask_fmt != rf::bm::FORMAT_8_PALETTED && mask_fmt != rf::bm::FORMAT_8_ALPHA) {
                    xlog::error("ATX '{}': alpha mask '{}' must be 8-bit greyscale (got format {})",
                        filename, *alpha_mask_filename, static_cast<int>(mask_fmt));
                    return nullptr;
                }
                uint8_t* dummy_pal = nullptr;
                rf::bm::lock(mask_handle, &mask_pixels, &dummy_pal);
                if (!mask_pixels) {
                    xlog::error("ATX '{}': failed to lock alpha mask '{}'", filename, *alpha_mask_filename);
                    return nullptr;
                }
                mask_guard.locked = true;
                const auto& mask_entry = rf::bm::bitmaps[rf::bm::get_cache_slot(mask_handle)];
                fill_generated_mask_mips(mask_pixels, mw, mh, mask_entry.num_levels_in_ext_files, mml);
            }

            // Per-frame transform: allocate owned buffer, convert + overlay alpha for each mip,
            // then unload the source (the owned buffer is self-contained).
            const size_t total_bytes = mip_chain_bytes(c->width, c->height, effective, c->num_levels);
            for (auto& f : c->frames) {
                if (f.same_as >= 0) {
                    f.locked_pixels = c->frames[f.same_as].locked_pixels;
                    f.locked_palette = nullptr;
                    continue;
                }
                f.owned_buffer = std::make_unique<uint8_t[]>(total_bytes);

                const uint8_t* src = f.locked_pixels;
                uint8_t* dst = f.owned_buffer.get();
                const uint8_t* mask = mask_pixels;

                int mw = c->width, mh = c->height;
                for (int mip = 0; mip < c->num_levels; ++mip) {
                    const int n = mw * mh;
                    if (effective == c->format) {
                        std::memcpy(dst, src, bm_calculate_total_bytes(mw, mh, effective));
                    }
                    // The stock converter silently skips most format pairs, 888 to 8888 included
                    else if (!bm_convert_format(dst, effective, src, c->format, mw, mh,
                                 bm_calculate_pitch(mw, effective), bm_calculate_pitch(mw, c->format))) {
                        xlog::error("ATX '{}': failed to convert frames from format {} to {}", filename,
                            static_cast<int>(c->format), static_cast<int>(effective));
                        return nullptr;
                    }
                    if (mask) {
                        bm_overlay_alpha_mask(dst, effective, mask, n);
                    }
                    src += bm_calculate_total_bytes(mw, mh, c->format);
                    dst += bm_calculate_total_bytes(mw, mh, effective);
                    if (mask) mask += bm_calculate_total_bytes(mw, mh, mask_fmt);
                    mw = std::max(mw / 2, 1);
                    mh = std::max(mh / 2, 1);
                }

                unload_child(f.bm_handle, true, f.owned);
                f.bm_handle = -1;
                f.locked_pixels = f.owned_buffer.get();
                f.locked_palette = nullptr;
            }

            // mask_guard releases the mask at end of scope (unlock+release).
            c->format = effective;
        }

        c->start(spec->header, static_cast<int>(c->frames.size()), g_rng);
        return c;
    }

    // g_by_handle fills on first lock; until then only the name map has the controller
    const AtxController* find_controller(const rf::bm::BitmapEntry& bm_entry)
    {
        if (auto it = g_by_handle.find(bm_entry.handle); it != g_by_handle.end()) {
            return it->second;
        }
        auto it = g_controllers.find(key_from_bm_name(bm_entry.name));
        return it == g_controllers.end() ? nullptr : it->second.get();
    }

    // The controller behind an ATX entry, rebuilt when the entry outlived it. Null when it can't be loaded.
    AtxController* acquire_controller(const rf::bm::BitmapEntry& bm_entry)
    {
        if (auto it = g_by_handle.find(bm_entry.handle); it != g_by_handle.end()) {
            return it->second;
        }
        if (g_failed_handles.contains(bm_entry.handle)) {
            return nullptr;
        }

        const std::string key = key_from_bm_name(bm_entry.name);
        auto it = g_controllers.find(key);
        if (it == g_controllers.end()) {
            if (g_failed.contains(key)) {
                g_failed_handles.insert(bm_entry.handle);
                return nullptr;
            }
            const std::string atx_filename = key + ".atx";
            auto rebuilt = parse_and_load(atx_filename.c_str());
            if (!rebuilt) {
                xlog::warn("ATX: could not rebuild controller for '{}' (from {})", bm_entry.name, atx_filename);
                g_failed.insert(key);
                return nullptr;
            }
            // The uploader takes both its size and its row stride from the surviving bm entry, but
            // the pages this lock hands back are packed at the controller's width. Any difference in
            // dimensions therefore shears every row and misplaces each mip, so dimensions have to
            // match exactly — a longer mip chain at equal dimensions is still a valid prefix.
            if (rebuilt->width != bm_entry.width || rebuilt->height != bm_entry.height ||
                rebuilt->num_levels < bm_entry.num_levels || rebuilt->format != bm_entry.format) {
                xlog::error("ATX: rebuilt controller for '{}' is {}x{} fmt={} mips={}, which does not "
                            "match the cached bitmap's {}x{} fmt={} mips={}", bm_entry.name,
                            rebuilt->width, rebuilt->height, static_cast<int>(rebuilt->format),
                            rebuilt->num_levels, bm_entry.width, bm_entry.height,
                            static_cast<int>(bm_entry.format), bm_entry.num_levels);
                // Poisons this one entry, not the name: a fresh load of the same texture, and every
                // event entry point, must still work for the rest of the level.
                g_failed_handles.insert(bm_entry.handle);
                return nullptr;
            }
            xlog::trace("ATX: rebuilt orphaned controller for '{}'", bm_entry.name);
            it = g_controllers.emplace(key, std::move(rebuilt)).first;
        }
        AtxController& c = *it->second;
        // Insertions are idempotent. We track every bm_handle that locks this controller so
        // dirty_atx can refresh all GPU surfaces on frame change, and so bm_get_surface_material_hook
        // can resolve a controller from a handle in O(1) without re-hashing the entry name.
        c.bm_handles.insert(bm_entry.handle);
        g_by_handle[bm_entry.handle] = &c;
        return &c;
    }
} // namespace

int atx_detail::g_live_feed_count = 0;

int atx_detail::lookup_live_feed(int bm_handle)
{
    auto it = g_by_handle.find(bm_handle);
    return it == g_by_handle.end() ? -1 : it->second->live_feed_bm;
}

rf::bm::Type read_atx_header(const char* atx_filename, int* width_out, int* height_out,
    rf::bm::Format* format_out, int* num_levels_out, int* num_levels_external_mips_out, int* num_frames_out)
{
    const std::string key = handle_from_filename(atx_filename);
    if (g_failed.contains(key)) {
        return rf::bm::TYPE_NONE;
    }
    AtxController* controller = nullptr;
    if (auto it = g_controllers.find(key); it != g_controllers.end()) {
        controller = it->second.get();
    }
    else {
        auto c = parse_and_load(atx_filename);
        if (!c) {
            g_failed.insert(key);
            return rf::bm::TYPE_NONE;
        }
        controller = c.get();
        g_controllers.emplace(key, std::move(c));
    }

    *width_out = controller->width;
    *height_out = controller->height;
    *format_out = controller->format;
    *num_levels_out = controller->num_levels;
    if (controller->has_stb_frame) {
        *num_levels_external_mips_out = bm_stb_external_levels();
    }
    *num_frames_out = 1; // ATX bitmap surfaces a single GPU texture; frames are virtualized.
    return rf::bm::TYPE_ATX;
}

bool atx_is_loading_child()
{
    return g_loading_child;
}

rf::bm::Format lock_atx_bitmap(rf::bm::BitmapEntry& bm_entry, void** pixels_out, void** palette_out)
{
    *pixels_out = nullptr;
    *palette_out = nullptr;

    const AtxController* controller = acquire_controller(bm_entry);
    if (!controller) {
        return rf::bm::FORMAT_NONE;
    }
    const AtxController& c = *controller;

    int idx = c.current_frame;
    if (idx < 0 || idx >= static_cast<int>(c.frames.size())) {
        idx = 0;
    }
    auto* px = c.frames[idx].locked_pixels;
    if (!px) {
        // Shouldn't happen — parse_and_load locks every frame and only succeeds if every lock
        // succeeds. Defensive: report FORMAT_NONE so the caller doesn't dereference nullptr.
        return rf::bm::FORMAT_NONE;
    }
    *pixels_out = px;
    *palette_out = c.frames[idx].locked_palette;
    return bm_entry.format;
}

void unlock_atx_bitmap(rf::bm::BitmapEntry& /*bm_entry*/)
{
    // No-op: children remain locked for the controller's lifetime so frame swaps are O(1).
}

std::optional<uint8_t> atx_material_override(const rf::bm::BitmapEntry& bm_entry)
{
    // Hot path — called from bm_get_surface_material_hook for every footstep/bullet impact/decal.
    const AtxController* c = find_controller(bm_entry);
    if (!c) {
        return std::nullopt;
    }
    if (!c->has_material_override) {
        return std::nullopt;
    }
    int idx = c->current_frame;
    if (idx >= 0 && idx < static_cast<int>(c->frames.size())) {
        if (auto& over = c->frames[idx].material_override) {
            return *over;
        }
    }
    return c->header_material; // may be nullopt if only some frames override and this isn't one
}

const AtxSpec::Detail* atx_detail_texture(const rf::bm::BitmapEntry& bm_entry)
{
    const AtxController* c = find_controller(bm_entry);
    return c && c->detail ? &*c->detail : nullptr;
}

const AtxSpec::Normal* atx_normal_map(const rf::bm::BitmapEntry& bm_entry)
{
    const AtxController* c = find_controller(bm_entry);
    return c && c->normal ? &*c->normal : nullptr;
}

const AtxSpec::Glow* atx_glow_map(const rf::bm::BitmapEntry& bm_entry)
{
    const AtxController* c = find_controller(bm_entry);
    return c && c->glow ? &*c->glow : nullptr;
}

const AtxSpec::Specular* atx_specular_map(const rf::bm::BitmapEntry& bm_entry)
{
    const AtxController* c = find_controller(bm_entry);
    return c && c->specular ? &*c->specular : nullptr;
}

const AtxSpec::Height* atx_height_map(const rf::bm::BitmapEntry& bm_entry)
{
    const AtxController* c = find_controller(bm_entry);
    return c && c->height_map ? &*c->height_map : nullptr;
}

const AtxSpec::Reflect* atx_reflect(const rf::bm::BitmapEntry& bm_entry)
{
    const AtxController* c = find_controller(bm_entry);
    return c && c->reflect ? &*c->reflect : nullptr;
}

int atx_load_companion_texture(const char* filename)
{
    const int bm = rf::bm::load(filename, -1, true);
    // Placeholders and render targets are user bitmaps; an ATX could show a live feed
    const rf::bm::Type type = bm < 0 ? rf::bm::TYPE_NONE : rf::bm::get_type(bm);
    if (type == rf::bm::TYPE_NONE || type == rf::bm::TYPE_USER || type == rf::bm::TYPE_ATX) {
        return -1;
    }
    return bm;
}

const AtxSpec::Render* atx_render_params(int bm_handle)
{
    const rf::bm::BitmapEntry* entry = bm_find_entry(bm_handle);
    if (!entry || entry->bm_type != rf::bm::TYPE_ATX) {
        return nullptr;
    }
    const AtxController* c = acquire_controller(*entry);
    return c && c->render ? &*c->render : nullptr;
}

void atx_free(rf::bm::BitmapEntry& bm_entry)
{
    // Forget this handle. Other bm_entries (e.g. the same ATX referenced under a different
    // extension) may still be backed by the same controller, so we don't tear down the
    // controller here — that's bounded to atx_level_reset (level transition). The set
    // shrinks to empty naturally when the last reference is freed; the controller and its
    // child bm refs are retained until level reset, matching the level-based asset model.
    if (auto it = g_by_handle.find(bm_entry.handle); it != g_by_handle.end()) {
        it->second->bm_handles.erase(bm_entry.handle);
        g_by_handle.erase(it);
    }
}

void atx_do_frame()
{
    // Frozen with the rest of the level while single player is paused
    if (g_controllers.empty() || rf::game_paused) return;
    const float dt_s = rf::frametime;
    if (dt_s <= 0.0f) return;

    for (auto& kv : g_controllers) {
        AtxController& c = *kv.second;
        const int num_frames = static_cast<int>(c.frames.size());
        if (c.advance(dt_s, num_frames, [&c](int i) { return frame_time_for(c, i); }, g_rng)) {
            dirty_atx(c);
        }
    }
}

void atx_level_reset()
{
    // A bitmap that outlives the level (a first-person weapon mesh, ...) keeps its GPU texture through the level load's
    // cache flush, so nothing would lock it again to rebuild its controller
    for (auto& [key, c] : g_controllers) {
        dirty_atx(*c);
    }
    g_controllers.clear();
    g_by_handle.clear();
    g_failed.clear();
    g_failed_handles.clear();
    atx_detail::g_live_feed_count = 0;
}

std::string atx_canonical_handle(const std::string& handle)
{
    return handle_from_filename(handle.c_str());
}

// Takes a canonical key (atx_canonical_handle output), not a raw handle.
bool atx_has_controller(const std::string& canonical_key)
{
    return find_by_key(canonical_key) != nullptr;
}

// Each event entry point requires the controller to already exist (i.e. the texture has been
// referenced through the bm system at least once).
bool atx_set_frame(const std::string& handle, int frame_index)
{
    AtxController* c = get_by_handle(handle);
    if (!c) {
        xlog::warn("ATX_Set_Frame: '{}' not loaded — texture must be referenced by the level "
                   "before this event fires", handle);
        return false;
    }
    const int n = static_cast<int>(c->frames.size());
    if (frame_index < 0 || frame_index >= n) {
        xlog::warn("ATX '{}': set_frame {} out of range [0,{})", handle, frame_index, n);
        return false;
    }
    if (c->current_frame != frame_index) {
        c->current_frame = frame_index;
        c->time_in_frame_s = 0.0f;
        dirty_atx(*c);
    }
    return true;
}

bool atx_play(const std::string& handle)
{
    AtxController* c = get_by_handle(handle);
    if (!c) {
        xlog::warn("ATX_Play: '{}' not loaded — texture must be referenced by the level "
                   "before this event fires", handle);
        return false;
    }
    c->playing = true;
    return true;
}

bool atx_pause(const std::string& handle)
{
    AtxController* c = get_by_handle(handle);
    if (!c) {
        xlog::warn("ATX_Pause: '{}' not loaded — texture must be referenced by the level "
                   "before this event fires", handle);
        return false;
    }
    c->playing = false;
    return true;
}

bool atx_set_frame_time(const std::string& handle, int frame_time_ms)
{
    AtxController* c = get_by_handle(handle);
    if (!c) {
        xlog::warn("ATX_Set_Frame_Time: '{}' not loaded — texture must be referenced by the "
                   "level before this event fires", handle);
        return false;
    }
    c->base_frame_time_ms = std::max(1, frame_time_ms);
    return true;
}

// Takes a canonical key (atx_canonical_handle output), not a raw handle.
bool atx_set_live_feed(const std::string& canonical_key, int bm_handle)
{
    AtxController* c = find_by_key(canonical_key);
    if (!c) {
        xlog::warn("Display_Projection: ATX '{}' not loaded", canonical_key);
        return false;
    }
    if (c->live_feed_bm >= 0 && c->live_feed_bm != bm_handle) {
        xlog::warn("ATX '{}': live feed bm {} replaced by bm {}", canonical_key, c->live_feed_bm, bm_handle);
    }
    else if (c->live_feed_bm < 0) {
        ++atx_detail::g_live_feed_count;
    }
    c->live_feed_bm = bm_handle;
    dirty_atx(*c);
    return true;
}

// Takes a canonical key (atx_canonical_handle output), not a raw handle.
bool atx_clear_live_feed(const std::string& canonical_key, int expected_bm)
{
    AtxController* c = find_by_key(canonical_key);
    if (!c || c->live_feed_bm < 0 || c->live_feed_bm != expected_bm) {
        return false;
    }
    c->live_feed_bm = -1;
    --atx_detail::g_live_feed_count;
    dirty_atx(*c);
    return true;
}
