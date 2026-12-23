#include <format>
#include <algorithm>
#include <array>
#include <memory>
#include <optional>
#include <map>
#include <unordered_map>
#include <unordered_set>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string_view>
#include <exception>
#include <cctype>
#include <stdexcept>
#include <windows.h>
#include <patch_common/FunHook.h>
#include <patch_common/CodeInjection.h>
#include <patch_common/AsmWriter.h>
#include <cmath>
#include <common/utils/string-utils.h>
#include "gr.h"
#include <common/scope_guard.h>
#include "../rf/gr/gr_font.h"
#include "../rf/bmpman.h"
#include "../rf/multi.h"
#include "../rf/file/file.h"
#include "../rf/misc.h"
#include "../bmpman/bmpman.h"
#include "../misc/vpackfile.h"

#include <ft2build.h>
#include FT_FREETYPE_H

struct ParsedFontName
{
    std::string name;
    int size_x;
    int size_y;
    bool digits_only;
};

class GrNewFont
{
public:
    GrNewFont(std::string_view name);
    ~GrNewFont();
    // Owns an FT_Face and the file buffer it points into, so it cannot be copied.
    GrNewFont(const GrNewFont&) = delete;
    GrNewFont& operator=(const GrNewFont&) = delete;
    GrNewFont(GrNewFont&& other) noexcept;
    GrNewFont& operator=(GrNewFont&& other) noexcept;

    void draw_into_bitmap(int x, int y, int bm_handle, std::string_view text) const;
    void draw_3d(
        const rf::Vector3& pos,
        const rf::Matrix3& orient,
        float scale,
        std::string_view text,
        rf::gr::Mode state
    ) const;
    void draw(int x, int y, std::string_view text, rf::gr::Mode state) const;
    void draw_aligned(rf::gr::TextAlignment align, int x, int y, std::string_view text, rf::gr::Mode state) const;
    void get_size(int* w, int* h, std::string_view text) const;

    [[nodiscard]] const std::string& get_name() const
    {
        return name_;
    }

    [[nodiscard]] int get_height() const
    {
        return height_;
    }

private:
    struct GlyphInfo
    {
        int page = -1;   // index into pages_, -1 when there is nothing to draw
        int bm_x = 0;
        int bm_y = 0;
        int bm_w = 0;
        int bm_h = 0;
        int x = 0;
        int y = 0;
        int advance_x = 0;
    };

    // Glyphs are rasterized on first use rather than up front. Pre-baking every
    // character a translation might need costs over 100 MB of atlas at 4K in a
    // 32 bit process, while a screen of text uses a couple of hundred distinct
    // characters. Pages are filled with a shelf allocator; a new one is created
    // when the current ones are full.
    //
    // A page keeps its own copy of the pixels. Locking a bitmap WRITE_ONLY hands
    // back staging memory that is not seeded from the current texture, and
    // unlocking copies the whole thing back, so a partial write would erase every
    // glyph already in the page. Glyphs go into pixels_ and the page is uploaded
    // as a unit, at most once per draw.
    struct AtlasPage
    {
        int bitmap;
        int next_x;
        int next_y;
        int row_h;
        bool dirty;
        std::vector<unsigned char> pixels;   // page_side_ * page_side_, FORMAT_8888_ARGB
    };

    const GlyphInfo& glyph_for(uint32_t code_point) const;
    GlyphInfo rasterize(uint32_t code_point) const;
    bool place(int w, int h, int& out_page, int& out_x, int& out_y) const;
    void flush_pages() const;

    std::string name_;
    // FT_New_Memory_Face does not copy its input, so the file has to outlive the face.
    // Shared between all sizes of one font: a CJK font file is easily 10 MB or more.
    std::shared_ptr<const std::string> file_data_;
    FT_Face face_ = nullptr;
    bool digits_only_ = false;
    int height_ = 0;
    int baseline_y_ = 0;
    int line_spacing_ = 0;
    int page_side_ = 256;
    // Keyed by Unicode code point. Legacy Windows-1252 bytes are cached under
    // their raw byte value; rasterize() translates them before asking FreeType.
    mutable std::vector<AtlasPage> pages_;
    mutable std::unordered_map<uint32_t, GlyphInfo> glyphs_;
};

constexpr int TTF_FONT_FLAG = 0x1000;

// Stock .vf bitmap fonts index glyphs by a single byte, so any non-Latin text
// drawn with one comes out as per-byte mojibake. Alpine already swaps the four
// rf::ui globals for TrueType, but some widgets (the weapon priority list and
// the control binding list among them) hold a separate font handle and still
// ask for a .vf. Redirect the three general-purpose text fonts to their
// TrueType equivalents, so those widgets get a font that can render the text.
//
// bigfont.vf / smallfont.vf / biggerfont.vf are deliberately left alone: they
// hold 32-69 glyphs with a non-standard first_ascii and are special-purpose
// glyph sets (HUD counters), not general text. A font replaced by a mod is left
// alone too, the same way menu_init_hook keeps modded fonts in the menus.
//
// The replacement is the same size as the bitmap font it stands in for, not a
// resolution-scaled one. These are the sizes menu_init_hook treats as equivalent
// at scale 1, and they match the cell heights in the .vf headers once leading is
// taken off. Scaling here instead would blow up every HUD element that is laid
// out for the small bitmap font when Big HUD is off, and would also make the
// redirect depend on a scale that is not known yet during start-up -- font ids
// are handed out once and cached by the caller for good, so the same .vf would
// resolve to two different fonts and the engine would measure a string with one
// and draw it with the other.
struct StockTextFont
{
    const char* vf_name;
    const char* ttf_name;
    std::array<unsigned, 2> checksums;
};

static constexpr StockTextFont stock_text_fonts[] = {
    // rfpc-large differs between Steam and CD game distributions
    {"rfpc-large.vf", "boldfont.ttf:15", {0x5E7DC24Au, 0xEB80AD63u}},
    {"rfpc-medium.vf", "regularfont.ttf:9", {0x19E7184Cu, 0x19E7184Cu}},
    {"rfpc-small.vf", "regularfont.ttf:8", {0xAABA52E6u, 0xAABA52E6u}},
};

static bool is_stock_text_font_modded(const StockTextFont& font)
{
    const unsigned checksum = rf::get_file_checksum(font.vf_name);
    if (std::ranges::find(font.checksums, checksum) != font.checksums.end()) {
        return false;
    }
    xlog::info("Detected modded font {} ({:08X})", font.vf_name, checksum);
    return true;
}

bool gr_is_any_stock_text_font_modded()
{
    // No short circuit, so every modded font is logged
    bool any_modded = false;
    for (const auto& font : stock_text_fonts) {
        any_modded |= is_stock_text_font_modded(font);
    }
    return any_modded;
}

FT_Library g_freetype_lib = nullptr;
int g_default_font_id = 0;
std::vector<GrNewFont> g_fonts;

static inline ParsedFontName parse_font_name(std::string_view name)
{
    auto name_splitted = string_split(name, ':');
    auto file_name_sv = name_splitted[0];
    auto size_y_sv = name_splitted.size() > 1 ? name_splitted[1] : "12";
    auto size_x_sv = name_splitted.size() > 2 ? name_splitted[2] : "0";
    auto flags_sv = name_splitted.size() > 3 ? name_splitted[3] : "";
    std::string file_name_str{file_name_sv};
    std::string size_y_str{size_y_sv};
    int size_y = std::stoi(size_y_str);
    std::string size_x_str{size_x_sv};
    int size_x = std::stoi(size_x_str);
    bool digits_only = string_contains(flags_sv, 'd');
    return {file_name_str, size_x, size_y, digits_only};
}

// ============================================================================
// Support for non-Latin scripts (CJK and others)
// ----------------------------------------------------------------------------
// Glyphs used to be indexed by a single byte (char_map_[256]), which can only
// hold the ~220 Windows-1252 characters, so anything outside that came out as
// per-byte mojibake. Glyphs are now keyed by Unicode code point and rasterized
// on demand, so a font covers whatever the text happens to contain.
// ============================================================================

// Windows-1252 text can contain byte pairs that are also valid UTF-8: a word ending
// in an accented capital or a sharp s, followed by an ellipsis or a closing quote.
// Prefer the Windows-1252 reading where the UTF-8 one is not plausible here:
// - U+0700-U+07FF (lead bytes 0xDC-0xDF) are Syriac, Thaana and N'Ko, right-to-left
//   scripts the renderer has no layout for.
// - U+0245 and U+027B are rare letters that collide with E acute before an ellipsis
//   or a closing guillemet.
static bool is_likely_windows_1252_pair(uint32_t cp)
{
    return (cp >= 0x700 && cp <= 0x7FF) || cp == 0x245 || cp == 0x27B;
}

// Decode one UTF-8 code point at pos and advance pos.
// Anything that is not well-formed UTF-8 (stray continuation bytes, truncated or
// overlong sequences, surrogates, values past U+10FFFF) falls back to returning the
// single byte. That both guarantees forward progress and keeps legacy Windows-1252
// text working, since such bytes can still be looked up by their byte value.
static uint32_t utf8_decode(std::string_view text, size_t& pos)
{
    auto byte_at = [&](size_t i) { return static_cast<unsigned char>(text[i]); };
    const unsigned char lead = byte_at(pos);
    const size_t start = pos++;
    uint32_t cp;
    uint32_t min_cp;
    size_t extra;
    if ((lead & 0xE0) == 0xC0) { cp = lead & 0x1Fu; min_cp = 0x80; extra = 1; }
    else if ((lead & 0xF0) == 0xE0) { cp = lead & 0x0Fu; min_cp = 0x800; extra = 2; }
    else if ((lead & 0xF8) == 0xF0) { cp = lead & 0x07u; min_cp = 0x10000; extra = 3; }
    else { return lead; }
    if (text.size() - start <= extra) {
        return lead;
    }
    for (size_t i = 1; i <= extra; ++i) {
        const unsigned char cont = byte_at(start + i);
        if ((cont & 0xC0) != 0x80) {
            return lead;
        }
        cp = (cp << 6) | (cont & 0x3Fu);
    }
    if (cp < min_cp || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF) || is_likely_windows_1252_pair(cp)) {
        return lead;
    }
    pos = start + extra + 1;
    return cp;
}

// Contents of a font file, shared by every size of that font that is still loaded.
static std::shared_ptr<const std::string> load_font_file(const std::string& filename)
{
    static std::unordered_map<std::string, std::weak_ptr<const std::string>> files;
    auto& cached = files[string_to_lower(filename)];
    if (auto data = cached.lock()) {
        return data;
    }
    std::optional<std::string> buffer = read_game_file(filename.c_str());
    if (!buffer) {
        return nullptr;
    }
    auto data = std::make_shared<const std::string>(std::move(*buffer));
    cached = data;
    return data;
}

constexpr int ATLAS_PADDING = 2;

GrNewFont::GrNewFont(std::string_view name) :
    name_{name}
{
    auto [filename, size_x, size_y, digits_only] = parse_font_name(name);
    digits_only_ = digits_only;
    xlog::trace("Loading font {} size {}", filename, size_y);
    file_data_ = load_font_file(filename);
    if (!file_data_) {
        if (rf::File{}.find(filename.c_str())) {
            xlog::error("Cannot read all file bytes of {}", filename);
        }
        else {
            xlog::error("Failed to open file {}", filename);
        }
        throw std::runtime_error{"failed to load font"};
    }

    FT_Error error = FT_New_Memory_Face(g_freetype_lib, reinterpret_cast<const FT_Byte*>(file_data_->data()),
        static_cast<FT_Long>(file_data_->size()), 0, &face_);
    if (error) {
        xlog::error("FT_New_Memory_Face failed: {}", error);
        throw std::runtime_error{"failed to load font"};
    }

    error = FT_Set_Pixel_Sizes(face_, size_x, size_y);
    if (error) {
        FT_Done_Face(face_);
        face_ = nullptr;
        xlog::error("FT_Set_Pixel_Sizes failed: {}", error);
        throw std::runtime_error{"failed to load font"};
    }

    line_spacing_ = face_->size->metrics.height / 64;
    height_ = line_spacing_;
    baseline_y_ = face_->size->metrics.ascender / 64;
    xlog::trace("line_spacing {} height {} baseline_y {}", line_spacing_, height_, baseline_y_);

    // Size a page to hold at least 100 full-width glyphs of this font, or about twice
    // as many Latin letters: small enough that a font using a handful of characters
    // does not reserve megabytes, large enough that ordinary text needs few pages.
    int side = 1;
    while (side < std::max(1, line_spacing_) * 10) {
        side *= 2;
    }
    page_side_ = std::clamp(side, 128, 1024);
}

GrNewFont::~GrNewFont()
{
    if (face_) {
        FT_Done_Face(face_);
    }
}

GrNewFont::GrNewFont(GrNewFont&& other) noexcept :
    name_{std::move(other.name_)},
    file_data_{std::move(other.file_data_)},
    face_{other.face_},
    digits_only_{other.digits_only_},
    height_{other.height_},
    baseline_y_{other.baseline_y_},
    line_spacing_{other.line_spacing_},
    page_side_{other.page_side_},
    pages_{std::move(other.pages_)},
    glyphs_{std::move(other.glyphs_)}
{
    // Moving the owner leaves the backing string in place for FreeType.
    other.face_ = nullptr;
}

GrNewFont& GrNewFont::operator=(GrNewFont&& other) noexcept
{
    if (this != &other) {
        if (face_) {
            FT_Done_Face(face_);
        }
        name_ = std::move(other.name_);
        file_data_ = std::move(other.file_data_);
        face_ = other.face_;
        digits_only_ = other.digits_only_;
        height_ = other.height_;
        baseline_y_ = other.baseline_y_;
        line_spacing_ = other.line_spacing_;
        page_side_ = other.page_side_;
        pages_ = std::move(other.pages_);
        glyphs_ = std::move(other.glyphs_);
        other.face_ = nullptr;
    }
    return *this;
}

// Shelf allocation into the existing pages, creating another when they are full.
// Returns the page index rather than a bitmap handle so the caller can write into
// that page's pixel buffer.
bool GrNewFont::place(int w, int h, int& out_page, int& out_x, int& out_y) const
{
    const int need_w = w + 2 * ATLAS_PADDING;
    const int need_h = h + 2 * ATLAS_PADDING;
    if (need_w > page_side_ || need_h > page_side_) {
        return false;
    }
    for (size_t i = 0; i < pages_.size(); ++i) {
        auto& page = pages_[i];
        if (page.next_x + need_w > page_side_) {
            page.next_x = 0;
            page.next_y += page.row_h;
            page.row_h = 0;
        }
        if (page.next_y + need_h > page_side_) {
            continue;
        }
        out_page = static_cast<int>(i);
        out_x = page.next_x + ATLAS_PADDING;
        out_y = page.next_y + ATLAS_PADDING;
        page.next_x += need_w;
        page.row_h = std::max(page.row_h, need_h);
        return true;
    }

    int bm_handle = rf::bm::create(rf::bm::FORMAT_8888_ARGB, page_side_, page_side_);
    if (bm_handle == -1) {
        xlog::error("bm_create failed for font atlas page {}x{}", page_side_, page_side_);
        return false;
    }
    rf::gr::tcache_add_ref(bm_handle);

    AtlasPage page;
    page.bitmap = bm_handle;
    page.next_x = need_w;
    page.next_y = 0;
    page.row_h = need_h;
    page.dirty = true;
    // Transparent white padding avoids dark fringes when the atlas is filtered.
    page.pixels.assign(static_cast<size_t>(page_side_) * page_side_ * 4, 0xFF);
    for (size_t i = 3; i < page.pixels.size(); i += 4) {
        page.pixels[i] = 0;
    }
    pages_.push_back(std::move(page));

    out_page = static_cast<int>(pages_.size()) - 1;
    out_x = ATLAS_PADDING;
    out_y = ATLAS_PADDING;
    return true;
}

// Push every page whose pixels changed up to its texture. Called before drawing
// rather than from rasterize() so a string that introduces twenty new characters
// costs one upload per page instead of twenty.
void GrNewFont::flush_pages() const
{
    for (auto& page : pages_) {
        if (!page.dirty) {
            continue;
        }
        rf::gr::LockInfo lock;
        if (!rf::gr::lock(page.bitmap, 0, &lock, rf::gr::LOCK_WRITE_ONLY)) {
            xlog::error("gr_lock failed for font atlas page");
            continue;
        }
        bm_convert_format(lock.data, lock.format, page.pixels.data(), rf::bm::FORMAT_8888_ARGB,
            page_side_, page_side_, lock.stride_in_bytes, page_side_ * 4);
        // No mark_texture_dirty here: unlocking already copies the staging surface
        // to the texture, while marking it dirty would make the next frame reload
        // the texture from the bitmap's own pixels, which a user bitmap does not have.
        rf::gr::unlock(&lock);
        page.dirty = false;
    }
}

// Render one code point into a page's pixel buffer. A zeroed GlyphInfo (draws
// nothing, advances nothing) is returned when the character is not available,
// and that is what gets cached so the failure is not retried every frame.
GrNewFont::GlyphInfo GrNewFont::rasterize(uint32_t code_point) const
{
    GlyphInfo info;
    if (digits_only_ && (code_point < '0' || code_point > '9')) {
        return info;
    }

    // The decoder hands back bytes 0x80-0xFF unchanged when they are not part of a
    // UTF-8 sequence. Stock, German and French tables are Windows-1252, so
    // translate those to the code point FreeType expects.
    uint32_t unicode = code_point;
    if (code_point >= 0x80 && code_point <= 0xFF) {
        char raw = static_cast<char>(code_point);
        wchar_t wide = 0;
        if (MultiByteToWideChar(1252, 0, &raw, 1, &wide, 1) == 1 && wide != 0) {
            unicode = static_cast<uint32_t>(wide);
        }
    }

    if (FT_Load_Char(face_, unicode, FT_LOAD_RENDER) != 0) {
        return info;
    }
    FT_GlyphSlot slot = face_->glyph;
    FT_Bitmap& bitmap = slot->bitmap;
    info.advance_x = slot->advance.x >> 6;
    info.x = slot->bitmap_left;
    info.y = -slot->bitmap_top;
    int glyph_w = static_cast<int>(bitmap.width);
    int glyph_h = static_cast<int>(bitmap.rows);
    if (glyph_w <= 0 || glyph_h <= 0) {
        return info;   // whitespace: advances the pen, nothing to blit
    }
    if (!place(glyph_w, glyph_h, info.page, info.bm_x, info.bm_y)) {
        info.page = -1;
        return info;
    }

    auto& page = pages_[info.page];
    const int stride = page_side_ * 4;
    auto* dst_ptr = page.pixels.data() + static_cast<size_t>(info.bm_y) * stride + info.bm_x * 4;
    bm_convert_format(dst_ptr, rf::bm::FORMAT_8888_ARGB, bitmap.buffer, rf::bm::FORMAT_8_ALPHA,
        bitmap.width, bitmap.rows, stride, bitmap.pitch);
    page.dirty = true;

    info.bm_w = glyph_w;
    info.bm_h = glyph_h;
    return info;
}

const GrNewFont::GlyphInfo& GrNewFont::glyph_for(uint32_t code_point) const
{
    auto it = glyphs_.find(code_point);
    if (it == glyphs_.end()) {
        it = glyphs_.emplace(code_point, rasterize(code_point)).first;
    }
    return it->second;
}

void GrNewFont::draw_into_bitmap(int x, int y, int bm_handle, std::string_view text) const
{
    if (text.empty() || bm_handle < 0) {
        return;
    }

    size_t scan_pos = 0;
    while (scan_pos < text.size()) {
        glyph_for(utf8_decode(text, scan_pos));
    }
    for (const auto& page : pages_) {
        if (page.bitmap == bm_handle) {
            return;
        }
    }

    rf::gr::LockInfo dst_lock{};
    if (!rf::gr::lock(bm_handle, 0, &dst_lock, rf::gr::LOCK_READ_ONLY_WRITE)) {
        return;
    }
    ScopeGuard dst_guard{[&] { rf::gr::unlock(&dst_lock); }};

    int pen_x = x;
    const int pen_y = y + baseline_y_;
    size_t char_pos = 0;
    while (char_pos < text.size()) {
        const auto& glyph = glyph_for(utf8_decode(text, char_pos));
        if (glyph.page != -1 && glyph.bm_w > 0) {
            // The CPU copy is authoritative even before the page has been uploaded.
            auto& page = pages_[glyph.page];
            rf::gr::LockInfo src_lock{};
            src_lock.format = rf::bm::FORMAT_8888_ARGB;
            src_lock.data = page.pixels.data();
            src_lock.w = page_side_;
            src_lock.h = page_side_;
            src_lock.stride_in_bytes = page_side_ * 4;
            bm_blend_pixels(dst_lock, pen_x + glyph.x, pen_y + glyph.y, src_lock,
                            glyph.bm_x, glyph.bm_y, glyph.bm_w, glyph.bm_h);
        }
        pen_x += glyph.advance_x;
        if (pen_x >= dst_lock.w) {
            break;
        }
    }
}

// Note.  Mipmaps are not used at this time.
void GrNewFont::draw_3d(
    const rf::Vector3& pos,
    const rf::Matrix3& orient,
    const float scale,
    const std::string_view text,
    const rf::gr::Mode state
) const
{
    size_t scan_pos = 0;
    while (scan_pos < text.size()) {
        glyph_for(utf8_decode(text, scan_pos));
    }
    flush_pages();

    const rf::Vector3 right = orient.rvec * scale;
    const rf::Vector3 up = orient.uvec * scale;

    rf::Vector3 pen_origin = pos - up * static_cast<float>(baseline_y_);

    float pen_x = 0.f;
    size_t char_pos = 0;
    while (char_pos < text.size()) {
        const uint32_t cp = utf8_decode(text, char_pos);
        if (cp == '\n') {
            pen_x = 0.f;
            pen_origin -= up * static_cast<float>(line_spacing_);
            continue;
        }

        const auto& glyph = glyph_for(cp);
        if (glyph.page != -1 && glyph.bm_w > 0 && glyph.bm_h > 0) {
            // Negative `g.y` moves glyph up.
            const rf::Vector3 top_left = pen_origin
                + right
                * (pen_x + static_cast<float>(glyph.x))
                - up
                * static_cast<float>(glyph.y);
            const rf::Vector3 top_right =
                top_left + right * static_cast<float>(glyph.bm_w);
            const rf::Vector3 bottom_left = top_left - up * static_cast<float>(glyph.bm_h);
            const rf::Vector3 bottom_right =
                bottom_left + right * static_cast<float>(glyph.bm_w);

            const rf::Vector3 positions[4] = {
                top_left,
                top_right,
                bottom_right,
                bottom_left
            };

            // Map a quad to our glyph's bitmap.
            const float u0 = glyph.bm_x / static_cast<float>(page_side_);
            const float v0 = glyph.bm_y / static_cast<float>(page_side_);
            const float u1 = (glyph.bm_x + glyph.bm_w) / static_cast<float>(page_side_);
            const float v1 = (glyph.bm_y + glyph.bm_h) / static_cast<float>(page_side_);

            const rf::Vector2 uvs[4] = { {u0, v0}, {u1, v0}, {u1, v1}, {u0, v1} };

            rf::gr::world_poly(
                pages_[glyph.page].bitmap,
                4,
                positions,
                uvs,
                state,
                rf::gr::screen.current_color
            );
        }

        pen_x += static_cast<float>(glyph.advance_x);
    }
}

void GrNewFont::draw(int x, int y, std::string_view text, rf::gr::Mode state) const
{
    if (x == rf::gr::center_x) {
        draw_aligned(rf::gr::ALIGN_CENTER, rf::gr::screen.clip_width / 2, y, text, state);
        return;
    }
    // Rasterize everything this string needs first, then upload the pages that
    // changed, and only then draw. Uploading from inside the drawing loop would
    // mean one full page upload per new character.
    size_t scan_pos = 0;
    while (scan_pos < text.size()) {
        glyph_for(utf8_decode(text, scan_pos));
    }
    flush_pages();

    int pen_x = x;
    int pen_y = y + baseline_y_;
    size_t char_pos = 0;
    while (char_pos < text.size()) {
        uint32_t cp = utf8_decode(text, char_pos);
        if (cp == static_cast<uint32_t>('\n')) {
            pen_x = x;
            pen_y += line_spacing_;
            continue;
        }
        const auto& glyph_info = glyph_for(cp);
        if (glyph_info.page != -1 && glyph_info.bm_w) {
            rf::gr::bitmap_ex(pages_[glyph_info.page].bitmap, pen_x + glyph_info.x, pen_y + glyph_info.y,
                glyph_info.bm_w, glyph_info.bm_h, glyph_info.bm_x, glyph_info.bm_y, state);
        }
        pen_x += glyph_info.advance_x;
    }
    rf::gr::current_string_x = pen_x;
    rf::gr::current_string_y = y;
}

void GrNewFont::draw_aligned(rf::gr::TextAlignment alignment, int x, int y, std::string_view text, rf::gr::Mode state) const
{
    size_t cur_pos = 0;
    while (cur_pos < text.size()) {
        auto line_end_pos = text.find('\n', cur_pos);
        if (line_end_pos == std::string_view::npos) {
            line_end_pos = text.size();
        }
        size_t line_len = line_end_pos - cur_pos;
        auto line = text.substr(cur_pos, line_len);
        cur_pos += line_len + 1;

        int w, h;
        get_size(&w, &h, line);

        int line_x = x;
        if (alignment == rf::gr::ALIGN_CENTER) {
            line_x -= w / 2;
        }
        else if (alignment == rf::gr::ALIGN_RIGHT) {
            line_x -= w;
        }
        draw(line_x, y, line, state);
        y += line_spacing_;
    }
}

void GrNewFont::get_size(int* w, int* h, std::string_view text) const
{
    *w = 0;
    *h = line_spacing_;
    int cur_line_w = 0;
    size_t char_pos = 0;
    while (char_pos < text.size()) {
        uint32_t cp = utf8_decode(text, char_pos);
        if (cp == static_cast<uint32_t>('\n')) {
            *w = std::max(*w, cur_line_w);
            cur_line_w = 0;
            *h += line_spacing_;
            continue;
        }
        cur_line_w += glyph_for(cp).advance_x;
    }
    *w = std::max(*w, cur_line_w);
}

CodeInjection gr_load_font_internal_fix_texture_ref{
    0x0051F429,
    [](auto& regs) {
        auto gr_tcache_add_ref = addr_as_ref<void(int bm_handle)>(0x0050E850);
        gr_tcache_add_ref(regs.eax);
    },
};

void init_freetype_lib()
{
    FT_Error error = FT_Init_FreeType(&g_freetype_lib);
    if (error) {
        xlog::error("FT_Init_FreeType failed: {}", error);
    }
}

int gr_font_get_default()
{
    return g_default_font_id;
}

void gr_font_set_default(int font_id)
{
    g_default_font_id = font_id;
}

// (bold, pixel size) of every font handed out by ui_ttf_font, so a caller that has only the
// id can ask for the same face one size down.
static std::unordered_map<int, std::pair<bool, int>> g_ui_ttf_fonts;

int ui_ttf_font(bool bold, int pixel_size)
{
    // Text fitting asks for many sizes every frame; the load below formats a name and scans
    // every loaded font, so known sizes - and failed loads - are answered from here.
    static std::map<std::pair<bool, int>, int> font_ids;
    if (const auto it = font_ids.find({bold, pixel_size}); it != font_ids.end()) {
        return it->second;
    }
    const int font = rf::gr::load_font(std::format("{}font.ttf:{}", bold ? "bold" : "regular", pixel_size).c_str());
    if (font >= 0) {
        g_ui_ttf_fonts[font] = {bold, pixel_size};
    }
    font_ids.emplace(std::pair{bold, pixel_size}, font);
    return font;
}

bool ui_ttf_font_info(int font, bool& bold, int& pixel_size)
{
    const auto it = g_ui_ttf_fonts.find(font);
    if (it == g_ui_ttf_fonts.end()) {
        return false;
    }
    bold = it->second.first;
    pixel_size = it->second.second;
    return true;
}

static int load_ttf_font(const char* name)
{
    for (unsigned i = 0; i < g_fonts.size(); ++i) {
        auto& font = g_fonts[i];
        if (font.get_name() == name) {
            return static_cast<int>(i | TTF_FONT_FLAG);
        }
    }
    try {
        g_fonts.emplace_back(name);
        return static_cast<int>((g_fonts.size() - 1) | TTF_FONT_FLAG);
    }
    catch (std::exception& e) {
        xlog::error("Failed to load font {}: {}", name, e.what());
        return -1;
    }
}

// TrueType font id standing in for a stock .vf, or -1 to load the bitmap font itself.
static int redirect_vf_font(const char* name)
{
    // The scoreboard asks for its default font by name every frame, so the answer is
    // kept: working it out reads the font file and writes to the log.
    static std::array<std::optional<int>, std::size(stock_text_fonts)> redirects;
    for (size_t i = 0; i < std::size(stock_text_fonts); ++i) {
        const auto& font = stock_text_fonts[i];
        if (!string_iequals(name, font.vf_name)) {
            continue;
        }
        if (!redirects[i]) {
            redirects[i] = is_stock_text_font_modded(font) ? -1 : load_ttf_font(font.ttf_name);
            if (*redirects[i] != -1) {
                xlog::info("Redirecting bitmap font {} to {}", font.vf_name, font.ttf_name);
            }
        }
        return *redirects[i];
    }
    return -1;
}

FunHook<int(const char*, int)> gr_init_font_hook{
    0x0051F6E0,
    [](const char *name, int reserved) {
        if (rf::is_dedicated_server) {
           return -1;
        }
        if (string_iends_with(name, ".vf")) {
            const int redirected = redirect_vf_font(name);
            return redirected != -1 ? redirected : gr_init_font_hook.call_target(name, reserved);
        }
        return load_ttf_font(name);
    },
};

FunHook<bool(const char*)> gr_set_default_font_hook{
    0x0051FE20,
    [](const char* name) {
        int font = rf::gr::load_font(name, -1);
        if (font >= 0) {
            g_default_font_id = font;
            return true;
        }
        return false;
    },
};

// A bad font id is typically a stuck value in a HUD element, so it recurs every frame.
// The log appender flushes synchronously, so reporting it unconditionally would be
// thousands of disk writes per second. Report each distinct id once.
static bool report_bad_font_id_once(int font_num)
{
    static std::unordered_set<int> reported;
    return reported.insert(font_num).second;
}

static const GrNewFont* resolve_ttf_font(const int font_num, const char* const caller) {
    if (font_num & TTF_FONT_FLAG) {
        const unsigned idx = static_cast<unsigned>(font_num & ~TTF_FONT_FLAG);
        if (idx >= g_fonts.size()) {
            if (report_bad_font_id_once(font_num)) {
                xlog::error(
                    "{}: bad TTF font id {:#x} (have {})",
                    caller,
                    font_num,
                    g_fonts.size()
                );
            }
        } else {
            return &g_fonts[idx];
        }
    }
    return nullptr;
}

FunHook<int(int)> gr_get_font_height_hook{
    0x0051F4D0,
    [] (int font_num) {
        if (font_num == -1) {
            font_num = g_default_font_id;
        }
        if (font_num & TTF_FONT_FLAG) {
            const GrNewFont* const font =
                resolve_ttf_font(font_num, "gr_get_font_height_hook");
            if (font) {
                return font->get_height();
            } else {
                return 0;
            } 
        } else {
            return gr_get_font_height_hook.call_target(font_num);
        }
    },
};

FunHook<void(int, int, int, const char*, int)> gr_string_render_into_bitmap_hook{
    0x005203A0,
    [] (
        const int x,
        const int y,
        const int bm_handle,
        const char* const text,
        int font_num
    ) {
        if (font_num == -1) {
            font_num = g_default_font_id;
        }
        if (font_num & TTF_FONT_FLAG) {
            const GrNewFont* const font =
                resolve_ttf_font(font_num, "gr_string_render_into_bitmap_hook");
            if (font) {
                font->draw_into_bitmap(x, y, bm_handle, text);
            }
        } else {
            gr_string_render_into_bitmap_hook
                .call_target(x, y, bm_handle, text, font_num);
        }
    },
};

FunHook<
    void(const rf::Vector3*, const rf::Matrix3*, float, const char*, int, rf::gr::Mode)
> gr_string_3d_hook{
    0x00520020,
    [] (
        const rf::Vector3* const pos,
        const rf::Matrix3* const orient,
        const float scale,
        const char* const s,
        int font_num,
        const rf::gr::Mode mode
    ) {
        if (font_num == -1) {
            font_num = g_default_font_id;
        }
        if (font_num & TTF_FONT_FLAG) {
            const GrNewFont* const font =
                resolve_ttf_font(font_num, "gr_string_3d_hook");
            if (font) {
                font->draw_3d(*pos, *orient, scale, s, mode);
            }
        } else {
            // Stock centers each glyph upon a pen advanced by its spacing, so proportional
            // glyphs are mis-spaced; but `draw_3d` anchors at the top-left, like `draw`.
            gr_string_3d_hook.call_target(pos, orient, scale, s, font_num, mode);
        }
    },
};

FunHook<void(int, int, const char*, int, rf::gr::Mode)> gr_string_hook{
    0x0051FEB0,
    [] (
        const int x,
        const int y,
        const char* const text,
        int font_num,
        const rf::gr::Mode mode
    ) {
        if (font_num == -1) {
            font_num = g_default_font_id;
        }
        if (font_num & TTF_FONT_FLAG) {
            const GrNewFont* const font =
                resolve_ttf_font(font_num, "gr_string_hook");
            if (font) {
                font->draw(x, y, text, mode);
            }
        } else {
            gr_string_hook.call_target(x, y, text, font_num, mode);
        }
    },
};

FunHook<void(int*, int*, const char*, int, int)> gr_get_string_size_hook{
    0x0051F530,
    [](int *out_width, int *out_height, const char *text, int text_len, int font_num) {
        if (font_num == -1) {
            font_num = g_default_font_id;
        }
        if (font_num & TTF_FONT_FLAG) {
            const GrNewFont* const font =
                resolve_ttf_font(font_num, "gr_get_string_size_hook");
            if (font) {
                std::string_view text_sv{};
                if (text_len < 0) {
                    text_sv = std::string_view{text};
                } else {
                    text_sv = std::string_view{text, static_cast<size_t>(text_len)};
                }
                font->get_size(out_width, out_height, text_sv);
            } else {
                *out_width = 0;
                *out_height = 0;
            }
        } else {
            gr_get_string_size_hook
                .call_target(out_width, out_height, text, text_len, font_num);
        }
    },
};

CodeInjection gr_create_font_increment_number_injection{
    0x0051F800,
    []() {
        rf::gr::num_fonts++;
    },
};

// Byte offset where the last character of text starts, using the same rules the
// renderer decodes with. A backward scan over 0x80-0xBF would be wrong: those are
// UTF-8 continuation bytes, but they are also perfectly ordinary Windows-1252
// characters - the bullet at 0x95 and the automated chat prefix at 0xA6 among them -
// and the decoder hands such bytes back as single characters. Scanning forward means
// whatever the renderer treats as one character is what gets trimmed.
size_t gr_last_code_point_offset(std::string_view text)
{
    size_t pos = 0;
    size_t last = 0;
    while (pos < text.size()) {
        last = pos;
        utf8_decode(text, pos);
    }
    return last;
}

// Byte offset just past the character that starts at pos, by the same rules.
size_t gr_next_code_point_offset(std::string_view text, size_t pos)
{
    if (pos >= text.size()) {
        return text.size();
    }
    utf8_decode(text, pos);
    return pos;
}

int gr_fit_string(
    std::string& text,
    const int max_width,
    const int font_id,
    const std::string_view suffix
) {
    auto [text_w, text_h] = rf::gr::get_string_size(text, font_id);
    if (text_w <= max_width) {
        return text_w;
    }

    const auto [suffix_w, suffix_h] = rf::gr::get_string_size(suffix, font_id);
    if (suffix_w > max_width) {
        return text_w;
    }

    while (!text.empty() && (text_w + suffix_w > max_width || text.back() == ' ')) {
        // Trim whole code points, otherwise a multi-byte character gets cut in half
        text.erase(gr_last_code_point_offset(text));
        const auto [new_w, new_h] = rf::gr::get_string_size(text, font_id);
        text_w = new_w;
    }

    text.append(suffix);
    return text_w + suffix_w;
};


// ---- CJK aware line breaking ----
// See gr_split_str_hook below. Break opportunities follow the usual CJK rules: a line
// may break between two ideographs, but never before closing punctuation nor after
// opening punctuation.
static bool cjk_breakable(uint32_t cp)
{
    return (cp >= 0x2E80 && cp <= 0x9FFF)      // radicals, punctuation, kana, ideographs
        || (cp >= 0xF900 && cp <= 0xFAFF)      // compatibility ideographs
        || (cp >= 0xFF00 && cp <= 0xFF60)      // fullwidth forms
        || (cp >= 0x20000 && cp <= 0x3FFFF);   // supplementary ideographs
}

static bool cjk_no_break_before(uint32_t cp)
{
    switch (cp) {
    case 0x3001: case 0x3002: case 0xFF0C: case 0xFF0E:                 // commas, full stops
    case 0xFF1A: case 0xFF1B: case 0xFF01: case 0xFF1F: case 0xFF05:    // : ; ! ? %
    case 0x3009: case 0x300B: case 0x300D: case 0x300F: case 0x3011:    // closing brackets
    case 0x3015: case 0x3017: case 0x3019: case 0x301B:
    case 0xFF09: case 0xFF3D: case 0xFF5D: case 0xFF60:
    case 0x2019: case 0x201D: case 0x301E: case 0x301F:                 // closing quotes
    case 0x2014: case 0x2026: case 0x00B7: case 0xFF5E: case 0x301C:    // dashes, ellipsis, middle dot
    case 0x3005: case 0x303B: case 0x309D: case 0x309E:                 // iteration marks
    case 0x30FB: case 0x30FC: case 0x30FD: case 0x30FE:
    case 0x3041: case 0x3043: case 0x3045: case 0x3047: case 0x3049:    // small kana
    case 0x3063: case 0x3083: case 0x3085: case 0x3087: case 0x308E:
    case 0x30A1: case 0x30A3: case 0x30A5: case 0x30A7: case 0x30A9:
    case 0x30C3: case 0x30E3: case 0x30E5: case 0x30E7: case 0x30EE:
    case 0x30F5: case 0x30F6:
        return true;
    default:
        return false;
    }
}

static bool cjk_no_break_after(uint32_t cp)
{
    switch (cp) {
    case 0x3008: case 0x300A: case 0x300C: case 0x300E: case 0x3010:    // opening brackets
    case 0x3014: case 0x3016: case 0x3018: case 0x301A:
    case 0xFF08: case 0xFF3B: case 0xFF5B: case 0xFF5F:
    case 0x2018: case 0x201C: case 0x301D:                              // opening quotes
        return true;
    default:
        return false;
    }
}

// Whether a line may break between two adjacent characters without a space there.
static bool cjk_can_break_between(uint32_t prev, uint32_t next)
{
    return next != ' ' && !cjk_no_break_after(prev) && !cjk_no_break_before(next)
        && (cjk_breakable(prev) || cjk_breakable(next));
}

// Length of the leading part of word that has to stay on one line. The whole word for
// scripts that only break at spaces.
size_t gr_unbreakable_prefix_length(std::string_view word)
{
    if (word.empty()) {
        return 0;
    }
    size_t pos = 0;
    uint32_t prev = utf8_decode(word, pos);
    while (pos < word.size()) {
        size_t next = pos;
        const uint32_t cp = utf8_decode(word, next);
        if (cjk_can_break_between(prev, cp)) {
            return pos;
        }
        prev = cp;
        pos = next;
    }
    return word.size();
}

// Replacement for the engine's gr_split_str. Fills offset_array/len_array with byte
// offsets and lengths of each line and returns the line count, same contract as the
// original. unk_char is ignored: its meaning in the original is unclear and every
// caller we can see passes 0. A newline always breaks, as it did before.
FunHook<int(int*, int*, char*, int, int, char, int)> gr_split_str_hook{
    0x00520810,
    [](int* len_array, int* offset_array, char* text, int max_w, int max_lines, char unk_char,
       int font_num) -> int {
        static_cast<void>(unk_char);
        if (!text || !len_array || !offset_array || max_lines <= 0 || max_w <= 0) {
            return 0;
        }
        const std::string_view sv{text};
        int n_lines = 0;
        size_t line_start = 0;
        size_t pos = 0;
        int line_w = 0;
        size_t break_end = 0;   // where the line would end if we break here
        size_t break_next = 0;  // where the following line would start
        uint32_t prev_cp = 0;
        size_t prev_pos = 0;

        auto emit = [&](size_t end, size_t next) {
            offset_array[n_lines] = static_cast<int>(line_start);
            len_array[n_lines] = static_cast<int>(end - line_start);
            ++n_lines;
            line_start = next;
            pos = next;
            line_w = 0;
            break_end = 0;
            break_next = 0;
            prev_cp = 0;
            prev_pos = 0;
        };

        while (pos < sv.size() && n_lines < max_lines) {
            size_t next = pos;
            const uint32_t cp = utf8_decode(sv, next);

            if (cp == static_cast<uint32_t>('\n')) {
                emit(pos, next);
                continue;
            }

            // Record a break opportunity for the pair (prev_cp, cp) before placing cp,
            // so that when cp turns out not to fit we already know where to cut.
            if (prev_cp == static_cast<uint32_t>(' ')) {
                break_end = prev_pos;   // the space itself is dropped
                break_next = pos;
            }
            else if (prev_cp && cjk_can_break_between(prev_cp, cp)) {
                break_end = pos;
                break_next = pos;
            }

            const int cw = rf::gr::get_string_size(sv.substr(pos, next - pos), font_num).first;
            if (line_w + cw > max_w && pos > line_start) {
                if (cp == static_cast<uint32_t>(' ')) {
                    // Everything before the space fits, so break here and drop the space
                    emit(pos, next);
                }
                else if (break_end > line_start) {
                    emit(break_end, break_next);
                }
                else {
                    emit(pos, pos);   // one word wider than the whole line: hard cut
                }
                continue;
            }

            line_w += cw;
            prev_cp = cp;
            prev_pos = pos;
            pos = next;
        }

        if (line_start < sv.size() && n_lines < max_lines) {
            offset_array[n_lines] = static_cast<int>(line_start);
            len_array[n_lines] = static_cast<int>(sv.size() - line_start);
            ++n_lines;
        }
        return n_lines;
    },
};

void gr_font_apply_patch()
{
    // Fix font texture leak
    // Original code sets bitmap handle in all fonts to -1 on level unload. On next font usage the font bitmap is reloaded.
    // Note: font bitmaps are dynamic (USERBMAP) so they cannot be found by name unlike normal bitmaps.
    AsmWriter(0x0051F3E0).ret();
    gr_load_font_internal_fix_texture_ref.install();

    // Support TrueType fonts
    gr_init_font_hook.install();
    gr_set_default_font_hook.install();
    gr_get_font_height_hook.install();
    gr_string_render_into_bitmap_hook.install();
    gr_string_3d_hook.install();
    gr_string_hook.install();
    gr_get_string_size_hook.install();
    gr_split_str_hook.install();
    init_freetype_lib();

    // Do not increament number of loaded fonts before a successful load
    // Fixes slots being exhausted if font cannot be loaded
    gr_create_font_increment_number_injection.install();
    AsmWriter{0x0051F7D8, 0x0051F7E3}.nop();
}
