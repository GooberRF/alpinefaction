#include <cstddef>
#include <cstring>
#include <functional>
#include <filesystem>
#include <string_view>
#include <windows.h>
#include <commdlg.h>
#include <shellapi.h>
#include <vector>
#include <memory>
#include <optional>
#include <iomanip>
#include <sstream>
#include <string>
#include <format>
#include <algorithm>
#include <set>
#include <unordered_map>
#include <unordered_set>
#include <cmath>
#include <utility>
#include <common/version/version.h>
#include <common/config/BuildConfig.h>
#include <common/utils/os-utils.h>
#include <common/scope_guard.h>
#include <common/bitmap/tga.h>
#include <xlog/xlog.h>
#include <xlog/ConsoleAppender.h>
#include <xlog/FileAppender.h>
#include <xlog/Win32Appender.h>
#include <patch_common/MemUtils.h>
#include <patch_common/CallHook.h>
#include <patch_common/FunHook.h>
#include <patch_common/AsmWriter.h>
#include <patch_common/CodeInjection.h>
#include <crash_handler_stub.h>
#include "alpine_color_picker.h"
#include "bindings.h"
#include "command_line.h"
#include "exports.h"
#include "editor_settings.h"
#include "graphics/editor_gr.h"
#include "file_dialogs.h"
#include "resources.h"
#include "mfc_types.h"
#include "vtypes.h"
#include "level.h"
#include "event.h"
#include "mesh.h"
#include "alpine_obj.h"
#include "geometry.h"
#include "draw_brush.h"
#include "gizmo.h"
#include "grid_units.h"
#include "textures.h"
#include "meshes.h"
#include "sounds.h"
#include "headless_bake.h"
#include "face_list_cache.h"
#include "memory_guard.h"
#include "bake_progress.h"
#include "build_repair.h"
#include "alpine_lightmaps.h"
#include "terrain_build.h"
#include "terrain_paint.h"
#include "terrain_preview.h"
#include "texture_lock.h"
#include "texture_mode.h"
#include "brush_preview.h"
#include "brush_primitives.h"
#include "mesh_browser.h"
#include "placement_panel.h"
#include "mover_path.h"
#include "modern_camera.h"
#include "liquid_emission.h"
#include "selection.h"
#include "viewport_input.h"

#define LAUNCHER_FILENAME "AlpineFactionLauncher.exe"
HMODULE g_module;
static std::string g_launcher_pathname;
static bool g_is_play_in_multi = false;
static std::string g_red_cmdline;

bool g_skip_wnd_set_text = false;

static bool g_is_saving_af_version = true;
static bool g_skip_legacy_level_warning = false;
static int g_current_level_version = -1;

static const auto g_editor_app = reinterpret_cast<std::byte*>(0x006F9DA0);

void *GetMainFrame()
{
    return struct_field_ref<void*>(g_editor_app, 0xC8);
}

void *GetLogDlg()
{
    return struct_field_ref<void*>(GetMainFrame(), 692);
}

HWND GetMainFrameHandle()
{
    auto* main_frame = struct_field_ref<CWnd*>(g_editor_app, 0xC8);
    return WndToHandle(main_frame);
}

bool get_is_saving_af_version()
{
    return g_is_saving_af_version;
}

int get_level_rfl_version()
{
    return g_current_level_version;
}

void set_initial_level_rfl_version()
{
    g_current_level_version = MAXIMUM_RFL_VERSION;
}

void OpenLevel(const char* level_path)
{
    void* doc_manager = *reinterpret_cast<void**>(g_editor_app + 0x80);
    void** doc_manager_vtbl = *reinterpret_cast<void***>(doc_manager);
    using CDocManager_OpenDocumentFile_Ptr = int(__thiscall*)(void* this_, LPCSTR path);
    auto DocManager_OpenDocumentFile = reinterpret_cast<CDocManager_OpenDocumentFile_Ptr>(doc_manager_vtbl[7]);
    DocManager_OpenDocumentFile(doc_manager, level_path);
}

CodeInjection CMainFrame_PreCreateWindow_injection{
    0x0044713C,
    [](auto& regs) {
        auto& cs = addr_as_ref<CREATESTRUCTA>(regs.eax);
        cs.style |= WS_MAXIMIZEBOX|WS_THICKFRAME;
        cs.dwExStyle |= WS_EX_ACCEPTFILES;
    },
};

CodeInjection CEditorApp_InitInstance_additional_file_paths_injection{
    0x0048290D,
    []() {
        meshes_init_paths();
        sounds_init_paths();
    },
};

CodeInjection CEditorApp_InitInstance_open_level_injection{
    0x00482BF1,
    []() {
        editor_gr_init_views();
        const std::optional<std::string> level_arg = editor_command_line_path(L"-level");
        const char* level_param = level_arg ? level_arg->c_str() : nullptr;
        if (!level_param && headless_bake_active()) {
            level_param = headless_bake_input_path();
        }
        if (level_param) {
            OpenLevel(level_param);
        }
    },
};

// The brush panel refreshes on every selection change, so its per-brush uid list lookups are hashed
static std::unordered_map<int32_t, size_t> first_index_by_uid(const std::vector<int32_t>& uids)
{
    std::unordered_map<int32_t, size_t> index;
    for (size_t i = 0; i < uids.size(); ++i) {
        index.emplace(uids[i], i);
    }
    return index;
}

// ===== Brush "Is Geoable" support =====

static int compute_geoable_state_from_selected()
{
    auto* level = CDedLevel::Get();
    if (!level) return BST_UNCHECKED;
    auto& props = level->GetAlpineLevelProperties();

    BrushNode* node = level->brush_list;
    if (!node) return BST_UNCHECKED;
    const std::unordered_set<int32_t> geoable(props.geoable_brush_uids.begin(), props.geoable_brush_uids.end());
    int num_selected = 0;
    int num_geoable = 0;
    do {
        if (node->state == BRUSH_STATE_SELECTED) {
            num_selected++;
            if (geoable.count(node->uid) != 0) {
                num_geoable++;
            }
        }
        node = node->next;
    } while (node != level->brush_list);

    if (num_selected == 0 || num_geoable == 0) return BST_UNCHECKED;
    if (num_geoable == num_selected) return BST_CHECKED;
    return BST_INDETERMINATE;
}

static void apply_geoable_to_selected_brushes(int new_state)
{
    if (new_state == BST_INDETERMINATE) return;

    auto* level = CDedLevel::Get();
    if (!level) return;
    auto& props = level->GetAlpineLevelProperties();

    BrushNode* node = level->brush_list;
    if (!node) return;
    do {
        if (node->state == BRUSH_STATE_SELECTED) {
            auto it = std::find(props.geoable_brush_uids.begin(),
                                props.geoable_brush_uids.end(), node->uid);
            if (new_state == BST_CHECKED) {
                if (it == props.geoable_brush_uids.end()) {
                    props.geoable_brush_uids.push_back(node->uid);
                }
            } else {
                if (it != props.geoable_brush_uids.end()) {
                    props.geoable_brush_uids.erase(it);
                }
            }
        }
        node = node->next;
    } while (node != level->brush_list);
}

// "No shadow cast"

// Structural brushes lose their identity to CSG, so the flag is offered only for the brushes
// no_shadow_cast_eligible() accepts and never written for any other selected brush.
static bool selection_has_no_shadow_cast_eligible()
{
    auto* level = CDedLevel::Get();
    if (!level) return false;
    BrushNode* node = level->brush_list;
    if (!node) return false;
    const std::unordered_set<int32_t> mover_brush_uids = collect_moving_group_brush_uids();
    do {
        if (node->state == BRUSH_STATE_SELECTED && no_shadow_cast_eligible(*node, mover_brush_uids))
            return true;
        node = node->next;
    } while (node && node != level->brush_list);
    return false;
}

static int compute_no_shadow_cast_state_from_selected()
{
    auto* level = CDedLevel::Get();
    if (!level) return BST_UNCHECKED;
    auto& props = level->GetAlpineLevelProperties();

    BrushNode* node = level->brush_list;
    if (!node) return BST_UNCHECKED;
    int num_eligible = 0;
    int num_flagged = 0;
    const std::unordered_set<int32_t> mover_brush_uids = collect_moving_group_brush_uids();
    const std::unordered_set<int32_t> flagged(props.no_shadow_cast_brush_uids.begin(),
                                              props.no_shadow_cast_brush_uids.end());
    do {
        if (node->state == BRUSH_STATE_SELECTED && no_shadow_cast_eligible(*node, mover_brush_uids)) {
            num_eligible++;
            if (flagged.count(node->uid) != 0) {
                num_flagged++;
            }
        }
        node = node->next;
    } while (node && node != level->brush_list);

    if (num_eligible == 0 || num_flagged == 0) return BST_UNCHECKED;
    if (num_flagged == num_eligible) return BST_CHECKED;
    return BST_INDETERMINATE;
}

static void apply_no_shadow_cast_to_selected_brushes(int new_state)
{
    if (new_state == BST_INDETERMINATE) return;

    auto* level = CDedLevel::Get();
    if (!level) return;
    auto& props = level->GetAlpineLevelProperties();

    BrushNode* node = level->brush_list;
    if (!node) return;
    const std::unordered_set<int32_t> mover_brush_uids = collect_moving_group_brush_uids();
    do {
        if (node->state == BRUSH_STATE_SELECTED && no_shadow_cast_eligible(*node, mover_brush_uids)) {
            auto it = std::find(props.no_shadow_cast_brush_uids.begin(),
                                props.no_shadow_cast_brush_uids.end(), node->uid);
            if (new_state == BST_CHECKED) {
                if (it == props.no_shadow_cast_brush_uids.end()) {
                    props.no_shadow_cast_brush_uids.push_back(node->uid);
                }
            } else {
                if (it != props.no_shadow_cast_brush_uids.end()) {
                    props.no_shadow_cast_brush_uids.erase(it);
                }
            }
        }
        node = node->next;
    } while (node && node != level->brush_list);
}

static void init_no_shadow_cast_checkbox(HWND hdlg)
{
    HWND ctrl = GetDlgItem(hdlg, IDC_NO_SHADOW_CAST);
    if (!ctrl) return;

    bool enabled = selection_has_no_shadow_cast_eligible();
    EnableWindow(ctrl, enabled ? TRUE : FALSE);
    CheckDlgButton(hdlg, IDC_NO_SHADOW_CAST,
                   enabled ? compute_no_shadow_cast_state_from_selected() : BST_UNCHECKED);
}

// Returns true if at least one selected brush is a breakable detail brush (is_detail && life != -1)
static bool selection_has_breakable_detail()
{
    auto* level = CDedLevel::Get();
    if (!level) return false;
    BrushNode* node = level->brush_list;
    if (!node) return false;
    do {
        if (node->state == BRUSH_STATE_SELECTED && node->is_detail && node->life != -1)
            return true;
        node = node->next;
    } while (node != level->brush_list);
    return false;
}

// Returns material index for selected breakable brushes, or -1 if mixed
static int compute_material_from_selected()
{
    auto* level = CDedLevel::Get();
    if (!level) return 0;
    auto& props = level->GetAlpineLevelProperties();

    BrushNode* node = level->brush_list;
    if (!node) return 0;
    const auto breakable_index = first_index_by_uid(props.breakable_brush_uids);
    int result = -2; // not set yet
    do {
        if (node->state == BRUSH_STATE_SELECTED && node->is_detail && node->life != -1) {
            uint8_t mat = 0; // default = Glass
            auto it = breakable_index.find(node->uid);
            if (it != breakable_index.end()) {
                mat = props.breakable_materials[it->second] & 0x7F; // mask out flags (bit 7 = no_debris)
            }
            if (result == -2) {
                result = mat;
            } else if (result != mat) {
                return -1; // mixed
            }
        }
        node = node->next;
    } while (node != level->brush_list);
    return (result == -2) ? 0 : result;
}

static void apply_material_to_selected_brushes(uint8_t mat)
{
    auto* level = CDedLevel::Get();
    if (!level) return;
    auto& props = level->GetAlpineLevelProperties();

    BrushNode* node = level->brush_list;
    if (!node) return;
    do {
        if (node->state == BRUSH_STATE_SELECTED && node->is_detail && node->life != -1) {
            auto it = std::find(props.breakable_brush_uids.begin(),
                                props.breakable_brush_uids.end(), node->uid);
            if (mat == 0) {
                // Glass = default, remove from list (also clears no_debris flag)
                if (it != props.breakable_brush_uids.end()) {
                    auto idx = std::distance(props.breakable_brush_uids.begin(), it);
                    props.breakable_brush_uids.erase(it);
                    props.breakable_room_uids.erase(props.breakable_room_uids.begin() + idx);
                    props.breakable_materials.erase(props.breakable_materials.begin() + idx);
                    xlog::info("[Material] brush uid={} set to Glass (removed from list)", node->uid);
                }
            } else {
                // Non-glass: add or update (preserve flags in high bit)
                if (it != props.breakable_brush_uids.end()) {
                    auto idx = std::distance(props.breakable_brush_uids.begin(), it);
                    uint8_t flags = props.breakable_materials[idx] & 0x80;
                    props.breakable_materials[idx] = mat | flags;
                    xlog::info("[Material] brush uid={} updated material to {}", node->uid, mat);
                } else {
                    props.breakable_brush_uids.push_back(node->uid);
                    props.breakable_room_uids.push_back(0); // filled at save time
                    props.breakable_materials.push_back(mat);
                    xlog::info("[Material] brush uid={} added with material {} (total breakable={})",
                        node->uid, mat, props.breakable_brush_uids.size());
                }
            }
        }
        node = node->next;
    } while (node != level->brush_list);
}

static void init_material_combo(HWND hdlg)
{
    HWND combo = GetDlgItem(hdlg, IDC_MATERIAL_COMBO);
    HWND label = GetDlgItem(hdlg, IDC_MATERIAL_LABEL);
    if (!combo) return;

    // Reset content
    SendMessageA(combo, CB_RESETCONTENT, 0, 0);
    SendMessageA(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>("Glass"));
    SendMessageA(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>("Rock"));
    SendMessageA(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>("Wood"));
    SendMessageA(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>("Metal"));
    SendMessageA(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>("Cement"));
    SendMessageA(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>("Ice"));

    bool has_breakable = selection_has_breakable_detail();
    EnableWindow(combo, has_breakable ? TRUE : FALSE);
    if (label) EnableWindow(label, has_breakable ? TRUE : FALSE);

    if (has_breakable) {
        int mat = compute_material_from_selected();
        if (mat >= 0) {
            SendMessageA(combo, CB_SETCURSEL, mat, 0);
        } else {
            // Mixed — don't select anything
            SendMessageA(combo, CB_SETCURSEL, static_cast<WPARAM>(-1), 0);
        }
    } else {
        SendMessageA(combo, CB_SETCURSEL, 0, 0); // show Glass as default
    }
}

// ===== Brush "No Debris" support =====

// Returns BST_CHECKED/UNCHECKED/INDETERMINATE for the no_debris flag on selected breakable brushes
static int compute_no_debris_state_from_selected()
{
    auto* level = CDedLevel::Get();
    if (!level) return BST_UNCHECKED;
    auto& props = level->GetAlpineLevelProperties();

    BrushNode* node = level->brush_list;
    if (!node) return BST_UNCHECKED;
    const auto breakable_index = first_index_by_uid(props.breakable_brush_uids);
    int num_checked = 0;
    int num_applicable = 0;
    do {
        if (node->state == BRUSH_STATE_SELECTED && node->is_detail && node->life != -1) {
            auto it = breakable_index.find(node->uid);
            if (it != breakable_index.end()) {
                const size_t idx = it->second;
                uint8_t mat = props.breakable_materials[idx] & 0x7F;
                if (mat > 0) { // non-glass only
                    num_applicable++;
                    if (props.breakable_materials[idx] & 0x80)
                        num_checked++;
                }
            }
        }
        node = node->next;
    } while (node != level->brush_list);

    if (num_applicable == 0) return BST_UNCHECKED;
    if (num_checked == num_applicable) return BST_CHECKED;
    if (num_checked == 0) return BST_UNCHECKED;
    return BST_INDETERMINATE;
}

static void apply_no_debris_to_selected_brushes(int new_state)
{
    if (new_state == BST_INDETERMINATE) return;

    auto* level = CDedLevel::Get();
    if (!level) return;
    auto& props = level->GetAlpineLevelProperties();

    BrushNode* node = level->brush_list;
    if (!node) return;
    do {
        if (node->state == BRUSH_STATE_SELECTED && node->is_detail && node->life != -1) {
            auto it = std::find(props.breakable_brush_uids.begin(),
                                props.breakable_brush_uids.end(), node->uid);
            if (it != props.breakable_brush_uids.end()) {
                auto idx = std::distance(props.breakable_brush_uids.begin(), it);
                // Glass rows exist only to carry the brush UID -> room UID mapping, and the
                // checkbox is disabled for Glass anyway; matching the mat > 0 rule the checkbox
                // state is computed from keeps a mixed selection from flagging one.
                if ((props.breakable_materials[idx] & 0x7F) != 0) {
                    if (new_state == BST_CHECKED) {
                        props.breakable_materials[idx] |= 0x80;
                    } else {
                        props.breakable_materials[idx] &= 0x7F;
                    }
                }
            }
        }
        node = node->next;
    } while (node != level->brush_list);
}

static void init_no_debris_checkbox(HWND hdlg)
{
    HWND ctrl = GetDlgItem(hdlg, IDC_NO_DEBRIS);
    if (!ctrl) return;

    bool has_breakable = selection_has_breakable_detail();
    int mat = has_breakable ? compute_material_from_selected() : 0;
    bool enabled = has_breakable && mat > 0; // non-glass breakable only

    EnableWindow(ctrl, enabled ? TRUE : FALSE);
    if (enabled) {
        CheckDlgButton(hdlg, IDC_NO_DEBRIS, compute_no_debris_state_from_selected());
    } else {
        CheckDlgButton(hdlg, IDC_NO_DEBRIS, BST_UNCHECKED);
    }
}

// Dialog 205 (brush panel) subclass for Is Geoable click handling
static WNDPROC g_brush_panel_orig_wndproc = nullptr;
static HWND g_brush_panel_hwnd = nullptr;

static LRESULT CALLBACK BrushPanelSubclassProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    if (msg == WM_COMMAND && LOWORD(wParam) == IDC_BRUSH_MIRROR) {
        handle_brush_mirror();
        return 0;
    }
    if (msg == WM_COMMAND && LOWORD(wParam) == IDC_BRUSH_CONVERT) {
        handle_brush_convert();
        return 0;
    }
    if (msg == WM_COMMAND && LOWORD(wParam) == IDC_IS_GEOABLE) {
        int state = IsDlgButtonChecked(hwnd, IDC_IS_GEOABLE);
        // Normalize: skip indeterminate state, treat as unchecked
        if (state == BST_INDETERMINATE) {
            state = BST_UNCHECKED;
            CheckDlgButton(hwnd, IDC_IS_GEOABLE, BST_UNCHECKED);
        }
        apply_geoable_to_selected_brushes(state);
        // Auto-check Is Detail when Is Geoable is checked
        if (state == BST_CHECKED && IsDlgButtonChecked(hwnd, 1215) != BST_CHECKED) {
            CheckDlgButton(hwnd, 1215, BST_CHECKED);
            // Trigger stock handler to apply detail flag to selected brushes
            CallWindowProcA(g_brush_panel_orig_wndproc, hwnd, WM_COMMAND,
                           MAKEWPARAM(1215, BN_CLICKED),
                           reinterpret_cast<LPARAM>(GetDlgItem(hwnd, 1215)));
        }
    }
    if (msg == WM_COMMAND && LOWORD(wParam) == IDC_MATERIAL_COMBO && HIWORD(wParam) == CBN_SELCHANGE) {
        int sel = static_cast<int>(SendDlgItemMessageA(hwnd, IDC_MATERIAL_COMBO, CB_GETCURSEL, 0, 0));
        if (sel >= 0) {
            apply_material_to_selected_brushes(static_cast<uint8_t>(sel));
        }
        // Refresh no_debris checkbox enable state when material changes
        init_no_debris_checkbox(hwnd);
    }
    if (msg == WM_COMMAND && LOWORD(wParam) == IDC_NO_DEBRIS) {
        int state = IsDlgButtonChecked(hwnd, IDC_NO_DEBRIS);
        apply_no_debris_to_selected_brushes(state);
    }
    if (msg == WM_COMMAND && LOWORD(wParam) == IDC_NO_SHADOW_CAST) {
        int state = IsDlgButtonChecked(hwnd, IDC_NO_SHADOW_CAST);
        if (state == BST_INDETERMINATE) {
            state = BST_UNCHECKED;
            CheckDlgButton(hwnd, IDC_NO_SHADOW_CAST, BST_UNCHECKED);
        }
        apply_no_shadow_cast_to_selected_brushes(state);
    }
    if (msg == WM_COMMAND && LOWORD(wParam) == 1215) {
        // Auto-uncheck Is Geoable when Is Detail is no longer checked
        if (IsDlgButtonChecked(hwnd, 1215) != BST_CHECKED) {
            CheckDlgButton(hwnd, IDC_IS_GEOABLE, BST_UNCHECKED);
            apply_geoable_to_selected_brushes(BST_UNCHECKED);
        }
        // Refresh material combo and no_debris enable state when detail flag changes
        init_material_combo(hwnd);
        init_no_debris_checkbox(hwnd);
        init_no_shadow_cast_checkbox(hwnd);
    }
    return CallWindowProcA(g_brush_panel_orig_wndproc, hwnd, msg, wParam, lParam);
}

// Dialog 270 (brush properties popup) hook and subclass
static HHOOK g_brush_props_msg_hook = nullptr;
static WNDPROC g_brush_props_orig_wndproc = nullptr;

static LRESULT CALLBACK BrushPropsSubclassProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    if (msg == WM_COMMAND && LOWORD(wParam) == IDOK) {
        int state = IsDlgButtonChecked(hwnd, IDC_IS_GEOABLE);
        apply_geoable_to_selected_brushes(state);
        // Apply material from combo
        int sel = static_cast<int>(SendDlgItemMessageA(hwnd, IDC_MATERIAL_COMBO, CB_GETCURSEL, 0, 0));
        if (sel >= 0) {
            apply_material_to_selected_brushes(static_cast<uint8_t>(sel));
        }
        // Apply no_debris checkbox
        int nd_state = IsDlgButtonChecked(hwnd, IDC_NO_DEBRIS);
        apply_no_debris_to_selected_brushes(nd_state);
        // Apply no shadow cast checkbox
        int nsc_state = IsDlgButtonChecked(hwnd, IDC_NO_SHADOW_CAST);
        apply_no_shadow_cast_to_selected_brushes(nsc_state);
    }
    if (msg == WM_COMMAND && LOWORD(wParam) == IDC_IS_GEOABLE) {
        int state = IsDlgButtonChecked(hwnd, IDC_IS_GEOABLE);
        // Normalize: skip indeterminate state, treat as unchecked
        if (state == BST_INDETERMINATE) {
            state = BST_UNCHECKED;
            CheckDlgButton(hwnd, IDC_IS_GEOABLE, BST_UNCHECKED);
        }
        // Auto-check Is Detail when Is Geoable is checked
        if (state == BST_CHECKED && IsDlgButtonChecked(hwnd, 1215) != BST_CHECKED) {
            CheckDlgButton(hwnd, 1215, BST_CHECKED);
        }
    }
    if (msg == WM_COMMAND && LOWORD(wParam) == IDC_MATERIAL_COMBO && HIWORD(wParam) == CBN_SELCHANGE) {
        // Refresh no_debris checkbox when material changes
        init_no_debris_checkbox(hwnd);
    }
    if (msg == WM_COMMAND && LOWORD(wParam) == 1215) {
        // Auto-uncheck Is Geoable when Is Detail is no longer checked
        if (IsDlgButtonChecked(hwnd, 1215) != BST_CHECKED) {
            CheckDlgButton(hwnd, IDC_IS_GEOABLE, BST_UNCHECKED);
        }
        // Refresh material combo and no_debris enable state when detail flag changes
        init_material_combo(hwnd);
        init_no_debris_checkbox(hwnd);
        init_no_shadow_cast_checkbox(hwnd);
    }
    if (msg == WM_NCDESTROY) {
        SetWindowLongPtrA(hwnd, GWLP_WNDPROC,
                          reinterpret_cast<LONG_PTR>(g_brush_props_orig_wndproc));
        auto result = CallWindowProcA(g_brush_props_orig_wndproc, hwnd, msg, wParam, lParam);
        g_brush_props_orig_wndproc = nullptr;
        return result;
    }
    return CallWindowProcA(g_brush_props_orig_wndproc, hwnd, msg, wParam, lParam);
}

static LRESULT CALLBACK BrushPropsMsgHookProc(int nCode, WPARAM wParam, LPARAM lParam)
{
    if (nCode == HC_ACTION) {
        auto* msg = reinterpret_cast<CWPRETSTRUCT*>(lParam);
        if (msg->message == WM_INITDIALOG && GetDlgItem(msg->hwnd, IDC_IS_GEOABLE)) {
            int state = compute_geoable_state_from_selected();
            CheckDlgButton(msg->hwnd, IDC_IS_GEOABLE, state);
            init_no_shadow_cast_checkbox(msg->hwnd);
            init_material_combo(msg->hwnd);
            init_no_debris_checkbox(msg->hwnd);
            g_brush_props_orig_wndproc = reinterpret_cast<WNDPROC>(
                SetWindowLongPtrA(msg->hwnd, GWLP_WNDPROC,
                                  reinterpret_cast<LONG_PTR>(BrushPropsSubclassProc)));
            UnhookWindowsHookEx(g_brush_props_msg_hook);
            g_brush_props_msg_hook = nullptr;
        }
    }
    return CallNextHookEx(g_brush_props_msg_hook, nCode, wParam, lParam);
}

// CWnd::CreateDlg path — used by CDialogBar::Create for toolbar-style dialog bars
CodeInjection CWnd_CreateDlg_injection{
    0x0052F112,
    [](auto& regs) {
        auto& hCurrentResourceHandle = regs.esi;
        auto lpszTemplateName = addr_as_ref<LPCSTR>(regs.esp);
        // - 136: main window top bar (added tool buttons)
        if (lpszTemplateName == MAKEINTRESOURCE(IDD_MAIN_FRAME_TOP_BAR)) {
            hCurrentResourceHandle = reinterpret_cast<int>(g_module);
        }
    },
};

// CFormView::Create path — used for form view panels like the brush mode side panel
// At 0x0052F08D: ESI = hModule, EBX = lpszTemplateName (MAKEINTRESOURCE)
CodeInjection CFormView_Create_injection{
    0x0052F08D,
    [](auto& regs) {
        auto& hCurrentResourceHandle = regs.esi;
        auto lpszTemplateName = static_cast<LPCSTR>(reinterpret_cast<void*>(static_cast<uintptr_t>(regs.ebx)));
        if (lpszTemplateName == MAKEINTRESOURCE(IDD_BRUSH_MODE_PANEL)
            || lpszTemplateName == MAKEINTRESOURCE(IDD_FACE_MODE_PANEL)
            || lpszTemplateName == MAKEINTRESOURCE(IDD_VERTEX_MODE_PANEL)
            || lpszTemplateName == MAKEINTRESOURCE(IDD_TEXTURE_MODE_PANEL)
            || lpszTemplateName == MAKEINTRESOURCE(IDD_GROUP_MODE_PANEL)) {
            hCurrentResourceHandle = reinterpret_cast<int>(g_module);
        }
    },
};

// Post-creation hook for CFormView panels. At 0x0052F0A9 (after CreateDlgIndirect),
// EDI = CWnd*, EBX = template name. CWnd::m_hWnd is at CWnd+0x1C.
// Subclasses the face, vertex, group and texture panels immediately after creation, and builds the placement panel
// into the object panel. Every edit mode switch creates its panel anew, whether from the mode combo or a key.
static LRESULT CALLBACK GroupPanelSubclassProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
static void subclass_group_panel_post_create(HWND hwnd);
static void subclass_face_panel(HWND hdlg);
static void subclass_vertex_panel(HWND hdlg);

CodeInjection CFormView_PostCreate_injection{
    0x0052F0A9,
    [](auto& regs) {
        auto lpszTemplateName = static_cast<LPCSTR>(reinterpret_cast<void*>(static_cast<uintptr_t>(regs.ebx)));
        if (lpszTemplateName == MAKEINTRESOURCE(IDD_GROUP_MODE_PANEL)) {
            HWND hwnd = *reinterpret_cast<HWND*>(
                reinterpret_cast<uint8_t*>(static_cast<uintptr_t>(regs.edi)) + 0x1C);
            if (hwnd) {
                subclass_group_panel_post_create(hwnd);
            }
        }
        else if (lpszTemplateName == MAKEINTRESOURCE(IDD_FACE_MODE_PANEL)) {
            if (HWND hwnd = WndToHandle(reinterpret_cast<CWnd*>(static_cast<uintptr_t>(regs.edi)))) {
                subclass_face_panel(hwnd);
            }
        }
        else if (lpszTemplateName == MAKEINTRESOURCE(IDD_VERTEX_MODE_PANEL)) {
            if (HWND hwnd = WndToHandle(reinterpret_cast<CWnd*>(static_cast<uintptr_t>(regs.edi)))) {
                subclass_vertex_panel(hwnd);
            }
        }
        else if (lpszTemplateName == MAKEINTRESOURCE(editor_object_panel_template)) {
            auto* panel = reinterpret_cast<EditorObjectPanel*>(static_cast<uintptr_t>(regs.edi));
            placement_panel_create(panel, WndToHandle(reinterpret_cast<CWnd*>(panel)));
        }
        else if (lpszTemplateName == MAKEINTRESOURCE(IDD_TEXTURE_MODE_PANEL)) {
            auto* panel = reinterpret_cast<TextureModePanel*>(static_cast<uintptr_t>(regs.edi));
            if (HWND hwnd = WndToHandle(reinterpret_cast<CWnd*>(panel))) {
                texture_mode_panel_created(hwnd, panel->map_type);
            }
        }
        else if (lpszTemplateName == MAKEINTRESOURCE(IDD_BRUSH_MODE_PANEL)) {
            if (HWND hwnd = WndToHandle(reinterpret_cast<CWnd*>(static_cast<uintptr_t>(regs.edi)))) {
                draw_brush_panel_created(hwnd);
            }
        }
    },
};

// Forward declarations for Keyframe Properties dialog hook (defined after group panel code)
static HHOOK g_kf_props_msg_hook = nullptr;
static LRESULT CALLBACK KfPropsMsgHookProc(int nCode, WPARAM wParam, LPARAM lParam);

CodeInjection CDialog_DoModal_injection{
    0x0052F461,
    [](auto& regs) {
        auto& hCurrentResourceHandle = regs.ebx;
        auto lpszTemplateName = addr_as_ref<LPCSTR>(regs.esp);
        if (lpszTemplateName == MAKEINTRESOURCE(IDD_TRIGGER_PROPERTIES) ||
            lpszTemplateName == MAKEINTRESOURCE(IDD_ROOM_EFFECT_PROPERTIES) ||
            lpszTemplateName == MAKEINTRESOURCE(IDD_LEVEL_PROPERTIES) ||
            lpszTemplateName == MAKEINTRESOURCE(IDD_LIGHT_PROPERTIES) ||
            lpszTemplateName == MAKEINTRESOURCE(IDD_UV_UNWRAP) ||
            lpszTemplateName == MAKEINTRESOURCE(IDD_BRUSH_PROPERTIES) ||
            lpszTemplateName == MAKEINTRESOURCE(IDD_FACE_SPLIT) ||
            lpszTemplateName == MAKEINTRESOURCE(IDD_BRUSH_MIRROR) ||
            lpszTemplateName == MAKEINTRESOURCE(IDD_TEXTURE_BROWSER) ||
            lpszTemplateName == MAKEINTRESOURCE(IDD_KEYFRAME_PROPERTIES)
        ) {
            hCurrentResourceHandle = reinterpret_cast<int>(g_module);
        }
        if (lpszTemplateName == MAKEINTRESOURCE(IDD_BRUSH_PROPERTIES)) {
            g_brush_props_msg_hook = SetWindowsHookExA(
                WH_CALLWNDPROCRET, BrushPropsMsgHookProc, nullptr, GetCurrentThreadId());
        }
        if (lpszTemplateName == MAKEINTRESOURCE(IDD_UV_UNWRAP)) {
            uv_unwrap_dialog_opening();
        }
        if (lpszTemplateName == MAKEINTRESOURCE(IDD_KEYFRAME_PROPERTIES)) {
            g_kf_props_msg_hook = SetWindowsHookExA(
                WH_CALLWNDPROCRET, KfPropsMsgHookProc, nullptr, GetCurrentThreadId());
        }
    },
};

HMENU WINAPI LoadMenuA_new(HINSTANCE hInstance, LPCSTR lpMenuName) {
    HMENU result = LoadMenuA(g_module, lpMenuName);
    if (!result) {
        result = LoadMenuA(hInstance, lpMenuName);
    }
    return result;
}

HICON WINAPI LoadIconA_new(HINSTANCE hInstance, LPCSTR lpIconName) {
    HICON result = LoadIconA(g_module, lpIconName);
    if (!result) {
        result = LoadIconA(hInstance, lpIconName);
    }
    return result;
}

HACCEL WINAPI LoadAcceleratorsA_new(HINSTANCE hInstance, LPCSTR lpTableName) {
    HACCEL result = LoadAcceleratorsA(g_module, lpTableName);
    if (!result) {
        result = LoadAcceleratorsA(hInstance, lpTableName);
    }
    return result;
}

CodeInjection CDedLevel_OpenRespawnPointProperties_injection{
    0x00404CB8,
    [](auto& regs) {
        // Fix wrong respawn point reference being used when copying booleans from checkboxes
        regs.esi = regs.ebx;
    },
};

using wnd_set_text_type = int __fastcall(void*, void*, const char*);
extern CallHook<wnd_set_text_type> log_append_wnd_set_text_hook;
int __fastcall log_append_wnd_set_text_new(void* self, void* edx, const char* str)
{
    if (g_skip_wnd_set_text) {
        return std::strlen(str);
    }
    return log_append_wnd_set_text_hook.call_target(self, edx, str);
}
CallHook<wnd_set_text_type> log_append_wnd_set_text_hook{0x004449C6, log_append_wnd_set_text_new};

using group_mode_handle_selection_type = void __fastcall(void* self);
extern FunHook<group_mode_handle_selection_type> group_mode_handle_selection_hook;
void __fastcall group_mode_handle_selection_new(void* self)
{
    g_skip_wnd_set_text = true;
    group_mode_handle_selection_hook.call_target(self);
    g_skip_wnd_set_text = false;
    // TODO: print
    LogDlg_Append(GetLogDlg(), "");
}
FunHook<group_mode_handle_selection_type> group_mode_handle_selection_hook{0x00423460, group_mode_handle_selection_new};

using brush_mode_handle_selection_type = void __fastcall(void* self);
extern FunHook<brush_mode_handle_selection_type> brush_mode_handle_selection_hook;
void __fastcall brush_mode_handle_selection_new(void* self)
{
    g_skip_wnd_set_text = true;
    brush_mode_handle_selection_hook.call_target(self);
    g_skip_wnd_set_text = false;
    LogDlg_Append(GetLogDlg(), "");

    // Update Is Geoable checkbox and material combo in brush panel
    HWND hdlg = WndToHandle(reinterpret_cast<CWnd*>(self));
    if (hdlg && GetDlgItem(hdlg, IDC_IS_GEOABLE)) {
        int state = compute_geoable_state_from_selected();
        CheckDlgButton(hdlg, IDC_IS_GEOABLE, state);
        init_no_shadow_cast_checkbox(hdlg);
        init_material_combo(hdlg);
        init_no_debris_checkbox(hdlg);
        // Subclass panel for Is Geoable click handling (once per HWND)
        if (hdlg != g_brush_panel_hwnd) {
            if (g_brush_panel_hwnd && g_brush_panel_orig_wndproc) {
                SetWindowLongPtrA(g_brush_panel_hwnd, GWLP_WNDPROC,
                                  reinterpret_cast<LONG_PTR>(g_brush_panel_orig_wndproc));
            }
            g_brush_panel_orig_wndproc = reinterpret_cast<WNDPROC>(
                SetWindowLongPtrA(hdlg, GWLP_WNDPROC,
                                  reinterpret_cast<LONG_PTR>(BrushPanelSubclassProc)));
            g_brush_panel_hwnd = hdlg;
        }
    }
}
FunHook<brush_mode_handle_selection_type> brush_mode_handle_selection_hook{0x0043F430, brush_mode_handle_selection_new};

// Esc in a field of the Brush panel or of a shape's settings under it reaches their OnCancel through IsDialogMessage:
// CDialog's (0x0052F72B), whose EndDialog hides the modeless dialog until the next mode switch. Esc gives the keyboard
// back to the views instead.
static void __fastcall brush_panel_cancel(void*)
{
    if (EditorViewport* view = get_active_viewport()) {
        SetFocus(editor_view_hwnd(view));
    }
}

// The OnCancel slot (+0xC8) of the vtables of the panel (0x00554B18) and of the settings of Box and Wedge
// (0x00554878), Cylinder and Cone (0x00554C10), Face (0x00554D00), Mesh (0x00555258) and Sphere (0x00555558), each
// set only by its constructor, all called by the panel's (0x0043E3C0)
static constexpr unsigned brush_panel_cancel_slots[] = {
    0x00554BE0, 0x00554940, 0x00554CD8, 0x00554DC8, 0x00555320, 0x00555620,
};

// Texture mode's Select Faces button: one log line per brush it adds faces on
using select_faces_by_texture_type = void __fastcall(void* self);
extern FunHook<select_faces_by_texture_type> select_faces_by_texture_hook;
void __fastcall select_faces_by_texture_new(void* self)
{
    g_skip_wnd_set_text = true;
    select_faces_by_texture_hook.call_target(self);
    g_skip_wnd_set_text = false;
    LogDlg_Append(GetLogDlg(), "");
}
FunHook<select_faces_by_texture_type> select_faces_by_texture_hook{0x0042D970, select_faces_by_texture_new};

void __fastcall DedLight_UpdateLevelLight_new(void *this_);
FunHook DedLight_UpdateLevelLight_hook{
    0x00453200,
    DedLight_UpdateLevelLight_new,
};
void __fastcall DedLight_UpdateLevelLight_new(void *this_)
{
    auto& this_is_enabled = struct_field_ref<bool>(this_, 0xD5);
    auto& level_light = struct_field_ref<void*>(this_, 0xD8);
    auto& level_light_is_enabled = struct_field_ref<bool>(level_light, 0x91);
    level_light_is_enabled = this_is_enabled;
    DedLight_UpdateLevelLight_hook.call_target(this_);
}

// Lightmaps bake each light at its current color, so a static alternating light is held at its on color rather than
// whatever phase the editor's idle animation has reached
static bool level_light_bakes_on(const GameLevelLight& light)
{
    return !light.dynamic && (light.state == 3 || light.state == 4);
}

void __fastcall level_light_init(GameLevelLight* light);
FunHook<decltype(level_light_init)> level_light_init_hook{0x0047F130, level_light_init};
void __fastcall level_light_init(GameLevelLight* light)
{
    level_light_init_hook.call_target(light);
    if (level_light_bakes_on(*light) && light->gr_light_handle > -1) {
        light_set_color(light->gr_light_handle, light->on_intensity, light->hue_r, light->hue_g, light->hue_b);
    }
}

void __fastcall level_light_update(GameLevelLight* light, int edx, float frame_time);
FunHook<decltype(level_light_update)> level_light_update_hook{0x0047F420, level_light_update};
void __fastcall level_light_update(GameLevelLight* light, int edx, float frame_time)
{
    if (!level_light_bakes_on(*light)) {
        level_light_update_hook.call_target(light, edx, frame_time);
    }
}

// Grays out what the initial state ignores: Off (1) and On (2) hold one intensity, only the alternating states
// blink. Undefined (0), which a mixed selection shows, keeps everything.
static void light_properties_update_state_controls(CLightDialog& dlg)
{
    const int state = dlg.initial_state;
    const bool blinks = state != 1 && state != 2;
    dlg.on_intensity_spinner->enable(state != 1);
    dlg.off_intensity_spinner->enable(state != 2);
    for (DedFloatSpinner* spinner : {dlg.on_time_spinner, dlg.on_time_variance_spinner, dlg.off_time_spinner,
                                     dlg.off_time_variance_spinner}) {
        spinner->enable(blinks);
    }
    EnableWindow(dlg.get_dlg_item(IDC_LIGHT_FADE)->_d.m_hWnd, blinks);
}

// Only dynamic lights cast runtime shadows. A mixed selection shows Dynamic checked.
static void light_properties_update_runtime_shadows(HWND hdlg)
{
    EnableWindow(GetDlgItem(hdlg, IDC_LIGHT_RUNTIME_SHADOWS),
                 IsDlgButtonChecked(hdlg, IDC_LIGHT_DYNAMIC) != BST_UNCHECKED);
}

static LRESULT CALLBACK light_properties_subclass_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam,
                                                       UINT_PTR subclass_id, DWORD_PTR)
{
    if (msg == WM_NCDESTROY) {
        RemoveWindowSubclass(hwnd, light_properties_subclass_proc, subclass_id);
    }
    const LRESULT result = DefSubclassProc(hwnd, msg, wparam, lparam);
    if (msg == WM_COMMAND && LOWORD(wparam) == IDC_LIGHT_DYNAMIC && HIWORD(wparam) == BN_CLICKED) {
        // Only on a click: a static light that already has the flag keeps it, as it changes the lightmap bake
        if (IsDlgButtonChecked(hwnd, IDC_LIGHT_DYNAMIC) == BST_UNCHECKED) {
            CheckDlgButton(hwnd, IDC_LIGHT_RUNTIME_SHADOWS, BST_UNCHECKED);
        }
        light_properties_update_runtime_shadows(hwnd);
    }
    return result;
}

CodeInjection light_properties_init_dialog_injection{
    0x00468E21,
    [](auto& regs) {
        auto* dlg = reinterpret_cast<CLightDialog*>(static_cast<uintptr_t>(regs.esi));
        // The last stock replace_placeholder's result, to chain the tab order on as RED 1.0 did
        void* prev = reinterpret_cast<void*>(static_cast<uintptr_t>(regs.eax));
        prev = dlg->replace_placeholder(IDC_LIGHT_ON_TIME, dlg->on_time_spinner, prev);
        prev = dlg->replace_placeholder(IDC_LIGHT_ON_TIME_VARIANCE, dlg->on_time_variance_spinner, prev);
        prev = dlg->replace_placeholder(IDC_LIGHT_OFF_INTENSITY, dlg->off_intensity_spinner, prev);
        prev = dlg->replace_placeholder(IDC_LIGHT_OFF_TIME, dlg->off_time_spinner, prev);
        dlg->replace_placeholder(IDC_LIGHT_OFF_TIME_VARIANCE, dlg->off_time_variance_spinner, prev);
        light_properties_update_state_controls(*dlg);
        const HWND hdlg = WndToHandle(reinterpret_cast<CWnd*>(dlg));
        light_properties_update_runtime_shadows(hdlg);
        SetWindowSubclass(hdlg, light_properties_subclass_proc, 1, 0);
    },
};

void __fastcall CLightDialog_OnInitialStateChange(CLightDialog* this_);
FunHook<decltype(CLightDialog_OnInitialStateChange)> CLightDialog_OnInitialStateChange_hook{
    0x00469440,
    CLightDialog_OnInitialStateChange,
};
void __fastcall CLightDialog_OnInitialStateChange(CLightDialog* this_)
{
    CLightDialog_OnInitialStateChange_hook.call_target(this_);
    light_properties_update_state_controls(*this_);
}

struct CTextureBrowserDialog;
rf::String * __fastcall CTextureBrowserDialog_GetFolderName(CTextureBrowserDialog *this_, int edx, rf::String *folder_name);
FunHook CTextureBrowserDialog_GetFolderName_hook{
    0x00471260,
    CTextureBrowserDialog_GetFolderName,
};
rf::String * __fastcall CTextureBrowserDialog_GetFolderName(CTextureBrowserDialog *this_, int edx, rf::String *folder_name)
{
    auto& texture_browser_folder_index = addr_as_ref<int>(0x006CA404);
    if (texture_browser_folder_index > 0) {
        return CTextureBrowserDialog_GetFolderName_hook.call_target(this_, edx, folder_name);
    }
    folder_name->buf = nullptr;
    folder_name->max_len = 0;
    return folder_name;
}

CodeInjection CCutscenePropertiesDialog_ct_crash_fix{
    0x00458A84,
    [](auto& regs) {
        void* this_ = regs.esi;
        auto& this_num_shots = struct_field_ref<int>(this_, 0x60);
        this_num_shots = 0;
    },
};

// Stock DedClutter ctor leaves +0xB8..+0xDF uninitialized, including the skin count at +0xDC, so the
// save-time texture gather walks a garbage count past the 7 skin slots. Zeroing makes it inert.
void* __fastcall DedClutter_ct(void* this_, int edx);
FunHook DedClutter_ct_hook{
    0x0044D9F0,
    DedClutter_ct,
};
void* __fastcall DedClutter_ct(void* this_, int edx)
{
    void* result = DedClutter_ct_hook.call_target(this_, edx);
    auto* clutter = static_cast<DedClutter*>(this_);
    std::memset(clutter->skin_block, 0, sizeof(clutter->skin_block));
    return result;
}

// Stock ctor leaves the skin count unset and only entity.tbl classes fill it; zero keeps unknown classes inert.
void* __fastcall DedEntity_ct(void* this_, int edx);
FunHook DedEntity_ct_hook{
    0x0044F930,
    DedEntity_ct,
};
void* __fastcall DedEntity_ct(void* this_, int edx)
{
    void* result = DedEntity_ct_hook.call_target(this_, edx);
    static_cast<DedEntity*>(this_)->num_skins = 0;
    return result;
}

// The dialog's OnInitDialog dereferences the class lookup unchecked, so refuse to open it for a class the lookup
// can't find.
CallHook<int __fastcall(CEntityDialog*)> CEntityDialog_DoModal_hook{
    0x00404022,
    [](CEntityDialog* dlg) FASTCALL_LAMBDA {
        if (!ded_entity_class_find(dlg->class_name.c_str())) {
            editor_report_blocking("Level", "Entity Properties",
                std::format("Entity class \"{}\" is not in entity.tbl.", dlg->class_name.c_str()));
            return IDCANCEL;
        }
        return CEntityDialog_DoModal_hook.call_target(dlg);
    },
};

// Same for clutter when the whole selection shares one class.
CodeInjection CClutterDialog_DoModal_injection{
    0x00405EE7,
    [](auto& regs) {
        auto* dlg = reinterpret_cast<CClutterDialog*>(static_cast<uintptr_t>(regs.ecx));
        if (dlg->same_class && !ded_clutter_class_find(dlg->class_name.c_str())) {
            editor_report_blocking("Level", "Clutter Properties",
                std::format("Clutter class \"{}\" is not in clutter.tbl.", dlg->class_name.c_str()));
            regs.eax = IDCANCEL;
            regs.eip = 0x00405EED;
        }
    },
};

// Log clutter the stock add path fails silently: a class missing from clutter.tbl, or a known class whose
// mesh did not load (0x004BFC30 returns null for that too).
void __fastcall CDedLevel_AddClutter(void* this_, int edx, DedObject* obj, int flag);
FunHook CDedLevel_AddClutter_hook{
    0x004151C0,
    CDedLevel_AddClutter,
};
void __fastcall CDedLevel_AddClutter(void* this_, int edx, DedObject* obj, int flag)
{
    CDedLevel_AddClutter_hook.call_target(this_, edx, obj, flag);
    if (obj->vmesh) {
        return;
    }
    if (level_has_object_class(static_cast<CDedLevel*>(this_), obj->class_name)) {
        LogDlg_Append(GetLogDlg(), "Clutter mesh failed to load: %s (UID %d)\n", obj->class_name.c_str(), obj->uid);
    }
    else {
        LogDlg_Append(GetLogDlg(), "Unknown clutter class: %s (UID %d)\n", obj->class_name.c_str(), obj->uid);
    }
}

enum class ColorPickerSrc : uint8_t { dialog_ebx, dialog_esi, level };

struct ColorPickerSite
{
    uintptr_t ret_addr;
    ColorPickerSrc src;
    uint32_t offset;
};

// Stock "Change color" handlers all build CColorDialog with clrInit=0, so the picker opens on
// black. Keyed on the ctor return address, seed clrInit/CC_RGBINIT from the color the calling
// dialog is currently displaying.
constexpr ColorPickerSite color_picker_sites[] = {
    {0x0045649D, ColorPickerSrc::dialog_ebx, 0x244},
    {0x0045BDDD, ColorPickerSrc::dialog_ebx, 0x520}, // particle emitter
    {0x0045BE9D, ColorPickerSrc::dialog_ebx, 0x528},
    {0x0045EBAD, ColorPickerSrc::dialog_esi, 0x114},
    {0x00463CBD, ColorPickerSrc::dialog_ebx, 0x12C}, // gas region
    {0x004676FE, ColorPickerSrc::level,      0x030}, // level properties ambient
    {0x00467EFE, ColorPickerSrc::level,      0x038}, // level properties fog
    {0x00468FED, ColorPickerSrc::dialog_esi, 0x398}, // light properties
    {0x0046CBCD, ColorPickerSrc::dialog_ebx, 0x330}, // room properties
    {0x0046CC8D, ColorPickerSrc::dialog_ebx, 0x340},
    {0x00475BAD, ColorPickerSrc::dialog_ebx, 0x0C0}, // uv unwrap line color
    {0x00479C5D, ColorPickerSrc::dialog_ebx, 0x424}, // editor preferences colors
    {0x00479D1D, ColorPickerSrc::dialog_ebx, 0x42C},
    {0x00479DDD, ColorPickerSrc::dialog_ebx, 0x434},
    {0x00479E9D, ColorPickerSrc::dialog_ebx, 0x43C},
    {0x00479F5D, ColorPickerSrc::dialog_ebx, 0x444},
    {0x0047A01D, ColorPickerSrc::dialog_ebx, 0x44C},
    {0x0047A0DD, ColorPickerSrc::dialog_ebx, 0x454},
    {0x0047A19D, ColorPickerSrc::dialog_ebx, 0x45C},
    {0x0047A25D, ColorPickerSrc::dialog_ebx, 0x464},
    {0x0047A31D, ColorPickerSrc::dialog_ebx, 0x46C},
    {0x0047A3DD, ColorPickerSrc::dialog_ebx, 0x474},
    {0x0047A49D, ColorPickerSrc::dialog_ebx, 0x47C},
    {0x0047A55D, ColorPickerSrc::dialog_ebx, 0x484},
    {0x0047A61D, ColorPickerSrc::dialog_ebx, 0x48C},
    {0x0047A6DD, ColorPickerSrc::dialog_ebx, 0x494},
    {0x0047A79D, ColorPickerSrc::dialog_ebx, 0x49C},
};

CodeInjection CColorDialog_ct_seed_current_color{
    0x0052D3BF,
    [](auto& regs) {
        uintptr_t stack_ptr = regs.esp;
        auto* args = reinterpret_cast<uint32_t*>(stack_ptr);
        for (const auto& site : color_picker_sites) {
            if (site.ret_addr != args[0]) {
                continue;
            }
            uintptr_t base = 0;
            switch (site.src) {
                case ColorPickerSrc::dialog_ebx: base = regs.ebx; break;
                case ColorPickerSrc::dialog_esi: base = regs.esi; break;
                case ColorPickerSrc::level: base = reinterpret_cast<uintptr_t>(CDedLevel::Get()); break;
            }
            if (base) {
                args[1] = *reinterpret_cast<const uint32_t*>(base + site.offset) & 0xFFFFFF;
                args[2] |= CC_RGBINIT;
            }
            return;
        }
    },
};

// CColorDialog::DoModal is the single choke point for every stock color site: its whole body is
// PreModal, ChooseColorA on the embedded CHOOSECOLOR (this+0x5C), PostModal, return IDOK/IDCANCEL.
int __fastcall CColorDialog_DoModal_new(CColorDialog* this_);
FunHook CColorDialog_DoModal_hook{
    0x0052D46B,
    CColorDialog_DoModal_new,
};
int __fastcall CColorDialog_DoModal_new(CColorDialog* this_)
{
    HWND parent = this_->PreModal();
    this_->m_cc.hwndOwner = parent;
    COLORREF color = this_->m_cc.rgbResult & 0xFFFFFF;
    auto result = alpine_pick_color_ex(parent, color, this_->m_cc.lpCustColors);
    this_->PostModal();

    switch (result) {
        case AlpineColorPickerResult::ok:
            this_->m_cc.rgbResult = color;
            return IDOK;
        case AlpineColorPickerResult::cancelled:
            return IDCANCEL;
        default:
            return CColorDialog_DoModal_hook.call_target(this_);
    }
}

static auto RedrawEditorAfterModification = addr_as_ref<int __cdecl()>(0x00483560);

void* GetLevelFromMainFrame(CWnd* main_frame)
{
    auto* doc = struct_field_ref<void*>(main_frame, 0xD0);
    return &struct_field_ref<int>(doc, 0x60);
}

void CMainFrame_ToggleMaximizeViewport(CMainFrame* this_)
{
    if (g_maximized_viewport == -1) {
        this_->MaximizeActiveViewport();
    } else {
        this_->RestoreAllViewports();
    }
}

void CMainFrame_OpenHelp(CWnd* this_)
{
    ShellExecuteA(WndToHandle(this_), "open", "https://redfactionwiki.com/wiki/RF1_Editing_Main_Page", nullptr, nullptr, SW_SHOW);
}

void CMainFrame_OpenHotkeysHelp(CWnd* this_)
{
    ShellExecuteA(WndToHandle(this_), "open", "https://redfactionwiki.com/wiki/RED_Hotkey_Reference", nullptr, nullptr, SW_SHOW);
}

void CMainFrame_OpenAlpineHelp(CWnd* this_)
{
    ShellExecuteA(WndToHandle(this_), "open", "https://redfactionwiki.com/wiki/Alpine_Level_Design", nullptr, nullptr, SW_SHOW);
}

void CMainFrame_HideAllObjects(CWnd* this_)
{
    AddrCaller{0x0042DCA0}.this_call(GetLevelFromMainFrame(this_));
    RedrawEditorAfterModification();
}

void CMainFrame_ShowAllObjects(CWnd* this_)
{
    AddrCaller{0x0042DDA0}.this_call(GetLevelFromMainFrame(this_));
    RedrawEditorAfterModification();
}

void CMainFrame_HideSelected(CWnd* this_)
{
    AddrCaller{0x0042DBF0}.this_call(GetLevelFromMainFrame(this_));
    RedrawEditorAfterModification();
}

void CMainFrame_SelectObjectByUid(CWnd* this_)
{
    AddrCaller{0x0042E720}.this_call(GetLevelFromMainFrame(this_));
    RedrawEditorAfterModification();
}

void CMainFrame_InvertSelection(CWnd* this_)
{
    static_cast<CDedLevel*>(GetLevelFromMainFrame(this_))->invert_selection();
    RedrawEditorAfterModification();
}

// Each mode's deselect, as switching edit mode runs it (0x00426265)
static void deselect_all_in_edit_mode(CDedLevel& level)
{
    switch (level.edit_mode) {
        case DedEditMode::Brush:
            level.deselect_all_brushes();
            break;
        case DedEditMode::Face:
        case DedEditMode::Texture:
            level.deselect_all_faces();
            break;
        case DedEditMode::Vertex:
            level.deselect_all_vertices();
            break;
        case DedEditMode::Object:
            level.deselect_all();
            break;
        case DedEditMode::Group:
            level.deselect_all_brushes_and_objects();
            break;
    }
}

void CMainFrame_SelectAll(CWnd* this_)
{
    auto& level = *static_cast<CDedLevel*>(GetLevelFromMainFrame(this_));
    switch (level.edit_mode) {
        case DedEditMode::Brush:
        case DedEditMode::Object:
        case DedEditMode::Group:
            // Invert toggles every brush or object it can pick, so from none it selects all of them
            deselect_all_in_edit_mode(level);
            level.invert_selection();
            break;
        case DedEditMode::Face:
        case DedEditMode::Vertex:
        case DedEditMode::Texture:
            // Invert only works in the brushes that already have a selection in this mode, so fill those
            level.for_each_brush([&](BrushNode& brush) {
                auto* solid = static_cast<GSolid*>(brush.geometry);
                if (!solid) {
                    return;
                }
                if (level.edit_mode == DedEditMode::Vertex) {
                    if (solid->vertex_selection.size > 0) {
                        for (int i = 0; i < solid->vertices.size; ++i) {
                            solid->vertex_selection.add(solid->vertices.data_ptr[i]);
                        }
                    }
                    return;
                }
                auto& selection = solid->face_selection;
                if (selection.size == 0) {
                    return;
                }
                solid->for_each_face([&](GFace& face) {
                    if (level.edit_mode == DedEditMode::Face) {
                        selection.add(&face);
                        return false;
                    }
                    // Texture mode selects by face id, so the level solid's copies follow
                    const auto end = selection.data_ptr + selection.size;
                    if (std::find(selection.data_ptr, end, &face) == end) {
                        level.select_faces_by_id(face.face_id);
                    }
                    return false;
                });
            });
            break;
    }
    RedrawEditorAfterModification();
}

void CMainFrame_SelectNone(CWnd* this_)
{
    deselect_all_in_edit_mode(*static_cast<CDedLevel*>(GetLevelFromMainFrame(this_)));
    RedrawEditorAfterModification();
}

static char* patch_cmdline_if_multi(char* original)
{
    if (!original) {
        return original;
    }

    if (!g_is_play_in_multi) {
        return original;
    }

    g_red_cmdline.assign(original);

    constexpr const char needle[] = "-level ";
    auto pos = g_red_cmdline.find(needle);
    if (pos != std::string::npos) {
        // already has -levelm (defensive)
        if (g_red_cmdline.compare(pos, 8, "-levelm ") != 0) {
            // insert m before the space
            g_red_cmdline.insert(pos + 6, "m");
        }
    }

    return g_red_cmdline.data();
}

CodeInjection CMainFrame_OnPlayLevel_injection{
    0x00447B32,
    [](auto& regs) {
        char* original = regs.edx;
        auto* patched = patch_cmdline_if_multi(original);
        regs.edx = reinterpret_cast<uintptr_t>(patched);
    },
};

CodeInjection CMainFrame_OnPlayLevelFromCameraCmd_injection{
    0x00448024,
    [](auto& regs) {
        char* original = regs.edx;
        auto* patched = patch_cmdline_if_multi(original);
        regs.edx = reinterpret_cast<uintptr_t>(patched);
    },
};

void CMainFrame_PlayMulti(CWnd* this_)
{
    g_is_play_in_multi = true;
    AddrCaller{0x004478B0}.this_call<int>(this_); // CMainFrame_OnPlayLevel
    g_is_play_in_multi = false;
}

void CMainFrame_PlayMultiFromCamera(CWnd* this_)
{
    g_is_play_in_multi = true;
    AddrCaller{0x00447B90}.this_call<int>(this_); // CMainFrame_OnPlayLevelFromCameraCmd
    g_is_play_in_multi = false;
}

// Commit a held viewport transform before undo/redo moves its entry off the top, as holding Ctrl does
void __fastcall CMainFrame_OnEditUndo_new(CWnd* this_, void* edx_unused);
FunHook<decltype(CMainFrame_OnEditUndo_new)> CMainFrame_OnEditUndo_hook{0x00447830, CMainFrame_OnEditUndo_new};
void __fastcall CMainFrame_OnEditUndo_new(CWnd* this_, void* edx_unused)
{
    // Pressed during a gizmo drag it only cancels the drag.
    if (gizmo_dragging()) {
        gizmo_cancel_drag();
        return;
    }
    if (mover_path_dragging()) {
        mover_path_cancel_drag();
        return;
    }
    if (draw_brush_drawing()) {
        draw_brush_cancel();
        return;
    }
    // While Terrain Tools is open, Ctrl+Z / Edit > Undo undo paint strokes instead
    if (terrain_paint_active()) {
        terrain_paint_undo();
        return;
    }
    if (auto* level = CDedLevel::Get()) {
        level->commit_pending_transform();
    }
    CMainFrame_OnEditUndo_hook.call_target(this_, edx_unused);
}

void __fastcall CMainFrame_OnEditRedo_new(CWnd* this_, void* edx_unused);
FunHook<decltype(CMainFrame_OnEditRedo_new)> CMainFrame_OnEditRedo_hook{0x00447870, CMainFrame_OnEditRedo_new};
void __fastcall CMainFrame_OnEditRedo_new(CWnd* this_, void* edx_unused)
{
    if (gizmo_dragging()) {
        gizmo_cancel_drag();
        return;
    }
    if (mover_path_dragging()) {
        mover_path_cancel_drag();
        return;
    }
    if (draw_brush_drawing()) {
        draw_brush_cancel();
        return;
    }
    if (terrain_paint_active()) {
        terrain_paint_redo();
        return;
    }
    if (auto* level = CDedLevel::Get()) {
        level->commit_pending_transform();
    }
    CMainFrame_OnEditRedo_hook.call_target(this_, edx_unused);
}

// Replaces the stock 6-entry camera_speed_allowed_values list; indices 0-5 keep their stock values
static constexpr float camera_speeds[] = {0.5f, 1.0f, 2.0f, 5.0f, 10.0f, 20.0f, 40.0f, 80.0f, 160.0f};
static constexpr int max_camera_speed_index = static_cast<int>(std::size(camera_speeds)) - 1;

void __fastcall CMainFrame_fill_camera_speed_combo_new(CMainFrame* this_, void* edx_unused, float value);
FunHook<decltype(CMainFrame_fill_camera_speed_combo_new)> CMainFrame_fill_camera_speed_combo_hook{
    0x00449AB0, CMainFrame_fill_camera_speed_combo_new};
void __fastcall CMainFrame_fill_camera_speed_combo_new(CMainFrame* this_, [[maybe_unused]] void* edx_unused,
    [[maybe_unused]] float value)
{
    // Both callers store the index before calling; value is just the stock entry at it
    this_->camera_speed_index = std::clamp(this_->camera_speed_index, 0, max_camera_speed_index);
    const HWND bar = this_->top_bar_hwnd();
    constexpr int combo_id = editor_camera_speed_combo;
    SendDlgItemMessageA(bar, combo_id, CB_RESETCONTENT, 0, 0);
    for (float speed : camera_speeds) {
        const std::string label = std::format("{:g}", speed);
        SendDlgItemMessageA(bar, combo_id, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label.c_str()));
    }
    SendDlgItemMessageA(bar, combo_id, CB_SETCURSEL, this_->camera_speed_index, 0);
}

float __fastcall CMainFrame_get_camera_speed_new(CMainFrame* this_, void* edx_unused);
FunHook<decltype(CMainFrame_get_camera_speed_new)> CMainFrame_get_camera_speed_hook{
    0x00448A10, CMainFrame_get_camera_speed_new};
float __fastcall CMainFrame_get_camera_speed_new(CMainFrame* this_, [[maybe_unused]] void* edx_unused)
{
    return camera_speeds[std::clamp(this_->camera_speed_index, 0, max_camera_speed_index)];
}

void CMainFrame_BackLink([[maybe_unused]] CWnd* this_)
{
    DedLevel_DoBackLink();
    RedrawEditorAfterModification();
}

// Clip tool fix: replace buggy single-pass Cohen-Sutherland with proper slab intersection
// ====================
// Stock FUN_004c9af0 fails on diagonal clip lines because it only clips one endpoint
// against one boundary per axis without iterating. This causes the clip tool to silently
// skip brushes when the clip plane is sufficiently diagonal.

static bool __cdecl line_aabb_intersect(
    const Vector3* bbox_min, const Vector3* bbox_max,
    const Vector3* p0, const Vector3* p1,
    Vector3* intersection_out)
{
    // Slab (Liang-Barsky) line-AABB intersection
    float dir[3] = {p1->x - p0->x, p1->y - p0->y, p1->z - p0->z};
    const float* origin = &p0->x;
    const float* bmin = &bbox_min->x;
    const float* bmax = &bbox_max->x;

    float t_enter = 0.0f;
    float t_exit = 1.0f;

    for (int i = 0; i < 3; i++) {
        if (std::abs(dir[i]) < 1e-12f) {
            // Line is parallel to this slab — check if origin is inside
            if (origin[i] < bmin[i] || origin[i] > bmax[i])
                return false;
        }
        else {
            float inv_dir = 1.0f / dir[i];
            float t0 = (bmin[i] - origin[i]) * inv_dir;
            float t1 = (bmax[i] - origin[i]) * inv_dir;
            if (t0 > t1) { float tmp = t0; t0 = t1; t1 = tmp; }
            if (t0 > t_enter) t_enter = t0;
            if (t1 < t_exit) t_exit = t1;
            if (t_enter > t_exit)
                return false;
        }
    }

    // Clamp to line segment [0, 1]
    if (t_enter > 1.0f || t_exit < 0.0f)
        return false;

    float t = (t_enter >= 0.0f) ? t_enter : 0.0f;
    intersection_out->x = p0->x + dir[0] * t;
    intersection_out->y = p0->y + dir[1] * t;
    intersection_out->z = p0->z + dir[2] * t;
    return true;
}

FunHook<bool __cdecl(const Vector3*, const Vector3*, const Vector3*, const Vector3*, Vector3*)>
    line_aabb_intersect_hook{0x004c9af0, line_aabb_intersect};

// Fix greyscale TGA files (image types 3 and 11) not loading.
// Also fails the load when the colormap the loader is about to copy does not fit the palette.
CodeInjection tga_greyscale_fix{
    0x004F3B9E,
    [](auto& regs) {
        if (addr_as_ref<uint8_t>(regs.esp + 0x1d)
            && !tga_colormap_fits(addr_as_ref<void*>(regs.esp + 0x36c), regs.si)) {
            regs.eip = 0x004F3BC0;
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
    0x004F40EE,
    [](auto& regs) {
        if (addr_as_ref<uint8_t>(regs.esp + 0x2d)
            && !tga_colormap_fits(addr_as_ref<void*>(regs.esp + 0x37c), regs.si)) {
            regs.eip = 0x004F4110;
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
        // The colormap path reloads the image type from here (0x004F418B)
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
    0x004F3CA7,
    [](auto& regs) {
        tga_decode(regs, addr_as_ref<int16_t>(regs.esp + 0x2e), addr_as_ref<int16_t>(regs.esp + 0x30),
            addr_as_ref<uint8_t>(regs.esp + 0x32), addr_as_ref<uint8_t>(regs.esp + 0x33));
        regs.eip = 0x004F3DDC;
    },
    // no trampoline: cannot be relocated; the handler always sets eip
    false,
};

CodeInjection tga_decode_fix_mipmap{
    0x004F41FC,
    [](auto& regs) {
        tga_decode(regs, addr_as_ref<int>(regs.esp + 0x1c), addr_as_ref<int>(regs.esp + 0x14),
            addr_as_ref<uint8_t>(regs.esp + 0x3e), addr_as_ref<uint8_t>(regs.esp + 0x3f));
        regs.eip = 0x004F430A;
    },
    // no trampoline: the handler always sets eip
    false,
};

CodeInjection bm_lock_alloc_fail_fix{
    0x004BCEAD,
    [](auto& regs) {
        if (regs.eax == 0) {
            xlog::warn("[Bitmap] Failed to allocate buffer for a bitmap: {} bytes!", addr_as_ref<unsigned>(regs.esp));
            regs.esp += 4;
            regs.eip = 0x004BCE94;
        }
    },
};

// Fix crashes when moving/rotating/undoing/applying properties to decal objects
static void __fastcall object_rotation_update_new(void* self, int /*edx*/, void* param);
FunHook<decltype(object_rotation_update_new)> object_rotation_update_hook{
    0x0044e9a0, object_rotation_update_new};
static void __fastcall object_rotation_update_new(void* self, int /*edx*/, void* param)
{
    auto* sub_obj = *reinterpret_cast<void**>(static_cast<std::byte*>(self) + 0xA4);
    if (!sub_obj) {
        WARN_ONCE("Skipping rotation update for object with null sub-object at +0xA4");
        return;
    }
    object_rotation_update_hook.call_target(self, 0, param);
}

static void __fastcall decal_orient_update_new(void* self, int /*edx*/, int p1, int p2, int p3);
FunHook<decltype(decal_orient_update_new)> decal_orient_update_hook{
    0x0044e9f0, decal_orient_update_new};
static void __fastcall decal_orient_update_new(void* self, int /*edx*/, int p1, int p2, int p3)
{
    auto* sub_obj = *reinterpret_cast<void**>(static_cast<std::byte*>(self) + 0xA4);
    if (!sub_obj) {
        WARN_ONCE("Skipping decal orient update for object with null sub-object at +0xA4");
        return;
    }
    decal_orient_update_hook.call_target(self, 0, p1, p2, p3);
}

static void __fastcall decal_angles_update_new(void* self, int /*edx*/, int p1);
FunHook<decltype(decal_angles_update_new)> decal_angles_update_hook{
    0x0044ea40, decal_angles_update_new};
static void __fastcall decal_angles_update_new(void* self, int /*edx*/, int p1)
{
    auto* sub_obj = *reinterpret_cast<void**>(static_cast<std::byte*>(self) + 0xA4);
    if (!sub_obj) {
        WARN_ONCE("Skipping decal angles update for object with null sub-object at +0xA4");
        return;
    }
    decal_angles_update_hook.call_target(self, 0, p1);
}

static void __fastcall decal_geometry_update_new(void* self, int /*edx*/, int p1);
FunHook<decltype(decal_geometry_update_new)> decal_geometry_update_hook{
    0x0044ea90, decal_geometry_update_new};
static void __fastcall decal_geometry_update_new(void* self, int /*edx*/, int p1)
{
    auto* sub_obj = *reinterpret_cast<void**>(static_cast<std::byte*>(self) + 0xA4);
    if (!sub_obj) {
        WARN_ONCE("Skipping decal geometry update for object with null sub-object at +0xA4");
        return;
    }
    decal_geometry_update_hook.call_target(self, 0, p1);
}

static void __fastcall decal_pos_update_new(void* self, int /*edx*/, void* pos);
FunHook<decltype(decal_pos_update_new)> decal_pos_update_hook{
    0x0044e950, decal_pos_update_new};
static void __fastcall decal_pos_update_new(void* self, int /*edx*/, void* pos)
{
    auto* sub_obj = *reinterpret_cast<void**>(static_cast<std::byte*>(self) + 0xA4);
    if (!sub_obj) {
        WARN_ONCE("Skipping decal position update for object with null sub-object at +0xA4");
        return;
    }
    decal_pos_update_hook.call_target(self, 0, pos);
}

static void __fastcall decal_align_to_surface_new(void* self);
FunHook<decltype(decal_align_to_surface_new)> decal_align_to_surface_hook{
    0x0044eab0, decal_align_to_surface_new};
static void __fastcall decal_align_to_surface_new(void* self)
{
    auto* sub_obj = *reinterpret_cast<void**>(static_cast<std::byte*>(self) + 0xA4);
    if (!sub_obj) {
        WARN_ONCE("Skipping decal surface alignment for object with null sub-object at +0xA4");
        return;
    }
    decal_align_to_surface_hook.call_target(self);
}

// Match the game's excpanded 512-decal pool
constexpr int editor_max_decals = 512;
constexpr std::size_t decal_slot_size = 0xEC;
alignas(16) static std::byte g_decal_slots[editor_max_decals][decal_slot_size];

static void decal_patch_limit()
{
    write_mem_ptr(0x00492281 + 1, &g_decal_slots[0]);
    write_mem_ptr(0x004922C3 + 1, &g_decal_slots[editor_max_decals]);
    write_mem<i32>(0x00494396 + 1, editor_max_decals);
}

static bool is_edit_key_held()
{
    return bindings_key_down(Bind::view_rotate)
        || bindings_key_down(Bind::view_move)
        || bindings_key_down(Bind::view_scale)
        || g_dinput_keys[DIK_LSHIFT];
}

// RED passes is_autosave only as a LoadSaveLevel argument, whose stack slot the save routine
// (0x00430bf0) reuses for section offsets, so the hook keeps it for the nested chunk writers.
static LevelFileOp g_level_file_op = LevelFileOp::none;

LevelFileOp level_file_op()
{
    return g_level_file_op;
}

bool level_autosave_in_progress()
{
    return g_level_file_op == LevelFileOp::autosave;
}

std::optional<std::string> level_autosave_now()
{
    auto* frame = static_cast<CMainFrame*>(GetMainFrame());
    CDedDoc* doc = frame ? frame->doc : nullptr;
    const CDedLevel* level = CDedLevel::Get();
    // RED's idle tick never autosaves during a build either (0x00483023), nor inside Calculate Lighting's loop or a
    // level load or save, which leave the level part-way read or written
    if (!doc || !level || level->build_running || bake_progress_active() || g_level_file_op != LevelFileOp::none) {
        return std::nullopt;
    }
    const char* open_path = doc->_d.m_strPathName.m_pchData;
    // Absolute, as RED's file open resolves a relative name to a directory by its extension (0x004cf9a0)
    char full_path[MAX_PATH];
    const DWORD len = GetFullPathNameA(open_path && open_path[0] ? open_path : "Untitled.rfl", MAX_PATH, full_path,
                                       nullptr);
    // RED copies the name into File::filename unbounded (0x004cf9a0)
    constexpr std::string_view temp_suffix = "~.tmp";
    constexpr DWORD red_file_name_max_len = sizeof(rf::File::filename) - 1;
    if (len == 0 || len + temp_suffix.size() > red_file_name_max_len) {
        return std::nullopt;
    }
    // RED's autosave name (0x004830F4): the path with "~" before its four-character extension. It is saved beside it
    // first, so a save that fails part-way leaves the last autosave whole.
    std::string path = full_path;
    const size_t ext_pos = path.size() >= 4 ? path.size() - 4 : path.size();
    std::string temp_path = path;
    path.insert(ext_pos, "~");
    temp_path.insert(ext_pos, temp_suffix);
    if (!doc->LoadSaveLevel(temp_path.c_str(), 0, 1)) {
        DeleteFileA(temp_path.c_str());
        return std::nullopt;
    }
    // A complete save is kept under the temporary name; the previous autosave stays
    if (!MoveFileExA(temp_path.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        return temp_path;
    }
    return path;
}

// Stock RED kept the fog near clip, but nothing drew it before RFL 306; the level saves as 307, where it applies.
static void reset_legacy_fog_near_clip()
{
    auto* level = CDedLevel::Get();
    if (!level || get_level_rfl_version() >= 306 || level->fog_near_clip == 0.0f) {
        return;
    }
    editor_report(EditorReportLevel::warn, "Level",
                  std::format("Fog near clip {:.2f} reset to 0: it had no effect before RFL 306 and would now "
                              "apply on Direct3D 11.",
                              level->fog_near_clip),
                  true);
    level->fog_near_clip = 0.0f;
}

char __fastcall CDedDoc_LoadSaveLevel_new(void* self, int edx, const char* path, int is_load, int is_autosave);
FunHook<char __fastcall(void*, int, const char*, int, int)> CDedDoc_LoadSaveLevel_hook{
    0x0041CCE0, CDedDoc_LoadSaveLevel_new}; // CDedDoc::LoadSaveLevel

char __fastcall CDedDoc_LoadSaveLevel_new(void* self, int edx, const char* path, int is_load, int is_autosave)
{
    if (is_load) {
        gizmo_cancel_drag();
        liquid_emission_level_load_begin();
    }
    const LevelFileOp op = is_load ? LevelFileOp::load : is_autosave ? LevelFileOp::autosave : LevelFileOp::save;
    char result;
    {
        const ScopeGuard restore_op{[outer_op = std::exchange(g_level_file_op, op)] { g_level_file_op = outer_op; }};
        result = CDedDoc_LoadSaveLevel_hook.call_target(self, edx, path, is_load, is_autosave);
    }
    if (is_load) {
        if (CDedLevel* level = CDedLevel::Get()) {
            liquid_emission_level_load_end(*level);
        }
    }
    if (is_load && result) {
        gizmo_level_loaded();
        reset_legacy_fog_near_clip();
    }
    if (is_load && !is_autosave) {
        headless_bake_level_loaded(path, result != 0);
    }
    if (op == LevelFileOp::save && result) {
        if (CDedLevel* level = CDedLevel::Get()) {
            mover_path_check_payload(*level);
        }
    }
    return result;
}

int __fastcall CEditorApp_OnIdle_new(void* self, int edx, int count);
FunHook<int __fastcall(void*, int, int)> CEditorApp_OnIdle_hook{0x00482F00, CEditorApp_OnIdle_new};

int __fastcall CEditorApp_OnIdle_new(void* self, int edx, int count)
{
    // MFC's Run loop does not catch: an exception from a headless bake, the views' render, autosave or a build tick
    // would abort RED. Autosave and command-line updates write level files, so this cannot say none changed.
    try {
        memory_guard_idle();
        if (!headless_bake_idle()) {
            modern_camera_idle();
            terrain_paint_idle();
            gizmo_idle();
            draw_brush_idle();
            mover_path_idle();
            texture_mode_idle();
        }
        return CEditorApp_OnIdle_hook.call_target(self, edx, count);
    }
    catch (...) {
        memory_guard_fatal("updating the editor", false);
    }
}

CodeInjection autosave_defer_during_edit_injection{
    0x00483061,
    [](auto& regs) {
        auto* level = CDedLevel::Get();
        if (headless_bake_active() || is_edit_key_held() || (level && level->transform_in_progress) ||
            terrain_paint_stroke_active() || gizmo_dragging() || mover_path_dragging() || modern_camera_active()) {
            regs.eip = 0x004831B4; // defer autosave until the text tick we are not in an edit operation
        }
        else {
            xlog::info("Autosave saving");
        }
    },
};

// Face mode panel (dialog 178) subclass
static WNDPROC g_face_panel_orig_wndproc = nullptr;
static HWND g_face_panel_hwnd = nullptr;

static LRESULT CALLBACK FacePanelSubclassProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    if (msg == WM_COMMAND) {
        WORD id = LOWORD(wParam);
        if (id == IDC_FACE_DELETE) { handle_face_delete(); return 0; }
        if (id == IDC_FACE_DELETE_EXT) { handle_face_delete_ext(); return 0; }
        if (id == IDC_FACE_SPLIT) { handle_face_split(); return 0; }
        if (id == IDC_FACE_FLIP_NORMAL) { handle_face_flip_normal(); return 0; }
    }
    return CallWindowProcA(g_face_panel_orig_wndproc, hwnd, msg, wParam, lParam);
}

static void subclass_face_panel(HWND hdlg)
{
    if (hdlg == g_face_panel_hwnd) return; // already subclassed
    if (g_face_panel_hwnd && g_face_panel_orig_wndproc) {
        SetWindowLongPtrA(g_face_panel_hwnd, GWLP_WNDPROC,
                          reinterpret_cast<LONG_PTR>(g_face_panel_orig_wndproc));
    }
    g_face_panel_orig_wndproc = reinterpret_cast<WNDPROC>(
        SetWindowLongPtrA(hdlg, GWLP_WNDPROC,
                          reinterpret_cast<LONG_PTR>(FacePanelSubclassProc)));
    g_face_panel_hwnd = hdlg;
}

// Vertex mode panel subclass — handles Delete and Bridge button clicks.
static WNDPROC g_vertex_panel_orig_wndproc = nullptr;
static HWND g_vertex_panel_hwnd = nullptr;

static LRESULT CALLBACK VertexPanelSubclassProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    if (msg == WM_COMMAND) {
        WORD id = LOWORD(wParam);
        if (id == IDC_VERTEX_DELETE) { handle_vertex_delete(); return 0; }
        if (id == IDC_VERTEX_CAP) { handle_vertex_bridge(); return 0; }
    }
    return CallWindowProcA(g_vertex_panel_orig_wndproc, hwnd, msg, wParam, lParam);
}

static void subclass_vertex_panel(HWND hdlg)
{
    if (hdlg == g_vertex_panel_hwnd) return;
    if (g_vertex_panel_hwnd && g_vertex_panel_orig_wndproc) {
        SetWindowLongPtrA(g_vertex_panel_hwnd, GWLP_WNDPROC,
                          reinterpret_cast<LONG_PTR>(g_vertex_panel_orig_wndproc));
    }
    g_vertex_panel_orig_wndproc = reinterpret_cast<WNDPROC>(
        SetWindowLongPtrA(hdlg, GWLP_WNDPROC,
                          reinterpret_cast<LONG_PTR>(VertexPanelSubclassProc)));
    g_vertex_panel_hwnd = hdlg;
}

// Group mode panel subclass — handles Mirror button click.
static WNDPROC g_group_panel_orig_wndproc = nullptr;
static HWND g_group_panel_hwnd = nullptr;

static void subclass_group_panel(HWND hdlg)
{
    // Check if already subclassed (current WndProc is ours)
    auto current = reinterpret_cast<WNDPROC>(GetWindowLongPtrA(hdlg, GWLP_WNDPROC));
    if (current == GroupPanelSubclassProc) return;
    g_group_panel_orig_wndproc = reinterpret_cast<WNDPROC>(
        SetWindowLongPtrA(hdlg, GWLP_WNDPROC,
                          reinterpret_cast<LONG_PTR>(GroupPanelSubclassProc)));
    g_group_panel_hwnd = hdlg;
}

// Called from CFormView_PostCreate_injection when dialog 231 is created
static void subclass_group_panel_post_create(HWND hwnd)
{
    subclass_group_panel(hwnd);
}

static LRESULT CALLBACK GroupPanelSubclassProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    if (msg == WM_COMMAND) {
        WORD id = LOWORD(wParam);
        if (id == IDC_GROUP_MIRROR) {
            handle_group_mirror();
            return 0;
        }
    }
    return CallWindowProcA(g_group_panel_orig_wndproc, hwnd, msg, wParam, lParam);
}

// Keyframe Properties dialog (280) — Alpine "Hold Open" checkbox integration
// Uses the same WH_CALLWNDPROCRET + subclass pattern as the brush properties dialog.
// g_kf_props_msg_hook is forward-declared before CDialog_DoModal_injection.
static WNDPROC g_kf_props_orig_wndproc = nullptr;

// Get the UID of the first keyframe in the moving group being edited.
// Keyframe UIDs are stable between editor (DedObject::uid) and game (MoverKeyframe::uid).
static int get_editing_group_first_keyframe_uid([[maybe_unused]] HWND hdlg)
{
    auto* group = find_moving_group_from_selection();
    if (!group || !group->keyframes || group->keyframes->objects.size <= 0)
        return -1;

    DedObject* first_kf = group->keyframes->objects[0];
    return first_kf ? first_kf->uid : -1;
}

static LRESULT CALLBACK KfPropsSubclassProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    if (msg == WM_COMMAND) {
        mover_path_dialog_command(hwnd, LOWORD(wParam), reinterpret_cast<HWND>(lParam));
    }
    if (msg == WM_COMMAND && LOWORD(wParam) == IDOK) {
        mover_path_dialog_ok(hwnd);

        // Read Hold Open checkbox state and update Alpine level properties
        bool hold_open = (IsDlgButtonChecked(hwnd, IDC_KF_HOLD_OPEN) == BST_CHECKED);
        int kf_uid = get_editing_group_first_keyframe_uid(hwnd);

        if (kf_uid >= 0) {
            auto* level = CDedLevel::Get();
            if (level) {
                auto& props = level->GetAlpineLevelProperties();
                auto& uids = props.hold_open_keyframe_uids;
                auto it = std::find(uids.begin(), uids.end(), static_cast<int32_t>(kf_uid));
                if (hold_open && it == uids.end()) {
                    uids.push_back(static_cast<int32_t>(kf_uid));
                }
                else if (!hold_open && it != uids.end()) {
                    uids.erase(it);
                }
            }
        }
    }
    if (msg == WM_NCDESTROY) {
        SetWindowLongPtrA(hwnd, GWLP_WNDPROC,
                          reinterpret_cast<LONG_PTR>(g_kf_props_orig_wndproc));
        auto result = CallWindowProcA(g_kf_props_orig_wndproc, hwnd, msg, wParam, lParam);
        g_kf_props_orig_wndproc = nullptr;
        return result;
    }
    return CallWindowProcA(g_kf_props_orig_wndproc, hwnd, msg, wParam, lParam);
}

static LRESULT CALLBACK KfPropsMsgHookProc(int nCode, WPARAM wParam, LPARAM lParam)
{
    if (nCode == HC_ACTION) {
        auto* msg = reinterpret_cast<CWPRETSTRUCT*>(lParam);
        if (msg->message == WM_INITDIALOG && GetDlgItem(msg->hwnd, IDC_KF_HOLD_OPEN)) {
            // Set checkbox state from Alpine level properties
            int kf_uid = get_editing_group_first_keyframe_uid(msg->hwnd);
            bool hold_open = false;

            if (kf_uid >= 0) {
                auto* level = CDedLevel::Get();
                if (level) {
                    auto& props = level->GetAlpineLevelProperties();
                    auto& uids = props.hold_open_keyframe_uids;
                    hold_open = std::find(uids.begin(), uids.end(),
                                          static_cast<int32_t>(kf_uid)) != uids.end();
                }
            }

            CheckDlgButton(msg->hwnd, IDC_KF_HOLD_OPEN,
                           hold_open ? BST_CHECKED : BST_UNCHECKED);
            mover_path_dialog_init(msg->hwnd);

            // Subclass to intercept OK
            g_kf_props_orig_wndproc = reinterpret_cast<WNDPROC>(
                SetWindowLongPtrA(msg->hwnd, GWLP_WNDPROC,
                                  reinterpret_cast<LONG_PTR>(KfPropsSubclassProc)));
            UnhookWindowsHookEx(g_kf_props_msg_hook);
            g_kf_props_msg_hook = nullptr;
        }
    }
    return CallNextHookEx(g_kf_props_msg_hook, nCode, wParam, lParam);
}

// The View menu's Direct3D 11 renderer options, each a setting the renderer reads on the next repaint
static bool* d3d11_view_option(UINT id)
{
    switch (id) {
        case ID_VIEW_PREVIEW_LEVEL_FOG:
            return &g_editor_settings.preview_level_fog;
        case ID_VIEW_SHOW_INVISIBLE_FACES:
            return &g_editor_settings.show_invisible_faces;
        case ID_VIEW_SHOW_BACK_FACES:
            return &g_editor_settings.show_back_faces;
        case ID_VIEW_FULLBRIGHT_MESHES:
            return &g_editor_settings.fullbright_meshes;
        case ID_VIEW_WIREFRAME_OVERLAY:
            return &g_editor_settings.wireframe_overlay;
        case ID_VIEW_SHOW_DECALS:
            return &g_editor_settings.show_decals;
        case ID_VIEW_ANIMATE_TEXTURES:
            return &g_editor_settings.animate_textures;
        default:
            return nullptr;
    }
}

// The stock View menu display modes, Show Just Textures to Show Everything See-through (message map 0x005561B0..
// 0x00556390, handlers 0x00449FE0..0x0044A120), whose radio group Show Wireframe joins
static bool is_stock_display_mode_command(UINT id)
{
    constexpr UINT first_display_mode_id = 32861;
    constexpr UINT last_display_mode_id = 32866;
    return id >= first_display_mode_id && id <= last_display_mode_id;
}

BOOL __fastcall CMainFrame_OnCmdMsg(CWnd* this_, int, UINT nID, int nCode, void* pExtra, void* pHandlerInfo)
{
    constexpr int CN_COMMAND = 0;
    constexpr int CN_UPDATE_COMMAND_UI = -1;

    // RED disables Undo/Redo by its own lists (0x00447840, 0x00447880), and CWnd::OnCommand drops a
    // disabled command before OnEditUndo/OnEditRedo run.
    auto* cmd_ui = static_cast<CCmdUI*>(pExtra);
    if (nCode == CN_UPDATE_COMMAND_UI && (nID == ID_EDIT_UNDO || nID == ID_EDIT_REDO) && cmd_ui &&
        terrain_paint_active()) {
        cmd_ui->enable(nID == ID_EDIT_UNDO ? terrain_paint_can_undo() : terrain_paint_can_redo());
        return TRUE;
    }
    // The View menu item's check mark
    if (nCode == CN_UPDATE_COMMAND_UI && nID == ID_GIZMO_TEXPREVIEW && cmd_ui) {
        cmd_ui->enable(TRUE);
        cmd_ui->set_check(gizmo_textured_preview() ? 1 : 0);
        return TRUE;
    }
    // Direct3D 9 does not get new renderer features
    const bool d3d11_options_available = editor_gr_is_d3d11();
    bool* const d3d11_option = d3d11_view_option(nID);
    if (nCode == CN_UPDATE_COMMAND_UI && d3d11_option && cmd_ui) {
        cmd_ui->enable(d3d11_options_available);
        cmd_ui->set_check(d3d11_options_available && *d3d11_option ? 1 : 0);
        return TRUE;
    }
    const bool wireframe_display = d3d11_options_available && g_editor_settings.show_wireframe;
    if (nCode == CN_UPDATE_COMMAND_UI && nID == ID_VIEW_SHOW_WIREFRAME && cmd_ui) {
        cmd_ui->enable(d3d11_options_available);
        cmd_ui->set_check(wireframe_display ? 1 : 0);
        return TRUE;
    }
    if (nCode == CN_UPDATE_COMMAND_UI && wireframe_display && is_stock_display_mode_command(nID) && cmd_ui) {
        cmd_ui->enable(TRUE);
        cmd_ui->set_check(0);
        return TRUE;
    }
    if (nCode == CN_UPDATE_COMMAND_UI && nID == ID_REPAIR_BUILD_HOLES && cmd_ui) {
        cmd_ui->enable(TRUE);
        cmd_ui->set_check(build_repair_enabled() ? 1 : 0);
        return TRUE;
    }
    if (nCode == CN_UPDATE_COMMAND_UI && nID == ID_REBUILD_OUT_OF_LEVEL && cmd_ui) {
        cmd_ui->enable(TRUE);
        cmd_ui->set_check(build_out_of_level_enabled() ? 1 : 0);
        return TRUE;
    }

    if (nID == IDC_GIZMO_SCALE_STEP && nCode == CBN_SELCHANGE) {
        gizmo_scale_step_changed();
        return TRUE;
    }

    if (nCode == CN_COMMAND) {
        // A command mid-drag would act on what the drag holds; put it back first, and skip the command if that
        // failed.
        if (!pHandlerInfo && (nID < ID_GIZMO_SELECT || nID > ID_GIZMO_SNAP) && nID != ID_GIZMO_TEXLOCK &&
            nID != ID_GIZMO_TEXPREVIEW && gizmo_dragging()) {
            // Undo / Redo during the drag only cancel it.
            if (!gizmo_cancel_drag() || nID == ID_EDIT_UNDO || nID == ID_EDIT_REDO) {
                return TRUE;
            }
        }
        if (!pHandlerInfo && mover_path_dragging()) {
            mover_path_cancel_drag();
            if (nID == ID_EDIT_UNDO || nID == ID_EDIT_REDO) {
                return TRUE;
            }
        }
        // The stock handler then sets its display mode and repaints
        if (!pHandlerInfo && wireframe_display && is_stock_display_mode_command(nID)) {
            g_editor_settings.show_wireframe = false;
        }
        std::function<void()> handler;
        switch (nID) {
            case ID_WIKI_EDITING_MAIN_PAGE:
                handler = std::bind(CMainFrame_OpenHelp, this_);
                break;
            case ID_WIKI_HOTKEYS:
                handler = std::bind(CMainFrame_OpenHotkeysHelp, this_);
                break;
            case ID_WIKI_ALPINE_HELP:
                handler = std::bind(CMainFrame_OpenAlpineHelp, this_);
                break;
            case ID_HIDE_ALL_OBJECTS:
                handler = std::bind(CMainFrame_HideAllObjects, this_);
                break;
            case ID_SHOW_ALL_OBJECTS:
                handler = std::bind(CMainFrame_ShowAllObjects, this_);
                break;
            case ID_HIDE_SELECTED:
                handler = std::bind(CMainFrame_HideSelected, this_);
                break;
            case ID_SELECT_OBJECTS:
                handler = [this_]() {
                    auto* level = reinterpret_cast<CDedLevel*>(GetLevelFromMainFrame(this_));
                    if (level) alpine_select_objects(level);
                };
                break;
            case ID_HIDE_OBJECTS:
                handler = [this_]() {
                    auto* level = reinterpret_cast<CDedLevel*>(GetLevelFromMainFrame(this_));
                    if (level) alpine_hide_objects(level);
                };
                break;
            case ID_SELECT_OBJECT_BY_UID:
                handler = std::bind(CMainFrame_SelectObjectByUid, this_);
                break;
            case ID_INVERT_SELECTION:
                handler = std::bind(CMainFrame_InvertSelection, this_);
                break;
            case ID_SELECT_ALL:
                handler = std::bind(CMainFrame_SelectAll, this_);
                break;
            case ID_SELECT_NONE:
                handler = std::bind(CMainFrame_SelectNone, this_);
                break;
            case ID_PLAY_MULTI:
                handler = std::bind(CMainFrame_PlayMulti, this_);
                break;
            case ID_PLAY_MULTI_CAMERA:
                handler = std::bind(CMainFrame_PlayMultiFromCamera, this_);
                break;
            case ID_BACK_LINK:
                handler = std::bind(CMainFrame_BackLink, this_);
                break;
            case IDC_FACE_DELETE:
                handler = handle_face_delete;
                break;
            case IDC_FACE_DELETE_EXT:
                handler = handle_face_delete_ext;
                break;
            case IDC_FACE_SPLIT:
                handler = handle_face_split;
                break;
            case IDC_FACE_FLIP_NORMAL:
                handler = handle_face_flip_normal;
                break;
            case IDC_BRUSH_MIRROR:
                handler = handle_brush_mirror;
                break;
            case IDC_BRUSH_CONVERT:
                handler = handle_brush_convert;
                break;
            case IDC_VERTEX_DELETE:
                handler = handle_vertex_delete;
                break;
            case IDC_VERTEX_CAP:
                handler = handle_vertex_bridge;
                break;
            case IDC_GROUP_MIRROR:
                handler = handle_group_mirror;
                break;
            case ID_RELOAD_MESHES:
                handler = reload_custom_meshes;
                break;
            case ID_RELOAD_TEXTURES:
                handler = [] {
                    reload_custom_textures();
                    terrain_preview_textures_reloaded();
                    terrain_paint_textures_reloaded();
                };
                break;
            case ID_TOGGLE_MAXIMIZE_VIEWPORT:
                handler = std::bind(CMainFrame_ToggleMaximizeViewport, reinterpret_cast<CMainFrame*>(this_));
                break;
            case ID_GIZMO_SELECT:
            case ID_GIZMO_MOVE:
            case ID_GIZMO_ROTATE:
            case ID_GIZMO_SCALE:
            case ID_GIZMO_SNAP:
            case ID_GIZMO_PIVOT:
            case ID_GIZMO_VERTEX_SNAP:
            case ID_PLAY_BUTTON:
            case ID_PLAY_BUTTON_MENU:
            case ID_GIZMO_TEXLOCK:
            case ID_GIZMO_TEXPREVIEW:
                handler = [nID]() { gizmo_button_clicked(nID); };
                break;
            case ID_VIEW_PREVIEW_LEVEL_FOG:
            case ID_VIEW_SHOW_INVISIBLE_FACES:
            case ID_VIEW_SHOW_BACK_FACES:
            case ID_VIEW_FULLBRIGHT_MESHES:
            case ID_VIEW_WIREFRAME_OVERLAY:
            case ID_VIEW_SHOW_DECALS:
            case ID_VIEW_ANIMATE_TEXTURES:
                if (d3d11_options_available) {
                    handler = [d3d11_option] {
                        *d3d11_option = !*d3d11_option;
                        editor_views_mark_repaint_all();
                    };
                }
                break;
            case ID_VIEW_SHOW_WIREFRAME:
                if (d3d11_options_available) {
                    // Everything but the level and brushes keeps the look of the default display mode
                    handler = [] {
                        g_editor_settings.show_wireframe = true;
                        view_display_mode = view_display_mode_lightmapped;
                        editor_views_mark_repaint_all();
                    };
                }
                break;
            case ID_REPAIR_BUILD_HOLES:
                handler = build_repair_toggle;
                break;
            case ID_REBUILD_OUT_OF_LEVEL:
                handler = build_out_of_level_toggle;
                break;
            case ID_FIND_OUT_OF_LEVEL:
                handler = build_repair_find_out_of_level;
                break;
            case ID_VIEW_MOVER_PREVIEW:
                handler = mover_path_preview_open;
                break;
            case ID_TERRAIN_TOOLS:
                handler = [this_]() {
                    terrain_paint_open_for_selection(reinterpret_cast<CDedLevel*>(GetLevelFromMainFrame(this_)));
                };
                break;
            case ID_TERRAIN_TOOLS_PROPERTIES:
                handler = [this_]() {
                    terrain_paint_show_properties(reinterpret_cast<CDedLevel*>(GetLevelFromMainFrame(this_)));
                };
                break;
        }

        if (handler) {
            // Tell MFC that this command has a handler so it does not disable menu item
            if (pHandlerInfo) {
                // It seems handler info is not used but it's better to initialize it just in case
                ZeroMemory(pHandlerInfo, 8);
            }
            else {
                // Run the handler
                handler();
            }
            return TRUE;
        }
    }
    return AddrCaller{0x00540C5B}.this_call<BOOL>(this_, nID, nCode, pExtra, pHandlerInfo);
}

void InitLogging()
{
    CreateDirectoryA("logs", nullptr);
    xlog::LoggerConfig::get()
        .add_appender<xlog::FileAppender>("logs/AlpineEditor.log", false)
        .add_appender<xlog::ConsoleAppender>()
        .add_appender<xlog::Win32Appender>();
    xlog::info("Alpine Faction Editor log started.");
}

void InitCrashHandler()
{
    char current_dir[MAX_PATH] = ".";
    GetCurrentDirectoryA(std::size(current_dir), current_dir);

    CrashHandlerConfig config;
    config.this_module_handle = g_module;
    std::snprintf(config.log_file, std::size(config.log_file), "%s\\logs\\AlpineEditor.log", current_dir);
    std::snprintf(config.output_dir, std::size(config.output_dir), "%s\\logs", current_dir);
    std::snprintf(config.app_name, std::size(config.app_name), "AlpineEditor");
    config.add_known_module("RED");
    config.add_known_module("RED_laa");
    config.add_known_module("AlpineEditor");

    CrashHandlerStubInstall(config);
}

// With 4 GB of address space, no block may straddle 2 GB: stock RED orders pointers by signed compares in places, which
// only goes wrong for two addresses on either side of the boundary.
void ReserveAddressSpaceBoundary()
{
    if (!editor_large_address_aware()) {
        return;
    }
    constexpr uintptr_t begin = 0x7FFF0000;
    constexpr uintptr_t end = 0x80010000;
    if (VirtualAlloc(reinterpret_cast<void*>(begin), end - begin, MEM_RESERVE, PAGE_NOACCESS)) {
        xlog::info("[Memory] large address aware, reserved the 2 GB boundary");
        return;
    }
    xlog::warn("[Memory] large address aware, but could not reserve the 2 GB boundary ({})", GetLastError());
    MEMORY_BASIC_INFORMATION mbi{};
    for (auto addr = begin; addr < end && VirtualQuery(reinterpret_cast<void*>(addr), &mbi, sizeof(mbi)) == sizeof(mbi);
         addr = reinterpret_cast<uintptr_t>(mbi.BaseAddress) + mbi.RegionSize) {
        if (mbi.State != MEM_FREE) {
            xlog::warn("[Memory] occupied: {:p} size {:x} allocation base {:p} state {:x} type {:x}", mbi.BaseAddress,
                       mbi.RegionSize, mbi.AllocationBase, mbi.State, mbi.Type);
        }
    }
}

void ApplyGraphicsPatches();
void ApplyTriggerPatches();
void ApplyLevelPatches();
void ApplyEventsPatches();
void ApplyTexturesPatches();
void ApplyLightmapPatches();
void ApplyParticlePatches();
void install_editor_bitmap_loader_hooks();

void LoadAlpineEditorPackfile()
{
    static auto& vpackfile_add = addr_as_ref<int __cdecl(const char *name, const char *dir)>(0x004CA930);

    auto af_dir = get_module_dir(g_module);
    std::string old_root_path = file_root_path;
    std::strncpy(file_root_path, af_dir.c_str(), sizeof(file_root_path) - 1);
    if (!vpackfile_add("alpinefaction.vpp", nullptr)) {
        xlog::error("Failed to load alpinefaction.vpp from {}", af_dir);
    }
    std::strncpy(file_root_path, old_root_path.c_str(), sizeof(file_root_path) - 1);
}

CodeInjection vpackfile_init_injection{
    0x004CA533,
    []() {
        LoadAlpineEditorPackfile();
    },
};

CodeInjection CMainFrame_OnPlayLevelCmd_skip_level_dir_injection{
    0x004479AD,
    [](auto& regs) {
        char* level_pathname = regs.eax;
        regs.eax = std::strrchr(level_pathname, '\\') + 1;
    },
};

CodeInjection CMainFrame_OnPlayLevelFromCameraCmd_skip_level_dir_injection{
    0x00447CF2,
    [](auto& regs) {
        char* level_pathname = regs.eax;
        regs.eax = std::strrchr(level_pathname, '\\') + 1;
    },
};

CodeInjection CDedLevel_CloneObject_injection{
    0x004135B9,
    [](auto& regs) {
        void* that = regs.ecx;
        int type = regs.eax;
        void* obj = regs.edi;
        if (type == 0xC) {
            // clone cutscene path node
            regs.eax = AddrCaller{0x00413C70}.this_call<void*>(that, obj);
            regs.eip = 0x004135CF;
        }
        else if (type == static_cast<int>(DedObjectType::DED_MESH)) {
            // Safety net: if CloneObject is called for mesh (shouldn't normally happen
            // since mesh_paste_skip_stock handles it), create clone WITHOUT adding to
            // mesh_objects to avoid double-cloning.
            auto* source = static_cast<DedMesh*>(reinterpret_cast<DedObject*>(obj));
            xlog::info("[Mesh] CloneObject called (safety): source={:p} uid={} type=0x{:x}",
                static_cast<void*>(source), source->uid, type);
            auto* clone = CloneMeshObject(source, false);
            regs.eax = reinterpret_cast<uintptr_t>(static_cast<DedObject*>(clone));
            regs.eip = 0x004135CF;
        }
    },
};

// Copy geoable, no-shadow-cast and breakable material alpine properties from old_uid to new_uid.
// Used when a brush is duplicated or pasted with a new UID.
static void copy_alpine_brush_props(int old_uid, int new_uid)
{
    auto* level = CDedLevel::Get();
    if (!level) return;
    auto& props = level->GetAlpineLevelProperties();

    // Copy geoable property
    if (std::find(props.geoable_brush_uids.begin(),
                  props.geoable_brush_uids.end(), old_uid)
        != props.geoable_brush_uids.end()) {
        props.geoable_brush_uids.push_back(new_uid);
    }

    // Copy no shadow cast property
    if (std::find(props.no_shadow_cast_brush_uids.begin(),
                  props.no_shadow_cast_brush_uids.end(), old_uid)
        != props.no_shadow_cast_brush_uids.end()) {
        props.no_shadow_cast_brush_uids.push_back(new_uid);
    }

    // Copy breakable material property
    auto bit = std::find(props.breakable_brush_uids.begin(),
                         props.breakable_brush_uids.end(), old_uid);
    if (bit != props.breakable_brush_uids.end()) {
        auto idx = std::distance(props.breakable_brush_uids.begin(), bit);
        props.breakable_brush_uids.push_back(new_uid);
        props.breakable_room_uids.push_back(0); // filled at save time
        props.breakable_materials.push_back(props.breakable_materials[idx]);
    }
}

// Hook in BrushList_clone_selected (0x00412c27) at 0x00412c91, right after the new UID
// is stored in the clone. EDI = source BrushNode*, ESI = cloned BrushNode* (with new UID).
CodeInjection brush_clone_copy_alpine_props_injection{
    0x00412c91,
    [](auto& regs) {
        auto* source = reinterpret_cast<BrushNode*>(static_cast<void*>(regs.edi));
        auto* clone  = reinterpret_cast<BrushNode*>(static_cast<void*>(regs.esi));
        copy_alpine_brush_props(source->uid, clone->uid);
    },
};

// Hook BrushNode_clone_from (0x0044d620) to propagate source UID through copy/paste.
// BrushNode_clone_from copies is_detail, life, state etc. but intentionally does NOT copy uid.
// In the copy-to-clipboard path (caller 0x0041301f): we store the source brush's uid in the
// clipboard clone so it carries the original identity.
// In the paste-from-clipboard path (caller 0x0041325c): we capture the clipboard clone's uid
// (set during copy) so we can copy alpine properties after the new uid is assigned.
static int g_paste_source_uid = -1;

CodeInjection brush_clone_from_alpine_hook{
    0x0044d620,
    [](auto& regs) {
        auto* stack = reinterpret_cast<uint32_t*>(static_cast<uintptr_t>(regs.esp));
        uint32_t ret_addr = stack[0];
        auto* source = reinterpret_cast<BrushNode*>(stack[1]);
        auto* clone = reinterpret_cast<BrushNode*>(static_cast<void*>(regs.ecx));

        if (ret_addr == 0x0041301f) {
            // Copy to clipboard: store source uid in clipboard clone.
            // This runs BEFORE clone_from executes. clone_from won't touch uid, so our
            // write persists. The clipboard clone will carry the original brush's uid.
            clone->uid = source->uid;
        }
        else if (ret_addr == 0x0041325c) {
            // Paste from clipboard: source is the clipboard clone (uid set above).
            // Save it so the post-insert hook can copy alpine properties.
            g_paste_source_uid = source->uid;
        }
    },
};

// After FUN_00414650 inserts the pasted brush and assigns a new UID (0x00413266).
// ESI = paste clone with its new UID. Copy alpine properties from the original source.
CodeInjection brush_paste_apply_alpine_props{
    0x00413266,
    [](auto& regs) {
        if (g_paste_source_uid > 0) {
            auto* paste_clone = reinterpret_cast<BrushNode*>(static_cast<void*>(regs.esi));
            copy_alpine_brush_props(g_paste_source_uid, paste_clone->uid);
            g_paste_source_uid = -1;
        }
    },
};

CodeInjection CDedEvent_Copy_injection{
    0x0045146D,
    [](auto& regs) {
        void* src_event = regs.edi;
        void* dst_event = regs.esi;
        // copy bool2 field
        struct_field_ref<bool>(dst_event, 0xB1) = struct_field_ref<bool>(src_event, 0xB1);
    },
};

CodeInjection texture_name_buffer_overflow_injection1{
    0x00445297,
    [](auto &regs) {
        const char *filename = regs.esi;
        if (std::strlen(filename) > MAX_TEXTURE_NAME_LEN) {
            LogDlg_Append(GetLogDlg(), "Texture name too long: %s\n", filename);
            regs.eip = 0x00445273;
        }
    },
};

CodeInjection texture_name_buffer_overflow_injection2{
    0x004703EC,
    [](auto &regs) {
        const char *filename = regs.ebp;
        if (std::strlen(filename) > MAX_TEXTURE_NAME_LEN) {
            LogDlg_Append(GetLogDlg(), "Texture name too long: %s\n", filename);
            regs.eip = 0x0047047F;
        }
    },
};

CodeInjection LoadSaveLevel_patch{
    0x0041CD20,
    [](auto& regs) {
        int* version = reinterpret_cast<int*>(regs.esi + 0x54);
        *version = MAXIMUM_RFL_VERSION; // set rfl version saved to file
        regs.eip = 0x0041CD27; // skip version being set to 200 by original code
        g_current_level_version = *version;
    }
};

INT_PTR CALLBACK DialogLegacyLevel(HWND hwndDlg, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    switch (uMsg) {
    case WM_INITDIALOG:
        SetDlgItemTextA(hwndDlg, IDC_LEVEL_PROMPT_MESSAGE, (LPCSTR)lParam);
        return TRUE;

    case WM_COMMAND:
        switch (LOWORD(wParam)) {
        case IDLEVELLINK: // If the link button is clicked
            ShellExecuteA(NULL, "open", "https://www.redfactionwiki.com/wiki/Alpine_Level_Design", NULL, NULL,
                          SW_SHOWNORMAL);
            return TRUE;

        case IDOK: // OK button
        case IDCANCEL:
            EndDialog(hwndDlg, LOWORD(wParam));
            return TRUE;
        }
        break;
    }
    return FALSE;
}

void ShowLegacyLevelDialog(int current_version, int new_version) {
    std::string message =
        std::format("This level file was constructed using an older version of RED.\n\n"
                    "The version of this level file is {}.\n\n"
                    "Due to new Alpine Faction features and capabilities that are not available in older client versions, "
                    "Alpine RED saves levels with version {}.\n\n"
                    "If you resave this file, it will be converted to an Alpine Level with version {}, "
                    "and it will no longer be playable on non-Alpine legacy client versions.\n\n"
                    "To learn more about Alpine Levels, click below to visit the Red Faction Wiki.",
                    current_version, new_version, new_version);

    DialogBoxParamA(
        ((HINSTANCE) & __ImageBase),
        MAKEINTRESOURCEA(IDD_ALPINE_LEVEL_POPUP),
        GetActiveWindow(),
        DialogLegacyLevel,
        reinterpret_cast<LPARAM>(message.c_str())
    );
}

CodeInjection LoadSaveLevel_patch2{
    0x0041CDAA,
    [](auto& regs) {
        int* version = regs.edi;
        int8_t is_loading = regs.bl;
        if (is_loading && *version > MAXIMUM_RFL_VERSION) {
            editor_report_blocking("Level", "Unsupported Level Version",
                std::format("This level file was saved by a newer version of Alpine Faction.\n\n"
                            "The version of this level file is {}, but this version of Alpine RED can only "
                            "open levels with version {} or lower.\n\n"
                            "Update Alpine Faction to edit this level.",
                            *version, MAXIMUM_RFL_VERSION));
            regs.eip = 0x0041CDA1; // fail the load, as for versions below 40
            return;
        }
        g_current_level_version = *version;

        if (*version < 300 && !g_skip_legacy_level_warning) {
            xlog::info("Displaying legacy level warning dialog");
            ShowLegacyLevelDialog(*version, MAXIMUM_RFL_VERSION);
        }
    }
};

// disable splash screen if editor is launched with -level switch, fixes splash screen issue with version popup
CodeInjection disable_splash_screen_on_load_level {
    0x00482672,
    [](auto& regs) {
        if (headless_bake_active()) {
            g_skip_legacy_level_warning = true;
            regs.eip = 0x0048268E;
        }

        // skip legacy level warning dialog
        if (editor_command_line_has(L"-skiplegacywarning")) {
            g_skip_legacy_level_warning = true;
        }

        // skip past the splash screen if loading a level directly
        // this fixes unintuitive behaviour when the splash screen and legacy level warning both show up at the same time
        if (editor_command_line_value(L"-level")) {
            regs.eip = 0x0048268E;
        }
    }
};

void apply_af_level_editor_changes()
{
    // Use new version for saved rfls
    LoadSaveLevel_patch.install();
    LoadSaveLevel_patch2.install();
    disable_splash_screen_on_load_level.install();

    // Raise maximum apply map pixels/m value to 8192 (default 256)
    AsmWriter(0x00476FCD).push(0x2000);

    // Write version 300 to saved group files, instead of 200 (default)
    // Fixes issue loading events with orientation values (in event.cpp DedEvent__exchange_patch)
    // Note: Doesn't need to be updated when MAXIMUM_RFL_VERSION is incremented
    AsmWriter(0x0041D0AF).push(0x12C);
    AsmWriter(0x0041D0BC).push(0x12C);

    // Allow linking to multiplayer respawn points
    AsmWriter(0x004698C7).nop(2);

    // Remove legacy geometry maximums from build output window
    static char new_faces_string[] = "Faces: %d\n";                                  // Replace "Faces: %d/%d\n"
    static char new_face_vertices_string[] = "Face Vertices: %d\n";                  // Replace "Face Vertices: %d/%d\n"
    static char new_vertices_string[] = "Vertices: %d\n";                            // Replace "Vertices: %d/%d\n"
    AsmWriter(0x0043A4A3).push(reinterpret_cast<int32_t>(new_faces_string));         // faces
    AsmWriter(0x0043A4C7).push(reinterpret_cast<int32_t>(new_face_vertices_string)); // face verts
    AsmWriter(0x0043A4EB).push(reinterpret_cast<int32_t>(new_vertices_string));      // verts

    // Remove "You must rebuild geometry before leaving group mode"
    AsmWriter(0x0042645E).jmp(0x00426486);
    AsmWriter(0x004263D1).jmp(0x004263F9);
    AsmWriter(0x0042637A).jmp(0x004263A2);
    AsmWriter(0x0042631C).jmp(0x00426344);
    AsmWriter(0x004262E2).jmp(0x0042630A);

    // Remove "You must rebuild geometry before texturing brushes"
    AsmWriter{0x0042642E}.jmp(0x00426456);

    // Stop adding faces to "fix ps2 tiling" when the surface UVs tile a lot
    AsmWriter{0x0043A081}.jmp(0x0043A0E9);
    AsmWriter{0x0043A0EF}.nop(3);
}

extern "C" DWORD AF_DLL_EXPORT Init([[maybe_unused]] void* unused)
{
    InitLogging();
    ReserveAddressSpaceBoundary();
    InitCrashHandler();

    // Apply AF-specific changes only if legacy mode isn't active
    if (get_is_saving_af_version()) {
        apply_af_level_editor_changes();
    }

    // Change command for Play Level action to use AF launcher
    g_launcher_pathname = get_module_dir(g_module) + LAUNCHER_FILENAME;
    using namespace asm_regs;
    AsmWriter(0x00447B32, 0x00447B39).mov(eax, g_launcher_pathname.c_str());
    AsmWriter(0x00448024, 0x0044802B).mov(eax, g_launcher_pathname.c_str());
    CMainFrame_OnPlayLevelCmd_skip_level_dir_injection.install();
    CMainFrame_OnPlayLevelFromCameraCmd_skip_level_dir_injection.install();

    // Change -level command to -levelm for play in multi buttons
    CMainFrame_OnPlayLevel_injection.install();
    CMainFrame_OnPlayLevelFromCameraCmd_injection.install();

    // Add additional file paths for V3M loading
    CEditorApp_InitInstance_additional_file_paths_injection.install();

    // Add handling for "-level" command line argument
    CEditorApp_InitInstance_open_level_injection.install();

    // Change main frame style flags to allow dropping files
    CMainFrame_PreCreateWindow_injection.install();

    // Increase memory size of log view buffer (500 lines * 64 characters)
    write_mem<int32_t>(0x0044489C + 1, 32000);

    // Optimize object selection logging
    log_append_wnd_set_text_hook.install();
    brush_mode_handle_selection_hook.install();
    for (const unsigned slot : brush_panel_cancel_slots) {
        write_mem_ptr(slot, &brush_panel_cancel);
    }
    group_mode_handle_selection_hook.install();
    select_faces_by_texture_hook.install();

    // Replace some editor resources
    CWnd_CreateDlg_injection.install();
    CFormView_Create_injection.install();
    CFormView_PostCreate_injection.install();
    CDialog_DoModal_injection.install();
    write_mem_ptr(0x0055456C, &LoadMenuA_new);
    write_mem_ptr(0x005544FC, &LoadIconA_new);
    write_mem_ptr(0x005543AC, &LoadAcceleratorsA_new);

    // Remove "Packfile saved successfully!" message
    AsmWriter{0x0044CCA3, 0x0044CCB3}.nop();

    // Fix changing properties of multiple respawn points
    CDedLevel_OpenRespawnPointProperties_injection.install();

    // Fix undo/redo during a viewport transform corrupting the undo history
    CMainFrame_OnEditUndo_hook.install();
    CMainFrame_OnEditRedo_hook.install();

    // Add 40, 80 and 160 m/s camera speeds
    CMainFrame_fill_camera_speed_combo_hook.install();
    CMainFrame_get_camera_speed_hook.install();

    // Apply patches defined in other files
    ApplyMemoryGuardPatches();
    ApplyGraphicsPatches();
    ApplyParticlePatches();
    ApplyTriggerPatches();
    ApplyLevelPatches();
    ApplyTerrainBuildPatches();
    ApplyTerrainPreviewPatches();
    ApplyViewportInputPatches();
    ApplyModernCameraPatches();
    ApplyGizmoPatches();
    ApplyGridUnitsPatches();
    ApplyMoverPathPatches();
    ApplyLiquidEmissionPatches();
    ApplyTextureModePatches();
    ApplyBrushPreviewPatches();
    ApplyBrushPrimitivesPatches();
    ApplyTextureLockPatches();
    ApplyMeshPreviewPatches();
    ApplyPlacementPanelPatches();
    ApplyEventsPatches();
    ApplyAlpineObjectPatches();
    ApplyTexturesPatches();
    ApplyEditorSettingsPatches();
    ApplyBindingsPatches();
    ApplyLightmapPatches();
    ApplyGeometryPatches();
    ApplyAlpineLightmapPatches();
    ApplyFaceListCachePatches();
    ApplyBakeProgressPatches();
    ApplyBuildRepairPatches();
    ApplySelectionPatches();
    install_editor_bitmap_loader_hooks();

    // Browse for .v3m files instead of .v3d
    static char mesh_ext_filter[] = "Mesh (*.v3m)|*.v3m|All Files (*.*)|*.*||";
    write_mem_ptr(0x0044243E + 1, mesh_ext_filter);
    write_mem_ptr(0x00462490 + 1, mesh_ext_filter);
    write_mem_ptr(0x0044244F + 1, ".v3m");
    write_mem_ptr(0x004624A9 + 1, ".v3m");
    write_mem_ptr(0x0044244A + 1, "RFBrush.v3m");

    // Render all supported texture formats from user_maps/textures
    write_mem_ptr(0x004828C2 + 1, ".tga .vbm .dds .atx .png .jpg .jpeg");

    // Fix lights sometimes not working
    DedLight_UpdateLevelLight_hook.install();

    // Restore the Light Properties controls RED 1.20 hid, and bake static alternating lights at their on color
    light_properties_init_dialog_injection.install();
    CLightDialog_OnInitialStateChange_hook.install();
    level_light_init_hook.install();
    level_light_update_hook.install();

    // Fix crash when selecting decal texture from 'All' folder
    CTextureBrowserDialog_GetFolderName_hook.install();

    // No longer require "-sound" argument to enable sound support
    AsmWriter{0x00482BC4}.nop(2);

    // Fix random crash when opening cutscene properties
    CCutscenePropertiesDialog_ct_crash_fix.install();

    // Fix save crash on clutter with a class missing from clutter.tbl (uninitialized skin count)
    DedClutter_ct_hook.install();
    CDedLevel_AddClutter_hook.install();

    // Fix crashes on an entity or clutter whose class is missing from its table
    DedEntity_ct_hook.install();
    CEntityDialog_DoModal_hook.install();
    CClutterDialog_DoModal_injection.install();

    // Load alpinefaction.vpp
    vpackfile_init_injection.install();

    // Add maps_af.txt to the collection of files scanned for default textures in order to add more textures from the
    // base game to the texture browser
    // Especially add Rck_DefaultP.tga to default textures to fix error when packing a level containing a particle
    // emitter with default properties
    static const char* maps_files_names[] = {
        "maps.txt",
        "maps1.txt",
        "maps2.txt",
        "maps3.txt",
        "maps4.txt",
        "maps_af.txt",
        nullptr,
    };
    write_mem_ptr(0x0041B813 + 1, maps_files_names);
    write_mem_ptr(0x0041B824 + 1, maps_files_names);

    // Fix path node connections sometimes being rendered incorrectly
    // For some reason editor code uses copies of radius and position fields in some situation and those copies
    // are sometimes uninitialized
    write_mem<u8>(0x004190EB, asm_opcodes::jmp_rel_short);
    write_mem<u8>(0x0041924A, asm_opcodes::jmp_rel_short);

    // Support additional commands
    write_mem_ptr(0x00556574, &CMainFrame_OnCmdMsg);

    // Fix F4 key (Maximize active viewport) for screens larger than 1024x768
    constexpr int max_size = 0x7FFF;
    write_mem<int>(0x0044770D + 1, max_size); // 1 cx
    write_mem<int>(0x0044771D + 1, max_size); // 1 cy
    write_mem<int>(0x00447750 + 1, -max_size); // 2 add cx
    write_mem<int>(0x004477E1 + 2, -max_size); // 4 add cx
    write_mem<int>(0x00447797 + 1, max_size); // 3 cx
    write_mem<int>(0x00447761 + 1, max_size); // 3 cy
    write_mem<int>(0x004477A0 + 2, -max_size); // 3 lea
    write_mem<int>(0x004477EE + 2, -max_size); // 4 lea

    // Fix editor crash when building geometry after lightmap resolution for a face was set to Undefined
    write_mem<i8>(0x00402DFA + 1, 0);

    // Never show the stock "more than 64 decals" warning.
    AsmWriter{0x0041E2AC, 0x0041E2AE}.nop();
    AsmWriter{0x0041E2BD}.jmp_short(0x0041E2D0);
    decal_patch_limit();

    // Fix copying cutscene path node
    CDedLevel_CloneObject_injection.install();

    // Copy geoable/breakable properties when duplicating or pasting brushes
    brush_clone_copy_alpine_props_injection.install();
    brush_clone_from_alpine_hook.install();
    brush_paste_apply_alpine_props.install();

    // Fix copying bool2 field in events
    CDedEvent_Copy_injection.install();

    // Remove uid limit (50k) by removing cmp and jge instructions in FindBiggestUid function
    AsmWriter{0x004844AC, 0x004844B3}.nop();

    // Ignore textures with filename longer than 31 characters to avoid buffer overflow errors
    texture_name_buffer_overflow_injection1.install();
    texture_name_buffer_overflow_injection2.install();

    // Bound file-supplied counts/sizes in the stock v3d/v3m/v3c mesh parser so a crafted
    // mesh opened/imported in the editor can't heap-overflow it (mirrors game_patch guards)
    apply_mesh_parser_hardening();

    // Load a missing .vfx or .v3c mesh as null instead of raising a fatal error
    apply_mesh_missing_file_patches();

    // Keep bones a previewed animation leaves at zero weight from collapsing onto their parents
    ApplyMeshAnimationPatches();

    // Increase face limit in g_boolean_find_all_pairs
    static void *found_faces_a[0x10000];
    static void *found_faces_b[0x10000];
    write_mem_ptr(0x004A7290+3, found_faces_a);
    write_mem_ptr(0x004A7158+1, found_faces_a);
    write_mem_ptr(0x004A72E5+4, found_faces_a);
    write_mem_ptr(0x004A717D+1, found_faces_b);
    write_mem_ptr(0x004A71A6+1, found_faces_b);
    write_mem_ptr(0x004A72A2+3, found_faces_b);
    write_mem_ptr(0x004A72F9+1, found_faces_b);

    // Display geometry limits according to pools sizes
    //write_mem<std::uint32_t>(0x0043A49D + 1, 30000);
    //write_mem<std::uint32_t>(0x0043A4C1 + 1, 150000);
    //write_mem<std::uint32_t>(0x0043A4E5 + 1, 50000);

    // Disable red background if geometry limits are crossed
    AsmWriter{0x0043A528, 0x0043A546}.nop();

    // Fix greyscale TGA files not loading (types 3 and 11) and validate TGA colormaps
    tga_greyscale_fix.install();
    tga_greyscale_fix_mipmap.install();

    // Improve TGA pixel data validation
    tga_decode_fix.install();
    tga_decode_fix_mipmap.install();

    // Fix crash when loading very big bitmaps
    bm_lock_alloc_fail_fix.install();

    // Fix clip tool sometimes doing nothing on diagonal clip lines
    line_aabb_intersect_hook.install();

    // Fix crash when accessing decal objects with null sub-object pointer at +0xA4
    object_rotation_update_hook.install();
    decal_orient_update_hook.install();
    decal_angles_update_hook.install();
    decal_geometry_update_hook.install();
    decal_pos_update_hook.install();
    decal_align_to_surface_hook.install();

    // Defer autosave while an edit operation is in progress to prevent teleporting
    autosave_defer_during_edit_injection.install();

    // Idle tick (memory guard, headless bake, Terrain Tools) and level load/save bracketing
    CEditorApp_OnIdle_hook.install();
    CDedDoc_LoadSaveLevel_hook.install();

    // Open the color picker on the current color instead of black
    CColorDialog_ct_seed_current_color.install();

    // Replace the stock ChooseColor dialog with the Alpine color picker at every editor color site
    CColorDialog_DoModal_hook.install();

    // Replace the stock common file dialogs with the modern shell ones
    ApplyFileDialogPatches();

    // Headless "-bake <in.rfl> -bakeout <out.rfl>" lighting bake
    ApplyHeadlessBakePatches();

    return 1; // success
}

extern "C" void subhook_unk_opcode_handler(uint8_t* opcode)
{
    xlog::error("SubHook unknown opcode 0x{:x} at {}", *opcode, static_cast<void*>(opcode));
}

BOOL WINAPI DllMain(HINSTANCE instance, [[maybe_unused]] DWORD reason, [[maybe_unused]] LPVOID reserved)
{
    g_module = (HMODULE)instance;
    DisableThreadLibraryCalls(instance);
    return TRUE;
}
