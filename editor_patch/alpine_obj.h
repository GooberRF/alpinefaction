#pragma once

#include <windows.h>
#include <commctrl.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <string>
#include <common/utils/string-utils.h>
#include "alpine_color_picker.h"
#include "vtypes.h"
#include "level.h"
#include "textures.h"
#include "graphics/editor_gr.h"

// Shared Alpine object infrastructure — hooks that dispatch to all Alpine object types.
// Type-specific logic lives in mesh.cpp / note.cpp / corona.cpp; this file wires them together.
void ApplyAlpineObjectPatches();

// Replacement dialogs for stock Select Objects / Hide Objects (Tools menu)
void alpine_select_objects(CDedLevel* level);
void alpine_hide_objects(CDedLevel* level);

// Singular display name for an object type, as the object lists show it.
const char* get_type_display_name(DedObjectType type);

// An Alpine object taken out of the level stays allocated here, since undo records may still point at
// it; stock undo cleanup frees it, or the next DeleteContents does.
void alpine_graveyard_add(DedObject* obj);
void alpine_graveyard_clear();

// Copy and paste of the selection, the user's clipboards kept; the copies become the selection. Returns the paste's
// create entry, which holds every copy, or null if none was pushed.
UndoEntry* alpine_duplicate_selection(CDedLevel* level);

inline void alpine_remove_from_groups(CDedLevel* level, DedObject* obj)
{
    auto& mg = level->moving_groups;
    for (int i = 0; i < mg.size; i++) {
        auto* group = mg[i];
        if (!group) continue;
        bool was_member = false;
        for (int j = group->objects.size - 1; j >= 0; j--) {
            if (group->objects[j] == obj) {
                group->objects.remove_at(j);
                was_member = true;
            }
        }
        // As stock FUN_0041c570 does: a stale entry would win the first-match uid lookup if the uid rejoins.
        // An emptied group is kept, since stock's group deletion can't be undone.
        if (was_member && group->keyframes) {
            auto& members = group->keyframes->members;
            for (int j = 0; j < members.size; j++) {
                if (members[j]->uid == obj->uid) {
                    editor_free(members[j]);
                    members.remove_at(j);
                    break;
                }
            }
        }
    }
}

// Takes `obj` out of its type list, every group and master_objects, into the graveyard.
template<typename T>
inline void alpine_detach_object(CDedLevel* level, std::vector<T*>& objects, T* obj)
{
    auto it = std::find(objects.begin(), objects.end(), obj);
    if (it != objects.end()) {
        objects.erase(it);
    }
    level->master_objects.remove_by_value(obj);
    alpine_graveyard_add(obj);
}

// ─── Shared selection helper ────────────────────────────────────────────────

inline bool is_object_selected(CDedLevel* level, DedObject* obj)
{
    auto& sel = level->selection;
    for (int i = 0; i < sel.size; i++) {
        if (sel.data_ptr[i] == obj) return true;
    }
    return false;
}

// ─── Shared Alpine object-type machinery (Tier 2) ───────────────────────────
// Keeps the stock UID generator ahead of a type's objects, which it cannot see.
template<typename T>
inline void alpine_ensure_uid(const std::vector<T*>& objects, int& uid)
{
    for (auto* obj : objects) {
        if (obj->uid >= uid) uid = obj->uid + 1;
    }
}

template<typename T>
inline Vector3 alpine_obj_pos(const T& obj)
{
    return obj.pos;
}

// Closest object whose position (pos_of, the placed position by default) projects within radius_sq of
// the click, in pixels.
template<typename T, typename PosFn = Vector3 (*)(const T&)>
inline T* alpine_click_pick_point(T* const* first, T* const* last, float click_x, float click_y,
                                  float radius_sq, PosFn pos_of = alpine_obj_pos<T>)
{
    float best_dist_sq = 1e30f;
    T* best = nullptr;

    for (; first != last; ++first) {
        T* obj = *first;
        if (obj->hidden_in_editor) continue;

        const Vector3 pos = pos_of(*obj);
        float center_pos[3] = {pos.x, pos.y, pos.z};
        float screen_cx = 0.0f, screen_cy = 0.0f;
        if (!project_to_screen_2d(center_pos, &screen_cx, &screen_cy))
            continue;

        float dx = screen_cx - click_x;
        float dy = screen_cy - click_y;
        float dist_sq = dx * dx + dy * dy;
        if (dist_sq <= radius_sq && dist_sq < best_dist_sq) {
            best_dist_sq = dist_sq;
            best = obj;
        }
    }

    return best;
}

template<typename T, typename PosFn = Vector3 (*)(const T&)>
inline T* alpine_click_pick_point(const std::vector<T*>& objects, float click_x, float click_y,
                                  float radius_sq, PosFn pos_of = alpine_obj_pos<T>)
{
    return alpine_click_pick_point(objects.data(), objects.data() + objects.size(), click_x, click_y, radius_sq,
                                   pos_of);
}

// Screen radius the point-picked Alpine object types share (20 px).
constexpr float alpine_click_pick_radius_sq = 400.0f;

// ─── Shared properties-dialog helpers (Tier 2) ──────────────────────────────
// The older types still carry their own copies; they migrate with the rest of Tier 2.

inline void alpine_dlg_set_float_field(HWND hdlg, int idc, float value)
{
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%.4g", value);
    SetDlgItemTextA(hdlg, idc, buf);
}

// The shortest of %.6g .. %.9g that reads back (strtof) as exactly `v`, so a field re-read on OK
// returns the bits it showed.
inline void alpine_format_float_exact(char (&buf)[32], float v)
{
    for (int digits = 6; digits <= 9; digits++) {
        std::snprintf(buf, sizeof(buf), "%.*g", digits, static_cast<double>(v));
        if (std::strtof(buf, nullptr) == v) return;
    }
}

inline void alpine_dlg_set_float_field_exact(HWND hdlg, int idc, float value)
{
    char buf[32];
    alpine_format_float_exact(buf, value);
    SetDlgItemTextA(hdlg, idc, buf);
}

// `shown` while the field still holds the text alpine_dlg_set_float_field_exact wrote for it, else what
// was typed.
inline float alpine_dlg_get_float_field_exact(HWND hdlg, int idc, float shown)
{
    char text[32] = {}, fmt[32];
    GetDlgItemTextA(hdlg, idc, text, sizeof(text));
    alpine_format_float_exact(fmt, shown);
    return std::strcmp(text, fmt) == 0 ? shown : std::strtof(text, nullptr);
}

// As above. Empty for text that is not a finite number and for a blank field, which leave the stored value as it is.
inline std::optional<float> alpine_dlg_get_finite_float_field(HWND hdlg, int idc, float shown)
{
    char text[32] = {};
    GetDlgItemTextA(hdlg, idc, text, sizeof(text));
    char* end = nullptr;
    std::strtof(text, &end);
    if (end == text) {
        return std::nullopt;
    }
    const float value = alpine_dlg_get_float_field_exact(hdlg, idc, shown);
    if (!std::isfinite(value)) {
        return std::nullopt;
    }
    return value;
}

inline float alpine_dlg_get_float_field(HWND hdlg, int idc)
{
    char buf[32] = {};
    GetDlgItemTextA(hdlg, idc, buf, sizeof(buf));
    return static_cast<float>(std::atof(buf));
}

// Empty for a blank field.
inline std::optional<float> alpine_dlg_get_optional_float_field(HWND hdlg, int idc)
{
    char buf[32] = {};
    GetDlgItemTextA(hdlg, idc, buf, sizeof(buf));
    if (trim(buf).empty()) {
        return std::nullopt;
    }
    return static_cast<float>(std::atof(buf));
}

// Text rather than GetDlgItemInt, so a half typed or empty field reads as 0 instead of leaving the
// caller to interpret a FALSE translated flag.
inline int alpine_dlg_get_int_field(HWND hdlg, int idc)
{
    char buf[32] = {};
    GetDlgItemTextA(hdlg, idc, buf, sizeof(buf));
    return std::atoi(buf);
}

// Combo boxes carry each item's value as its item data.
inline int alpine_dlg_combo_add(HWND hdlg, int idc, const char* label, LPARAM data)
{
    HWND combo = GetDlgItem(hdlg, idc);
    const auto item = static_cast<int>(SendMessageA(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label)));
    if (item >= 0) SendMessageA(combo, CB_SETITEMDATA, item, data);
    return item;
}

// The selected item's data, or `fallback` with nothing selected.
inline LRESULT alpine_dlg_combo_data(HWND hdlg, int idc, LRESULT fallback)
{
    HWND combo = GetDlgItem(hdlg, idc);
    if (!combo) return fallback;
    const LRESULT sel = SendMessageA(combo, CB_GETCURSEL, 0, 0);
    return sel == CB_ERR ? fallback : SendMessageA(combo, CB_GETITEMDATA, sel, 0);
}

// Selects the first item carrying `data`; false when none does.
inline bool alpine_dlg_combo_select(HWND hdlg, int idc, LPARAM data)
{
    HWND combo = GetDlgItem(hdlg, idc);
    const LRESULT n = combo ? SendMessageA(combo, CB_GETCOUNT, 0, 0) : 0;
    for (LRESULT i = 0; i < n; i++) {
        if (SendMessageA(combo, CB_GETITEMDATA, i, 0) == data) {
            SendMessageA(combo, CB_SETCURSEL, i, 0);
            return true;
        }
    }
    return false;
}

// Whether bm_load may be given `name`: for a name that isn't on disk or in a vpp it would manufacture (and
// permanently cache) a placeholder entry, as it would for every half-typed name.
inline bool alpine_dlg_bitmap_loadable(const char* name)
{
    if (!name || name[0] == '\0') return false;
    if (std::strlen(name) > rfl_name_max_len) return false;
    const char* ext = std::strrchr(name, '.');
    if (ext && std::strlen(ext) > rfl_ext_max_len) return false;
    // open (0x004CF9A0) locates the file without opening a stream, so no close belongs here:
    // close (0x004CFF60) would index the open file table at slot -1 (the constructor's value).
    rf::File file;
    return file.open(name);
}

// A -1 handle takes the same empty-preview path the stock panel uses when nothing is selected.
inline int alpine_dlg_resolve_bitmap(const char* name)
{
    return alpine_dlg_bitmap_loadable(name) ? bm_load(name, -1, 1) : -1;
}

// Mirrors CBitmapPreviewDialog::OnPaint (0x0044C1B0): the editor renderer draws into the control's
// own window, letterboxed so the texture keeps its aspect ratio.
inline void alpine_dlg_draw_bitmap_preview(HWND ctrl, const RECT& rc, int bm_handle)
{
    int w = std::min<int>(rc.right - rc.left, gr_get_max_width());
    int h = std::min<int>(rc.bottom - rc.top, gr_get_max_height());
    if (w <= 0 || h <= 0) return;

    gr_set_viewport_wnd(ctrl);

    if (bm_handle < 0) {
        gr_set_clip(0, 0, w, h);
        gr_clear();
        gr_flip();
        return;
    }

    for (int pass = 0; pass < 2; pass++) {
        gr_set_clip(0, 0, w, h);
        gr_clear();

        int src_w = 0, src_h = 0, num_pixels = 0, mip_levels = 0;
        bm_get_mipmap_info(bm_handle, &src_w, &src_h, &num_pixels, &mip_levels);
        if (src_w <= 0 || src_h <= 0) break;

        int dst_x = 0, dst_y = 0, dst_w = w, dst_h = h;
        if (src_h > src_w) {
            dst_w = static_cast<int>(std::lround(static_cast<float>(h) / src_h * src_w));
            dst_x = static_cast<int>(std::lround((w - dst_w) * 0.5f));
        }
        else if (src_w > src_h) {
            dst_h = static_cast<int>(std::lround(static_cast<float>(w) / src_w * src_h));
            dst_y = static_cast<int>(std::lround((h - dst_h) * 0.5f));
        }

        gr_bitmap_scaled(bm_handle, dst_x, dst_y, dst_w, dst_h, 0, 0, src_w, src_h,
                         0.0f, 0.0f, gr_bitmap_preview_mode);
    }

    gr_flip();
}

// The texture browser runs its own modal loop off the main frame, which would leave the dialog
// clickable; it is disabled so OK/Cancel can't run underneath. True when a bitmap was picked.
inline bool alpine_dlg_browse_bitmap(HWND hdlg, int field_idc, const char* folder, int current_handle)
{
    EnableWindow(hdlg, FALSE);
    const int picked = texture_browser_pick(folder, current_handle);
    EnableWindow(hdlg, TRUE);
    SetActiveWindow(hdlg);
    if (picked < 0) return false;
    const char* name = bm_get_filename(picked);
    SetDlgItemTextA(hdlg, field_idc, name ? name : "");
    return true;
}

// Bitmap shown in a preview control, tracked so an edit-box keystroke only touches the bitmap
// manager when the name actually changed.
struct AlpineBitmapPreview
{
    std::string name;
    int handle = -1;

    void update(HWND hdlg, int edit_idc, int preview_idc, bool force)
    {
        char buf[256] = {};
        GetDlgItemTextA(hdlg, edit_idc, buf, sizeof(buf));
        if (!force && name == buf) return;

        name = buf;
        handle = alpine_dlg_resolve_bitmap(buf);
        InvalidateRect(GetDlgItem(hdlg, preview_idc), nullptr, TRUE);
    }
};

// ─── Shared color controls ──────────────────────────────────────────────────
// The Level Properties sun color idiom: a swatch tinted to the current color, a "<r, g, b>" text
// field, and a button that opens the shared picker. One derivation, so every site behaves the same.

inline void alpine_dlg_set_color_controls(HWND hdlg, int swatch_idc, int value_idc, uint8_t r,
                                          uint8_t g, uint8_t b)
{
    // a null HWND would send InvalidateRect at every window on the desktop
    if (HWND swatch = GetDlgItem(hdlg, swatch_idc)) {
        SendMessageA(swatch, LVM_SETBKCOLOR, 0, static_cast<LPARAM>(RGB(r, g, b)));
        InvalidateRect(swatch, nullptr, TRUE);
    }
    char buf[32];
    std::snprintf(buf, sizeof(buf), "<%d, %d, %d>", r, g, b);
    SetDlgItemTextA(hdlg, value_idc, buf);
}

// Leaves r/g/b untouched unless all three components parse.
inline bool alpine_dlg_parse_color_text(HWND hdlg, int value_idc, uint8_t& r, uint8_t& g, uint8_t& b)
{
    char buf[64] = {};
    GetDlgItemTextA(hdlg, value_idc, buf, sizeof(buf));
    long values[3] = {};
    const char* p = buf;
    while (*p == ' ' || *p == '\t') ++p;
    if (*p == '<') ++p;
    for (int i = 0; i < 3; i++) {
        while (*p == ' ' || *p == '\t' || (i > 0 && *p == ',')) ++p;
        char* end = nullptr;
        long value = std::strtol(p, &end, 10);
        if (end == p || value < 0 || value > 255) return false;
        values[i] = value;
        p = end;
    }
    r = static_cast<uint8_t>(values[0]);
    g = static_cast<uint8_t>(values[1]);
    b = static_cast<uint8_t>(values[2]);
    return true;
}

inline bool alpine_dlg_pick_color(HWND hdlg, int swatch_idc, int value_idc, uint8_t& r, uint8_t& g,
                                  uint8_t& b)
{
    COLORREF color = RGB(r, g, b);
    if (!alpine_pick_color(hdlg, color, alpine_shared_custom_colors())) {
        return false;
    }
    r = GetRValue(color);
    g = GetGValue(color);
    b = GetBValue(color);
    alpine_dlg_set_color_controls(hdlg, swatch_idc, value_idc, r, g, b);
    return true;
}

// ─── Shared drawing helpers for Alpine object types ─────────────────────────

inline void draw_3d_line(float x1, float y1, float z1, float x2, float y2, float z2, int r, int g, int b)
{
    uint8_t screen1[48] = {};
    uint8_t screen2[48] = {};
    float p1[3] = {x1, y1, z1};
    float p2[3] = {x2, y2, z2};

    project_to_screen(screen1, p1);
    project_to_screen(screen2, p2);

    float sx1 = *reinterpret_cast<float*>(screen1);
    float sy1 = *reinterpret_cast<float*>(screen1 + 4);
    float sx2 = *reinterpret_cast<float*>(screen2);
    float sy2 = *reinterpret_cast<float*>(screen2 + 4);
    if (sx1 == sx2 && sy1 == sy2) return;

    set_draw_color(r, g, b, 0xff);
    draw_line_2d(screen1, screen2, *reinterpret_cast<uint32_t*>(0x0147d260));
}

inline void draw_wireframe_sphere(float cx, float cy, float cz, float radius, int r, int g, int b)
{
    constexpr int segments = 24;
    constexpr float pi2 = 6.2831853f;
    for (int i = 0; i < segments; i++) {
        float a0 = pi2 * i / segments;
        float a1 = pi2 * (i + 1) / segments;
        float c0 = std::cos(a0) * radius, s0 = std::sin(a0) * radius;
        float c1 = std::cos(a1) * radius, s1 = std::sin(a1) * radius;
        draw_3d_line(cx + c0, cy + s0, cz, cx + c1, cy + s1, cz, r, g, b);
        draw_3d_line(cx + c0, cy, cz + s0, cx + c1, cy, cz + s1, r, g, b);
        draw_3d_line(cx, cy + c0, cz + s0, cx, cy + c1, cz + s1, r, g, b);
    }
}

// Cylinder along orient.fvec, centred on center, its end circles in the rvec/uvec plane; drawn with
// the clipped line routine the stock shapes use, in the set_draw_color colour.
inline void draw_wireframe_cylinder_3d(const Vector3& center, const Matrix3& orient, float radius, float length,
                                       uint32_t mode)
{
    constexpr int segments = 24;
    constexpr float pi2 = 6.2831853f;
    const float h = length * 0.5f;
    const Vector3& a = orient.fvec;
    Vector3 prev_top, prev_bottom;
    for (int i = 0; i <= segments; i++) {
        const float ang = pi2 * static_cast<float>(i) / segments;
        const float c = std::cos(ang) * radius;
        const float s = std::sin(ang) * radius;
        const Vector3 off{orient.rvec.x * c + orient.uvec.x * s, orient.rvec.y * c + orient.uvec.y * s,
                          orient.rvec.z * c + orient.uvec.z * s};
        const Vector3 top{center.x + off.x + a.x * h, center.y + off.y + a.y * h, center.z + off.z + a.z * h};
        const Vector3 bottom{center.x + off.x - a.x * h, center.y + off.y - a.y * h, center.z + off.z - a.z * h};
        if (i > 0) {
            gr_line_3d(&prev_top, &top, mode);
            gr_line_3d(&prev_bottom, &bottom, mode);
        }
        if (i < segments && i % (segments / 4) == 0) {
            gr_line_3d(&bottom, &top, mode);
        }
        prev_top = top;
        prev_bottom = bottom;
    }
}

// ─── Additive blending helpers ──────────────────────────────────────────────

namespace d3d8 {
    constexpr unsigned int RS_ZWRITEENABLE = 14;
    constexpr unsigned int RS_CULLMODE = 22;
    constexpr unsigned int RS_ALPHABLENDENABLE = 27;
    constexpr unsigned int RS_SRCBLEND = 19;
    constexpr unsigned int RS_DESTBLEND = 20;
    constexpr unsigned int CULL_NONE = 1;
    constexpr unsigned int BLEND_ONE = 2;
    constexpr unsigned int BLEND_SRCALPHA = 5;
    constexpr unsigned int BLEND_INVSRCALPHA = 6;

    using SetRenderStateFn = long(__stdcall*)(void*, unsigned int, unsigned int);

    inline SetRenderStateFn get_set_render_state()
    {
        void* device = d3d_device_ptr;
        if (!device) return nullptr;
        auto** vtable = *reinterpret_cast<void***>(device);
        return reinterpret_cast<SetRenderStateFn>(vtable[50]); // IDirect3DDevice8::SetRenderState
    }
}

// Direct3D 9: flush the current batch with additive blend states, then restart with normal states. Direct3D 11 has no
// D3D8 device: the draw's own mode blends it (editor_gr_additive_mode).
inline void flush_additive()
{
    void* device = d3d_device_ptr;
    auto setRS = d3d8::get_set_render_state();
    if (!device || !setRS) return;

    setRS(device, d3d8::RS_ALPHABLENDENABLE, 1);
    setRS(device, d3d8::RS_SRCBLEND, d3d8::BLEND_SRCALPHA);
    setRS(device, d3d8::RS_DESTBLEND, d3d8::BLEND_ONE);
    setRS(device, d3d8::RS_ZWRITEENABLE, 0);

    gr_flush_batch();
    gr_begin_batch(4, 3);

    setRS(device, d3d8::RS_ALPHABLENDENABLE, 0);
    setRS(device, d3d8::RS_SRCBLEND, d3d8::BLEND_SRCALPHA);
    setRS(device, d3d8::RS_DESTBLEND, d3d8::BLEND_INVSRCALPHA);
    setRS(device, d3d8::RS_ZWRITEENABLE, 1);
}

// Render a billboard with additive blending
inline void render_additive_billboard(void* pos, float scale, rf::gr::Mode mode)
{
    gr_render_billboard(pos, 0, scale, editor_gr_additive_mode(mode));
    flush_additive();
}

// Transform a world-space point to view-space and fill a GrVertex
inline void world_to_view(GrVertex& v, const Vector3& w)
{
    float dx = w.x - ed_cam_pos[0];
    float dy = w.y - ed_cam_pos[1];
    float dz = w.z - ed_cam_pos[2];
    v.vx = ed_view_mat[0] * dx + ed_view_mat[1] * dy + ed_view_mat[2] * dz;
    v.vy = ed_view_mat[3] * dx + ed_view_mat[4] * dy + ed_view_mat[5] * dz;
    v.vz = ed_view_mat[6] * dx + ed_view_mat[7] * dy + ed_view_mat[8] * dz;
}

// Render a textured quad stretched between two 3D points (axial billboard).
// The quad is locked along the given forward axis and rotates around it to face the camera.
inline void render_additive_axial_quad(
    const Vector3& pos, const Matrix3& orient,
    float length, float height, rf::gr::Mode mode)
{
    Vector3 cam_pos = {ed_cam_pos[0], ed_cam_pos[1], ed_cam_pos[2]};

    const Vector3& fvec = orient.fvec;
    Vector3 end = {
        pos.x + fvec.x * length,
        pos.y + fvec.y * length,
        pos.z + fvec.z * length
    };

    Vector3 center = {
        (pos.x + end.x) * 0.5f,
        (pos.y + end.y) * 0.5f,
        (pos.z + end.z) * 0.5f
    };

    // Side vector = cross(fvec, to_camera), perpendicular facing camera
    Vector3 to_cam = {cam_pos.x - center.x, cam_pos.y - center.y, cam_pos.z - center.z};
    Vector3 side = {
        fvec.y * to_cam.z - fvec.z * to_cam.y,
        fvec.z * to_cam.x - fvec.x * to_cam.z,
        fvec.x * to_cam.y - fvec.y * to_cam.x
    };

    float side_len = std::sqrt(side.x * side.x + side.y * side.y + side.z * side.z);
    if (side_len < 0.0001f) return; // degenerate: looking straight along beam axis

    float half_h = (height * 0.5f) / side_len;
    side.x *= half_h;
    side.y *= half_h;
    side.z *= half_h;

    Vector3 corners[4] = {
        {pos.x - side.x, pos.y - side.y, pos.z - side.z},
        {end.x - side.x, end.y - side.y, end.z - side.z},
        {end.x + side.x, end.y + side.y, end.z + side.z},
        {pos.x + side.x, pos.y + side.y, pos.z + side.z},
    };

    static const float uvs[4][2] = {{0,1}, {0,0}, {1,0}, {1,1}};

    GrVertex verts[4] = {};
    uint8_t all_clip = 0xff;
    for (int i = 0; i < 4; i++) {
        world_to_view(verts[i], corners[i]);
        gr_compute_clip_flags(&verts[i]);
        all_clip &= verts[i].clip_flags;
        verts[i].proj_flags = 0;
        verts[i].u = uvs[i][0];
        verts[i].v = uvs[i][1];
        verts[i].r = 255; verts[i].g = 255; verts[i].b = 255; verts[i].a = 255;
    }

    if (all_clip != 0) return;

    GrVertex* ptrs[4] = {&verts[0], &verts[1], &verts[2], &verts[3]};

    gr_set_zbias(16);
    gr_poly_render(4, ptrs, 1, static_cast<uint32_t>(static_cast<int>(editor_gr_additive_mode(mode))), 0, 0.0f);
    flush_additive();
}
