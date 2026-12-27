#include <algorithm>
#include <cmath>
#include <format>
#include <iterator>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>
#include <toml++/toml.hpp>
#include <common/utils/string-utils.h>
#include <xlog/xlog.h>
#include "subtitles.h"
#include "hud.h"
#include "hud_internal.h"
#include "../misc/alpine_settings.h"
#include "../misc/settings_registry.h"
#include "../misc/vpackfile.h"
#include "../os/console.h"
#include "../sound/sound.h"
#include "../ui/ui_kit.h"
#include "../rf/gr/gr_font.h"
#include "../rf/hud.h"
#include "../rf/misc.h"
#include "../rf/os/frametime.h"
#include "../rf/sound/sound.h"

constexpr const char* npc_subtitle_base_name = "af_npc_subtitles";
constexpr const char* cutscene_subtitle_base_name = "af_cutscene_subtitles";
constexpr int npc_subtitle_max_lines = 3;
constexpr rf::Color subtitle_color{255, 255, 255, 255};
constexpr rf::Color subtitle_bark_color{185, 185, 185, 255};

namespace
{
struct NpcSubtitle
{
    std::string text;
    bool is_bark;
};

struct NpcSubtitleLine
{
    std::string text;
    int expire_ms = 0;
    bool is_bark = false;
};

struct CutscenePhrase
{
    int start_ms;
    int end_ms;
    std::string text;
};
} // namespace

static NpcSubtitleLine g_npc_subtitle_queue[npc_subtitle_max_lines];
static const std::vector<CutscenePhrase>* g_cutscene_phrases = nullptr;
static int g_cutscene_started_ms = 0;

static const char* subtitle_lang_suffix()
{
    switch (rf::get_language()) {
    case LANG_GR: return "gr";
    case LANG_FR: return "fr";
    default:      return "en";
    }
}

static std::optional<toml::table> subtitle_parse_table(const char* base_name, std::string& name_out)
{
    const std::string candidates[] = {
        std::format("{}_{}.toml", base_name, subtitle_lang_suffix()),
        std::format("{}.toml", base_name),
    };
    for (const std::string& filename : candidates) {
        const std::optional<std::string> content = read_game_file(filename.c_str());
        if (!content) {
            continue;
        }
        try {
            toml::table root = toml::parse(*content, filename);
            name_out = filename;
            return root;
        }
        catch (const toml::parse_error& err) {
            xlog::error("[Subtitles] Failed to parse {}: {}", filename, err.description());
            return std::nullopt; // falling back would hide the broken file from its author
        }
    }
    return std::nullopt;
}

static const std::unordered_map<std::string, NpcSubtitle>& npc_subtitle_table()
{
    static std::unordered_map<std::string, NpcSubtitle> table;
    static bool loaded = false;
    if (loaded) {
        return table;
    }
    loaded = true;

    std::string filename;
    auto root = subtitle_parse_table(npc_subtitle_base_name, filename);
    if (!root) {
        xlog::info("[Subtitles] No {}*.toml found, NPC subtitles are off", npc_subtitle_base_name);
        return table;
    }
    for (const bool is_bark : {false, true}) {
        const auto* lines = root->get_as<toml::table>(is_bark ? "barks" : "lines");
        if (!lines) {
            continue;
        }
        for (const auto& [key, value] : *lines) {
            const auto* text = value.as_string();
            if (!text || text->get().empty()) {
                continue;
            }
            // foley.tbl and the packfile index spell the same file in different cases.
            std::string wav = string_to_lower(key.str());
            if (!wav.empty()) {
                table.emplace(std::move(wav), NpcSubtitle{text->get(), is_bark});
            }
        }
    }
    xlog::info("[Subtitles] Loaded {} NPC subtitles from {}", table.size(), filename);
    return table;
}

static void npc_subtitle_push(const NpcSubtitle& subtitle, int duration_ms)
{
    const int now = rf::frametime_total_milliseconds;
    for (auto& slot : g_npc_subtitle_queue) {
        if (now < slot.expire_ms && slot.text == subtitle.text) {
            // Several NPCs often shout the same line at once.
            slot.expire_ms = std::max(slot.expire_ms, now + duration_ms);
            slot.is_bark = slot.is_bark && subtitle.is_bark;
            return;
        }
    }

    // Barks are frequent in combat, so they never push out dialogue.
    const auto begin = std::begin(g_npc_subtitle_queue);
    const auto end = std::end(g_npc_subtitle_queue);
    auto replaced = std::find_if(begin, end, [now](const NpcSubtitleLine& slot) { return now >= slot.expire_ms; });
    if (replaced == end) {
        replaced = std::find_if(begin, end, [](const NpcSubtitleLine& slot) { return slot.is_bark; });
    }
    if (replaced == end) {
        if (subtitle.is_bark) {
            return;
        }
        replaced = begin;
    }
    std::move(replaced + 1, end, replaced);
    *(end - 1) = {subtitle.text, now + duration_ms, subtitle.is_bark};
}

static const std::unordered_map<std::string, std::vector<CutscenePhrase>>& cutscene_subtitle_table()
{
    static std::unordered_map<std::string, std::vector<CutscenePhrase>> table;
    static bool loaded = false;
    if (loaded) {
        return table;
    }
    loaded = true;

    std::string filename;
    auto root = subtitle_parse_table(cutscene_subtitle_base_name, filename);
    if (!root) {
        xlog::info("[Subtitles] No {}*.toml found, cutscene subtitles are off", cutscene_subtitle_base_name);
        return table;
    }
    const auto* tracks = root->get_as<toml::array>("track");
    if (!tracks) {
        xlog::warn("[Subtitles] {} has no [[track]] entries, cutscene subtitles are off", filename);
        return table;
    }

    size_t n_lines = 0;
    for (const auto& track_node : *tracks) {
        const auto* track = track_node.as_table();
        if (!track) {
            continue;
        }
        const auto* name = track->get_as<std::string>("name");
        const auto* lines = track->get_as<toml::array>("lines");
        if (!name || name->get().empty() || !lines) {
            continue;
        }
        std::vector<CutscenePhrase> phrases;
        for (const auto& line_node : *lines) {
            const auto* line = line_node.as_table();
            if (!line) {
                continue;
            }
            const auto start = line->get_as<int64_t>("start");
            const auto end = line->get_as<int64_t>("end");
            const auto* text = line->get_as<std::string>("text");
            if (!start || !end || !text || text->get().empty()) {
                continue;
            }
            if (start->get() < 0 || end->get() <= start->get()
                || end->get() > std::numeric_limits<int>::max()) {
                continue;
            }
            phrases.push_back(CutscenePhrase{
                static_cast<int>(start->get()),
                static_cast<int>(end->get()),
                text->get(),
            });
        }
        if (phrases.empty()) {
            continue;
        }
        std::sort(phrases.begin(), phrases.end(),
                  [](const CutscenePhrase& a, const CutscenePhrase& b) {
                      return a.start_ms < b.start_ms;
                  });
        n_lines += phrases.size();
        table.emplace(string_to_lower(name->get()), std::move(phrases));
    }
    xlog::info("[Subtitles] Loaded {} cutscene subtitles across {} tracks from {}",
        n_lines, table.size(), filename);
    return table;
}

void subtitles_reset()
{
    g_cutscene_phrases = nullptr;
    for (auto& slot : g_npc_subtitle_queue) {
        slot = {};
    }
}

void subtitles_cutscene_begin(const char* track)
{
    g_cutscene_phrases = nullptr;
    if (!track) {
        return;
    }
    const auto& table = cutscene_subtitle_table();
    const auto it = table.find(string_to_lower(track));
    if (it == table.end()) {
        return;
    }
    g_cutscene_phrases = &it->second;
    g_cutscene_started_ms = rf::frametime_total_milliseconds;
    xlog::info("[Subtitles] Cutscene subtitles armed for '{}' ({} lines)", track, it->second.size());
}

static const std::string* cutscene_subtitle_current(int now)
{
    if (!g_cutscene_phrases || !is_cutscene_music_playing()) {
        return nullptr;
    }
    const int elapsed = now - g_cutscene_started_ms;
    for (const auto& p : *g_cutscene_phrases) {
        if (elapsed < p.start_ms) {
            break;
        }
        if (elapsed < p.end_ms) {
            return &p.text;
        }
    }
    return nullptr;
}

void subtitles_render()
{
    if (!g_alpine_game_config.subtitles || is_hud_effectively_hidden()
        || !hud_element_visible(HudElement::messages)) {
        return;
    }

    const int now = rf::frametime_total_milliseconds;

    // The HUD and cutscene paths can both run in one frame. The clock can't tell frames apart: it has millisecond
    // resolution and stops while paused.
    static int last_drawn_frame = -1;
    if (rf::frame_count == last_drawn_frame) {
        return;
    }
    last_drawn_frame = rf::frame_count;

    const int font = hud_get_default_font();
    const int max_w = rf::gr::clip_width() * 4 / 5;
    std::vector<std::pair<std::string, rf::Color>> lines;
    const auto add_lines = [&](const std::string& text, const rf::Color& color) {
        for (const auto& paragraph : ui_split_paragraphs(text)) {
            for (auto& line : ui_wrap_text(paragraph, max_w, font)) {
                lines.emplace_back(std::move(line), color);
            }
        }
    };
    if (const std::string* cut = cutscene_subtitle_current(now)) {
        add_lines(*cut, subtitle_color);
    }
    for (const auto& slot : g_npc_subtitle_queue) {
        if (now < slot.expire_ms) {
            add_lines(slot.text, slot.is_bark ? subtitle_bark_color : subtitle_color);
        }
    }

    const int line_h = rf::gr::get_font_height(font);
    const int center_x = rf::gr::clip_width() / 2;
    int y = rf::gr::clip_height() * 84 / 100 - static_cast<int>(lines.size()) * line_h;
    for (const auto& [text, color] : lines) {
        hud_draw_shadowed_text(center_x, y, text.c_str(), font, color, hud_shadowed_text_shadow_alpha,
                               hud_shadowed_text_shadow_offset_px);
        y += line_h;
    }
}

void subtitles_on_sound_play(int handle, const rf::Vector3* pos)
{
    if (!g_alpine_game_config.subtitles || handle < 0 || handle >= rf::g_num_sounds) {
        return;
    }
    const auto& table = npc_subtitle_table();
    if (table.empty()) {
        return;
    }
    const rf::Sound& snd = rf::sounds[handle];
    const auto it = table.find(string_to_lower(snd.filename));
    if (it == table.end() || (it->second.is_bark && !g_alpine_game_config.subtitles_barks)) {
        return;
    }

    // Skip only the line the persona box is captioning. The box stays up for seconds, so its visibility says nothing
    // about other lines spoken meanwhile.
    const int persona_idx = rf::hud_persona_current_idx;
    if (persona_idx >= 0 && persona_idx < 10
        && rf::hud_personas_info[persona_idx].sound_handle == handle) {
        return;
    }

    float dist = -1.0f;
    if (pos) {
        const float dx = pos->x - rf::sound_listener_pos.x;
        const float dy = pos->y - rf::sound_listener_pos.y;
        const float dz = pos->z - rf::sound_listener_pos.z;
        dist = std::sqrt(dx * dx + dy * dy + dz * dz);
    }

    // max_range can be zero for dynamically loaded sounds.
    if (dist >= 0.0f && snd.max_range > 0.0f && dist > snd.max_range) {
        return;
    }
    const float secs = rf::snd_pc_get_duration(handle);
    int ms = static_cast<int>(secs * 1000.0f) + 900;
    ms = std::clamp(ms, 2500, 9000);
    npc_subtitle_push(it->second, ms);
}

static ConsoleCommand2 subtitles_cmd{
    "cl_subtitles",
    []() {
        setting_console_set("subtitles", "toggle");
        rf::console::print("Subtitles are {}", g_alpine_game_config.subtitles ? "enabled" : "disabled");
    },
    "Toggle subtitles for dialogue and cutscenes",
    "cl_subtitles",
};

static ConsoleCommand2 subtitles_barks_cmd{
    "cl_subtitles_barks",
    []() {
        setting_console_set("subtitles_barks", "toggle");
        rf::console::print("Subtitles for ambient NPC lines are {}",
                           g_alpine_game_config.subtitles_barks ? "enabled" : "disabled");
    },
    "Toggle subtitles for ambient NPC lines (needs cl_subtitles)",
    "cl_subtitles_barks",
};

void subtitles_apply_patches()
{
    subtitles_cmd.register_cmd();
    subtitles_barks_cmd.register_cmd();
}
