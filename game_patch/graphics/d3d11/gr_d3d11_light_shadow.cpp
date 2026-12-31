#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <iterator>
#include <optional>
#include <utility>
#include <xlog/xlog.h>
#include <common/alpine_mesh_scale.h>
#include <common/gr_d3d11/gr_d3d11_context.h>
#include <common/gr_d3d11/gr_d3d11_mesh.h>
#include <common/gr_d3d11/gr_d3d11_shader.h>
#include <common/gr_d3d11/gr_d3d11_util.h>
#include <common/utils/list-utils.h>
#include "gr_d3d11_light_shadow.h"
#include "../gr.h"
#include "../../hud/multi_spectate.h"
#include "../../misc/alpine_settings.h"
#include "../../misc/level.h"
#include "../../multi/salvage.h"
#include "../../object/object.h"
#include "../../rf/character.h"
#include "../../rf/clutter.h"
#include "../../rf/corpse.h"
#include "../../rf/entity.h"
#include "../../rf/gr/gr_light.h"
#include "../../rf/item.h"
#include "../../rf/mover.h"
#include "../../rf/multi.h"
#include "../../rf/os/frametime.h"
#include "../../rf/player/player.h"
#include "../../rf/v3d.h"
#include "../../rf/vmesh.h"

namespace gr::d3d11
{
    // light_shadow_records and light_shadow_atlas in standard_ps.hlsl
    static constexpr UINT light_shadow_srv_slot = 39;

    static constexpr float near_plane = 0.05f;
    static constexpr float max_far_plane = 5000.0f;
    // A wider cone, 160 degrees across, spreads its texels too thin
    static constexpr float min_outer_cone_cos = 0.1736f;
    // Around the cone, for the filter to read at its edge
    static constexpr float guard_texels = 3.0f;
    // Around each side of a point light, for the filter and for the offset off the surface to stay in the map of
    // the side they start in
    static constexpr float cube_guard_texels = 6.0f;
    // How much larger a light has to look to take over the shadow map of another
    static constexpr float incumbent_bonus = 1.25f;
    // Nearer lights than this rank by their reach alone
    static constexpr float min_rank_distance = 1.0f;
    static constexpr float atlas_texel_size = 1.0f / ShadowAtlasAllocator::atlas_size;
    // Animation reaches outside an object's radius
    static constexpr float caster_radius_scale = 1.5f;

    namespace
    {
        // Must stay byte for byte with light_shadow_factor in standard_ps.hlsl
        struct LightShadowRecord
        {
            // World position to the atlas u, v and the depth, each times the view depth, and the view depth
            std::array<std::array<float, 4>, 4> world_to_atlas;
            std::array<float, 4> uv_bounds; // min, max
            float texel_size;               // of the atlas in uv
            float texel_spread;             // world size of a texel at view depth 1
            std::array<float, 2> _pad;
        };
        static_assert(offsetof(LightShadowRecord, uv_bounds) == 64);
        static_assert(offsetof(LightShadowRecord, texel_size) == 80);
        static_assert(sizeof(LightShadowRecord) == 96);

        // ViewProjTransformBuffer (b1) of the vertex shaders
        struct alignas(16) ViewProjData
        {
            GpuMatrix4x3 view_mat;
            GpuMatrix4x4 proj_mat;
        };
    }

    static const rf::gr::Mode clear_mode{
        rf::gr::TEXTURE_SOURCE_NONE,
        rf::gr::COLOR_SOURCE_VERTEX,
        rf::gr::ALPHA_SOURCE_VERTEX,
        rf::gr::ALPHA_BLEND_NONE,
        rf::gr::ZBUFFER_TYPE_WRITE,
        rf::gr::FOG_NOT_ALLOWED,
    };

    // In the order of shadow_cube_face in standard_ps.hlsl
    static const std::array<rf::Vector3, 6> cube_face_dirs{{
        {1.0f, 0.0f, 0.0f},
        {-1.0f, 0.0f, 0.0f},
        {0.0f, 1.0f, 0.0f},
        {0.0f, -1.0f, 0.0f},
        {0.0f, 0.0f, 1.0f},
        {0.0f, 0.0f, -1.0f},
    }};

    static rf::Matrix3 face_orient(const ShadowPose& pose, std::size_t face)
    {
        rf::Matrix3 orient;
        orient.make_quick(pose.is_spot ? pose.dir : cube_face_dirs[face]);
        return orient;
    }

    static float face_tan_half(const ShadowPose& pose, int tile_size)
    {
        const float size = static_cast<float>(tile_size);
        if (!pose.is_spot) {
            return size / (size - 2.0f * cube_guard_texels);
        }
        const float cos_half = -pose.outer_cone_dot;
        return std::sqrt(1.0f - cos_half * cos_half) / cos_half * size / (size - 2.0f * guard_texels);
    }

    // Whether any of what the side of a point light reaches is in view
    static bool cube_face_in_view(const LightGrid& grid, const ShadowPose& pose, std::size_t face)
    {
        // The sphere through the corners of the side, centered in their plane
        constexpr float corner_depth = 0.5774f;
        constexpr float corner_radius = 0.8165f;
        return grid.sphere_in_view(pose.pos + cube_face_dirs[face] * (pose.reach * corner_depth),
                                   pose.reach * corner_radius);
    }

    static Projection face_projection(const ShadowPose& pose, float tan_half)
    {
        return {1.0f / tan_half, 1.0f / tan_half, near_plane, std::clamp(pose.reach, 1.0f, max_far_plane)};
    }

    namespace
    {
        class Hasher
        {
        public:
            template<typename T>
            void add(const T& value)
            {
                static_assert(sizeof(T) % sizeof(uint32_t) == 0);
                const auto* bytes = reinterpret_cast<const std::byte*>(&value);
                for (std::size_t i = 0; i < sizeof(T); i += sizeof(uint32_t)) {
                    uint32_t word;
                    std::memcpy(&word, bytes + i, sizeof(word));
                    hash_ = (hash_ ^ word) * 0x100000001B3ull;
                    hash_ ^= hash_ >> 32;
                }
            }

            uint64_t value() const
            {
                return hash_;
            }

        private:
            uint64_t hash_ = 0xCBF29CE484222325ull;
        };
    }

    static rf::CharacterInstance* object_character(const rf::Object& object)
    {
        if (!object.vmesh || object.vmesh->type != rf::MESH_TYPE_CHARACTER) {
            return nullptr;
        }
        auto* ci = static_cast<rf::CharacterInstance*>(object.vmesh->instance);
        return ci && ci->base_character && ci->base_character->num_character_meshes > 0 ? ci : nullptr;
    }

    static LightShadowRecord make_record(const ShadowPose& pose, std::size_t face,
                                         const ShadowAtlasAllocator::Tile& tile)
    {
        const float tan_half = face_tan_half(pose, tile.size);
        const Projection proj = face_projection(pose, tan_half);
        const GpuMatrix4x3 view = build_view_matrix(pose.pos, face_orient(pose, face));
        const float size = static_cast<float>(tile.size) * atlas_texel_size;
        const float u = static_cast<float>(tile.x) * atlas_texel_size;
        const float v = static_cast<float>(tile.y) * atlas_texel_size;

        LightShadowRecord record{};
        for (int c = 0; c < 4; ++c) {
            record.world_to_atlas[0][c] =
                view[0][c] * proj.scale_x() * 0.5f * size + view[2][c] * (u + 0.5f * size);
            record.world_to_atlas[1][c] =
                -view[1][c] * proj.scale_y() * 0.5f * size + view[2][c] * (v + 0.5f * size);
            record.world_to_atlas[2][c] = view[2][c] * proj.scale_z() + (c == 3 ? proj.translate_z() : 0.0f);
            record.world_to_atlas[3][c] = view[2][c];
        }
        const float inset = 1.5f * atlas_texel_size;
        record.uv_bounds = {u + inset, v + inset, u + size - inset, v + size - inset};
        record.texel_size = atlas_texel_size;
        record.texel_spread = 2.0f * tan_half / static_cast<float>(tile.size);
        return record;
    }

    // Lets all light through, for a side with no map: nearer than anything an atlas texel holds
    static LightShadowRecord make_lit_record()
    {
        LightShadowRecord record{};
        record.world_to_atlas[2][3] = 2.0f;
        record.world_to_atlas[3][3] = 1.0f;
        record.texel_size = atlas_texel_size;
        return record;
    }

    // A light of the player or the vehicle they ride in. Of the short-lived ones only the muzzle flash, not the
    // sparks of the vehicle's collisions.
    static bool is_local_player_light(const rf::gr::Light* light)
    {
        const rf::Entity* local_entity = rf::local_player_entity;
        const int owner_handle = gr_light_get_owner(light);
        if (!local_entity || owner_handle == -1
            || (owner_handle != local_entity->handle && owner_handle != local_entity->host_handle)) {
            return false;
        }
        if (!gr_light_is_effect(light)) {
            return true;
        }
        const rf::Entity* owner = rf::entity_from_handle(owner_handle);
        return owner && rf::gr::light_get_from_handle(owner->muzzle_light_handle) == light;
    }

    static int tile_size_for(float screen_size)
    {
        if (screen_size > 0.5f) {
            return ShadowAtlasAllocator::max_tile_size;
        }
        if (screen_size > 0.25f) {
            return 512;
        }
        return screen_size > 0.12f ? 256 : 128;
    }

    ShadowAtlasAllocator::ShadowAtlasAllocator()
    {
        free_tiles_[0].push_back({0, 0, atlas_size});
    }

    std::optional<ShadowAtlasAllocator::Tile> ShadowAtlasAllocator::allocate(int size)
    {
        int level = 0;
        while (atlas_size >> level > size) {
            ++level;
        }
        int from = level;
        while (from >= 0 && free_tiles_[from].empty()) {
            --from;
        }
        if (from < 0) {
            return {};
        }
        Tile tile = free_tiles_[from].back();
        free_tiles_[from].pop_back();
        for (int i = from + 1; i <= level; ++i) {
            const int half = tile.size / 2;
            free_tiles_[i].push_back({tile.x + half, tile.y, half});
            free_tiles_[i].push_back({tile.x, tile.y + half, half});
            free_tiles_[i].push_back({tile.x + half, tile.y + half, half});
            tile.size = half;
        }
        return tile;
    }

    void ShadowAtlasAllocator::free(Tile tile)
    {
        int level = 0;
        while (atlas_size >> level > tile.size) {
            ++level;
        }
        for (; level > 0; --level) {
            std::vector<Tile>& tiles = free_tiles_[level];
            const int parent_size = tile.size * 2;
            const Tile parent{tile.x & ~(parent_size - 1), tile.y & ~(parent_size - 1), parent_size};
            const auto is_buddy = [&parent](const Tile& t) {
                return t.x >= parent.x && t.x < parent.x + parent.size && t.y >= parent.y
                    && t.y < parent.y + parent.size;
            };
            if (std::ranges::count_if(tiles, is_buddy) < 3) {
                break;
            }
            std::erase_if(tiles, is_buddy);
            tile = parent;
        }
        free_tiles_[level].push_back(tile);
    }

    LightShadowRenderer::LightShadowRenderer(ID3D11Device* device, ShaderManager& shader_manager,
                                             StateManager& state_manager, RenderContext& render_context,
                                             SolidRenderer& solid_renderer, MeshRenderer& mesh_renderer) :
        device_{device}, shader_manager_{shader_manager}, render_context_{render_context},
        solid_renderer_{solid_renderer}, mesh_renderer_{mesh_renderer},
        pass_{render_context, shader_manager, state_manager}
    {}

    bool LightShadowRenderer::create_resources()
    {
        if (atlas_dsv_ || failed_) {
            return !failed_;
        }
        CD3D11_TEXTURE2D_DESC atlas_desc{
            DXGI_FORMAT_R32_TYPELESS,
            ShadowAtlasAllocator::atlas_size,
            ShadowAtlasAllocator::atlas_size,
            1,
            1,
            D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE,
        };
        D3D11_DEPTH_STENCIL_VIEW_DESC dsv_desc{};
        dsv_desc.Format = DXGI_FORMAT_D32_FLOAT;
        dsv_desc.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
        D3D11_SHADER_RESOURCE_VIEW_DESC srv_desc{};
        srv_desc.Format = DXGI_FORMAT_R32_FLOAT;
        srv_desc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
        srv_desc.Texture2D.MipLevels = 1;
        CD3D11_BUFFER_DESC record_desc{
            (max_faces + max_effect_faces) * sizeof(LightShadowRecord),
            D3D11_BIND_SHADER_RESOURCE,
            D3D11_USAGE_DYNAMIC,
            D3D11_CPU_ACCESS_WRITE,
        };
        CD3D11_BUFFER_DESC view_proj_desc{
            sizeof(ViewProjData),
            D3D11_BIND_CONSTANT_BUFFER,
            D3D11_USAGE_DYNAMIC,
            D3D11_CPU_ACCESS_WRITE,
        };
        D3D11_SHADER_RESOURCE_VIEW_DESC record_srv_desc{};
        record_srv_desc.Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
        record_srv_desc.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
        record_srv_desc.Buffer.NumElements =
            (max_faces + max_effect_faces) * sizeof(LightShadowRecord) / sizeof(std::array<float, 4>);
        ComPtr<ID3D11Texture2D> atlas;
        failed_ = FAILED(device_->CreateTexture2D(&atlas_desc, nullptr, &atlas))
            || FAILED(device_->CreateDepthStencilView(atlas, &dsv_desc, &atlas_dsv_))
            || FAILED(device_->CreateShaderResourceView(atlas, &srv_desc, &atlas_srv_))
            || FAILED(device_->CreateBuffer(&record_desc, nullptr, &record_buffer_))
            || FAILED(device_->CreateShaderResourceView(record_buffer_, &record_srv_desc, &record_srv_))
            || FAILED(device_->CreateBuffer(&view_proj_desc, nullptr, &view_proj_cbuffer_));
        if (failed_) {
            xlog::error("Cannot create the light shadow atlas, dynamic lights cast no shadows");
        }
        return !failed_;
    }

    // The most important lights that can cast a shadow in the view, most important first
    void LightShadowRenderer::select_lights()
    {
        candidates_.clear();
        if (g_alpine_game_config.light_shadows == AlpineGameSettings::light_shadows_off || rf::gr::lights_suspended
            || !rf::gr::lights_enabled || !rf::gr::dynamic_lights_enabled) {
            return;
        }
        const LightGrid& grid = render_context_.light_grid();
        const rf::gr::Light& list = rf::gr::dynamic_light_list;
        for (const rf::gr::Light* light = list.next; light != &list; light = light->next) {
            const bool effect = gr_light_is_effect(light);
            const bool glow = gr_light_is_glow(light);
            const bool casts = effect
                ? g_alpine_game_config.light_shadows >= AlpineGameSettings::light_shadows_effects
                : glow ? g_alpine_game_config.light_shadows >= AlpineGameSettings::light_shadows_glows
                       : light->shadow_condition == rf::gr::SHADOWCAST_RUNTIME;
            const bool is_spot = light->type == rf::gr::LT_SPOT;
            if (!casts || (!is_spot && light->type != rf::gr::LT_POINT)
                || (is_spot && -light->spotlight_fov2_dot < min_outer_cone_cos)) {
                continue;
            }
            const std::optional<LightGrid::Bounds> bounds = grid.visible_bounds(*light);
            if (!bounds) {
                continue;
            }
            Candidate candidate{light, is_spot ? 1 : num_cube_faces, effect, glow, 0.0f, 0.0f};
            const float distance = bounds->center.len();
            const float size = bounds->radius * grid.projection().scale_y();
            candidate.screen_size = std::min(size / std::max(distance, bounds->radius), 1.0f);
            const bool incumbent = std::ranges::any_of(shadowed_lights_, [light](const ShadowedLight& s) {
                return s.light == light;
            });
            candidate.priority =
                size / std::max(distance, min_rank_distance) * (incumbent ? incumbent_bonus : 1.0f);
            if (glow || gr_light_is_fire(light)) {
                candidate.rank = -1;
            }
            else if (is_local_player_light(light)) {
                candidate.rank = 1;
            }
            candidates_.push_back(candidate);
        }
        std::ranges::stable_sort(candidates_, std::ranges::greater{},
                                 [](const Candidate& c) { return std::pair{c.rank, c.priority}; });

        int faces_left = max_faces;
        int effect_faces_left = max_effect_faces;
        int area_left = max_area;
        std::size_t num_selected = 0;
        for (Candidate candidate : candidates_) {
            int& left = candidate.effect ? effect_faces_left : faces_left;
            if (candidate.num_faces > left) {
                continue;
            }
            left -= candidate.num_faces;
            candidate.tile_size = pick_tile_size(candidate);
            if (!candidate.effect) {
                const auto area = [&candidate] {
                    return candidate.num_faces * candidate.tile_size * candidate.tile_size;
                };
                while (area() > area_left && candidate.tile_size > ShadowAtlasAllocator::min_tile_size) {
                    candidate.tile_size /= 2;
                }
                area_left -= area();
            }
            candidates_[num_selected++] = candidate;
        }
        candidates_.resize(num_selected);
    }

    int LightShadowRenderer::pick_tile_size(const Candidate& candidate) const
    {
        const auto size_for = [&candidate](float screen_size) {
            int size = tile_size_for(screen_size);
            if (candidate.num_faces > 1) {
                size = std::max(size / 2, ShadowAtlasAllocator::min_tile_size);
            }
            if (candidate.effect) {
                return std::min(size, max_effect_tile_size);
            }
            return candidate.glow ? std::min(size, max_glow_tile_size) : size;
        };
        const int size = size_for(candidate.screen_size);
        // Shrinks only once well below the size it has
        const Map* map = find_map(candidate.light);
        if (map && size < map->faces[0].tile.size) {
            return std::min(map->faces[0].tile.size, size_for(candidate.screen_size * 1.5f));
        }
        return size;
    }

    const LightShadowRenderer::Map* LightShadowRenderer::find_map(const rf::gr::Light* light) const
    {
        const auto it = std::ranges::find(maps_, light, &Map::light);
        return it != maps_.end() ? &*it : nullptr;
    }

    void LightShadowRenderer::free_map(const Map& map)
    {
        for (const Face& face : map.faces) {
            allocator_.free(face.tile);
        }
        maps_.erase(maps_.begin() + (&map - maps_.data()));
    }

    // Frees the map unused for longest. False when every one is needed this frame.
    bool LightShadowRenderer::evict_map()
    {
        const auto it = std::ranges::min_element(maps_, {}, &Map::last_used_frame);
        if (it == maps_.end() || it->last_used_frame == last_frame_) {
            return false;
        }
        free_map(*it);
        return true;
    }

    bool LightShadowRenderer::provide_map(const Candidate& candidate)
    {
        if (const Map* map = find_map(candidate.light)) {
            if (map->faces[0].tile.size == candidate.tile_size
                && static_cast<int>(map->faces.size()) == candidate.num_faces) {
                return true;
            }
            free_map(*map);
        }
        Map new_map{candidate.light, ShadowPose{*candidate.light}, gr_light_get_owner(candidate.light), last_frame_};
        for (int i = 0; i < candidate.num_faces; ++i) {
            std::optional<ShadowAtlasAllocator::Tile> tile = allocator_.allocate(candidate.tile_size);
            while (!tile && evict_map()) {
                tile = allocator_.allocate(candidate.tile_size);
            }
            if (!tile) {
                return false;
            }
            new_map.faces.push_back({*tile});
        }
        maps_.push_back(std::move(new_map));
        return true;
    }

    // A map for each candidate. False when the ones in use are too scattered over the atlas.
    bool LightShadowRenderer::provide_maps()
    {
        // Before any map is allocated, so that none of those still in use is evicted
        for (Map& map : maps_) {
            if (std::ranges::find(candidates_, map.light, &Candidate::light) != candidates_.end()) {
                map.last_used_frame = last_frame_;
            }
        }
        return std::ranges::all_of(candidates_, [this](const Candidate& candidate) { return provide_map(candidate); });
    }

    // Brings the pose up to date too, once a frame for all lights
    uint64_t LightShadowRenderer::character_pose_hash(rf::CharacterInstance* ci)
    {
        const auto [it, is_new] = pose_hashes_.try_emplace(ci);
        if (is_new) {
            // The engine leaves the pose of a character it does not draw behind
            rf::ci_update_bone_transforms(ci);
            Hasher hasher;
            const int max_bones = static_cast<int>(std::size(ci->bone_transforms_final));
            const int num_bones = std::clamp(ci->base_character->num_bones, 0, max_bones);
            for (int i = 0; i < num_bones; ++i) {
                hasher.add(ci->bone_transforms_final[i]);
            }
            it->second = hasher.value();
        }
        return it->second;
    }

    // The objects other than the owner whose sphere touches(center, radius) accepts, to object_casters_. A glow shines
    // out of the vehicle its owner rides and past the flag its owner carries.
    template<typename F>
    void LightShadowRenderer::collect_object_casters(const rf::gr::Light& light, F&& touches)
    {
        const int owner_handle = gr_light_get_owner(&light);
        const rf::Entity* glow_owner = gr_light_is_glow(&light) ? rf::entity_from_handle(owner_handle) : nullptr;
        const int glow_host_handle = glow_owner ? glow_owner->host_handle : -1;
        const rf::Player* glow_player = glow_owner ? rf::player_from_entity_handle(owner_handle) : nullptr;
        object_casters_.clear();
        const auto add = [&](ObjectCaster caster) {
            Hasher hasher;
            hasher.add(caster.object->handle);
            hasher.add(caster.object->vmesh);
            hasher.add(caster.solid);
            hasher.add(caster.pos);
            hasher.add(caster.orient);
            if (rf::CharacterInstance* ci = object_character(*caster.object)) {
                hasher.add(character_pose_hash(ci));
            }
            caster.hash = hasher.value();
            object_casters_.push_back(caster);
        };
        const auto casts = [&](const rf::Object& object, const rf::Vector3& pos) {
            return object.vmesh && object.vmesh->type != rf::MESH_TYPE_ANIM_FX
                && !(object.obj_flags & (rf::OF_DELAYED_DELETE | rf::OF_HIDDEN))
                && (owner_handle == -1 || object.handle != owner_handle)
                && (glow_host_handle == -1 || object.handle != glow_host_handle)
                && touches(pos, object.radius * caster_radius_scale);
        };
        const auto visit_mesh = [&](const rf::Object& object) {
            if (casts(object, object.pos)) {
                add({&object, nullptr, object.pos,
                     alpine_mesh_scale::scale_orient(object.orient, alpine_mesh_draw_scale(&object)), object.pos,
                     object.radius * caster_radius_scale});
            }
        };

        for (auto& mb : DoublyLinkedList{rf::mover_brush_list}) {
            if (!mb.geometry || (mb.obj_flags & (rf::OF_DELAYED_DELETE | rf::OF_HIDDEN))
                || (mb.room && mb.room->is_sky)) {
                continue;
            }
            const rf::Vector3 center = mb.pos + mb.orient.transform_vector(mb.geometry->bounding_sphere_center);
            if (touches(center, mb.geometry->bounding_sphere_radius)) {
                add({&mb, mb.geometry, mb.pos, mb.orient, center, mb.geometry->bounding_sphere_radius});
            }
        }

        // The player the view looks out of is not drawn in it either
        rf::Player* const first_person_player =
            multi_spectate_is_first_person() ? multi_spectate_get_target_player() : rf::local_player;
        const int local_handle = rf::local_player ? rf::local_player->entity_handle : -1;
        const int view_handle = first_person_player ? first_person_player->entity_handle : -1;
        for (auto& entity : DoublyLinkedList{rf::entity_list}) {
            if (entity.handle != local_handle && entity.handle != view_handle
                && !(entity.entity_flags2 & rf::EF2_NO_SHADOW)) {
                visit_mesh(entity);
            }
        }
        for (auto& corpse : DoublyLinkedList{rf::corpse_list}) {
            visit_mesh(corpse);
        }
        for (auto& clutter : DoublyLinkedList{rf::clutter_list}) {
            // The view and the light do not see the shield in their own player's hand
            const int holder = clutter.info_index == rf::riot_shield_clutter_type ? clutter.parent_handle : -1;
            if (holder == -1 || (holder != local_handle && holder != view_handle && holder != owner_handle)) {
                visit_mesh(clutter);
            }
        }
        const bool hide_salvage_flag =
            salvage_viewer_is_carrier_first_person() || salvage_player_is_carrier(glow_player);
        for (auto& item : DoublyLinkedList{rf::item_list}) {
            const auto carries_ctf_flag = [&item](const rf::Player* player) {
                return player
                    && ((&item == rf::ctf_red_flag_item && rf::multi_ctf_get_red_flag_player() == player)
                        || (&item == rf::ctf_blue_flag_item && rf::multi_ctf_get_blue_flag_player() == player));
            };
            if (carries_ctf_flag(first_person_player) || carries_ctf_flag(glow_player)
                || (hide_salvage_flag && salvage_is_flag_item(&item))
                || !item_casts_shadow(item)) {
                continue;
            }
            rf::Vector3 pos;
            rf::Matrix3 orient;
            item_get_render_pose(item, &pos, &orient);
            if (casts(item, pos)) {
                add({&item, nullptr, pos, orient, pos, item.radius * caster_radius_scale});
            }
        }
    }

    // Draws the faces that are in view and whose content has changed. The others keep what they have, for other views.
    void LightShadowRenderer::update_map(Map& map, rf::GSolid* solid)
    {
        const ShadowPose pose{*map.light};
        const int owner_handle = gr_light_get_owner(map.light);
        if (map.pose != pose || map.owner_handle != owner_handle) {
            map.pose = pose;
            map.owner_handle = owner_handle;
            for (Face& face : map.faces) {
                face.drawn = false;
            }
        }

        const float tan_half = face_tan_half(pose, map.faces[0].tile.size);
        if (pose.is_spot) {
            const ShadowFrustum frustum{pose.pos, face_orient(pose, 0), tan_half, pose.reach};
            collect_object_casters(*map.light, [&frustum](const rf::Vector3& center, float radius) {
                return frustum.touches_sphere(center, radius);
            });
        }
        else {
            collect_object_casters(*map.light, [&pose](const rf::Vector3& center, float radius) {
                const float distance = pose.reach + radius;
                return (center - pose.pos).len_sq() < distance * distance;
            });
        }

        for (std::size_t i = 0; i < map.faces.size(); ++i) {
            Face& face = map.faces[i];
            if (!pose.is_spot && !cube_face_in_view(render_context_.light_grid(), pose, i)) {
                continue;
            }
            const rf::Matrix3 orient = face_orient(pose, i);
            const ShadowFrustum frustum{pose.pos, orient, tan_half, pose.reach};
            Hasher hasher;
            for (const ObjectCaster& caster : object_casters_) {
                if (frustum.touches_sphere(caster.center, caster.radius)) {
                    hasher.add(caster.hash);
                }
            }
            if (face.drawn && face.object_casters == hasher.value()
                && solid_renderer_.shadow_casters_current(face.solid_casters)) {
                continue;
            }
            face.drawn = true;
            face.object_casters = hasher.value();
            draw_face(map, face, solid, orient, tan_half);
        }
    }

    void LightShadowRenderer::draw_face(const Map& map, Face& face, rf::GSolid* solid, const rf::Matrix3& orient,
                                        float tan_half)
    {
        ID3D11DeviceContext* context = render_context_.device_context();
        if (!drawing_) {
            drawing_ = true;
            ID3D11ShaderResourceView* null_srv = nullptr;
            context->PSSetShaderResources(light_shadow_srv_slot + 1, 1, &null_srv);
            context->OMSetRenderTargets(0, nullptr, atlas_dsv_);
            render_context_.bind_vs_cbuffer(1, view_proj_cbuffer_);
        }

        ViewProjData data;
        data.view_mat = build_view_matrix(map.pose.pos, orient);
        data.proj_mat = face_projection(map.pose, tan_half).matrix();
        D3D11_MAPPED_SUBRESOURCE mapped_subres;
        DF_GR_D3D11_CHECK_HR(context->Map(view_proj_cbuffer_, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped_subres));
        std::memcpy(mapped_subres.pData, &data, sizeof(data));
        context->Unmap(view_proj_cbuffer_, 0);

        const float size = static_cast<float>(face.tile.size);
        D3D11_VIEWPORT viewport{};
        viewport.TopLeftX = static_cast<float>(face.tile.x);
        viewport.TopLeftY = static_cast<float>(face.tile.y);
        viewport.Width = size;
        viewport.Height = size;
        viewport.MinDepth = 0.0f;
        viewport.MaxDepth = 1.0f;
        context->RSSetViewports(1, &viewport);

        // The gamma pass's triangle lies at depth 0, the far end. ClearDepthStencilView would clear every tile.
        render_context_.set_primitive_topology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        render_context_.set_input_layout(nullptr);
        render_context_.set_vertex_shader(shader_manager_.get_vertex_shader(VertexShaderId::gamma).vertex_shader);
        render_context_.set_pixel_shader(nullptr);
        render_context_.set_mode(clear_mode);
        pass_.set_two_sided(true);
        context->Draw(3, 0);

        pass_.begin();
        const ShadowFrustum frustum{map.pose.pos, orient, tan_half, map.pose.reach};
        solid_renderer_.draw_shadow_casters(solid, frustum, pass_, face.solid_casters);
        for (const ObjectCaster& caster : object_casters_) {
            if (!frustum.touches_sphere(caster.center, caster.radius)) {
                continue;
            }
            if (caster.solid) {
                solid_renderer_.draw_movable_shadow_casters(caster.solid, caster.pos, caster.orient, pass_);
                continue;
            }
            const rf::VMesh* vmesh = caster.object->vmesh;
            if (const rf::CharacterInstance* ci = object_character(*caster.object)) {
                const rf::V3dMesh* mesh = ci->base_character->character_meshes[0].mesh;
                if (mesh && mesh->vu) {
                    mesh_renderer_.draw_character_shadow_caster(mesh->vu, caster.pos, caster.orient, ci, pass_);
                }
            }
            else if (vmesh->type == rf::MESH_TYPE_STATIC) {
                const auto* v3d = static_cast<const rf::V3d*>(vmesh->instance);
                for (int i = 0; v3d && v3d->meshes && i < v3d->num_meshes; ++i) {
                    if (rf::VifLodMesh* lod_mesh = v3d->meshes[i].vu) {
                        mesh_renderer_.draw_v3d_shadow_caster(lod_mesh, caster.pos, caster.orient, pass_);
                    }
                }
            }
        }
    }

    void LightShadowRenderer::upload_records()
    {
        ID3D11DeviceContext* context = render_context_.device_context();
        D3D11_MAPPED_SUBRESOURCE mapped_subres;
        DF_GR_D3D11_CHECK_HR(context->Map(record_buffer_, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped_subres));
        auto* records = static_cast<LightShadowRecord*>(mapped_subres.pData);
        for (const ShadowedLight& light : shadowed_lights_) {
            const Map& map = *find_map(light.light);
            for (std::size_t i = 0; i < map.faces.size(); ++i) {
                const LightShadowRecord record =
                    map.faces[i].drawn ? make_record(map.pose, i, map.faces[i].tile) : make_lit_record();
                std::memcpy(&records[light.slot + i], &record, sizeof(record));
            }
        }
        context->Unmap(record_buffer_, 0);

        ID3D11ShaderResourceView* srvs[] = {record_srv_, atlas_srv_};
        context->PSSetShaderResources(light_shadow_srv_slot, std::size(srvs), srvs);
    }

    void LightShadowRenderer::update(rf::GSolid* solid)
    {
        if (last_frame_ == rf::frame_count) {
            return;
        }
        last_frame_ = rf::frame_count;
        pose_hashes_.clear();

        select_lights();
        shadowed_lights_.clear();
        if (!candidates_.empty() && create_resources()) {
            if (!provide_maps()) {
                // Packed afresh they have room
                maps_.clear();
                allocator_ = ShadowAtlasAllocator{};
                provide_maps();
            }
            int slot = 0;
            for (Map& map : maps_) {
                if (map.last_used_frame == last_frame_) {
                    update_map(map, solid);
                    shadowed_lights_.push_back({map.light, map.pose, slot});
                    slot += static_cast<int>(map.faces.size());
                }
            }
            if (!shadowed_lights_.empty()) {
                if (drawing_) {
                    // The atlas cannot be bound for reading while it is the depth target
                    render_context_.device_context()->OMSetRenderTargets(0, nullptr, nullptr);
                }
                upload_records();
            }
        }
        render_context_.set_shadowed_lights(shadowed_lights_);

        if (drawing_) {
            drawing_ = false;
            render_context_.invalidate_cached_state();
        }
    }
}
