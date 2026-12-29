#include <patch_common/FunHook.h>
#include <patch_common/CallHook.h>
#include <patch_common/CodeInjection.h>
#include <patch_common/AsmWriter.h>
#include <common/utils/string-utils.h>
#include <common/utils/list-utils.h>
#include <xlog/xlog.h>
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include "../fflink/afstats_events.h"
#include "../rf/event.h"
#include "../rf/item.h"
#include "../rf/misc.h"
#include "../rf/entity.h"
#include "../rf/gameseq.h"
#include "../rf/multi.h"
#include "../rf/weapon.h"
#include "../rf/os/frametime.h"
#include "../rf/vmesh.h"
#include "../rf/player/player.h"
#include "../misc/achievements.h"
#include "../misc/alpine_settings.h"
#include "../misc/settings_registry.h"
#include "../misc/misc.h"
#include "../multi/bagman.h"
#include "../multi/gametype.h"
#include "../multi/mutators.h"
#include "../multi/salvage.h"
#include "../multi/server.h"
#include "../multi/demo/demo.h"
#include "../os/console.h"
#include "../ui/menu_scene.h"
#include "object.h"

int item_lookup_type(const char* name)
{
    if (!name || rf::num_item_types <= 0)
        return -1;

    auto name_view = std::string_view(name);
    auto it =
        std::find_if(std::begin(rf::item_info), std::begin(rf::item_info) + rf::num_item_types, [name_view](const rf::ItemInfo& item) {
            return string_iequals(name_view, item.cls_name);
        });

    return (it != std::begin(rf::item_info) + rf::num_item_types)
        ? static_cast<int>(std::distance(std::begin(rf::item_info), it))
        : -1;
}

FunHook<int(int, int, int, int)> item_touch_weapon_hook{
    0x0045A6D0,
    [](int entity_handle, int item_handle, int weapon_type, int count) {
        // Exclude fusion from "weapon items give full ammo", and from "infinite magazines"
        // everywhere except GunGame.
        const bool not_fusion = weapon_type != rf::shoulder_cannon_weapon_type;
        const bool full_ammo_pickup = server_weapon_items_give_full_ammo() && not_fusion;
        const bool infinite_mag_top_up = server_weapon_infinite_magazines()
            && (not_fusion || (rf::is_multi && gt_is_gungame()));
        // Infinite magazines is only meaningful if there is a magazine to reload from, so it
        // tops the weapon up.
        if ((full_ammo_pickup || infinite_mag_top_up)
            && weapon_type >= 0 && weapon_type < rf::num_weapon_types) {
            rf::WeaponInfo& winfo = rf::weapon_types[weapon_type];
            count = winfo.max_ammo + winfo.clip_size;
        }
        return item_touch_weapon_hook.call_target(entity_handle, item_handle, weapon_type, count);
    },
};

FunHook<rf::Item*(int, const char*, int, int, const rf::Vector3*, rf::Matrix3*, int, bool, bool)>
    item_create_pool_reserve_hook{
    0x00459100,
    [](int type, const char* name, int count, int parent_handle, const rf::Vector3* pos,
       rf::Matrix3* orient, int respawn_time, bool permanent, bool from_packet) -> rf::Item* {
        // Keep one pool slot free for a gametype objective item that does not exist yet, so
        // weapon drops on a full map cannot starve the Salvage flag or Bagman bag.
        const int capacity = level_allows_extra_items() ? extended_item_limit : stock_item_limit;
        if (rf::is_server && rf::item_pool_num_used >= capacity - 1
            && (salvage_reserves_item_slot(type) || bagman_reserves_item_slot(type))) {
            return nullptr;
        }
        rf::Item* item = item_create_pool_reserve_hook.call_target(
            type, name, count, parent_handle, pos, orient, respawn_time, permanent, from_packet);
        bagman_apply_bag_mesh(item, type);
        return item;
    },
};

CodeInjection item_create_sort_injection{
    0x004593AC,
    [](auto& regs) {
        rf::Item* item = regs.esi;
        rf::VMesh* vmesh = item->vmesh;
        const char* mesh_name = vmesh ? rf::vmesh_get_name(vmesh) : nullptr;
        if (!mesh_name) {
            // Sometimes on level change some objects can stay and have only vmesh destroyed
            return;
        }
        std::string_view mesh_name_sv = mesh_name;

        // HACKFIX: enable alpha sorting for Invulnerability Powerup and Riot Shield
        // Note: material used for alpha-blending is flare_blue1.tga - it uses non-alpha texture
        // so information about alpha-blending cannot be taken from material alone - it must be read from VFX
        static const char* force_alpha_mesh_names[] = {
            "powerup_invuln.vfx",
            "Weapon_RiotShield.V3D",
        };
        for (const char* alpha_mesh_name : force_alpha_mesh_names) {
            if (mesh_name_sv == alpha_mesh_name) {
                item->obj_flags |= rf::OF_HAS_ALPHA;
                break;
            }
        }

        rf::Item* current = rf::item_list.next;
        while (current != &rf::item_list) {
            rf::VMesh* current_anim_mesh = current->vmesh;
            const char* current_mesh_name = current_anim_mesh ? rf::vmesh_get_name(current_anim_mesh) : nullptr;
            if (current_mesh_name && mesh_name_sv == current_mesh_name) {
                break;
            }
            current = current->next;
        }
        item->next = current;
        item->prev = current->prev;
        item->next->prev = item;
        item->prev->next = item;
        // Set up needed registers
        regs.ecx = regs.esp + 0xC0 - 0xB0; // create_info
        regs.eip = 0x004593D1;
    },
};

CodeInjection game_level_init_pre_patch{
    0x00435BDC, [](auto& regs) {

        if (!rf::is_multi) {
            rf::multi_powerup_destroy_all();
        }
    }
};

// Both injections below fire right after the touch callback confirmed a pickup.
static void on_item_picked_up(rf::Item* item, rf::Entity* entity)
{
    if (!item || !entity) {
        return;
    }

    if (!rf::is_multi) {
        if (entity == rf::local_player_entity) {
            //xlog::warn("player {} picked up item {}, uid {}, handle {}", entity->name, item->name, item->uid, item->handle);
            if (is_achievement_system_initialized()) {
                achievement_check_item_picked_up(item);
            }

            rf::activate_all_events_of_type(rf::EventType::When_Picked_Up, item->handle, entity->handle, true);
        }
    }
    else {
        mutators_on_item_picked_up(item, entity);
        if (rf::is_server) {
            // respawn_time_ms is the per-instance value and already reflects any
            // server-config or mutator override; negative means it never respawns.
            rf::Player* player = rf::player_from_entity_handle(entity->handle);
            afstats::on_item_pickup(player, item->info_index, item->pos, item->respawn_time_ms);
            demo_record_item_pickup(player, item);
        }
    }
}

CodeInjection item_pickup_patch {
    0x004597BA,
    [](auto& regs) {
        bool picked_up = regs.eax != -1;
        if (picked_up) {
            on_item_picked_up(regs.esi, regs.edi);
        }
    }
};

CodeInjection item_pickup_patch2 {
    0x004597D8,
    [](auto& regs) {
        bool picked_up = regs.eax != -1;
        if (picked_up) {
            on_item_picked_up(regs.esi, regs.edi);
        }
    }
};

CodeInjection item_touch_amp_multi_check {
    0x0045AAFD,
    [](auto& regs) {
        if (!rf::is_multi && af_rfl_version(rf::level.version)) {
            regs.eip = 0x0045AB11;
        }
    }
};

CodeInjection multi_powerup_add_mp_check {
    0x004800B5,
    [](auto& regs) {
        // eax bool is true if powerup has an associated timer (ie. amp/invuln)
        // for some reason, only for powerups without timer, game checks again here for mp
        if (!static_cast<bool>(regs.eax.value) && !rf::is_multi) {
            regs.eip = 0x00480135;
        }
    }
};

// item_pickup's full Super Armor/Health check and the stock powerups' touch callback look the powerup up by the item's
// script name. The level editor sets that to the class, but an item replacement or a mapper's rename leaves it naming
// another, so the lookup is redone with the class.
CodeInjection item_pickup_powerup_type_injection{
    0x00459717,
    [](auto& regs) {
        const rf::Item* item = regs.esi;
        regs.eax = rf::multi_powerup_type_from_name(&item->info->cls_name);
    },
};

CodeInjection item_touch_powerup_type_injection{
    0x0045AB30,
    [](auto& regs) {
        const rf::Item* item = regs.esi;
        regs.eax = rf::multi_powerup_type_from_name(&item->info->cls_name);
    },
};

static bool items_spin()
{
    return rf::is_multi || menu_scene_runs_mp_level();
}

void item_do_frame()
{
    if (rf::is_dedicated_server || !rf::is_multi || rf::game_paused) {
        return;
    }
    items_advance_spin();
}

static constexpr float two_pi = 6.28318548f;

void items_advance_spin()
{
    constexpr float spin_rate = 2.35619449f;
    const float delta = rf::frametime * demo_playback_sim_time_scale() * spin_rate;
    for (auto& item : DoublyLinkedList{rf::item_list}) {
        if (item.info && (item.info->flags & rf::IIF_SPINS_IN_MULTI)) {
            const float angle = item.spin_angle + delta;
            item.spin_angle = angle > two_pi ? angle - two_pi : angle;
        }
    }
}

rf::Vector3 item_spin_render_pos(const rf::Item& item)
{
    rf::Vector3 pos = item.pos;
    if (g_alpine_game_config.multi_item_bob && items_spin()) {
        // Driven by spin_angle so the bob follows the spin, pause and demo speed
        constexpr float bob_amplitude = 0.1f;
        // Per-item phase from a hash of the handle, so items don't bob in unison
        const uint32_t hash = static_cast<uint32_t>(item.handle) * 2654435761u;
        const float phase = static_cast<float>(hash >> 16) * (two_pi / 65536.0f);
        pos.y += bob_amplitude * std::sin(2.0f * item.spin_angle + phase);
    }
    return pos;
}

void item_get_render_pose(const rf::Item& item, rf::Vector3* out_pos, rf::Matrix3* out_orient)
{
    if (items_spin() && item.info && (item.info->flags & rf::IIF_SPINS_IN_MULTI)) {
        out_orient->set_from_angles(0.0f, 0.0f, -item.spin_angle);
        *out_pos = item_spin_render_pos(item);
    }
    else {
        *out_orient = item.orient;
        *out_pos = item.pos;
    }
}

// Banners, uniforms, effects and the like do not
bool item_casts_shadow(const rf::Item& item)
{
    if (!item.info) {
        return true;
    }
    const char* cls = item.info->cls_name;
    return !string_iequals(cls, "CTF Banner Red")
        && !string_iequals(cls, "CTF Banner Blue")
        && !string_iequals(cls, "Doctor Uniform")
        && !string_iequals(cls, "Brainstem")
        && !string_iequals(cls, "keycard")
        && !string_iequals(cls, "Demo_K000");
}

// item_render's draw of a spinning item, given the item's own pos (ESI + 0x3C)
static CallHook<void(rf::VMesh*, rf::Vector3*, rf::Matrix3*, rf::MeshRenderParams*)> item_render_spin_vmesh_render_hook{
    0x004590CD,
    [](rf::VMesh* vmesh, rf::Vector3* pos, rf::Matrix3* orient, rf::MeshRenderParams* params) {
        const auto* item = reinterpret_cast<const rf::Item*>(
            reinterpret_cast<const std::byte*>(pos) - offsetof(rf::Object, pos));
        rf::Vector3 render_pos = item_spin_render_pos(*item);
        item_render_spin_vmesh_render_hook.call_target(vmesh, &render_pos, orient, params);
    },
};

static ConsoleCommand2 multi_item_bob_cmd{
    "mp_itembob",
    []() {
        setting_console_set("multi_item_bob", "toggle");
        rf::console::print("Multiplayer item bobbing is {}",
            g_alpine_game_config.multi_item_bob ? "enabled" : "disabled");
    },
    "Toggles whether spinning items also bob up and down in multiplayer (strictly visual)",
};

void item_do_patch()
{
    // activate When_Picked_Up events
    item_pickup_patch.install();
    item_pickup_patch2.install();

    // allow use of MP powerups in SP in alpine levels
    item_touch_amp_multi_check.install();   // touch
    multi_powerup_add_mp_check.install();   // apply effect
    game_level_init_pre_patch.install();    // initialize powerup vars
    item_pickup_powerup_type_injection.install();
    item_touch_powerup_type_injection.install();

    // Allow overriding weapon items count value
    item_touch_weapon_hook.install();

    // Sort objects by mesh name to improve rendering performance
    item_create_sort_injection.install();

    // Objective item slot reservation and Bagman bag mesh swap
    item_create_pool_reserve_hook.install();

    // Skip item_render's spin advance in favour of item_do_frame.
    AsmWriter{0x00459071, 0x00459073}.jmp(0x004590A8);
    // item_render's is_multi test for drawing an item spun, so the menus' MP level draws them spun too. Patched in
    // place, as the site is a branch target.
    AsmWriter{0x0045903B, 0x00459040}.call(items_spin);
    item_render_spin_vmesh_render_hook.install();

    multi_item_bob_cmd.register_cmd();
}
