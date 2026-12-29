#include <cassert>
#include <xlog/xlog.h>
#include <patch_common/FunHook.h>
#include <patch_common/CallHook.h>
#include <patch_common/AsmWriter.h>
#include <patch_common/CodeInjection.h>
#include <common/utils/list-utils.h>
#include "../misc/misc.h"
#include "../misc/level.h"
#include "../misc/alpine_settings.h"
#include "../rf/gr/gr_light.h"
#include "../rf/object.h"
#include "../rf/event.h"
#include "../rf/mover.h"
#include "../rf/item.h"
#include "../rf/level.h"
#include "../rf/clutter.h"
#include "../rf/v3d.h"
#include "../rf/character.h"
#include "../rf/gr/gr.h"
#include <common/gr_d3d11/gr_d3d11_mesh.h>
#include "../graphics/gr.h"
#include "../graphics/d3d11/gr_d3d11_hooks.h"
#include "../rf/multi.h"
#include "../rf/crt.h"
#include "../os/console.h"
#include "../main/main.h"
#include "../multi/multi.h"
#include "../misc/settings_registry.h"

void gr_light_use_static(bool use_static);

bool server_side_restrict_disable_muzzle_flash = false;

// support fullbright character meshes
static float g_character_ambient_light_r = 1.0f;
static float g_character_ambient_light_g = 1.0f;
static float g_character_ambient_light_b = 1.0f;
bool g_character_meshes_are_fullbright = false;

void obj_mesh_lighting_alloc_one(rf::Object* objp)
{
    if ((objp->type != rf::OT_ITEM && objp->type != rf::OT_CLUTTER && objp->type != rf::OT_DEBRIS) ||
        !objp->vmesh ||
        (objp->obj_flags & rf::OF_DELAYED_DELETE)) {
        return;
    }
    // Alpine "Mesh" clutter can be a character (v3c) mesh; the stock bake supports those too
    auto mesh_type = rf::vmesh_get_type(objp->vmesh);
    if (mesh_type != rf::MESH_TYPE_STATIC &&
        !(mesh_type == rf::MESH_TYPE_CHARACTER && objp->type == rf::OT_CLUTTER)) {
        return;
    }
    assert(objp->mesh_lighting_data == nullptr);
    auto size = rf::vmesh_calc_lighting_data_size(objp->vmesh);
    objp->mesh_lighting_data = rf::rf_malloc(size);
}

void obj_mesh_lighting_free_one(rf::Object* objp)
{
    if (objp->mesh_lighting_data) {
        rf::rf_free(objp->mesh_lighting_data);
        objp->mesh_lighting_data = nullptr;
    }
}

void obj_mesh_lighting_update_one(rf::Object* objp)
{
    if (!objp->mesh_lighting_data)
        return;

    if (g_alpine_game_config.mesh_lighting_use_static()) {
        gr_light_use_static(true);
    }

    rf::vmesh_update_lighting_data(objp->vmesh, objp->room, objp->pos, objp->orient, objp->mesh_lighting_data);

    if (g_alpine_game_config.mesh_lighting_use_static())
        gr_light_use_static(false);
}

void obj_mesh_lighting_maybe_update(rf::Object* objp)
{
    // Any existing data was sized for the object's previous mesh
    obj_mesh_lighting_free_one(objp);
    obj_mesh_lighting_alloc_one(objp);
    obj_mesh_lighting_update_one(objp);
}

void recalc_mesh_static_lighting()
{
    rf::obj_light_free();
    rf::obj_light_alloc();
    rf::obj_light_calculate();

    if (is_d3d11()) {
        // The baked vertex colors moved, so cached GPU vertex color buffers are stale
        gr::d3d11::on_static_vertex_color_state_changed();
        gr::d3d11::on_character_fullbright_state_changed();
    }
}

void evaluate_fullbright_meshes()
{
    if (!rf::LEVEL_LOADED)
        return;

    bool previous_fullbright_state = g_character_meshes_are_fullbright;
    g_character_meshes_are_fullbright = false; // reset

    if (g_alpine_game_config.try_fullbright_characters) {
        bool server_side_restrict_fb_mesh =
            rf::is_multi && !rf::is_server && get_af_server_info() && !get_af_server_info()->allow_fb_mesh;

        if (server_side_restrict_fb_mesh) {
            rf::console::print("This server does not allow you to force fullbright meshes!");
        }
        else {
            g_character_meshes_are_fullbright = true;
        }
    }

    if (is_d3d11()) {
        if (g_character_meshes_are_fullbright != previous_fullbright_state) {
            gr::d3d11::on_character_fullbright_state_changed();
        }
    }
    else { // d3d9
        // Use fullbright (1.0) for each channel if selected and allowed, otherwise use level ambient light
        if (g_character_meshes_are_fullbright) {
            g_character_ambient_light_r = 1.0f;
            g_character_ambient_light_g = 1.0f;
            g_character_ambient_light_b = 1.0f;
        }
        else {
            // sets all 3 g_character_ambient_light floats
            std::memcpy(&g_character_ambient_light_r, reinterpret_cast<const void*>(0x005A38D4), sizeof(float) * 3);
        }
    }
}

CodeInjection vmesh_update_lighting_scale_patch{
    0x00504290,
    [](auto& regs) {
        const auto& level_props = AlpineLevelProperties::instance();
        if (!level_props.override_static_mesh_ambient_light_modifier) {
            return;
        }

        const float scale = static_cast<float>(level_props.static_mesh_ambient_light_modifier);
        auto esp_value = static_cast<std::uintptr_t>(regs.esp);
        auto* scale_ptr = reinterpret_cast<float*>(esp_value);
        *scale_ptr = scale;
    }
};

FunHook<void()> obj_light_calculate_hook{
    0x0048B0E0,
    []() {
        xlog::trace("update_mesh_lighting_hook");
        // Init transform for lighting calculation
        rf::gr::view_matrix.make_identity();
        rf::gr::view_pos.zero();
        rf::gr::light_matrix.make_identity();
        rf::gr::light_base.zero();

        for (auto& it : DoublyLinkedList{rf::item_list}) {
            obj_mesh_lighting_update_one(&it);
        }

        for (auto& cl : DoublyLinkedList{rf::clutter_list}) {
            obj_mesh_lighting_update_one(&cl);
        }
    },
};

FunHook<void()> obj_light_alloc_hook{
    0x0048B1D0,
    []() {
        for (auto& it : DoublyLinkedList{rf::item_list}) {
            obj_mesh_lighting_alloc_one(&it);
        }

        for (auto& cl : DoublyLinkedList{rf::clutter_list}) {
            obj_mesh_lighting_alloc_one(&cl);
        }
    },
};

FunHook<void()> obj_light_free_hook{
    0x0048B370,
    []() {
        for (auto& it : DoublyLinkedList{rf::item_list}) {
            obj_mesh_lighting_free_one(&it);
        }

        for (auto& cl : DoublyLinkedList{rf::clutter_list}) {
            obj_mesh_lighting_free_one(&cl);
        }
    },
};

static const char* mesh_lighting_mode_name(int mode)
{
    switch (mode) {
        case 0: return "ambient only";
        case 1: return "vertex";
        case 2: return "pixel";
        default: return "unknown";
    }
}

ConsoleCommand2 mesh_lighting_cmd{
    "r_meshlighting",
    [](std::optional<int> mode_opt) {
        if (mode_opt) {
            setting_console_set("mesh_lighting_mode", std::to_string(mode_opt.value()));
        }
        rf::console::print("Mesh lighting: {} (mode {})", mesh_lighting_mode_name(g_alpine_game_config.mesh_lighting_mode), g_alpine_game_config.mesh_lighting_mode);
        if (g_alpine_game_config.mesh_lighting_mode == 2 && gr::d3d11::level_uses_vertex_lighting()) {
            rf::console::print("Note: per-map override is forcing vertex lighting for this level");
        }
    },
    "Set mesh lighting mode: 0 = ambient only, 1 = vertex (legacy), 2 = pixel (D3D11)",
    "r_meshlighting <0-2>",
};

ConsoleCommand2 dynamic_light_ndotl_cmd{
    "r_dynamiclightndotl",
    [](std::optional<float> value_opt) {
        if (value_opt) {
            setting_console_set("dynamic_light_ndotl", std::to_string(value_opt.value()));
        }
        rf::console::print("Dynamic light N-L on world geometry: {:.2f} (0.0 = stock, 1.0 = full N-L, D3D11 only)",
            g_alpine_game_config.dynamic_light_ndotl);
    },
    "Set N-L blend factor for dynamic lights on world geometry (D3D11 only)",
    "r_dynamiclightndotl <0.0-1.0>",
};

ConsoleCommand2 pixel_light_overbright_cmd{
    "r_pixellightoverbright",
    [](std::optional<float> value_opt) {
        if (value_opt) {
            setting_console_set("pixel_light_overbright", std::to_string(value_opt.value()));
        }
        rf::console::print("Pixel light overbright range: {:.2f}",
            g_alpine_game_config.pixel_light_overbright);
        if (gr::d3d11::g_level_pixel_light_overbright != g_alpine_game_config.pixel_light_overbright) {
            rf::console::print("Note: per-map override in mapname_info.tbl is active for this level");
        }
    },
    "Set overbright range for pixel lighting compression (D3D11 only)",
    "r_pixellightoverbright <0.0-3.0>",
};

ConsoleCommand2 ignore_tbl_vertex_lighting_cmd{
    "cl_ignore_tbl_vertex_lighting",
    []() {
        setting_console_set("ignore_tbl_vertex_lighting", "toggle");
        rf::console::printf("Ignore TBL vertex lighting override: %s", g_alpine_game_config.ignore_tbl_vertex_lighting ? "enabled" : "disabled");
    },
    "Toggle ignoring per-map vertex lighting overrides from mapname_info.tbl.",
};

ConsoleCommand2 ignore_tbl_pixel_light_overbright_cmd{
    "cl_ignore_tbl_pixel_light_overbright",
    []() {
        setting_console_set("ignore_tbl_pixel_light_overbright", "toggle");
        rf::console::printf("Ignore TBL pixel light overbright override: %s", g_alpine_game_config.ignore_tbl_pixel_light_overbright ? "enabled" : "disabled");
    },
    "Toggle ignoring per-map pixel light overbright overrides from mapname_info.tbl.",
};

CallHook<void(rf::Entity&)> entity_update_muzzle_flash_light_hook{
    0x0041E814,
    [](rf::Entity& ep) {
        if (g_alpine_game_config.try_disable_muzzle_flash_lights && !server_side_restrict_disable_muzzle_flash) {
            return;
        }
        entity_update_muzzle_flash_light_hook.call_target(ep);
        gr_light_mark_effect(ep.muzzle_light_handle, ep.handle);
    },
};

static CallHook<int(rf::Vector3*, float, float, float, float, float, bool, rf::gr::LightShadowcastCondition, int)>
    weapon_create_light_hook{
        0x004C7B71,
        [](rf::Vector3* pos, float radius, float intensity, float r, float g, float b, bool dynamic,
           rf::gr::LightShadowcastCondition shadow_condition, int atten_algo) {
            const int handle = weapon_create_light_hook.call_target(pos, radius, intensity, r, g, b, dynamic,
                                                                    shadow_condition, atten_algo);
            gr_light_mark_effect(handle, -1);
            return handle;
        },
    };

void evaluate_restrict_disable_muzzle_flash()
{
    server_side_restrict_disable_muzzle_flash =
        rf::is_multi && !rf::is_server && get_af_server_info() && !get_af_server_info()->allow_no_mf;

    if (server_side_restrict_disable_muzzle_flash) {
        if (g_alpine_game_config.try_disable_muzzle_flash_lights) {
            rf::console::print("This server does not allow you to disable muzzle flash lights!");
        }
    }
}

ConsoleCommand2 muzzle_flash_cmd{
    "r_muzzleflash",
    []() {
        setting_console_set("muzzle_flash_lights", "toggle");

        rf::console::print("Muzzle flash lights are {}",
                           g_alpine_game_config.try_disable_muzzle_flash_lights
                               ? "disabled. In multiplayer, this will only apply if the server allows it."
                               : "enabled.");
    },
    "Toggle muzzle flash lights. In multiplayer, this is only applied if the server allows it.",
};

ConsoleCommand2 fullbright_models_cmd{
    "r_fullbright",
    []() {
        setting_console_set("fullbright_characters", "toggle");

        rf::console::print("Fullbright character meshes are {}", g_alpine_game_config.try_fullbright_characters ?
			"enabled. In multiplayer, this will only apply if the server allows it." : "disabled.");
    },
    "Toggle fullbright character meshes. In multiplayer, this is only available if the server allows it.",
};

CodeInjection debris_render_set_vertex_colors_patch{
    0x00412E28,
    [](auto& regs) {
        auto* obj = reinterpret_cast<rf::Object*>(static_cast<uintptr_t>(regs.esi));
        if (obj->mesh_lighting_data) {
            // render_params is a stack local at ESP + 0xC in the debris render function
            auto* params = reinterpret_cast<rf::MeshRenderParams*>(static_cast<uintptr_t>(regs.esp) + 0xC);
            params->vertex_colors = static_cast<rf::ubyte*>(obj->mesh_lighting_data);
        }
    }
};

static_assert(offsetof(rf::CharacterInstance, base_character) == 0x1D50);
static_assert(offsetof(rf::Character, character_meshes) + offsetof(rf::CharacterMesh, v3d_file) == 0x19C0);
static_assert(offsetof(rf::V3d, num_meshes) == 0x48);
static_assert(offsetof(rf::V3d, meshes) == 0x4C);
static_assert(offsetof(rf::MeshRenderParams, vertex_colors) == 0x1C);

// Replaces the stock per-LOD vertex color lookup at 0x0052FB4C (13 bytes, resumes at 0x0052FB59)
CodeInjection vif_render_resolve_lod_vertex_colors_patch{
    0x0052FB4C,
    [](auto& regs) {
        auto* params = reinterpret_cast<rf::MeshRenderParams*>(static_cast<uintptr_t>(regs.esi));
        if (params->vertex_colors) {
            const int lod = regs.ebp;
            // Static meshes arrive with vertex_colors already pointing at the submesh block's LOD table
            auto* lod_colors = reinterpret_cast<rf::ubyte* const*>(params->vertex_colors);
            auto* ci = reinterpret_cast<rf::CharacterInstance*>(static_cast<uintptr_t>(regs.ebx));
            if (ci) {
                // Character meshes get the raw block list instead, so find this submesh's block
                auto* lod_mesh = reinterpret_cast<const rf::VifLodMesh*>(static_cast<uintptr_t>(regs.edi));
                lod_colors = nullptr;
                if (const rf::Character* character = ci->base_character) {
                    const rf::V3d& v3d = character->character_meshes[0].v3d_file;
                    const rf::ubyte* block = params->vertex_colors;
                    for (int i = 0; i < v3d.num_meshes; ++i) {
                        if (v3d.meshes[i].vu == lod_mesh) {
                            lod_colors = reinterpret_cast<rf::ubyte* const*>(block + 4);
                            break;
                        }
                        const int block_size = *reinterpret_cast<const int*>(block);
                        if (block_size <= 0) {
                            break;
                        }
                        block += block_size;
                    }
                }
            }
            params->vertex_colors = lod_colors && lod >= 0 && lod < 3 ? lod_colors[lod] : nullptr;
        }
        regs.eip = 0x0052FB59;
    }
};

CodeInjection dynamic_light_load_patch{
    0x0045F500,
    [](auto& regs) {
        // Note will crash dedicated servers
        if (!rf::is_dedicated_server && af_rfl_version(rf::level.version)) {
            rf::gr::LevelLight* light = regs.edi;
            // Older levels can have the flag set, from before it did anything
            if (light->dynamic && !level_rfl_version_at_least(307)) {
                light->runtime_shadows = false;
            }
            regs.eip = 0x0045F507;
        }
    }
};

void obj_light_apply_patch()
{
    // Support fullbright character meshes
    AsmWriter{0x0052DB3E}.fld<float>(AsmRegMem(&g_character_ambient_light_r));
    AsmWriter{0x0052DB50}.fld<float>(AsmRegMem(&g_character_ambient_light_g));
    AsmWriter{0x0052DB62}.fld<float>(AsmRegMem(&g_character_ambient_light_b));

    // Set vertex colors for debris meshes so they receive proper lighting instead of being fullbright
    debris_render_set_vertex_colors_patch.install();

    // Stock only resolves baked vertex colors per submesh for static meshes, not for character meshes
    vif_render_resolve_lod_vertex_colors_patch.install();

    // Allow dynamic lights in levels
    dynamic_light_load_patch.install(); // in LevelLight__load

    // Allow level to override static mesh ambient light scale
    vmesh_update_lighting_scale_patch.install();

    // Fix/improve items and clutters static lighting calculation: fix matrices being zero and use static lights
    obj_light_calculate_hook.install();
    obj_light_alloc_hook.install();
    obj_light_free_hook.install();

    // Fix invalid vertex offset in mesh lighting calculation
    write_mem<int8_t>(0x005042F0 + 2, sizeof(rf::Vector3));

    // Don't create muzzle flash lights
    entity_update_muzzle_flash_light_hook.install();

    // Projectile lights can cast shadows
    weapon_create_light_hook.install();

    // Commands
    mesh_lighting_cmd.register_cmd();
    dynamic_light_ndotl_cmd.register_cmd();
    pixel_light_overbright_cmd.register_cmd();
    ignore_tbl_vertex_lighting_cmd.register_cmd();
    ignore_tbl_pixel_light_overbright_cmd.register_cmd();
    muzzle_flash_cmd.register_cmd();
    fullbright_models_cmd.register_cmd();
}
