#include <windows.h>
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <format>
#include <optional>
#include <vector>
#include <xlog/xlog.h>
#include <common/alpine_reflection_probe.h>
#include <common/rfl_chunk_reader.h>
#include "reflection_probe.h"
#include "alpine_obj.h"
#include "alpine_spinner.h"
#include "level.h"
#include "resources.h"
#include "vtypes.h"

extern "C" IMAGE_DOS_HEADER __ImageBase;

namespace arp = alpine_reflection_probe;

// The size spinners step and clamp as RED's own size fields do.
static constexpr float dim_step = 0.02f;
static constexpr float dim_max = 999.0f;
static constexpr float icon_size = 1.0f;

static std::vector<DedReflectionProbe*> g_reflection_probe_clipboard;
static std::vector<DedReflectionProbe*> g_selected_probes;
static int g_icon_handle = -1;

namespace
{

// While the properties dialog is open, the selected probes draw with the size being edited.
struct DimsPreview
{
    bool active = false;
    std::optional<float> width, height, depth;
};

} // namespace

static DimsPreview g_dims_preview;

static DedReflectionProbe* new_reflection_probe()
{
    auto* probe = new DedReflectionProbe();
    memset(static_cast<DedObject*>(probe), 0, sizeof(DedObject));
    probe->vtbl = reinterpret_cast<void*>(ded_object_vtbl_addr);
    probe->type = DedObjectType::DED_REFLECTION_PROBE;
    probe->orient = identity_orient;
    return probe;
}

static void add_to_level(CDedLevel& level, DedReflectionProbe* probe)
{
    level.GetAlpineLevelProperties().reflection_probe_objects.push_back(probe);
    level.master_objects.add(static_cast<DedObject*>(probe));
}

// ─── Properties Dialog ──────────────────────────────────────────────────────

static std::optional<float> field_dim(HWND hdlg, int idc, float shown)
{
    const std::optional<float> value = alpine_dlg_get_finite_float_field(hdlg, idc, shown);
    return value ? std::optional{arp::sanitize_dim(*value, shown)} : std::nullopt;
}

// The preview shows what OK would store.
static void capture_dims_preview(HWND hdlg)
{
    const DedReflectionProbe* first = g_selected_probes[0];
    g_dims_preview.width = field_dim(hdlg, IDC_REFLECTION_PROBE_WIDTH, first->width);
    g_dims_preview.height = field_dim(hdlg, IDC_REFLECTION_PROBE_HEIGHT, first->height);
    g_dims_preview.depth = field_dim(hdlg, IDC_REFLECTION_PROBE_DEPTH, first->depth);
}

static INT_PTR CALLBACK ReflectionProbeDialogProc(HWND hdlg, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_INITDIALOG: {
        if (g_selected_probes.empty()) {
            EndDialog(hdlg, IDCANCEL);
            return TRUE;
        }
        const DedReflectionProbe* probe = g_selected_probes[0];

        SetDlgItemTextA(hdlg, IDC_REFLECTION_PROBE_SCRIPT_NAME, probe->script_name.c_str());
        alpine_dlg_set_float_field_exact(hdlg, IDC_REFLECTION_PROBE_WIDTH, probe->width);
        alpine_dlg_set_float_field_exact(hdlg, IDC_REFLECTION_PROBE_HEIGHT, probe->height);
        alpine_dlg_set_float_field_exact(hdlg, IDC_REFLECTION_PROBE_DEPTH, probe->depth);
        alpine_spinner_init(hdlg, IDC_REFLECTION_PROBE_WIDTH, IDC_REFLECTION_PROBE_WIDTH_SPIN, dim_step, arp::min_dim,
                            dim_max, 2);
        alpine_spinner_init(hdlg, IDC_REFLECTION_PROBE_HEIGHT, IDC_REFLECTION_PROBE_HEIGHT_SPIN, dim_step,
                            arp::min_dim, dim_max, 2);
        alpine_spinner_init(hdlg, IDC_REFLECTION_PROBE_DEPTH, IDC_REFLECTION_PROBE_DEPTH_SPIN, dim_step, arp::min_dim,
                            dim_max, 2);
        CheckDlgButton(hdlg, IDC_REFLECTION_PROBE_ALWAYS_SHOW_RANGE,
                       probe->always_show_range ? BST_CHECKED : BST_UNCHECKED);

        capture_dims_preview(hdlg);
        g_dims_preview.active = true;
        return TRUE;
    }
    case WM_COMMAND:
        switch (LOWORD(wp)) {
        case IDC_REFLECTION_PROBE_WIDTH:
        case IDC_REFLECTION_PROBE_HEIGHT:
        case IDC_REFLECTION_PROBE_DEPTH:
            if (HIWORD(wp) == EN_CHANGE && g_dims_preview.active) {
                capture_dims_preview(hdlg);
                redraw_all_viewports();
            }
            break;
        case IDOK: {
            char script_name[256] = {};
            GetDlgItemTextA(hdlg, IDC_REFLECTION_PROBE_SCRIPT_NAME, script_name, sizeof(script_name));
            capture_dims_preview(hdlg);
            const bool always_show_range =
                IsDlgButtonChecked(hdlg, IDC_REFLECTION_PROBE_ALWAYS_SHOW_RANGE) == BST_CHECKED;

            // Every other field bulk-applies, but the script name is the probe's identity.
            const bool single = g_selected_probes.size() == 1;
            for (auto* p : g_selected_probes) {
                if (single) {
                    p->script_name.assign_0(script_name);
                }
                p->width = g_dims_preview.width.value_or(p->width);
                p->height = g_dims_preview.height.value_or(p->height);
                p->depth = g_dims_preview.depth.value_or(p->depth);
                p->always_show_range = always_show_range;
            }
            EndDialog(hdlg, IDOK);
            return TRUE;
        }
        case IDCANCEL:
            EndDialog(hdlg, IDCANCEL);
            return TRUE;
        }
        break;
    case WM_NOTIFY:
        if (alpine_spinner_handle_notify(hdlg, lp)) return TRUE;
        break;
    }
    return FALSE;
}

void ShowReflectionProbePropertiesDialog(CDedLevel* level)
{
    auto& sel = level->selection;
    g_selected_probes.clear();
    for (int i = 0; i < sel.get_size(); i++) {
        DedObject* obj = sel[i];
        if (obj && obj->type == DedObjectType::DED_REFLECTION_PROBE) {
            g_selected_probes.push_back(static_cast<DedReflectionProbe*>(obj));
        }
    }
    if (!g_selected_probes.empty()) {
        DialogBoxParam(reinterpret_cast<HINSTANCE>(&__ImageBase),
            MAKEINTRESOURCE(IDD_ALPINE_REFLECTION_PROBE_PROPERTIES), GetActiveWindow(), ReflectionProbeDialogProc, 0);
        g_dims_preview = {};
    }
    g_selected_probes.clear();
}

// ─── Cleanup ─────────────────────────────────────────────────────────────────

void DestroyDedReflectionProbe(DedReflectionProbe* probe)
{
    if (!probe) return;
    probe->class_mesh_filename.free();
    probe->script_name.free();
    probe->class_name.free();
    delete probe;
}

// ─── Serialization ──────────────────────────────────────────────────────────

// Reflection Probe chunk (id 0x0AFBAE12, RFL 307+): u32 count, then alpine_reflection_probe::write_record each.
void reflection_probe_serialize_chunk(CDedLevel& level, rf::File& file)
{
    auto& probes = level.GetAlpineLevelProperties().reflection_probe_objects;
    if (probes.empty()) return;

    auto start_pos = level.BeginRflSection(file, alpine_reflection_probe_chunk_id);

    const auto count = static_cast<uint32_t>(std::min<std::size_t>(probes.size(), arp::max_probes));
    if (probes.size() > count) {
        editor_report(EditorReportLevel::warn, "ReflectionProbe",
                      std::format("Only the first {} of {} reflection probes were saved.", count, probes.size()),
                      true);
    }
    file.write<uint32_t>(count);

    for (uint32_t i = 0; i < count; i++) {
        const DedReflectionProbe& probe = *probes[i];
        arp::Record rec;
        rec.uid = probe.uid;
        rec.pos[0] = probe.pos.x;
        rec.pos[1] = probe.pos.y;
        rec.pos[2] = probe.pos.z;
        const Vector3* axes[] = {&probe.orient.rvec, &probe.orient.uvec, &probe.orient.fvec};
        for (int a = 0; a < 3; a++) {
            rec.orient[a * 3] = axes[a]->x;
            rec.orient[a * 3 + 1] = axes[a]->y;
            rec.orient[a * 3 + 2] = axes[a]->z;
        }
        rec.script_name = probe.script_name.c_str();
        rec.width = probe.width;
        rec.height = probe.height;
        rec.depth = probe.depth;
        rec.flags = probe.always_show_range ? arp::flag_always_show_range : 0;
        arp::write_record(file, rec);
    }

    level.EndRflSection(file, start_pos);
}

void reflection_probe_deserialize_chunk(CDedLevel& level, rf::File& file, std::size_t chunk_len)
{
    std::size_t remaining = chunk_len;

    rf::File::ChunkGuard chunk_guard{file, remaining};
    RflChunkReader<rf::File> reader{file, remaining};

    uint32_t loaded = 0;
    const bool complete = arp::read_records(reader, [&](const arp::Record& rec) {
        auto* probe = new_reflection_probe();
        probe->uid = rec.uid;
        probe->pos = {rec.pos[0], rec.pos[1], rec.pos[2]};
        probe->orient.rvec = {rec.orient[0], rec.orient[1], rec.orient[2]};
        probe->orient.uvec = {rec.orient[3], rec.orient[4], rec.orient[5]};
        probe->orient.fvec = {rec.orient[6], rec.orient[7], rec.orient[8]};
        probe->script_name.assign_0(rec.script_name.c_str());
        probe->width = rec.width;
        probe->height = rec.height;
        probe->depth = rec.depth;
        probe->always_show_range = (rec.flags & arp::flag_always_show_range) != 0;
        add_to_level(level, probe);
        loaded++;
    });
    if (!complete) {
        editor_report(EditorReportLevel::warn, "ReflectionProbe",
                      std::format("Reflection probes loaded: {}. The others are damaged or over the limit of {}.",
                                  loaded, arp::max_probes),
                      true);
    }

    xlog::info("[ReflectionProbe] Loaded {} reflection probe object(s)", loaded);
}

// ─── Object Lifecycle ───────────────────────────────────────────────────────

void PlaceNewReflectionProbeObject()
{
    auto* level = CDedLevel::Get();
    if (!level) return;

    auto* probe = new_reflection_probe();
    probe->script_name.assign_0("Reflection Probe");
    editor_new_object_pose(probe->pos, probe->orient);
    probe->uid = generate_uid();
    add_to_level(*level, probe);

    level->clear_selection();
    level->add_to_selection(static_cast<DedObject*>(probe));
    level->update_console_display();
}

DedReflectionProbe* CloneReflectionProbeObject(DedReflectionProbe* source, bool add_to_level_now)
{
    if (!source) return nullptr;

    auto* probe = new_reflection_probe();
    probe->pos = source->pos;
    probe->orient = source->orient;
    probe->script_name.assign_0(source->script_name.c_str());
    probe->width = source->width;
    probe->height = source->height;
    probe->depth = source->depth;
    probe->always_show_range = source->always_show_range;
    probe->uid = generate_uid();

    if (add_to_level_now) {
        if (auto* level = CDedLevel::Get()) {
            add_to_level(*level, probe);
        }
    }
    return probe;
}

// ─── Rendering ──────────────────────────────────────────────────────────────

void reflection_probe_render(CDedLevel* level)
{
    auto& probes = level->GetAlpineLevelProperties().reflection_probe_objects;
    if (probes.empty()) return;

    if (g_icon_handle < 0) {
        g_icon_handle = bm_load("Icon_AFProbe.tga", -1, 1);
    }

    const uint32_t mode = editor_line_mode();
    for (auto* probe : probes) {
        if (probe->hidden_in_editor) continue;

        const bool selected = is_object_selected(level, probe);
        const int r = selected ? 0xff : 0x78;
        const int g = selected ? 0x00 : 0xdc;
        const int b = selected ? 0x00 : 0xc8;

        if (selected || probe->always_show_range) {
            set_draw_color(r, g, b, 0xff);
            Vector3 dims{probe->width, probe->height, probe->depth};
            if (g_dims_preview.active
                && std::find(g_selected_probes.begin(), g_selected_probes.end(), probe) != g_selected_probes.end()) {
                dims.x = g_dims_preview.width.value_or(dims.x);
                dims.y = g_dims_preview.height.value_or(dims.y);
                dims.z = g_dims_preview.depth.value_or(dims.z);
            }
            draw_wireframe_box_3d(&probe->pos, &probe->orient, &dims, mode);
        }

        set_draw_color(r, g, b, 0xff);
        if (g_icon_handle >= 0) {
            gr_set_bitmap(g_icon_handle, -1);
        }
        gr_render_billboard(&probe->pos, 0, icon_size, rf::gr::bitmap_3d_mode_no_z);
    }
}

void reflection_probe_pick(CDedLevel* level, int param1, int param2)
{
    for (auto* probe : level->GetAlpineLevelProperties().reflection_probe_objects) {
        if (probe->hidden_in_editor) continue;
        if (level->hit_test_point(param1, param2, &probe->pos)) {
            level->select_object(static_cast<DedObject*>(probe));
        }
    }
}

DedReflectionProbe* reflection_probe_click_pick(CDedLevel* level, float click_x, float click_y)
{
    return alpine_click_pick_point(level->GetAlpineLevelProperties().reflection_probe_objects, click_x, click_y,
                                   alpine_click_pick_radius_sq);
}

void reflection_probe_tree_populate(EditorTreeCtrl* tree, int master_groups, CDedLevel* level)
{
    auto& probes = level->GetAlpineLevelProperties().reflection_probe_objects;

    char buf[64];
    std::snprintf(buf, sizeof(buf), "Reflection Probes (%d)", static_cast<int>(probes.size()));
    int parent = tree->insert_item(buf, master_groups, 0xffff0002);

    for (auto* probe : probes) {
        const char* name = probe->script_name.c_str();
        if (!name || name[0] == '\0') {
            name = "(unnamed reflection probe)";
        }
        int child = tree->insert_item(name, parent, 0xffff0002);
        tree->set_item_data(child, probe->uid);
    }
}

void reflection_probe_tree_add_object_type(EditorTreeCtrl* tree)
{
    tree->insert_item("Reflection Probe", 0xffff0000, 0xffff0002);
}

// ─── Clipboard / Delete ─────────────────────────────────────────────────────

bool reflection_probe_copy_object(DedObject* source)
{
    if (!source || source->type != DedObjectType::DED_REFLECTION_PROBE) return false;
    auto* staged = CloneReflectionProbeObject(static_cast<DedReflectionProbe*>(source), false);
    if (!staged) return false;
    g_reflection_probe_clipboard.push_back(staged);
    return true;
}

void reflection_probe_paste_objects(CDedLevel* level)
{
    for (auto* staged : g_reflection_probe_clipboard) {
        if (auto* clone = CloneReflectionProbeObject(staged, true)) {
            level->add_to_selection(static_cast<DedObject*>(clone));
        }
    }
}

void reflection_probe_swap_clipboard(std::vector<DedReflectionProbe*>& other)
{
    g_reflection_probe_clipboard.swap(other);
}

void reflection_probe_clear_clipboard()
{
    for (auto* probe : g_reflection_probe_clipboard) {
        DestroyDedReflectionProbe(probe);
    }
    g_reflection_probe_clipboard.clear();
}

void reflection_probe_handle_delete_or_cut(DedObject* obj)
{
    if (!obj || obj->type != DedObjectType::DED_REFLECTION_PROBE) return;
    auto* level = CDedLevel::Get();
    if (!level) return;

    auto& probes = level->GetAlpineLevelProperties().reflection_probe_objects;
    auto it = std::find(probes.begin(), probes.end(), static_cast<DedReflectionProbe*>(obj));
    if (it != probes.end()) {
        probes.erase(it);
    }
}

void reflection_probe_ensure_uid(int& uid)
{
    auto* level = CDedLevel::Get();
    if (!level) return;
    alpine_ensure_uid(level->GetAlpineLevelProperties().reflection_probe_objects, uid);
}
