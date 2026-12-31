#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <unordered_map>
#include <vector>
#include <d3d11.h>
#include <common/ComPtr.h>
#include <common/gr_d3d11/gr_d3d11_light_grid.h>
#include <common/gr_d3d11/gr_d3d11_shadow_caster.h>
#include <common/gr_d3d11/gr_d3d11_solid.h>

namespace gr::d3d11
{
    class MeshRenderer;
    class RenderContext;
    class ShaderManager;
    class StateManager;

    // Square power-of-two tiles of the shadow atlas, split off larger ones and merged back
    class ShadowAtlasAllocator
    {
    public:
        static constexpr int atlas_size = 4096;
        static constexpr int min_tile_size = 128;
        static constexpr int max_tile_size = 1024;

        struct Tile
        {
            bool operator==(const Tile&) const = default;

            int x;
            int y;
            int size;
        };

        ShadowAtlasAllocator();
        std::optional<Tile> allocate(int size);
        void free(Tile tile);

    private:
        static constexpr int num_levels = 6; // from atlas_size down to min_tile_size
        static_assert(atlas_size >> (num_levels - 1) == min_tile_size);

        std::array<std::vector<Tile>, num_levels> free_tiles_;
    };

    // Shadow maps of the dynamic spotlights and point lights that cast shadows, in an atlas kept between frames
    class LightShadowRenderer
    {
    public:
        LightShadowRenderer(ID3D11Device* device, ShaderManager& shader_manager, StateManager& state_manager,
                            RenderContext& render_context, SolidRenderer& solid_renderer, MeshRenderer& mesh_renderer);

        // Before the main view draws. May change the render target and the pipeline state.
        void update(rf::GSolid* solid);

    private:
        static constexpr int num_cube_faces = 6;
        // The most a view shadows, in faces: one of a spotlight, six of a point light
        static constexpr int max_faces = 24;
        // On top of those, for the short-lived lights of shots, explosions and fires, so that neither kind of light
        // keeps the other from casting shadows
        static constexpr int max_effect_faces = 12;
        static constexpr int max_effect_tile_size = 256;
        static constexpr int max_glow_tile_size = 256;
        // Atlas area for the maps of lights other than those. The rest takes them and maps kept for later.
        static constexpr int max_area = ShadowAtlasAllocator::atlas_size * ShadowAtlasAllocator::atlas_size / 4 * 3;

        struct Candidate
        {
            const rf::gr::Light* light;
            int num_faces;
            bool effect;
            bool glow;
            float screen_size; // of the light's reach, 1 fills the view
            float priority;    // among those of its rank
            int rank = 0;      // 1 for the player's own lights, -1 for fires and glows
            int tile_size = 0;
        };

        // An object other than the level that can cast a shadow
        struct ObjectCaster
        {
            const rf::Object* object;
            rf::GSolid* solid; // of a mover brush
            rf::Vector3 pos;
            rf::Matrix3 orient;
            rf::Vector3 center; // of the sphere it stays in
            float radius;
            uint64_t hash; // of all that its shadow depends on
        };

        struct Face
        {
            ShadowAtlasAllocator::Tile tile;
            bool drawn = false;
            SolidShadowCasters solid_casters;
            uint64_t object_casters = 0; // hash of what else is in it
        };

        // A light's shadow map, kept for as long as the atlas has room
        struct Map
        {
            const rf::gr::Light* light;
            ShadowPose pose;
            int owner_handle;
            int last_used_frame;
            std::vector<Face> faces; // one, or a point light's in the order of shadow_cube_face in standard_ps.hlsl
        };

        bool create_resources();
        void select_lights();
        int pick_tile_size(const Candidate& candidate) const;
        const Map* find_map(const rf::gr::Light* light) const;
        bool provide_maps();
        bool provide_map(const Candidate& candidate);
        void free_map(const Map& map);
        bool evict_map();
        uint64_t character_pose_hash(rf::CharacterInstance* ci);
        template<typename F>
        void collect_object_casters(const rf::gr::Light& light, F&& touches);
        void update_map(Map& map, rf::GSolid* solid);
        void draw_face(const Map& map, Face& face, rf::GSolid* solid, const rf::Matrix3& orient, float tan_half);
        void upload_records();

        ComPtr<ID3D11Device> device_;
        ShaderManager& shader_manager_;
        RenderContext& render_context_;
        SolidRenderer& solid_renderer_;
        MeshRenderer& mesh_renderer_;
        ShadowCasterPass pass_;

        ComPtr<ID3D11DepthStencilView> atlas_dsv_;
        ComPtr<ID3D11ShaderResourceView> atlas_srv_;
        ComPtr<ID3D11Buffer> record_buffer_;
        ComPtr<ID3D11ShaderResourceView> record_srv_;
        ComPtr<ID3D11Buffer> view_proj_cbuffer_;
        bool failed_ = false;

        ShadowAtlasAllocator allocator_;
        std::vector<Map> maps_;
        std::vector<Candidate> candidates_;
        std::vector<ObjectCaster> object_casters_; // of the map last updated
        std::unordered_map<const rf::CharacterInstance*, uint64_t> pose_hashes_; // of this frame
        std::vector<ShadowedLight> shadowed_lights_;
        int last_frame_ = -1;
        bool drawing_ = false;
    };
}
