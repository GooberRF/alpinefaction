#pragma once

#include <windows.h>
#include <charconv>
#include <optional>
#include <string_view>
#include <system_error>

enum class EditorRendererKind
{
    d3d9,
    d3d11,
};

// The Alpine options in alpine_editor.ini, shown on the Alpine tab of the Preferences dialog unless noted.
struct EditorSettings
{
    // Takes effect when RED next starts
    EditorRendererKind renderer = EditorRendererKind::d3d11;
    bool texture_hover_outline = true;
    COLORREF texture_hover_outline_color = RGB(255, 220, 0);
    bool background_throttle = true;
    bool force_lod0 = true;
    bool placement_follows_tree = true;
    // Viewport navigation: 0 Classic (stock), otherwise Modern (modern_camera.h)
    int camera_scheme = 1;
    // Modern: mouse look and orbit, in degrees per pixel, from min_camera_look_sensitivity to
    // max_camera_look_sensitivity
    float camera_look_sensitivity = 0.15f;
    bool camera_invert_y = false;
    // The top bar Grid list: 0 Classic (stock's powers of two), otherwise Metric (grid_units.h)
    int grid_units = 0;
    // Classic: the 2D and 3D grid lines at the grid size rather than stock's; Metric always draws them so
    bool grid_at_grid_size = true;
    // Draw Brush stays on after a box is made, rather than going back to Select
    bool draw_brush_stays_active = false;
    // The top bar's Lighting, Save, Pack and Play as text buttons, as before its icons
    bool top_bar_text_buttons = false;
    // Level > Repair holes when building
    bool repair_build_holes = true;
    // Level > Rebuild with out-of-level areas
    bool rebuild_out_of_level = false;
    // The top bar Play button's mode, as its dropdown last picked: 0 Play level, 1 from camera, 2 Play in multi,
    // 3 from camera
    int play_button_mode = 2;

    // View menu, Direct3D 11 only
    bool preview_level_fog = false;
    // Stock RED draws them in every render mode
    bool show_invisible_faces = true;
    bool show_back_faces = false;
    bool fullbright_meshes = false;
    bool show_decals = true;
    bool animate_textures = true;
    // A display mode beside the stock ones (view_display_mode), which picking one of them clears
    bool show_wireframe = false;
    bool wireframe_overlay = false;

    // Remembered from the Texture Browser rather than set in Preferences
    int texture_browser_display_size = 1;
    // the restored window rect in screen coordinates, empty until the browser is first shown
    RECT texture_browser_rect{};
    bool texture_browser_maximized = false;

    // Remembered from the Sound Browser
    bool sound_browser_autoplay = false;
    bool sound_browser_loop = false;
    int sound_browser_volume = 80; // percent
};

extern EditorSettings g_editor_settings;

// The whole text as a number, nothing before or after it
template<typename T>
std::optional<T> parse_number(std::string_view text)
{
    T value{};
    const char* end = text.data() + text.size();
    const auto [ptr, ec] = std::from_chars(text.data(), end, value);
    if (ec != std::errc{} || ptr != end) {
        return std::nullopt;
    }
    return value;
}

constexpr float min_camera_look_sensitivity = 0.01f;
constexpr float max_camera_look_sensitivity = 1.0f;

// The renderer this session runs on: alpine_editor.ini's choice, overridden by -d3d11 or -d3d9. Read at Init, before
// the Preferences load.
EditorRendererKind editor_session_renderer();

// graphics.cpp
void editor_apply_force_lod0();

void ApplyEditorSettingsPatches();
