#include <windows.h>
#include <windowsx.h>
#include <commctrl.h>
#include <cstdint>
#include <cstring>
#include <algorithm>
#include <array>
#include <map>
#include <new>
#include <set>
#include <unordered_set>
#include <vector>
#include <string>
#include <xlog/xlog.h>
#include <common/alpine_mesh_scale.h>
#include <common/scope_guard.h>
#include <common/utils/string-utils.h>
#include <common/version/version.h>
#include <patch_common/CallHook.h>
#include <patch_common/CodeInjection.h>
#include <patch_common/FunHook.h>
#include <patch_common/AsmWriter.h>
#include "alpine_obj.h"
#include "brush_import.h"
#include "mesh.h"
#include "note.h"
#include "corona.h"
#include "bag.h"
#include "weather_region.h"
#include "vehicle_factory.h"
#include "projection_camera.h"
#include "rope_emitter.h"
#include "terrain.h"
#include "dir_light.h"
#include "waypoint_helper.h"
#include "ambience_region.h"
#include "reflection_probe.h"
#include "terrain_preview.h"
#include "event.h"
#include "placement_panel.h"
#include "mfc_types.h"
#include "level.h"
#include "vtypes.h"
#include "resources.h"
#include "brush_preview.h"
#include "graphics/editor_gr.h"
#include "mover_path.h"
#include "liquid_emission.h"
#include "tbl.h"

// ─── Utilities ──────────────────────────────────────────────────────────────

// Remove a specific object from a VArray selection
static void remove_from_selection(VArray<DedObject*>& sel, DedObject* obj)
{
    for (int i = 0; i < sel.size; i++) {
        if (sel.data_ptr[i] == obj) {
            for (int j = i; j < sel.size - 1; j++) {
                sel.data_ptr[j] = sel.data_ptr[j + 1];
            }
            sel.size--;
            return;
        }
    }
}

// ─── Copy/Paste Link Snapshot ───────────────────────────────────────────────
// snapshot all link relationships at copy time, then after paste creates
// all new objects (stock + alpine), add any links the stock paste missed.

struct CopyLinkEntry {
    int original_uid;
    std::vector<int> original_links;
};

// Separate lists matching clipboard paste order (stock first, then mesh, note, corona, bag)
static std::vector<CopyLinkEntry> g_copy_stock_entries;
static std::vector<CopyLinkEntry> g_copy_mesh_entries;
static std::vector<CopyLinkEntry> g_copy_note_entries;
static std::vector<CopyLinkEntry> g_copy_corona_entries;
static std::vector<CopyLinkEntry> g_copy_bag_entries;
static std::vector<CopyLinkEntry> g_copy_weather_region_entries;
static std::vector<CopyLinkEntry> g_copy_vehicle_factory_entries;
static std::vector<CopyLinkEntry> g_copy_projection_camera_entries;
static std::vector<CopyLinkEntry> g_copy_rope_emitter_entries;
static std::vector<CopyLinkEntry> g_copy_terrain_entries;
static std::vector<CopyLinkEntry> g_copy_directional_light_entries;
static std::vector<CopyLinkEntry> g_copy_waypoint_helper_entries;
static std::vector<CopyLinkEntry> g_copy_ambience_region_entries;
static std::vector<CopyLinkEntry> g_copy_reflection_probe_entries;

// Set of all UIDs that were part of the copied selection (for filtering external links)
static std::set<int> g_copy_all_uids;

// Every per-type snapshot list, in paste order
constexpr int copy_link_list_count = 14;
static std::array<std::vector<CopyLinkEntry>*, copy_link_list_count> copy_link_lists()
{
    return {&g_copy_stock_entries,           &g_copy_mesh_entries,          &g_copy_note_entries,
            &g_copy_corona_entries,          &g_copy_bag_entries,           &g_copy_weather_region_entries,
            &g_copy_vehicle_factory_entries, &g_copy_projection_camera_entries, &g_copy_rope_emitter_entries,
            &g_copy_terrain_entries,         &g_copy_directional_light_entries, &g_copy_waypoint_helper_entries,
            &g_copy_ambience_region_entries, &g_copy_reflection_probe_entries};
}

static void alpine_clear_clipboards()
{
    mesh_clear_clipboard();
    note_clear_clipboard();
    corona_clear_clipboard();
    bag_clear_clipboard();
    weather_region_clear_clipboard();
    vehicle_factory_clear_clipboard();
    projection_camera_clear_clipboard();
    rope_emitter_clear_clipboard();
    terrain_clear_clipboard();
    directional_light_clear_clipboard();
    waypoint_helper_clear_clipboard();
    ambience_region_clear_clipboard();
    reflection_probe_clear_clipboard();
}

static bool is_alpine_type(DedObjectType type)
{
    return type == DedObjectType::DED_MESH ||
           type == DedObjectType::DED_NOTE ||
           type == DedObjectType::DED_CORONA ||
           type == DedObjectType::DED_BAG ||
           type == DedObjectType::DED_WEATHER_REGION ||
           type == DedObjectType::DED_VEHICLE_FACTORY ||
           type == DedObjectType::DED_PROJECTION_CAMERA ||
           type == DedObjectType::DED_ROPE_EMITTER ||
           type == DedObjectType::DED_TERRAIN ||
           type == DedObjectType::DED_DIRECTIONAL_LIGHT ||
           type == DedObjectType::DED_WAYPOINT_HELPER ||
           type == DedObjectType::DED_AMBIENCE_REGION ||
           type == DedObjectType::DED_REFLECTION_PROBE;
}

// -1 means unset and is never remapped.
static bool remap_uid(int& uid, const std::map<int, int>& uid_map)
{
    if (uid == -1)
        return false;
    auto it = uid_map.find(uid);
    if (it == uid_map.end())
        return false;
    uid = it->second;
    return true;
}

// Event fields holding an object UID need to be remapped when UIDs are renumbered.
static int remap_event_uid_fields(DedObject* const* objects, int count,
                                  const std::map<int, int>& uid_map)
{
    std::set<int> new_trigger_uids;
    for (int i = 0; i < count; i++) {
        if (objects[i] && objects[i]->type == DedObjectType::DED_TRIGGER)
            new_trigger_uids.insert(objects[i]->uid);
    }

    int remapped = 0;
    auto remap = [&](int& uid, bool trigger_only) {
        int mapped = uid;
        if (remap_uid(mapped, uid_map) && (!trigger_only || new_trigger_uids.count(mapped))) {
            uid = mapped;
            remapped++;
        }
    };
    for (int i = 0; i < count; i++) {
        if (!objects[i] || objects[i]->type != DedObjectType::DED_EVENT)
            continue;
        auto* event = static_cast<DedEvent*>(objects[i]);
        switch (int_to_af_ded_event(event->event_type)) {
            case AlpineDedEventID::Inside_Gate:
                remap(event->int1, true);
                break;
            case AlpineDedEventID::Clone_Entity:
            case AlpineDedEventID::Add_Link:
            case AlpineDedEventID::Valid_Gate:
            case AlpineDedEventID::Owner_Gate:
                remap(event->int1, false);
                break;
            case AlpineDedEventID::Set_Skybox:
                remap(event->int2, false);
                break;
            default:
                break;
        }
    }
    return remapped;
}

// Capture link snapshot from the current selection before copy processes it.
// Called at the start of the copy function, when the selection still contains
// the original objects with their original links.
static void capture_copy_link_snapshot()
{
    for (auto* list : copy_link_lists()) {
        list->clear();
    }
    g_copy_all_uids.clear();

    auto* level = CDedLevel::Get();
    if (!level) return;

    auto& sel = level->selection;

    // First pass: collect all UIDs in the selection
    for (int i = 0; i < sel.size; i++) {
        auto* obj = sel.data_ptr[i];
        if (!obj) continue;
        if (obj->type == DedObjectType::DED_KEYFRAME) continue;
        if (obj->type == DedObjectType::DED_SUN_ARROW) continue;
        g_copy_all_uids.insert(obj->uid);
    }

    // Second pass: save link entries, categorized by type, in selection order
    for (int i = 0; i < sel.size; i++) {
        auto* obj = sel.data_ptr[i];
        if (!obj) continue;
        if (obj->type == DedObjectType::DED_KEYFRAME) continue;
        if (obj->type == DedObjectType::DED_SUN_ARROW) continue;

        CopyLinkEntry entry;
        entry.original_uid = obj->uid;
        for (int j = 0; j < obj->links.size; j++) {
            int link_uid = obj->links.data_ptr[j];
            // Only keep links to other objects in the selection
            if (g_copy_all_uids.count(link_uid))
                entry.original_links.push_back(link_uid);
        }

        switch (obj->type) {
            case DedObjectType::DED_MESH:
                g_copy_mesh_entries.push_back(std::move(entry));
                break;
            case DedObjectType::DED_NOTE:
                g_copy_note_entries.push_back(std::move(entry));
                break;
            case DedObjectType::DED_CORONA:
                g_copy_corona_entries.push_back(std::move(entry));
                break;
            case DedObjectType::DED_BAG:
                g_copy_bag_entries.push_back(std::move(entry));
                break;
            case DedObjectType::DED_WEATHER_REGION:
                g_copy_weather_region_entries.push_back(std::move(entry));
                break;
            case DedObjectType::DED_VEHICLE_FACTORY:
                g_copy_vehicle_factory_entries.push_back(std::move(entry));
                break;
            case DedObjectType::DED_PROJECTION_CAMERA:
                g_copy_projection_camera_entries.push_back(std::move(entry));
                break;
            case DedObjectType::DED_ROPE_EMITTER:
                g_copy_rope_emitter_entries.push_back(std::move(entry));
                break;
            case DedObjectType::DED_TERRAIN:
                g_copy_terrain_entries.push_back(std::move(entry));
                break;
            case DedObjectType::DED_DIRECTIONAL_LIGHT:
                g_copy_directional_light_entries.push_back(std::move(entry));
                break;
            case DedObjectType::DED_WAYPOINT_HELPER:
                g_copy_waypoint_helper_entries.push_back(std::move(entry));
                break;
            case DedObjectType::DED_AMBIENCE_REGION:
                g_copy_ambience_region_entries.push_back(std::move(entry));
                break;
            case DedObjectType::DED_REFLECTION_PROBE:
                g_copy_reflection_probe_entries.push_back(std::move(entry));
                break;
            default:
                g_copy_stock_entries.push_back(std::move(entry));
                break;
        }
    }
}

// After paste creates all new objects, add any links that the stock paste missed.
// Stock paste handles stock→stock links. This adds:
//   - stock→alpine links
//   - alpine→stock links
//   - alpine→alpine links
//   - event UID fields (remap_event_uid_fields) and bolt emitter targets, which stock paste never
//     touches
static void fix_paste_links(CDedLevel* level, int stock_count, int mesh_count,
                            int note_count, int corona_count, int bag_count,
                            int weather_region_count, int vehicle_factory_count,
                            int projection_camera_count, int rope_emitter_count, int terrain_count,
                            int directional_light_count, int waypoint_helper_count, int ambience_region_count,
                            int reflection_probe_count)
{
    // Verify counts match the snapshot (mismatch means the clipboard state diverged).
    // This is the safety guard for the selection-ordering assumption: if anything is
    // out of sync, we bail rather than risk mapping links to the wrong objects.
    if (stock_count != static_cast<int>(g_copy_stock_entries.size()) ||
        mesh_count != static_cast<int>(g_copy_mesh_entries.size()) ||
        note_count != static_cast<int>(g_copy_note_entries.size()) ||
        corona_count != static_cast<int>(g_copy_corona_entries.size()) ||
        bag_count != static_cast<int>(g_copy_bag_entries.size()) ||
        weather_region_count != static_cast<int>(g_copy_weather_region_entries.size()) ||
        vehicle_factory_count != static_cast<int>(g_copy_vehicle_factory_entries.size()) ||
        projection_camera_count != static_cast<int>(g_copy_projection_camera_entries.size()) ||
        rope_emitter_count != static_cast<int>(g_copy_rope_emitter_entries.size()) ||
        terrain_count != static_cast<int>(g_copy_terrain_entries.size()) ||
        directional_light_count != static_cast<int>(g_copy_directional_light_entries.size()) ||
        waypoint_helper_count != static_cast<int>(g_copy_waypoint_helper_entries.size()) ||
        ambience_region_count != static_cast<int>(g_copy_ambience_region_entries.size()) ||
        reflection_probe_count != static_cast<int>(g_copy_reflection_probe_entries.size())) {
        xlog::warn("[AlpineObj] Paste link fixup skipped: count mismatch "
            "(stock {}/{}, mesh {}/{}, note {}/{}, corona {}/{}, bag {}/{}, weather region {}/{}, "
            "vehicle factory {}/{}, projection camera {}/{}, rope emitter {}/{}, terrain {}/{}, "
            "directional light {}/{}, waypoint helper {}/{}, ambience region {}/{}, reflection probe {}/{})",
            stock_count, g_copy_stock_entries.size(),
            mesh_count, g_copy_mesh_entries.size(),
            note_count, g_copy_note_entries.size(),
            corona_count, g_copy_corona_entries.size(),
            bag_count, g_copy_bag_entries.size(),
            weather_region_count, g_copy_weather_region_entries.size(),
            vehicle_factory_count, g_copy_vehicle_factory_entries.size(),
            projection_camera_count, g_copy_projection_camera_entries.size(),
            rope_emitter_count, g_copy_rope_emitter_entries.size(),
            terrain_count, g_copy_terrain_entries.size(),
            directional_light_count, g_copy_directional_light_entries.size(),
            waypoint_helper_count, g_copy_waypoint_helper_entries.size(),
            ambience_region_count, g_copy_ambience_region_entries.size(),
            reflection_probe_count, g_copy_reflection_probe_entries.size());
        return;
    }

    bool has_alpine = (mesh_count + note_count + corona_count + bag_count + weather_region_count
        + vehicle_factory_count + projection_camera_count + rope_emitter_count + terrain_count
        + directional_light_count + waypoint_helper_count + ambience_region_count + reflection_probe_count) > 0;

    auto& sel = level->selection;
    int total = stock_count + mesh_count + note_count + corona_count + bag_count + weather_region_count
        + vehicle_factory_count + projection_camera_count + rope_emitter_count + terrain_count
        + directional_light_count + waypoint_helper_count + ambience_region_count + reflection_probe_count;
    if (sel.size < total) return;

    // Build old_uid → new_uid mapping from all entry lists.
    // Selection order after paste: stock objects first, then meshes, notes, coronas, bags,
    // weather regions, vehicle factories, projection cameras, rope emitters, terrains, directional lights,
    // waypoint helpers, ambience regions, reflection probes.
    std::map<int, int> uid_map;
    int idx = 0;
    for (int i = 0; i < stock_count; i++, idx++)
        uid_map[g_copy_stock_entries[i].original_uid] = sel.data_ptr[idx]->uid;
    for (int i = 0; i < mesh_count; i++, idx++)
        uid_map[g_copy_mesh_entries[i].original_uid] = sel.data_ptr[idx]->uid;
    for (int i = 0; i < note_count; i++, idx++)
        uid_map[g_copy_note_entries[i].original_uid] = sel.data_ptr[idx]->uid;
    for (int i = 0; i < corona_count; i++, idx++)
        uid_map[g_copy_corona_entries[i].original_uid] = sel.data_ptr[idx]->uid;
    for (int i = 0; i < bag_count; i++, idx++)
        uid_map[g_copy_bag_entries[i].original_uid] = sel.data_ptr[idx]->uid;
    for (int i = 0; i < weather_region_count; i++, idx++)
        uid_map[g_copy_weather_region_entries[i].original_uid] = sel.data_ptr[idx]->uid;
    for (int i = 0; i < vehicle_factory_count; i++, idx++)
        uid_map[g_copy_vehicle_factory_entries[i].original_uid] = sel.data_ptr[idx]->uid;
    for (int i = 0; i < projection_camera_count; i++, idx++)
        uid_map[g_copy_projection_camera_entries[i].original_uid] = sel.data_ptr[idx]->uid;
    const int rope_sel_start = idx;
    for (int i = 0; i < rope_emitter_count; i++, idx++)
        uid_map[g_copy_rope_emitter_entries[i].original_uid] = sel.data_ptr[idx]->uid;
    for (int i = 0; i < terrain_count; i++, idx++)
        uid_map[g_copy_terrain_entries[i].original_uid] = sel.data_ptr[idx]->uid;
    for (int i = 0; i < directional_light_count; i++, idx++)
        uid_map[g_copy_directional_light_entries[i].original_uid] = sel.data_ptr[idx]->uid;
    for (int i = 0; i < waypoint_helper_count; i++, idx++)
        uid_map[g_copy_waypoint_helper_entries[i].original_uid] = sel.data_ptr[idx]->uid;
    for (int i = 0; i < ambience_region_count; i++, idx++)
        uid_map[g_copy_ambience_region_entries[i].original_uid] = sel.data_ptr[idx]->uid;
    for (int i = 0; i < reflection_probe_count; i++, idx++)
        uid_map[g_copy_reflection_probe_entries[i].original_uid] = sel.data_ptr[idx]->uid;

    // An event UID field follows its referent only when that was pasted too; otherwise it keeps
    // naming the original, like a link to an object outside the copy.
    remap_event_uid_fields(sel.data_ptr, stock_count, uid_map);

    // Stock paste copies a bolt's target unchanged. Adding the clone already synced its viewport bolt,
    // so only a retargeted one needs another sync.
    for (int i = 0; i < stock_count; i++) {
        DedObject* obj = sel.data_ptr[i];
        if (!obj || obj->type != DedObjectType::DED_BOLT_EMITTER)
            continue;
        auto* bolt = static_cast<DedBoltEmitter*>(obj);
        if (remap_uid(bolt->target_uid, uid_map))
            bolt->sync_preview();
    }

    // Stock paste already handled stock->stock links
    if (!has_alpine) return;

    // Apply links from the snapshot to each pasted object
    auto apply_links = [&](const std::vector<CopyLinkEntry>& entries, int count, int& sel_idx) {
        for (int i = 0; i < count; i++, sel_idx++) {
            auto* obj = sel.data_ptr[sel_idx];
            const auto& entry = entries[i];

            for (int orig_link_uid : entry.original_links) {
                auto it = uid_map.find(orig_link_uid);
                if (it == uid_map.end()) continue;

                int new_link_uid = it->second;

                // Check if stock paste already added this link (stock→stock case)
                bool already_exists = false;
                for (int k = 0; k < obj->links.size; k++) {
                    if (obj->links.data_ptr[k] == new_link_uid) {
                        already_exists = true;
                        break;
                    }
                }
                if (!already_exists) {
                    obj->links.push_back(new_link_uid);
                }
            }
        }
    };

    idx = 0;
    apply_links(g_copy_stock_entries, stock_count, idx);
    apply_links(g_copy_mesh_entries, mesh_count, idx);
    apply_links(g_copy_note_entries, note_count, idx);
    apply_links(g_copy_corona_entries, corona_count, idx);
    apply_links(g_copy_bag_entries, bag_count, idx);
    apply_links(g_copy_weather_region_entries, weather_region_count, idx);
    apply_links(g_copy_vehicle_factory_entries, vehicle_factory_count, idx);
    apply_links(g_copy_projection_camera_entries, projection_camera_count, idx);
    apply_links(g_copy_rope_emitter_entries, rope_emitter_count, idx);
    apply_links(g_copy_terrain_entries, terrain_count, idx);
    apply_links(g_copy_directional_light_entries, directional_light_count, idx);
    apply_links(g_copy_waypoint_helper_entries, waypoint_helper_count, idx);
    apply_links(g_copy_ambience_region_entries, ambience_region_count, idx);
    apply_links(g_copy_reflection_probe_entries, reflection_probe_count, idx);

    // A rope's far anchor is a UID reference outside the links array, so it needs the same
    // translation. Pasting a rope without its target leaves the reference pointing at the
    // original object, which is how the stock bolt emitter behaves.
    for (int i = 0; i < rope_emitter_count; i++) {
        DedObject* obj = sel.data_ptr[rope_sel_start + i];
        if (!obj || obj->type != DedObjectType::DED_ROPE_EMITTER) continue;
        remap_uid(static_cast<DedRopeEmitter*>(obj)->target_uid, uid_map);
    }

    xlog::trace("[AlpineObj] Fixed paste links for {} stock + {} mesh + {} note + {} corona + {} bag "
        "+ {} weather region + {} vehicle factory + {} projection camera + {} rope emitter + {} terrain "
        "+ {} directional light + {} waypoint helper + {} ambience region + {} reflection probe objects",
        stock_count, mesh_count, note_count, corona_count, bag_count, weather_region_count,
        vehicle_factory_count, projection_camera_count, rope_emitter_count, terrain_count,
        directional_light_count, waypoint_helper_count, ambience_region_count, reflection_probe_count);
}

// ─── UID Generation ─────────────────────────────────────────────────────────

// Hook stock UID generator so it also considers Alpine object UIDs.
// Stock generate_uid scans brushes/objects for max UID and returns max+1,
// but doesn't know about Alpine objects.
FunHook<int()> alpine_generate_uid_hook{
    0x00484230,
    []() {
        int uid = alpine_generate_uid_hook.call_target();
        auto* level = CDedLevel::Get();
        if (level) {
            mesh_ensure_uid(uid);
            note_ensure_uid(uid);
            corona_ensure_uid(uid);
            bag_ensure_uid(uid);
            weather_region_ensure_uid(uid);
            vehicle_factory_ensure_uid(uid);
            projection_camera_ensure_uid(uid);
            rope_emitter_ensure_uid(uid);
            terrain_ensure_uid(uid);
            directional_light_ensure_uid(uid);
            waypoint_helper_ensure_uid(uid);
            ambience_region_ensure_uid(uid);
            reflection_probe_ensure_uid(uid);
            mover_path_uid_generated(uid);
        }
        return uid;
    },
};

// ─── Properties Dialog Dispatch ──────────────────────────────────────────────

// Hook into object properties dialog dispatcher at the type switch point.
// At 0x0040200e: EAX = object type, ESI = CDedLevel*.
// For Alpine types, show the appropriate dialog and skip stock code.
CodeInjection alpine_properties_patch{
    0x0040200e,
    [](auto& regs) {
        if (regs.eax == static_cast<int>(DedObjectType::DED_NOTE)) {
            auto* level = reinterpret_cast<CDedLevel*>(static_cast<uintptr_t>(regs.esi));
            ShowNotePropertiesDialog(level);
            regs.eip = 0x00402293;
            return;
        }
        if (regs.eax == static_cast<int>(DedObjectType::DED_MESH)) {
            auto* level = reinterpret_cast<CDedLevel*>(static_cast<uintptr_t>(regs.esi));
            ShowMeshPropertiesForSelection(level);
            regs.eip = 0x00402293;
            return;
        }
        if (regs.eax == static_cast<int>(DedObjectType::DED_CORONA)) {
            auto* level = reinterpret_cast<CDedLevel*>(static_cast<uintptr_t>(regs.esi));
            ShowCoronaPropertiesDialog(level);
            regs.eip = 0x00402293;
            return;
        }
        if (regs.eax == static_cast<int>(DedObjectType::DED_BAG)) {
            // Bag has no editable properties — suppress stock dispatch.
            regs.eip = 0x00402293;
            return;
        }
        if (regs.eax == static_cast<int>(DedObjectType::DED_WEATHER_REGION)) {
            auto* level = reinterpret_cast<CDedLevel*>(static_cast<uintptr_t>(regs.esi));
            ShowWeatherRegionPropertiesDialog(level);
            regs.eip = 0x00402293;
            return;
        }
        if (regs.eax == static_cast<int>(DedObjectType::DED_VEHICLE_FACTORY)) {
            auto* level = reinterpret_cast<CDedLevel*>(static_cast<uintptr_t>(regs.esi));
            ShowVehicleFactoryPropertiesDialog(level);
            regs.eip = 0x00402293;
            return;
        }
        if (regs.eax == static_cast<int>(DedObjectType::DED_PROJECTION_CAMERA)) {
            // Every projection setting lives on the Display_Projection event linked to it.
            regs.eip = 0x00402293;
            return;
        }
        if (regs.eax == static_cast<int>(DedObjectType::DED_ROPE_EMITTER)) {
            auto* level = reinterpret_cast<CDedLevel*>(static_cast<uintptr_t>(regs.esi));
            ShowRopeEmitterPropertiesDialog(level);
            regs.eip = 0x00402293;
            return;
        }
        if (regs.eax == static_cast<int>(DedObjectType::DED_TERRAIN)) {
            auto* level = reinterpret_cast<CDedLevel*>(static_cast<uintptr_t>(regs.esi));
            ShowTerrainPropertiesDialog(level);
            regs.eip = 0x00402293;
            return;
        }
        if (regs.eax == static_cast<int>(DedObjectType::DED_DIRECTIONAL_LIGHT)) {
            auto* level = reinterpret_cast<CDedLevel*>(static_cast<uintptr_t>(regs.esi));
            ShowDirectionalLightPropertiesDialog(level);
            regs.eip = 0x00402293;
            return;
        }
        if (regs.eax == static_cast<int>(DedObjectType::DED_WAYPOINT_HELPER)) {
            auto* level = reinterpret_cast<CDedLevel*>(static_cast<uintptr_t>(regs.esi));
            ShowWaypointHelperPropertiesDialog(level);
            regs.eip = 0x00402293;
            return;
        }
        if (regs.eax == static_cast<int>(DedObjectType::DED_AMBIENCE_REGION)) {
            auto* level = reinterpret_cast<CDedLevel*>(static_cast<uintptr_t>(regs.esi));
            ShowAmbienceRegionPropertiesDialog(level);
            regs.eip = 0x00402293;
            return;
        }
        if (regs.eax == static_cast<int>(DedObjectType::DED_REFLECTION_PROBE)) {
            auto* level = reinterpret_cast<CDedLevel*>(static_cast<uintptr_t>(regs.esi));
            ShowReflectionProbePropertiesDialog(level);
            regs.eip = 0x00402293;
            return;
        }
        if (regs.eax == static_cast<int>(DedObjectType::DED_SUN_ARROW)) {
            auto* level = reinterpret_cast<CDedLevel*>(static_cast<uintptr_t>(regs.esi));
            level->show_level_properties_dialog();
            regs.eip = 0x00402293;
            return;
        }
    },
};

// ─── Tree View ──────────────────────────────────────────────────────────────

// Hook the tree view population function (FUN_00440590) to add Alpine object sections.
// Inject just before the finalization call FUN_00442250.
// At this point: ESI = tree control (this+0x5c), EDI = panel object.
CodeInjection alpine_tree_patch{
    0x00441c89,
    [](auto& regs) {
        auto* level = CDedLevel::Get();
        if (!level) return;

        auto* tree = reinterpret_cast<EditorTreeCtrl*>(static_cast<uintptr_t>(regs.esi));
        int master_groups = *reinterpret_cast<int*>(regs.edi + 0x98);

        mesh_tree_populate(tree, master_groups, level);
        note_tree_populate(tree, master_groups, level);
        corona_tree_populate(tree, master_groups, level);
        bag_tree_populate(tree, master_groups, level);
        weather_region_tree_populate(tree, master_groups, level);
        vehicle_factory_tree_populate(tree, master_groups, level);
        projection_camera_tree_populate(tree, master_groups, level);
        rope_emitter_tree_populate(tree, master_groups, level);
        terrain_tree_populate(tree, master_groups, level);
        directional_light_tree_populate(tree, master_groups, level);
        waypoint_helper_tree_populate(tree, master_groups, level);
        ambience_region_tree_populate(tree, master_groups, level);
        reflection_probe_tree_populate(tree, master_groups, level);
        tree->sort_children(master_groups);
    },
};

// ─── Object Picking ─────────────────────────────────────────────────────────

// Hook the object picking function FUN_0042ae80, just before it calls FUN_00423460
// (console display). This ensures Alpine objects are in the selection when the console
// display runs. At 0x0042aeea: EBX = CDedLevel*, stack has pick params.
CodeInjection alpine_pick_patch{
    0x0042aeea,
    [](auto& regs) {
        auto* level = reinterpret_cast<CDedLevel*>(static_cast<uintptr_t>(regs.ebx));
        if (!level) return;

        int param1 = *reinterpret_cast<int*>(regs.esp + 0x10);
        int param2 = *reinterpret_cast<int*>(regs.esp + 0x14);

        mesh_pick(level, param1, param2);
        note_pick(level, param1, param2);
        corona_pick(level, param1, param2);
        bag_pick(level, param1, param2);
        weather_region_pick(level, param1, param2);
        vehicle_factory_pick(level, param1, param2);
        projection_camera_pick(level, param1, param2);
        rope_emitter_pick(level, param1, param2);
        terrain_pick(level, param1, param2);
        directional_light_pick(level, param1, param2);
        waypoint_helper_pick(level, param1, param2);
        ambience_region_pick(level, param1, param2);
        reflection_probe_pick(level, param1, param2);
    },
};

// Hook the click-pick handler FUN_0042bd10 at the CALL to FUN_0042b880 (ray-pick).
// We call stock ray-pick ourselves, then check Alpine objects if nothing found.
CodeInjection alpine_click_pick_patch{
    0x0042bd1f,
    [](auto& regs) {
        auto* level = reinterpret_cast<CDedLevel*>(static_cast<uintptr_t>(regs.esi));
        if (!level) return;

        uintptr_t esp_val = static_cast<uintptr_t>(regs.esp);
        uintptr_t p1 = *reinterpret_cast<uintptr_t*>(esp_val);
        uintptr_t p2 = *reinterpret_cast<uintptr_t*>(esp_val + 0x04);

        // Call stock ray-pick ourselves
        void* picked = level->pick_object(p1, p2);

        if (!picked) {
            auto* click_ptr = reinterpret_cast<float*>(p1);
            float click_x = click_ptr[0];
            float click_y = click_ptr[1];

            // Check mesh objects using bounding sphere
            float mesh_dist_sq = 1e30f;
            DedMesh* best_mesh = mesh_click_pick(level, click_x, click_y, &mesh_dist_sq);

            // Check note objects using fixed screen radius
            DedNote* best_note = note_click_pick(level, click_x, click_y);

            // Check corona objects using fixed screen radius
            DedCorona* best_corona = corona_click_pick(level, click_x, click_y);

            // Check bag objects using fixed screen radius
            DedBag* best_bag = bag_click_pick(level, click_x, click_y);

            // Check weather region objects using fixed screen radius
            DedWeatherRegion* best_weather_region = weather_region_click_pick(level, click_x, click_y);

            // Check vehicle factory objects using bounding sphere
            float vf_dist_sq = 1e30f;
            DedVehicleFactory* best_vehicle_factory =
                vehicle_factory_click_pick(level, click_x, click_y, &vf_dist_sq);

            // Check projection camera objects using fixed screen radius
            DedProjectionCamera* best_projection_camera =
                projection_camera_click_pick(level, click_x, click_y);

            // Check rope emitter objects using fixed screen radius
            DedRopeEmitter* best_rope_emitter = rope_emitter_click_pick(level, click_x, click_y);

            // Check terrain objects by their origin handle using fixed screen radius
            DedTerrain* best_terrain = terrain_click_pick(level, click_x, click_y);

            DedDirectionalLight* best_directional_light = directional_light_click_pick(level, click_x, click_y);
            DedWaypointHelper* best_waypoint_helper = waypoint_helper_click_pick(level, click_x, click_y);
            DedAmbienceRegion* best_ambience_region = ambience_region_click_pick(level, click_x, click_y);
            DedReflectionProbe* best_reflection_probe = reflection_probe_click_pick(level, click_x, click_y);
            DedSunArrow* best_sun_arrow = sun_arrow_click_pick(click_x, click_y);

            // Determine best Alpine hit
            DedObject* best_alpine = nullptr;
            float best_dist_sq = 1e30f;
            if (best_mesh) {
                best_alpine = static_cast<DedObject*>(best_mesh);
                best_dist_sq = mesh_dist_sq;
            }
            if (best_note) {
                float note_pos[3] = {best_note->pos.x, best_note->pos.y, best_note->pos.z};
                float nsx = 0.0f, nsy = 0.0f;
                if (project_to_screen_2d(note_pos, &nsx, &nsy)) {
                    float ndx = nsx - click_x, ndy = nsy - click_y;
                    float note_dist = ndx * ndx + ndy * ndy;
                    if (!best_alpine || note_dist < best_dist_sq) {
                        best_alpine = static_cast<DedObject*>(best_note);
                        best_dist_sq = note_dist;
                    }
                }
            }
            if (best_corona) {
                float corona_pos[3] = {best_corona->pos.x, best_corona->pos.y, best_corona->pos.z};
                float csx = 0.0f, csy = 0.0f;
                if (project_to_screen_2d(corona_pos, &csx, &csy)) {
                    float cdx = csx - click_x, cdy = csy - click_y;
                    float corona_dist = cdx * cdx + cdy * cdy;
                    if (!best_alpine || corona_dist < best_dist_sq) {
                        best_alpine = static_cast<DedObject*>(best_corona);
                        best_dist_sq = corona_dist;
                    }
                }
            }
            if (best_bag) {
                float bag_pos[3] = {best_bag->pos.x, best_bag->pos.y, best_bag->pos.z};
                float bsx = 0.0f, bsy = 0.0f;
                if (project_to_screen_2d(bag_pos, &bsx, &bsy)) {
                    float bdx = bsx - click_x, bdy = bsy - click_y;
                    float bag_dist = bdx * bdx + bdy * bdy;
                    if (!best_alpine || bag_dist < best_dist_sq) {
                        best_alpine = static_cast<DedObject*>(best_bag);
                        best_dist_sq = bag_dist;
                    }
                }
            }
            if (best_weather_region) {
                float wr_pos[3] = {best_weather_region->pos.x, best_weather_region->pos.y,
                    best_weather_region->pos.z};
                float wsx = 0.0f, wsy = 0.0f;
                if (project_to_screen_2d(wr_pos, &wsx, &wsy)) {
                    float wdx = wsx - click_x, wdy = wsy - click_y;
                    float wr_dist = wdx * wdx + wdy * wdy;
                    if (!best_alpine || wr_dist < best_dist_sq) {
                        best_alpine = static_cast<DedObject*>(best_weather_region);
                        best_dist_sq = wr_dist;
                    }
                }
            }

            if (best_vehicle_factory) {
                if (!best_alpine || vf_dist_sq < best_dist_sq) {
                    best_alpine = static_cast<DedObject*>(best_vehicle_factory);
                    best_dist_sq = vf_dist_sq;
                }
            }

            if (best_projection_camera) {
                float pc_pos[3] = {best_projection_camera->pos.x, best_projection_camera->pos.y,
                    best_projection_camera->pos.z};
                float psx = 0.0f, psy = 0.0f;
                if (project_to_screen_2d(pc_pos, &psx, &psy)) {
                    float pdx = psx - click_x, pdy = psy - click_y;
                    float pc_dist = pdx * pdx + pdy * pdy;
                    if (!best_alpine || pc_dist < best_dist_sq) {
                        best_alpine = static_cast<DedObject*>(best_projection_camera);
                        best_dist_sq = pc_dist;
                    }
                }
            }

            if (best_rope_emitter) {
                float rope_pos[3] = {best_rope_emitter->pos.x, best_rope_emitter->pos.y,
                    best_rope_emitter->pos.z};
                float rsx = 0.0f, rsy = 0.0f;
                if (project_to_screen_2d(rope_pos, &rsx, &rsy)) {
                    float rdx = rsx - click_x, rdy = rsy - click_y;
                    float rope_dist = rdx * rdx + rdy * rdy;
                    if (!best_alpine || rope_dist < best_dist_sq) {
                        best_alpine = static_cast<DedObject*>(best_rope_emitter);
                        best_dist_sq = rope_dist;
                    }
                }
            }

            if (best_terrain) {
                const Vector3 icon = terrain_icon_pos(*best_terrain);
                float terrain_pos[3] = {icon.x, icon.y, icon.z};
                float tsx = 0.0f, tsy = 0.0f;
                if (project_to_screen_2d(terrain_pos, &tsx, &tsy)) {
                    float tdx = tsx - click_x, tdy = tsy - click_y;
                    float terrain_dist = tdx * tdx + tdy * tdy;
                    if (!best_alpine || terrain_dist < best_dist_sq) {
                        best_alpine = static_cast<DedObject*>(best_terrain);
                        best_dist_sq = terrain_dist;
                    }
                }
            }

            for (DedObject* point_obj : {static_cast<DedObject*>(best_directional_light),
                                         static_cast<DedObject*>(best_sun_arrow),
                                         static_cast<DedObject*>(best_waypoint_helper),
                                         static_cast<DedObject*>(best_ambience_region),
                                         static_cast<DedObject*>(best_reflection_probe)}) {
                if (!point_obj) continue;
                float obj_pos[3] = {point_obj->pos.x, point_obj->pos.y, point_obj->pos.z};
                float osx = 0.0f, osy = 0.0f;
                if (project_to_screen_2d(obj_pos, &osx, &osy)) {
                    float odx = osx - click_x, ody = osy - click_y;
                    float obj_dist = odx * odx + ody * ody;
                    if (!best_alpine || obj_dist < best_dist_sq) {
                        best_alpine = point_obj;
                        best_dist_sq = obj_dist;
                    }
                }
            }

            // Nothing with a handle under the cursor: fall back to a terrain surface.
            if (!best_alpine) {
                best_alpine = terrain_surface_pick(*level, click_x, click_y);
            }

            if (best_alpine) {
                uint8_t shift = *reinterpret_cast<uint8_t*>(esp_val + 0x18);
                if (!shift) {
                    level->deselect_all();
                }
                bool was_selected = false;
                if (shift) {
                    auto& sel = level->selection;
                    for (int i = 0; i < sel.size; i++) {
                        if (sel.data_ptr[i] == best_alpine) {
                            remove_from_selection(sel, best_alpine);
                            was_selected = true;
                            break;
                        }
                    }
                }
                if (!was_selected) {
                    level->select_object(best_alpine);
                }

                regs.esp = static_cast<int32_t>(esp_val + 8);
                regs.eip = 0x0042bd4f;
                return;
            }
        }

        // Stock object found, or nothing found at all — let stock code handle it
        regs.eax = reinterpret_cast<uintptr_t>(picked);
        regs.esp = static_cast<int32_t>(esp_val + 8);
        regs.eip = 0x0042bd24;
    },
};

// ─── Copy / Paste ───────────────────────────────────────────────────────────

// Hook the start of FUN_00412e20 to clear all Alpine clipboards and capture
// the link snapshot before stock copy processes the selection.
CodeInjection alpine_copy_begin_hook{
    0x00412e20,
    [](auto& regs) {
        // A texture-mode copy leaves stock's object clipboard alone, so the Alpine clipboards and the
        // link snapshot must survive it too or the next object paste loses its Alpine side.
        auto* level = reinterpret_cast<CDedLevel*>(static_cast<uintptr_t>(regs.ecx));
        if (level->edit_mode == DedEditMode::Texture)
            return;
        alpine_clear_clipboards();
        capture_copy_link_snapshot();
    },
};

// Hook the copy function FUN_00412e20 at 0x00412ea1 (MOV EBX,[EAX] + CMP = 6 bytes).
// For Alpine objects, stage a clone to the appropriate clipboard.
CodeInjection alpine_copy_hook{
    0x00412ea1,
    [](auto& regs) {
        auto* source = reinterpret_cast<DedObject*>(
            *reinterpret_cast<uintptr_t*>(static_cast<uintptr_t>(regs.eax)));
        if (source && source->type == DedObjectType::DED_MESH) {
            regs.ebx = reinterpret_cast<uintptr_t>(source);
            mesh_copy_object(source);
            regs.eip = 0x00412edb;
        }
        else if (source && source->type == DedObjectType::DED_NOTE) {
            regs.ebx = reinterpret_cast<uintptr_t>(source);
            note_copy_object(source);
            regs.eip = 0x00412edb;
        }
        else if (source && source->type == DedObjectType::DED_CORONA) {
            regs.ebx = reinterpret_cast<uintptr_t>(source);
            corona_copy_object(source);
            regs.eip = 0x00412edb;
        }
        else if (source && source->type == DedObjectType::DED_BAG) {
            regs.ebx = reinterpret_cast<uintptr_t>(source);
            bag_copy_object(source);
            regs.eip = 0x00412edb;
        }
        else if (source && source->type == DedObjectType::DED_WEATHER_REGION) {
            regs.ebx = reinterpret_cast<uintptr_t>(source);
            weather_region_copy_object(source);
            regs.eip = 0x00412edb;
        }
        else if (source && source->type == DedObjectType::DED_VEHICLE_FACTORY) {
            regs.ebx = reinterpret_cast<uintptr_t>(source);
            vehicle_factory_copy_object(source);
            regs.eip = 0x00412edb;
        }
        else if (source && source->type == DedObjectType::DED_PROJECTION_CAMERA) {
            regs.ebx = reinterpret_cast<uintptr_t>(source);
            projection_camera_copy_object(source);
            regs.eip = 0x00412edb;
        }
        else if (source && source->type == DedObjectType::DED_ROPE_EMITTER) {
            regs.ebx = reinterpret_cast<uintptr_t>(source);
            rope_emitter_copy_object(source);
            regs.eip = 0x00412edb;
        }
        else if (source && source->type == DedObjectType::DED_TERRAIN) {
            regs.ebx = reinterpret_cast<uintptr_t>(source);
            terrain_copy_object(source);
            regs.eip = 0x00412edb;
        }
        else if (source && source->type == DedObjectType::DED_DIRECTIONAL_LIGHT) {
            regs.ebx = reinterpret_cast<uintptr_t>(source);
            directional_light_copy_object(source);
            regs.eip = 0x00412edb;
        }
        else if (source && source->type == DedObjectType::DED_WAYPOINT_HELPER) {
            regs.ebx = reinterpret_cast<uintptr_t>(source);
            waypoint_helper_copy_object(source);
            regs.eip = 0x00412edb;
        }
        else if (source && source->type == DedObjectType::DED_AMBIENCE_REGION) {
            regs.ebx = reinterpret_cast<uintptr_t>(source);
            ambience_region_copy_object(source);
            regs.eip = 0x00412edb;
        }
        else if (source && source->type == DedObjectType::DED_REFLECTION_PROBE) {
            regs.ebx = reinterpret_cast<uintptr_t>(source);
            reflection_probe_copy_object(source);
            regs.eip = 0x00412edb;
        }
        else if (source && source->type == DedObjectType::DED_SUN_ARROW) {
            regs.ebx = reinterpret_cast<uintptr_t>(source);
            regs.eip = 0x00412edb;
        }
    },
};

// Wrapper for the paste function (FUN_00413050, called from Ctrl+V via thunk at 0x00448650).
static void __fastcall alpine_paste_wrapper(void* ecx_level, void* /*edx_unused*/)
{
    auto* level = reinterpret_cast<CDedLevel*>(ecx_level);
    if (!level) return;

    // Stock paste: clones stock clipboard entries, assigns new UIDs, remaps stock→stock links.
    // After this, selection contains newly pasted stock objects in clipboard order.
    const UndoEntry* top_before = undo_stack_top(level->undo_stack);
    level->paste_objects();
    // Stock pastes a copied face texture in texture mode and no objects, so neither do we.
    if (level->edit_mode == DedEditMode::Texture)
        return;
    int stock_count = level->selection.size;

    // Alpine paste: clone from alpine-specific clipboards and add to selection.
    // Order: all meshes, then all notes, then all coronas.
    mesh_paste_objects(level);
    int mesh_count = level->selection.size - stock_count;

    note_paste_objects(level);
    int note_count = level->selection.size - stock_count - mesh_count;

    corona_paste_objects(level);
    int corona_count = level->selection.size - stock_count - mesh_count - note_count;

    bag_paste_objects(level);
    int bag_count = level->selection.size - stock_count - mesh_count - note_count - corona_count;

    weather_region_paste_objects(level);
    int weather_region_count = level->selection.size - stock_count - mesh_count - note_count
        - corona_count - bag_count;

    vehicle_factory_paste_objects(level);
    int vehicle_factory_count = level->selection.size - stock_count - mesh_count - note_count
        - corona_count - bag_count - weather_region_count;

    projection_camera_paste_objects(level);
    int projection_camera_count = level->selection.size - stock_count - mesh_count - note_count
        - corona_count - bag_count - weather_region_count - vehicle_factory_count;

    rope_emitter_paste_objects(level);
    int rope_emitter_count = level->selection.size - stock_count - mesh_count - note_count
        - corona_count - bag_count - weather_region_count - vehicle_factory_count - projection_camera_count;

    terrain_paste_objects(level);
    int terrain_count = level->selection.size - stock_count - mesh_count - note_count
        - corona_count - bag_count - weather_region_count - vehicle_factory_count - projection_camera_count
        - rope_emitter_count;

    directional_light_paste_objects(level);
    int directional_light_count = level->selection.size - stock_count - mesh_count - note_count
        - corona_count - bag_count - weather_region_count - vehicle_factory_count - projection_camera_count
        - rope_emitter_count - terrain_count;

    waypoint_helper_paste_objects(level);
    int waypoint_helper_count = level->selection.size - stock_count - mesh_count - note_count
        - corona_count - bag_count - weather_region_count - vehicle_factory_count - projection_camera_count
        - rope_emitter_count - terrain_count - directional_light_count;

    ambience_region_paste_objects(level);
    int ambience_region_count = level->selection.size - stock_count - mesh_count - note_count
        - corona_count - bag_count - weather_region_count - vehicle_factory_count - projection_camera_count
        - rope_emitter_count - terrain_count - directional_light_count - waypoint_helper_count;

    reflection_probe_paste_objects(level);
    int reflection_probe_count = level->selection.size - stock_count - mesh_count - note_count
        - corona_count - bag_count - weather_region_count - vehicle_factory_count - projection_camera_count
        - rope_emitter_count - terrain_count - directional_light_count - waypoint_helper_count
        - ambience_region_count;

    // Fix links that the stock paste missed (involving alpine object types)
    fix_paste_links(level, stock_count, mesh_count, note_count, corona_count, bag_count,
        weather_region_count, vehicle_factory_count, projection_camera_count, rope_emitter_count, terrain_count,
        directional_light_count, waypoint_helper_count, ambience_region_count, reflection_probe_count);

    // Alpine copies join stock's create entry so one Undo removes the whole paste; undo, redo and flush go through the
    // graveyard hooks.
    UndoEntry* entry = undo_stack_top(level->undo_stack);
    if (entry && entry != top_before && entry->type == undo_create_objects_and_brushes) {
        for (int i = stock_count; i < level->selection.size; i++) {
            entry->objects.push_back(level->selection.data_ptr[i]);
        }
    }
}

// ─── Duplicate ──────────────────────────────────────────────────────────────

namespace
{

// Everything Ctrl+C fills, set aside while a duplicate copies and pastes.
struct ClipboardStash
{
    std::vector<DedObject*> stock_objects;
    std::vector<BrushNode*> stock_brushes;
    std::vector<void*> stock_304;
    std::vector<DedMesh*> meshes;
    std::vector<DedNote*> notes;
    std::vector<DedCorona*> coronas;
    std::vector<DedBag*> bags;
    std::vector<DedWeatherRegion*> weather_regions;
    std::vector<DedVehicleFactory*> vehicle_factories;
    std::vector<DedProjectionCamera*> projection_cameras;
    std::vector<DedRopeEmitter*> rope_emitters;
    std::vector<DedTerrain*> terrains;
    std::vector<DedDirectionalLight*> directional_lights;
    std::vector<DedWaypointHelper*> waypoint_helpers;
    std::vector<DedAmbienceRegion*> ambience_regions;
    std::vector<DedReflectionProbe*> reflection_probes;
    std::array<std::vector<CopyLinkEntry>, copy_link_list_count> link_entries;
    std::set<int> link_uids;

    // Each Alpine clipboard and the link snapshot trade places with this one.
    void swap_alpine()
    {
        mesh_swap_clipboard(meshes);
        note_swap_clipboard(notes);
        corona_swap_clipboard(coronas);
        bag_swap_clipboard(bags);
        weather_region_swap_clipboard(weather_regions);
        vehicle_factory_swap_clipboard(vehicle_factories);
        projection_camera_swap_clipboard(projection_cameras);
        rope_emitter_swap_clipboard(rope_emitters);
        terrain_swap_clipboard(terrains);
        directional_light_swap_clipboard(directional_lights);
        waypoint_helper_swap_clipboard(waypoint_helpers);
        ambience_region_swap_clipboard(ambience_regions);
        reflection_probe_swap_clipboard(reflection_probes);
        const auto live = copy_link_lists();
        for (int i = 0; i < copy_link_list_count; i++) {
            live[i]->swap(link_entries[i]);
        }
        g_copy_all_uids.swap(link_uids);
    }
};

// The stock clipboard's pointers come out and its arrays are emptied in place (their buffers stay stock's), so
// FUN_00414140 at the start of the copy frees nothing of the user's.
template<typename T>
void take_stock_array(VArray<T>& array, std::vector<T>& out)
{
    out.assign(array.data_ptr, array.data_ptr + std::max(array.size, 0));
    array.size = 0;
}

template<typename T>
void put_stock_array(VArray<T>& array, const std::vector<T>& items)
{
    for (T item : items) {
        array.push_back(item);
    }
}

} // namespace

UndoEntry* alpine_duplicate_selection(CDedLevel* level)
{
    if (!level) return nullptr;
    ClipboardStash stash;
    take_stock_array(level->object_clipboard, stash.stock_objects);
    take_stock_array(level->brush_clipboard, stash.stock_brushes);
    take_stock_array(level->clipboard_304, stash.stock_304);
    stash.swap_alpine();
    // The duplicate's own clipboard is freed and the user's put back, however the paste ends.
    ScopeGuard restore{[&] {
        level->clear_clipboard();
        alpine_clear_clipboards();
        stash.swap_alpine();
        put_stock_array(level->object_clipboard, stash.stock_objects);
        put_stock_array(level->brush_clipboard, stash.stock_brushes);
        put_stock_array(level->clipboard_304, stash.stock_304);
    }};

    const UndoEntry* top_before = undo_stack_top(level->undo_stack);
    level->copy_selection();
    alpine_paste_wrapper(level, nullptr);
    UndoEntry* top = undo_stack_top(level->undo_stack);
    return top != top_before ? top : nullptr;
}

// ─── Delete / Cut ───────────────────────────────────────────────────────────

static std::vector<DedObject*> g_graveyard;

static void alpine_destroy_object(DedObject* obj)
{
    switch (obj->type) {
        case DedObjectType::DED_MESH:
            DestroyDedMesh(static_cast<DedMesh*>(obj));
            break;
        case DedObjectType::DED_NOTE:
            DestroyDedNote(static_cast<DedNote*>(obj));
            break;
        case DedObjectType::DED_CORONA:
            DestroyDedCorona(static_cast<DedCorona*>(obj));
            break;
        case DedObjectType::DED_BAG:
            DestroyDedBag(static_cast<DedBag*>(obj));
            break;
        case DedObjectType::DED_WEATHER_REGION:
            DestroyDedWeatherRegion(static_cast<DedWeatherRegion*>(obj));
            break;
        case DedObjectType::DED_VEHICLE_FACTORY:
            DestroyDedVehicleFactory(static_cast<DedVehicleFactory*>(obj));
            break;
        case DedObjectType::DED_PROJECTION_CAMERA:
            DestroyDedProjectionCamera(static_cast<DedProjectionCamera*>(obj));
            break;
        case DedObjectType::DED_ROPE_EMITTER:
            DestroyDedRopeEmitter(static_cast<DedRopeEmitter*>(obj));
            break;
        case DedObjectType::DED_TERRAIN:
            DestroyDedTerrain(static_cast<DedTerrain*>(obj));
            break;
        case DedObjectType::DED_DIRECTIONAL_LIGHT:
            DestroyDedDirectionalLight(static_cast<DedDirectionalLight*>(obj));
            break;
        case DedObjectType::DED_WAYPOINT_HELPER:
            DestroyDedWaypointHelper(static_cast<DedWaypointHelper*>(obj));
            break;
        case DedObjectType::DED_AMBIENCE_REGION:
            DestroyDedAmbienceRegion(static_cast<DedAmbienceRegion*>(obj));
            break;
        case DedObjectType::DED_REFLECTION_PROBE:
            DestroyDedReflectionProbe(static_cast<DedReflectionProbe*>(obj));
            break;
        default:
            break;
    }
}

void alpine_graveyard_add(DedObject* obj)
{
    if (!obj || !is_alpine_type(obj->type)) return;
    // Undo of a create and redo of a delete unlink without stock's group removal; a group must not outlive its object.
    if (auto* level = CDedLevel::Get()) {
        alpine_remove_from_groups(level, obj);
    }
    if (std::find(g_graveyard.begin(), g_graveyard.end(), obj) != g_graveyard.end()) return;
    if (obj->type == DedObjectType::DED_MESH) {
        mesh_release_vmesh(static_cast<DedMesh*>(obj));
    }
    else if (obj->type == DedObjectType::DED_VEHICLE_FACTORY) {
        vehicle_factory_release_preview(static_cast<DedVehicleFactory*>(obj));
    }
    else if (obj->type == DedObjectType::DED_TERRAIN) {
        terrain_release_editor_state(static_cast<DedTerrain*>(obj));
    }
    g_graveyard.push_back(obj);
}

static bool graveyard_take(const DedObject* obj)
{
    auto it = std::find(g_graveyard.begin(), g_graveyard.end(), obj);
    if (it == g_graveyard.end()) return false;
    g_graveyard.erase(it);
    return true;
}

void alpine_graveyard_clear()
{
    std::vector<DedObject*> dead;
    dead.swap(g_graveyard);
    for (auto* obj : dead) {
        alpine_destroy_object(obj);
    }
}

// FUN_0041c360 frees an object that undo cleanup (aging, redo flush, DeleteContents) found detached.
void __fastcall level_destroy_object_hooked(CDedLevel* level, int edx, DedObject* obj);
FunHook<decltype(level_destroy_object_hooked)> level_destroy_object_hook{
    0x0041c360,
    level_destroy_object_hooked,
};
void __fastcall level_destroy_object_hooked(CDedLevel* level, int edx, DedObject* obj)
{
    // Live Alpine objects (and the sun arrow) are the Alpine side's to free; the stock body would free
    // [obj+0xC] as a vmesh.
    if (static_cast<uint32_t>(obj->type) > static_cast<uint32_t>(DedObjectType::DED_PUSH_REGION)) {
        if (graveyard_take(obj)) {
            alpine_destroy_object(obj);
        }
        return;
    }
    level_destroy_object_hook.call_target(level, edx, obj);
}

// Delete and Cut (FUN_0041bd00): never take the sun arrow, and also delete the keyframes of movers they retire.
void __fastcall level_delete_selection_hooked(CDedLevel* level, int edx, char delete_keyframes);
FunHook<decltype(level_delete_selection_hooked)> level_delete_selection_hook{
    0x0041bd00,
    level_delete_selection_hooked,
};
void __fastcall level_delete_selection_hooked(CDedLevel* level, int edx, char delete_keyframes)
{
    if (level->edit_mode == DedEditMode::Object || level->edit_mode == DedEditMode::Group) {
        sun_arrow_remove_from_selection(level);
    }

    std::vector<GroupEntry*> movers;
    for (int i = 0; i < level->moving_groups.size; i++) {
        if (level->moving_groups.data_ptr[i]->is_moving_group()) {
            movers.push_back(level->moving_groups.data_ptr[i]);
        }
    }
    UndoEntry* prev_top = undo_stack_top(level->undo_stack);
    level_delete_selection_hook.call_target(level, edx, delete_keyframes);
    UndoEntry* entry = undo_stack_top(level->undo_stack);
    if (!entry || entry == prev_top) {
        return;
    }

    // Emptying a mover's brushes and objects retires its group but leaves its keyframes in master_objects,
    // unseen yet still selectable. They go into the delete's record, as Group mode deletes them.
    const auto& dead = level->dead_moving_groups;
    bool took_keyframes = false;
    for (GroupEntry* group : movers) {
        if (std::find(dead.data_ptr, dead.data_ptr + dead.size, group) == dead.data_ptr + dead.size) {
            continue;
        }
        const auto& kfs = group->keyframes->objects;
        const std::vector<DedObject*> keyframes(kfs.data_ptr, kfs.data_ptr + kfs.size);
        for (DedObject* kf : keyframes) {
            const auto& master = level->master_objects;
            if (std::find(master.data_ptr, master.data_ptr + master.size, kf) != master.data_ptr + master.size) {
                entry->objects.push_back(kf);
                level->delete_object(kf);
                took_keyframes = true;
            }
        }
    }
    // A brush-only record would leak them when it ages out of the undo stack
    if (took_keyframes && entry->type == undo_delete_brushes) {
        entry->type = undo_delete_objects_and_brushes;
    }
}

// Replacing an existing group on import (FUN_004365c0) deletes the old group's members, which can already retire it,
// then retires it again. Skip the second retire if the group is gone.
CallHook<void __fastcall(CDedLevel*, int, GroupEntry*)> group_import_retire_hook{
    0x00436e16,
    [](CDedLevel* level, int edx, GroupEntry* group) FASTCALL_LAMBDA {
        const auto& groups = level->moving_groups;
        if (std::find(groups.data_ptr, groups.data_ptr + groups.size, group) != groups.data_ptr + groups.size) {
            group_import_retire_hook.call_target(level, edx, group);
        }
    },
};

// Clean up Alpine object data and remove from Alpine obj vectors so they don't get orphaned
CodeInjection alpine_paste_finalize_patch{
    0x0041be70,
    [](auto& regs) {
        auto esp_val = static_cast<uintptr_t>(regs.esp);
        auto* obj = reinterpret_cast<DedObject*>(
            *reinterpret_cast<uintptr_t*>(esp_val + 4));
        if (obj && obj->type == DedObjectType::DED_MESH) {
            mesh_handle_delete_or_cut(obj);
        }
        else if (obj && obj->type == DedObjectType::DED_NOTE) {
            note_handle_delete_or_cut(obj);
        }
        else if (obj && obj->type == DedObjectType::DED_CORONA) {
            corona_handle_delete_or_cut(obj);
        }
        else if (obj && obj->type == DedObjectType::DED_BAG) {
            bag_handle_delete_or_cut(obj);
        }
        else if (obj && obj->type == DedObjectType::DED_WEATHER_REGION) {
            weather_region_handle_delete_or_cut(obj);
        }
        else if (obj && obj->type == DedObjectType::DED_VEHICLE_FACTORY) {
            vehicle_factory_handle_delete_or_cut(obj);
        }
        else if (obj && obj->type == DedObjectType::DED_PROJECTION_CAMERA) {
            projection_camera_handle_delete_or_cut(obj);
        }
        else if (obj && obj->type == DedObjectType::DED_ROPE_EMITTER) {
            rope_emitter_handle_delete_or_cut(obj);
        }
        else if (obj && obj->type == DedObjectType::DED_TERRAIN) {
            terrain_handle_delete_or_cut(obj);
        }
        else if (obj && obj->type == DedObjectType::DED_DIRECTIONAL_LIGHT) {
            directional_light_handle_delete_or_cut(obj);
        }
        else if (obj && obj->type == DedObjectType::DED_WAYPOINT_HELPER) {
            waypoint_helper_handle_delete_or_cut(obj);
        }
        else if (obj && obj->type == DedObjectType::DED_AMBIENCE_REGION) {
            ambience_region_handle_delete_or_cut(obj);
        }
        else if (obj && obj->type == DedObjectType::DED_REFLECTION_PROBE) {
            reflection_probe_handle_delete_or_cut(obj);
        }
        alpine_graveyard_add(obj);
    },
};

// Restore Alpine vector entries on an undo/redo that restores an Alpine object type
// Stock code re-adds objects to type-specific VArray and master_objects
CodeInjection alpine_undo_readd_patch{
    0x004157c1,
    [](auto& regs) {
        auto* obj = reinterpret_cast<DedObject*>(static_cast<uintptr_t>(regs.ebx));
        if (!obj) return;
        auto* level = CDedLevel::Get();
        if (!level) return;
        auto& props = level->GetAlpineLevelProperties();
        if (obj->type == DedObjectType::DED_TERRAIN) {
            auto* terrain = static_cast<DedTerrain*>(obj);
            auto& terrains = props.terrain_objects;
            if (std::find(terrains.begin(), terrains.end(), terrain) == terrains.end()) {
                bool restore = terrain_can_restore(level, *terrain);
                if (restore) {
                    try {
                        terrains.reserve(terrains.size() + 1);
                    }
                    catch (const std::bad_alloc&) {
                        restore = false;
                    }
                }
                if (!restore) {
                    // Stays in the graveyard, out of every list; level_undo_apply_hooked reports it.
                    // 0x004157dd is the epilogue past the master_objects add and the selection.
                    regs.eip = 0x004157dd;
                    return;
                }
                terrains.push_back(terrain);
            }
            graveyard_take(obj);
            return;
        }
        if (is_alpine_type(obj->type)) {
            graveyard_take(obj);
        }
        if (obj->type == DedObjectType::DED_MESH) {
            auto* mesh = static_cast<DedMesh*>(obj);
            if (std::find(props.mesh_objects.begin(), props.mesh_objects.end(), mesh)
                == props.mesh_objects.end()) {
                props.mesh_objects.push_back(mesh);
                mesh_load_vmesh(mesh);
            }
        }
        else if (obj->type == DedObjectType::DED_NOTE) {
            auto* note = static_cast<DedNote*>(obj);
            if (std::find(props.note_objects.begin(), props.note_objects.end(), note)
                == props.note_objects.end()) {
                props.note_objects.push_back(note);
            }
        }
        else if (obj->type == DedObjectType::DED_CORONA) {
            auto* corona = static_cast<DedCorona*>(obj);
            if (std::find(props.corona_objects.begin(), props.corona_objects.end(), corona)
                == props.corona_objects.end()) {
                props.corona_objects.push_back(corona);
            }
        }
        else if (obj->type == DedObjectType::DED_BAG) {
            auto* bag = static_cast<DedBag*>(obj);
            if (std::find(props.bag_objects.begin(), props.bag_objects.end(), bag)
                == props.bag_objects.end()) {
                props.bag_objects.push_back(bag);
            }
        }
        else if (obj->type == DedObjectType::DED_WEATHER_REGION) {
            auto* weather_region = static_cast<DedWeatherRegion*>(obj);
            if (std::find(props.weather_region_objects.begin(), props.weather_region_objects.end(),
                weather_region) == props.weather_region_objects.end()) {
                props.weather_region_objects.push_back(weather_region);
            }
        }
        else if (obj->type == DedObjectType::DED_VEHICLE_FACTORY) {
            auto* factory = static_cast<DedVehicleFactory*>(obj);
            if (std::find(props.vehicle_factory_objects.begin(), props.vehicle_factory_objects.end(),
                factory) == props.vehicle_factory_objects.end()) {
                props.vehicle_factory_objects.push_back(factory);
            }
        }
        else if (obj->type == DedObjectType::DED_PROJECTION_CAMERA) {
            auto* camera = static_cast<DedProjectionCamera*>(obj);
            if (std::find(props.projection_camera_objects.begin(),
                props.projection_camera_objects.end(), camera)
                == props.projection_camera_objects.end()) {
                props.projection_camera_objects.push_back(camera);
            }
        }
        else if (obj->type == DedObjectType::DED_ROPE_EMITTER) {
            auto* rope = static_cast<DedRopeEmitter*>(obj);
            if (std::find(props.rope_emitter_objects.begin(), props.rope_emitter_objects.end(), rope)
                == props.rope_emitter_objects.end()) {
                props.rope_emitter_objects.push_back(rope);
            }
        }
        else if (obj->type == DedObjectType::DED_DIRECTIONAL_LIGHT) {
            auto* light = static_cast<DedDirectionalLight*>(obj);
            if (std::find(props.directional_light_objects.begin(), props.directional_light_objects.end(), light)
                == props.directional_light_objects.end()) {
                props.directional_light_objects.push_back(light);
            }
        }
        else if (obj->type == DedObjectType::DED_WAYPOINT_HELPER) {
            auto* helper = static_cast<DedWaypointHelper*>(obj);
            if (std::find(props.waypoint_helper_objects.begin(), props.waypoint_helper_objects.end(), helper)
                == props.waypoint_helper_objects.end()) {
                props.waypoint_helper_objects.push_back(helper);
            }
        }
        else if (obj->type == DedObjectType::DED_AMBIENCE_REGION) {
            auto* region = static_cast<DedAmbienceRegion*>(obj);
            if (std::find(props.ambience_region_objects.begin(), props.ambience_region_objects.end(), region)
                == props.ambience_region_objects.end()) {
                props.ambience_region_objects.push_back(region);
            }
        }
        else if (obj->type == DedObjectType::DED_REFLECTION_PROBE) {
            auto* probe = static_cast<DedReflectionProbe*>(obj);
            if (std::find(props.reflection_probe_objects.begin(), props.reflection_probe_objects.end(), probe)
                == props.reflection_probe_objects.end()) {
                props.reflection_probe_objects.push_back(probe);
            }
        }
    },
};

// FUN_0043d550 re-adds an undo record's objects through the injection above (an undo of a delete, or a redo of a
// paste); any terrain it refused is still out of the level.
void __fastcall level_undo_apply_hooked(CDedLevel* level, int edx, UndoEntry* record);
FunHook<decltype(level_undo_apply_hooked)> level_undo_apply_hook{
    0x0043d550,
    level_undo_apply_hooked,
};
void __fastcall level_undo_apply_hooked(CDedLevel* level, int edx, UndoEntry* record)
{
    level_undo_apply_hook.call_target(level, edx, record);
    const auto& terrains = level->GetAlpineLevelProperties().terrain_objects;
    int refused = 0;
    for (int i = 0; i < record->objects.size; i++) {
        DedObject* obj = record->objects.data_ptr[i];
        if (obj && obj->type == DedObjectType::DED_TERRAIN
            && std::find(terrains.begin(), terrains.end(), static_cast<DedTerrain*>(obj)) == terrains.end()) {
            refused++;
        }
    }
    if (refused > 0) {
        try {
            terrain_report_not_restored(refused);
        }
        catch (const std::bad_alloc&) {
        }
    }
}

// Check if an object is the sole non-keyframe member of a moving group
static bool is_sole_moving_group_member(CDedLevel* level, DedObject* obj)
{
    auto& mg = level->moving_groups;
    for (int i = 0; i < mg.size; i++) {
        auto* group = mg.data_ptr[i];
        if (!group || !group->is_moving_group())
            continue;
        for (int j = 0; j < group->objects.size; j++) {
            if (group->objects.data_ptr[j] == obj) {
                return group->objects.size == 1 && group->brushes.size == 0;
            }
        }
    }
    return false;
}

// Create Group (FUN_00415b20) and Add To Group (FUN_00415e20) copy the whole selection into the group, so
// the sun arrow leaves the selection first. With nothing else selected Create Group makes an empty group,
// as it does for an empty selection.
CallHook<void __fastcall(CDedLevel*)> alpine_create_group_hook{
    0x004404da,
    [](CDedLevel* level) FASTCALL_LAMBDA {
        sun_arrow_remove_from_selection(level);
        alpine_create_group_hook.call_target(level);
    },
};

CallHook<void __fastcall(CDedLevel*, int, void*)> alpine_add_to_group_hook{
    0x00441f92,
    [](CDedLevel* level, int edx, void* group) FASTCALL_LAMBDA {
        sun_arrow_remove_from_selection(level);
        alpine_add_to_group_hook.call_target(level, edx, group);
    },
};

// ─── Object Mode Tree / Factory ─────────────────────────────────────────────

// Hook the Object mode tree view (FUN_00443610) to add Alpine type entries.
CodeInjection alpine_object_tree_patch{
    0x004442b7,
    [](auto& regs) {
        auto* tree = reinterpret_cast<EditorTreeCtrl*>(static_cast<uintptr_t>(regs.esi));
        mesh_tree_add_object_type(tree);
        note_tree_add_object_type(tree);
        corona_tree_add_object_type(tree);
        bag_tree_add_object_type(tree);
        weather_region_tree_add_object_type(tree);
        vehicle_factory_tree_add_object_type(tree);
        projection_camera_tree_add_object_type(tree);
        rope_emitter_tree_add_object_type(tree);
        terrain_tree_add_object_type(tree);
        directional_light_tree_add_object_type(tree);
        waypoint_helper_tree_add_object_type(tree);
        ambience_region_tree_add_object_type(tree);
        reflection_probe_tree_add_object_type(tree);
        tree->sort_children(static_cast<int>(reinterpret_cast<intptr_t>(TVI_ROOT)));
    },
};

// Track which Alpine object type the tree view is creating.
// 0=Mesh, 2=Note, 3=Corona, 4=Bag, 5=Weather Region, 6=Vehicle Factory, 7=Projection Camera, 8=Rope Emitter,
// 9=Terrain, 10=Directional Light, 11=Waypoint Helper, 12=Ambience Region, 13=Reflection Probe
static int g_alpine_create_type = 0;

// Hook factory FUN_00442a40 to detect Alpine object types by tree item text.
int __fastcall alpine_factory_hooked(void* ecx_panel, void* /*edx*/, void* tree_item);
FunHook<decltype(alpine_factory_hooked)> alpine_factory_hook{
    0x00442a40,
    alpine_factory_hooked,
};
int __fastcall alpine_factory_hooked(void* ecx_panel, void* edx, void* tree_item)
{
    g_alpine_create_type = 0;

    HWND hTree = *reinterpret_cast<HWND*>(reinterpret_cast<uintptr_t>(ecx_panel) + 0x5c + 0x1c);
    if (hTree && tree_item) {
        char text[64] = {};
        TVITEMA tvi = {};
        tvi.mask = TVIF_TEXT;
        tvi.hItem = static_cast<HTREEITEM>(tree_item);
        tvi.pszText = text;
        tvi.cchTextMax = sizeof(text);
        TreeView_GetItem(hTree, &tvi);
        if (strcmp(text, "Note") == 0) {
            g_alpine_create_type = 2;
        }
        else if (strcmp(text, "Corona") == 0) {
            g_alpine_create_type = 3;
        }
        else if (strcmp(text, "Bag") == 0) {
            g_alpine_create_type = 4;
        }
        else if (strcmp(text, "Weather Region") == 0) {
            g_alpine_create_type = 5;
        }
        else if (strcmp(text, "Vehicle Factory") == 0) {
            g_alpine_create_type = 6;
        }
        else if (strcmp(text, "Projection Camera") == 0) {
            g_alpine_create_type = 7;
        }
        else if (strcmp(text, "Rope Emitter") == 0) {
            g_alpine_create_type = 8;
        }
        else if (strcmp(text, "Terrain") == 0) {
            g_alpine_create_type = 9;
        }
        else if (strcmp(text, "Directional Light") == 0) {
            g_alpine_create_type = 10;
        }
        else if (strcmp(text, "Waypoint Helper") == 0) {
            g_alpine_create_type = 11;
        }
        else if (strcmp(text, "Ambience Region") == 0) {
            g_alpine_create_type = 12;
        }
        else if (strcmp(text, "Reflection Probe") == 0) {
            g_alpine_create_type = 13;
        }
    }

    return alpine_factory_hook.call_target(ecx_panel, edx, tree_item);
}

// Hook the object creation call site in FUN_004431c0. The factory returns NULL for
// unknown types. Create the appropriate Alpine object when NULL is returned.
CodeInjection alpine_create_object_patch{
    0x004432f5,
    [](auto& regs) {
        if (regs.eax == 0) {
            if (g_alpine_create_type == 2) {
                PlaceNewNoteObject();
            }
            else if (g_alpine_create_type == 3) {
                PlaceNewCoronaObject();
            }
            else if (g_alpine_create_type == 4) {
                PlaceNewBagObject();
            }
            else if (g_alpine_create_type == 5) {
                PlaceNewWeatherRegionObject();
            }
            else if (g_alpine_create_type == 6) {
                Vector3 pos;
                Matrix3 orient;
                editor_new_object_pose(pos, orient);
                PlaceNewVehicleFactoryObject({}, pos, orient);
            }
            else if (g_alpine_create_type == 7) {
                PlaceNewProjectionCameraObject();
            }
            else if (g_alpine_create_type == 8) {
                PlaceNewRopeEmitterObject();
            }
            else if (g_alpine_create_type == 9) {
                PlaceNewTerrainObject();
            }
            else if (g_alpine_create_type == 10) {
                PlaceNewDirectionalLightObject();
            }
            else if (g_alpine_create_type == 11) {
                PlaceNewWaypointHelperObject();
            }
            else if (g_alpine_create_type == 12) {
                PlaceNewAmbienceRegionObject();
            }
            else if (g_alpine_create_type == 13) {
                PlaceNewReflectionProbeObject();
            }
            else {
                Vector3 pos;
                Matrix3 orient;
                editor_new_object_pose(pos, orient);
                PlaceNewMeshObject(mesh_object_default_filename, pos, orient);
            }
            g_alpine_create_type = 0;
            regs.eip = 0x004435be;
        }
    },
};

// Ctrl + middle click (0x00414250) and the held P click (0x00414410) also call the factory, then write the new
// object's class name (+0x50) with no NULL check: an Alpine type crashed them. They skip to their epilogues instead,
// whose stack depth and unwind state match these sites.
static void alpine_type_not_placed()
{
    g_alpine_create_type = 0;
    if (const HWND bar = editor_status_bar()) {
        SetWindowTextA(bar, "Double-click this object type in the tree to place it.");
    }
}

CodeInjection alpine_middle_click_place_patch{
    0x004142ff,
    [](auto& regs) {
        if (regs.eax == 0) {
            alpine_type_not_placed();
            regs.eip = 0x004143f7;
        }
    },
};

CodeInjection alpine_hold_place_patch{
    0x00414500,
    [](auto& regs) {
        if (regs.eax == 0) {
            alpine_type_not_placed();
            regs.eip = 0x0041461c;
        }
    },
};

// ─── Rendering ──────────────────────────────────────────────────────────────

// Terrain goes into the depth buffer before the level's own faces, so liquid and alpha faces blend over it as in
// game; the flush keeps none of its polygons queued behind the level's.
static void render_terrain_before_level(CDedLevel* level)
{
    const bool batch_was_open = editor_gr_batch_open();
    terrain_render_surfaces(level);
    editor_gr_flush();
    if (batch_was_open) gr_begin_batch(4, 3);
}

// FUN_0047ad30 before the level. The portal and current-room modes draw a sky room first, which clears the depth
// buffer, so there the terrain waits for the hook below.
CodeInjection alpine_render_surfaces_3d_patch{
    0x0047ae96,
    [](auto& regs) {
        auto* level = CDedLevel::Get();
        const auto* view = reinterpret_cast<const EditorViewport*>(static_cast<uintptr_t>(regs.esi));
        if (!level || view->view_type != editor_view_type_perspective) return;
        // Set by FUN_0041e4c0 only after the level; the preview's repaint requests read it.
        painting_view_index = view->view_index;
        brush_preview_view_paint(*level);
        if (!terrain_view_draws_solid()) return;
        // The level pass draws level->solid (none: no level pass).
        const bool portal_walk = (level_render_mode == LEVEL_RENDER_CURRENT_ROOM ||
                                  level_render_mode == LEVEL_RENDER_PORTALS) &&
                                 level->solid;
        if (!portal_walk) render_terrain_before_level(level);
    },
};

// FUN_00425950 (3D view only, from 0x0047aedc): after the sky room, before the rooms' opaque caches.
CallHook<void(void*, void*, int)> alpine_render_surfaces_portal_hook{
    0x00425a83,
    [](void* solid, void* rooms, int count) {
        auto* level = CDedLevel::Get();
        if (level && terrain_view_draws_solid()) render_terrain_before_level(level);
        alpine_render_surfaces_portal_hook.call_target(solid, rooms, count);
    },
};

// Start of FUN_0041f6d0, before the player start sprite: the 2D views and a 3D view that draws the terrain as
// lines draw it here. Decorations draw here in every view.
CodeInjection alpine_render_surfaces_patch{
    0x0041f6f9,
    [](auto& regs) {
        auto* level = CDedLevel::Get();
        if (!level) return;
        const bool view_3d = !*reinterpret_cast<const bool*>(regs.esp + 0x50);
        if (!view_3d || !terrain_view_draws_solid()) terrain_render_surfaces(level);
        terrain_render_decorations(level);
    },
};

// The stock vmesh pass walks master_objects and passes each object's own pos to these calls.
static DedObject* stock_vmesh_pass_object(const Vector3* pos)
{
    return reinterpret_cast<DedObject*>(reinterpret_cast<uintptr_t>(pos) - offsetof(DedObject, pos));
}

// Mesh objects are drawn by mesh_render, with their draw scale.
CallHook<void(EditorVMesh*, const Vector3*, const Matrix3*, const EditorRenderParams*)> stock_vmesh_pass_render_hook{
    0x0041f23c,
    [](EditorVMesh* vmesh, const Vector3* pos, const Matrix3* orient, const EditorRenderParams* params) {
        if (stock_vmesh_pass_object(pos)->type != DedObjectType::DED_MESH) {
            stock_vmesh_pass_render_hook.call_target(vmesh, pos, orient, params);
        }
    },
};

CallHook<bool(const Vector3*, float, uint32_t)> stock_vmesh_pass_selection_sphere_hook{
    0x0041f211,
    [](const Vector3* center, float radius, uint32_t mode) {
        DedObject* obj = stock_vmesh_pass_object(center);
        if (obj->type == DedObjectType::DED_MESH) {
            radius *= static_cast<DedMesh*>(obj)->draw_scale;
        }
        return stock_vmesh_pass_selection_sphere_hook.call_target(center, radius, mode);
    },
};

// .vfx part draws invert their instance transform with the orient's transpose, which a scaled orient breaks.
// Draw with the orthonormal orient and the part's object-space data scaled instead, as the game does.
FunHook<void __fastcall(EditorVfxPart*, int, float, Vector3*, Matrix3*)> vfx_part_render_hook{
    0x004FB060,
    [](EditorVfxPart* part, int edx, float frame, Vector3* pos, Matrix3* orient) FASTCALL_LAMBDA {
        const float scale = orient ? alpine_mesh_scale::orient_scale(*orient) : 1.0f;
        if (scale == 1.0f || !part->chunk) {
            vfx_part_render_hook.call_target(part, edx, frame, pos, orient);
            return;
        }
        Matrix3 unit_orient = alpine_mesh_scale::scale_orient(*orient, 1.0f / scale);
        alpine_mesh_scale::ScopedVfxPartScale scaled_part{*part, scale};
        vfx_part_render_hook.call_target(part, edx, frame, pos, &unit_orient);
    },
};

static int g_missing_class_icon_handle = -1;
static int g_missing_mesh_icon_handle = -1;

// Clutter, entities and items without a mesh would otherwise be invisible.
FunHook<int __fastcall(CDedLevel*, int, DedObject*)> object_icon_hook{
    0x0041FD50,
    [](CDedLevel* level, int edx, DedObject* obj) FASTCALL_LAMBDA {
        if (obj->vmesh
            || (obj->type != DedObjectType::DED_CLUTTER && obj->type != DedObjectType::DED_ENTITY
                && obj->type != DedObjectType::DED_ITEM)) {
            return object_icon_hook.call_target(level, edx, obj);
        }
        if (level_has_object_class(level, obj->class_name, obj->type)) {
            if (g_missing_mesh_icon_handle < 0) {
                g_missing_mesh_icon_handle = bm_load("Icon_AFMissingMesh.tga", -1, 1);
            }
            return g_missing_mesh_icon_handle;
        }
        if (g_missing_class_icon_handle < 0) {
            g_missing_class_icon_handle = bm_load("Icon_AFMissingClass.tga", -1, 1);
        }
        return g_missing_class_icon_handle;
    },
};

// Hook into the editor's 3D render function to render Alpine objects.
// Inject after the main object render loop in FUN_0041f6d0, before the icon pass.
CodeInjection alpine_render_patch{
    0x0041f9b2,
    [](auto& regs) {
        auto* level = CDedLevel::Get();
        if (!level) return;

        sun_arrow_sync(level);

        mesh_render(level);
        note_render(level);
        corona_render(level);
        bag_render(level);
        weather_region_render(level);
        vehicle_factory_render(level);
        projection_camera_render(level);
        rope_emitter_render(level);
        terrain_render(level);
        directional_light_render(level);
        waypoint_helper_render(level);
        ambience_region_render(level);
        reflection_probe_render(level);
        sun_arrow_render(level);
        mover_path_render(level);
        placement_panel_render_ghost();
    },
};

// ─── Select Objects / Hide Objects ──────────────────────────────────────────

const char* get_type_display_name(DedObjectType type)
{
    switch (type) {
        case DedObjectType::DED_CLUTTER:            return "Clutter";
        case DedObjectType::DED_ENTITY:             return "Entity";
        case DedObjectType::DED_ITEM:               return "Item";
        case DedObjectType::DED_RESPAWN_POINT:      return "Respawn Point";
        case DedObjectType::DED_TRIGGER:            return "Trigger";
        case DedObjectType::DED_AMBIENT_SOUND:      return "Ambient Sound";
        case DedObjectType::DED_LIGHT:              return "Light";
        case DedObjectType::DED_GEO_REGION:         return "Geo Region";
        case DedObjectType::DED_NAV_POINT:          return "Nav Point";
        case DedObjectType::DED_EVENT:              return "Event";
        case DedObjectType::DED_CUTSCENE_CAMERA:    return "Cutscene Camera";
        case DedObjectType::DED_CUTSCENE_PATH_NODE: return "Cutscene Path Node";
        case DedObjectType::DED_PARTICLE_EMITTER:   return "Particle Emitter";
        case DedObjectType::DED_GAS_REGION:         return "Gas Region";
        case DedObjectType::DED_ROOM_EFFECT:        return "Room Effect";
        case DedObjectType::DED_EAX_EFFECT:         return "EAX Effect";
        case DedObjectType::DED_CLIMBING_REGION:    return "Climbing Region";
        case DedObjectType::DED_DECAL:              return "Decal";
        case DedObjectType::DED_BOLT_EMITTER:       return "Bolt Emitter";
        case DedObjectType::DED_TARGET:             return "Target";
        case DedObjectType::DED_KEYFRAME:           return "Keyframe";
        case DedObjectType::DED_PUSH_REGION:        return "Push Region";
        case DedObjectType::DED_MESH:               return "Mesh";
        case DedObjectType::DED_NOTE:               return "Note";
        case DedObjectType::DED_CORONA:             return "Corona";
        case DedObjectType::DED_BAG:                return "Bag";
        case DedObjectType::DED_WEATHER_REGION:     return "Weather Region";
        case DedObjectType::DED_VEHICLE_FACTORY:    return "Vehicle Factory";
        case DedObjectType::DED_PROJECTION_CAMERA:  return "Projection Camera";
        case DedObjectType::DED_ROPE_EMITTER:       return "Rope Emitter";
        case DedObjectType::DED_TERRAIN:            return "Terrain";
        case DedObjectType::DED_DIRECTIONAL_LIGHT:  return "Directional Light";
        case DedObjectType::DED_SUN_ARROW:          return "Sun";
        case DedObjectType::DED_WAYPOINT_HELPER:    return "Waypoint Helper";
        case DedObjectType::DED_AMBIENCE_REGION:    return "Ambience Region";
        case DedObjectType::DED_REFLECTION_PROBE:   return "Reflection Probe";
        default:                                    return "Unknown";
    }
}

// ─── Select Objects / Show-Hide Objects (matches stock two-panel layout) ─────

// Type filter entries — alphabetical, matching stock + Alpine types
static const struct { DedObjectType type; const char* label; } g_type_filters[] = {
    {DedObjectType::DED_AMBIENCE_REGION,  "Ambience Regions"},
    {DedObjectType::DED_AMBIENT_SOUND,    "Ambient Sounds"},
    {DedObjectType::DED_BAG,              "Bags"},
    {DedObjectType::DED_BOLT_EMITTER,     "Bolt Emitters"},
    {DedObjectType::DED_CLIMBING_REGION,  "Climbing Regions"},
    {DedObjectType::DED_CLUTTER,          "Clutter"},
    {DedObjectType::DED_CORONA,           "Coronas"},
    {DedObjectType::DED_CUTSCENE_CAMERA,  "Cutscene Cameras"},
    {DedObjectType::DED_DECAL,            "Decals"},
    {DedObjectType::DED_DIRECTIONAL_LIGHT, "Directional Lights"},
    {DedObjectType::DED_EAX_EFFECT,       "EAX Effects"},
    {DedObjectType::DED_ENTITY,           "Entities"},
    {DedObjectType::DED_EVENT,            "Events"},
    {DedObjectType::DED_GAS_REGION,       "Gas Regions"},
    {DedObjectType::DED_GEO_REGION,       "Geo Regions"},
    {DedObjectType::DED_ITEM,             "Items"},
    {DedObjectType::DED_KEYFRAME,         "Keyframes"},
    {DedObjectType::DED_LIGHT,            "Lights"},
    {DedObjectType::DED_MESH,             "Meshes"},
    {DedObjectType::DED_NAV_POINT,        "Nav Points"},
    {DedObjectType::DED_NOTE,             "Notes"},
    {DedObjectType::DED_PARTICLE_EMITTER, "Particle Emitters"},
    {DedObjectType::DED_PROJECTION_CAMERA, "Projection Cameras"},
    {DedObjectType::DED_PUSH_REGION,      "Push Regions"},
    {DedObjectType::DED_REFLECTION_PROBE, "Reflection Probes"},
    {DedObjectType::DED_RESPAWN_POINT,    "Respawns"},
    {DedObjectType::DED_ROOM_EFFECT,      "Room Effects"},
    {DedObjectType::DED_ROPE_EMITTER,     "Rope Emitters"},
    {DedObjectType::DED_TARGET,           "Targets"},
    {DedObjectType::DED_TERRAIN,          "Terrains"},
    {DedObjectType::DED_TRIGGER,          "Triggers"},
    {DedObjectType::DED_VEHICLE_FACTORY,  "Vehicle Factories"},
    {DedObjectType::DED_WAYPOINT_HELPER,  "Waypoint Helpers"},
    {DedObjectType::DED_WEATHER_REGION,   "Weather Regions"},
};
constexpr int g_num_type_filters = sizeof(g_type_filters) / sizeof(g_type_filters[0]);
// The Show In List group box (IDD_TYPE_FILTER) and the IDC_TYPE_FILTER_CB_BASE id range are sized for this many.
constexpr int g_max_type_filters = 34;
static_assert(g_num_type_filters <= g_max_type_filters);

// Persistent filter checkbox state across dialog invocations (within same session)
static bool g_filter_state_initialized = false;
static bool g_filter_states[g_max_type_filters] = {}; // indexed by g_type_filters position

// Persistent "Sort" selection across dialog invocations (within same session)
static int g_display_sort_mode = 0; // 0 = by name, 1 = by UID
static bool g_display_group_by_type = false;

struct ObjectEntry {
    DedObject* obj;
    std::string text; // "CLASS_NAME : SCRIPT_NAME (UID)"
    DedObjectType type;
    bool initially_visible; // for Hide mode: was not hidden when dialog opened
    bool initially_selected; // for Select mode: was selected when dialog opened
};

struct TypeFilterDialogData {
    const char* title;
    bool hide_mode;     // false = Select (multi-select), true = Show/Hide (checkboxes)
    bool updating_checks; // guard against recursive LVN_ITEMCHANGED
    CDedLevel* level;
    std::vector<ObjectEntry> all_objects;
    HWND filter_cbs[g_max_type_filters]; // checkbox HWNDs for "Show In List"
    int sort_mode;       // 0 = by name, 1 = by UID
    bool group_by_type;  // when true, group rows by type (with headers); sort_mode orders within each group
    std::vector<DedObject*> result_objects;
    HWND to_mesh_btn = nullptr; // "To Mesh Object" button (select mode only)
    HWND to_brush_btn = nullptr; // "To Brush" button (select mode only)
    HFONT bold_font = nullptr;  // bold variant for type-group header rows
    bool conversion_buttons_queued = false;
};

// Collect all objects from master_objects, which also holds every mover's keyframes
static void collect_all_objects(CDedLevel* level, bool include_hidden,
    std::vector<ObjectEntry>& out)
{
    out.clear();

    // Build set of currently selected objects for pre-selection
    std::set<DedObject*> selected_set;
    auto& sel = level->selection;
    for (int i = 0; i < sel.size; i++)
        selected_set.insert(sel.data_ptr[i]);

    auto add_obj = [&](DedObject* obj) {
        if (!obj) return;
        if (!include_hidden && obj->hidden_in_editor) return;
        char buf[256];
        // Only these types save a class. RED gives any other object placed from the tree that item's text as its
        // class_name ("Multiplayer Respawn Point"), which the level file does not keep
        const bool has_class = obj->type == DedObjectType::DED_CLUTTER || obj->type == DedObjectType::DED_ENTITY
            || obj->type == DedObjectType::DED_ITEM || obj->type == DedObjectType::DED_EVENT;
        const char* cls = has_class ? obj->class_name.c_str() : "";
        if (!cls[0])
            cls = get_type_display_name(obj->type);
        const char* scr = obj->script_name.c_str();
        if (scr[0])
            snprintf(buf, sizeof(buf), "%s : %s (%d)", cls, scr, obj->uid);
        else
            snprintf(buf, sizeof(buf), "%s (%d)", cls, obj->uid);
        out.push_back({obj, buf, obj->type, !obj->hidden_in_editor, selected_set.count(obj) > 0});
    };

    auto& master = level->master_objects;
    for (int i = 0; i < master.size; i++)
        add_obj(master.data_ptr[i]);
}

static void count_objects_by_type(CDedLevel* level, int counts[])
{
    for (int i = 0; i < g_num_type_filters; i++)
        counts[i] = 0;

    auto bump = [&](DedObject* obj) {
        if (!obj) return;
        for (int i = 0; i < g_num_type_filters; i++) {
            if (g_type_filters[i].type == obj->type) {
                counts[i]++;
                break;
            }
        }
    };

    auto& master = level->master_objects;
    for (int i = 0; i < master.size; i++)
        bump(master.data_ptr[i]);
}

// Plural group label for a type, matching the "Show In List" filter labels.
// Falls back to the singular display name for types absent from the filter list.
static const char* get_type_group_label(DedObjectType type)
{
    for (int i = 0; i < g_num_type_filters; i++) {
        if (g_type_filters[i].type == type)
            return g_type_filters[i].label;
    }
    return get_type_display_name(type);
}

// Check if a type is visible in the "Show In List" filter
static bool is_type_filtered_in(TypeFilterDialogData* data, DedObjectType type)
{
    for (int i = 0; i < g_num_type_filters; i++) {
        if (g_type_filters[i].type == type)
            return SendMessage(data->filter_cbs[i], BM_GETCHECK, 0, 0) == BST_CHECKED;
    }
    return true; // types not in filter list are always shown
}

// Rebuild the left object list based on current filters and sort mode
static void refresh_object_list(HWND hwnd, TypeFilterDialogData* data)
{
    HWND list = GetDlgItem(hwnd, IDC_TYPE_FILTER_LIST);

    // Save check/selection states before clearing
    std::map<DedObject*, bool> check_states;
    std::map<DedObject*, bool> sel_states;
    {
        int count = ListView_GetItemCount(list);
        for (int i = 0; i < count; i++) {
            LVITEM lvi = {};
            lvi.mask = LVIF_PARAM;
            lvi.iItem = i;
            ListView_GetItem(list, &lvi);
            if (!lvi.lParam) continue;
            auto* obj = reinterpret_cast<DedObject*>(lvi.lParam);
            if (data->hide_mode)
                check_states[obj] = ListView_GetCheckState(list, i) != 0;
            else
                sel_states[obj] = (ListView_GetItemState(list, i, LVIS_SELECTED) & LVIS_SELECTED) != 0;
        }
    }

    // Filter
    std::vector<const ObjectEntry*> filtered;
    for (auto& e : data->all_objects) {
        if (is_type_filtered_in(data, e.type))
            filtered.push_back(&e);
    }

    const bool by_uid = (data->sort_mode == 1);
    auto within = [by_uid](const ObjectEntry* a, const ObjectEntry* b) {
        return by_uid ? (a->obj->uid < b->obj->uid) : (a->text < b->text);
    };
    if (data->group_by_type) {
        std::sort(filtered.begin(), filtered.end(), [&](auto* a, auto* b) {
            int c = strcmp(get_type_group_label(a->type), get_type_group_label(b->type));
            if (c != 0) return c < 0;
            return within(a, b);
        });
    } else {
        std::sort(filtered.begin(), filtered.end(), within);
    }

    SendMessage(list, WM_SETREDRAW, FALSE, 0);
    ListView_DeleteAllItems(list);
    const bool group_by_type = data->group_by_type;
    DedObjectType last_type{};
    bool have_last = false;
    int row = 0;
    for (size_t i = 0; i < filtered.size(); i++) {
        const ObjectEntry* e = filtered[i];

        if (group_by_type && (!have_last || e->type != last_type)) {
            LVITEM hdr = {};
            hdr.mask = LVIF_TEXT | LVIF_PARAM;
            hdr.iItem = row;
            hdr.pszText = const_cast<char*>(get_type_group_label(e->type));
            hdr.lParam = 0; // marks a header row: no object, not selectable
            ListView_InsertItem(list, &hdr);
            if (data->hide_mode) // headers have no meaningful check state
                ListView_SetItemState(list, row, INDEXTOSTATEIMAGEMASK(0), LVIS_STATEIMAGEMASK);
            row++;
        }
        last_type = e->type;
        have_last = true;

        LVITEM item = {};
        item.mask = LVIF_TEXT | LVIF_PARAM;
        item.iItem = row;
        item.pszText = const_cast<char*>(e->text.c_str());
        item.lParam = reinterpret_cast<LPARAM>(e->obj);
        ListView_InsertItem(list, &item);

        if (data->hide_mode) {
            // Restore check state
            auto it = check_states.find(e->obj);
            bool checked = (it != check_states.end()) ? it->second : e->initially_visible;
            ListView_SetCheckState(list, row, checked);
        } else {
            // Restore selection state, or use initial selection from editor
            auto it = sel_states.find(e->obj);
            bool selected = (it != sel_states.end()) ? it->second : e->initially_selected;
            if (selected)
                ListView_SetItemState(list, row, LVIS_SELECTED, LVIS_SELECTED);
        }
        row++;
    }
    SendMessage(list, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(list, nullptr, TRUE);
}

// Get the object bound to a ListView row, or nullptr for type-group header rows.
static DedObject* lv_get_obj(HWND list, int idx)
{
    LVITEM lvi = {};
    lvi.mask = LVIF_PARAM;
    lvi.iItem = idx;
    if (!ListView_GetItem(list, &lvi)) return nullptr;
    return reinterpret_cast<DedObject*>(lvi.lParam);
}

// ─── ListView subclass for click-drag multi-select ──────────────────────────
// Stock editor used CListBox with LBS_EXTENDEDSEL which natively supports
// click-drag selection. ListView doesn't support this, so we subclass to
// handle mouse drag and select the range from anchor to current item.

static WNDPROC g_orig_listview_proc = nullptr;
static int g_drag_anchor = -1;
static bool g_drag_active = false;
static int g_drag_last_idx = -1;
static UINT_PTR g_scroll_timer = 0;
static constexpr UINT_PTR SCROLL_TIMER_ID = 9001;
static constexpr int SCROLL_INTERVAL_MS = 50;

static void drag_update_selection(HWND hwnd, int current_idx)
{
    if (current_idx < 0 || g_drag_anchor < 0 || current_idx == g_drag_last_idx) return;
    g_drag_last_idx = current_idx;

    int lo = std::min(g_drag_anchor, current_idx);
    int hi = std::max(g_drag_anchor, current_idx);
    int count = ListView_GetItemCount(hwnd);

    SendMessage(hwnd, WM_SETREDRAW, FALSE, 0);
    for (int i = 0; i < count; i++) {
        UINT want = (i >= lo && i <= hi) ? LVIS_SELECTED : 0;
        if (want && !lv_get_obj(hwnd, i)) want = 0; // never select header rows
        ListView_SetItemState(hwnd, i, want, LVIS_SELECTED);
    }
    SendMessage(hwnd, WM_SETREDRAW, TRUE, 0);
    RedrawWindow(hwnd, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW);

    ListView_EnsureVisible(hwnd, current_idx, FALSE);
}

static int drag_hit_test_with_scroll(HWND hwnd, int y)
{
    RECT rc;
    GetClientRect(hwnd, &rc);
    int count = ListView_GetItemCount(hwnd);
    if (y < rc.top) {
        int top = ListView_GetTopIndex(hwnd);
        return std::max(0, top - 1);
    }
    if (y >= rc.bottom) {
        int top = ListView_GetTopIndex(hwnd);
        int per_page = ListView_GetCountPerPage(hwnd);
        return std::min(count - 1, top + per_page);
    }
    LVHITTESTINFO ht = {};
    ht.pt = {rc.left + (rc.right - rc.left) / 2, y};
    return ListView_HitTest(hwnd, &ht);
}

static LRESULT CALLBACK ListViewDragSelectProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    switch (msg) {
    case WM_LBUTTONDOWN: {
        if (wparam & (MK_SHIFT | MK_CONTROL)) break;
        LVHITTESTINFO ht = {};
        ht.pt = {GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
        int idx = ListView_HitTest(hwnd, &ht);
        if (idx >= 0) {
            // Let checkbox clicks pass through to default handler
            if (ht.flags & LVHT_ONITEMSTATEICON)
                break;

            // Ignore clicks on type-group header rows (no associated object)
            if (!lv_get_obj(hwnd, idx))
                return 0;

            int count = ListView_GetItemCount(hwnd);
            SendMessage(hwnd, WM_SETREDRAW, FALSE, 0);
            for (int i = 0; i < count; i++)
                ListView_SetItemState(hwnd, i, 0, LVIS_SELECTED);
            ListView_SetItemState(hwnd, idx, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
            SendMessage(hwnd, WM_SETREDRAW, TRUE, 0);
            RedrawWindow(hwnd, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW);

            g_drag_anchor = idx;
            g_drag_last_idx = idx;
            g_drag_active = true;
            SetCapture(hwnd);
            return 0;
        }
        break;
    }
    case WM_MOUSEMOVE: {
        if (!g_drag_active || !(wparam & MK_LBUTTON)) break;
        int y = GET_Y_LPARAM(lparam);
        int idx = drag_hit_test_with_scroll(hwnd, y);
        drag_update_selection(hwnd, idx);

        RECT rc;
        GetClientRect(hwnd, &rc);
        if (y < rc.top || y >= rc.bottom) {
            if (!g_scroll_timer)
                g_scroll_timer = SetTimer(hwnd, SCROLL_TIMER_ID, SCROLL_INTERVAL_MS, nullptr);
        } else if (g_scroll_timer) {
            KillTimer(hwnd, SCROLL_TIMER_ID);
            g_scroll_timer = 0;
        }
        return 0;
    }
    case WM_TIMER: {
        if (wparam == SCROLL_TIMER_ID && g_drag_active) {
            POINT pt;
            GetCursorPos(&pt);
            ScreenToClient(hwnd, &pt);
            int idx = drag_hit_test_with_scroll(hwnd, pt.y);
            drag_update_selection(hwnd, idx);
            return 0;
        }
        break;
    }
    case WM_LBUTTONUP:
        if (g_drag_active) {
            g_drag_active = false;
            if (g_scroll_timer) { KillTimer(hwnd, SCROLL_TIMER_ID); g_scroll_timer = 0; }
            ReleaseCapture();
            return 0;
        }
        break;
    case WM_CAPTURECHANGED:
        g_drag_active = false;
        if (g_scroll_timer) { KillTimer(hwnd, SCROLL_TIMER_ID); g_scroll_timer = 0; }
        break;
    }
    return CallWindowProc(g_orig_listview_proc, hwnd, msg, wparam, lparam);
}

// Update "To Mesh Object" button: enabled when all selected items are clutter or entity
static void update_to_mesh_button(HWND hwnd, TypeFilterDialogData* data)
{
    if (!data || !data->to_mesh_btn) return;
    HWND list = GetDlgItem(hwnd, IDC_TYPE_FILTER_LIST);
    bool any_selected = false;
    bool all_convertible = true;
    int idx = -1;
    while ((idx = ListView_GetNextItem(list, idx, LVNI_SELECTED)) >= 0) {
        any_selected = true;
        LVITEM lvi = {};
        lvi.mask = LVIF_PARAM;
        lvi.iItem = idx;
        ListView_GetItem(list, &lvi);
        if (lvi.lParam) {
            auto* obj = reinterpret_cast<DedObject*>(lvi.lParam);
            if (obj->type != DedObjectType::DED_CLUTTER &&
                obj->type != DedObjectType::DED_ENTITY) {
                all_convertible = false;
                break;
            }
        }
    }
    EnableWindow(data->to_mesh_btn, any_selected && all_convertible);
}

// Update "To Brush" button: enabled when every selected item is a mesh object
static void update_to_brush_button(HWND hwnd, TypeFilterDialogData* data)
{
    if (!data || !data->to_brush_btn) return;
    HWND list = GetDlgItem(hwnd, IDC_TYPE_FILTER_LIST);
    bool any_selected = false;
    bool all_convertible = true;
    int idx = -1;
    while ((idx = ListView_GetNextItem(list, idx, LVNI_SELECTED)) >= 0) {
        any_selected = true;
        LVITEM lvi = {};
        lvi.mask = LVIF_PARAM;
        lvi.iItem = idx;
        ListView_GetItem(list, &lvi);
        if (lvi.lParam) {
            auto* obj = reinterpret_cast<DedObject*>(lvi.lParam);
            if (obj->type != DedObjectType::DED_MESH) {
                all_convertible = false;
                break;
            }
        }
    }
    EnableWindow(data->to_brush_btn, any_selected && all_convertible);
}

constexpr UINT wm_update_conversion_buttons = WM_APP + 1;

// Selection loops change one row at a time and both buttons scan the whole selection, so they update once after
static void queue_conversion_button_update(HWND hwnd, TypeFilterDialogData* data)
{
    if (!data->conversion_buttons_queued) {
        data->conversion_buttons_queued = PostMessage(hwnd, wm_update_conversion_buttons, 0, 0) != FALSE;
    }
}

static INT_PTR CALLBACK TypeFilterDlgProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    auto* data = reinterpret_cast<TypeFilterDialogData*>(GetWindowLongPtr(hwnd, GWLP_USERDATA));

    switch (msg) {
    case WM_INITDIALOG: {
        data = reinterpret_cast<TypeFilterDialogData*>(lparam);
        SetWindowLongPtr(hwnd, GWLP_USERDATA, lparam);
        SetWindowText(hwnd, data->title);

        // Configure ListView
        HWND list = GetDlgItem(hwnd, IDC_TYPE_FILTER_LIST);
        // Add LVS_SHOWSELALWAYS so selections remain visible when buttons have focus
        LONG style = GetWindowLong(list, GWL_STYLE);
        SetWindowLong(list, GWL_STYLE, style | LVS_SHOWSELALWAYS);
        DWORD ex_style = LVS_EX_FULLROWSELECT;
        if (data->hide_mode) ex_style |= LVS_EX_CHECKBOXES;
        ListView_SetExtendedListViewStyle(list, ex_style);

        // Subclass for click-drag multi-select (replicates LBS_EXTENDEDSEL behavior)
        g_orig_listview_proc = reinterpret_cast<WNDPROC>(
            SetWindowLongPtr(list, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(ListViewDragSelectProc)));
        g_drag_active = false;
        g_drag_anchor = -1;
        g_drag_last_idx = -1;
        g_scroll_timer = 0;

        RECT lr;
        GetClientRect(list, &lr);
        LVCOLUMN col = {};
        col.mask = LVCF_WIDTH;
        col.cx = lr.right - lr.left - GetSystemMetrics(SM_CXVSCROLL);
        ListView_InsertColumn(list, 0, &col);

        // Initialize persistent filter state on first use
        if (!g_filter_state_initialized) {
            for (int i = 0; i < g_num_type_filters; i++)
                g_filter_states[i] = true;
            g_filter_state_initialized = true;
        }

        // Count objects of each type so the count can be shown after each label
        int type_counts[g_num_type_filters];
        count_objects_by_type(data->level, type_counts);

        // Create "Show In List" checkboxes dynamically (positions in DLU, converted to pixels)
        HFONT font = reinterpret_cast<HFONT>(SendMessage(hwnd, WM_GETFONT, 0, 0));

        // Bold variant of the dialog font, used to custom-draw type-group headers
        {
            LOGFONT lf = {};
            if (font && GetObject(font, sizeof(lf), &lf)) {
                lf.lfWeight = FW_BOLD;
                data->bold_font = CreateFontIndirect(&lf);
            }
        }
        for (int i = 0; i < g_num_type_filters; i++) {
            RECT rc = {230, static_cast<LONG>(12 + i * 9),
                        230 + 114, static_cast<LONG>(12 + i * 9 + 8)};
            MapDialogRect(hwnd, &rc);
            char cb_label[128];
            snprintf(cb_label, sizeof(cb_label), "%s (%d)",
                g_type_filters[i].label, type_counts[i]);
            data->filter_cbs[i] = CreateWindow(
                "BUTTON", cb_label,
                WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX,
                rc.left, rc.top, rc.right - rc.left, rc.bottom - rc.top,
                hwnd,
                reinterpret_cast<HMENU>(static_cast<uintptr_t>(IDC_TYPE_FILTER_CB_BASE + i)),
                nullptr, nullptr);
            SendMessage(data->filter_cbs[i], WM_SETFONT, reinterpret_cast<WPARAM>(font), FALSE);
            SendMessage(data->filter_cbs[i], BM_SETCHECK,
                g_filter_states[i] ? BST_CHECKED : BST_UNCHECKED, 0);
        }

        // Create "Check All" and "Uncheck All" buttons below the groupbox bottom border
        {
            RECT rc1 = {230, 324, 230 + 52, 324 + 14};
            RECT rc2 = {284, 324, 284 + 52, 324 + 14};
            MapDialogRect(hwnd, &rc1);
            MapDialogRect(hwnd, &rc2);
            HWND btn_check = CreateWindow(
                "BUTTON", "Check All", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                rc1.left, rc1.top, rc1.right - rc1.left, rc1.bottom - rc1.top,
                hwnd, reinterpret_cast<HMENU>(static_cast<uintptr_t>(IDC_TYPE_FILTER_CHECK_ALL)),
                nullptr, nullptr);
            SendMessage(btn_check, WM_SETFONT, reinterpret_cast<WPARAM>(font), FALSE);
            HWND btn_uncheck = CreateWindow(
                "BUTTON", "Uncheck All", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                rc2.left, rc2.top, rc2.right - rc2.left, rc2.bottom - rc2.top,
                hwnd, reinterpret_cast<HMENU>(static_cast<uintptr_t>(IDC_TYPE_FILTER_UNCHECK_ALL)),
                nullptr, nullptr);
            SendMessage(btn_uncheck, WM_SETFONT, reinterpret_cast<WPARAM>(font), FALSE);
        }

        // Restore the "Sort" selection from the last dialog use this session.
        data->sort_mode = g_display_sort_mode;
        data->group_by_type = g_display_group_by_type;
        SendDlgItemMessage(hwnd, IDC_TYPE_FILTER_SORT_NAME, BM_SETCHECK,
            data->sort_mode == 0 ? BST_CHECKED : BST_UNCHECKED, 0);
        SendDlgItemMessage(hwnd, IDC_TYPE_FILTER_SORT_UID, BM_SETCHECK,
            data->sort_mode == 1 ? BST_CHECKED : BST_UNCHECKED, 0);
        SendDlgItemMessage(hwnd, IDC_TYPE_FILTER_GROUP_TYPE, BM_SETCHECK,
            data->group_by_type ? BST_CHECKED : BST_UNCHECKED, 0);

        // Create "To Mesh Object" button in select mode
        if (!data->hide_mode) {
            RECT rc_mesh = {350, 175, 350 + 55, 175 + 14};
            MapDialogRect(hwnd, &rc_mesh);
            data->to_mesh_btn = CreateWindow(
                "BUTTON", "To Mesh Object", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                rc_mesh.left, rc_mesh.top, rc_mesh.right - rc_mesh.left, rc_mesh.bottom - rc_mesh.top,
                hwnd, reinterpret_cast<HMENU>(static_cast<uintptr_t>(IDC_TYPE_FILTER_TO_MESH)),
                nullptr, nullptr);
            SendMessage(data->to_mesh_btn, WM_SETFONT, reinterpret_cast<WPARAM>(font), FALSE);
            EnableWindow(data->to_mesh_btn, FALSE);

            RECT rc_brush = {350, 193, 350 + 55, 193 + 14};
            MapDialogRect(hwnd, &rc_brush);
            data->to_brush_btn = CreateWindow(
                "BUTTON", "To Brush", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                rc_brush.left, rc_brush.top, rc_brush.right - rc_brush.left, rc_brush.bottom - rc_brush.top,
                hwnd, reinterpret_cast<HMENU>(static_cast<uintptr_t>(IDC_TYPE_FILTER_TO_BRUSH)),
                nullptr, nullptr);
            SendMessage(data->to_brush_btn, WM_SETFONT, reinterpret_cast<WPARAM>(font), FALSE);
            EnableWindow(data->to_brush_btn, FALSE);
        }

        if (data->hide_mode) {
            // Hide Jump To / View From in Hide mode
            ShowWindow(GetDlgItem(hwnd, IDC_TYPE_FILTER_JUMP_TO), SW_HIDE);
            ShowWindow(GetDlgItem(hwnd, IDC_TYPE_FILTER_VIEW_FROM), SW_HIDE);
            // Rename buttons for hide mode
            SetDlgItemText(hwnd, IDC_TYPE_FILTER_ALL, "Unhide All");
            SetDlgItemText(hwnd, IDC_TYPE_FILTER_INVERT, "Invert Visibility");
            // Create "Hide All" button below "Unhide All"
            RECT rc_hide = {350, 68, 350 + 55, 68 + 14};
            MapDialogRect(hwnd, &rc_hide);
            HWND btn_hide_all = CreateWindow(
                "BUTTON", "Hide All", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                rc_hide.left, rc_hide.top, rc_hide.right - rc_hide.left, rc_hide.bottom - rc_hide.top,
                hwnd, reinterpret_cast<HMENU>(static_cast<uintptr_t>(IDC_TYPE_FILTER_HIDE_ALL)),
                nullptr, nullptr);
            SendMessage(btn_hide_all, WM_SETFONT, reinterpret_cast<WPARAM>(font), FALSE);
            // Move "Invert Visibility" down to make room
            RECT rc_invert = {350, 86, 350 + 55, 86 + 14};
            MapDialogRect(hwnd, &rc_invert);
            SetWindowPos(GetDlgItem(hwnd, IDC_TYPE_FILTER_INVERT), nullptr,
                rc_invert.left, rc_invert.top, rc_invert.right - rc_invert.left,
                rc_invert.bottom - rc_invert.top, SWP_NOZORDER);
        }

        // Collect objects and populate
        collect_all_objects(data->level, data->hide_mode, data->all_objects);
        refresh_object_list(hwnd, data);

        return TRUE;
    }

    case WM_COMMAND: {
        int id = LOWORD(wparam);
        int notify = HIWORD(wparam);

        // "Show In List" checkbox toggled → refresh list
        if (id >= IDC_TYPE_FILTER_CB_BASE &&
            id < IDC_TYPE_FILTER_CB_BASE + g_num_type_filters &&
            notify == BN_CLICKED) {
            refresh_object_list(hwnd, data);
            return TRUE;
        }

        // Sort radio changed
        if ((id == IDC_TYPE_FILTER_SORT_NAME || id == IDC_TYPE_FILTER_SORT_UID) &&
            notify == BN_CLICKED) {
            data->sort_mode = (id == IDC_TYPE_FILTER_SORT_UID) ? 1 : 0;
            g_display_sort_mode = data->sort_mode; // remember for next dialog open
            refresh_object_list(hwnd, data);
            return TRUE;
        }

        // "Group by type" checkbox toggled
        if (id == IDC_TYPE_FILTER_GROUP_TYPE && notify == BN_CLICKED) {
            data->group_by_type =
                SendMessage(reinterpret_cast<HWND>(lparam), BM_GETCHECK, 0, 0) == BST_CHECKED;
            g_display_group_by_type = data->group_by_type; // remember for next dialog open
            refresh_object_list(hwnd, data);
            return TRUE;
        }

        switch (id) {
        case IDC_TYPE_FILTER_JUMP_TO:
        case IDC_TYPE_FILTER_VIEW_FROM: {
            // Move camera to/near the first selected object
            HWND list = GetDlgItem(hwnd, IDC_TYPE_FILTER_LIST);
            int sel_idx = ListView_GetNextItem(list, -1, LVNI_SELECTED);
            if (sel_idx >= 0) {
                LVITEM lvi = {};
                lvi.mask = LVIF_PARAM;
                lvi.iItem = sel_idx;
                ListView_GetItem(list, &lvi);
                if (lvi.lParam) {
                    auto* obj = reinterpret_cast<DedObject*>(lvi.lParam);
                    auto* vp = get_active_viewport();
                    if (vp && vp->view_data) {
                        if (id == IDC_TYPE_FILTER_VIEW_FROM) {
                            vp->view_data->camera_pos = obj->pos;
                            vp->view_data->camera_orient = obj->orient;
                        } else {
                            // Position camera 5 units behind the object
                            auto& vd = *vp->view_data;
                            auto& fwd = vd.camera_orient.fvec;
                            vd.camera_pos.x = obj->pos.x - fwd.x * 5.0f;
                            vd.camera_pos.y = obj->pos.y - fwd.y * 5.0f;
                            vd.camera_pos.z = obj->pos.z - fwd.z * 5.0f;
                        }
                    }
                }
            }
            // Auto-close dialog with OK
            SendMessage(hwnd, WM_COMMAND, MAKEWPARAM(IDOK, BN_CLICKED),
                reinterpret_cast<LPARAM>(GetDlgItem(hwnd, IDOK)));
            return TRUE;
        }
        case IDOK: {
            HWND list = GetDlgItem(hwnd, IDC_TYPE_FILTER_LIST);
            data->result_objects.clear();
            int count = ListView_GetItemCount(list);
            for (int i = 0; i < count; i++) {
                bool include;
                if (data->hide_mode)
                    include = true; // collect ALL objects, check state determines visibility
                else
                    include = (ListView_GetItemState(list, i, LVIS_SELECTED) & LVIS_SELECTED) != 0;
                if (!include) continue;
                LVITEM lvi = {};
                lvi.mask = LVIF_PARAM;
                lvi.iItem = i;
                ListView_GetItem(list, &lvi);
                if (lvi.lParam) {
                    if (data->hide_mode) {
                        // Store check state in the object: checked = visible, unchecked = hidden
                        auto* obj = reinterpret_cast<DedObject*>(lvi.lParam);
                        bool checked = ListView_GetCheckState(list, i) != 0;
                        obj->hidden_in_editor = !checked;
                        if (obj->hidden_in_editor) {
                            remove_from_selection(data->level->selection, obj);
                            if (obj->type == DedObjectType::DED_LIGHT) {
                                *reinterpret_cast<uint8_t*>(
                                    reinterpret_cast<uintptr_t>(obj) + 0x3C) = 1;
                            }
                        }
                    } else {
                        data->result_objects.push_back(reinterpret_cast<DedObject*>(lvi.lParam));
                    }
                }
            }
            // Save filter state for next invocation
            for (int i = 0; i < g_num_type_filters; i++)
                g_filter_states[i] = SendMessage(data->filter_cbs[i], BM_GETCHECK, 0, 0) == BST_CHECKED;
            EndDialog(hwnd, IDOK);
            return TRUE;
        }
        case IDCANCEL:
            // Save filter state even on cancel
            for (int i = 0; i < g_num_type_filters; i++)
                g_filter_states[i] = SendMessage(data->filter_cbs[i], BM_GETCHECK, 0, 0) == BST_CHECKED;
            EndDialog(hwnd, IDCANCEL);
            return TRUE;

        case IDC_TYPE_FILTER_HIDE_ALL: {
            HWND list = GetDlgItem(hwnd, IDC_TYPE_FILTER_LIST);
            int count = ListView_GetItemCount(list);
            data->updating_checks = true;
            for (int i = 0; i < count; i++) {
                if (!lv_get_obj(list, i)) continue; // skip header rows
                ListView_SetCheckState(list, i, FALSE);
            }
            data->updating_checks = false;
            return TRUE;
        }
        case IDC_TYPE_FILTER_ALL: {
            HWND list = GetDlgItem(hwnd, IDC_TYPE_FILTER_LIST);
            int count = ListView_GetItemCount(list);
            if (data->hide_mode) {
                data->updating_checks = true;
                for (int i = 0; i < count; i++) {
                    if (!lv_get_obj(list, i)) continue; // skip header rows
                    ListView_SetCheckState(list, i, TRUE);
                }
                data->updating_checks = false;
            } else {
                for (int i = 0; i < count; i++) {
                    if (!lv_get_obj(list, i)) continue; // skip header rows
                    ListView_SetItemState(list, i, LVIS_SELECTED, LVIS_SELECTED);
                }
            }
            return TRUE;
        }
        case IDC_TYPE_FILTER_INVERT: {
            HWND list = GetDlgItem(hwnd, IDC_TYPE_FILTER_LIST);
            int count = ListView_GetItemCount(list);
            if (data->hide_mode) {
                data->updating_checks = true;
                for (int i = 0; i < count; i++) {
                    if (!lv_get_obj(list, i)) continue; // skip header rows
                    ListView_SetCheckState(list, i, !ListView_GetCheckState(list, i));
                }
                data->updating_checks = false;
            } else {
                for (int i = 0; i < count; i++) {
                    if (!lv_get_obj(list, i)) continue; // skip header rows
                    UINT s = ListView_GetItemState(list, i, LVIS_SELECTED);
                    ListView_SetItemState(list, i, s ^ LVIS_SELECTED, LVIS_SELECTED);
                }
            }
            return TRUE;
        }
        case IDC_TYPE_FILTER_TO_MESH: {
            // Convert selected clutter/entity objects to mesh objects
            HWND list = GetDlgItem(hwnd, IDC_TYPE_FILTER_LIST);
            std::vector<DedObject*> source_objs;
            int idx = -1;
            while ((idx = ListView_GetNextItem(list, idx, LVNI_SELECTED)) >= 0) {
                LVITEM lvi = {};
                lvi.mask = LVIF_PARAM;
                lvi.iItem = idx;
                ListView_GetItem(list, &lvi);
                if (lvi.lParam) {
                    auto* obj = reinterpret_cast<DedObject*>(lvi.lParam);
                    if (obj->type == DedObjectType::DED_CLUTTER ||
                        obj->type == DedObjectType::DED_ENTITY)
                        source_objs.push_back(obj);
                }
            }
            if (source_objs.empty()) return TRUE;

            auto* level = data->level;
            std::vector<DedMesh*> new_meshes;

            for (auto* obj : source_objs) {
                const char* cls = obj->class_name.c_str();

                // Look up class info and collect glare names
                const ClutterClassInfo* ci = nullptr;
                const EntityClassInfo* ei = nullptr;
                std::vector<std::string> glare_names;

                if (obj->type == DedObjectType::DED_CLUTTER) {
                    ci = clutter_tbl_find(cls);
                }
                else if (obj->type == DedObjectType::DED_ENTITY) {
                    ei = entity_tbl_find(cls);
                }

                // Get mesh filename: .tbl is authoritative (has extension),
                // vmesh filename is fallback (stock entities lack extensions)
                std::string filename_str;
                if (ci && !ci->v3d_filename.empty())
                    filename_str = ci->v3d_filename;
                else if (ei && !ei->v3d_filename.empty())
                    filename_str = ei->v3d_filename;
                if (filename_str.empty() && obj->vmesh) {
                    auto* vm = static_cast<EditorVMesh*>(obj->vmesh);
                    if (vm->filename[0] != '\0')
                        filename_str = vm->filename;
                }
                if (filename_str.empty()) continue;

                // Fix legacy extensions: v3d -> v3m, vcm -> v3c
                replace_ext_if(filename_str, "v3d", "v3m");
                replace_ext_if(filename_str, "vcm", "v3c");

                // Create mesh object
                auto* mesh = new DedMesh();
                memset(static_cast<DedObject*>(mesh), 0, sizeof(DedObject));
                mesh->vtbl = reinterpret_cast<void*>(ded_object_vtbl_addr);
                mesh->type = DedObjectType::DED_MESH;
                mesh->pos = obj->pos;
                mesh->orient = obj->orient;
                mesh->script_name.assign_0(obj->script_name.c_str());
                mesh->mesh_filename.assign_0(filename_str.c_str());
                mesh->uid = generate_uid();
                mesh->collision_mode = 2; // default: All (overridden below if class found)

                if (ci) {
                    mesh->collision_mode = ci->collision_mode();
                    mesh->material = ci->material;
                    auto& cp = mesh->clutter_props;
                    cp.life = ci->life;
                    cp.debris_filename = ci->debris_filename;
                    replace_ext_if(cp.debris_filename, "v3d", "v3m");
                    replace_ext_if(cp.debris_filename, "vcm", "v3c");
                    cp.debris_velocity = ci->debris_velocity;
                    cp.explosion_vclip = ci->explode_vclip;
                    cp.explosion_radius = ci->explode_radius;
                    for (int di = 0; di < 11; di++)
                        cp.damage_type_factors[di] = ci->damage_type_factors[di];

                    if (ci->life > -1.0f)
                        cp.is_clutter = true;

                    if (!ci->corpse_class_name.empty()) {
                        auto* corpse_ci = clutter_tbl_find(ci->corpse_class_name.c_str());
                        if (corpse_ci) {
                            std::string corpse_mesh = corpse_ci->v3d_filename;
                            replace_ext_if(corpse_mesh, "v3d", "v3m");
                            replace_ext_if(corpse_mesh, "vcm", "v3c");
                            cp.corpse_filename = corpse_mesh;
                            cp.corpse_material = static_cast<int8_t>(corpse_ci->material);
                            cp.corpse_collision = 2;
                        }
                    }

                    if (!ci->glare_name.empty())
                        glare_names.push_back(ci->glare_name);
                }
                else if (ei) {
                    mesh->collision_mode = ei->collision_mode();
                    mesh->material = ei->material;
                    auto& cp = mesh->clutter_props;
                    if (ei->life > -1.0f) {
                        cp.life = ei->life;
                        cp.is_clutter = true;
                    }
                    cp.debris_filename = ei->debris_filename;
                    replace_ext_if(cp.debris_filename, "v3d", "v3m");
                    replace_ext_if(cp.debris_filename, "vcm", "v3c");
                    cp.explosion_vclip = ei->explode_vclip;
                    cp.explosion_radius = ei->explode_radius;
                    for (int di = 0; di < 11; di++)
                        cp.damage_type_factors[di] = ei->damage_type_factors[di];
                    if (!ei->corpse_v3d_filename.empty()) {
                        std::string corpse_mesh = ei->corpse_v3d_filename;
                        replace_ext_if(corpse_mesh, "v3d", "v3m");
                        replace_ext_if(corpse_mesh, "vcm", "v3c");
                        cp.corpse_filename = corpse_mesh;
                        cp.corpse_material = -1; // inherit from base
                        cp.corpse_collision = 2;
                    }
                    glare_names = ei->corona_glare_names;

                    // Set stand animation so the mesh displays in idle pose
                    if (!ei->stand_anim.empty()) {
                        std::string anim = ei->stand_anim;
                        replace_ext_if(anim, "mvf", "rfa");
                        mesh->state_anim.assign_0(anim.c_str());
                    }
                }

                level->GetAlpineLevelProperties().mesh_objects.push_back(mesh);
                level->master_objects.add(static_cast<DedObject*>(mesh));
                mesh_load_vmesh(mesh);
                new_meshes.push_back(mesh);

                // Create child objects from mesh tag points
                auto* vm = static_cast<EditorVMesh*>(obj->vmesh);
                if (vm) {
                    // Coronas from corona_N tags
                    if (!glare_names.empty())
                        corona_create_from_mesh_tags(level, vm, obj->pos, obj->orient, glare_names);

                    // Thruster VFX meshes from thruster_N tags
                    if (ei && !ei->thruster_vfx_names.empty()) {
                        for (int ti = 0; ; ti++) {
                            char tag_name[32];
                            snprintf(tag_name, sizeof(tag_name), "thruster_%d", ti + 1);
                            int tag_idx = vmesh_find_tag_by_name(vm, tag_name);
                            if (tag_idx < 0) break;

                            const auto& vfx_name = (ti < static_cast<int>(ei->thruster_vfx_names.size()))
                                ? ei->thruster_vfx_names[ti] : ei->thruster_vfx_names.back();

                            Vector3 tag_pos;
                            Matrix3 tag_orient;
                            vmesh_get_tag_local_transform(vm, &tag_pos, &tag_orient, tag_idx);

                            auto* tmesh = new DedMesh();
                            memset(static_cast<DedObject*>(tmesh), 0, sizeof(DedObject));
                            tmesh->vtbl = reinterpret_cast<void*>(ded_object_vtbl_addr);
                            tmesh->type = DedObjectType::DED_MESH;
                            tmesh->pos = obj->pos + obj->orient * tag_pos;
                            tmesh->orient = obj->orient * tag_orient;
                            tmesh->script_name.assign_0("Thruster");
                            tmesh->mesh_filename.assign_0(vfx_name.c_str());
                            tmesh->uid = generate_uid();

                            level->GetAlpineLevelProperties().mesh_objects.push_back(tmesh);
                            level->master_objects.add(static_cast<DedObject*>(tmesh));
                            mesh_load_vmesh(tmesh);
                            new_meshes.push_back(tmesh);
                        }
                    }
                }
            }

            // Delete originals, but skip sole moving group members
            std::vector<int> skipped_uids;
            for (auto* obj : source_objs) {
                if (is_sole_moving_group_member(level, obj)) {
                    skipped_uids.push_back(obj->uid);
                    continue;
                }
                level->delete_object(obj);
            }

            // Build popup message
            std::string skipped_msg;
            if (!skipped_uids.empty()) {
                std::string uid_list;
                for (int uid : skipped_uids) {
                    if (!uid_list.empty()) uid_list += ", ";
                    uid_list += std::to_string(uid);
                }
                skipped_msg = "The following object UIDs were not deleted during "
                    "this operation because it would have resulted in empty moving "
                    "groups: " + uid_list;
            }

            // Select the new mesh objects
            level->clear_selection();
            for (auto* mesh : new_meshes)
                level->add_to_selection(static_cast<DedObject*>(mesh));
            level->update_console_display();

            // Save filter state and close dialog first
            for (int i = 0; i < g_num_type_filters; i++)
                g_filter_states[i] = SendMessage(data->filter_cbs[i], BM_GETCHECK, 0, 0) == BST_CHECKED;
            data->result_objects.clear(); // prevent IDOK from overwriting selection
            EndDialog(hwnd, IDCANCEL);    // use IDCANCEL so caller doesn't re-apply selection

            // Show popup after dialog is closed
            if (!skipped_msg.empty())
                MessageBoxA(GetMainFrameHandle(), skipped_msg.c_str(), "To Mesh Object", MB_OK | MB_ICONINFORMATION);

            return TRUE;
        }
        case IDC_TYPE_FILTER_TO_BRUSH: {
            // Convert selected mesh objects to solid detail brushes
            HWND list = GetDlgItem(hwnd, IDC_TYPE_FILTER_LIST);
            std::vector<DedMesh*> source_meshes;
            int idx = -1;
            while ((idx = ListView_GetNextItem(list, idx, LVNI_SELECTED)) >= 0) {
                LVITEM lvi = {};
                lvi.mask = LVIF_PARAM;
                lvi.iItem = idx;
                ListView_GetItem(list, &lvi);
                if (lvi.lParam) {
                    auto* obj = reinterpret_cast<DedObject*>(lvi.lParam);
                    if (obj->type == DedObjectType::DED_MESH)
                        source_meshes.push_back(static_cast<DedMesh*>(obj));
                }
            }
            if (source_meshes.empty()) return TRUE;

            int total_tris = 0;
            int max_mesh_tris = 0;
            for (auto* mesh : source_meshes) {
                const int tris = mesh_to_brush_triangle_count(mesh);
                total_tris += tris;
                if (tris > max_mesh_tris) max_mesh_tris = tris;
            }

            MeshToBrushOptions opts;
            if (!mesh_to_brush_options_dialog(hwnd, static_cast<int>(source_meshes.size()),
                                              total_tris, max_mesh_tris, opts))
                return TRUE;

            auto* level = data->level;
            std::vector<DedMesh*> converted_meshes;
            auto new_brushes = meshes_to_brushes(level, source_meshes, opts, converted_meshes);

            // Brush selection lives in BrushNode::state, not in CDedLevel::selection, so the
            // object selection is emptied before the sources go away and the new brushes take
            // over the selection on the brush side.
            level->clear_selection();

            // Delete originals, but only those that actually became a brush, and skip sole moving
            // group members
            std::vector<int> skipped_uids;
            if (!opts.keep_mesh) {
                for (auto* mesh : converted_meshes) {
                    if (is_sole_moving_group_member(level, static_cast<DedObject*>(mesh))) {
                        skipped_uids.push_back(mesh->uid);
                        continue;
                    }
                    DeleteMeshObject(mesh);
                }
            }

            std::string skipped_msg;
            const int failed_count =
                static_cast<int>(source_meshes.size() - converted_meshes.size());
            if (failed_count > 0) {
                skipped_msg = std::to_string(converted_meshes.size()) + " mesh object(s) converted, "
                    + std::to_string(failed_count) + " skipped (no usable geometry).";
            }
            if (!skipped_uids.empty()) {
                std::string uid_list;
                for (int uid : skipped_uids) {
                    if (!uid_list.empty()) uid_list += ", ";
                    uid_list += std::to_string(uid);
                }
                if (!skipped_msg.empty()) skipped_msg += "\n\n";
                skipped_msg += "The following object UIDs were not deleted during "
                    "this operation because it would have resulted in empty moving "
                    "groups: " + uid_list;
            }

            select_inserted_brushes(level, new_brushes);

            // Save filter state and close dialog first
            for (int i = 0; i < g_num_type_filters; i++)
                g_filter_states[i] = SendMessage(data->filter_cbs[i], BM_GETCHECK, 0, 0) == BST_CHECKED;
            data->result_objects.clear(); // prevent IDOK from overwriting selection
            EndDialog(hwnd, IDCANCEL);    // use IDCANCEL so caller doesn't re-apply selection

            // Show popup after dialog is closed
            if (!skipped_msg.empty())
                MessageBoxA(GetMainFrameHandle(), skipped_msg.c_str(), "To Brush", MB_OK | MB_ICONINFORMATION);

            return TRUE;
        }
        case IDC_TYPE_FILTER_CHECK_ALL:
            for (int i = 0; i < g_num_type_filters; i++)
                SendMessage(data->filter_cbs[i], BM_SETCHECK, BST_CHECKED, 0);
            refresh_object_list(hwnd, data);
            return TRUE;
        case IDC_TYPE_FILTER_UNCHECK_ALL:
            for (int i = 0; i < g_num_type_filters; i++)
                SendMessage(data->filter_cbs[i], BM_SETCHECK, BST_UNCHECKED, 0);
            refresh_object_list(hwnd, data);
            return TRUE;
        } // switch id
        break;
    } // WM_COMMAND

    case WM_NOTIFY: {
        auto* nmhdr = reinterpret_cast<NMHDR*>(lparam);

        if (nmhdr->idFrom == IDC_TYPE_FILTER_LIST && nmhdr->code == NM_CUSTOMDRAW) {
            auto* cd = reinterpret_cast<LPNMLVCUSTOMDRAW>(lparam);
            LRESULT res = CDRF_DODEFAULT;
            if (cd->nmcd.dwDrawStage == CDDS_PREPAINT) {
                res = CDRF_NOTIFYITEMDRAW;
            } else if (cd->nmcd.dwDrawStage == CDDS_ITEMPREPAINT &&
                       cd->nmcd.lItemlParam == 0) {
                if (data && data->bold_font)
                    SelectObject(cd->nmcd.hdc, data->bold_font);
                cd->clrText = GetSysColor(COLOR_BTNTEXT);
                cd->clrTextBk = GetSysColor(COLOR_BTNFACE);
                res = CDRF_NEWFONT;
            }
            SetWindowLongPtr(hwnd, DWLP_MSGRESULT, res);
            return TRUE;
        }

        if (nmhdr->idFrom == IDC_TYPE_FILTER_LIST && nmhdr->code == LVN_ITEMCHANGED) {
            auto* nmlv = reinterpret_cast<NMLISTVIEW*>(lparam);
            // Detect checkbox state change (LVIS_STATEIMAGEMASK tracks check state)
            if (data && data->hide_mode && !data->updating_checks &&
                (nmlv->uChanged & LVIF_STATE) &&
                (nmlv->uNewState & LVIS_STATEIMAGEMASK) != (nmlv->uOldState & LVIS_STATEIMAGEMASK))
            {
                // Only propagate if the changed item is selected
                HWND list = nmhdr->hwndFrom;
                if (ListView_GetItemState(list, nmlv->iItem, LVIS_SELECTED) & LVIS_SELECTED) {
                    bool new_checked = ((nmlv->uNewState & LVIS_STATEIMAGEMASK) >> 12) == 2;
                    data->updating_checks = true;
                    int count = ListView_GetItemCount(list);
                    for (int i = 0; i < count; i++) {
                        if (i != nmlv->iItem &&
                            (ListView_GetItemState(list, i, LVIS_SELECTED) & LVIS_SELECTED))
                        {
                            ListView_SetCheckState(list, i, new_checked);
                        }
                    }
                    data->updating_checks = false;
                }
            }
            // Update the conversion buttons when selection changes
            if (data && !data->hide_mode &&
                (nmlv->uChanged & LVIF_STATE) &&
                ((nmlv->uNewState ^ nmlv->uOldState) & LVIS_SELECTED))
            {
                queue_conversion_button_update(hwnd, data);
            }
        }
        break;
    } // WM_NOTIFY

    case wm_update_conversion_buttons:
        if (data) {
            data->conversion_buttons_queued = false;
            update_to_mesh_button(hwnd, data);
            update_to_brush_button(hwnd, data);
        }
        return TRUE;

    case WM_DESTROY:
        if (data && data->bold_font) {
            DeleteObject(data->bold_font);
            data->bold_font = nullptr;
        }
        break;
    }
    return FALSE;
}

void alpine_select_objects(CDedLevel* level)
{
    TypeFilterDialogData data = {};
    data.title = "Select Objects";
    data.hide_mode = false;
    data.level = level;

    HINSTANCE hinst = GetModuleHandle("AlpineEditor.dll");
    if (!hinst) hinst = GetModuleHandle(nullptr);

    INT_PTR result = DialogBoxParam(hinst, MAKEINTRESOURCE(IDD_TYPE_FILTER),
        GetMainFrameHandle(), TypeFilterDlgProc, reinterpret_cast<LPARAM>(&data));

    if (result != IDOK) return;

    level->deselect_all();
    // select_object (0x00416BF0) finds linearly before it appends
    std::unordered_set<DedObject*> selected;
    for (auto* obj : data.result_objects)
        if (selected.insert(obj).second)
            level->add_to_selection(obj);
    level->update_console_display();
}

void alpine_hide_objects(CDedLevel* level)
{
    TypeFilterDialogData data = {};
    data.title = "Show/Hide Objects";
    data.hide_mode = true;
    data.level = level;

    HINSTANCE hinst = GetModuleHandle("AlpineEditor.dll");
    if (!hinst) hinst = GetModuleHandle(nullptr);

    // OK handler applies visibility directly to objects
    DialogBoxParam(hinst, MAKEINTRESOURCE(IDD_TYPE_FILTER),
        GetMainFrameHandle(), TypeFilterDlgProc, reinterpret_cast<LPARAM>(&data));
}

// ─── Group Save / Load (.rfg) ───────────────────────────────────────────────
// The rfg I/O context at CDedLevel+0x50 is an rf::File*, so we reuse the same
// chunk serializers/deserializers used for .rfl level files. This ensures the
// binary format for Alpine objects is identical in both .rfl and .rfg files.

// Global vectors to collect Alpine objects during group serialization.
// FUN_00435630 (per-group serializer) has a switch on obj->type that handles types 0..0x16.
// Alpine types (0x17=DED_MESH, 0x18=DED_NOTE, 0x19=DED_CORONA, 0x1A=DED_BAG,
// 0x1B=DED_WEATHER_REGION, 0x1C=DED_VEHICLE_FACTORY, 0x1D=DED_PROJECTION_CAMERA, 0x1E=DED_ROPE_EMITTER,
// 0x1F=DED_TERRAIN, 0x20=DED_DIRECTIONAL_LIGHT, 0x22=DED_WAYPOINT_HELPER, 0x23=DED_AMBIENCE_REGION,
// 0x24=DED_REFLECTION_PROBE) fall through and are silently dropped.
static std::vector<DedMesh*> g_group_save_meshes;
static std::vector<DedNote*> g_group_save_notes;
static std::vector<DedCorona*> g_group_save_coronas;
static std::vector<DedBag*> g_group_save_bags;
static std::vector<DedWeatherRegion*> g_group_save_weather_regions;
static std::vector<DedVehicleFactory*> g_group_save_vehicle_factories;
static std::vector<DedProjectionCamera*> g_group_save_projection_cameras;
static std::vector<DedRopeEmitter*> g_group_save_rope_emitters;
static std::vector<DedTerrain*> g_group_save_terrains;
static std::vector<DedDirectionalLight*> g_group_save_directional_lights;
static std::vector<DedWaypointHelper*> g_group_save_waypoint_helpers;
static std::vector<DedAmbienceRegion*> g_group_save_ambience_regions;
static std::vector<DedReflectionProbe*> g_group_save_reflection_probes;

// Brush UIDs captured in serialization order during group save.
// Used to write brush metadata (geoable/breakable flags) to the .rfg brush group chunk.
static std::vector<int> g_group_save_brush_uids;

// Tracks moving_groups.size before stock group load, so we can find new group entries afterward.
static int g_moving_groups_size_before_load = 0;

// Hook at 0x0041ce4f: beginning of save function, clears collection vectors.
CodeInjection alpine_group_save_clear_hook{
    0x0041ce4f,
    [](auto& regs) {
        g_group_save_meshes.clear();
        g_group_save_notes.clear();
        g_group_save_coronas.clear();
        g_group_save_bags.clear();
        g_group_save_weather_regions.clear();
        g_group_save_vehicle_factories.clear();
        g_group_save_projection_cameras.clear();
        g_group_save_rope_emitters.clear();
        g_group_save_terrains.clear();
        g_group_save_directional_lights.clear();
        g_group_save_waypoint_helpers.clear();
        g_group_save_ambience_regions.clear();
        g_group_save_reflection_probes.clear();
        g_group_save_brush_uids.clear();
        mover_path_group_save_begin();
        liquid_emission_group_save_begin();
    },
};

// FUN_0041ce20's write of each group (FUN_00435630)
void __fastcall group_write(CDedLevel* level, int edx, rf::File* file, GroupEntry* group);
CallHook<void __fastcall(CDedLevel*, int, rf::File*, GroupEntry*)> group_write_hook{0x0041D106, group_write};
void __fastcall group_write(CDedLevel* level, int edx, rf::File* file, GroupEntry* group)
{
    mover_path_group_saved(group);
    group_write_hook.call_target(level, edx, file, group);
}

// Duplicate's open of temp.rfg for writing in FUN_0041ce20. A bare name is only found through the loose file hash,
// which the startup scan (0x004CF800) fills, so the read back in FUN_0041d160 misses a temp.rfg this write created.
// Register it in the slot it was written to, as a rescan would; the name is already lowercase.
int __fastcall group_duplicate_temp_open(rf::File* file, int edx, const char* filename, int mode, int path_id);
CallHook<int __fastcall(rf::File*, int, const char*, int, int)> group_duplicate_temp_open_hook{
    0x0041CEFF, group_duplicate_temp_open};
int __fastcall group_duplicate_temp_open(rf::File* file, int edx, const char* filename, int mode, int path_id)
{
    const int result = group_duplicate_temp_open_hook.call_target(file, edx, filename, mode, path_id);
    if (result == 0 && !file->packfile_entry && file->dir_id >= 0) {
        file_add_loose_file(filename, file->dir_id);
    }
    return result;
}

// Hook at 0x004358af: inside FUN_00435630's brush serialization loop.
// At this point ECX = BrushNode* (loaded at 0x004358ad from VArray element).
// EBP = loop index. Captures each brush's UID in serialization order.
CodeInjection alpine_group_brush_save_capture_hook{
    0x004358af,
    [](auto& regs) {
        auto* brush = reinterpret_cast<BrushNode*>(static_cast<uintptr_t>(regs.ecx));
        g_group_save_brush_uids.push_back(brush->uid);
    },
};

// Hook at 0x00435a82: replaces `JA 0x00435be1` in the type switch of FUN_00435630.
// For types > 0x16, collects Alpine objects and skips to loop continue (0x00435be1).
// For types <= 0x16, falls through to the jump table at 0x00435a88 (original behavior).
CodeInjection alpine_group_type_collect_hook{
    0x00435a82,
    [](auto& regs) {
        auto type = static_cast<int>(regs.ecx); // ECX = obj->type (set at 0x00435a7c)
        if (type > 0x16) {
            auto* obj = reinterpret_cast<DedObject*>(static_cast<uintptr_t>(regs.eax));
            if (type == static_cast<int>(DedObjectType::DED_MESH))
                g_group_save_meshes.push_back(static_cast<DedMesh*>(obj));
            else if (type == static_cast<int>(DedObjectType::DED_NOTE))
                g_group_save_notes.push_back(static_cast<DedNote*>(obj));
            else if (type == static_cast<int>(DedObjectType::DED_CORONA))
                g_group_save_coronas.push_back(static_cast<DedCorona*>(obj));
            else if (type == static_cast<int>(DedObjectType::DED_BAG))
                g_group_save_bags.push_back(static_cast<DedBag*>(obj));
            else if (type == static_cast<int>(DedObjectType::DED_WEATHER_REGION))
                g_group_save_weather_regions.push_back(static_cast<DedWeatherRegion*>(obj));
            else if (type == static_cast<int>(DedObjectType::DED_VEHICLE_FACTORY))
                g_group_save_vehicle_factories.push_back(static_cast<DedVehicleFactory*>(obj));
            else if (type == static_cast<int>(DedObjectType::DED_PROJECTION_CAMERA))
                g_group_save_projection_cameras.push_back(static_cast<DedProjectionCamera*>(obj));
            else if (type == static_cast<int>(DedObjectType::DED_ROPE_EMITTER))
                g_group_save_rope_emitters.push_back(static_cast<DedRopeEmitter*>(obj));
            else if (type == static_cast<int>(DedObjectType::DED_TERRAIN))
                g_group_save_terrains.push_back(static_cast<DedTerrain*>(obj));
            else if (type == static_cast<int>(DedObjectType::DED_DIRECTIONAL_LIGHT))
                g_group_save_directional_lights.push_back(static_cast<DedDirectionalLight*>(obj));
            else if (type == static_cast<int>(DedObjectType::DED_WAYPOINT_HELPER))
                g_group_save_waypoint_helpers.push_back(static_cast<DedWaypointHelper*>(obj));
            else if (type == static_cast<int>(DedObjectType::DED_AMBIENCE_REGION))
                g_group_save_ambience_regions.push_back(static_cast<DedAmbienceRegion*>(obj));
            else if (type == static_cast<int>(DedObjectType::DED_REFLECTION_PROBE))
                g_group_save_reflection_probes.push_back(static_cast<DedReflectionProbe*>(obj));
            regs.eip = 0x00435be1; // skip to loop continue
        }
        // types <= 0x16 fall through to jump table at 0x00435a88
    },
};

// Save hook: append Alpine object chunks after stock data, before file close.
// At 0x0041d11c: ESI = CDocument*, [ESI+0x50] = rf::File*, about to close file.
CodeInjection alpine_group_save_hook{
    0x0041d11c,
    [](auto& regs) {
        // ESI = CDocument*; CDedLevel is at CDocument + 0x60
        auto* level = reinterpret_cast<CDedLevel*>(static_cast<uintptr_t>(regs.esi) + 0x60);
        auto* file = reinterpret_cast<rf::File*>(
            *reinterpret_cast<void**>(static_cast<uintptr_t>(regs.esi) + 0x50));
        auto& props = level->GetAlpineLevelProperties();

        // Temporarily swap the level's object vectors with the collected group objects,
        // then call the same chunk serializers used for .rfl files, then restore.
        if (!g_group_save_meshes.empty()) {
            auto saved = std::move(props.mesh_objects);
            props.mesh_objects.assign(g_group_save_meshes.begin(), g_group_save_meshes.end());
            mesh_serialize_chunk(*level, *file);
            props.mesh_objects = std::move(saved);
        }

        if (!g_group_save_notes.empty()) {
            auto saved = std::move(props.note_objects);
            props.note_objects.assign(g_group_save_notes.begin(), g_group_save_notes.end());
            note_serialize_chunk(*level, *file);
            props.note_objects = std::move(saved);
        }

        if (!g_group_save_coronas.empty()) {
            auto saved = std::move(props.corona_objects);
            props.corona_objects.assign(g_group_save_coronas.begin(), g_group_save_coronas.end());
            corona_serialize_chunk(*level, *file);
            props.corona_objects = std::move(saved);
        }

        if (!g_group_save_bags.empty()) {
            auto saved = std::move(props.bag_objects);
            props.bag_objects.assign(g_group_save_bags.begin(), g_group_save_bags.end());
            bag_serialize_chunk(*level, *file);
            props.bag_objects = std::move(saved);
        }

        if (!g_group_save_weather_regions.empty()) {
            auto saved = std::move(props.weather_region_objects);
            props.weather_region_objects.assign(g_group_save_weather_regions.begin(), g_group_save_weather_regions.end());
            weather_region_serialize_chunk(*level, *file);
            props.weather_region_objects = std::move(saved);
        }

        if (!g_group_save_vehicle_factories.empty()) {
            auto saved = std::move(props.vehicle_factory_objects);
            props.vehicle_factory_objects.assign(g_group_save_vehicle_factories.begin(),
                g_group_save_vehicle_factories.end());
            vehicle_factory_serialize_chunk(*level, *file);
            props.vehicle_factory_objects = std::move(saved);
        }

        if (!g_group_save_projection_cameras.empty()) {
            auto saved = std::move(props.projection_camera_objects);
            props.projection_camera_objects.assign(g_group_save_projection_cameras.begin(),
                g_group_save_projection_cameras.end());
            projection_camera_serialize_chunk(*level, *file);
            props.projection_camera_objects = std::move(saved);
        }

        if (!g_group_save_rope_emitters.empty()) {
            auto saved = std::move(props.rope_emitter_objects);
            props.rope_emitter_objects.assign(g_group_save_rope_emitters.begin(),
                g_group_save_rope_emitters.end());
            rope_emitter_serialize_chunk(*level, *file);
            props.rope_emitter_objects = std::move(saved);
        }

        if (!g_group_save_directional_lights.empty()) {
            auto saved = std::move(props.directional_light_objects);
            props.directional_light_objects.assign(g_group_save_directional_lights.begin(),
                g_group_save_directional_lights.end());
            directional_light_serialize_chunk(*level, *file);
            props.directional_light_objects = std::move(saved);
        }

        if (!g_group_save_waypoint_helpers.empty()) {
            auto saved = std::move(props.waypoint_helper_objects);
            props.waypoint_helper_objects.assign(g_group_save_waypoint_helpers.begin(),
                g_group_save_waypoint_helpers.end());
            waypoint_helper_serialize_chunk(*level, *file);
            props.waypoint_helper_objects = std::move(saved);
        }

        if (!g_group_save_ambience_regions.empty()) {
            auto saved = std::move(props.ambience_region_objects);
            props.ambience_region_objects.assign(g_group_save_ambience_regions.begin(),
                g_group_save_ambience_regions.end());
            ambience_region_serialize_chunk(*level, *file);
            props.ambience_region_objects = std::move(saved);
        }

        if (!g_group_save_terrains.empty()) {
            std::vector<DedTerrain*> saved = std::move(props.terrain_objects);
            ScopeGuard restore{[&] { props.terrain_objects = std::move(saved); }};
            try {
                // One chunk per terrain keeps every chunk under the group loader's size cap.
                for (auto* terrain : g_group_save_terrains) {
                    props.terrain_objects.assign(1, terrain);
                    terrain_serialize_chunk(*level, *file, true);
                }
            }
            catch (const std::bad_alloc&) {
                terrain_report("Out of memory saving the group's terrains; some are missing from it.", true);
            }
        }

        // Write brush group metadata chunk: which brushes (by serialization index) are
        // geoable/breakable. This enables .rfg round-tripping of brush properties.
        if (!g_group_save_brush_uids.empty()) {
            // Build entries for brushes that have alpine properties
            std::vector<BrushGroupEntry> entries;

            for (uint32_t i = 0; i < g_group_save_brush_uids.size(); i++) {
                int uid = g_group_save_brush_uids[i];
                uint8_t flags = 0;
                uint8_t material = 0;

                // Check geoable
                if (std::find(props.geoable_brush_uids.begin(),
                              props.geoable_brush_uids.end(), uid)
                    != props.geoable_brush_uids.end()) {
                    flags |= 1;
                }

                // Check no shadow cast
                if (std::find(props.no_shadow_cast_brush_uids.begin(),
                              props.no_shadow_cast_brush_uids.end(), uid)
                    != props.no_shadow_cast_brush_uids.end()) {
                    flags |= 4;
                }

                // Check breakable
                auto bit = std::find(props.breakable_brush_uids.begin(),
                                     props.breakable_brush_uids.end(), uid);
                if (bit != props.breakable_brush_uids.end()) {
                    flags |= 2;
                    auto idx = std::distance(props.breakable_brush_uids.begin(), bit);
                    if (idx < static_cast<int>(props.breakable_materials.size()))
                        material = props.breakable_materials[idx];
                }

                if (flags != 0)
                    entries.push_back({i, flags, material});
            }

            if (!entries.empty()) {
                // Write chunk: chunk_id (int32) + chunk_size (int32) + data
                // Format: version (uint32) + entry_size (uint16) + entry_count (uint32) + entries
                constexpr uint32_t chunk_version = 1;
                constexpr uint16_t entry_size = sizeof(BrushGroupEntry);
                uint32_t entry_count = static_cast<uint32_t>(entries.size());
                int32_t data_size = static_cast<int32_t>(
                    sizeof(chunk_version) + sizeof(entry_size) + sizeof(entry_count)
                    + entry_count * entry_size);

                file->write<int32_t>(alpine_brush_group_chunk_id);
                file->write<int32_t>(data_size);
                file->write<uint32_t>(chunk_version);
                file->write<uint16_t>(entry_size);
                file->write<uint32_t>(entry_count);
                for (auto& e : entries) {
                    file->write<uint32_t>(e.brush_index);
                    file->write<uint8_t>(e.flags);
                    file->write<uint8_t>(e.material);
                }

                xlog::info("[AlpineObj] Saved {} brush property entries to group", entry_count);
            }
        }

        mover_path_group_serialize_chunk(*level, *file);
        liquid_emission_group_serialize_chunk(*file);
        liquid_reflection_group_serialize_chunk(*file);

        // Last, as earlier versions stop loading a group at the first chunk they don't know
        if (!g_group_save_reflection_probes.empty()) {
            auto saved = std::move(props.reflection_probe_objects);
            props.reflection_probe_objects.assign(g_group_save_reflection_probes.begin(),
                g_group_save_reflection_probes.end());
            reflection_probe_serialize_chunk(*level, *file);
            props.reflection_probe_objects = std::move(saved);
        }

        xlog::info("[AlpineObj] Saved {} meshes, {} notes, {} coronas, {} bags, {} weather regions, "
            "{} vehicle factories, {} projection cameras, {} rope emitters, {} terrains, "
            "{} directional lights, {} waypoint helpers, {} ambience regions, {} reflection probes to group",
            g_group_save_meshes.size(),
            g_group_save_notes.size(),
            g_group_save_coronas.size(),
            g_group_save_bags.size(),
            g_group_save_weather_regions.size(),
            g_group_save_vehicle_factories.size(),
            g_group_save_projection_cameras.size(),
            g_group_save_rope_emitters.size(),
            g_group_save_terrains.size(),
            g_group_save_directional_lights.size(),
            g_group_save_waypoint_helpers.size(),
            g_group_save_ambience_regions.size(),
            g_group_save_reflection_probes.size()
        );

        g_group_save_meshes.clear();
        g_group_save_notes.clear();
        g_group_save_coronas.clear();
        g_group_save_bags.clear();
        g_group_save_weather_regions.clear();
        g_group_save_vehicle_factories.clear();
        g_group_save_projection_cameras.clear();
        g_group_save_rope_emitters.clear();
        g_group_save_terrains.clear();
        g_group_save_directional_lights.clear();
        g_group_save_waypoint_helpers.clear();
        g_group_save_ambience_regions.clear();
        g_group_save_reflection_probes.clear();
        g_group_save_brush_uids.clear();
    },
};

// Pre-load hook: capture moving_groups.size before stock group load runs.
// At 0x0041d2d8: ESI = CDocument*, about to call FUN_00438340.
// Instruction: MOV EDX, [ESI+0x50] (3 bytes)
CodeInjection alpine_group_pre_load_hook{
    0x0041d2d8,
    [](auto& regs) {
        auto* level = reinterpret_cast<CDedLevel*>(static_cast<uintptr_t>(regs.esi) + 0x60);
        g_moving_groups_size_before_load = level->moving_groups.size;
        liquid_emission_group_load_begin();
    },
};

// Rope and bolt emitter targets and event UID fields are uid references outside the links array.
// Stock's own fixup (0x004363C0) only rewrites bolt targets in the group entries it matches, so
// bolts can keep a stale target on a colliding import.
// Stock renumberings come from the table the importer leaves on the level; a target in neither map
// was not renumbered, so it still names the right object.
static void remap_imported_uid_refs(CDedLevel* level, const std::map<int, int>& alpine_uid_map,
                                    std::size_t rope_emitter_start)
{
    // Source UIDs are unique, so the stock and Alpine renumberings only share a key in a file with
    // duplicate UIDs; the Alpine one wins there.
    std::map<int, int> uid_map;
    const auto& old_uids = level->import_renumbered_old_uids;
    const auto& new_uids = level->import_renumbered_new_uids;
    const int stock_renumbered = std::min(old_uids.size, new_uids.size);
    for (int k = 0; k < stock_renumbered; k++)
        uid_map[old_uids.data_ptr[k]] = new_uids.data_ptr[k];
    for (const auto& [old_uid, new_uid] : alpine_uid_map)
        uid_map[old_uid] = new_uid;

    int remapped = 0;
    auto remap_target = [&](int& target_uid) {
        if (remap_uid(target_uid, uid_map))
            remapped++;
    };

    auto& ropes = level->GetAlpineLevelProperties().rope_emitter_objects;
    for (auto i = rope_emitter_start; i < ropes.size(); i++)
        remap_target(ropes[i]->target_uid);

    // Stock's import deselects everything and then selects each object it loads, and the hook adds
    // Alpine objects only afterwards, so the selection is exactly this import's stock objects.
    const int event_fields = remap_event_uid_fields(level->selection.data_ptr, level->selection.size, uid_map);

    int bolts = 0;
    for (int k = 0; k < level->selection.size; k++) {
        DedObject* obj = level->selection.data_ptr[k];
        if (!obj || obj->type != DedObjectType::DED_BOLT_EMITTER)
            continue;
        auto* bolt = static_cast<DedBoltEmitter*>(obj);
        remap_target(bolt->target_uid);
        // Always: the runtime bolt the viewport draws also finds its own position by the bolt's uid,
        // which stock's renumbering changed without telling it.
        bolt->sync_preview();
        bolts++;
    }

    if (remapped || event_fields || bolts)
        xlog::info("[AlpineObj] Group import: {} stock uid(s) renumbered, {} emitter target(s) and {} event "
                   "field(s) remapped, {} bolt emitter preview(s) resynced", stock_renumbered, remapped,
                   event_fields, bolts);
}

// Load hook: read Alpine object chunks after stock data.
// At 0x0041d2e4: ESI = CDocument*, stock deserialization done.
// Stock group load (FUN_00438340) deselects all, loads objects, selects each loaded
// object, and creates a User-Defined Group entry in moving_groups. Alpine objects are
// loaded after stock code finishes, so we must also add them to the selection and to
// the newly created group entry's objects VArray (at group_entry + 0x10).
CodeInjection alpine_group_load_hook{
    0x0041d2e4,
    [](auto& regs) {
        // ESI = CDocument*; CDedLevel is at CDocument + 0x60
        auto* level = reinterpret_cast<CDedLevel*>(static_cast<uintptr_t>(regs.esi) + 0x60);
        auto* file = reinterpret_cast<rf::File*>(
            *reinterpret_cast<void**>(static_cast<uintptr_t>(regs.esi) + 0x50));
        auto& props = level->GetAlpineLevelProperties();

        // Track which objects existed before loading so we can select only the new ones
        auto mesh_start = props.mesh_objects.size();
        auto note_start = props.note_objects.size();
        auto corona_start = props.corona_objects.size();
        auto bag_start = props.bag_objects.size();
        auto weather_region_start = props.weather_region_objects.size();
        auto vehicle_factory_start = props.vehicle_factory_objects.size();
        auto projection_camera_start = props.projection_camera_objects.size();
        auto rope_emitter_start = props.rope_emitter_objects.size();
        auto terrain_start = props.terrain_objects.size();
        auto directional_light_start = props.directional_light_objects.size();
        auto waypoint_helper_start = props.waypoint_helper_objects.size();
        auto ambience_region_start = props.ambience_region_objects.size();
        auto reflection_probe_start = props.reflection_probe_objects.size();

        // Brush group entries parsed from the .rfg brush metadata chunk.
        std::vector<BrushGroupEntry> brush_group_entries;
        int terrain_chunks_dropped = 0;

        // Read chunks in the same format as .rfl files: chunk_id (int32) + chunk_size (int32) + data
        while (true) {
            int32_t chunk_id = 0;
            if (file->read(&chunk_id, 4) != 4) break;
            int32_t chunk_size = 0;
            if (file->read(&chunk_size, 4) != 4) break;
            if (chunk_size < 0 || chunk_size > 10000000) break;

            if (chunk_id == alpine_mesh_chunk_id) {
                // .rfg has no version discipline yet (stock RED stamps 200 in its own space), so
                // group content is treated as current-content; trailing blocks are length-checked.
                mesh_deserialize_chunk(*level, *file, chunk_size, MAXIMUM_RFL_VERSION);
            }
            else if (chunk_id == alpine_note_chunk_id) {
                note_deserialize_chunk(*level, *file, chunk_size);
            }
            else if (chunk_id == alpine_corona_chunk_id) {
                corona_deserialize_chunk(*level, *file, chunk_size);
            }
            else if (chunk_id == alpine_bag_chunk_id) {
                bag_deserialize_chunk(*level, *file, chunk_size);
            }
            else if (chunk_id == alpine_weather_region_chunk_id) {
                weather_region_deserialize_chunk(*level, *file, chunk_size);
            }
            else if (chunk_id == alpine_vehicle_factory_chunk_id) {
                vehicle_factory_deserialize_chunk(*level, *file, chunk_size);
            }
            else if (chunk_id == alpine_projection_camera_chunk_id) {
                projection_camera_deserialize_chunk(*level, *file, chunk_size);
            }
            else if (chunk_id == alpine_rope_emitter_chunk_id) {
                rope_emitter_deserialize_chunk(*level, *file, chunk_size);
            }
            else if (chunk_id == alpine_directional_light_chunk_id) {
                directional_light_deserialize_chunk(*level, *file, chunk_size, MAXIMUM_RFL_VERSION);
            }
            else if (chunk_id == alpine_waypoint_helper_chunk_id) {
                waypoint_helper_deserialize_chunk(*level, *file, chunk_size);
            }
            else if (chunk_id == alpine_ambience_region_chunk_id) {
                ambience_region_deserialize_chunk(*level, *file, chunk_size);
            }
            else if (chunk_id == alpine_reflection_probe_chunk_id) {
                reflection_probe_deserialize_chunk(*level, *file, chunk_size);
            }
            else if (chunk_id == alpine_terrain_chunk_id) {
                if (!terrain_deserialize_chunk(*level, *file, chunk_size, true))
                    terrain_chunks_dropped++;
            }
            else if (chunk_id == alpine_mover_path_chunk_id) {
                mover_path_group_deserialize_chunk(*level, *file, chunk_size, g_moving_groups_size_before_load);
            }
            else if (chunk_id == alpine_liquid_emission_chunk_id) {
                liquid_emission_group_deserialize_chunk(*file, chunk_size);
            }
            else if (chunk_id == alpine_liquid_reflection_chunk_id) {
                liquid_reflection_group_deserialize_chunk(*file, chunk_size);
            }
            else if (chunk_id == alpine_brush_group_chunk_id) {
                // Read brush metadata chunk, tracking remaining bytes to stay within chunk bounds
                int32_t remaining = chunk_size;

                uint32_t version = 0;
                if (remaining < 4 || file->read(&version, 4) != 4) { file->seek(std::max(remaining, 0), rf::File::seek_cur); break; }
                remaining -= 4;
                if (version < 1) { file->seek(remaining, rf::File::seek_cur); break; }

                uint16_t entry_size = 0;
                if (remaining < 2 || file->read(&entry_size, 2) != 2) { file->seek(std::max(remaining, 0), rf::File::seek_cur); break; }
                remaining -= 2;
                if (entry_size < sizeof(BrushGroupEntry)) { file->seek(remaining, rf::File::seek_cur); break; }

                uint32_t entry_count = 0;
                if (remaining < 4 || file->read(&entry_count, 4) != 4) { file->seek(std::max(remaining, 0), rf::File::seek_cur); break; }
                remaining -= 4;

                // Validate entry_count against remaining chunk bytes
                if (entry_count > static_cast<uint32_t>(remaining) / entry_size)
                    entry_count = static_cast<uint32_t>(remaining) / entry_size;
                if (entry_count > 10000) entry_count = 10000;

                uint32_t read_count = 0;
                brush_group_entries.resize(entry_count);
                for (uint32_t i = 0; i < entry_count; i++) {
                    uint32_t brush_index = 0;
                    uint8_t flags = 0;
                    uint8_t material = 0;
                    if (file->read(&brush_index, 4) != 4) break;
                    if (file->read(&flags, 1) != 1) break;
                    if (file->read(&material, 1) != 1) break;
                    remaining -= sizeof(BrushGroupEntry);
                    brush_group_entries[i] = {brush_index, flags, material};
                    read_count++;
                    // Skip unknown trailing bytes per entry for forward compat
                    int extra = entry_size - sizeof(BrushGroupEntry);
                    if (extra > 0) {
                        file->seek(extra, rf::File::seek_cur);
                        remaining -= extra;
                    }
                }
                brush_group_entries.resize(read_count);
                // Skip any remaining bytes in the chunk
                if (remaining > 0)
                    file->seek(remaining, rf::File::seek_cur);
                xlog::info("[AlpineObj] Read {} brush property entries from group", read_count);
            }
            else {
                // Unknown chunk — stop reading
                break;
            }
        }

        if (terrain_chunks_dropped) {
            terrain_report("Some of the group's terrains were not imported: the level would exceed its "
                           "terrain count or data limit, or their data is damaged. The log lists each one.",
                           true);
        }

        int meshes_loaded = static_cast<int>(props.mesh_objects.size() - mesh_start);
        int notes_loaded = static_cast<int>(props.note_objects.size() - note_start);
        int coronas_loaded = static_cast<int>(props.corona_objects.size() - corona_start);
        int bags_loaded = static_cast<int>(props.bag_objects.size() - bag_start);
        int weather_regions_loaded = static_cast<int>(props.weather_region_objects.size() - weather_region_start);
        int vehicle_factories_loaded = static_cast<int>(props.vehicle_factory_objects.size() - vehicle_factory_start);
        int projection_cameras_loaded = static_cast<int>(props.projection_camera_objects.size() - projection_camera_start);
        int rope_emitters_loaded = static_cast<int>(props.rope_emitter_objects.size() - rope_emitter_start);
        int terrains_loaded = static_cast<int>(props.terrain_objects.size() - terrain_start);
        int directional_lights_loaded =
            static_cast<int>(props.directional_light_objects.size() - directional_light_start);
        int waypoint_helpers_loaded =
            static_cast<int>(props.waypoint_helper_objects.size() - waypoint_helper_start);
        int ambience_regions_loaded =
            static_cast<int>(props.ambience_region_objects.size() - ambience_region_start);
        int reflection_probes_loaded =
            static_cast<int>(props.reflection_probe_objects.size() - reflection_probe_start);
        bool has_brush_props = !brush_group_entries.empty();

        if (!meshes_loaded &&
            !notes_loaded &&
            !coronas_loaded &&
            !bags_loaded &&
            !weather_regions_loaded &&
            !vehicle_factories_loaded &&
            !projection_cameras_loaded &&
            !rope_emitters_loaded &&
            !terrains_loaded &&
            !directional_lights_loaded &&
            !waypoint_helpers_loaded &&
            !ambience_regions_loaded &&
            !reflection_probes_loaded &&
            !has_brush_props) {
            // A stock-only group can carry bolt emitters and UID-referencing events.
            remap_imported_uid_refs(level, {}, rope_emitter_start);
            return;
        }

        // Assign new unique UIDs to imported Alpine objects (group import must not
        // reuse UIDs from the file — stock FUN_004365c0 does the same for stock types).
        // generate_uid (vtypes.h, hooked by alpine_generate_uid_hook) considers all objects.
        // old_uid → new_uid for every renumbered Alpine object, used to repair links below.
        std::map<int, int> alpine_uid_map;
        auto renumber = [&](auto& objects, std::size_t start) {
            for (auto i = start; i < objects.size(); i++) {
                auto* obj = static_cast<DedObject*>(objects[i]);
                int old_uid = obj->uid;
                obj->uid = generate_uid();
                if (old_uid != obj->uid)
                    alpine_uid_map[old_uid] = obj->uid;
            }
        };
        renumber(props.mesh_objects, mesh_start);
        renumber(props.note_objects, note_start);
        renumber(props.corona_objects, corona_start);
        renumber(props.bag_objects, bag_start);
        renumber(props.weather_region_objects, weather_region_start);
        renumber(props.vehicle_factory_objects, vehicle_factory_start);
        renumber(props.projection_camera_objects, projection_camera_start);
        renumber(props.rope_emitter_objects, rope_emitter_start);
        renumber(props.terrain_objects, terrain_start);
        renumber(props.directional_light_objects, directional_light_start);
        renumber(props.waypoint_helper_objects, waypoint_helper_start);
        renumber(props.ambience_region_objects, ambience_region_start);
        renumber(props.reflection_probe_objects, reflection_probe_start);

        // Unfiltered copy for references stock never rewrote (rope targets, event UID fields), which
        // still hold source UIDs, so the ambiguity filter below would wrongly drop a correct renumbering.
        auto alpine_uid_map_raw = alpine_uid_map;

        // Every Alpine object now holds its new UID, so any old UID still reported as in use
        // belongs to a different object (e.g. a stock object stock renumbered into that value).
        // Such a mapping is ambiguous and rewriting it could break a correct stock link — drop it.
        for (auto it = alpine_uid_map.begin(); it != alpine_uid_map.end();) {
            if (is_uid_in_use(it->first))
                it = alpine_uid_map.erase(it);
            else
                ++it;
        }

        // Stock's group importer (FUN_004363c0) rewrites imported link arrays only for the
        // objects it renumbers itself, so imported event→Alpine links still hold the old
        // file UIDs after the renumbering above. Patch them, scoped to the objects this
        // import created so pre-existing level objects are never touched.
        if (!alpine_uid_map.empty()) {
            auto rewrite_links = [&](DedObject* obj) {
                if (!obj) return;
                for (int k = 0; k < obj->links.size; k++) {
                    auto it = alpine_uid_map.find(obj->links.data_ptr[k]);
                    if (it != alpine_uid_map.end())
                        obj->links.data_ptr[k] = it->second;
                }
            };

            auto& groups = level->moving_groups;
            for (int gi = g_moving_groups_size_before_load; gi < groups.size; gi++) {
                auto* entry = groups.data_ptr[gi];
                if (!entry) continue;
                for (int oi = 0; oi < entry->objects.size; oi++)
                    rewrite_links(entry->objects.data_ptr[oi]);
            }
        }

        remap_imported_uid_refs(level, alpine_uid_map_raw, rope_emitter_start);

        // Stock never rewrites these; a link to a helper outside the group keeps its uid.
        for (auto i = waypoint_helper_start; i < props.waypoint_helper_objects.size(); i++) {
            auto& links = props.waypoint_helper_objects[i]->links;
            for (int k = 0; k < links.size; k++)
                remap_uid(links.data_ptr[k], alpine_uid_map_raw);
        }

        // Add newly loaded Alpine objects to the selection so they move with the
        // other stock objects when the user places the imported group.
        for (auto i = mesh_start; i < props.mesh_objects.size(); i++)
            level->add_to_selection(static_cast<DedObject*>(props.mesh_objects[i]));
        for (auto i = note_start; i < props.note_objects.size(); i++)
            level->add_to_selection(static_cast<DedObject*>(props.note_objects[i]));
        for (auto i = corona_start; i < props.corona_objects.size(); i++)
            level->add_to_selection(static_cast<DedObject*>(props.corona_objects[i]));
        for (auto i = bag_start; i < props.bag_objects.size(); i++)
            level->add_to_selection(static_cast<DedObject*>(props.bag_objects[i]));
        for (auto i = weather_region_start; i < props.weather_region_objects.size(); i++)
            level->add_to_selection(static_cast<DedObject*>(props.weather_region_objects[i]));
        for (auto i = vehicle_factory_start; i < props.vehicle_factory_objects.size(); i++)
            level->add_to_selection(static_cast<DedObject*>(props.vehicle_factory_objects[i]));
        for (auto i = projection_camera_start; i < props.projection_camera_objects.size(); i++)
            level->add_to_selection(static_cast<DedObject*>(props.projection_camera_objects[i]));
        for (auto i = rope_emitter_start; i < props.rope_emitter_objects.size(); i++)
            level->add_to_selection(static_cast<DedObject*>(props.rope_emitter_objects[i]));
        for (auto i = terrain_start; i < props.terrain_objects.size(); i++)
            level->add_to_selection(static_cast<DedObject*>(props.terrain_objects[i]));
        for (auto i = directional_light_start; i < props.directional_light_objects.size(); i++)
            level->add_to_selection(static_cast<DedObject*>(props.directional_light_objects[i]));
        for (auto i = waypoint_helper_start; i < props.waypoint_helper_objects.size(); i++)
            level->add_to_selection(static_cast<DedObject*>(props.waypoint_helper_objects[i]));
        for (auto i = ambience_region_start; i < props.ambience_region_objects.size(); i++)
            level->add_to_selection(static_cast<DedObject*>(props.ambience_region_objects[i]));
        for (auto i = reflection_probe_start; i < props.reflection_probe_objects.size(); i++)
            level->add_to_selection(static_cast<DedObject*>(props.reflection_probe_objects[i]));

        // Refresh console display to include newly selected Alpine objects
        // (stock FUN_00423460 runs inside FUN_00438340, before our hook loads them)
        level->update_console_display();

        // Add Alpine objects to the User-Defined Group entry created by the stock
        // group load. The stock loader (FUN_004365c0) populates each GroupEntry's objects
        // VArray from the file; we add Alpine objects to the same VArray so they appear
        // in the group.
        //
        // Limitation: our Alpine chunk format doesn't encode per-group membership, so
        // if multiple groups were imported at once, Alpine objects are added to the first
        // new user-defined group only. This matches the typical single-group import case.
        auto& mg = level->moving_groups;
        int new_groups = mg.size - g_moving_groups_size_before_load;
        // Safety cap: never iterate more than 16 new entries to guard against corruption
        if (new_groups > 0 && new_groups <= 16) {
            for (int gi = g_moving_groups_size_before_load; gi < mg.size; gi++) {
                auto* entry = mg.data_ptr[gi];
                if (!entry) continue;
                if (!entry->is_user_defined()) continue;
                for (auto i = mesh_start; i < props.mesh_objects.size(); i++)
                    entry->objects.push_back(static_cast<DedObject*>(props.mesh_objects[i]));
                for (auto i = note_start; i < props.note_objects.size(); i++)
                    entry->objects.push_back(static_cast<DedObject*>(props.note_objects[i]));
                for (auto i = corona_start; i < props.corona_objects.size(); i++)
                    entry->objects.push_back(static_cast<DedObject*>(props.corona_objects[i]));
                for (auto i = bag_start; i < props.bag_objects.size(); i++)
                    entry->objects.push_back(static_cast<DedObject*>(props.bag_objects[i]));
                for (auto i = weather_region_start; i < props.weather_region_objects.size(); i++)
                    entry->objects.push_back(static_cast<DedObject*>(props.weather_region_objects[i]));
                for (auto i = vehicle_factory_start; i < props.vehicle_factory_objects.size(); i++)
                    entry->objects.push_back(static_cast<DedObject*>(props.vehicle_factory_objects[i]));
                for (auto i = projection_camera_start; i < props.projection_camera_objects.size(); i++)
                    entry->objects.push_back(static_cast<DedObject*>(props.projection_camera_objects[i]));
                for (auto i = rope_emitter_start; i < props.rope_emitter_objects.size(); i++)
                    entry->objects.push_back(static_cast<DedObject*>(props.rope_emitter_objects[i]));
                for (auto i = terrain_start; i < props.terrain_objects.size(); i++)
                    entry->objects.push_back(static_cast<DedObject*>(props.terrain_objects[i]));
                for (auto i = directional_light_start; i < props.directional_light_objects.size(); i++)
                    entry->objects.push_back(static_cast<DedObject*>(props.directional_light_objects[i]));
                for (auto i = waypoint_helper_start; i < props.waypoint_helper_objects.size(); i++)
                    entry->objects.push_back(static_cast<DedObject*>(props.waypoint_helper_objects[i]));
                for (auto i = ambience_region_start; i < props.ambience_region_objects.size(); i++)
                    entry->objects.push_back(static_cast<DedObject*>(props.ambience_region_objects[i]));
                for (auto i = reflection_probe_start; i < props.reflection_probe_objects.size(); i++)
                    entry->objects.push_back(static_cast<DedObject*>(props.reflection_probe_objects[i]));

                // Apply brush group properties: map serialization index → final brush UID
                // via the group entry's brushes VArray (same order as serialized).
                if (!brush_group_entries.empty()) {
                    auto& brushes = entry->brushes;
                    int applied = 0;
                    for (auto& bge : brush_group_entries) {
                        if (bge.brush_index >= static_cast<uint32_t>(brushes.size))
                            continue;
                        auto* brush = brushes.data_ptr[bge.brush_index];
                        if (!brush) continue;
                        int uid = brush->uid;

                        if (bge.flags & 1) { // geoable
                            if (std::find(props.geoable_brush_uids.begin(),
                                          props.geoable_brush_uids.end(), uid)
                                == props.geoable_brush_uids.end()) {
                                props.geoable_brush_uids.push_back(uid);
                            }
                        }
                        if (bge.flags & 4) { // no shadow cast
                            if (std::find(props.no_shadow_cast_brush_uids.begin(),
                                          props.no_shadow_cast_brush_uids.end(), uid)
                                == props.no_shadow_cast_brush_uids.end()) {
                                props.no_shadow_cast_brush_uids.push_back(uid);
                            }
                        }
                        if (bge.flags & 2) { // breakable
                            if (std::find(props.breakable_brush_uids.begin(),
                                          props.breakable_brush_uids.end(), uid)
                                == props.breakable_brush_uids.end()) {
                                props.breakable_brush_uids.push_back(uid);
                                props.breakable_room_uids.push_back(0); // computed at .rfl save time
                                props.breakable_materials.push_back(bge.material);
                            }
                        }
                        applied++;
                    }
                    xlog::info("[AlpineObj] Applied {} brush properties from group", applied);
                }

                break; // Only add to the first user-defined group
            }
        }

        xlog::info("[AlpineObj] Loaded {} meshes, {} notes, {} coronas, {} bags, {} weather regions, "
            "{} vehicle factories, {} projection cameras, {} rope emitters, {} terrains, {} directional lights, "
            "{} waypoint helpers, {} ambience regions, {} reflection probes from group",
            meshes_loaded, notes_loaded, coronas_loaded, bags_loaded, weather_regions_loaded,
            vehicle_factories_loaded, projection_cameras_loaded, rope_emitters_loaded, terrains_loaded,
            directional_lights_loaded, waypoint_helpers_loaded, ambience_regions_loaded, reflection_probes_loaded);
    },
};

// ─── Install ────────────────────────────────────────────────────────────────

void ApplyAlpineObjectPatches()
{
    alpine_properties_patch.install();
    alpine_generate_uid_hook.install();
    alpine_tree_patch.install();
    alpine_pick_patch.install();
    alpine_click_pick_patch.install();
    alpine_copy_begin_hook.install();
    alpine_copy_hook.install();
    AsmWriter(0x00448659).jmp(alpine_paste_wrapper);
    level_delete_selection_hook.install();
    group_import_retire_hook.install();
    alpine_paste_finalize_patch.install();
    alpine_undo_readd_patch.install();
    level_undo_apply_hook.install();
    level_destroy_object_hook.install();
    alpine_create_group_hook.install();
    alpine_add_to_group_hook.install();
    alpine_object_tree_patch.install();
    alpine_factory_hook.install();
    alpine_create_object_patch.install();
    alpine_middle_click_place_patch.install();
    alpine_hold_place_patch.install();
    alpine_render_surfaces_3d_patch.install();
    alpine_render_surfaces_portal_hook.install();
    alpine_render_surfaces_patch.install();
    alpine_render_patch.install();
    stock_vmesh_pass_render_hook.install();
    stock_vmesh_pass_selection_sphere_hook.install();
    vfx_part_render_hook.install();
    object_icon_hook.install();
    alpine_group_save_clear_hook.install();
    group_write_hook.install();
    group_duplicate_temp_open_hook.install();
    alpine_group_brush_save_capture_hook.install();
    alpine_group_type_collect_hook.install();
    alpine_group_save_hook.install();
    alpine_group_pre_load_hook.install();
    alpine_group_load_hook.install();

    xlog::info("[AlpineObj] Shared Alpine object patches applied");
}
