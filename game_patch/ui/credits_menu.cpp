#include <algorithm>
#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <toml++/toml.hpp>
#include <xlog/xlog.h>
#include <common/utils/string-utils.h>
#include "credits_menu.h"
#include "column_menu.h"
#include "menu_shell.h"
#include "settings_skin.h"
#include "ui_kit.h"
#include "../misc/vpackfile.h"
#include "../rf/gr/gr.h"
#include "../rf/gr/gr_font.h"
#include "../rf/input.h"
#include "../rf/localize.h"
#include "../rf/os/frametime.h"
#include "../rf/os/os.h"

namespace
{

enum class CreditsList
{
    alpine,
    red_faction,
};

// One group of lines, each part optional, drawn in this order.
struct CreditsBlock
{
    std::string title;   // opens a group of blocks
    std::string heading; // the role the names below it had
    std::vector<std::string> names;
    std::vector<std::pair<std::string, std::string>> roles; // a name and its part, side by side
    std::string text;
    std::string by; // the text's author
};

// Scrolls the panel until the player scrolls it, starting over from the top after a hold at the end.
struct AutoScroll
{
    bool on = true;
    bool at_end = false;
    float wait = 0.0f;
};

// Relative to the text column's top-left. Wrapping every line is too slow to redo twice a frame, so it is kept until
// the list, the width or the fonts change.
struct CreditsLayout
{
    const std::vector<CreditsBlock>* blocks = nullptr;
    int width = 0;
    int body_font = -1;
    std::vector<UiTextLine> lines;
    int height = 0;
};

class CreditsPanel final : public ColumnPanel
{
public:
    explicit CreditsPanel(CreditsList list) : list_{list} {}
    [[nodiscard]] CreditsList list() const
    {
        return list_;
    }
    [[nodiscard]] bool is_open() const override;
    void open() override;
    // One list is always picked; picking another is what closes this one.
    void close() override {}
    // Esc leaves the screen.
    bool back() override
    {
        return false;
    }
    void build(UiContext& ctx, const MenuPanel& panel, const MenuFonts& fonts) override;
    bool key(UiContext& ctx, int key) override;

private:
    CreditsList list_;
};

} // namespace

constexpr const char* alpine_filename = "af_credits.toml";

constexpr int list_count = 2;
// The column's labels, broken alike; the panel heading shows them on one line.
constexpr std::array<const char*, list_count> list_labels{"ALPINE\nFACTION", "RED\nFACTION"};
constexpr std::array<const char*, list_count> list_headings{"ALPINE FACTION", "RED FACTION"};
constexpr std::array<rf::Key, list_count> list_hotkeys{rf::KEY_A, rf::KEY_R};

// The column's Back slot, after the lists.
constexpr int back_action = list_count;

// Reference pixels a second, and the seconds held before the scroll sets off and at the end before it starts over.
constexpr float auto_scroll_speed = 30.0f;
constexpr float auto_scroll_start_delay = 2.0f;
constexpr float auto_scroll_end_hold = 4.0f;

static ColumnMenu g_menu;
static bool g_active = false;
// The list on screen, which a list change replaces once its panel has slid out, and the one the column picked.
static CreditsList g_list = CreditsList::alpine;
static CreditsList g_picked = CreditsList::alpine;
static std::array<std::optional<std::vector<CreditsBlock>>, list_count> g_blocks;
static CreditsLayout g_layout;

static float g_scroll = 0.0f;
// The view's height, as the latest pass laid it out, for the paging keys.
static int g_page_h = 0;
static AutoScroll g_auto;

static std::array<CreditsPanel, list_count> g_panels{
    CreditsPanel{CreditsList::alpine},
    CreditsPanel{CreditsList::red_faction},
};

static int list_index(CreditsList list)
{
    return static_cast<int>(list);
}

// ---------------------------------------------------------------------------
// Loading
// ---------------------------------------------------------------------------

static std::vector<CreditsBlock> load_alpine_credits()
{
    std::vector<CreditsBlock> blocks;
    const std::optional<std::string> content = read_game_file(alpine_filename);
    if (!content) {
        xlog::warn("[Credits] {} not found", alpine_filename);
        return blocks;
    }
    toml::table root;
    try {
        root = toml::parse(*content, std::string{alpine_filename});
    }
    catch (const toml::parse_error& err) {
        xlog::error("[Credits] Failed to parse {}: {}", alpine_filename, err.description());
        return blocks;
    }
    const toml::array* sections = root["section"].as_array();
    if (!sections) {
        return blocks;
    }
    for (const toml::node& node : *sections) {
        const toml::table* t = node.as_table();
        if (!t) {
            continue;
        }
        CreditsBlock b;
        b.title = (*t)["title"].value_or(std::string{});
        b.heading = (*t)["heading"].value_or(std::string{});
        b.text = (*t)["text"].value_or(std::string{});
        b.by = (*t)["by"].value_or(std::string{});
        if (const toml::array* names = (*t)["names"].as_array()) {
            for (const toml::node& name : *names) {
                if (const std::optional<std::string> s = name.value<std::string>()) {
                    b.names.push_back(*s);
                }
            }
        }
        if (const toml::array* roles = (*t)["roles"].as_array()) {
            for (const toml::node& role : *roles) {
                const toml::array* pair = role.as_array();
                if (pair && pair->size() == 2) {
                    b.roles.emplace_back((*pair)[0].value_or(std::string{}), (*pair)[1].value_or(std::string{}));
                }
            }
        }
        blocks.push_back(std::move(b));
    }
    return blocks;
}

// "Dale Inghram......Parker": a name and a part joined by a run of dots.
static std::optional<std::pair<std::string, std::string>> split_role(std::string_view line)
{
    const std::size_t dots = line.find("...");
    if (dots == std::string_view::npos || dots == 0) {
        return std::nullopt;
    }
    const std::size_t part = line.find_first_not_of('.', dots);
    if (part == std::string_view::npos) {
        return std::nullopt;
    }
    return std::pair{std::string{trim(line.substr(0, dots))}, std::string{trim(line.substr(part))}};
}

// credits.tbl is plain lines in blank-line separated groups: a role and its names, a lone line opening a group of
// roles, a dedication or a paragraph, or a cast list.
static CreditsBlock parse_stock_group(const std::vector<std::string_view>& lines)
{
    // Longer than any role or name the stock file has.
    constexpr std::size_t prose_len = 48;
    CreditsBlock b;
    if (lines.size() == 1) {
        const std::string_view line = lines[0];
        const std::size_t dash = line.rfind(" - ");
        if (dash != std::string_view::npos) {
            b.text = trim(line.substr(0, dash));
            b.by = trim(line.substr(dash + 3));
        }
        else if (line.size() > prose_len) {
            b.text = line;
        }
        else {
            b.title = line.ends_with(':') ? line.substr(0, line.size() - 1) : line;
        }
        return b;
    }
    if (std::ranges::all_of(lines, [](std::string_view l) { return split_role(l).has_value(); })) {
        for (std::string_view line : lines) {
            b.roles.push_back(*split_role(line));
        }
        return b;
    }
    if (lines[0].size() > prose_len) {
        for (std::string_view line : lines) {
            if (!b.text.empty()) {
                b.text += ' ';
            }
            b.text += line;
        }
        return b;
    }
    b.heading = lines[0];
    for (std::size_t i = 1; i < lines.size(); ++i) {
        b.names.emplace_back(lines[i]);
    }
    return b;
}

static std::vector<CreditsBlock> load_stock_credits()
{
    std::vector<CreditsBlock> blocks;
    const char* filename = credits_tbl_filename();
    const std::optional<std::string> content = read_game_file(filename);
    if (!content) {
        xlog::warn("[Credits] Could not read {}", filename);
        return blocks;
    }
    // The stock credits' language sections; another language reads the file from its start.
    constexpr std::array<const char*, 3> sections{"#English", "#German", "#French"};
    const int lang = rf::get_language();
    const char* section = lang >= 0 && lang < static_cast<int>(sections.size()) ? sections[lang] : nullptr;
    bool in_section = !section;

    std::vector<std::string_view> group;
    const auto flush = [&] {
        if (!group.empty()) {
            blocks.push_back(parse_stock_group(group));
            group.clear();
        }
    };
    std::string_view rest = *content;
    while (!rest.empty()) {
        const std::size_t end = rest.find('\n');
        const std::string_view line = trim(rest.substr(0, end));
        rest = end == std::string_view::npos ? std::string_view{} : rest.substr(end + 1);
        if (line.starts_with('#')) {
            if (section && string_iequals(line, section)) {
                in_section = true;
            }
            else if (in_section && string_istarts_with(line, "#End")) {
                break;
            }
            continue;
        }
        if (!in_section) {
            continue;
        }
        if (line.empty()) {
            flush();
        }
        else {
            group.push_back(line);
        }
    }
    flush();
    return blocks;
}

static const std::vector<CreditsBlock>& credits_blocks(CreditsList list)
{
    std::optional<std::vector<CreditsBlock>>& blocks = g_blocks[list_index(list)];
    if (!blocks) {
        blocks = list == CreditsList::alpine ? load_alpine_credits() : load_stock_credits();
    }
    return *blocks;
}

// ---------------------------------------------------------------------------
// Layout
// ---------------------------------------------------------------------------

// The small words joining names.
static bool is_connector(std::string_view name)
{
    return string_iequals(name, "with") || string_iequals(name, "and");
}

static bool is_title_only(const CreditsBlock& b)
{
    return !b.title.empty() && b.heading.empty() && b.names.empty() && b.roles.empty() && b.text.empty();
}

static const CreditsLayout& layout_credits(const UiContext& ctx, const std::vector<CreditsBlock>& blocks, int w,
                                           const MenuFonts& fonts)
{
    CreditsLayout& lay = g_layout;
    if (lay.blocks == &blocks && lay.width == w && lay.body_font == fonts.body) {
        return lay;
    }
    lay = CreditsLayout{&blocks, w, fonts.body, {}, 0};
    const auto s = [&](float v) { return skin_px(ctx, v); };
    const int mid = w / 2;
    const int body_h = rf::gr::get_font_height(fonts.body);
    const int caption_h = rf::gr::get_font_height(fonts.caption);
    const int name_h = rf::gr::get_font_height(fonts.name);
    int y = s(16.0f);
    const auto push = [&](std::string text, int x, int font, rf::Color color, rf::gr::TextAlignment align) {
        lay.lines.push_back(UiTextLine{.text = std::move(text), .x = x, .y = y, .font = font, .color = color,
                                       .align = align});
    };
    const auto push_wrapped = [&](std::string_view text, int font, rf::Color color, int line_h) {
        for (std::string& line : ui_wrap_text(text, w, font)) {
            push(std::move(line), mid, font, color, rf::gr::ALIGN_CENTER);
            y += line_h;
        }
    };

    for (std::size_t i = 0; i < blocks.size(); ++i) {
        const CreditsBlock& b = blocks[i];
        // A title alone is spaced by its own rule from the block it opens.
        if (i > 0 && !is_title_only(blocks[i - 1])) {
            y += b.title.empty() ? s(22.0f) : s(40.0f);
        }
        if (!b.title.empty()) {
            push_wrapped(b.title, fonts.name, skin::txt_hi, name_h);
            y += s(6.0f);
            lay.lines.push_back(UiTextLine{.x = mid - w / 6, .y = y, .color = skin::border, .rule = true, .w = w / 3});
            y += s(16.0f);
        }
        if (!b.heading.empty()) {
            push_wrapped(b.heading, fonts.body, skin::badge_sp, body_h);
            y += s(4.0f);
        }
        for (const std::string& name : b.names) {
            if (is_connector(name)) {
                push_wrapped(name, fonts.caption, skin::txt_hint, caption_h);
            }
            else {
                push_wrapped(name, fonts.body, skin::txt_hi, body_h);
            }
        }
        if (!b.roles.empty()) {
            const int gap = s(16.0f);
            const int col_w = std::max(1, (w - gap) / 2);
            for (const auto& [name, part] : b.roles) {
                const std::vector<std::string> left = ui_wrap_text(name, col_w, fonts.body);
                const std::vector<std::string> right = ui_wrap_text(part, col_w, fonts.body);
                const int row_y = y;
                for (std::size_t l = 0; l < left.size(); ++l) {
                    y = row_y + static_cast<int>(l) * body_h;
                    push(left[l], mid - gap / 2, fonts.body, skin::txt_hi, rf::gr::ALIGN_RIGHT);
                }
                for (std::size_t r = 0; r < right.size(); ++r) {
                    y = row_y + static_cast<int>(r) * body_h;
                    push(right[r], mid + gap / 2, fonts.body, skin::txt, rf::gr::ALIGN_LEFT);
                }
                y = row_y + static_cast<int>(std::max({left.size(), right.size(), std::size_t{1}})) * body_h;
            }
        }
        const std::vector<std::string> paragraphs = ui_split_paragraphs(b.text);
        if (!paragraphs.empty() && (!b.heading.empty() || !b.names.empty() || !b.roles.empty())) {
            y += s(6.0f);
        }
        for (std::size_t p = 0; p < paragraphs.size(); ++p) {
            if (p > 0) {
                y += body_h / 2;
            }
            push_wrapped(paragraphs[p], fonts.body, skin::txt, body_h);
        }
        if (!b.by.empty()) {
            y += s(2.0f);
            push_wrapped("- " + b.by, fonts.caption, skin::txt_hint, caption_h);
        }
    }
    lay.height = y + s(24.0f);
    return lay;
}

// ---------------------------------------------------------------------------
// Panel
// ---------------------------------------------------------------------------

static void restart_auto_scroll()
{
    g_scroll = 0.0f;
    g_auto = AutoScroll{true, false, auto_scroll_start_delay};
}

// Once a frame, in the hit-test pass.
static void step_auto_scroll(float max_scroll, float speed)
{
    if (!g_auto.on) {
        return;
    }
    if (g_auto.wait > 0.0f) {
        g_auto.wait -= rf::frametime;
        return;
    }
    if (g_auto.at_end) {
        restart_auto_scroll();
        return;
    }
    g_scroll = std::min(g_scroll + speed * rf::frametime, max_scroll);
    if (g_scroll >= max_scroll) {
        g_auto.at_end = true;
        g_auto.wait = auto_scroll_end_hold;
    }
}

static void build_credits_panel(UiContext& ctx, const MenuPanel& panel, const MenuFonts& fonts)
{
    const auto s = [&](float v) { return skin_px(ctx, v); };
    const UiRect& body = panel.body;
    if (ctx.draw) {
        menu_draw_panel_heading(ctx, panel, list_headings[list_index(g_list)], fonts.heading);
        skin_slot(ctx, body.x, body.y, body.w, body.h);
    }
    const std::vector<CreditsBlock>& blocks = credits_blocks(g_list);
    if (blocks.empty()) {
        if (ctx.draw) {
            rf::gr::set_color(skin::txt_hint);
            rf::gr::string_aligned(rf::gr::ALIGN_CENTER, body.x + body.w / 2,
                                   body.y + (body.h - rf::gr::get_font_height(fonts.body)) / 2, "Nothing to show",
                                   fonts.body);
        }
        return;
    }

    const UiRect view{body.x + s(4.0f), body.y + s(4.0f), body.w - s(8.0f), body.h - s(8.0f)};
    if (view.h <= 0) {
        return;
    }
    // Clear of the scrollbar on both sides, so the column stays centred in the well.
    const int inset = ui_scrollbar_width(ctx) + s(16.0f);
    const int text_x = view.x + inset;
    const int text_w = std::max(s(80.0f), view.w - 2 * inset);
    const CreditsLayout& lay = layout_credits(ctx, blocks, text_w, fonts);
    const float max_scroll = static_cast<float>(std::max(0, lay.height - view.h));
    const UiId id = ui_id("credits_scroll");
    g_page_h = view.h;

    if (!ctx.draw) {
        step_auto_scroll(max_scroll, static_cast<float>(s(auto_scroll_speed)));
        // The wheel, a controller, a click on the bar or a drag of its thumb hands the scroll to the player.
        const UiScrollbarGeometry bar = ui_scrollbar_geometry(ctx, view, lay.height, g_scroll);
        const bool wheel = ctx.wheel != 0 && ctx.popup_id() == 0 && ui_point_in(ctx.mx, ctx.my, view);
        const bool analog = ctx.analog_scroll != 0.0f && ctx.popup_id() == 0;
        const bool bar_click = ctx.click && ui_point_in(ctx.mx, ctx.my, bar.gutter);
        if (max_scroll > 0.0f && (wheel || analog || bar_click)) {
            g_auto.on = false;
        }
    }

    const int line_step = rf::gr::get_font_height(fonts.body);
    UiScrollRegion region = ui_scroll_begin(ctx, view, lay.height, g_scroll, line_step * 2, id, true);
    if (ctx.draw) {
        ui_draw_text_lines(ctx, lay.lines, text_x, region.start_y(), view, std::max(1, s(1.0f)));
    }
    ui_scroll_end(ctx, region);
    if (!ctx.draw && ctx.captured_id() == id) {
        g_auto.on = false;
    }
    if (ctx.draw) {
        skin_scrollbar(ctx, view, lay.height, g_scroll, ctx.captured_id() == id);
    }
}

bool CreditsPanel::is_open() const
{
    return g_picked == list_;
}

void CreditsPanel::open()
{
    g_picked = list_;
}

void CreditsPanel::build(UiContext& ctx, const MenuPanel& panel, const MenuFonts& fonts)
{
    build_credits_panel(ctx, panel, fonts);
}

bool CreditsPanel::key(UiContext&, int key)
{
    const float page = static_cast<float>(std::max(1, g_page_h - g_page_h / 8));
    switch (key & rf::KEY_MASK) {
        case rf::KEY_PAGEUP:
            g_scroll -= page;
            break;
        case rf::KEY_PAGEDOWN:
            g_scroll += page;
            break;
        case rf::KEY_HOME:
            g_scroll = 0.0f;
            break;
        case rf::KEY_END:
            // Clamped to the end by the next pass.
            g_scroll = static_cast<float>(g_layout.height);
            break;
        default:
            return false;
    }
    g_scroll = std::max(g_scroll, 0.0f);
    g_auto.on = false;
    return true;
}

static void run_column_action(int action)
{
    if (!g_menu.jump_action()) {
        ui_play_click();
    }
    if (action == back_action) {
        g_menu.request_close();
        return;
    }
    // Picking the panel's own list again turns a slide-out around.
    g_menu.open_panel(&g_panels[action]);
}

static void __cdecl key_callback(int key)
{
    g_menu.key(key);
}

static void advance_animation()
{
    g_menu.step();
    // The list changes at the turn of the slide, and starts scrolling itself again.
    const auto* shown = static_cast<const CreditsPanel*>(g_menu.shown_panel());
    if (shown && shown->list() != g_list) {
        g_list = shown->list();
        restart_auto_scroll();
    }
}

void credits_menu_open()
{
    g_active = true;
    // Each visit opens on Alpine Faction's credits.
    g_list = CreditsList::alpine;
    g_picked = CreditsList::alpine;
    restart_auto_scroll();
    std::vector<ColumnButton> buttons;
    for (int i = 0; i < list_count; ++i) {
        buttons.push_back(ColumnButton{i, list_labels[i], list_hotkeys[i], true});
    }
    g_menu.enter(menu_stock_label(rf::strings::credits), std::move(buttons),
                 ColumnButton{back_action, menu_stock_label(rf::strings::back), rf::KEY_B}, back_action);
    for (int i = 0; i < list_count; ++i) {
        g_menu.add_panel(&g_panels[i], i);
    }
    g_menu.seat_panel(&g_panels[list_index(CreditsList::alpine)]);
}

bool credits_menu_is_active()
{
    return g_active;
}

void credits_menu_do_frame(bool paused)
{
    advance_animation();

    // paused = 1 means a stock popup owns input this frame; it renders after us and on top.
    if (!paused) {
        if (const std::optional<int> action = g_menu.input(key_callback)) {
            run_column_action(*action);
        }
    }

    g_menu.draw();

    if (g_menu.is_closed()) {
        credits_menu_release();
    }
}

void credits_menu_release()
{
    g_active = false;
    g_layout = CreditsLayout{};
}
