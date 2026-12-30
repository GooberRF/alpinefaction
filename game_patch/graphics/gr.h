#pragma once

#include "../rf/bmpman.h"
#include "../rf/gr/gr.h"
#include "../rf/os/frametime.h"
#include "../rf/os/string.h"
#include <common/lighting/alpine_sun_state.h>
#include <optional>

struct DisplayInfo;

namespace rf::gr
{
    struct Light;
}

void gr_apply_patch();
// The display the game opens on; nullopt keeps stock placement on the primary display
const std::optional<DisplayInfo>& gr_get_display();
void evaluate_pow2tex(const rf::String& level_filename);
void evaluate_lightmaps_only();
int gr_font_get_default();
void gr_font_set_default(int font_id);
int ui_ttf_font(bool bold, int pixel_size);
bool ui_ttf_font_info(int font, bool& bold, int& pixel_size);
bool gr_set_render_target(int bm_handle);
void gr_invalidate_texture_cache();
int gr_render_target_generation();
bool gr_is_texture_format_supported(rf::bm::Format format);
void gr_bitmap_scaled_float(int bitmap_handle, float x, float y, float w, float h, float sx, float sy, float sw, float sh, bool flip_x, bool flip_y, rf::gr::Mode mode);
// Convex screen-space fan; sx/sy are clip-relative, u1/v1 used when bitmap_handle >= 0, colour from gr::set_color.
void gr_poly_2d(int bitmap_handle, int nv, const rf::gr::Vertex* vertices, rf::gr::Mode mode);
float gr_scale_fov_hor_plus(float horizontal_fov);
float gr_scale_world_fov(float horizontal_fov);
bool gr_3d_bitmap_oriented_wh(const rf::Vector3* pnt, const rf::Matrix3* M, float half_w, float half_h, rf::gr::Mode mode);
// A strip through `rows` points, row i spanning pos[i] - side[i] to pos[i] + side[i] in four columns: transparent edges
// around an opaque middle `band` of the half-width, at alpha[i]. It faces the eye where side = direction x (eye - pos).
// A zero `band` peaks along the line itself.
void gr_band_strip(int rows, const rf::Vector3* pos, const rf::Vector3* side, const float* alpha, float band,
                   const rf::gr::Color& color, rf::gr::Mode mode);
// gr_band_strip's sides, `half_width` long, for a strip along the polyline `pos` that faces the eye
void gr_camera_facing_sides(int rows, const rf::Vector3* pos, float half_width, rf::Vector3* out_side);
// Current view's screen position of a world point; false when behind the camera or not projected.
bool gr_project_world_to_screen(const rf::Vector3& world_pos, float& out_sx, float& out_sy);
// Screen pixels per metre across the view at `pos`, 0 when it does not project
float gr_pixels_per_meter(const rf::Vector3& pos);
// The larger of `min_half_width` and `min_half_px` pixels at gr_pixels_per_meter's `px_per_m`, or `min_half_width`
// where that is 0. The pixel floor is for 1080 lines and scales with the render height.
float gr_floored_half_width(float px_per_m, float min_half_width, float min_half_px);
// Rotates a world point into `v` with the colour's RGB; `alpha` (0-1) scales the colour's own alpha
void gr_set_colored_vertex(rf::gr::Vertex& v, const rf::Vector3& pos, const rf::Color& color, float alpha);
int gr_fit_string(std::string& text, int max_width, int font_id = -1, std::string_view suffix = "-");
void explosion_flash_light_create(
    const rf::Vector3& pos, float radius, float intensity, float r, float g, float b, int duration_ms, bool fade_only,
    bool fire = false, int owner_handle = -1);
void explosion_flash_lights_level_init();
void explosion_flash_lights_destroy_all();

// The object a light belongs to and does not cast a shadow of, -1 for none. Forgotten when the light is deleted and its
// handle given to a new one, of any type.
void gr_light_set_owner(int light_handle, int object_handle);
int gr_light_get_owner(const rf::gr::Light* light);
// A short-lived light of a shot, an explosion or a fire, with its owner as above. It casts shadows where the
// r_lightshadows level includes effects, whatever its shadow condition. Those of fires last and give way to the rest.
void gr_light_mark_effect(int light_handle, int object_handle, bool fire = false);
bool gr_light_is_effect(const rf::gr::Light* light);
bool gr_light_is_fire(const rf::gr::Light* light);
// A long-lived glow of a carrier, an objective or a rope, with its owner as above. It casts shadows where the
// r_lightshadows level includes glows, whatever its shadow condition, and gives way to all but fires and other glows.
void gr_light_mark_glow(int light_handle, int object_handle);
bool gr_light_is_glow(const rf::gr::Light* light);

SunLightState gr_get_sun_state();
float gr_sun_get_mesh_scale(const float* ambient);
// The D3D11 mesh ambient for a custom ambient (a lightmap colour 0..1): mostly the level ambient, tinted by it.
void gr_mesh_blend_ambient(const float (&lightmap)[3], float (&out)[3]);

// Fog near clip the Direct3D 11 fog starts at; levels below RFL 306 keep stock fog, which starts at the eye
float gr_fog_near_clip();
// The level's camera far clip, clamped on the legacy renderers; 0 when it sets none
float level_camera_far_clip();
// gr::default_wfar, unless the level sets a camera far clip
float level_default_far_clip();
// Far clip the engine culls at with a dry eye
float level_dry_far_clip();
// Far plane of the Direct3D 11 projection, where drawn geometry ends
float level_projection_far();
// Opacity of an outline or player label `distance` from the camera: full up to 3/4 of the way to the level's fog
// far clip, none at it, and always full without fog
float fog_far_clip_fade(float distance);
// Opacity of an unfogged effect `distance` from the eye: full up to the view's fog near clip, none past its fog far
// clip, and always full without fog
float gr_fog_fade(float distance);

bool gr_is_antialiasing_err();
bool gr_supports_sample_count(uint32_t sample_count);
void gr_flush_frame_buffers();

// Zeroes rf::frametime for an extra world render.
struct FrametimeGuard
{
    const float saved = rf::frametime;
    const float saved_withheld = withheld;
    // `paused`: the world stands still, so there is no time to withhold
    explicit FrametimeGuard(bool paused = false)
    {
        withheld = paused ? 0.0f : frame_time();
        rf::frametime = 0.0f;
    }
    ~FrametimeGuard()
    {
        rf::frametime = saved;
        withheld = saved_withheld;
    }
    FrametimeGuard(const FrametimeGuard&) = delete;
    FrametimeGuard& operator=(const FrametimeGuard&) = delete;

    // rf::frametime as it is without a guard, for what advances in the first world render of a frame, extra or not
    static float frame_time()
    {
        return rf::frametime + withheld;
    }

private:
    static inline float withheld = 0.0f;
};

inline constexpr rf::gr::Mode overdraw_colorized_3d_bitmap{
        rf::gr::TEXTURE_SOURCE_WRAP,
        rf::gr::COLOR_SOURCE_VERTEX_PLUS_TEXTURE,
        rf::gr::ALPHA_SOURCE_TEXTURE,
        rf::gr::ALPHA_BLEND_ALPHA,
        rf::gr::ZBUFFER_TYPE_NONE,
        rf::gr::FOG_NOT_ALLOWED
    };

inline constexpr rf::gr::Mode no_overdraw_2d_line{
        rf::gr::TEXTURE_SOURCE_NONE,
        rf::gr::COLOR_SOURCE_VERTEX,
        rf::gr::ALPHA_SOURCE_VERTEX,
        rf::gr::ALPHA_BLEND_ALPHA,
        rf::gr::ZBUFFER_TYPE_FULL,
        rf::gr::FOG_NOT_ALLOWED
    };

inline constexpr rf::gr::Mode no_overdraw_2d_text{
        rf::gr::TEXTURE_SOURCE_NONE,
        rf::gr::COLOR_SOURCE_VERTEX,
        rf::gr::ALPHA_SOURCE_VERTEX,
        rf::gr::ALPHA_BLEND_ALPHA,
        rf::gr::ZBUFFER_TYPE_READ,
        rf::gr::FOG_NOT_ALLOWED
    };

inline constexpr rf::gr::Mode additive_vertex_color_3d{
        rf::gr::TEXTURE_SOURCE_NONE,
        rf::gr::COLOR_SOURCE_VERTEX,
        rf::gr::ALPHA_SOURCE_VERTEX,
        rf::gr::ALPHA_BLEND_ALPHA_ADDITIVE,
        rf::gr::ZBUFFER_TYPE_READ,
        rf::gr::FOG_NOT_ALLOWED
    };

template<typename F>
void gr_font_run_with_default(int font_id, F fun)
{
    int old_font = gr_font_get_default();
    gr_font_set_default(font_id);
    fun();
    gr_font_set_default(old_font);
}
