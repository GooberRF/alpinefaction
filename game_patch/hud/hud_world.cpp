#include <xlog/xlog.h>
#include <patch_common/FunHook.h>
#include <patch_common/MemUtils.h>
#include <patch_common/AsmWriter.h>
#include <algorithm>
#include <array>
#include <format>
#include <initializer_list>
#include <optional>
#include <unordered_set>
#include <common/payload.h>
#include "hud_internal.h"
#include "hud_world.h"
#include "multi_spectate.h"
#include "payload_world.h"
#include "route_arrows.h"
#include "world_medallion.h"
#include "zone_marker.h"
#include "../graphics/gr.h"
#include "../object/event_alpine.h"
#include "../multi/server.h"
#include "../multi/gametype.h"
#include "../multi/bagman.h"
#include "../multi/salvage.h"
#include "../multi/scavenger.h"
#include "../multi/payload.h"
#include "scavenger_zone.h"
#include "../misc/alpine_settings.h"
#include "../sound/sound.h"
#include "../multi/demo/demo.h"
#include "../rf/hud.h"
#include "../rf/player/player.h"
#include "../rf/player/camera.h"
#include "../rf/entity.h"
#include "../rf/bmpman.h"
#include "../bmpman/bmpman.h"
#include "../rf/multi.h"
#include "../rf/gameseq.h"
#include "../rf/level.h"
#include "../rf/mover.h"
#include "../rf/os/timer.h"
#include "../rf/gr/gr.h"
#include "../rf/gr/gr_font.h"
#include "../rf/localize.h"
#include "../os/console.h"
#include <cmath>
#include "../misc/settings_registry.h"

WorldHUDAssets g_world_hud_assets;
static KothHudTuning g_koth_hud_tuning{};
static std::unordered_map<int, NameLabelTex> g_koth_name_labels;
static std::array<NameLabelTex, 2> g_hill_role_labels; // attack, defend
static NameLabelTex g_payload_cart_status_label;
bool draw_mp_spawn_world_hud = false;
std::unordered_set<EventWorldHUDSprite*> world_hud_sprite_events;
std::unordered_set<EventFullscreenOverlayBase*> fullscreen_overlay_events;
std::vector<EphemeralWorldHUDSprite> ephemeral_world_hud_sprites;
std::vector<EphemeralWorldHUDString> ephemeral_world_hud_strings;

void load_world_hud_assets() {
    g_world_hud_assets.flag_red_d = rf::bm::load("af_wh_ctf_red_d.tga", -1, true);
    g_world_hud_assets.flag_blue_d = rf::bm::load("af_wh_ctf_blue_d.tga", -1, true);
    g_world_hud_assets.flag_red_a = rf::bm::load("af_wh_ctf_red_a.tga", -1, true);
    g_world_hud_assets.flag_blue_a = rf::bm::load("af_wh_ctf_blue_a.tga", -1, true);
    g_world_hud_assets.flag_red_s = rf::bm::load("af_wh_ctf_red_s.tga", -1, true);
    g_world_hud_assets.flag_blue_s = rf::bm::load("af_wh_ctf_blue_s.tga", -1, true);
    g_world_hud_assets.mp_respawn = rf::bm::load("af_wh_mp_spawn.tga", -1, true);
    g_world_hud_assets.koth_neutral = rf::bm::load("af_wh_koth_base_neutral.tga", -1, true);
    g_world_hud_assets.koth_neutral_atk = rf::bm::load("af_wh_koth_atk_neutral.tga", -1, true);
    g_world_hud_assets.koth_neutral_def = rf::bm::load("af_wh_koth_def_neutral.tga", -1, true);
    g_world_hud_assets.koth_atk_red = rf::bm::load("af_wh_koth_atk_red.tga", -1, true);
    g_world_hud_assets.koth_atk_blue = rf::bm::load("af_wh_koth_atk_blue.tga", -1, true);
    g_world_hud_assets.koth_def_red = rf::bm::load("af_wh_koth_def_red.tga", -1, true);
    g_world_hud_assets.koth_def_blue = rf::bm::load("af_wh_koth_def_blue.tga", -1, true);
    g_world_hud_assets.koth_red = rf::bm::load("af_wh_koth_base_red.tga", -1, true);
    g_world_hud_assets.koth_blue = rf::bm::load("af_wh_koth_base_blue.tga", -1, true);
    g_world_hud_assets.koth_neutral_c = rf::bm::load("af_wh_koth_cont_neutral.tga", -1, true);
    g_world_hud_assets.koth_red_c = rf::bm::load("af_wh_koth_cont_red.tga", -1, true);
    g_world_hud_assets.koth_blue_c = rf::bm::load("af_wh_koth_cont_blue.tga", -1, true);
    g_world_hud_assets.koth_neutral_l = rf::bm::load("af_wh_koth_lock_neutral.tga", -1, true);
    g_world_hud_assets.koth_red_l = rf::bm::load("af_wh_koth_lock_red.tga", -1, true);
    g_world_hud_assets.koth_blue_l = rf::bm::load("af_wh_koth_lock_blue.tga", -1, true);
    g_world_hud_assets.koth_fill_red = rf::bm::load("af_wh_koth_fill_red.tga", -1, true);
    g_world_hud_assets.koth_fill_blue = rf::bm::load("af_wh_koth_fill_blue.tga", -1, true);
    g_world_hud_assets.koth_ring_fade = rf::bm::load("af_wh_koth_ring_fade.tga", -1, true);
    g_world_hud_assets.bag_player_icon = rf::bm::load("af_wh_bag_hold.tga", -1, true);
    g_world_hud_assets.bag_pickup_icon = rf::bm::load("af_wh_bag_take.tga", -1, true);
    g_world_hud_assets.sal_take = rf::bm::load("af_wh_sal_take.tga", -1, true);
    g_world_hud_assets.sal_wait = rf::bm::load("af_wh_sal_wait.tga", -1, true);
    g_world_hud_assets.sal_base_red = rf::bm::load("af_wh_sal_base_red.tga", -1, true);
    g_world_hud_assets.sal_base_blue = rf::bm::load("af_wh_sal_base_blue.tga", -1, true);
    g_world_hud_assets.medallion_red = rf::bm::load("af_wh_medallion_red.tga", -1, true);
    g_world_hud_assets.medallion_blue = rf::bm::load("af_wh_medallion_blue.tga", -1, true);
    g_world_hud_assets.medallion_neutral = rf::bm::load("af_wh_medallion_neutral.tga", -1, true);
    g_world_hud_assets.medallion_lock = rf::bm::load("af_wh_medallion_lock.tga", -1, true);
}

static rf::gr::Mode bitmap_mode_from(WorldHUDRenderMode render_mode)
{
    switch (render_mode) {
    case WorldHUDRenderMode::no_overdraw_glow:
        return rf::gr::glow_3d_bitmap_mode;
    case WorldHUDRenderMode::overdraw:
        return rf::gr::bitmap_3d_mode;
    case WorldHUDRenderMode::overdraw_colorized:
        return overdraw_colorized_3d_bitmap;
    default:
        return rf::gr::bitmap_3d_mode_no_z;
    }
}

void do_render_world_hud_sprite(rf::Vector3 pos, float base_scale, int bitmap_handle,
    WorldHUDRenderMode render_mode, bool stay_inside_fog, bool distance_scaling, bool only_draw_during_gameplay) {

    if (only_draw_during_gameplay && rf::gameseq_get_state() != rf::GameState::GS_GAMEPLAY) {
        return;
    }

    auto vec = pos;
    auto scale = base_scale;
    auto bitmap_mode = bitmap_mode_from(render_mode);

    // handle distance scaling and fog distance adjustment
    if (stay_inside_fog || distance_scaling) {
        rf::Camera* camera = rf::local_player->cam;
        rf::Vector3 camera_pos = rf::camera_get_pos(camera);
        float distance = vec.distance_to(camera_pos);

        // If the icon would be clipped due to being beyond the fog far clip, draw it just inside instead
        if (stay_inside_fog) {
            float fog_far_clip = rf::level.distance_fog_far_clip;

            // enforce min and max effective fog distance
            float max_distance = fog_far_clip > WorldHUDRender::fog_dist_min
                                     ? std::min(fog_far_clip, WorldHUDRender::fog_dist_max)
                                     : WorldHUDRender::fog_dist_max;

            // adjust sprite position
            if (distance > max_distance * WorldHUDRender::fog_dist_multi) {
                rf::Vector3 direction = vec - camera_pos;
                direction.normalize_safe();

                vec = camera_pos + (direction * (max_distance * WorldHUDRender::fog_dist_multi));
                distance = max_distance * WorldHUDRender::fog_dist_multi;
            }
        }

        // Scale icon based on distance from camera
        if (distance_scaling) {
            float scale_factor = std::max(distance, 1.0f) / WorldHUDRender::reference_distance;
            scale = std::clamp(base_scale * scale_factor, WorldHUDRender::min_scale, WorldHUDRender::max_scale);
        }
    }

    // draw sprite
    rf::gr::set_texture(bitmap_handle, -1);
    rf::gr::bitmap_3d_angle(&vec, 0.0f, scale, bitmap_mode);
}

// draw CTF flag sprites
void build_ctf_flag_icons()
{
    if (!rf::ctf_red_flag_item || !rf::ctf_blue_flag_item) {
        return; // don't render unless map has both flags
    }

    bool team = rf::local_player->team;

    auto build_and_render_flag_icon = [&](bool player_team, bool flag_team) {

        rf::Vector3 vec = flag_team ? rf::ctf_blue_flag_pos : rf::ctf_red_flag_pos;
        vec.y += WorldHUDRender::ctf_flag_offset; // position icon above flag origin

        // Choose texture based on team and flag type
        int bitmap_handle = -1;
        if (flag_team) {
            if (rf::multi_ctf_is_blue_flag_in_base()) {
                bitmap_handle = player_team ? g_world_hud_assets.flag_blue_d : g_world_hud_assets.flag_blue_a;
            }
            else {
                bitmap_handle = g_world_hud_assets.flag_blue_s;
            }
        }
        else {
            if (rf::multi_ctf_is_red_flag_in_base()) {
                bitmap_handle = player_team ? g_world_hud_assets.flag_red_a : g_world_hud_assets.flag_red_d;
            }
            else {
                bitmap_handle = g_world_hud_assets.flag_red_s;
            }
        }

        auto render_mode = g_alpine_game_config.world_hud_flag_overdraw ? WorldHUDRenderMode::overdraw
                                                                        : WorldHUDRenderMode::no_overdraw;

        do_render_world_hud_sprite(vec, 0.6f, bitmap_handle, render_mode, true, true, true);
    };

    // render flag sprites
    build_and_render_flag_icon(team, false); // red
    build_and_render_flag_icon(team, true);  // blue
}

void build_mp_respawn_icons() {
    auto all_respawn_points = get_alpine_respawn_points();

    for (auto& point : all_respawn_points) {
        // build colour for icon and arrow
        int r = 200;
        int g = 200;
        int b = 200;

        if (point.red_team && !point.blue_team) {
            r = 167;
            g = 0;
            b = 0;
        }
        else if (point.blue_team && !point.red_team) {
            r = 52;
            g = 78;
            b = 167;
        }

        // draw an arrow in the direction of the spawn point
        rf::Vector3 arrow_end = point.position + (point.orientation.fvec * 1.5f);
        rf::gr::line_arrow(
            point.position.x, point.position.y, point.position.z,
            arrow_end.x, arrow_end.y, arrow_end.z,
            r, g, b);

        rf::gr::set_color(r, g, b);
        do_render_world_hud_sprite(point.position, 1.0, g_world_hud_assets.mp_respawn,
                                   WorldHUDRenderMode::no_overdraw_glow, false, false, true);
    }
}

void build_world_hud_sprite_icons() {
    bool team = rf::local_player->team;

    for (auto& event : world_hud_sprite_events) {
        if (event->enabled) {
            if (team && event->sprite_filename_blue_int.has_value()) {
                do_render_world_hud_sprite(event->pos, event->scale, event->sprite_filename_blue_int.value_or(-1),
                    event->render_mode, false, false, true);
            }
            else if (event->sprite_filename_int.has_value()) {
                do_render_world_hud_sprite(event->pos, event->scale, event->sprite_filename_int.value_or(-1),
                    event->render_mode, false, false, true);
            }
        }
    }
}

rf::Color hud_color_from_packed(uint32_t packed, rf::ubyte alpha)
{
    const auto [r, g, b, a] = extract_color_components(packed);
    return {static_cast<rf::ubyte>(r), static_cast<rf::ubyte>(g), static_cast<rf::ubyte>(b), alpha};
}

rf::Color hud_team_color(int team, rf::ubyte alpha)
{
    if (team != rf::TEAM_RED && team != rf::TEAM_BLUE) {
        return {255, 255, 255, alpha};
    }
    const uint32_t packed = team == rf::TEAM_RED ? g_alpine_game_config.outlines_color_team_r
                                                 : g_alpine_game_config.outlines_color_team_b;
    return hud_color_from_packed(packed, alpha);
}

rf::Vector3 koth_hill_icon_pos(const HillInfo& h)
{
    rf::Vector3 p{0.f, 0.f, 0.f};

    // prefer handler position, but a payload checkpoint is where the cart stands to capture it
    if (const auto checkpoint_pos = payload_checkpoint_pos(h)) {
        p = *checkpoint_pos;
    }
    else if (h.handler) {
        p = h.handler->pos;
    }
    else if (h.trigger) {
        p = h.trigger->pos;
    }
    else if (h.trigger_uid >= 0) {
        if (rf::Object* o = rf::obj_lookup_from_uid(h.trigger_uid)) {
            p = o->pos;
        }
    }

    p.y += WorldHUDRender::koth_hill_offset;
    return p;
}

static float koth_fill_scale_from_progress(uint8_t progress01_100, float base_icon_scale)
{
    // area-linear growth: r ∝ sqrt(p)
    const float t = std::clamp(progress01_100, (uint8_t)0, (uint8_t)100) / 100.0f;
    const float r = std::sqrt(t);
    return base_icon_scale * g_koth_hud_tuning.fill_vs_ring_scale * r;
}

// Assumes `rf::gr::screen.aspect` to be 1, so x and y scales are equal.
static float world_units_per_pixel(const rf::Vector3& pos) {
    const rf::Vector3 delta = pos - rf::gr::view_pos;
    const float z = rf::gr::view_matrix.fvec.dot_prod(delta);
    if (z <= 1e-6f) {
        return 0.f;
    }
    return 2.f * z / (rf::gr::screen.clip_height * rf::gr::matrix_scale.y);
}

static void render_string_3d(
    rf::Vector3 pos,
    const char* const string,
    const int screen_offset_x,
    const int screen_offset_y,
    const int font_num,
    const rf::gr::Color color
) {
    const float scale = world_units_per_pixel(pos);
    if (scale <= .0f) {
        return;
    }
    if (screen_offset_x != 0) {
        pos += rf::gr::eye_matrix.rvec
            * static_cast<float>(screen_offset_x)
            * scale;
    }
    if (screen_offset_y != 0) {
        pos -= rf::gr::eye_matrix.uvec
            * static_cast<float>(screen_offset_y)
            * scale;
    }
    const rf::gr::Color prev_color{rf::gr::screen.current_color};
    rf::gr::set_color(color);
    rf::gr::string_3d(
        &pos,
        &rf::gr::eye_matrix,
        scale,
        string,
        font_num,
        rf::gr::bitmap_clamp_mode
    );
    rf::gr::set_color(prev_color);
}

static WorldHUDView make_world_hud_view(rf::Vector3 pos, bool stay_inside_fog = true)
{
    WorldHUDView v{pos, 1.0f};

    rf::Camera* camera = rf::local_player ? rf::local_player->cam : nullptr;
    const rf::Vector3 cam_pos = camera ? rf::camera_get_pos(camera) : rf::Vector3{0, 0, 0};
    float distance = (camera ? pos.distance_to(cam_pos) : WorldHUDRender::reference_distance);

    if (stay_inside_fog) {
        const float fog_far_clip = rf::level.distance_fog_far_clip;
        const float max_distance = (fog_far_clip > WorldHUDRender::fog_dist_min)
                                       ? std::min(fog_far_clip, WorldHUDRender::fog_dist_max)
                                       : WorldHUDRender::fog_dist_max;
        const float limit = max_distance * WorldHUDRender::fog_dist_multi;
        if (distance > limit) {
            rf::Vector3 dir = pos - cam_pos;
            dir.normalize_safe();
            v.pos = cam_pos + (dir * limit);
            distance = limit;
        }
    }

    v.dist_factor = std::max(distance, 1.0f) / WorldHUDRender::reference_distance;
    return v;
}

static inline float world_hud_label_scale_from(const WorldHUDView& view)
{
    return std::clamp(view.dist_factor, WorldHUDRender::min_scale, WorldHUDRender::max_scale);
}

float world_hud_label_scale(const rf::Vector3& pos, bool stay_inside_fog)
{
    return world_hud_label_scale_from(make_world_hud_view(pos, stay_inside_fog));
}

static inline void koth_owner_color(HillOwner owner, HillLockStatus lock_status, rf::ubyte& r, rf::ubyte& g, rf::ubyte& b, rf::ubyte& a)
{
    bool locked = (lock_status != HillLockStatus::HLS_Available);
    switch (owner) {
    case HillOwner::HO_Red:
        r = 167;
        g = 0;
        b = 0;
        a = 200;
        return;
    case HillOwner::HO_Blue:
        r = 52;
        g = 78;
        b = 167;
        a = 200;
        return;
    default:
        r = locked ? 100 : 200;
        g = locked ? 100 : 200;
        b = locked ? 100 : 200;
        a = locked ? 50 : 200;
        return;
    }
}

static inline int hill_key(const HillInfo& h)
{
    if (h.trigger)
        return h.trigger->uid;
    return h.trigger_uid; // fallback if trigger is broken somehow (should never happen)
}

static inline rf::Vector3 camera_right()
{
    if (auto* cam = rf::local_player ? rf::local_player->cam : nullptr)
        return rf::camera_get_orient(cam).rvec;
    
    return rf::Vector3{1.f, 0.f, 0.f};
}

static inline rf::Vector3 camera_up()
{
    if (auto* cam = rf::local_player ? rf::local_player->cam : nullptr)
        return rf::camera_get_orient(cam).uvec;
    return rf::Vector3{0.f, 1.f, 0.f};
}

static NameLabelTex& ensure_hill_name_tex(const HillInfo& h, int font)
{
    auto& slot = g_koth_name_labels[hill_key(h)];
    world_hud_ensure_text_label(slot, h.name, font);
    return slot;
}

void clear_koth_name_textures()
{
    for (auto& kv : g_koth_name_labels) {
        world_hud_release_text_label(kv.second);
    }
    g_koth_name_labels.clear();
    for (NameLabelTex& lbl : g_hill_role_labels) {
        world_hud_release_text_label(lbl);
    }
    world_hud_release_text_label(g_payload_cart_status_label);
}

void world_hud_release_text_label(NameLabelTex& slot)
{
    if (slot.bm != -1) {
        // bm::release does not evict the D3D11 slot-keyed texture cache, so the GPU texture would
        // leak and a reused cache slot would inherit it.
        rf::gr::mark_texture_dirty(slot.bm);
        rf::bm::release(slot.bm);
    }

    slot.bm = -1;
    slot.w_px = 0;
    slot.h_px = 0;
    slot.text.clear();
}

bool world_hud_ensure_text_label(NameLabelTex& slot, const std::string& text, int font)
{
    if (slot.bm != -1 && slot.w_px > 0 && slot.h_px > 0 && slot.text == text && slot.font == font)
        return true;

    // Unclamped: the hooked string_render_into_bitmap (0x005203A0) also renders Alpine TrueType font ids.
    const auto [tw, th] = rf::gr::get_string_size(text, font);

    // A zero measurement means the font is not usable yet, so leave the slot unbuilt and retry later.
    if (tw <= 0 || th <= 0) {
        world_hud_release_text_label(slot);
        return false;
    }

    const int pad = 2;
    const int bw = tw + pad * 2;
    const int bh = th + pad * 2;

    world_hud_release_text_label(slot);

    slot.bm = rf::bm::create(rf::bm::FORMAT_8888_ARGB, bw, bh);
    if (slot.bm == -1)
        return false;

    // Mip chain so the label stays stable when minified.
    bm_set_user_mipmap(slot.bm, true);

    // keep resident
    rf::bm::texture_add_ref(slot.bm);

    // Transparent white so filtering and mips never bleed black into glyph edges.
    bm_fill(slot.bm, 0x00FFFFFFu);

    // white text so the draw-time vertex colour is a straight tint
    rf::gr::set_color(255, 255, 255, 255);
    rf::gr::string_render_into_bitmap(pad, pad, slot.bm, text.c_str(), font);

    slot.w_px = bw;
    slot.h_px = bh;
    slot.text = text;
    slot.font = font;
    return true;
}

void do_render_world_hud_text_label(const NameLabelTex& label, const rf::Vector3& pos, float vertical_offset,
    float height_world, WorldHUDRenderMode render_mode, bool stay_inside_fog, bool distance_scaling, rf::Color color)
{
    if (label.bm == -1 || label.w_px <= 0 || label.h_px <= 0)
        return;

    const WorldHUDView view = make_world_hud_view(pos, stay_inside_fog);
    const float scale = distance_scaling ? world_hud_label_scale_from(view) : 1.0f;
    const float h_world = height_world * scale;
    const float w_world = h_world * (static_cast<float>(label.w_px) / static_cast<float>(label.h_px));

    rf::Vector3 draw_pos = view.pos + camera_up() * (vertical_offset * scale);

    rf::gr::set_color(color.red, color.green, color.blue, color.alpha);
    rf::gr::set_texture(label.bm, -1);
    rf::gr::bitmap_3d_angle_wh(&draw_pos, 0.0f, w_world, h_world, bitmap_mode_from(render_mode));
}

// Session-lifetime, like the font atlases: lets a solid quad share the textured labels' render modes.
int world_hud_white_bitmap()
{
    static const int white_bm = bm_create_procedural(8, 8, [](int, int) { return 0xFFFFFFFFu; });
    return white_bm;
}

static double g_world_hud_clock_ms = 0.0;

void world_hud_clock_do_frame()
{
    if (rf::game_paused) {
        return;
    }
    const float dt = cosmetic_frame_dt();
    if (dt > 0.0f) {
        g_world_hud_clock_ms += static_cast<double>(dt) * 1000.0;
    }
}

int64_t world_hud_clock_ms()
{
    return static_cast<int64_t>(g_world_hud_clock_ms);
}

void do_render_world_hud_rect(const rf::Vector3& pos, float vertical_offset, float horizontal_offset,
    float width_world, float height_world, WorldHUDRenderMode render_mode, bool stay_inside_fog,
    bool distance_scaling, rf::Color color)
{
    if (width_world <= 0.0f || height_world <= 0.0f)
        return;
    const int bm = world_hud_white_bitmap();
    if (bm == -1)
        return;

    const WorldHUDView view = make_world_hud_view(pos, stay_inside_fog);
    const float scale = distance_scaling ? world_hud_label_scale_from(view) : 1.0f;
    rf::Vector3 draw_pos =
        view.pos + camera_up() * (vertical_offset * scale) + camera_right() * (horizontal_offset * scale);

    rf::gr::set_color(color.red, color.green, color.blue, color.alpha);
    rf::gr::set_texture(bm, -1);
    rf::gr::bitmap_3d_angle_wh(&draw_pos, 0.0f, width_world * scale, height_world * scale,
                               bitmap_mode_from(render_mode));
}

bool hill_vis_contested(HillInfo& h)
{
    const int64_t now = timer::get_i64(1000);
    const int enter = 500;
    const int exit = 200;

    // desired
    const bool desired = h.steal_dir != HillOwner::HO_Neutral
        && h.capture_milli >= (h.vis_contested ? exit : enter);

    if (desired != h.vis_contested) {
        if (now - h.vis_last_flip_ms >= 120) {
            h.vis_contested = desired;
            h.vis_last_flip_ms = now;
        }
        // ignore this transient flip
    }
    return h.vis_contested;
}

static int get_world_hud_font(const float world_hud_text_scale)
{
    static constexpr int base_font_size = 14;
    static std::unordered_map<int, int> font_cache;

    const int font_size = std::max(1, static_cast<int>(std::lround(base_font_size * world_hud_text_scale)));

    if (const auto font_it = font_cache.find(font_size); font_it != font_cache.end()) {
        return font_it->second;
    }

    const std::string font_name = "boldfont.ttf:" + std::to_string(font_size);
    const int font_id = rf::gr::load_font(font_name.c_str());
    font_cache.emplace(font_size, font_id);
    return font_id;
}

int get_world_hud_label_bitmap_font()
{
    // Texture resolution for world-space label quads, not a screen size; mips handle distance.
    static const int font_id = rf::gr::load_font("boldfont.ttf:56");
    return font_id;
}

// The local player's role at a hill, where it has one: true to attack, false to defend
static std::optional<bool> hill_local_role_is_attack(const HillInfo& h, bool contested, bool locked)
{
    if (contested || locked || multi_spectate_is_spectating() || !rf::local_player)
        return std::nullopt;
    if (gt_is_esc()) {
        return h.ownership == HillOwner::HO_Neutral
            || esc_team_can_attack_hill(h, team_hill_owner(rf::local_player->team));
    }
    if (gt_is_rev() && h.ownership == HillOwner::HO_Neutral)
        return rf::local_player->team == rf::TEAM_RED;
    return std::nullopt;
}

namespace
{
constexpr float medallion_track_brightness = 0.35f;
constexpr double medallion_pulse_period_ms = 1000.0;
// Times the sprites' label scale
constexpr float medallion_name_height = 0.55f;
constexpr float medallion_role_height = 0.4f;

struct MedallionLabel
{
    const NameLabelTex* tex = nullptr;
    float height = 0.0f;
};
} // namespace

int world_hud_medallion_face(int team)
{
    if (team == rf::TEAM_RED)
        return g_world_hud_assets.medallion_red;
    if (team == rf::TEAM_BLUE)
        return g_world_hud_assets.medallion_blue;
    return g_world_hud_assets.medallion_neutral;
}

static void render_world_hud_medallion(const rf::Vector3& pos, int face_bm, const rf::Color& color,
                                       const WorldMedallionRing& ring, WorldHUDRenderMode rm, int64_t now_ms,
                                       std::initializer_list<MedallionLabel> labels)
{
    constexpr float label_gap = 0.1f;

    // Pulled in front of the fog's far clip as the sprites are, and shrunk to keep its true size on screen
    const WorldHUDView view = make_world_hud_view(pos, true);
    const rf::Vector3& center = view.pos;
    const float pos_dist = (pos - rf::gr::eye_pos).len();
    const float scale = pos_dist > 0.0f ? std::min(1.0f, (center - rf::gr::eye_pos).len() / pos_dist) : 1.0f;
    world_medallion_draw(center, scale, face_bm, color, now_ms, rm == WorldHUDRenderMode::overdraw, ring);

    // The labels keep the sprites' readable size, stacked above the ring from the first
    const float label_scale = std::clamp(g_koth_hud_tuning.icon_base_scale * view.dist_factor,
                                         WorldHUDRender::min_scale, WorldHUDRender::max_scale);
    const rf::Vector3 up = camera_up();
    float label_bottom = (world_medallion_ring_reach() + label_gap) * scale;
    for (const MedallionLabel& label : labels) {
        const NameLabelTex* lbl = label.tex;
        if (!lbl || lbl->bm == -1 || lbl->w_px <= 0 || lbl->h_px <= 0)
            continue;
        const float text_h = label_scale * label.height;
        const float text_w = text_h * static_cast<float>(lbl->w_px) / static_cast<float>(lbl->h_px);
        rf::Vector3 text_pos = center + up * (label_bottom + 0.5f * text_h);
        rf::gr::set_color(255, 255, 255, 255);
        rf::gr::set_texture(lbl->bm, -1);
        rf::gr::bitmap_3d_angle_wh(&text_pos, 0.0f, text_w, text_h, bitmap_mode_from(rm));
        label_bottom += text_h;
    }
}

static void render_koth_medallion_for_hill(const HillInfo& h, WorldHUDRenderMode rm)
{
    constexpr float locked_brightness = 0.4f;

    const bool contested = hill_vis_contested(const_cast<HillInfo&>(h));
    const bool locked = h.lock_status != HillLockStatus::HLS_Available;
    const int owner = hill_owner_team(h.ownership);
    const int face_bm = locked ? g_world_hud_assets.medallion_lock : world_hud_medallion_face(owner);
    const rf::Color owner_color = hud_team_color(owner);
    const float brightness = locked ? locked_brightness : 1.0f;
    const int64_t now_ms = world_hud_clock_ms();

    WorldMedallionRing ring{0.0f, zone_marker_scaled_color(owner_color, medallion_track_brightness * brightness), {}};
    if (contested) {
        const float pulse = zone_marker_pulse_at(now_ms, medallion_pulse_period_ms);
        ring.progress = std::clamp(h.capture_progress, (uint8_t)0, (uint8_t)100) / 100.0f;
        ring.track_color = zone_marker_scaled_color(owner_color, medallion_track_brightness * pulse);
        ring.fill_color = zone_marker_scaled_color(hud_team_color(hill_owner_team(h.steal_dir)), pulse);
    }
    const int font = get_world_hud_label_bitmap_font();
    const NameLabelTex* role = nullptr;
    if (g_alpine_game_config.world_hud_cp_role_text) {
        if (const auto attack = hill_local_role_is_attack(h, contested, locked)) {
            NameLabelTex& lbl = g_hill_role_labels[*attack ? 0 : 1];
            world_hud_ensure_text_label(lbl, *attack ? "Attack" : "Defend", font);
            role = &lbl;
        }
    }
    render_world_hud_medallion(koth_hill_icon_pos(h), face_bm, zone_marker_scaled_color(owner_color, brightness), ring,
        rm, now_ms, {{role, medallion_role_height}, {&ensure_hill_name_tex(h, font), medallion_name_height}});
}

static void render_koth_icon_for_hill(const HillInfo& h, WorldHUDRenderMode rm)
{
    if (!h.trigger)
        return;

    if (g_alpine_game_config.world_hud_cp_medallions) {
        render_koth_medallion_for_hill(h, rm);
        return;
    }

    const rf::Vector3 world_pos = koth_hill_icon_pos(h);
    const WorldHUDView view = make_world_hud_view(world_pos, true);

    const float ring_base = g_koth_hud_tuning.icon_base_scale;
    float ring_scale = std::clamp(ring_base * view.dist_factor, WorldHUDRender::min_scale, WorldHUDRender::max_scale);
    const bool contested = hill_vis_contested(const_cast<HillInfo&>(h));
    const bool locked = (h.lock_status != HillLockStatus::HLS_Available);

    int ring_bmp = 0;
    bool esc_show_role_icon = false;

    // neutral base ring
    if (contested) {
        ring_bmp = g_world_hud_assets.koth_neutral_c;
    }
    else if (locked) {
        ring_bmp = g_world_hud_assets.koth_neutral_l;
    }
    else if (gt_is_esc() && !multi_spectate_is_spectating() && rf::local_player) {
        const HillOwner local_team = (rf::local_player->team == 0) ? HillOwner::HO_Red : HillOwner::HO_Blue;
        const HillOwner owner = h.ownership;
        const bool local_can_attack = esc_team_can_attack_hill(h, local_team);
        const bool hill_is_neutral = (h.ownership == HillOwner::HO_Neutral);

        const int neutral_atk_bmp = g_world_hud_assets.koth_neutral_atk;
        const int atk_bmp = (owner == HillOwner::HO_Red)
            ? g_world_hud_assets.koth_atk_red
            : (owner == HillOwner::HO_Blue) ? g_world_hud_assets.koth_atk_blue
            : neutral_atk_bmp;
        const int def_bmp = (owner == HillOwner::HO_Red)
            ? g_world_hud_assets.koth_def_red
            : (owner == HillOwner::HO_Blue) ? g_world_hud_assets.koth_def_blue
            : g_world_hud_assets.koth_neutral_def;

        ring_bmp = hill_is_neutral ? neutral_atk_bmp : (local_can_attack ? atk_bmp : def_bmp);
        esc_show_role_icon = true;
    }
    else if (gt_is_rev() && !multi_spectate_is_spectating()) {
        const bool local_is_red = (rf::local_player && rf::local_player->team == 0);
        ring_bmp = local_is_red ? g_world_hud_assets.koth_neutral_atk : g_world_hud_assets.koth_neutral_def;
    }
    else {
        ring_bmp = g_world_hud_assets.koth_neutral;
    }

    // owned base ring
    if (!esc_show_role_icon) {
        if (h.ownership == HillOwner::HO_Red) {
            ring_bmp = contested ? g_world_hud_assets.koth_red_c
                       : locked  ? g_world_hud_assets.koth_red_l
                                 : g_world_hud_assets.koth_red;
        }
        else if (h.ownership == HillOwner::HO_Blue) {
            ring_bmp = contested ? g_world_hud_assets.koth_blue_c
                       : locked  ? g_world_hud_assets.koth_blue_l
                                 : g_world_hud_assets.koth_blue;
        }
    }

    // capture progress bar
    if (contested) {
        const float t = std::clamp(h.capture_progress, (uint8_t)0, (uint8_t)100) / 100.0f;

        const float track_w = (2.0f * ring_scale) * g_koth_hud_tuning.fill_vs_ring_scale;
        const float bar_h = ring_scale * 0.44f;

        const float cur_w = std::max(track_w * t, 1e-4f);
        if (cur_w > 1e-4f && bar_h > 1e-4f) {
            const rf::Vector3 right = camera_right();
            const rf::Vector3 up = camera_up();

            const float bar_y_offset = -0.7f * ring_scale;
            rf::Vector3 bar_pos = view.pos + up * bar_y_offset + right * (-0.5f * track_w + 0.5f * cur_w);

            const int fill_bmp = (h.steal_dir == HillOwner::HO_Red) ? g_world_hud_assets.koth_fill_red : g_world_hud_assets.koth_fill_blue;
            rf::gr::set_texture(fill_bmp, -1);

            rf::gr::bitmap_3d_angle_wh(&bar_pos, 0.0f, cur_w, bar_h, bitmap_mode_from(rm));
        }
    }

    // hill name label
    const int font = get_world_hud_label_bitmap_font();
    NameLabelTex& lbl = ensure_hill_name_tex(h, font);

    rf::gr::set_color(255, 255, 255, 255);
    if (lbl.bm != -1) {
        const float text_h_world = ring_scale * 0.55f;
        const float aspect = (lbl.w_px > 0 && lbl.h_px > 0) ? float(lbl.w_px) / float(lbl.h_px) : 1.0f;
        const float text_w_world = text_h_world * aspect;

        const rf::Vector3 up = camera_up();
        const float margin = ring_scale * -0.4f;
        const rf::Vector3 text_pos = view.pos + up * (ring_scale + margin + 0.5f * text_h_world);

        rf::gr::set_texture(lbl.bm, -1);
        rf::gr::bitmap_3d_angle_wh(&const_cast<rf::Vector3&>(text_pos), 0.0f, text_w_world, text_h_world,
                                   bitmap_mode_from(rm));
    }

    // icon ring
    rf::gr::set_texture(ring_bmp, -1);
    rf::gr::bitmap_3d_angle(&const_cast<rf::Vector3&>(view.pos), 0.0f, ring_scale, bitmap_mode_from(rm));
}

static void build_koth_hill_icons()
{
    if (!rf::is_multi || !multi_is_game_type_with_hills())
        return;

    const auto gt = rf::multi_get_game_type();
    const bool overdraw_enabled = g_alpine_game_config.world_hud_hill_overdraw;
    const bool is_rev_or_esc = gt == rf::NetGameType::NG_TYPE_REV || gt == rf::NetGameType::NG_TYPE_ESC;

    for (const auto& h : g_koth_info.hills) {
        auto render_mode = WorldHUDRenderMode::no_overdraw;

        if (overdraw_enabled) {
            // REV/ESC: only overdraw for active point
            // other modes: overdraw for all points
            const bool allow_overdraw_for_hill = !is_rev_or_esc || (h.lock_status == HillLockStatus::HLS_Available);

            if (allow_overdraw_for_hill) {
                render_mode = WorldHUDRenderMode::overdraw;
            }
        }

        render_koth_icon_for_hill(h, render_mode);
    }
}

static std::string payload_cart_status()
{
    switch (payload_state()) {
    case PayloadCartState::pushing:
        return std::format("x{}", payload_useful_pushers());
    case PayloadCartState::blocked:
        return "Blocked";
    case PayloadCartState::rolling_back:
        return "Rolling back";
    case PayloadCartState::finale:
        return "Delivered";
    case PayloadCartState::held: {
        const int seconds = payload_countdown_whole_seconds().value_or(1);
        return payload_in_setup() ? std::to_string(seconds) : std::format("Moving in {}", seconds);
    }
    default:
        return payload_cart_name();
    }
}

static void render_payload_cart_medallion()
{
    constexpr float idle_brightness = 0.5f;

    const rf::Mover* cart = payload_cart_mover();
    const auto cart_center = payload_cart_center();
    if (!cart || !cart_center)
        return;

    const PayloadCartState state = payload_state();
    const int64_t now_ms = world_hud_clock_ms();
    float brightness = idle_brightness;
    if (state == PayloadCartState::pushing || state == PayloadCartState::rolling_back
        || state == PayloadCartState::finale) {
        brightness = 1.0f;
    }
    else if (state == PayloadCartState::blocked) {
        brightness = zone_marker_pulse_at(now_ms, medallion_pulse_period_ms);
    }

    // The fill is the attackers' way to the next checkpoint. The rest is neutral, so the fill reads against it, or the
    // defenders' while they hold the cart.
    const rf::Color attackers = hud_team_color(payload_attacking_team());
    const rf::Color track = hud_team_color(payload_defenders_have_cart() ? payload_defending_team() : -1);
    const WorldMedallionRing ring{payload_next_checkpoint_progress(),
        zone_marker_scaled_color(track, medallion_track_brightness * brightness),
        zone_marker_scaled_color(attackers, brightness)};

    const NameLabelTex* status = nullptr;
    if (g_alpine_game_config.world_hud_payload_cart_status) {
        world_hud_ensure_text_label(g_payload_cart_status_label, payload_cart_status(),
            get_world_hud_label_bitmap_font());
        status = &g_payload_cart_status_label;
    }
    const auto rm = g_alpine_game_config.world_hud_hill_overdraw ? WorldHUDRenderMode::overdraw
                                                                 : WorldHUDRenderMode::no_overdraw;
    // Where the checkpoint holograms are, so it takes one's place as the cart arrives
    render_world_hud_medallion(payload_medallion_center(*cart_center),
        world_hud_medallion_face(payload_attacking_team()), zone_marker_scaled_color(attackers, brightness), ring, rm,
        now_ms, {{status, medallion_name_height}});
}

// Health/armor bar plate drawn above a player's name label during demo playback.
// offset_y is the plate's bottom edge; the plate extends upward so it never covers
// the player model. Both bars share one scale so the 50-unit notches line up; the
// scale grows in 50-unit steps when a value exceeds 100 (super health/armor amps).
static void render_player_info_bars(const rf::Vector3& pos, int offset_y, float life, float armor, float fade)
{
    rf::gr::Vertex dest;
    if (rf::gr::rotate_vertex(&dest, &pos))
        return;
    rf::gr::project_vertex(&dest);
    if (!(dest.flags & 1))
        return;

    const float ui_scale = g_alpine_game_config.get_world_hud_label_text_scale();
    const int health = std::max(0, static_cast<int>(std::lround(life)));
    const int armor_points = std::max(0, static_cast<int>(std::lround(armor)));
    const int bar_max = std::max({100, (health + 49) / 50 * 50, (armor_points + 49) / 50 * 50});

    const float px_per_unit = 0.6f * ui_scale;
    const int bar_w = std::max(1, static_cast<int>(std::lround(bar_max * px_per_unit)));
    const int bar_h = std::max(2, static_cast<int>(std::lround(4.0f * ui_scale)));
    constexpr int gap = 1;
    constexpr int pad = 1;

    const int plate_w = bar_w + 2 * pad;
    const int plate_h = 2 * bar_h + gap + 2 * pad;
    const int x = static_cast<int>(dest.sx) - plate_w / 2;
    const int y = static_cast<int>(dest.sy) + offset_y - plate_h;

    auto faded = [fade](int alpha) { return static_cast<int>(std::lround(alpha * fade)); };

    rf::gr::set_color(0, 0, 0, faded(140));
    rf::gr::rect(x, y, plate_w, plate_h);

    const int health_y = y + pad;
    const int armor_y = health_y + bar_h + gap;

    auto fill_w = [&](int value) {
        return static_cast<int>(std::lround(static_cast<float>(std::min(value, bar_max)) / bar_max * bar_w));
    };

    rf::gr::set_color(90, 200, 90, faded(220)); // health - green
    if (int w = fill_w(health); w > 0)
        rf::gr::rect(x + pad, health_y, w, bar_h);
    rf::gr::set_color(210, 175, 60, faded(220)); // armor - amber
    if (int w = fill_w(armor_points); w > 0)
        rf::gr::rect(x + pad, armor_y, w, bar_h);

    // notches every 50 units, spanning both bars
    rf::gr::set_color(0, 0, 0, faded(200));
    for (int notch = 50; notch < bar_max; notch += 50) {
        int notch_x = x + pad + static_cast<int>(std::lround(static_cast<float>(notch) / bar_max * bar_w));
        rf::gr::rect(notch_x, health_y, 1, 2 * bar_h + gap);
    }
}

void build_player_labels() {
    bool is_spectating = multi_spectate_is_spectating();
    bool demo_player_info = demo_playback_active() && g_alpine_game_config.world_hud_demo_player_info;
    bool show_all = is_spectating && (g_alpine_game_config.world_hud_spectate_player_labels || demo_player_info);
    bool is_team_mode = multi_is_team_game_type();
    bool show_teammates = g_alpine_game_config.world_hud_team_player_labels && is_team_mode && !is_spectating;
    auto spectate_target = multi_spectate_get_target_player();
    rf::Camera* const camera = rf::local_player ? rf::local_player->cam : nullptr;

    const int font = get_world_hud_font(g_alpine_game_config.get_world_hud_label_text_scale());
    const int base_font = get_world_hud_font(1.0f);
    bool has_teammate_override_color = false;
    uint8_t teammate_override_r = 0;
    uint8_t teammate_override_g = 0;
    uint8_t teammate_override_b = 0;
    uint8_t teammate_override_a = 0;

    if (g_alpine_game_config.teammate_label_color_override) {
        auto [r, g, b, a] = extract_color_components(*g_alpine_game_config.teammate_label_color_override);
        teammate_override_r = static_cast<uint8_t>(r);
        teammate_override_g = static_cast<uint8_t>(g);
        teammate_override_b = static_cast<uint8_t>(b);
        teammate_override_a = static_cast<uint8_t>(a);
        has_teammate_override_color = true;
    }

    auto player_list = SinglyLinkedList{rf::player_list};

    for (auto& player : player_list) {
        rf::Entity* player_entity = rf::entity_from_handle(player.entity_handle);

        if (!player_entity) {
            continue; // not spawned
        }

        if (rf::entity_is_dying(player_entity)) {
            continue; // dying
        }

        if (player_entity == rf::local_player_entity) {
            continue; // myself
        }

        // Determine if this player's label should be shown
        if (!(show_all || (show_teammates && player.team == rf::local_player->team))) {
            continue; // Don't show non-teammates if not spectating
        }

        if (is_spectating && spectate_target && &player == spectate_target) {
            continue; // Don't show spectated player label
        }

        rf::Vector3 string_pos = player_entity->pos;
        string_pos.y += 0.85f;
        const float fade = camera ? fog_far_clip_fade(string_pos.distance_to(rf::camera_get_pos(camera))) : 1.0f;
        if (!(fade > 0.0f)) {
            continue;
        }
        std::string label = player.name;

        // determine label width
        const auto [text_width, text_height] = rf::gr::get_string_size(label, font);
        const int base_text_height = rf::gr::get_font_height(base_font);
        int half_text_width = text_width / 2;
        int centered_offset_y = -25 - ((text_height - base_text_height) / 2);

        uint8_t label_r = 200;
        uint8_t label_g = 200;
        uint8_t label_b = 200;
        uint8_t label_a = 223;

        if (is_spectating) {
            if (is_team_mode) {
                if (player.team) {
                    label_r = 0x34;
                    label_g = 0x4E;
                    label_b = 0xA7;
                }
                else {
                    label_r = 0xA7;
                    label_g = 0x00;
                    label_b = 0x00;
                }
            }
        }
        else if (has_teammate_override_color) {
            label_r = teammate_override_r;
            label_g = teammate_override_g;
            label_b = teammate_override_b;
            label_a = teammate_override_a;
        }

        label_a = static_cast<uint8_t>(std::lround(label_a * fade));
        render_string_3d(string_pos, label.c_str(), -half_text_width, centered_offset_y, font, {label_r, label_g, label_b, label_a});

        if (demo_player_info) {
            render_player_info_bars(string_pos, centered_offset_y - 2, player_entity->life,
                                    player_entity->armor, fade);
        }
    }
}

void build_ephemeral_world_hud_sprite_icons() {
    std::erase_if(ephemeral_world_hud_sprites, [](const EphemeralWorldHUDSprite& es) {
        return !es.timestamp.valid() || es.timestamp.elapsed();
    });

    if (ephemeral_world_hud_sprites.empty()) {
        return;
    }

    const int base_font = get_world_hud_font(1.f);
    const int font =
        get_world_hud_font(g_alpine_game_config.get_world_hud_ping_label_text_scale());

    for (const auto& es : ephemeral_world_hud_sprites) {
        rf::gr::set_color(es.color);
        if (es.bitmap != -1) {
            do_render_world_hud_sprite(es.pos, 1.0f, es.bitmap, es.render_mode, true, true, true);
        }

        // Determine label's width.
        const auto [text_width, text_height] = rf::gr::get_string_size(es.label, font);
        const int half_text_width = text_width / 2;
        const int base_text_height = rf::gr::get_font_height(base_font);
        const int offset_y = -25 - (text_height - base_text_height);

        render_string_3d(es.pos, es.label.c_str(), -half_text_width, offset_y, font, es.color);
    }
}

// Crit damage numbers read as a different class of event, not just a bigger number.
constexpr float world_hud_crit_damage_text_scale = 1.5f;

void build_ephemeral_world_hud_strings() {
    std::erase_if(ephemeral_world_hud_strings, [] (const EphemeralWorldHUDString& es) {
        return !es.timestamp.valid() || es.timestamp.elapsed();
    });

    if (ephemeral_world_hud_strings.empty()) {
        return;
    }

    const int base_font = get_world_hud_font(1.f);
    const int dmg_font =
         get_world_hud_font(g_alpine_game_config.get_world_hud_damage_text_scale());
    const int critical_font = get_world_hud_font(
        g_alpine_game_config.get_world_hud_damage_text_scale() * world_hud_crit_damage_text_scale
    );

    for (const EphemeralWorldHUDString& es : ephemeral_world_hud_strings) {
        const int font = es.crit ? critical_font : dmg_font;
        rf::Vector3 string_pos = es.pos;
        // A repair sits on its hit point at arm's length, where the lift and rise sized for a victim's
        // centre would carry it off the top of the screen.
        string_pos.y += es.repair ? 0.f : .85f;

        if (es.float_away) {
            // Calculate the progress of the fade effect.
            const float progress = es.timestamp.elapsed_frac();
            string_pos.y += progress * (es.repair ? .5f : 3.f);

            // Apply wind.
            const float elapsed_sec = es.timestamp.time_since_sec();
            const float wind_amplitude = .15f;
            const float wind_phase = elapsed_sec * 2.f;
            string_pos.x +=
                wind_amplitude * std::sin(wind_phase + es.wind_phase_offset);
            string_pos.z +=
                wind_amplitude * std::cos(wind_phase + es.wind_phase_offset * .8f);
        }

        const std::string label = (es.repair ? "+" : "") + std::to_string(es.damage);
        const auto [text_width, text_height] = rf::gr::get_string_size(label, font);
        const int half_text_width = text_width / 2;
        const int base_text_height = rf::gr::get_font_height(base_font);
        const int centered_offset_y = -25 - ((text_height - base_text_height) / 2);

        render_string_3d(
            string_pos,
            label.c_str(),
            -half_text_width,
            centered_offset_y,
            font,
            es.color
        );
    }
}

static rf::Player* world_hud_viewed_player()
{
    if (multi_spectate_is_spectating()) {
        return multi_spectate_get_target_player();
    }
    return rf::local_player;
}

static int world_hud_viewer_team()
{
    const rf::Player* viewer = world_hud_viewed_player();
    return viewer ? static_cast<int>(viewer->team) : -1;
}

static int objective_carrier_icon(bool carrier_is_friendly)
{
    return carrier_is_friendly ? g_world_hud_assets.sal_wait : g_world_hud_assets.bag_player_icon;
}

void build_bag_icon()
{
    bagman_update_dynamic_light();
    // No icon during the initial spawn delay — the bag doesn't yet exist.
    if (g_bagman_info.state == BagState::BS_Delayed) return;
    if (g_bagman_info.state == BagState::BS_Carried) {
        if (!g_bagman_info.carrier) return;
        if (bagman_viewer_is_carrier_first_person()) return;
        rf::Entity* carrier_ep = rf::entity_from_handle(g_bagman_info.carrier->entity_handle);
        if (!carrier_ep) return;

        rf::Vector3 pos = carrier_ep->pos;
        pos.y += WorldHUDRender::bag_player_icon_offset;

        const bool carrier_is_friendly = gt_is_tbag() && g_bagman_info.carrier->team == world_hud_viewer_team();
        do_render_world_hud_sprite(pos, 0.6f, objective_carrier_icon(carrier_is_friendly),
            WorldHUDRenderMode::overdraw, true, true, true);
        return;
    }

    // Bag is at home or dropped
    rf::Vector3 vec;
    if (!bagman_get_client_pickup_pos(&vec)) return;

    const int bitmap_handle = g_world_hud_assets.bag_pickup_icon;
    do_render_world_hud_sprite(vec, 0.6f, bitmap_handle, WorldHUDRenderMode::overdraw, true, true, true);

    if (g_bagman_info.state == BagState::BS_Dropped && g_bagman_info.return_timer.valid()) {
        const int time_left_ms = std::max(0, g_bagman_info.return_timer.time_until());
        const float seconds = time_left_ms / 1000.0f;
        const std::string label = std::format("{:.1f}", seconds);

        const int font = get_world_hud_font(g_alpine_game_config.get_world_hud_countdown_text_scale());
        const auto [text_width, text_height] = rf::gr::get_string_size(label, font);
        const int half_text_width = text_width / 2;

        // Place the countdown above the icon
        rf::Vector3 text_pos = vec;
        text_pos.y += WorldHUDRender::bag_countdown_offset;

        render_string_3d(text_pos, label.c_str(), -half_text_width, -25, font, hud_amber_color);
    }
}

// Draw a countdown above a world position in the format ##.#
static void render_world_hud_countdown(const rf::Vector3& anchor, float y_offset, int time_left_ms)
{
    const std::string label = std::format("{:.1f}", std::max(0, time_left_ms) / 1000.0f);

    const int font = get_world_hud_font(g_alpine_game_config.get_world_hud_countdown_text_scale());
    const auto [text_width, text_height] = rf::gr::get_string_size(label, font);
    const int half_text_width = text_width / 2;

    rf::Vector3 text_pos = anchor;
    text_pos.y += y_offset;

    render_string_3d(text_pos, label.c_str(), -half_text_width, -25, font, hud_amber_color);
}

static int sal_icon_on_ground()    { return g_world_hud_assets.sal_take; }
static int sal_icon_spawn_wait()   { return g_world_hud_assets.sal_wait; }
static int sal_icon_base_red()     { return g_world_hud_assets.koth_red; }
static int sal_icon_base_blue()    { return g_world_hud_assets.koth_blue; }
static int sal_icon_deliver_red()  { return g_world_hud_assets.sal_base_red; }
static int sal_icon_deliver_blue() { return g_world_hud_assets.sal_base_blue; }

static void render_salvage_sprite(const rf::Vector3& pos, int bitmap_handle, WorldHUDRenderMode render_mode)
{
    do_render_world_hud_sprite(pos, 0.6f, bitmap_handle, render_mode, true, true, true);
}

// Team whose base should show the capture sprite.
static int salvage_deliver_base_team()
{
    rf::Player* viewer = world_hud_viewed_player();
    if (salvage_player_is_carrier(viewer)) {
        return viewer->team;
    }
    return -1;
}

// Scavenger's capture zone, with its timeout countdown near the end. The deliver sprite for the carrier.
static void build_scavenger_zone_icon(WorldHUDRenderMode render_mode)
{
    rf::Vector3 zone_pos{};
    if (!scavenger_get_zone(&zone_pos)) return;

    rf::Player* viewer = world_hud_viewed_player();
    int bitmap_handle = g_world_hud_assets.koth_neutral;
    if (salvage_player_is_carrier(viewer)) {
        bitmap_handle = viewer->team == rf::TEAM_RED ? sal_icon_deliver_red() : sal_icon_deliver_blue();
    }
    zone_pos.y += WorldHUDRender::ctf_flag_offset;
    render_salvage_sprite(zone_pos, bitmap_handle, render_mode);
    const int time_left_ms = scavenger_get_zone_time_left_ms();
    if (time_left_ms <= kScavZoneCountdownVisibleMs) {
        render_world_hud_countdown(zone_pos, WorldHUDRender::bag_countdown_offset, time_left_ms);
    }
}

// Draw Salvage's flag sprites.
void build_salvage_icons()
{
    // Scavenger always overdraws, like Bagman.
    const auto render_mode = (gt_is_scavenger() || g_alpine_game_config.world_hud_flag_overdraw)
        ? WorldHUDRenderMode::overdraw : WorldHUDRenderMode::no_overdraw;
    const SalFlagState state = salvage_get_state();

    // Both capture bases are marked in every flag state.
    rf::Vector3 base_red{};
    rf::Vector3 base_blue{};
    if (salvage_get_base_positions(&base_red, &base_blue)) {
        const int deliver_team = salvage_deliver_base_team();
        base_red.y += WorldHUDRender::ctf_flag_offset;
        base_blue.y += WorldHUDRender::ctf_flag_offset;
        render_salvage_sprite(base_red,
            deliver_team == rf::TEAM_RED ? sal_icon_deliver_red() : sal_icon_base_red(), render_mode);
        render_salvage_sprite(base_blue,
            deliver_team == rf::TEAM_BLUE ? sal_icon_deliver_blue() : sal_icon_base_blue(), render_mode);
    }
    build_scavenger_zone_icon(render_mode);

    if (state == SalFlagState::Carried) {
        rf::Player* carrier = salvage_get_carrier();
        if (carrier && !salvage_viewer_is_carrier_first_person()) {
            if (rf::Entity* carrier_ep = rf::entity_from_handle(carrier->entity_handle)) {
                rf::Vector3 pos = carrier_ep->pos;
                pos.y += WorldHUDRender::bag_player_icon_offset;
                // Team-relative marker.
                const int viewer_team = world_hud_viewer_team();
                const bool carrier_is_friendly =
                    viewer_team >= 0 && viewer_team == static_cast<int>(carrier->team);
                render_salvage_sprite(pos, objective_carrier_icon(carrier_is_friendly), render_mode);
            }
        }
        return; // nothing marks the vacant spawn while somebody is running the flag
    }

    if (state == SalFlagState::AtSpawn || state == SalFlagState::Dropped) {
        // Gated on state, not on the item: the flag item stays alive while carried.
        rf::Vector3 flag_pos;
        if (salvage_get_client_flag_pos(&flag_pos)) {
            flag_pos.y += WorldHUDRender::ctf_flag_offset;
            render_salvage_sprite(flag_pos, sal_icon_on_ground(), render_mode);
            if (state == SalFlagState::Dropped) {
                render_world_hud_countdown(flag_pos, WorldHUDRender::bag_countdown_offset,
                    salvage_get_time_left_ms());
            }
        }
        return; // a dropped flag is marked where it lies
    }

    // Delayed: no flag exists yet.
    if (state != SalFlagState::Delayed || !salvage_spawn_is_known()) {
        return; // the server hasn't told us where home is yet
    }

    rf::Vector3 spawn_pos = salvage_get_spawn_pos();
    spawn_pos.y += WorldHUDRender::ctf_flag_offset;
    render_salvage_sprite(spawn_pos, sal_icon_spawn_wait(), render_mode);
    render_world_hud_countdown(spawn_pos, WorldHUDRender::bag_countdown_offset, salvage_get_time_left_ms());
}

static inline void make_onb_edge_with_up(const rf::Vector3& dir_norm, const rf::Vector3& up_exact, rf::Matrix3& M)
{
    rf::Vector3 r = dir_norm;
    rf::Vector3 u = up_exact;
    u.normalize_safe();

    u = u - r * r.dot_prod(u);
    u.normalize_safe();

    rf::Vector3 f = r.cross(u);
    f.normalize_safe();

    // avoid drift
    u = f.cross(r);
    u.normalize_safe();

    M.rvec = r;
    M.uvec = u;
    M.fvec = f;
}

static inline void face_camera(const rf::Vector3& cam_pos, const rf::Vector3& quad_pos, rf::Matrix3& M)
{
    rf::Vector3 view = cam_pos - quad_pos;
    view.normalize_safe();
    if (M.fvec.dot_prod(view) < 0.0f) {
        M.rvec *= -1.0f;
        M.fvec *= -1.0f;
    }
}

static void draw_edge_oriented_single_bottom(const rf::Vector3& a, const rf::Vector3& b, float thickness, const rf::Vector3& up_exact, WorldHUDRenderMode mode)
{
    rf::Vector3 x = b - a;
    const float len = x.len();
    if (len <= 1e-4f || thickness <= 1e-5f)
        return;

    x *= (1.0f / len);

    rf::Camera* cam = rf::local_player ? rf::local_player->cam : nullptr;
    const rf::Vector3 cam_pos = cam ? rf::camera_get_pos(cam) : rf::Vector3{0, 0, 0};

    rf::Matrix3 M{};
    make_onb_edge_with_up(x, up_exact, M);

    const float height_scale = std::max(0.0f, g_alpine_game_config.control_point_outline_height_scale);
    const float half_h = 0.5f * thickness * height_scale;
    const float half_w = 0.5f * len;

    // align quad with bottom edge
    rf::Vector3 center = (a + b) * 0.5f + M.uvec * half_h;

    face_camera(cam_pos, center, M);

    rf::gr::set_texture(g_world_hud_assets.koth_ring_fade, -1);
    gr_3d_bitmap_oriented_wh(&center, &M, half_w, half_h, bitmap_mode_from(mode));
}

static void draw_box_trigger_bottom_outline_colored(const rf::Trigger* t, float thickness, WorldHUDRenderMode mode,
    rf::ubyte r, rf::ubyte g, rf::ubyte b, rf::ubyte a, float outline_offset)
{
    if (!t)
        return;

    const rf::Vector3 c = t->pos;
    const auto& o = t->orient;
    const rf::Vector3 he = t->box_size * 0.5f;

    const rf::Vector3 base00 = c + o.rvec * (-he.x) + o.uvec * (-he.y) + o.fvec * (-he.z);
    const rf::Vector3 base01 = c + o.rvec * (-he.x) + o.uvec * (-he.y) + o.fvec * (+he.z);
    const rf::Vector3 base11 = c + o.rvec * (+he.x) + o.uvec * (-he.y) + o.fvec * (+he.z);
    const rf::Vector3 base10 = c + o.rvec * (+he.x) + o.uvec * (-he.y) + o.fvec * (-he.z);

    const rf::Vector3 offset = o.uvec * outline_offset;

    const rf::Vector3 p00 = base00 + offset;
    const rf::Vector3 p01 = base01 + offset;
    const rf::Vector3 p11 = base11 + offset;
    const rf::Vector3 p10 = base10 + offset;

    rf::gr::set_color(r, g, b, a);
    const rf::Vector3 up_exact = o.uvec;

    draw_edge_oriented_single_bottom(p00, p01, thickness, up_exact, mode);
    draw_edge_oriented_single_bottom(p01, p11, thickness, up_exact, mode);
    draw_edge_oriented_single_bottom(p11, p10, thickness, up_exact, mode);
    draw_edge_oriented_single_bottom(p10, p00, thickness, up_exact, mode);
}

static void draw_ring_outline_on_plane_colored(const rf::Vector3& center_on_plane, const rf::Vector3& axis_u_in, float radius, float thickness,
    WorldHUDRenderMode mode, rf::ubyte r, rf::ubyte g, rf::ubyte b, rf::ubyte a, float lift_along_u)
{
    if (radius <= 0.f || thickness <= 0.f)
        return;

    rf::gr::set_color(r, g, b, a);
    rf::gr::set_texture(g_world_hud_assets.koth_ring_fade, -1);

    rf::Vector3 axis_u = axis_u_in;
    axis_u.normalize_safe();

    // Orthonormal basis on the plane of the ring
    rf::Vector3 r0 = std::fabs(axis_u.dot_prod({0, 1, 0})) < 0.95f ? rf::Vector3{0, 1, 0}.cross(axis_u) : rf::Vector3{1, 0, 0}.cross(axis_u);
    r0.normalize_safe();
    rf::Vector3 f0 = axis_u.cross(r0);
    f0.normalize_safe();

    // Use configured segment count
    int segs = g_alpine_game_config.control_point_outline_segments;

    const float dth = (2.0f * 3.14159265f) / float(segs);
    const float th0 = 0.5f * dth;

    auto circle_pt = [&](float th) {
        return center_on_plane + r0 * (radius * std::cos(th)) + f0 * (radius * std::sin(th));
    };

    // Height scaling
    const float height_scale = std::max(0.0f, g_alpine_game_config.control_point_outline_height_scale);
    const float half_h = 0.5f * thickness * height_scale;
    if (half_h <= 1e-5f)
        return;

    rf::Vector3 prev = circle_pt(th0);

    for (int i = 1; i <= segs; ++i) {
        const float th = th0 + i * dth;
        rf::Vector3 cur = circle_pt(th);

        rf::Matrix3 M{};
        M.rvec = (cur - prev);
        const float chord_len = M.rvec.len();
        if (chord_len > 1e-5f) {
            M.rvec *= (1.0f / chord_len);
            M.uvec = axis_u;
            M.fvec = M.rvec.cross(M.uvec);
            M.fvec.normalize_safe();
            M.uvec = M.fvec.cross(M.rvec);
            M.uvec.normalize_safe();

            const float half_w = 0.5f * chord_len; // width along the ring segment
            const rf::Vector3 mid = (prev + cur) * 0.5f;

            // place on the plane + any extra lift, then raise by half_h so bottom sits on plane
            rf::Vector3 center = mid + M.uvec * (lift_along_u + half_h);

            if (rf::Camera* cam = rf::local_player ? rf::local_player->cam : nullptr) {
                const rf::Vector3 cam_pos = rf::camera_get_pos(cam);
                face_camera(cam_pos, center, M);
            }

            gr_3d_bitmap_oriented_wh(&center, &M, half_w, half_h, bitmap_mode_from(mode));
        }

        prev = cur;
    }
}

static inline void draw_sphere_ring_outline(const rf::Trigger* t, float thickness, WorldHUDRenderMode mode,
    rf::ubyte r, rf::ubyte g, rf::ubyte b, rf::ubyte a, float outline_offset)
{
    if (!t || t->radius <= 0.f)
        return;
    const rf::Vector3 center_on_plane = t->pos;
    const rf::Vector3 axis_u = {0.f, 1.f, 0.f};
    draw_ring_outline_on_plane_colored(center_on_plane, axis_u, t->radius, thickness, mode, r, g, b, a, outline_offset);
}

static inline void draw_sphere_as_cylinder_base_outline(const rf::Trigger* t, float thickness, WorldHUDRenderMode mode,
    rf::ubyte r, rf::ubyte g, rf::ubyte b, rf::ubyte a, float outline_offset, bool use_trigger_up)
{
    if (!t || t->radius <= 0.f)
        return;
    rf::Vector3 axis = use_trigger_up ? t->orient.uvec : rf::Vector3{0.f, 1.f, 0.f};
    axis.normalize_safe();
    const rf::Vector3 base_center = t->pos - axis * t->radius;
    draw_ring_outline_on_plane_colored(base_center, axis, t->radius, thickness, mode, r, g, b, a, outline_offset);
}

static inline float cylinder_radius_for_box_inscribed(const rf::Trigger* t)
{
    const float hx = 0.5f * std::fabs(t->box_size.x);
    const float hz = 0.5f * std::fabs(t->box_size.z);
    return std::min(hx, hz);
}

static inline void draw_box_as_cylinder_base_outline(const rf::Trigger* t, float thickness, WorldHUDRenderMode mode,
    rf::ubyte r, rf::ubyte g, rf::ubyte b, rf::ubyte a, float outline_offset)
{
    if (!t)
        return;
    const float radius = cylinder_radius_for_box_inscribed(t);
    const rf::Vector3 u = t->orient.uvec;
    const rf::Vector3 he = t->box_size * 0.5f;
    const rf::Vector3 base_center = t->pos + u * (-he.y);
    draw_ring_outline_on_plane_colored(base_center, u, radius, thickness, mode, r, g, b, a, outline_offset);
}

// Use trigger to determine base center
static inline bool koth_base_and_axis_for_hill(const HillInfo& h, const rf::Trigger* t, rf::Vector3& base_center, rf::Vector3& axis_u, float offset)
{
    if (!t)
        return false;

    // determine axis
    axis_u = g_koth_info.rules.cyl_use_trigger_up ? t->orient.uvec : rf::Vector3{0.f, 1.f, 0.f};
    axis_u.normalize_safe();
    if (axis_u.len() <= 1e-5f)
        axis_u = {0.f, 1.f, 0.f};

    // decide base center from trigger type
    if (t->type == 1) { // box: bottom face center
        const rf::Vector3 he = t->box_size * 0.5f;
        base_center = t->pos + t->orient.uvec * (-he.y);
    }
    else { // sphere: center plane
        base_center = t->pos - axis_u * t->radius;
    }

    base_center += axis_u * offset;

    return true;
}

// Use handler position to determine column height above base plane
static inline float koth_column_height_for_hill(const HillInfo& h, const rf::Vector3& base_center, const rf::Vector3& axis_u)
{
    if (h.handler) {
        const rf::Vector3 delta = h.handler->pos - base_center;
        const float along = (delta.dot_prod(axis_u) / 3.0f) * g_alpine_game_config.control_point_column_height_scale;
        return std::max(along, 0.0f);
    }
    
    return 0.0f; // should never happen
}

// Draw light column at center of control point
static void draw_ring_light_column_colored(const rf::Vector3& base_center, const rf::Vector3& axis_u_in,
    float radius, float height, WorldHUDRenderMode mode, rf::ubyte r, rf::ubyte g, rf::ubyte b, rf::ubyte a)
{
    if (radius <= 1e-6f || height <= 1e-6f)
        return;

    rf::Vector3 axis_u = axis_u_in;
    axis_u.normalize_safe();

    rf::gr::set_color(r, g, b, a);
    rf::gr::set_texture(g_world_hud_assets.koth_ring_fade, -1);

    // orthonormal basis on the ring plane
    rf::Vector3 r0 = std::fabs(axis_u.dot_prod({0, 1, 0})) < 0.95f ? rf::Vector3{0, 1, 0}.cross(axis_u) : rf::Vector3{1, 0, 0}.cross(axis_u);
    r0.normalize_safe();
    rf::Vector3 f0 = axis_u.cross(r0);
    f0.normalize_safe();

    const int segs = g_alpine_game_config.control_point_column_segments;
    const float dth = (2.0f * 3.14159265f) / float(segs);
    const float th0 = 0.5f * dth;

    auto circle_pt = [&](float th) {
        return base_center + r0 * (radius * std::cos(th)) + f0 * (radius * std::sin(th));
    };

    rf::Vector3 prev = circle_pt(th0);

    const float half_h = 0.5f * height; // center at half height
    const float lift = 0.0f; // start at base

    for (int i = 1; i <= segs; ++i) {
        const float th = th0 + i * dth;
        rf::Vector3 cur = circle_pt(th);

        rf::Matrix3 M{};
        M.rvec = (cur - prev);
        const float chord_len = M.rvec.len();
        if (chord_len > 1e-5f) {
            M.rvec *= (1.0f / chord_len);
            M.uvec = axis_u;
            M.fvec = M.rvec.cross(M.uvec);
            M.fvec.normalize_safe();
            M.uvec = M.fvec.cross(M.rvec);
            M.uvec.normalize_safe();

            const float half_w = 0.5f * chord_len;
            const rf::Vector3 mid = (prev + cur) * 0.5f;

            rf::Vector3 center = mid + M.uvec * (lift + half_h);

            if (rf::Camera* cam = rf::local_player ? rf::local_player->cam : nullptr) {
                const rf::Vector3 cam_pos = rf::camera_get_pos(cam);
                face_camera(cam_pos, center, M);
            }

            // gradient fades vertically
            gr_3d_bitmap_oriented_wh(&center, &M, half_w, half_h, bitmap_mode_from(mode));
        }

        prev = cur;
    }
}

static void build_koth_hill_outlines()
{
    if (!rf::is_multi || !multi_is_game_type_with_hills())
        return;

    const auto mode = WorldHUDRenderMode::no_overdraw_glow;

    for (const auto& h : g_koth_info.hills) {
        rf::Trigger* trig = h.trigger ? h.trigger : koth_resolve_trigger_from_uid(h.trigger_uid);
        if (!trig)
            continue;

        rf::ubyte r, g, b, a;
        koth_owner_color(h.ownership, h.lock_status, r, g, b, a);

        // outline
        if (trig->type == 0 && h.handler && h.handler->sphere_to_cylinder) {
            // sphere to cylinder with base ring
            draw_sphere_as_cylinder_base_outline(trig, 0.08f, mode, r, g, b, a, h.outline_offset, g_koth_info.rules.cyl_use_trigger_up);
        }
        else if (trig->type == 1 && h.handler && h.handler->sphere_to_cylinder) {
            // box to cylinder with base ring
            draw_box_as_cylinder_base_outline(trig, 0.08f, mode, r, g, b, a, h.outline_offset);
        }
        else if (trig->type == 1) {
            // rectangular outline for box
            draw_box_trigger_bottom_outline_colored(trig, 0.08f, mode, r, g, b, a, h.outline_offset);
        }
        else {
            // sphere ring (mid plane)
            draw_sphere_ring_outline(trig, 0.08f, mode, r, g, b, a, h.outline_offset);
        }

        // light column
        rf::Vector3 base_center{}, axis_u{};
        if (koth_base_and_axis_for_hill(h, trig, base_center, axis_u, h.outline_offset)) {
            const float cheight = koth_column_height_for_hill(h, base_center, axis_u);
            const float cradius = 1.0f; // maybe make configurable on handler event?
            if (cheight > 0.02f) {
                draw_ring_light_column_colored(base_center, axis_u, cradius, cheight, mode, r, g, b, a);
            }
        }
    }
}

void hud_world_do_frame() {
    if (rf::is_multi && g_alpine_game_config.world_hud_ctf_icons && rf::multi_get_game_type() == rf::NetGameType::NG_TYPE_CTF) {
        build_ctf_flag_icons();
    }
    // Unconditional: it also deletes the zone light once Scavenger is gone.
    scavenger_zone_render();
    if (rf::is_multi && salvage_framework_active()) {
        salvage_update_dynamic_light();
        // The flag marker toggles cover Salvage only.
        if (gt_is_scavenger() || g_alpine_game_config.world_hud_ctf_icons) {
            build_salvage_icons();
        }
    }
    if (rf::is_multi && gt_is_bagman_any()) {
        build_bag_icon();
    }
    payload_world_render();
    route_arrows_render();
    if (rf::is_multi && multi_is_game_type_with_hills()) {
        build_koth_hill_icons();
        build_koth_hill_outlines();
    }
    if (payload_active()) {
        render_payload_cart_medallion();
    }
    if (g_pre_match_active || (draw_mp_spawn_world_hud && (!rf::is_multi || rf::is_server)) ||
        (demo_playback_active() && g_alpine_game_config.world_hud_demo_spawns)) {
        build_mp_respawn_icons();
    }
    if (!world_hud_sprite_events.empty()) {
        build_world_hud_sprite_icons();
    }
    if (!ephemeral_world_hud_sprites.empty()) {
        build_ephemeral_world_hud_sprite_icons();
    }
    if (!ephemeral_world_hud_strings.empty()) {
        build_ephemeral_world_hud_strings();
    }
    if (rf::is_multi &&
    ((multi_spectate_is_spectating() &&
    (g_alpine_game_config.world_hud_spectate_player_labels ||
    (demo_playback_active() && g_alpine_game_config.world_hud_demo_player_info))) ||
    (!multi_spectate_is_spectating() && g_alpine_game_config.world_hud_team_player_labels && multi_is_team_game_type()))) {
        build_player_labels();
    }
}

void populate_world_hud_sprite_events()
{
    world_hud_sprite_events.clear();

    std::vector<rf::Event*> events = rf::find_all_events_by_type(rf::EventType::World_HUD_Sprite);

    for (rf::Event* event : events) {
        // A savegame restore deletes events its level state does not list
        if (event->obj_flags & rf::OF_DELAYED_DELETE) {
            continue;
        }
        if (auto* hud_sprite_event = dynamic_cast<EventWorldHUDSprite*>(event)) {
            world_hud_sprite_events.insert(hud_sprite_event);
            hud_sprite_event->build_sprite_ints();
        }
    }
}

void populate_fullscreen_overlay_events()
{
    fullscreen_overlay_events.clear();

    auto image_events = rf::find_all_events_by_type(rf::EventType::AF_Fullscreen_Image);
    for (rf::Event* event : image_events) {
        if (event->obj_flags & rf::OF_DELAYED_DELETE) {
            continue;
        }
        if (auto* overlay = dynamic_cast<EventFullscreenOverlayBase*>(event)) {
            fullscreen_overlay_events.insert(overlay);
        }
    }

    auto color_events = rf::find_all_events_by_type(rf::EventType::AF_Fullscreen_Color);
    for (rf::Event* event : color_events) {
        if (event->obj_flags & rf::OF_DELAYED_DELETE) {
            continue;
        }
        if (auto* overlay = dynamic_cast<EventFullscreenOverlayBase*>(event)) {
            fullscreen_overlay_events.insert(overlay);
        }
    }
}

// Demo seek: the burst feeds minutes of packets in a few wall seconds, and these all
// age on wall clock - damage numbers pile up and a map-start fullscreen image outlives
// the jump. Drop them; a finite overlay is transient, an infinite one is level state.
void hud_world_seek_reset()
{
    ephemeral_world_hud_strings.clear();
    ephemeral_world_hud_sprites.clear();
    for (auto* overlay : fullscreen_overlay_events) {
        if (overlay->duration > 0.0f || overlay->fading_out_early) {
            overlay->active = false;
        }
    }
}

void hud_world_level_unload()
{
    world_hud_sprite_events.clear();
    fullscreen_overlay_events.clear();
    payload_world_level_unload();
    route_arrows_clear();
}

void fullscreen_overlay_do_frame()
{
    if (!rf::gameseq_in_gameplay()) return;
    for (auto* overlay : fullscreen_overlay_events) {
        if (!overlay->active) continue;

        if (overlay->is_finished()) {
            overlay->active = false;
            continue;
        }

        float alpha = overlay->compute_alpha();
        if (alpha > 0.0f) {
            overlay->render(alpha);
        }
    }
}

void add_location_ping_world_hud_sprite(rf::Vector3 pos, std::string player_name, int player_id)
{
    if (!g_alpine_game_config.show_location_pings) {
        return;
    }

    // Remove any existing entry from the same player name
    std::erase_if(ephemeral_world_hud_sprites,
        [&](const EphemeralWorldHUDSprite& es) { return es.player_id == player_id; });

    auto bitmap = rf::bm::load("af_wh_ping1.tga", -1, true);

    EphemeralWorldHUDSprite es;
    es.bitmap = bitmap;
    es.pos = pos;
    es.label = player_name;
    es.player_id = player_id;
    es.timestamp.set(4000);
    es.render_mode = WorldHUDRenderMode::overdraw_colorized;

    if (g_alpine_game_config.location_ping_color_override) {
        es.color = rf::Color::from_hex(*g_alpine_game_config.location_ping_color_override);
    }
    else {
        es.color = {255, 255, 255, 223};
    }

    play_local_sound_3d(get_custom_sound_id(1), pos, 0, 1.0f);

    ephemeral_world_hud_sprites.push_back(es);
}

void add_damage_notify_world_hud_string(rf::Vector3 pos, uint8_t damaged_player_id, int hull_handle, uint16_t damage,
                                       bool died, bool crit, bool repair)
{
    if (!g_alpine_game_config.world_hud_damage_numbers) {
        return; // turned off
    }

    std::uniform_real_distribution<float> wind_offset_dist(0.0f, 3.14f * 2);

    // Use cumulative damage values for the same player_id unless disabled
    if (!g_alpine_game_config.world_hud_alt_damage_indicators) {
        // Search for an existing entry with the same victim
        auto it = std::find_if(
            ephemeral_world_hud_strings.begin(), ephemeral_world_hud_strings.end(),
            [damaged_player_id, hull_handle, repair](const EphemeralWorldHUDString& es) {
                return es.player_id == damaged_player_id && es.hull_handle == hull_handle && es.repair == repair;
            });

        if (it != ephemeral_world_hud_strings.end()) {
            // If found, sum the damage values and remove the old entry
            damage += it->damage;
            crit = crit || it->crit;
            ephemeral_world_hud_strings.erase(it);
        }
    }

    EphemeralWorldHUDString es;
    es.pos = pos;
    es.player_id = damaged_player_id;
    es.hull_handle = hull_handle;
    es.damage = damage;
    es.timestamp.set_ms(damage_number_merge_ms);
    es.float_away = true;
    es.wind_phase_offset = wind_offset_dist(g_rng);
    es.crit = crit;
    es.repair = repair;

    // A crit or a repair keeps its own colour even under the user override: the colour is what
    // separates it from an ordinary hit.
    if (repair) {
        es.color = {64, 255, 64, 255};
    }
    else if (crit) {
        es.color = {255, 80, 0, 255};
    }
    else if (g_alpine_game_config.damage_notify_color_override)
    {
        es.color = rf::Color::from_hex(*g_alpine_game_config.damage_notify_color_override);
    }
    else {
        es.color = {255, 255, 0, 255};
    }

    ephemeral_world_hud_strings.push_back(es);
}

ConsoleCommand2 worldhudaltdmgindicators_cmd{
    "cl_wh_altdmgindicators",
    []() {
        setting_console_set("world_hud_alt_damage_indicators", "toggle");
        rf::console::print("Individual world HUD damage indicators are {}", g_alpine_game_config.world_hud_alt_damage_indicators ? "enabled" : "disabled");
    },
    "Toggle individual vs. cumulative (default) world HUD damage indicator strings",
    "cl_wh_altdmgindicators",
};

ConsoleCommand2 worldhudctf_cmd{
    "cl_wh_ctf",
    []() {
        setting_console_set("world_hud_ctf_icons", "toggle");
        rf::console::print("CTF world HUD is {}", g_alpine_game_config.world_hud_ctf_icons ? "enabled" : "disabled");
    },
    "Toggle drawing of world HUD indicators for CTF flags",
    "cl_wh_ctf",
};

ConsoleCommand2 worldhudflagoverdraw_cmd{
    "cl_wh_flagoverdraw",
    []() {
        setting_console_set("world_hud_flag_overdraw", "toggle");
        rf::console::print(
            "World HUD overdraw for CTF flag sprites is {}",
            g_alpine_game_config.world_hud_flag_overdraw ? "enabled" : "disabled"
        );
    },
    "Toggle whether world HUD sprites for CTF flags are drawn on top of everything else",
    "cl_wh_flagoverdraw",
};

ConsoleCommand2 worldhudhilloverdraw_cmd{
    "cl_wh_cpoverdraw",
    []() {
        setting_console_set("world_hud_hill_overdraw", "toggle");
        rf::console::print(
            "World HUD overdraw for control point sprites or medallions and the Payload cart medallion is {}",
            g_alpine_game_config.world_hud_hill_overdraw ? "enabled" : "disabled"
        );
    },
    "Toggle whether control point sprites or medallions and the Payload cart medallion draw on top of everything",
    "cl_wh_cpoverdraw",
};

ConsoleCommand2 worldhudcpmedallions_cmd{
    "cl_wh_cpmedallions",
    []() {
        setting_console_set("world_hud_cp_medallions", "toggle");
        rf::console::print("World HUD control point medallions are {}",
                           g_alpine_game_config.world_hud_cp_medallions ? "enabled" : "disabled");
    },
    "Toggle whether control points show spinning medallions instead of sprites",
    "cl_wh_cpmedallions",
};

ConsoleCommand2 worldhudcproletext_cmd{
    "cl_wh_cproletext",
    []() {
        setting_console_set("world_hud_cp_role_text", "toggle");
        rf::console::print("World HUD control point Attack/Defend text is {}",
                           g_alpine_game_config.world_hud_cp_role_text ? "enabled" : "disabled");
    },
    "Toggle the Attack/Defend text over control point medallions in Revolt and Escalation",
    "cl_wh_cproletext",
};

ConsoleCommand2 worldhuddamagenumbers_cmd{
    "cl_wh_hitnumbers",
    []() {
        setting_console_set("world_hud_damage_numbers", "toggle");
        rf::console::print("World HUD damage indicator numbers are {}", g_alpine_game_config.world_hud_damage_numbers ? "enabled" : "disabled");
    },
    "Toggle whether to display numeric damage indicators when you hit players in multiplayer (if enabled by an Alpine Faction server)",
    "cl_wh_hitnumbers",
};

ConsoleCommand2 worldhudpayloadtethers_cmd{
    "cl_wh_tethers",
    []() {
        setting_console_set("world_hud_payload_tethers", "toggle");
        rf::console::print("World HUD Payload tethers are {}",
                           g_alpine_game_config.world_hud_payload_tethers ? "enabled" : "disabled");
    },
    "Toggle whether to draw Payload beams from the players pushing the cart",
    "cl_wh_tethers",
};

ConsoleCommand2 worldhudpayloadpushzone_cmd{
    "cl_wh_pushzone",
    []() {
        setting_console_set("world_hud_payload_push_zone", "toggle");
        rf::console::print("World HUD Payload push zone ring is {}",
                           g_alpine_game_config.world_hud_payload_push_zone ? "enabled" : "disabled");
    },
    "Toggle the ring on the ground around the Payload cart that shows where players push it",
    "cl_wh_pushzone",
};

ConsoleCommand2 worldhudpayloadcartstatus_cmd{
    "cl_wh_cartstatus",
    []() {
        setting_console_set("world_hud_payload_cart_status", "toggle");
        rf::console::print("World HUD Payload cart status text is {}",
                           g_alpine_game_config.world_hud_payload_cart_status ? "enabled" : "disabled");
    },
    "Toggle the Payload cart's status text over its medallion, such as its pushers or countdown",
    "cl_wh_cartstatus",
};

ConsoleCommand2 worldhudpayloadtrackpulse_cmd{
    "cl_wh_trackpulse",
    []() {
        setting_console_set("world_hud_payload_track_pulse", "toggle");
        rf::console::print("World HUD Payload track pulses are {}",
                           g_alpine_game_config.world_hud_payload_track_pulse ? "enabled" : "disabled");
    },
    "Toggle the glowing pulses that run along the Payload track from the cart to its end",
    "cl_wh_trackpulse",
};

ConsoleCommand2 worldhudroutearrows_cmd{
    "cl_wh_routearrows",
    []() {
        setting_console_set("world_hud_route_arrows", "toggle");
        rf::console::print("World HUD spawn route arrows are {}",
                           g_alpine_game_config.world_hud_route_arrows ? "enabled" : "disabled");
    },
    "Toggle the arrows laid from your spawn toward the objective in Payload, KOTH, DC, REV and ESC",
    "cl_wh_routearrows",
};

ConsoleCommand2 worldhudroutearrowtime_cmd{
    "cl_wh_routearrows_time",
    [](std::optional<float> value) {
        if (value) {
            setting_console_set("world_hud_route_arrow_time", std::to_string(*value));
        }
        rf::console::print("World HUD spawn route arrows stay {:.1f} s (default {:.1f})",
                           g_alpine_game_config.world_hud_route_arrow_time,
                           AlpineGameSettings::default_world_hud_route_arrow_time);
    },
    "Set how long each spawn route arrow stays before it is reeled in, in seconds",
    "cl_wh_routearrows_time [1.0-30.0]",
};

ConsoleCommand2 worldhudspectateplayerlabels_cmd{
    "spectate_playerlabels",
    []() {
        setting_console_set("world_hud_spectate_player_labels", "toggle");
        rf::console::print("World HUD spectate mode player labels are {}", g_alpine_game_config.world_hud_spectate_player_labels ? "enabled" : "disabled");
    },
    "Toggle whether to display player name labels in spectate mode",
    "spectate_playerlabels",
};

ConsoleCommand2 worldhuddemoplayerinfo_cmd{
    "spectate_playerinfo",
    []() {
        setting_console_set("world_hud_demo_player_info", "toggle");
        rf::console::print("Demo playback player healthbars are {}",
                           g_alpine_game_config.world_hud_demo_player_info ? "enabled" : "disabled");
    },
    "Toggle whether to display player health/armor bars during demo playback",
    "spectate_playerinfo",
};

ConsoleCommand2 worldhuddemospawns_cmd{
    "spectate_spawns",
    []() {
        setting_console_set("world_hud_demo_spawns", "toggle");
        rf::console::print("Demo playback respawn point indicators are {}",
                           g_alpine_game_config.world_hud_demo_spawns ? "enabled" : "disabled");
    },
    "Toggle whether world HUD indicators for multiplayer respawn points are drawn during demo playback",
    "spectate_spawns",
};

ConsoleCommand2 worldhudteamplayerlabels_cmd{
    "cl_wh_teamplayerlabels",
    []() {
        setting_console_set("world_hud_team_player_labels", "toggle");
        rf::console::print("World HUD team player labels are {}", g_alpine_game_config.world_hud_team_player_labels ? "enabled" : "disabled");
    },
    "Toggle whether to display player name labels for your teammates",
    "cl_wh_teamplayerlabels",
};

ConsoleCommand2 worldhudmpspawns_cmd{
    "dbg_wh_mpspawns",
    []() {
        draw_mp_spawn_world_hud = !draw_mp_spawn_world_hud;

        rf::console::print("World HUD multiplayer respawn points are {}", draw_mp_spawn_world_hud ? "enabled" : "disabled");

        if (draw_mp_spawn_world_hud && rf::is_multi && !rf::is_server) {
            rf::console::print("World HUD multiplayer respawn points will only be visible in single player or if you are the server host");
        }
    },
    "Toggle whether world HUD indicators for multiplayer respawn points are drawn",
    "dbg_wh_mpspawns",
};

ConsoleCommand2 set_cp_outline_height_cmd{
    "cl_outlineheightscale",
    [](std::optional<float> new_height) {
        if (new_height) {
            setting_console_set("control_point_outline_height_scale", std::to_string(new_height.value()));
        }
        rf::console::print("Control point outline height scale is {:.2f}.", g_alpine_game_config.control_point_outline_height_scale);
    },
    "Set control point outline height scale",
    "cl_outlineheightscale <scale>",
};

ConsoleCommand2 set_cp_outline_segments_cmd{
    "cl_outlinesegments",
    [](std::optional<int> new_segments) {
        if (new_segments) {
            setting_console_set("control_point_outline_segments", std::to_string(new_segments.value()));
        }
        rf::console::print("Control point outline ring segments is set to {}.", g_alpine_game_config.control_point_outline_segments);
    },
    "Set number of segments for control point outline rings",
    "cl_outlinesegments <segments>",
};

ConsoleCommand2 set_cp_column_segments_cmd{
    "cl_columnsegments",
    [](std::optional<int> new_segments) {
        if (new_segments) {
            setting_console_set("control_point_column_segments", std::to_string(new_segments.value()));
        }
        rf::console::print("Control point column ring segments is set to {}.", g_alpine_game_config.control_point_column_segments);
    },
    "Set number of segments for control point light columns",
    "cl_columnsegments <segments>",
};

ConsoleCommand2 set_cp_column_height_scale_cmd{
    "cl_columnheightscale",
    [](std::optional<float> new_height) {
        if (new_height) {
            setting_console_set("control_point_column_height_scale", std::to_string(new_height.value()));
        }
        rf::console::print("Control point light column height scale is {:.2f}.", g_alpine_game_config.control_point_column_height_scale);
    },
    "Set control point light column height scale",
    "cl_columnheightscale <scale>",
};

void hud_world_apply_patch()
{
    // register commands
    worldhudaltdmgindicators_cmd.register_cmd();
    worldhudctf_cmd.register_cmd();
    worldhudflagoverdraw_cmd.register_cmd();
    worldhudhilloverdraw_cmd.register_cmd();
    worldhudcpmedallions_cmd.register_cmd();
    worldhudcproletext_cmd.register_cmd();
    worldhuddamagenumbers_cmd.register_cmd();
    worldhudpayloadtethers_cmd.register_cmd();
    worldhudpayloadpushzone_cmd.register_cmd();
    worldhudpayloadcartstatus_cmd.register_cmd();
    worldhudpayloadtrackpulse_cmd.register_cmd();
    worldhudroutearrows_cmd.register_cmd();
    worldhudroutearrowtime_cmd.register_cmd();
    worldhudspectateplayerlabels_cmd.register_cmd();
    worldhuddemoplayerinfo_cmd.register_cmd();
    worldhuddemospawns_cmd.register_cmd();
    worldhudteamplayerlabels_cmd.register_cmd();
    worldhudmpspawns_cmd.register_cmd();
    set_cp_outline_height_cmd.register_cmd();
    set_cp_outline_segments_cmd.register_cmd();
    set_cp_column_segments_cmd.register_cmd();
    set_cp_column_height_scale_cmd.register_cmd();
}
