#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <utility>
#include <vector>
#include <patch_common/AsmWriter.h>
#include <patch_common/CallHook.h>
#include <patch_common/CodeInjection.h>
#include <patch_common/FunHook.h>
#include <patch_common/MemUtils.h>
#include <common/utils/list-utils.h>
#include <common/utils/string-utils.h>
#include "vehicle.h"
#include "vehicle_physics.h"
#include "vehicle_internal.h"
#include "vehicle_sync.h"
#include "vehicle_view.h"
#include "../alpine_packets.h"
#include "../server_internal.h"
#include "../../hud/hud.h"
#include "../../hud/multi_spectate.h"
#include "../../hud/remote_server_cfg_ui.h"
#include "../../misc/vote_panel.h"
#include "../../input/input.h"
#include "../../misc/alpine_settings.h"
#include "../../misc/level.h"
#include "../../misc/player.h"
#include "../../os/console.h"
#include "../../rf/ai.h"
#include "../../rf/entity.h"
#include "../../rf/gameseq.h"
#include "../../rf/gr/gr.h"
#include "../../rf/item.h"
#include "../../rf/multi.h"
#include "../../rf/object.h"
#include "../../rf/os/console.h"
#include "../../rf/physics.h"
#include "../../rf/glare.h"
#include "../../rf/player/camera.h"
#include "../../rf/player/control_config.h"
#include "../../rf/player/player.h"
#include "../../rf/vmesh.h"
#include "../../rf/weapon.h"

// Stock's automobile eye input, reinstated for a Bullet-driven car: vphys bypasses
// physics_simulate_entity, so the one store at 0x0049E2D6 that gives a driver his view pitch is gone.
void vehicle_feed_automobile_eye_input(rf::Entity* ep)
{
    // MP only: stock's own store is gated (0x0049E195/0x0049E1A6) and this one is not.
    if (!rf::is_multi) {
        return;
    }
    if (!(ep->p_data.flags & rf::PF_AUTOMOBILE) || !vehicle_physics_class_syncs_driver_aim(ep)) {
        return;
    }
    if (!rf::local_player_entity || vehicle_driver_entity(ep) != rf::local_player_entity) {
        return;
    }
    rf::EntityControlData& cd = ep->control_data;
    const bool camera_owns_look = vehicle_physics_camera_owns_driver_look();
    const float look = camera_owns_look ? 0.0f : ep->ai.ci.rot.x;
    cd.delta_eye_phb.x = ep->info->rot_acceleration * look * ep->p_data.frame_time_left;
    cd.delta_eye_phb.y = 0.0f;
    cd.delta_eye_phb.z = 0.0f;
    const float yaw_look = camera_owns_look ? 0.0f : ep->ai.ci.rot.y;
    vehicle_physics_camera_fp_aim_input(ep, ep->info->rot_acceleration * yaw_look * ep->p_data.frame_time_left);
}

rf::Entity* vehicle_local_driven_vehicle()
{
    // No rider-dying test: a dying driver still holds the seat.
    rf::Entity* rider = rf::local_player_entity;
    rf::Entity* vehicle = vehicle_ridden_hull(rider);
    return vehicle && vehicle_driver_entity(vehicle) == rider ? vehicle : nullptr;
}

// A passenger is defined by what his seat does NOT do: it neither drives nor owns the hull's weapon.
rf::Entity* vehicle_passenger_vehicle(rf::Entity* rider)
{
    if (!rider || rf::entity_is_dying(rider)) {
        return nullptr;
    }
    rf::Entity* vehicle = vehicle_ridden_live_hull(rider);
    if (!vehicle) {
        return nullptr;
    }
    if (vehicle_driver_entity(vehicle) == rider || vehicle_firing_seat_occupant(vehicle) == rider) {
        return nullptr;
    }
    return vehicle;
}

namespace
{
    // The entity whose first-person view this machine draws: the local player's, or the spectate
    // target's. Null when the view is nobody's eyes (third person, orbit, freelook, static camera).
    rf::Entity* vehicle_fp_view_entity()
    {
        if (!rf::local_player) {
            return nullptr;
        }
        if (multi_spectate_is_spectating()) {
            if (!multi_spectate_is_first_person()) {
                return nullptr;
            }
            rf::Player* target = multi_spectate_get_target_player();
            return target ? rf::entity_from_handle(target->entity_handle) : nullptr;
        }
        return rf::local_player_entity;
    }

    // gameplay_render_frame draws the scene from the camera less 0.14 fvec (0x00431C75..0x00431C97),
    // except while the render player rides a driller (0x00431CB5).
    float vehicle_scene_eye_pullback()
    {
        rf::Entity* ep = rf::local_player_entity;
        rf::Entity* host = ep ? rf::entity_from_handle(ep->host_handle) : nullptr;
        return host && rf::entity_is_driller(host) ? 0.0f : 0.14f;
    }

    // The one case the stock reach test (0x0048AA30) cannot answer: it walks the LOCAL players array
    // and a spectator's own body is dead, so nothing but his seat identifies the spectated driver.
    bool vehicle_fp_spectated_ride(rf::Entity* ep)
    {
        if (!rf::is_multi || !multi_spectate_is_first_person()
            || !vehicle_is_synced_entity_type(ep)) {
            return false;
        }
        rf::Entity* viewer = vehicle_fp_view_entity();
        return viewer && vehicle_driver_entity(ep) == viewer;
    }

    // Widens the hide block's REACH to that driver; everything downstream stays stock.
    bool __cdecl vehicle_render_hide_reaches(rf::Entity* ep)
    {
        return vehicle_fp_spectated_ride(ep) || rf::obj_is_local_player_or_mount(ep);
    }

    // The frame entity_render draws a turret in on this machine (0x00421B36..0x00421B68).
    rf::Matrix3& vehicle_turret_draw_orient(rf::Entity* turret)
    {
        return rf::entity_is_turret(turret) && vehicle_render_hide_reaches(turret) ? turret->eye_orient
                                                                                  : turret->orient;
    }

    // obj_render_all poses an entity's primary muzzle glare through eye_orient on every machine, so on a
    // level-drawn turret it pitched off the barrel. Replaces LEA ECX,[ESI+0x7E0] (6 bytes, no jump in).
    CodeInjection obj_render_turret_muzzle_glare_frame_injection{
        0x00488804,
        [](auto& regs) {
            rf::Entity* ep = regs.esi;
            if (rf::is_multi && vehicle_is_synced_entity_type(ep) && vehicle_hull_is_turret(ep)) {
                regs.ecx = &vehicle_turret_draw_orient(ep);
                regs.eip = 0x0048880A;
            }
        },
    };

    // render_player is the player the frame is rendered for and the caller compares this result against
    // it, so answering with it carries the spectated hull past that compare.
    rf::Player* __cdecl vehicle_render_hide_view_player(rf::Entity* ep)
    {
        if (vehicle_fp_spectated_ride(ep)) {
            if (rf::render_player) {
                return rf::render_player;
            }
        }
        return rf::player_from_local_obj_or_mount(ep);
    }

    // entity_render's hide block exempts a jeep carrying a gunner, but keys on the SEAT being
    // occupied rather than on who is looking. The hook replaces ADD ESP,4 + TEST AL,AL, emulates the
    // cleanup and picks the branch itself rather than leaving the JZ to read flags it has clobbered.
    CodeInjection entity_render_fp_vehicle_hide_injection{
        0x004219F3,
        [](auto& regs) {
            regs.esp += 4; // the ADD ESP,4 this hook replaced
            auto* ep = reinterpret_cast<rf::Entity*>(regs.esi.value);
            const bool gunner_exemption = (regs.eax.value & 0xFF) != 0;
            bool force_hide = false;
            if (rf::is_multi && vehicle_is_synced_entity_type(ep)) {
                rf::Entity* viewer = vehicle_fp_view_entity();
                force_hide = viewer && vehicle_driver_entity(ep) == viewer;
            }
            regs.eip = gunner_exemption && !force_hide ? 0x004219FE : 0x00421C29;
        },
    };

    static auto& entity_jeep_has_gunner = addr_as_ref<bool(rf::Entity*)>(0x0042AD20);

    int vehicle_apc_minigun_tag(rf::Entity* hull);

    // The hull entity_render's hide block (0x00421996..0x004219F8, as patched above) leaves out of this view.
    bool vehicle_hull_hidden_from_view(rf::Entity* hull)
    {
        if (!rf::is_multi || !hull || !rf::local_player || !vehicle_is_synced_entity_type(hull)
            || rf::entity_is_driller(hull) || rf::entity_is_turret(hull)) {
            return false;
        }
        if (!multi_spectate_is_spectating()
            && (!rf::local_player->cam || rf::local_player->cam->mode != rf::CAMERA_FIRST_PERSON)) {
            return false;
        }
        rf::Entity* viewer = vehicle_fp_view_entity();
        if (!viewer) {
            return false;
        }
        // Locally the hide is also reached only through his own host link (0x0048AA30).
        const bool local = viewer == rf::local_player_entity;
        if (local && viewer->host_handle != hull->handle) {
            return false;
        }
        return vehicle_driver_entity(hull) == viewer || (local && !entity_jeep_has_gunner(hull));
    }

    // A hull's attached glares are objects of their own that its hide never reaches, so its headlights
    // floated in the cockpit view. Skipping the queue leaves flag 0x80000000 clear, which the flare pass
    // (0x004154F0) answers by zeroing the fade. Replaces MOV AL,[ESI+0x28C] (6 bytes, no jump in).
    CodeInjection obj_render_hidden_hull_glare_injection{
        0x00488489,
        [](auto& regs) {
            auto* glare = reinterpret_cast<rf::Glare*>(regs.esi.value);
            if (vehicle_hull_hidden_from_view(rf::entity_from_handle(glare->parent_handle))) {
                regs.eip = 0x004884EC;
            }
        },
    };

    // A hull with no weapon mesh gets its third-person muzzle glare at EntityInfo +0xF4 (`muzzle_1`); the
    // APC minigun's goes where its rounds are drawn from. EAX is that tag; replaces the two LEAs at
    // 0x00488A7A (8 bytes, no jump in).
    CodeInjection obj_render_apc_muzzle_glare_tag_injection{
        0x00488A7A,
        [](auto& regs) {
            rf::Entity* ep = regs.esi;
            if (rf::is_multi && vehicle_is_synced_entity_type(ep)) {
                if (const int tag = vehicle_apc_minigun_tag(ep); tag >= 0) {
                    regs.eax = tag;
                }
            }
        },
    };

    // The fire point sits beside the first-person eye, so the cockpit flash is drawn out along the gun's
    // line instead: in view, and clear of the cockpit glass.
    constexpr float apc_cockpit_flash_ahead = 3.0f;

    // 0x004A7860's cockpit muzzle glare, just posed at `muzzle_1` into its out pos ([ESP+0x2C] here, the
    // six arguments still pushed). Replaces MOV EDX,[EDI+0x3C] + LEA EAX,[ESP+0x38] (7 bytes, no jump in).
    CodeInjection player_cockpit_apc_muzzle_flash_pos_injection{
        0x004A799A,
        [](auto& regs) {
            rf::Entity* hull = regs.esi;
            rf::Vector3 pos{};
            if (rf::is_multi && vehicle_is_synced_entity_type(hull) && vehicle_apc_minigun_muzzle_pos(hull, &pos)) {
                addr_as_ref<rf::Vector3>(regs.esp + 0x2C) = pos + hull->orient.fvec * apc_cockpit_flash_ahead;
            }
        },
    };

    // gameplay_render_frame's cockpit gate (0x0043294F..0x0043297F) requires local_player_entity to
    // exist and be riding a use_function-1 vehicle, which a spectator fails outright.
    rf::Player* vehicle_cockpit_view_player()
    {
        if (!rf::is_multi || !multi_spectate_is_first_person()) {
            return nullptr;
        }
        rf::Player* target = multi_spectate_get_target_player();
        rf::Entity* viewer = target ? rf::entity_from_handle(target->entity_handle) : nullptr;
        if (!viewer) {
            return nullptr;
        }
        rf::Entity* vehicle = vehicle_synced_entity(viewer->host_handle);
        if (!vehicle) {
            return nullptr;
        }
        return vehicle_driver_entity(vehicle) == viewer ? target : nullptr;
    }

    // Replaces the MOV EAX,[local_player_entity] the gate opens with (five bytes either way) and
    // tightens the condition from RIDING to DRIVING.
    rf::Entity* __cdecl vehicle_cockpit_view_entity()
    {
        if (rf::Player* pp = vehicle_cockpit_view_player()) {
            return rf::entity_from_handle(pp->entity_handle);
        }
        rf::Entity* viewer = rf::local_player_entity;
        if (rf::is_multi && viewer) {
            rf::Entity* vehicle = vehicle_synced_entity(viewer->host_handle);
            if (vehicle && vehicle_driver_entity(vehicle) != viewer) {
                return nullptr; // a passenger or the jeep gunner: the gate's TEST EAX,EAX closes it
            }
        }
        return viewer;
    }

    void __cdecl vehicle_render_cockpit_for_view(rf::Player* render_player)
    {
        rf::Player* pp = vehicle_cockpit_view_player();
        // The fighter's cockpit muzzle flash (0x004A8360) is drawn in the current colour and never
        // sets it, unlike the fpgun's (0x004AB1A0), so it would take whatever the last draw left.
        rf::gr::set_color(255, 255, 255, 255);
        rf::player_cockpit_render(pp ? pp : render_player);
    }

    // VMesh::instance is the V3d pointer, not a generation counter, so this key is only valid within a
    // level: vehicle_view_level_init must drop the entry with the meshes.
    struct VehicleViewPropCache
    {
        const rf::VMesh* vmesh = nullptr;
        const void* instance = nullptr;
        int index = -1;
    };
    VehicleViewPropCache g_driller_view_forward_cache;

    int vehicle_driller_view_forward_index(rf::VMesh* vmesh)
    {
        VehicleViewPropCache& cache = g_driller_view_forward_cache;
        if (cache.vmesh != vmesh || cache.instance != vmesh->instance) {
            cache.vmesh = vmesh;
            cache.instance = vmesh->instance;
            cache.index = rf::vmesh_lookup_prop_point(vmesh, "view_forward");
        }
        return cache.index;
    }

    void __cdecl vehicle_driller_view_apply(rf::Player* pp, rf::Entity* driller, rf::Vector3* out_pos, rf::Matrix3* out_orient)
    {
        if (rf::is_multi && pp && driller && driller->vmesh && pp->cockpit_data.camera_index == 0) {
            const int tag = vehicle_driller_view_forward_index(driller->vmesh);
            if (tag >= 0) {
                rf::Matrix3 tag_orient{};
                rf::vmesh_get_prop_point_transform(driller->vmesh, tag, &driller->orient, &driller->pos,
                                                   &tag_orient, out_pos);
            }
        }
        rf::player_cockpit_get_view(pp, driller, out_pos, out_orient);
    }

    // The driller view of the driver a first-person spectator watches, as his own machine builds it.
    bool vehicle_spectated_driller_view(rf::Vector3* out_pos, rf::Matrix3* out_orient)
    {
        rf::Player* pp = vehicle_cockpit_view_player();
        rf::Entity* rider = pp ? rf::entity_from_handle(pp->entity_handle) : nullptr;
        rf::Entity* vehicle = rider ? rf::entity_from_handle(rider->host_handle) : nullptr;
        if (!vehicle || !rf::entity_is_driller(vehicle)) {
            return false;
        }
        vehicle_driller_view_apply(pp, vehicle, out_pos, out_orient);
        return true;
    }

    // gameplay_render_frame's driller view (0x00431C09..0x00431C3D) asks the render player's own entity,
    // which a spectator's is not. Hooked at the eye orient copy, the eye's last write before it. The eye
    // is pushed forward by the pullback it then still gets (0x00431C75), which the driller's skips.
    CallHook<void __fastcall(rf::Matrix3*, int, const rf::Matrix3*)> gameplay_render_eye_orient_copy_hook{
        0x00431BDF,
        [](rf::Matrix3* eye_orient, int edx, const rf::Matrix3* src) FASTCALL_LAMBDA {
            gameplay_render_eye_orient_copy_hook.call_target(eye_orient, edx, src);
            static auto& eye_pos = addr_as_ref<rf::Vector3>(0x0062FD90);
            if (rf::is_multi && vehicle_spectated_driller_view(&eye_pos, eye_orient)) {
                eye_pos += eye_orient->fvec * vehicle_scene_eye_pullback();
            }
            rf::Entity* apc = nullptr;
            rf::Entity* driver = nullptr;
            rf::Vector3 aim{};
            if (vehicle_fp_apc_view(&apc, &driver)) {
                vehicle_fp_apc_aim_split(apc, driver, &aim, eye_orient);
            }
        },
    };

    // Keyed by the shared mesh data the lookup reads (0x00501220), so hulls of one class share an entry.
    using VehiclePropIndexCache = std::vector<std::pair<const void*, int>>;
    VehiclePropIndexCache g_driver_view_forward_cache;
    VehiclePropIndexCache g_apc_minigun_cache;

    int vehicle_cached_prop_index(rf::Entity* hull, const char* name, VehiclePropIndexCache& cache)
    {
        rf::VMesh* vmesh = hull->vmesh;
        const void* key = vmesh->type == rf::MESH_TYPE_CHARACTER ? vmesh->mesh
                        : vmesh->type == rf::MESH_TYPE_STATIC    ? vmesh->instance
                                                                 : nullptr;
        // An anim fx mesh is per instance, so caching it would grow with every respawn.
        if (!key) {
            return rf::vmesh_lookup_prop_point(vmesh, name);
        }
        auto it = std::find_if(cache.begin(), cache.end(), [key](const auto& e) { return e.first == key; });
        if (it == cache.end()) {
            cache.emplace_back(key, rf::vmesh_lookup_prop_point(vmesh, name));
            return cache.back().second;
        }
        return it->second;
    }

    int vehicle_driver_view_forward_index(rf::Entity* hull)
    {
        return vehicle_cached_prop_index(hull, "view_forward", g_driver_view_forward_cache);
    }

    // The APC minigun is from_eye, so a player driver's rounds leave his eye; stock only uses this prop for
    // an AI driver (0x0041B350), and it is where the gun sits on the hull.
    int vehicle_apc_minigun_tag(rf::Entity* hull)
    {
        if (!hull || !hull->vmesh || vehicle_damage_class(hull) != VDC_APC) {
            return -1;
        }
        return vehicle_cached_prop_index(hull, "primary_1", g_apc_minigun_cache);
    }

    // A driven hull whose mesh carries `view_forward` puts its driver's eye there, not on his seat.
    // Not the driller: its tag is the cockpit camera alone, and its eye feeds fire and use reach.
    bool vehicle_driver_view_forward_pos(rf::Entity* hull, const rf::Entity* rider, rf::Vector3* out_pos)
    {
        if (!hull || !hull->vmesh || hull->info->use_function != rf::ENTITY_USE_VEHICLE
            || rf::entity_is_driller(hull) || vehicle_driver_entity(hull) != rider) {
            return false;
        }
        const int tag = vehicle_driver_view_forward_index(hull);
        if (tag < 0 || rider->host_tag_handle < 0) {
            return false;
        }
        // A seat-to-tag shift on his own attach-pass pos, so the eye keeps stock's per-frame timing.
        rf::Matrix3 tag_orient{};
        rf::Vector3 view_world{};
        rf::Vector3 seat_world{};
        rf::vmesh_get_prop_point_transform(hull->vmesh, tag, &hull->orient, &hull->pos, &tag_orient, &view_world);
        rf::vmesh_get_prop_point_transform(hull->vmesh, rider->host_tag_handle, &hull->orient, &hull->pos,
                                           &tag_orient, &seat_world);
        *out_pos = rider->pos + (view_world - seat_world);
        return true;
    }

    // entity_update_liquid_status ejects the LOCAL player from a ridden mount the instant it dips
    // under water - client-only, so the server keeps his seat. The flags set before it are kept.
    CodeInjection entity_liquid_status_no_vehicle_eject_injection{
        0x00429187,
        [](auto& regs) {
            rf::Object* obj = regs.esi;
            if (rf::is_multi && obj && obj->type == rf::OT_ENTITY
                && vehicle_is_synced_entity_type(static_cast<rf::Entity*>(obj))) {
                regs.eip = 0x00429277;
            }
        },
    };

    // controls_process turns the weapon off on the entity's HOST when the fire control is not held,
    // so a jeep driver who is not shooting cancels his gunner's fire every frame. The block opens at
    // 0x00430E73 (6 bytes, fall-through, no incoming jumps; ESI is the entity), rejoins 0x00430EBF.
    CodeInjection controls_process_host_weapon_off_injection{
        0x00430E73,
        [](auto& regs) {
            if (!rf::is_multi) {
                return;
            }
            rf::Entity* rider = regs.esi;
            rf::Entity* vehicle = rider ? vehicle_synced_entity(rider->host_handle) : nullptr;
            if (vehicle
                && (rf::is_server || vehicle_firing_seat_occupant(vehicle) != rider)) {
                regs.eip = 0x00430EBF;
            }
        },
    };

    // For every seat but the jeep gunner's the rider's eye frame is a per-frame copy of the HULL's,
    // but 0x0049DE50 also rebuilds it from angles that stopped receiving input when he boarded - so
    // re-assert the copy immediately before the read rather than race the entity-list order.
    void vehicle_settle_occupant_eye_orient(rf::Entity* vehicle, rf::Entity* occupant)
    {
        if (occupant->host_handle != vehicle->handle
            || (occupant->obj_flags & rf::OF_KEEP_ORIENT_ON_HOST)) {
            return;
        }
        occupant->eye_orient = vehicle->eye_orient;
    }

    rf::Player* vehicle_weapon_eye_player(rf::Object* obj)
    {
        auto* ep = obj && obj->type == rf::OT_ENTITY ? static_cast<rf::Entity*>(obj) : nullptr;
        if (vehicle_is_synced_entity_type(ep)) {
            if (rf::Entity* occupant = vehicle_firing_seat_occupant(ep)) {
                if (rf::Player* pp = rf::player_from_entity_handle(occupant->handle)) {
                    vehicle_settle_occupant_eye_orient(ep, occupant);
                    return pp;
                }
            }
        }
        return rf::player_from_local_obj_or_mount(obj);
    }

    // entity_get_weapon_fire_pos_orient dereferences this CALL's result unconditionally at 0x0041B196.
    // No trampoline: the replaced CALL is rel32 and the handler always sets eip. The refusal path pops
    // the PUSH ESI at 0x0041B190 by hand before the "no rider entity" tail (0x0041B33F).
    CodeInjection entity_weapon_fire_pos_eye_player_injection{
        0x0041B191,
        [](auto& regs) {
            rf::Object* obj = regs.esi;
            rf::Player* pp = vehicle_weapon_eye_player(obj);
            if (!pp) {
                regs.esp += 4;
                regs.eip = 0x0041B33F;
                return;
            }
            regs.eax = pp;
            regs.eip = 0x0041B196;
        },
        false,
    };

    // player_fpgun_load_weapon_mesh: a vehicle weapon whose fpgun mesh is not loaded lands in the
    // engine's fatal error loop at 0x004AE1FA. 0x004AE1F3 is the MOV EAX,[ESI+0x34] that reads the
    // handle; bail through the function's own "return 0" tail (0x004AE0FA), same four pushed regs.
    CodeInjection player_fpgun_load_weapon_mesh_null_guard{
        0x004AE1F3,
        [](auto& regs) {
            auto* pp = reinterpret_cast<rf::Player*>(static_cast<uintptr_t>(regs.esi));
            if (rf::is_multi && !pp->weapon_mesh_handle) {
                regs.eax = 0;
                regs.eip = 0x004AE0FA;
            }
        },
    };

    // entity_eject_shell dereferences a Player unconditionally, and for a vehicle weapon that player
    // is the jeep gunner, whose weapon_mesh_handle is null on a dedicated server. 0x0042A30E is the
    // last instruction before the branch commits; 0x0042A56E is the tail its own early-outs take.
    CodeInjection entity_eject_shell_fpgun_null_guard{
        0x0042A30E,
        [](auto& regs) {
            auto* pp = reinterpret_cast<rf::Player*>(static_cast<uintptr_t>(regs.ebx));
            if (!pp || !pp->weapon_mesh_handle) {
                regs.eip = 0x0042A56E;
            }
        },
    };

    // A body frame that IS the seat frame. Not the jeep gunner's: he aims the gun by turning.
    bool vehicle_rider_holds_seat_pose(rf::Entity* ep)
    {
        return vehicle_rider_pose_is_seat_locked(ep) && !rf::entity_is_jeep_gunner(ep);
    }

    // The seat supplies pitch and roll; the gunner's forward is the seat-plane direction on his aim's
    // compass heading, so the gun he turns stays on his aim. A hull on its side has no compass heading
    // to keep, so there his heading is simply projected into the seat plane, blended in as it tips.
    rf::Matrix3 vehicle_gunner_body_orient(const rf::Matrix3& seat, float heading)
    {
        const rf::Vector3 facing{std::sin(heading), 0.0f, std::cos(heading)};
        const rf::Vector3 side{std::cos(heading), 0.0f, -std::sin(heading)};
        auto unit = [](const rf::Vector3& v) {
            const float l = v.len();
            return l >= 1e-4f ? v * (1.0f / l) : rf::Vector3{0.0f, 0.0f, 0.0f};
        };
        rf::Vector3 compass = side.cross(seat.uvec);
        if (compass.dot_prod(facing) < 0.0f) {
            compass = compass * -1.0f;
        }
        const rf::Vector3 projected = facing - seat.uvec * facing.dot_prod(seat.uvec);
        const float upright = std::clamp((std::fabs(seat.uvec.y) - 0.1f) / 0.25f, 0.0f, 1.0f);
        const rf::Vector3 dir = unit(compass) * upright + unit(projected) * (1.0f - upright);
        float c = dir.dot_prod(seat.fvec);
        float s = dir.dot_prod(seat.rvec);
        const float len = std::sqrt(c * c + s * s);
        if (!(len >= 1e-4f)) {
            return seat;
        }
        c /= len;
        s /= len;
        rf::Matrix3 body;
        body.uvec = seat.uvec;
        body.fvec = seat.fvec * c + seat.rvec * s;
        body.rvec = seat.rvec * c - seat.fvec * s;
        return body;
    }

    // A synced turret's seat yaws with the hull and never pitches, so neither may its rider's torso.
    bool vehicle_rider_of_synced_turret(rf::Entity* ep)
    {
        return rf::is_multi && vehicle_hull_is_turret(vehicle_ridden_hull(ep));
    }

    // obj_attach_update resolves a TURRET host's tags through its eye_orient (0x004876DC), which
    // pitches with the aim. Only the gunner's own machine draws the turret pitched, so a synced
    // turret seats its rider's BODY level everywhere, keeping his hitbox where watchers draw him.
    CallHook<int __fastcall(rf::Object*, int)> obj_attach_update_host_use_function_hook{
        0x004876D7,
        [](rf::Object* host, int edx) FASTCALL_LAMBDA {
            const int use_function = obj_attach_update_host_use_function_hook.call_target(host, edx);
            if (use_function == rf::ENTITY_USE_TURRET && rf::is_multi && host->type == rf::OT_ENTITY
                && vehicle_is_synced_entity_type(static_cast<rf::Entity*>(host))) {
                return static_cast<int>(rf::ENTITY_USE_NONE);
            }
            return use_function;
        },
    };

    // His EYE keeps stock's pitched seat: it is the from-eye muzzle and the gunner's own view, which
    // his machine draws with the turret pitched. The pitched seat is swapped in only for the call.
    FunHook<void(rf::Entity*)> entity_calc_eye_pos_hook{
        0x004194E0,
        [](rf::Entity* ep) {
            rf::Entity* host = rf::is_multi && ep->host_handle != -1 ? vehicle_ridden_hull(ep) : nullptr;
            // Position only: the seat's frame still orients his eye.
            if (rf::Vector3 view_pos; vehicle_driver_view_forward_pos(host, ep, &view_pos)) {
                const rf::Vector3 body_pos = ep->pos;
                ep->pos = view_pos;
                entity_calc_eye_pos_hook.call_target(ep);
                ep->pos = body_pos;
                return;
            }
            if (!vehicle_hull_is_turret(host) || ep->host_tag_handle < 0 || !host->vmesh) {
                entity_calc_eye_pos_hook.call_target(ep);
                return;
            }
            const rf::Vector3 body_pos = ep->pos;
            const rf::Matrix3 body_orient = ep->orient;
            rf::vmesh_get_prop_point_transform(host->vmesh, ep->host_tag_handle, &host->eye_orient,
                                               &host->pos, &ep->orient, &ep->pos);
            entity_calc_eye_pos_hook.call_target(ep);
            ep->pos = body_pos;
            ep->orient = body_orient;
        },
    };

    // entity_should_bend_spine gates a pose modifier whose blend timer resets on every true->false
    // flip, and for a remote seated rider the answer is not steady, so the drawn pose snaps.
    FunHook<bool(rf::Entity*)> entity_should_bend_spine_hook{
        0x0041A200,
        [](rf::Entity* ep) -> bool {
            if (vehicle_rider_pose_is_seat_locked(ep) || vehicle_rider_of_synced_turret(ep)) {
                return false;
            }
            return entity_should_bend_spine_hook.call_target(ep);
        },
    };

    // Refuse only synced vehicles: a blanket is_multi refusal broke scripted entity_follow_path.
    FunHook<bool(int)> entity_process_path_hook{
        0x0040A9B0,
        [](int entity_handle) -> bool {
            if (rf::is_multi && vehicle_is_synced_entity_type(rf::entity_from_handle(entity_handle))) {
                return false;
            }
            return entity_process_path_hook.call_target(entity_handle);
        },
    };

    // Hooked at entity_process_post, the engine's own rider/host reconciliation point.
    FunHook<void(rf::Entity*)> entity_process_post_passenger_orient_hook{
        0x0041E4B0,
        [](rf::Entity* ep) {
            entity_process_post_passenger_orient_hook.call_target(ep);

            // time_since_spine_bend must NOT be touched here: entity_apply_aim_bend_hook owns that field
            // and needs it to ADVANCE to ever finish fading the aim bend out.

            if (!vehicle_pin_rider_body(ep)) {
                return;
            }
            // The engine placed his eye from the upright body its commit rebuilt; not the driver's, which
            // is the hull's.
            if (ep->obj_flags & rf::OF_KEEP_ORIENT_ON_HOST) {
                rf::entity_calc_eye_pos(ep);
            }

            // multi_obj_interp_orient (0x004842E0) rebuilds the body from phb, so phb must stay the
            // inverse of the seat matrix. Driver only: the others' phb.y carries their look.
            if (vehicle_rider_holds_seat_pose(ep) && !(ep->obj_flags & rf::OF_KEEP_ORIENT_ON_HOST)) {
                ep->control_data.phb = vehicle_matrix_phb(ep->orient);
            }
        },
    };

    // Refused on the pose READ, not on the aim stream: a driver's eye_phb pitch is his live vehicle aim.
    // Returning 0.0 is the engine's own completion signal, so the caller clears the timer and both bone
    // overrides itself.
    FunHook<float __cdecl(rf::Entity*, void*, int)> entity_apply_aim_bend_hook{
        0x0041DFB0,
        [](rf::Entity* ep, void* character_instance, int fade_in) -> float {
            if (vehicle_rider_holds_seat_pose(ep) || vehicle_rider_of_synced_turret(ep)) {
                return 0.0f;
            }
            return entity_apply_aim_bend_hook.call_target(ep, character_instance, fade_in);
        },
    };

    // The two seated-state gates, split by SEAT ROLE: seat 0 -> JEEP_DRIVE, the jeep gunner and every
    // PASSENGER -> JEEP_GUN. Both pickers run the turret test first, which keeps turret occupants out.

    // The JEEP_DRIVE gate: seat 0 and nobody else.
    bool __cdecl vehicle_state_is_vehicle_driver(rf::Entity* ep)
    {
        if (rf::entity_is_jeep_driver(ep)) {
            return true; // the stock answer, single player included
        }
        if (!vehicle_rider_pose_is_seat_locked(ep)) {
            return false; // on foot, a turret occupant, or single player
        }
        rf::Entity* host = rf::entity_from_handle(ep->host_handle);
        return host && vehicle_driver_entity(host) == ep;
    }

    // The JEEP_GUN gate for the LOCAL player's picker, whose site (0x004A5D5C) really does ask
    // entity_is_jeep_gunner in stock.
    bool __cdecl vehicle_state_is_gunner_or_passenger(rf::Entity* ep)
    {
        if (rf::entity_is_jeep_gunner(ep)) {
            return true; // the stock answer, single player included
        }
        // An APC driver is seat 0 and the weapon owner, so the passenger test never catches him.
        return vehicle_rider_pose_is_seat_locked(ep) && vehicle_passenger_vehicle(ep) != nullptr;
    }

    // The same gate for the REMOTE picker's site (0x0041F4E8), where stock asks entity_is_jeep_driver and
    // NOT the gunner test. Single player keeps the stock answer verbatim.
    bool __cdecl vehicle_state_is_gunner_or_passenger_remote(rf::Entity* ep)
    {
        if (!rf::is_multi) {
            return rf::entity_is_jeep_driver(ep);
        }
        return vehicle_state_is_gunner_or_passenger(ep);
    }

    // Wider than vehicle_rider_pose_is_seat_locked on purpose: turret gunners included.
    bool vehicle_rider_of_synced_vehicle(rf::Entity* ep)
    {
        return rf::is_multi && vehicle_ridden_hull(ep) != nullptr;
    }

    // entity_render's scanner block replaces the character's whole animation state with STAND at full
    // weight, and the pose is evaluated from those weights at DRAW time. Answering yes to the
    // entity_is_dying call it asks second skips that and leaves the seat animation in place.
    bool __cdecl vehicle_render_scanner_keeps_pose(rf::Entity* ep)
    {
        if (vehicle_rider_of_synced_vehicle(ep)) {
            return true;
        }
        return rf::entity_is_dying(ep);
    }

    // Whether entity_render draws the rider of a use_function-1 mount at all. Stock only ever carried a
    // player on a jeep, so every other class hides its occupants outright.
    bool __cdecl vehicle_render_rider_host_is_drawn(rf::Entity* host)
    {
        if (rf::is_multi && vehicle_is_synced_entity_type(host)) {
            return true;
        }
        return host && rf::entity_is_jeep(host);
    }

    // The first step of the freelook spectate zoom.
    constexpr float vehicle_gun_zoom_fov_divisor = 2.0f;

    rf::Entity* vehicle_local_zoom_gun()
    {
        if (!rf::is_multi || rf::is_dedicated_server || multi_spectate_is_spectating()) {
            return nullptr;
        }
        rf::Entity* hull = vehicle_local_firing_vehicle();
        // A third-person jeep gunner's camera orbits the hull, not along his aim.
        return vehicle_alt_fire_zooms(hull) && !vehicle_physics_camera_local_seat_is_orbit() ? hull : nullptr;
    }

    // The hull's own sounds play at its origin (ESI + 0x3C at every site), off to one side of every seat; stock
    // pan is direction-only, so a rider hears them hard to the right. The engine rev's start (0x0041F12D), the
    // per-frame updates of the hull's weapon-on sound (0x0041E585, Entity+0x81C: stock entity_turn_weapon_on starts
    // it 3D for any hull) and move loop (0x0041F247), and the FlySnd ambient slot's (0x00429737). The move loop's
    // start is left alone: its update corrects it the next frame.
    rf::Vector3 vehicle_hull_sound_pos(const rf::Vector3& pos)
    {
        auto* hull = reinterpret_cast<rf::Entity*>(
            reinterpret_cast<std::byte*>(const_cast<rf::Vector3*>(&pos)) - offsetof(rf::Object, pos));
        return vehicle_cabin_sound_pos(hull, pos);
    }

    CallHook<int(int, const rf::Vector3&, float, const rf::Vector3&, int)> entity_engine_rev_sound_play_hook{
        0x0041F12D,
        [](int handle, const rf::Vector3& pos, float volume, const rf::Vector3& unused, int group) {
            return entity_engine_rev_sound_play_hook.call_target(handle, vehicle_hull_sound_pos(pos), volume, unused,
                                                                 group);
        },
    };

    CallHook<void(int, const rf::Vector3&, const rf::Vector3&, float)> entity_hull_sound_update_hook{
        {0x0041E585, 0x0041F247},
        [](int instance, const rf::Vector3& pos, const rf::Vector3& vel, float volume) {
            entity_hull_sound_update_hook.call_target(instance, vehicle_hull_sound_pos(pos), vel, volume);
        },
    };

    CallHook<void(int, const rf::Vector3&)> entity_fly_sound_set_pos_hook{
        0x00429737,
        [](int ambient_slot, const rf::Vector3& pos) {
            entity_fly_sound_set_pos_hook.call_target(ambient_slot, vehicle_hull_sound_pos(pos));
        },
    };
} // namespace

bool vehicle_apc_minigun_muzzle_pos(rf::Entity* hull, rf::Vector3* out_pos)
{
    const int tag = vehicle_apc_minigun_tag(hull);
    if (tag < 0) {
        return false;
    }
    rf::Matrix3 tag_orient{};
    rf::vmesh_get_prop_point_transform(hull->vmesh, tag, &hull->orient, &hull->pos, &tag_orient, out_pos);
    return std::isfinite(out_pos->x + out_pos->y + out_pos->z);
}

rf::Vector3 vehicle_cabin_sound_pos(rf::Entity* hull, const rf::Vector3& pos)
{
    rf::Entity* viewer = vehicle_fp_view_entity();
    // The listener is the camera, at his eye only in first person: a seat's chase view, spectated or not, runs in
    // third person and a cutscene in its own mode.
    if (!hull || !hull->vmesh || !viewer || viewer->host_tag_handle < 0 || vehicle_ridden_hull(viewer) != hull
        || !rf::local_player->cam || rf::local_player->cam->mode != rf::CAMERA_FIRST_PERSON) {
        return pos;
    }
    rf::Matrix3 seat_orient{};
    rf::Vector3 seat{};
    rf::vmesh_get_prop_point_transform(hull->vmesh, viewer->host_tag_handle, &hull->orient, &hull->pos,
                                       &seat_orient, &seat);
    // His eye as a shift off his seat, so a `view_forward` driver's and a turret operator's are met too.
    const rf::Vector3 eye = seat + (viewer->eye_pos - viewer->pos);
    const rf::Vector3& rvec = hull->orient.rvec;
    const rf::Vector3 cabin_pos = pos + rvec * (eye - pos).dot_prod(rvec);
    return std::isfinite(cabin_pos.x + cabin_pos.y + cabin_pos.z) ? cabin_pos : pos;
}

void vehicle_view_level_init()
{
    g_driller_view_forward_cache = VehicleViewPropCache{};
    g_driver_view_forward_cache.clear();
    g_apc_minigun_cache.clear();
}

void vehicle_render_control_hints()
{
    if (!g_alpine_game_config.vehicle_control_hints || !rf::is_multi || rf::gameseq_get_state() != rf::GS_GAMEPLAY
        || multi_spectate_is_spectating() || is_hud_effectively_hidden() || g_remote_server_cfg_popup.is_active()
        || vote_panel_is_gameplay_overlay_active()) {
        return;
    }
    rf::Entity* rider = rf::local_player_entity;
    rf::Entity* hull = rider && !rf::entity_is_dying(rider) ? vehicle_ridden_live_hull(rider) : nullptr;
    if (!hull) {
        return;
    }

    // Each label names what the trigger does in THIS seat.
    const auto weapon_label = [](int weapon) {
        return weapon >= 0 && weapon < rf::num_weapon_types
            ? "Fire " + std::string{rf::weapon_types[weapon].display_name.c_str()}
            : std::string{};
    };
    std::string primary_label;
    std::string alt_label;
    const bool driller = rf::entity_is_driller(hull);
    if (vehicle_firing_seat_occupant(hull) == rider) {
        primary_label = driller ? "Use Drill" : weapon_label(hull->ai.current_primary_weapon);
        // A third-person jeep gunner's alt does nothing: his zoom is off in the orbit view. The driller's alt
        // is the stock cockpit camera cycle (0x004A8630), which only the first-person view shows.
        const bool orbit = vehicle_physics_camera_local_seat_is_orbit();
        alt_label = vehicle_alt_fire_zooms(hull) ? (vehicle_local_zoom_gun() ? "Zoom" : "")
                  : rf::entity_is_sub(hull)      ? "Detonate Torpedoes"
                  : driller                      ? (orbit ? "" : "Cycle Camera View")
                                                 : weapon_label(hull->ai.current_secondary_weapon);
    }
    else if (rf::entity_is_jeep(hull) && vehicle_seat_leech(hull, 0) == rider->handle) {
        primary_label = "Horn";
    }

    const std::string primary_bind = get_action_bind_name(rf::CC_ACTION_PRIMARY_ATTACK).c_str();
    const std::string alt_bind = get_action_bind_name(rf::CC_ACTION_SECONDARY_ATTACK).c_str();
    const std::string view_bind = get_action_bind_name(get_af_control(rf::AF_ACTION_SPECTATE_CHANGE_VIEW)).c_str();
    const std::string use_bind = get_action_bind_name(rf::CC_ACTION_USE).c_str();
    // The seat keys are fixed: vehicle_poll_seat_hotkeys reads 1-6 directly.
    const int seats = std::min(vehicle_seat_count(hull), 6);
    const std::string seat_keys = "1-" + std::to_string(seats);

    std::pair<const char*, const char*> hints[5];
    int n = 0;
    if (!primary_label.empty()) {
        hints[n++] = {primary_bind.c_str(), primary_label.c_str()};
    }
    if (!alt_label.empty()) {
        hints[n++] = {alt_bind.c_str(), alt_label.c_str()};
    }
    if (vehicle_physics_camera_local_can_toggle_view()) {
        hints[n++] = {view_bind.c_str(), "First / Third Person View"};
    }
    if (seats > 1) {
        hints[n++] = {seat_keys.c_str(), "Change Seat"};
    }
    hints[n++] = {use_bind.c_str(), vehicle_hull_is_turret(hull) ? "Exit Turret" : "Exit Vehicle"};
    hud_draw_control_hints(hints, n);
}

float vehicle_gun_zoom_fov_scale()
{
    const rf::Entity* gun = vehicle_local_zoom_gun();
    return gun && gun->handle == g_vehicle_state.gun_zoom_handle ? vehicle_gun_zoom_fov_divisor : 1.0f;
}

void vehicle_gun_zoom_do_frame()
{
    // Any frame without the zoomed gun manned drops the zoom, whatever ended the gunner's turn.
    const rf::Entity* gun = vehicle_local_zoom_gun();
    if (!gun || gun->handle != g_vehicle_state.gun_zoom_handle) {
        g_vehicle_state.gun_zoom_handle = -1;
    }
    // Tracked off the gun and through pauses too, so a press held from before is never an edge.
    const bool alt_down = rf::local_player
        && rf::control_is_control_down(&rf::local_player->settings.controls, rf::CC_ACTION_SECONDARY_ATTACK);
    const bool pressed = alt_down && !g_vehicle_state.gun_zoom_alt_down;
    g_vehicle_state.gun_zoom_alt_down = alt_down;
    if (!pressed || !gun || rf::game_paused || rf::gameseq_get_state() != rf::GS_GAMEPLAY
        || rf::console::console_is_visible() || rf::multi_chat_is_say_visible()) {
        return;
    }
    g_vehicle_state.gun_zoom_handle = g_vehicle_state.gun_zoom_handle == -1 ? gun->handle : -1;
}

VehicleFpShotStart vehicle_fp_own_shot_start(rf::Entity* hull, rf::Entity* shooter, const rf::Vector3& fire_pos,
                                             float max_dist, rf::Vector3* out_pos)
{
    using Start = VehicleFpShotStart;
    if (!hull || !shooter || vehicle_fp_view_entity() != shooter || !rf::local_player->cam
        || rf::camera_get_mode(*rf::local_player->cam) != rf::CAMERA_FIRST_PERSON) {
        return Start::stock;
    }
    const auto stale = [&] {
        return !std::isfinite(out_pos->x + out_pos->y + out_pos->z)
            || (*out_pos - fire_pos).len_sq() > max_dist * max_dist;
    };
    const auto eye_start = [&] {
        *out_pos = rf::Vector3{0.0f, 0.0f, 0.0f};
        return Start::eye_frame;
    };
    if (vehicle_hull_is_turret(hull)) {
        const int tag = hull->info->primary_muzzle_flash_tag;
        if (tag < 0 || !hull->vmesh) {
            return eye_start();
        }
        rf::Matrix3 tag_orient{};
        rf::vmesh_get_prop_point_transform(hull->vmesh, tag, &vehicle_turret_draw_orient(hull), &hull->pos,
                                           &tag_orient, out_pos);
        return stale() ? Start::stock : Start::world;
    }
    // The muzzle stock's fire position reads for a local fpgun.
    rf::Player* pp = rf::player_from_entity_handle(shooter->handle);
    if (!pp || !rf::player_fpgun_get_muzzle_tag_pos(pp, out_pos, nullptr)) {
        return eye_start();
    }
    if (stale()) {
        return Start::stock;
    }
    // The fpgun is drawn from his eye through its own FOV (CALL 0x004AB411), the scene from 0.14 behind it
    // through gameplay_fov, so move the muzzle to where the scene puts it on screen.
    const int weapon = rf::player_get_current_weapon(pp);
    if (weapon < 0 || weapon >= rf::num_weapon_types) {
        return Start::stock;
    }
    const float fpgun_fov = player_fpgun_render_fov(rf::weapon_types[weapon].first_person_fov);
    const float scene_fov = rf::gr::gameplay_fov;
    constexpr float half_deg_to_rad = 3.141592f / 360.0f;
    const float k = std::tan(scene_fov * half_deg_to_rad) / std::tan(fpgun_fov * half_deg_to_rad);
    const rf::Matrix3& eye = shooter->eye_orient;
    const rf::Vector3 d = *out_pos - shooter->eye_pos;
    const float depth = d.dot_prod(eye.fvec);
    if (!std::isfinite(k) || !(k > 0.0f) || !(depth > 0.0f)) {
        return Start::stock;
    }
    // Relative to the scene eye, so the caller can place it in the eye the frame is drawn from.
    const float pullback = vehicle_scene_eye_pullback();
    const float lateral = k * (depth + pullback) / depth;
    *out_pos = rf::Vector3{d.dot_prod(eye.rvec) * lateral, d.dot_prod(eye.uvec) * lateral, depth + pullback};
    return std::isfinite(out_pos->x + out_pos->y + out_pos->z) ? Start::eye_frame : Start::stock;
}

// The transform a spectated driver's cockpit mesh is posed with; false keeps the caller's stock pose.
// Both halves come off one sample of the hull frame, so the cockpit cannot trail the view. Not patched
// at the poser call 0x004A7907: the widescreen hook owns that site and must apply its stretch last.
bool vehicle_cockpit_view_pose(rf::Vector3* out_pos, rf::Matrix3* out_orient)
{
    rf::Player* pp = vehicle_cockpit_view_player();
    if (!pp || !pp->cam) {
        return false;
    }
    // Re-resolved so the driller question below is asked about the same vehicle the gate passed.
    rf::Entity* rider = rf::entity_from_handle(pp->entity_handle);
    rf::Entity* vehicle = rider ? rf::entity_from_handle(rider->host_handle) : nullptr;
    if (!vehicle) {
        return false;
    }

    if (rf::entity_is_driller(vehicle)) {
        *out_pos = rf::camera_get_pos(pp->cam);
        *out_orient = rf::camera_get_orient(pp->cam);
        vehicle_driller_view_apply(pp, vehicle, out_pos, out_orient);
        return true;
    }

    *out_pos = rider->eye_pos;
    // The fallback covers a class whose driver aim is not synced (sub, fighter): nothing publishes a
    // sample, and their eye_orient is built straight off this same live hull matrix.
    auto it = g_vehicle_state.orient.find(vehicle->handle);
    *out_orient = (it != g_vehicle_state.orient.end() && it->second.eye_hull_valid)
        ? it->second.eye_hull_orient
        : vehicle->orient;
    return true;
}

// The cockpit vmesh is stepped by 0x004A77A0, reached only from the LOCAL players sweep, which bails
// when the player's own entity is gone - so a spectator's target is never processed and never draws.
void vehicle_process_spectated_cockpit()
{
    if (rf::Player* pp = vehicle_cockpit_view_player()) {
        rf::player_cockpit_process(pp);
    }
}

bool vehicle_rider_pose_is_seat_locked(rf::Entity* ep)
{
    if (!rf::is_multi || !ep || ep->host_handle == -1) {
        return false;
    }
    rf::Entity* vehicle = rf::entity_from_handle(ep->host_handle);
    return vehicle && vehicle->info && vehicle->info->use_function == rf::ENTITY_USE_VEHICLE;
}

bool vehicle_is_turret_rider_state(rf::Entity* ep, int state)
{
    if (state != rf::ENTITY_STATE_ON_TURRET || !rf::is_multi || !ep || ep->host_handle == -1) {
        return false;
    }
    return vehicle_hull_is_turret(vehicle_ridden_hull(ep));
}

bool vehicle_fp_apc_view(rf::Entity** out_vehicle, rf::Entity** out_driver)
{
    if (!rf::is_multi || !rf::local_player) {
        return false;
    }
    // Spectated, the first-person test is the view mode's; locally, the camera's own.
    if (!multi_spectate_is_spectating()
        && (!rf::local_player->cam || rf::local_player->cam->mode != rf::CAMERA_FIRST_PERSON)) {
        return false;
    }
    rf::Entity* viewer = vehicle_fp_view_entity();
    rf::Entity* vehicle = viewer ? vehicle_ridden_live_hull(viewer) : nullptr;
    if (!vehicle || vehicle_driver_entity(vehicle) != viewer || vehicle_damage_class(vehicle) != VDC_APC) {
        return false;
    }
    *out_vehicle = vehicle;
    *out_driver = viewer;
    return true;
}

bool vehicle_fp_apc_aim_split(const rf::Entity* vehicle, const rf::Entity* driver, rf::Vector3* out_aim,
                              rf::Matrix3* out_view)
{
    // A watched driver's eased aim is measured against the hull sample it was applied on, as his cockpit is.
    rf::Matrix3 hull = vehicle->orient;
    if (driver != rf::local_player_entity) {
        auto it = g_vehicle_state.orient.find(vehicle->handle);
        if (it != g_vehicle_state.orient.end() && it->second.eye_hull_valid) {
            hull = it->second.eye_hull_orient;
        }
    }
    const rf::Vector3& aim = vehicle->eye_orient.fvec;
    const float pitch_sin = std::clamp(aim.dot_prod(hull.uvec), -1.0f, 1.0f);
    const rf::Vector3 view = hull.uvec * pitch_sin + hull.fvec * std::sqrt(1.0f - pitch_sin * pitch_sin);
    rf::Vector3 up = hull.uvec - view * hull.uvec.dot_prod(view);
    const float up_len = up.len();
    if (!(up_len >= 0.01f) || !(view.len() > 0.5f)) {
        return false;
    }
    *out_aim = aim;
    out_view->fvec = view;
    out_view->uvec = up / up_len;
    out_view->rvec = out_view->uvec.cross(view);
    return true;
}

rf::Entity* vehicle_fp_view_passenger_vehicle(rf::Entity** out_rider)
{
    // A DRIVER answers null here and keeps the stock first-person view.
    rf::Entity* viewer = vehicle_fp_view_entity();
    rf::Entity* vehicle = vehicle_passenger_vehicle(viewer);
    if (!vehicle) {
        return nullptr;
    }
    if (out_rider) {
        *out_rider = viewer;
    }
    return vehicle;
}

// The riders that keep an eye frame of their own while seated (OF_KEEP_ORIENT_ON_HOST) instead of the
// per-frame copy of the hull's (0x0041E81F).
bool __cdecl vehicle_rider_keeps_own_orient(rf::Entity* ep)
{
    return rf::entity_is_jeep_gunner(ep) || vehicle_passenger_vehicle(ep) != nullptr;
}

// Stock maintains OF_KEEP_ORIENT_ON_HOST only for the machine's OWN local player, so elsewhere such
// a rider is never simulated and his aim angles freeze at their boarding values.
void vehicle_sync_rider_orient_flags()
{
    for (rf::Player& player : SinglyLinkedList{rf::player_list}) {
        if (&player == rf::local_player) {
            continue; // stock owns this one, through the two retargeted call sites
        }
        rf::Entity* ep = rf::entity_from_handle(player.entity_handle);
        if (!ep) {
            continue;
        }
        const int flags = vehicle_rider_keeps_own_orient(ep)
            ? (ep->obj_flags | rf::OF_KEEP_ORIENT_ON_HOST)
            : (ep->obj_flags & ~rf::OF_KEEP_ORIENT_ON_HOST);
        ep->obj_flags = static_cast<rf::ObjectFlags>(flags);
    }
}

// A seat-locked rider's BODY follows the seat; only his LOOK is free. Several engine writers rebuild the
// body upright from phb each frame; this pin must run after all of them.
bool vehicle_pin_rider_body(rf::Entity* ep)
{
    if (!vehicle_rider_pose_is_seat_locked(ep)) {
        return false;
    }
    rf::Entity* vehicle = rf::entity_from_handle(ep->host_handle);
    if (!vehicle) {
        return false;
    }

    // The SEAT TAG's world transform, not the hull's orient: obj_attach_update (0x00487630) writes
    // these same three fields from the tag transform, so matching it is byte-identical.
    rf::Matrix3 body = vehicle->orient;
    if (ep->host_tag_handle >= 0 && vehicle->vmesh) {
        rf::Vector3 seat_pos{};
        rf::vmesh_get_prop_point_transform(vehicle->vmesh, ep->host_tag_handle, &vehicle->orient,
                                           &vehicle->pos, &body, &seat_pos);
    }
    if (rf::entity_is_jeep_gunner(ep)) {
        // From the HULL: stock never posed him from his seat tag (the flag skips it), and its axes are
        // not upright.
        body = vehicle_gunner_body_orient(vehicle->orient, ep->control_data.phb.y);
    }
    ep->orient = body;
    ep->p_data.orient = body;
    ep->p_data.next_orient = body;
    return true;
}

void vehicle_view_apply_patch()
{
    entity_render_fp_vehicle_hide_injection.install();
    gameplay_render_eye_orient_copy_hook.install();
    player_fpgun_load_weapon_mesh_null_guard.install();
    entity_eject_shell_fpgun_null_guard.install();
    entity_process_path_hook.install();
    entity_should_bend_spine_hook.install();
    obj_attach_update_host_use_function_hook.install();
    entity_calc_eye_pos_hook.install();
    controls_process_host_weapon_off_injection.install();
    entity_liquid_status_no_vehicle_eject_injection.install();
    entity_process_post_passenger_orient_hook.install();
    entity_apply_aim_bend_hook.install();
    entity_weapon_fire_pos_eye_player_injection.install();
    obj_render_turret_muzzle_glare_frame_injection.install();
    obj_render_hidden_hull_glare_injection.install();
    obj_render_apc_muzzle_glare_tag_injection.install();
    player_cockpit_apc_muzzle_flash_pos_injection.install();
    entity_engine_rev_sound_play_hook.install();
    entity_hull_sound_update_hook.install();
    entity_fly_sound_set_pos_hook.install();

    // The two seated-state gates in the remote (0x0041F400) and local (0x004A5CD0) state pickers. Per-site
    // retargets, so entity_is_jeep_driver's and entity_is_jeep_gunner's other callers keep stock answers.
    AsmWriter{0x0041F4B1}.call(&vehicle_state_is_vehicle_driver);
    AsmWriter{0x004A5D26}.call(&vehicle_state_is_vehicle_driver);
    AsmWriter{0x0041F4E8}.call(&vehicle_state_is_gunner_or_passenger_remote);
    AsmWriter{0x004A5D5C}.call(&vehicle_state_is_gunner_or_passenger);

    // entity_render: the rail scanner's forced STAND pose and the rider-visibility gate.
    AsmWriter{0x00421AF7}.call(&vehicle_render_scanner_keeps_pose);
    AsmWriter{0x00421986}.call(&vehicle_render_rider_host_is_drawn);

    // player_process_controls' two entity_is_jeep_gunner asks (control-block redirect, keep-orient flag)
    // must answer true for every passenger too. The driver answers false at both, as stock.
    AsmWriter{0x004A6101}.call(&vehicle_rider_keeps_own_orient);
    AsmWriter{0x004A61A2}.call(&vehicle_rider_keeps_own_orient);

    // First-person spectate of a vehicle driver: no hull, cockpit VFX instead. entity_render's reach
    // test and the view-player lookup behind it.
    AsmWriter{0x00421997}.call(&vehicle_render_hide_reaches);
    AsmWriter{0x004219A4}.call(&vehicle_render_hide_view_player);
    // The same reach test picks a turret's pitched draw frame.
    AsmWriter{0x00421B51}.call(&vehicle_render_hide_reaches);

    // The cockpit gate opener (0x0043294F) is reached with the previous call's five pushed arguments
    // still live; a 0-arg __cdecl leaves them alone.
    AsmWriter{0x0043294F}.call(&vehicle_cockpit_view_entity);
    AsmWriter{0x0043297A}.call(&vehicle_render_cockpit_for_view);

    // gameplay_render_frame's driller view apply.
    AsmWriter{0x00431C3D}.call(&vehicle_driller_view_apply);
}
