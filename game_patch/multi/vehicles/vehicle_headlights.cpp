#include <algorithm>
#include <array>
#include <optional>
#include <vector>
#include "vehicle.h"
#include "vehicle_headlights.h"
#include "vehicle_internal.h"
#include "../multi.h"
#include "../demo/demo.h"
#include "../../graphics/gr.h"
#include "../../misc/alpine_settings.h"
#include "../../misc/settings_registry.h"
#include "../../os/console.h"
#include "../../rf/entity.h"
#include "../../rf/gr/gr_light.h"
#include "../../rf/multi.h"
#include "../../rf/os/console.h"
#include "../../rf/vmesh.h"

static constexpr int headlight_max_lamps = 4;
static constexpr std::array<float, 3> headlight_color{1.0f, 0.93f, 0.8f};
static constexpr std::array<float, 3> headlight_amber_color{1.0f, 0.65f, 0.2f};
static constexpr float headlight_intensity = 2.0f;
static constexpr float headlight_cone_softness = 0.6f;
static constexpr int headlight_attenuation = 2; // cosine

namespace
{
    struct HeadlightClass
    {
        std::array<const char*, headlight_max_lamps> lamp_props; // the light sits in the middle of them
        float reach;
        float cone_angle; // degrees across
        std::array<float, 3> color = headlight_color;
    };
}

static constexpr std::array<HeadlightClass, VDC_COUNT> headlight_classes = {{
    {{"corona_1", "corona_2"}, 40.0f, 60.0f},                         // VDC_JEEP
    {{"corona_1", "corona_2"}, 40.0f, 60.0f},                         // VDC_APC
    {{"corona_1", "corona_2"}, 40.0f, 60.0f, headlight_amber_color},  // VDC_DRILLER
    {{"corona_1", "corona_2"}, 60.0f, 50.0f},                         // VDC_FIGHTER
    {{"corona_1", "corona_2", "corona_3", "corona_4"}, 40.0f, 60.0f}, // VDC_SUB
    {},                                                               // VDC_TURRET
}};

namespace
{
    struct Headlight
    {
        int entity_handle = -1;
        int light_handle = -1;
        const HeadlightClass* cls = nullptr;
        const rf::VMesh* vmesh = nullptr; // the mesh `local_pos` was read from
        rf::Vector3 local_pos{};
        bool has_lamps = false;
        bool on = false;
    };
}

static std::vector<Headlight> g_headlights;

static bool headlights_active()
{
    return rf::is_multi && is_d3d11() && g_alpine_game_config.rendering_enabled
        && g_alpine_game_config.vehicle_headlights && vehicle_level_has_factories()
        && !demo_playback_is_seeking();
}

static void headlight_delete(Headlight& headlight)
{
    if (headlight.light_handle >= 0
        && rf::gr::light_get_from_handle(headlight.light_handle)->type != rf::gr::LT_NONE) {
        rf::gr::light_delete(headlight.light_handle, false);
    }
    headlight.light_handle = -1;
}

static void headlight_bind_mesh(Headlight& headlight, rf::Entity* ep)
{
    if (headlight.vmesh == ep->vmesh) {
        return;
    }
    headlight.vmesh = ep->vmesh;
    headlight.has_lamps = false;
    if (!ep->vmesh) {
        return;
    }
    rf::Matrix3 hull_orient;
    hull_orient.make_identity();
    rf::Vector3 hull_pos{};
    rf::Vector3 sum{};
    int num_lamps = 0;
    for (const char* prop_name : headlight.cls->lamp_props) {
        if (!prop_name) {
            continue;
        }
        const int prop = rf::vmesh_lookup_prop_point(ep->vmesh, prop_name);
        if (prop < 0) {
            return;
        }
        rf::Matrix3 lamp_orient;
        rf::Vector3 lamp_pos;
        rf::vmesh_get_prop_point_transform(ep->vmesh, prop, &hull_orient, &hull_pos, &lamp_orient, &lamp_pos);
        sum += lamp_pos;
        ++num_lamps;
    }
    headlight.has_lamps = num_lamps > 0;
    if (headlight.has_lamps) {
        headlight.local_pos = sum / static_cast<float>(num_lamps);
    }
}

static void headlight_create(Headlight& headlight, const rf::Entity* ep)
{
    rf::Vector3 pos = ep->pos + ep->orient.transform_vector(headlight.local_pos);
    rf::Vector3 dir = ep->orient.fvec;
    const HeadlightClass& cls = *headlight.cls;
    const float cone = cls.cone_angle * vehicle_deg_to_rad;
    headlight.light_handle = rf::gr::light_create_spotlight(
        &pos, &dir, cone * (1.0f - headlight_cone_softness), cone, cls.reach, headlight_intensity,
        cls.color[0], cls.color[1], cls.color[2], true, rf::gr::SHADOWCAST_RUNTIME, 0.0f,
        headlight_attenuation, false);
    gr_light_set_owner(headlight.light_handle, headlight.entity_handle);
}

static bool headlight_is_on(rf::Entity* ep)
{
    return !rf::entity_is_dying(ep) && !(ep->obj_flags & (rf::OF_HIDDEN | rf::OF_DELAYED_DELETE))
        && vehicle_driver_entity(ep);
}

static ConsoleCommand2 vehicleheadlights_cmd{
    "cl_vehicleheadlights",
    [](std::optional<bool> enabled) {
        setting_console_set_bool("vehicle_headlights", enabled);
        rf::console::print("Vehicle headlights are {} (Direct3D 11 renderer only)",
                           g_alpine_game_config.vehicle_headlights ? "enabled" : "disabled");
    },
    "Light the way ahead of driven vehicles in multiplayer (Direct3D 11 renderer only)",
    "cl_vehicleheadlights [bool]",
};

void vehicle_headlights_clear()
{
    for (Headlight& headlight : g_headlights) {
        headlight_delete(headlight);
    }
    g_headlights.clear();
}

void vehicle_headlights_do_frame()
{
    if (!headlights_active()) {
        vehicle_headlights_clear();
        return;
    }
    for (Headlight& headlight : g_headlights) {
        headlight.on = false;
    }
    for (const int handle : vehicle_hull_handles()) {
        rf::Entity* ep = rf::entity_from_handle(handle);
        const int vehicle_class = vehicle_damage_class(ep);
        if (vehicle_class < 0 || !headlight_is_on(ep)) {
            continue;
        }
        auto it = std::ranges::find(g_headlights, handle, &Headlight::entity_handle);
        if (it == g_headlights.end()) {
            it = g_headlights.insert(g_headlights.end(),
                                     Headlight{.entity_handle = handle, .cls = &headlight_classes[vehicle_class]});
        }
        it->on = true;
        headlight_bind_mesh(*it, ep);
        if (!it->has_lamps) {
            headlight_delete(*it);
        }
        else if (it->light_handle < 0) {
            headlight_create(*it, ep);
        }
    }
    std::erase_if(g_headlights, [](Headlight& headlight) {
        if (!headlight.on) {
            headlight_delete(headlight);
        }
        return !headlight.on;
    });
}

void vehicle_headlights_follow_hulls()
{
    for (const Headlight& headlight : g_headlights) {
        const rf::Entity* ep = rf::entity_from_handle(headlight.entity_handle);
        if (!ep || headlight.light_handle < 0) {
            continue;
        }
        rf::gr::Light* light = rf::gr::light_get_from_handle(headlight.light_handle);
        light->vec = ep->pos + ep->orient.transform_vector(headlight.local_pos);
        light->spotlight_dir = ep->orient.fvec;
        ++rf::gr::light_cache_key;
        rf::gr::light_filter_reset();
    }
}

void vehicle_headlights_install()
{
    vehicleheadlights_cmd.register_cmd();
}
