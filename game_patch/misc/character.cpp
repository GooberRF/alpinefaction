#include <unordered_map>
#include <memory>
#include <cstring>
#include <patch_common/FunHook.h>
#include <patch_common/CallHook.h>
#include <patch_common/CodeInjection.h>
#include <patch_common/AsmWriter.h>
#include <common/utils/string-utils.h>
#include <common/utils/mem-pool.h>
#include <xlog/xlog.h>
#include "../rf/character.h"
#include "../rf/crt.h"
#include "../rf/entity.h"
#include "../rf/os/os.h"
#include "../rf/v3d.h"
#include "../rf/vmesh.h"

using SkeletonPool = MemPool<rf::Skeleton, 800>;
static SkeletonPool skeleton_pool;
static std::unordered_map<std::string, SkeletonPool::Pointer> skeletons;

static void skeleton_cleanup_one(rf::Skeleton* sp)
{
    if (sp->internally_allocated && sp->animation_data) {
        rf::rf_free(sp->animation_data);
        sp->animation_data = nullptr;
    }
}

static FunHook<rf::Skeleton*(const char*)> skeleton_find_hook{
    0x00539BE0,
    [](const char *filename) {
        std::string key = string_to_lower(get_filename_without_ext(filename));
        auto it = skeletons.find(key);
        if (it == skeletons.end()) {
            auto p = skeletons.insert({key, skeleton_pool.alloc()});
            it = p.first;
            auto& skeleton = it->second;
            std::strncpy(skeleton->mvf_filename, filename, std::size(skeleton->mvf_filename) - 1);
            skeleton->mvf_filename[std::size(skeleton->mvf_filename) - 1] = '\0';
            xlog::trace("Allocated skeleton: {} (total {})", filename, skeletons.size());
        }
        return it->second.get();
    },
};

static FunHook<void(rf::Skeleton*, bool)> skeleton_unlink_base_hook{
    0x00539D20,
    [](rf::Skeleton* sp, bool force_unload) {
        sp->base_usage_count = std::max(sp->base_usage_count - 1, 0);
        if (sp->base_usage_count == 0 || force_unload) {
            if (sp->base_usage_count != 0) {
                xlog::warn("Expected 0 base usages for skeleton '{}' but got {}", sp->mvf_filename, sp->base_usage_count);
            }
            if (sp->instance_usage_count > 0) {
                // A live animation instance still plays this skeleton (e.g. an entity
                // mid-death-anim whose character was just deleted). Freeing now would leave
                // the instance with a dangling pointer that is dereferenced every frame and
                // written on instance teardown. Keep the entry (and its animation data)
                // alive; skeleton_flush()/skeleton_close() reap it once instances are gone.
                xlog::debug("Keeping skeleton '{}' alive: {} instance usages remain", sp->mvf_filename, sp->instance_usage_count);
                return;
            }
            xlog::trace("Unloading skeleton: {} (total {})", sp->mvf_filename, skeletons.size());
            skeleton_cleanup_one(sp);
            std::string key = string_to_lower(get_filename_without_ext(sp->mvf_filename));
            skeletons.erase(key);
            // Note: skeleton is deallocated here
        }
    },
};

static FunHook<void()> skeleton_init_hook{
    0x00539D90,
    []() {
        skeletons.reserve(800);
    },
};

static FunHook<void()> skeleton_close_hook{
    0x00539DB0,
    []() {
        auto it = skeletons.begin();
        while (it != skeletons.end()) {
            rf::Skeleton* sp = it->second.get();
            if (sp->base_usage_count > 0) {
                xlog::warn("Expected 0 base usages for skeleton '{}' but got {}",
                    sp->mvf_filename, sp->base_usage_count);
            }
            if (sp->instance_usage_count > 0) {
                // Same hazard as in skeleton_unlink_base_hook: a live animation instance
                // still references this entry, so freeing it here would leave a dangling
                // pointer. Keep it (and its animation data) alive; it is reaped by a
                // later skeleton_flush()/close once the instance count drains.
                xlog::warn("Keeping skeleton '{}' alive at close: {} instance usages remain",
                    sp->mvf_filename, sp->instance_usage_count);
                ++it;
                continue;
            }
            skeleton_cleanup_one(sp);
            it = skeletons.erase(it);
        }
    },
};

static void skeleton_flush()
{
    auto it = skeletons.begin();
    while (it != skeletons.end()) {
        rf::Skeleton* sp = it->second.get();
        if (sp->base_usage_count == 0 && sp->instance_usage_count == 0) {
            xlog::trace("Unloading unused skeleton '{}'", sp->mvf_filename);
            skeleton_cleanup_one(sp);
            it = skeletons.erase(it);
        }
        else {
            ++it;
        }
    }
};

static int __fastcall character_load_animation(rf::Character *this_, int, const char *anim_filename, bool is_state, [[maybe_unused]] bool unused)
{
    rf::Skeleton* sp = rf::skeleton_link_base(anim_filename);
    if (!sp) {
        xlog::error("Couldn't load skeleton {}!", anim_filename);
        return (this_->num_anims > 0 ? 0 : -1);
    }
    for (int i = 0; i < this_->num_anims; ++i) {
        if (this_->animations[i] == sp && this_->anim_is_state[i] == is_state) {
            // Unlink call is missing in original code (RF bug)
            rf::skeleton_unlink_base(sp, false);
            xlog::trace("Animation '{}' already used by character '{}' ({} base usages)", anim_filename, this_->name, sp->base_usage_count);
            return i;
        }
    }
    // Animation not found - check if we can add it
    if (this_->num_anims >= static_cast<int>(std::size(this_->animations))) {
        // Protect from buffer overflow
        xlog::error("Cannot add animation '{}' to character '{}' because there is no free slot!", anim_filename, this_->name);
        rf::skeleton_unlink_base(sp, false);
        return 0;
    }
    // tech_gren_attack is missing from base game files — skip silently
    if (std::string_view{anim_filename}.find("tech_gren_attack") != std::string_view::npos) {
        rf::skeleton_unlink_base(sp, false);
        return (this_->num_anims > 0 ? 0 : -1);
    }
    rf::skeleton_page_in(anim_filename, nullptr);
    if (!sp->animation_data) {
        xlog::warn("Cannot add animation '{}' to character '{}' because skeleton data failed to load", anim_filename, this_->name);
        rf::skeleton_unlink_base(sp, false);
        return (this_->num_anims > 0 ? 0 : -1);
    }
    // Add animation skeleton
    int anim_index = this_->num_anims++;
    this_->animations[anim_index] = sp;
    this_->anim_is_state[anim_index] = is_state;
    xlog::trace("Animation '{}' loaded for character '{}' ({} base usages) this {} sp {} anim_index {} is_state {}",
        anim_filename, this_->name, sp->base_usage_count, this_, sp, anim_index, is_state);
    return anim_index;
}

static FunHook character_load_animation_hook{0x0051CC10, character_load_animation};

// eos.v3c ships with its $prop_flag prop point missing the 180 degree yaw that every
// other stock character bakes in, so anything hung off it — the CTF flag, the Bagman
// bag, the jetpack — faces forward and clips through the character's back.
// Gated on both the filename and the geometry: the name keeps any other mesh out of
// reach, and the orientation test means a modified eos.v3c is left alone as long as
// it doesn't have the same bug.
constexpr const char* eos_prop_fix_mesh = "eos";
constexpr const char* eos_prop_fix_point = "$prop_flag";

// Prop point's local forward (+Z rotated by its quaternion). Stock characters land near
// -1 on Z, eos at +1, so the sign carries the whole decision with a wide margin.
static float prop_point_forward_z(const rf::Quaternion& q)
{
    return 1.0f - 2.0f * (q.x * q.x + q.y * q.y);
}

// Pre-multiply by a 180 degree yaw about Y, i.e. (0,1,0,0) * q. Maps eos.v3c's
// quaternion exactly onto the value every other stock character carries.
static void prop_point_yaw_180(rf::Quaternion& q)
{
    const rf::Quaternion in = q;
    q.x = in.z;
    q.y = in.w;
    q.z = -in.x;
    q.w = -in.y;
}

// Correct every LOD of one lod mesh.
static void fix_prop_flag_in_lod_mesh(rf::VifLodMesh* lod_mesh, const char* mesh_name)
{
    if (!lod_mesh) return;
    // Note: Only LOD 0 is consulted by the engine's character prop point lookup,
    // but we correct every level so the data stays consistent.
    for (int lod = 0; lod < lod_mesh->num_levels && lod < 3; ++lod) {
        rf::VifMesh* mesh = lod_mesh->meshes[lod];
        if (!mesh || !mesh->prop_points) continue;
        for (int i = 0; i < mesh->num_prop_points; ++i) {
            rf::VifPropPoint& pp = mesh->prop_points[i];
            if (std::strcmp(pp.name, eos_prop_fix_point) != 0) continue;
            if (prop_point_forward_z(pp.orient) <= 0.0f) continue;
            prop_point_yaw_180(pp.orient);
            xlog::debug("Corrected reversed {} on '{}' (lod {})", eos_prop_fix_point, mesh_name, lod);
        }
    }
}

static void fix_eos_prop_flag(rf::VMesh* vmesh)
{
    if (!vmesh || rf::vmesh_get_type(vmesh) != rf::MESH_TYPE_CHARACTER) return;
    if (!string_iequals(get_filename_without_ext(vmesh->filename), eos_prop_fix_mesh)) return;

    auto* ci = static_cast<rf::CharacterInstance*>(vmesh->instance);
    if (!ci || !ci->base_character) return;
    rf::Character* cp = ci->base_character;
    if (cp->num_character_meshes < 1) return;

    rf::CharacterMesh& cm = cp->character_meshes[0];
    if (cm.mesh) {
        fix_prop_flag_in_lod_mesh(cm.mesh->vu, vmesh->filename);
    }
}

static FunHook<rf::Entity*(int, const char*, int, const rf::Vector3&, const rf::Matrix3&, int, int)>
entity_create_prop_fix_hook{
    0x00422360,
    [](int entity_type, const char* name, int parent_handle, const rf::Vector3& pos,
       const rf::Matrix3& orient, int create_flags, int mp_character) {
        rf::Entity* ep = entity_create_prop_fix_hook.call_target(
            entity_type, name, parent_handle, pos, orient, create_flags, mp_character);
        if (ep) {
            // entity_create never initializes +0x13D0, so a recycled block leaves a stale
            // sound handle that entity_delete would stop.
            ep->driller_sound_handle = -1;
            fix_eos_prop_flag(ep->vmesh);
        }
        return ep;
    },
};

static CodeInjection character_delete_character_injection{
    0x0051C981,
    [](auto& regs) {
        rf::Character* cp = regs.ebx;
        // Character deletion mid-session is the main producer of zero-base skeletons;
        // log it so dangling-animation reports can be correlated
        xlog::debug("Deleting character '{}' ({} anims)", cp->name, cp->num_anims);
        for (int i = 0; i < cp->num_anims; ++i) {
            rf::skeleton_unlink_base(cp->animations[i], false);
        }
        regs.eip = 0x0051CA28;
    },
};

static FunHook<void()> character_level_init_hook{
    0x0051D980,
    []() {
        character_level_init_hook.call_target();
        // Destroy unused skeletons (they may have been loaded by page in rfl chunk)
        skeleton_flush();
    },
};

// Reimplementation of Skeleton::has_morph_vertices (0x0053A820) with failure handling.
// Stock code lazily pages the skeleton in and dereferences animation_data
// unconditionally; when the page-in fails (freed/reused pool entry after multiplayer
// session churn - observed as a crash at 0x0053A825 during demo playback restarts)
// it read through null. Treat "no data" as "no morph vertices" instead.
static FunHook<bool __fastcall(rf::Skeleton*)> skeleton_has_morph_vertices_hook{
    0x0053A820,
    [](rf::Skeleton* sp) FASTCALL_LAMBDA -> bool {
        if (!sp->animation_data) {
            if (sp->mvf_filename[0] == '\0') {
                return false; // freed/reset pool entry - nothing to page in
            }
            rf::skeleton_page_in(sp->mvf_filename, nullptr);
        }
        if (!sp->animation_data) {
            static int warn_count = 0;
            if (warn_count < 5) {
                ++warn_count;
                xlog::warn("Skeleton '{}' has no animation data - skipping morph", sp->mvf_filename);
            }
            return false;
        }
        // num_morph_vertices lives at +0x1C of the animation data block
        return *reinterpret_cast<int*>(static_cast<char*>(sp->animation_data) + 0x1C) > 0;
    },
};

// A state clip is the base layer, so a bone it leaves at weight 0 is driven by nothing and collapses
// onto its parent. In the stock game, this affects the female, merc, and civilian swimming animations.
static CallHook<float __fastcall(rf::Skeleton*, int, int, int, bool)> state_bone_weight_floor_hook{
    0x0051B6EE,
    [](rf::Skeleton* sp, int edx, int bone, int time, bool is_state) FASTCALL_LAMBDA -> float {
        const float weight = state_bone_weight_floor_hook.call_target(sp, edx, bone, time, is_state);
        return weight > 0.0f ? weight : 2.0f;
    },
};

static_assert(offsetof(rf::Character, character_meshes) + offsetof(rf::CharacterMesh, mesh) == 0x1A50);

static std::string_view character_name(const rf::Character* cp)
{
    std::string_view name{cp->name, std::size(cp->name)};
    return name.substr(0, name.find('\0'));
}

// A reaped slot has an empty name, so the slot index carries the diagnosis
static int character_slot_index(const rf::Character* cp)
{
    const auto base = reinterpret_cast<uintptr_t>(&rf::base_characters[0]);
    const auto addr = reinterpret_cast<uintptr_t>(cp);
    if (addr < base) {
        return -1;
    }
    const uintptr_t offset = addr - base;
    if (offset % sizeof(rf::Character) != 0 || offset / sizeof(rf::Character) >= std::size(rf::base_characters)) {
        return -1;
    }
    return static_cast<int>(offset / sizeof(rf::Character));
}

static const rf::VifLodMesh* character_lod_mesh(const rf::Character* cp)
{
    if (cp->num_character_meshes < 1) {
        return nullptr;
    }
    const rf::V3dMesh* mesh = cp->character_meshes[0].mesh;
    return mesh ? mesh->vu : nullptr;
}

static bool character_lod0_mesh_missing(const rf::Character* cp)
{
    const rf::VifLodMesh* lod_mesh = character_lod_mesh(cp);
    return !lod_mesh || lod_mesh->num_levels < 1 || !lod_mesh->meshes[0];
}

static bool character_last_lod_mesh_missing(const rf::Character* cp)
{
    const rf::VifLodMesh* lod_mesh = character_lod_mesh(cp);
    return !lod_mesh || lod_mesh->num_levels < 1
        || lod_mesh->num_levels > static_cast<int>(std::size(lod_mesh->meshes))
        || !lod_mesh->meshes[lod_mesh->num_levels - 1];
}

static void warn_lod_mesh_missing(const rf::Character* cp, const char* lod, int& warn_count, const char* outcome)
{
    if (warn_count >= 5) {
        return;
    }
    ++warn_count;
    xlog::warn("Character slot {} '{}' has no {} mesh (bones {}, tags {}, flags {:#x}) - {}",
        character_slot_index(cp), character_name(cp), lod, cp->num_bones, cp->num_tags, cp->flags, outcome);
}

static CodeInjection character_prop_transform_null_mesh_injection{
    0x0051B35B,
    [](auto& regs) {
        rf::Character* cp = regs.edx;
        if (character_lod0_mesh_missing(cp)) {
            static int warn_count = 0;
            warn_lod_mesh_missing(cp, "LOD0", warn_count, "returning identity transform");
            regs.eip = 0x0051B371;
        }
    },
};

static CodeInjection character_prop_lookup_null_mesh_injection{
    0x0051D626,
    [](auto& regs) {
        rf::Character* cp = regs.esi;
        if (character_lod0_mesh_missing(cp)) {
            static int warn_count = 0;
            warn_lod_mesh_missing(cp, "LOD0", warn_count, "prop point lookup failed");
            regs.eip = 0x0051D686;
        }
    },
};

// vmesh_collide's character branch tests against the last LOD level unchecked. Exit through the
// function's own epilogue, dropping the one argument already pushed for the skipped call.
static CodeInjection character_collide_null_mesh_injection{
    0x0050314E,
    [](auto& regs) {
        rf::Character* cp = regs.esi;
        if (character_last_lod_mesh_missing(cp)) {
            static int warn_count = 0;
            warn_lod_mesh_missing(cp, "collision LOD", warn_count, "skipping collision");
            regs.eax = 0;
            regs.esp += 4;
            regs.eip = 0x0050316E;
        }
    },
};

// vu is the witness that num_materials/materials were written at all: V3dMesh's ctor zeroes
// only vu, and a pre-v7 VU chunk makes the submesh loader bail before it fills either field.
static bool character_mesh_materials_missing(const rf::V3dMesh* mesh)
{
    return !mesh || !mesh->vu || (mesh->num_materials > 0 && !mesh->materials);
}

static CodeInjection character_mesh_page_in_null_mesh_injection{
    0x004AEADD,
    [](auto& regs) {
        rf::V3dMesh* mesh = regs.eax;
        if (character_mesh_materials_missing(mesh)) {
            static int warn_count = 0;
            if (warn_count < 5) {
                ++warn_count;
                rf::Character* cp = regs.ecx;
                xlog::warn("Character slot {} '{}' has no mesh materials (bones {}, tags {}, flags {:#x}) - skipping texture page in",
                    character_slot_index(cp), character_name(cp), cp->num_bones, cp->num_tags, cp->flags);
            }
            regs.eip = 0x004AEB15;
        }
    },
};

void character_apply_patch()
{
    // do not load fast_anims value from registry
    AsmWriter{0x0050C24B}.nop(6);

    skeleton_find_hook.install();
    skeleton_unlink_base_hook.install();
    skeleton_init_hook.install();
    skeleton_close_hook.install();
    character_load_animation_hook.install();
    entity_create_prop_fix_hook.install();
    character_delete_character_injection.install();
    character_level_init_hook.install();
    skeleton_has_morph_vertices_hook.install();
    state_bone_weight_floor_hook.install();
    character_prop_transform_null_mesh_injection.install();
    character_prop_lookup_null_mesh_injection.install();
    character_collide_null_mesh_injection.install();
    character_mesh_page_in_null_mesh_injection.install();
}
