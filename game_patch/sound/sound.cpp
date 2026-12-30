#include <patch_common/CallHook.h>
#include <patch_common/FunHook.h>
#include <patch_common/CodeInjection.h>
#include <patch_common/AsmWriter.h>
#include <patch_common/ShortTypes.h>
#include <patch_common/StaticBufferResizePatch.h>
#include <algorithm>
#include <vector>
#include <common/utils/string-utils.h>
#include "ambience_region.h"
#include "sound.h"
#include "../rf/sound/sound.h"
#include "../rf/sound/sound_ds.h"
#include "../rf/ui.h"
#include "../rf/entity.h"
#include "../rf/multi.h"
#include "../rf/os/frametime.h"
#include "../rf/os/timestamp.h"
#include "../multi/multi.h"
#include "../misc/alpine_settings.h"
#include "../misc/settings_registry.h"
#include "../main/main.h"
#include "../os/console.h"
#include "../misc/vpackfile.h"
#include "../ui/menu_scene.h"

static int g_cutscene_bg_sound_sig = -1;
static int g_custom_sound_entry_start = -1;
static int g_taunt_sound_start = -1;
static int g_radmsg_sound_start = -1;
static int g_spray_sound_id = -1;
static int g_award_sound_id = -1;
static int g_jeep_horn_sound_id = -1;
#ifdef DEBUG
int g_sound_test = 0;
#endif

namespace rf
{
    rf::SoundInstance sound_instances[rf::num_sound_channels];
}

void player_fpgun_move_sounds(const rf::Vector3& camera_pos, const rf::Vector3& camera_vel);

void set_play_sound_events_volume_scale()
{
    uintptr_t offsets[] = {
        // Play Sound event
        0x004BA4D8, 0x004BA515, 0x004BA71C, 0x004BA759, 0x004BA609, 0x004BA5F2, 0x004BA63F,
    };
    for (auto offset : offsets) {
        write_mem<float>(offset + 1, g_alpine_game_config.level_sound_volume);
    }
}

StaticBufferResizePatch<rf::SoundInstance> sound_instances_resize_patch{
    0x01753C38,
    30,
    rf::sound_instances,
    {
        {0x005053F9},
        {0x00505599},
        {0x005055CB},
        {0x0050571F},
        {0x005058E7},
        {0x00505A04},
        {0x00505A65},
        {0x00505A6C},
        {0x005060BB},
        {0x005058EE},
        {0x00505995},
        {0x0050599C},
        {0x00505C28},
        {0x00506197},
        {0x00505866},
        {0x00505F35},
        {0x005055C1, true},
        {0x005055DB, true},
        {0x00505A12, true},
        {0x005060EB, true},
        {0x00505893, true},
        {0x00505F68, true},
        {0x005061C1, true},
    },
};

static int snd_get_free_instance()
{
    for (unsigned i = 0; i < std::size(rf::sound_instances); ++i) {
        auto& instance = rf::sound_instances[i];
        if (instance.handle < 0) {
            return i;
        }
        if (!rf::snd_pc_is_playing(instance.sig)) {
            rf::snd_pc_stop(instance.sig);
            rf::snd_init_instance(&instance);
            return i;
        }
    }
    return -1;
}

CallHook<void()> cutscene_play_music_hook{
    0x0045BB85,
    []() {
        g_cutscene_bg_sound_sig = -1;
        cutscene_play_music_hook.call_target();
    },
};

// snd_pc stream play (0x00543B10 / 0x00543B90) never starts a sound quieter than 0.05, so a track started while
// music is muted never plays at all, even after the volume is raised. Start it at its real volume instead:
// snd_ds_play applies the volume before Play, and snd_music_update_volume adjusts it later.
static int snd_music_play_track(CallHook<int(int, float, float)>& stock_play, int handle, float volume, float pan,
                                bool looping)
{
    const float play_volume = rf::snd_pc_calc_play_volume(handle, volume);
    // Stock compares at full precision, so a value that merely rounds to the floor must not go back to it.
    // NaN fails the test and goes to stock, which rejects it as before.
    if (!(play_volume <= rf::snd_pc_stream_min_play_volume)) {
        return stock_play.call_target(handle, volume, pan);
    }
    if (!rf::sound_pc_inited || handle < 0 || handle >= static_cast<int>(std::size(rf::sounds))) {
        return -1;
    }
    if (rf::snd_pc_load_hint(handle, true, false) == -1 || rf::sound_backend != rf::SOUND_BACKEND_DS) {
        return -1;
    }
    return rf::snd_ds_play(rf::sounds[handle].ds_snd_id, play_volume, pan, looping, 1.0f);
}

CallHook<int(int, float, float)> snd_music_play_looping_track_hook{
    0x00505D3D,
    [](int handle, float volume, float pan) {
        return snd_music_play_track(snd_music_play_looping_track_hook, handle, volume, pan, true);
    },
};

CallHook<int(int, float, float)> snd_music_play_oneshot_track_hook{
    0x00505D4A,
    [](int handle, float volume, float pan) {
        return snd_music_play_track(snd_music_play_oneshot_track_hook, handle, volume, pan, false);
    },
};

FunHook<int(const char*, float)> snd_music_play_cutscene_hook{
    0x00505D70,
    [](const char *filename, float volume) {
        g_cutscene_bg_sound_sig = snd_music_play_cutscene_hook.call_target(filename, volume);
        return g_cutscene_bg_sound_sig;
    },
};

void disable_sound_before_cutscene_skip()
{
    if (g_cutscene_bg_sound_sig != -1) {
        rf::snd_pc_stop(g_cutscene_bg_sound_sig);
        g_cutscene_bg_sound_sig = -1;
    }

    rf::snd_pause(true);
    rf::snd_stop_all_paused();
    set_sound_enabled(false);
}

void enable_sound_after_cutscene_skip()
{
    set_sound_enabled(true);
}

void set_sound_enabled(bool enabled)
{
    if (is_headless_mode()) {
        rf::sound_enabled = false;
        return;
    }

    if (!g_alpine_game_config.sound_enabled) {
        rf::sound_enabled = false;
        return;
    }

    rf::sound_enabled = enabled;
}

ConsoleCommand2 level_sounds_cmd{
    "levelsounds",
    [](std::optional<float> volume) {
        if (volume.has_value()) {
            setting_console_set("level_sound_volume", std::to_string(volume.value()));
        }
        rf::console::print("Level sound volume: {:.1f}", g_alpine_game_config.level_sound_volume);
    },
    "Sets level sounds volume scale",
    "levelsounds <volume>",
};

ConsoleCommand2 master_volume_cmd{
    "cl_mastervolume",
    [](std::optional<float> volume) {
        if (volume.has_value()) {
            setting_console_set("master_volume", std::to_string(volume.value()));
        }
        rf::console::print("Master volume: {:.2f}", g_alpine_game_config.master_volume);
    },
    "Sets the master volume of all game audio",
    "cl_mastervolume <volume>",
};

ConsoleCommand2 sound_enabled_cmd{
    "dbg_togglesound",
    [] {
        setting_console_set("sound_enabled", "toggle");
        rf::console::print("Game sound is now {}.", g_alpine_game_config.sound_enabled ? "enabled" : "disabled");
    },
    "Toggle all game sound.",
    "dbg_togglesound",
};

FunHook<int(int, int, float, float)> snd_play_hook{
    0x00505560,
    [](int handle, int group, float pan, float volume) {
        xlog::trace("snd_play {} {} {:.2f} {:.2f}", handle, group, pan, volume);

        // Upper-bound guard
        if (!rf::sound_enabled || handle < 0 || handle >= rf::g_num_sounds) {
            return -1;
        }
        if (rf::snd_load_hint(handle) != 0) {
            xlog::warn("Failed to load sound {}", handle);
            return -1;
        }

        float vol_scale = volume * rf::snd_group_volume[group];
        bool looping = rf::sounds[handle].is_looping;
        int instance_index = snd_get_free_instance();
        if (instance_index < 0) {
            return -1;
        }

        auto& instance = rf::sound_instances[instance_index];
        int sig;
        if (looping) {
            sig = rf::snd_pc_play_looping(handle, vol_scale, pan, 0.0f, false);
        }
        else {
            sig = rf::snd_pc_play(handle, vol_scale, pan, 0.0f, false);
        }
        xlog::trace("snd_play handle {} vol {:.2f} sig {}", handle, vol_scale, sig);
        if (sig < 0) {
            return -1;
        }

        instance.sig = sig;
        instance.handle = handle;
        instance.group = group;
        instance.base_volume = volume;
        instance.pan = pan;
        instance.is_3d_sound = false;
        instance.use_count++;

        int instance_handle = instance_index | (instance.use_count << 8);
        return instance_handle;
    },
};

int snd_pc_play_3d_new(int handle, const rf::Vector3& pos, float vol_scale, bool looping, const rf::Vector3& vel = rf::zero_vector)
{
    // Original function has some flaws:
    // * it does not have vol_scale and vel parameters
    // * it mutes sounds below volume=0.05 (snd_pc_play does not do that)
    // * sounds.tbl volume is used (snd_update_sounds ignores it for 3D sounds)
    if (!rf::sound_pc_inited || handle == -1) {
        return -1;
    }
    int sid = rf::snd_pc_load_hint(handle, false, false);
    if (sid == -1) {
        return -1;
    }
    float pan;
    float volume_2d;
    rf::snd_calculate_2d_from_3d_info(handle, pos, &pan, &volume_2d, vol_scale);
    if (rf::sound_backend == rf::SOUND_BACKEND_DS) {
        if (rf::snd_pc_is_ds3d_enabled()) {
            // use a calculated volume scale that takes distance into account because we do not use
            // Direct Sound 3D distance attenuation model
            return rf::snd_ds_play_3d(sid, pos, vel,
                rf::sounds[handle].min_range,
                rf::sounds[handle].max_range,
                volume_2d,
                looping,
                0.0f);
        }
        float pan = rf::snd_pc_calculate_pan(pos);
        if (looping)
            return rf::snd_pc_play_looping(handle, volume_2d, pan, 0.0, true);
        return rf::snd_pc_play(handle, volume_2d, pan, 0.0f, true);
    }
    return -1;
}


static int snd_play_3d_instance(int handle, const rf::Vector3& pos, float volume, int group, bool looping)
{
    xlog::trace("snd_play_3d {} {:.2f} {}", handle, volume, group);

    // Upper-bound guard
    if (!rf::sound_enabled || handle < 0 || handle >= rf::g_num_sounds) {
        return -1;
    }
    if (menu_scene_active()) {
        return -1;
    }
    if (rf::snd_load_hint(handle) != 0) {
        xlog::warn("Failed to load sound {}", handle);
        return -1;
    }

    int instance_index = snd_get_free_instance();
    if (instance_index < 0) {
        return -1;
    }

    float base_volume_2d;
    float pan;
    rf::snd_calculate_2d_from_3d_info(handle, pos, &pan, &base_volume_2d, volume);
    // xlog::warn("snd_play_3d vol {:.2f}", vol_scale);
    auto& instance = rf::sound_instances[instance_index];
    int sig;
    if (rf::ds3d_enabled) {
        // Note that snd_pc_play_3d_new calls snd_calculate_2d_from_3d_info on its own
        // so use volume here instead of base_volume_2d
        float vol_scale = volume * rf::snd_group_volume[group];
        sig = snd_pc_play_3d_new(handle, pos, vol_scale, looping);
    }
    else {
        float vol_scale = base_volume_2d * rf::snd_group_volume[group];
        if (looping) {
            sig = rf::snd_pc_play_looping(handle, vol_scale, pan, 0.0f, true);
        }
        else {
            sig = rf::snd_pc_play(handle, vol_scale, pan, 0.0f, true);
        }
    }
    xlog::trace("snd_play_3d handle {} pos <{:.2f} {:.2f} {:.2f}> vol {:.2f} sig {}", handle, pos.x, pos.y, pos.z,
                volume, sig);
    if (sig < 0) {
        return -1;
    }

    instance.sig = sig;
    instance.handle = handle;
    instance.group = group;
    instance.base_volume = base_volume_2d;
    instance.pan = pan;
    instance.is_3d_sound = true;
    instance.pos = pos;
    instance.base_volume_3d = volume;
    instance.use_count++;

    int instance_handle = instance_index | (instance.use_count << 8);
    return instance_handle;
}

FunHook<int(int, const rf::Vector3&, float, const rf::Vector3&, int)> snd_play_3d_hook{
    0x005056A0,
    [](int handle, const rf::Vector3& pos, float volume, const rf::Vector3&, int group) {
        const bool looping = handle >= 0 && handle < rf::g_num_sounds && rf::sounds[handle].is_looping;
        return snd_play_3d_instance(handle, pos, volume, group, looping);
    },
};

int snd_play_3d_looping(int handle, const rf::Vector3& pos, float volume, int group)
{
    return snd_play_3d_instance(handle, pos, volume, group, true);
}

FunHook<void(int, const rf::Vector3&, const rf::Vector3&, float)> snd_change_3d_hook{
    0x005058C0,
    [](int instance_handle, const rf::Vector3& pos, const rf::Vector3& vel, float volume) {
        if (!rf::ds3d_enabled) {
            snd_change_3d_hook.call_target(instance_handle, pos, vel, volume);
            return;
        }
        auto instance_index = static_cast<uint8_t>(instance_handle);
        if (instance_index >= std::size(rf::sound_instances)) {
            assert(false);
            return;
        }
        auto& instance = rf::sound_instances[instance_index];
        if (instance.use_count != (instance_handle >> 8) || !instance.is_3d_sound) {
            return;
        }

        instance.pos = pos;

        if (volume != instance.base_volume_3d) {
            instance.base_volume_3d = volume;
            rf::snd_calculate_2d_from_3d_info(instance.handle, instance.pos, &instance.pan, &instance.base_volume, instance.base_volume_3d);
            float vol_scale = instance.base_volume * rf::snd_group_volume[instance.group];
            rf::snd_pc_set_volume(instance.sig, vol_scale);
        }

        auto chnl = rf::snd_ds_get_channel(instance.sig);
        if (chnl >= 0) {
            rf::Sound* sound;
            rf::snd_pc_get_by_id(instance.handle, &sound);
            rf::snd_ds3d_update_buffer(chnl, sound->min_range, sound->max_range, pos, vel);
        }
    },
};

void snd_update_sound_instances([[ maybe_unused ]] const rf::Vector3& camera_pos)
{
    // Update sound volume of all instances because we do not use Direct Sound 3D distance attenuation model
    for (auto& instance : rf::sound_instances) {
        if (instance.handle >= 0 && instance.is_3d_sound) {
            // Note: we should use snd_pc_calc_volume_3d because snd_calculate_2d_from_3d_info ignores volume from sounds.tbl
            //       but that is how it works in RF and fixing it would change volume levels for many sounds in game...
            rf::snd_calculate_2d_from_3d_info(instance.handle, instance.pos, &instance.pan, &instance.base_volume, instance.base_volume_3d);
            float vol_scale = instance.base_volume * rf::snd_group_volume[instance.group];
            rf::snd_pc_set_volume(instance.sig, vol_scale);
            if (!rf::ds3d_enabled) {
                rf::snd_pc_set_pan(instance.sig, instance.pan);
            }
        }
    }
}

void snd_update_ambient_sounds(const rf::Vector3& camera_pos)
{
    // Play/stop ambiend sounds and update their volume
    for (auto& ambient_snd : rf::ambient_sounds) {
        if (ambient_snd.handle >= 0) {
            float distance = (camera_pos - ambient_snd.pos).len();
            auto& sound = rf::sounds[ambient_snd.handle];
            bool in_range = distance <= sound.max_range;
            // Note: when ambient sound is muted its volume is set to 0 (events can mute/unmute ambient sounds)
            // When it's muted destroy it so it can be recreated when unmuted and start playing from the beginning
            if (in_range && ambient_snd.volume > 0.0f) {
                float vol_scale = ambient_snd.volume * rf::snd_group_volume[rf::SOUND_GROUP_EFFECTS] * g_alpine_game_config.level_sound_volume;
                if (ambient_snd.sig < 0) {
                    bool is_looping = rf::sounds[ambient_snd.handle].is_looping;
                    ambient_snd.sig = snd_pc_play_3d_new(ambient_snd.handle, ambient_snd.pos, vol_scale, is_looping);
                }
                // Update volume even for non-looping sounds unlike original code
                float volume = rf::snd_pc_calc_volume_3d(ambient_snd.handle, ambient_snd.pos, vol_scale);
                rf::snd_pc_set_volume(ambient_snd.sig, volume);
                if (!rf::ds3d_enabled) {
                    float pan = rf::snd_pc_calculate_pan(ambient_snd.pos);
                    rf::snd_pc_set_pan(ambient_snd.sig, pan);
                }
                else if (ambient_snd.sig >= 0) {
                    // The DS3D buffer position is only set when the sound starts, so without this
                    // a moving ambient sound (e.g. a vehicle engine loop) keeps its initial direction
                    int chnl = rf::snd_ds_get_channel(ambient_snd.sig);
                    if (chnl >= 0) {
                        rf::snd_ds3d_update_buffer(chnl, sound.min_range, sound.max_range, ambient_snd.pos,
                            rf::zero_vector);
                    }
                }
            }
            else if (ambient_snd.sig >= 0) {
                rf::snd_pc_stop(ambient_snd.sig);
                ambient_snd.sig = -1;
            }
        }
    }
}

// Stock starts the fighter's held-fire loop with the 2D snd_play, so it plays at full volume everywhere; start it 3D.
// No trampoline: this replaces the whole relative CALL, and the caller's add esp,0x10 (0x0041E685) pops its args.
CodeInjection entity_process_post_fighter_fire_loop_injection{
    0x0041E680,
    [](auto& regs) {
        rf::Entity* ep = regs.esi;
        int sound_handle = regs.eax;
        regs.eax = rf::snd_play_3d(sound_handle, ep->pos, 1.0f, rf::zero_vector, 0);
        regs.eip = 0x0041E685;
    },
    false,
};

#ifdef DEBUG

ConsoleCommand2 sound_stress_test_cmd{
    "sound_stress_test",
    [](int num) {
        g_sound_test = num;
    },
};

void sound_test_do_frame()
{
    if (g_sound_test && rf::local_player_entity) {
        static float sounds_to_add = 0.0f;
        sounds_to_add += rf::frametime * g_sound_test;
        while (sounds_to_add >= 1.0f) {
            auto pos = rf::local_player_entity->p_data.pos;
            pos.x += ((rand() % 200) - 100) / 50.0f;
            pos.y += ((rand() % 200) - 100) / 50.0f;
            pos.z += ((rand() % 200) - 100) / 50.0f;
            rf::snd_play_3d(0, pos, 1.0f, rf::Vector3{}, 0);
            sounds_to_add -= 1.0f;
        }
    }
}

#endif // DEBUG

// Defer sound preloads issued while reading level events: sound-heavy maps preload many MB
// of ogg/wav synchronously during load. Queue the ids and warm them one per 10 ms after the
// level is up; a sound played before it is warmed just loads on demand like in the stock game.
static std::vector<int> g_deferred_snd_loads;
static bool g_defer_snd_loads = false;

FunHook<int(int)> snd_load_hint_defer_hook{
    0x005054D0,
    [](int snd_id) {
        if (g_defer_snd_loads && rf::sound_enabled && snd_id >= 0) {
            g_deferred_snd_loads.push_back(snd_id);
            return 0;
        }
        return snd_load_hint_defer_hook.call_target(snd_id);
    },
};

FunHook<void(void*)> level_read_events_snd_defer_hook{
    0x00462150,
    [](void* file) {
        g_deferred_snd_loads.clear();
        g_defer_snd_loads = true;
        level_read_events_snd_defer_hook.call_target(file);
        g_defer_snd_loads = false;
        std::ranges::sort(g_deferred_snd_loads);
        auto dupes = std::ranges::unique(g_deferred_snd_loads);
        g_deferred_snd_loads.erase(dupes.begin(), dupes.end());
    },
};

// Looping is a property of the sound entry, read once from bluebeard.bty when the entry is created, so a custom file
// never loops. Entries outlive the level, so every flag forced here is put back when the level closes. Flags go by
// file, so they depend only on the RFL and mapname_info.tbl and match on every client.
static std::unordered_set<std::string> g_level_looping_sounds; // lowercase
static std::unordered_set<std::string> g_level_looping_refused;
static std::vector<int> g_level_forced_looping_handles;
// Entries below this were registered before the first level: sound tables, foley, Alpine's own sounds, menu music
static int g_startup_sound_count = -1;

static void snd_level_looping_apply(int handle, const std::string& filename)
{
    if (handle < 0 || handle >= rf::g_num_sounds) {
        return;
    }
    // Game, UI and Alpine sounds are played and never stopped: forced to loop, each play would hold a channel for good
    if (handle < g_startup_sound_count) {
        if (g_level_looping_refused.insert(filename).second) {
            xlog::warn("[Sound] Not looping {}: it is a game sound, which is played without ever being stopped",
                       filename);
        }
        return;
    }
    // Only an entry that did not loop is recorded, so the revert never touches one that loops on its own
    auto& sound = rf::sounds[handle];
    if (!sound.is_looping) {
        sound.is_looping = true;
        g_level_forced_looping_handles.push_back(handle);
    }
}

void snd_level_looping_add(std::string_view filename)
{
    if (filename.find_first_not_of(' ') == std::string_view::npos) {
        return;
    }
    auto [it, inserted] = g_level_looping_sounds.insert(string_to_lower(filename));
    if (inserted) {
        snd_level_looping_apply(rf::snd_pc_find_by_name(it->c_str()), *it);
    }
}

void snd_level_looping_reset()
{
    for (int handle : g_level_forced_looping_handles) {
        rf::sounds[handle].is_looping = false;
    }
    g_level_forced_looping_handles.clear();
    g_level_looping_sounds.clear();
    g_level_looping_refused.clear();
}

void snd_level_looping_init(const std::unordered_set<std::string>& filenames)
{
    // Every startup sound table is parsed during game init (0x004B1E70), before any level loads
    if (g_startup_sound_count < 0) {
        g_startup_sound_count = rf::g_num_sounds;
    }
    snd_level_looping_reset();
    for (const auto& filename : filenames) {
        snd_level_looping_add(filename);
    }
}

// Entries created by snd_get_handle_2d whose range and volume no caller has given yet. An entry keeps what its first
// caller passed for the whole session, so these wait for the next caller's instead.
static std::vector<int> g_unclaimed_sound_handles;

// Writes what 0x00543580 writes when it creates an entry.
static void snd_claim_unclaimed(int handle, float min_range, float base_volume, float rolloff, int unk)
{
    auto it = std::find(g_unclaimed_sound_handles.begin(), g_unclaimed_sound_handles.end(), handle);
    if (it == g_unclaimed_sound_handles.end()) {
        return;
    }
    g_unclaimed_sound_handles.erase(it);
    auto& sound = rf::sounds[handle];
    sound.volume = base_volume;
    sound.field34_always0 = unk;
    sound.min_range = min_range > 0.0f ? min_range : 1.0f;
    sound.rolloff = rolloff;
    sound.max_range = rf::snd_pc_calc_max_range(sound.min_range, sound.rolloff, sound.volume);
}

// Gives an unclaimed entry its first real caller's settings. For level looping, catches an entry created after its
// file was named, and one returned by name from an earlier level.
FunHook<int(const char*, float, float, float, int)> snd_pc_get_by_name_hook{
    0x00543580,
    [](const char* filename, float min_range, float base_volume, float rolloff, int unk) {
        int handle = snd_pc_get_by_name_hook.call_target(filename, min_range, base_volume, rolloff, unk);
        if (handle >= 0 && !g_unclaimed_sound_handles.empty()) {
            snd_claim_unclaimed(handle, min_range, base_volume, rolloff, unk);
        }
        if (handle >= 0 && filename && !g_level_looping_sounds.empty()) {
            std::string name = string_to_lower(filename);
            if (g_level_looping_sounds.contains(name)) {
                snd_level_looping_apply(handle, name);
            }
        }
        return handle;
    },
};

int snd_get_handle_2d(const char* filename)
{
    if (!rf::sound_enabled) {
        return -1;
    }
    // Straight to the engine, so asking again for an unclaimed entry leaves it unclaimed
    const int count_before = rf::g_num_sounds;
    const int handle = snd_pc_get_by_name_hook.call_target(filename, 1.0f, 1.0f, 1.0f, 0);
    if (handle >= count_before) {
        g_unclaimed_sound_handles.push_back(handle);
    }
    return handle;
}

FunHook<void(const rf::Vector3&, const rf::Vector3&, const rf::Matrix3&)> snd_update_sounds_hook{
     0x00505EC0,
    [](const rf::Vector3& camera_pos, const rf::Vector3& camera_vel, const rf::Matrix3& camera_orient) {
        if (is_headless_mode()) {
            rf::sound_enabled = false;
            return;
        }

        player_fpgun_move_sounds(camera_pos, camera_vel);

#ifdef DEBUG
        sound_test_do_frame();
#endif

        rf::sound_listener_pos = camera_pos;
        rf::sound_listener_rvec = camera_orient.rvec;

        // Warm one deferred level sound per 10 ms
        if (!g_deferred_snd_loads.empty()) {
            static rf::Timestamp warm_timer;
            if (!warm_timer.valid() || warm_timer.elapsed()) {
                warm_timer.set(10);
                int snd_id = g_deferred_snd_loads.back();
                g_deferred_snd_loads.pop_back();
                snd_load_hint_defer_hook.call_target(snd_id);
            }
        }

        // Update DirectSound 3D listener parameters
        rf::snd_pc_change_listener(camera_pos, camera_vel, camera_orient);

        snd_update_sound_instances(camera_pos);
        snd_update_ambient_sounds(camera_pos);
        // The menus' live level stays as quiet as snd_play_3d_instance keeps its other sounds.
        if (!menu_scene_active()) {
            ambience_region_update(camera_pos);
        }
    },
};

FunHook<void()> snd_update_hook{
    0x00506290,
    [] {
        const DsDeviceChangeResult res = snd_ds_handle_device_change();
        const bool menu_music_was_playing =
            res == DsDeviceChangeResult::Reinitialized
            && rf::ui::main_menu_music_sig != -1
            && rf::snd_music_sig == rf::ui::main_menu_music_sig
            && !rf::ui::main_menu_music_stopped;
        switch (res) {
        case DsDeviceChangeResult::None:
            break;
        case DsDeviceChangeResult::Reinitialized:
        case DsDeviceChangeResult::Suspended:
            for (rf::SoundInstance& instance : rf::sound_instances) {
                rf::snd_init_instance(&instance);
            }
            for (rf::AmbientSound& ambient : rf::ambient_sounds) {
                ambient.sig = -1;
            }
            rf::snd_music_sig = -1;
            g_cutscene_bg_sound_sig = -1;
            if (res == DsDeviceChangeResult::Suspended) {
                return;
            }
            if (menu_music_was_playing) {
                menu_scene_restart_menu_music();
            }
            break;
        case DsDeviceChangeResult::Retry:
            return;
        }
        snd_update_hook.call_target();
    },
};

FunHook<bool(const char*)> snd_pc_file_exists_hook{
    0x00544680,
    [](const char *filename) {
        bool exists = snd_pc_file_exists_hook.call_target(filename);

        if (!exists) {
            // For some reason built-in maps often use spaces in place of sound filename (their way to disable a sound?)
            // To reduce spam ignore space-only filenames and avoid logging the same filename multiple times in a row
            bool has_only_spaces = std::string_view{filename}.find_first_not_of(" ") == std::string_view::npos;
            static std::string last_file_not_found;
            if (!has_only_spaces && !is_known_missing_stock_asset(filename) && filename != last_file_not_found) {
                xlog::warn("Sound file not found: {}", filename);
                last_file_not_found = filename;
            }
        }
        return exists;
    }
};

FunHook<int(const char*, float, float, float)> snd_get_handle_hook{
    0x005054B0,
    [](const char* filename, float min_range, float base_volume, float rolloff) {
        if (!rf::sound_enabled) {
            return -1;
        }
        return snd_get_handle_hook.call_target(filename, min_range, base_volume, rolloff);
    },
};

int get_custom_sound_id(int custom_id) {
    return g_custom_sound_entry_start + custom_id;
}

bool is_valid_custom_sound_id(int custom_id) {
    // g_custom_sound_entry_start is -1 when sounds aren't loaded (dedicated
    // server). Custom sounds occupy [g_custom_sound_entry_start, g_num_sounds);
    // anything outside that is not a registered custom sound.
    if (g_custom_sound_entry_start < 0 || custom_id < 0) {
        return false;
    }
    const int handle = g_custom_sound_entry_start + custom_id;
    // A looping entry played from a packet would never be stopped.
    return handle >= 0 && handle < rf::g_num_sounds && !rf::sounds[handle].is_looping;
}

int get_custom_chat_message_sound_id(int custom_id, bool is_taunt)
{
    return is_taunt ? g_taunt_sound_start + custom_id : g_radmsg_sound_start + custom_id;
}

int get_spray_sound_id()
{
    return g_spray_sound_id;
}

int get_award_sound_id()
{
    return g_award_sound_id;
}

int get_jeep_horn_sound_id()
{
    return g_jeep_horn_sound_id;
}

bool snd_instance_is_playing(int instance_handle)
{
    if (instance_handle < 0) {
        return false;
    }
    const auto instance_index = static_cast<uint8_t>(instance_handle);
    if (instance_index >= std::size(rf::sound_instances)) {
        return false;
    }
    const auto& instance = rf::sound_instances[instance_index];
    return instance.handle >= 0 && instance.use_count == (instance_handle >> 8)
        && rf::snd_pc_is_playing(instance.sig);
}

static int snd_instance_ds_channel(int instance_handle)
{
    if (rf::sound_backend != rf::SOUND_BACKEND_DS || !snd_instance_is_playing(instance_handle)) {
        return -1;
    }
    return rf::snd_ds_get_channel(rf::sound_instances[static_cast<uint8_t>(instance_handle)].sig);
}

void snd_instance_set_pitch(int instance_handle, float ratio)
{
    const int chnl = snd_instance_ds_channel(instance_handle);
    if (chnl >= 0) {
        snd_ds_set_channel_pitch(chnl, ratio);
    }
}

void snd_instance_set_speed(int instance_handle, float speed)
{
    const int chnl = snd_instance_ds_channel(instance_handle);
    if (chnl >= 0) {
        snd_ds_set_channel_speed(chnl, speed);
    }
}

void snd_prepare_looping_speed(int handle, float speed)
{
    if (!rf::sound_enabled || rf::sound_backend != rf::SOUND_BACKEND_DS || handle < 0 || handle >= rf::g_num_sounds) {
        return;
    }
    const int buf_id = rf::snd_pc_load_hint(handle, false, false);
    if (buf_id >= 0) {
        snd_ds_prepare_looping_speed(buf_id, speed);
    }
}

void snd_set_global_rate(float rate)
{
    if (rf::sound_backend == rf::SOUND_BACKEND_DS) {
        snd_ds_set_global_rate(rate);
    }
}

void snd_clear_global_rate_cache()
{
    if (rf::sound_backend == rf::SOUND_BACKEND_DS) {
        snd_ds_clear_stretch_cache();
    }
}

int snd_play_unscaled(int handle, int group, float pan, float volume)
{
    snd_ds_set_new_channel_unscaled(true);
    const int instance = rf::snd_play(handle, group, pan, volume);
    snd_ds_set_new_channel_unscaled(false);
    return instance;
}

void gamesound_parse_custom_sounds() 
{
    // Record first custom sound ID
    // Note this does NOT work on servers because servers don't load sounds
    // When server sends packets with sound IDs, it must send custom IDs and client uses get_custom_sound_id
    g_custom_sound_entry_start = rf::g_num_sounds;

    std::vector<CustomSoundEntry> custom_sounds = {
        {"af_achievement1.wav", 10.0f, 1.0f, 1.0f},     // 0
        {"af_pinglocation1.wav", 10.0f, 1.0f, 1.0f},    // 1
        {"af_hitsound1.wav", 10.0f, 1.0f, 1.0f},        // 2
        {"af_killsound1.wav", 10.0f, 1.0f, 1.0f},       // 3
        {"Console_Large_03.wav", 10.0f, 1.0f, 1.0f},
        {"MP_ANN_04.wav", 10.0f, 1.0f, 1.0f},           // time expired
        {"MP_ANN_06.wav", 10.0f, 1.0f, 1.0f},           // match over
        {"MP_ANN_10.wav", 10.0f, 1.0f, 1.0f},           // five kills remaining
        {"MP_ANN_11.wav", 10.0f, 1.0f, 1.0f},           // one kill remaining
        {"af_radmsg_000.ogg", 10.0f, 1.0f, 1.0f},
        {"af_radmsg_001.ogg", 10.0f, 1.0f, 1.0f},
        {"af_radmsg_002.ogg", 10.0f, 1.0f, 1.0f},
        {"af_radmsg_003.ogg", 10.0f, 1.0f, 1.0f},
        {"af_radmsg_004.ogg", 10.0f, 1.0f, 1.0f},
        {"af_radmsg_005.ogg", 10.0f, 1.0f, 1.0f},
        {"af_radmsg_006.ogg", 10.0f, 1.0f, 1.0f},
        {"af_radmsg_007.ogg", 10.0f, 1.0f, 1.0f},
        {"af_radmsg_008.ogg", 10.0f, 1.0f, 1.0f},
        {"af_radmsg_009.ogg", 10.0f, 1.0f, 1.0f},
        {"af_radmsg_010.ogg", 10.0f, 1.0f, 1.0f},
        {"af_radmsg_011.ogg", 10.0f, 1.0f, 1.0f},
        {"af_radmsg_012.ogg", 10.0f, 1.0f, 1.0f},
        {"af_radmsg_013.ogg", 10.0f, 1.0f, 1.0f},
        {"af_radmsg_014.ogg", 10.0f, 1.0f, 1.0f},
        {"af_radmsg_015.ogg", 10.0f, 1.0f, 1.0f},
        {"af_radmsg_016.ogg", 10.0f, 1.0f, 1.0f},
        {"af_radmsg_017.ogg", 10.0f, 1.0f, 1.0f},
        {"af_radmsg_018.ogg", 10.0f, 1.0f, 1.0f},
        {"af_radmsg_019.ogg", 10.0f, 1.0f, 1.0f},
        {"af_radmsg_020.ogg", 10.0f, 1.0f, 1.0f},
        {"af_radmsg_021.ogg", 10.0f, 1.0f, 1.0f},
        {"af_radmsg_022.ogg", 10.0f, 1.0f, 1.0f},
        {"af_radmsg_023.ogg", 10.0f, 1.0f, 1.0f},
        {"af_radmsg_024.ogg", 10.0f, 1.0f, 1.0f},
        {"af_radmsg_025.ogg", 10.0f, 1.0f, 1.0f},
        {"af_radmsg_026.ogg", 10.0f, 1.0f, 1.0f},
        {"af_radmsg_027.ogg", 10.0f, 1.0f, 1.0f},
        {"af_radmsg_028.ogg", 10.0f, 1.0f, 1.0f},
        {"af_radmsg_029.ogg", 10.0f, 1.0f, 1.0f},
        {"af_radmsg_030.ogg", 10.0f, 1.0f, 1.0f},
        {"af_radmsg_031.ogg", 10.0f, 1.0f, 1.0f},
        {"af_radmsg_032.ogg", 10.0f, 1.0f, 1.0f},
        {"af_radmsg_033.ogg", 10.0f, 1.0f, 1.0f},
        {"af_radmsg_034.ogg", 10.0f, 1.0f, 1.0f},
        {"af_radmsg_035.ogg", 10.0f, 1.0f, 1.0f},
        {"af_radmsg_036.ogg", 10.0f, 1.0f, 1.0f},
        {"af_radmsg_037.ogg", 10.0f, 1.0f, 1.0f},
        {"af_radmsg_038.ogg", 10.0f, 1.0f, 1.0f},
        {"af_radmsg_039.ogg", 10.0f, 1.0f, 1.0f},
        {"af_radmsg_040.ogg", 10.0f, 1.0f, 1.0f},
        {"af_radmsg_041.ogg", 10.0f, 1.0f, 1.0f},
        {"af_radmsg_042.ogg", 10.0f, 1.0f, 1.0f},
        {"af_radmsg_043.ogg", 10.0f, 1.0f, 1.0f},
        {"af_radmsg_044.ogg", 10.0f, 1.0f, 1.0f},
        {"af_radmsg_045.ogg", 10.0f, 1.0f, 1.0f},
        {"af_radmsg_046.ogg", 10.0f, 1.0f, 1.0f},
        {"MP_TAUNT_16.wav", 10.0f, 1.0f, 1.0f},
        {"MP_TAUNT_17.wav", 10.0f, 1.0f, 1.0f},
        {"MP_TAUNT_18.wav", 10.0f, 1.0f, 1.0f},
        {"MP_TAUNT_19.wav", 10.0f, 1.0f, 1.0f},
        {"MP_TAUNT_20.wav", 10.0f, 1.0f, 1.0f},
        {"MP_TAUNT_21.wav", 10.0f, 1.0f, 1.0f},
        {"MP_TAUNT_22.wav", 10.0f, 1.0f, 1.0f},
        {"MP_TAUNT_23.wav", 10.0f, 1.0f, 1.0f},
        {"MP_TAUNT_24.wav", 10.0f, 1.0f, 1.0f},
        {"MP_TAUNT_25.wav", 10.0f, 1.0f, 1.0f},
        {"MP_TAUNT_26.wav", 10.0f, 1.0f, 1.0f},
        {"MP_TAUNT_27.wav", 10.0f, 1.0f, 1.0f},
        {"MP_TAUNT_28.wav", 10.0f, 1.0f, 1.0f},
        {"MP_TAUNT_29.wav", 10.0f, 1.0f, 1.0f},
        {"MP_TAUNT_30.wav", 10.0f, 1.0f, 1.0f},
        {"MP_TAUNT_31.wav", 10.0f, 1.0f, 1.0f},
        {"MP_TAUNT_32.wav", 10.0f, 1.0f, 1.0f},
        {"MP_TAUNT_33.wav", 10.0f, 1.0f, 1.0f},
        {"MP_TAUNT_34.wav", 10.0f, 1.0f, 1.0f},
        {"MP_TAUNT_35.wav", 10.0f, 1.0f, 1.0f},
        {"MP_TAUNT_36.wav", 10.0f, 1.0f, 1.0f},
        {"MP_TAUNT_37.wav", 10.0f, 1.0f, 1.0f},
        {"MP_TAUNT_38.wav", 10.0f, 1.0f, 1.0f},
        {"MP_TAUNT_39.wav", 10.0f, 1.0f, 1.0f},
        {"MP_TAUNT_40.wav", 10.0f, 1.0f, 1.0f},
        {"MP_TAUNT_41.wav", 10.0f, 1.0f, 1.0f},
        {"MP_TAUNT_42.wav", 10.0f, 1.0f, 1.0f},
        {"MP_TAUNT_43.wav", 10.0f, 1.0f, 1.0f},
        {"MP_TAUNT_44.wav", 10.0f, 1.0f, 1.0f},
        {"MP_TAUNT_45.wav", 10.0f, 1.0f, 1.0f},
        {"MP_TAUNT_46.wav", 10.0f, 1.0f, 1.0f},
        {"MP_TAUNT_47.wav", 10.0f, 1.0f, 1.0f},
        {"MP_TAUNT_48.wav", 10.0f, 1.0f, 1.0f},
        {"MP_TAUNT_49.wav", 10.0f, 1.0f, 1.0f},
        {"MP_TAUNT_50.wav", 10.0f, 1.0f, 1.0f},
        {"MP_TAUNT_51.wav", 10.0f, 1.0f, 1.0f},
        {"MP_TAUNT_52.wav", 10.0f, 1.0f, 1.0f},
        {"MP_TAUNT_53.wav", 10.0f, 1.0f, 1.0f},
        {"MP_TAUNT_54.wav", 10.0f, 1.0f, 1.0f},
        {"MP_TAUNT_55.wav", 10.0f, 1.0f, 1.0f},
        {"MP_TAUNT_56.wav", 10.0f, 1.0f, 1.0f},
        {"MP_TAUNT_57.wav", 10.0f, 1.0f, 1.0f},
        {"MP_TAUNT_58.wav", 10.0f, 1.0f, 1.0f},
        {"MP_TAUNT_59.wav", 10.0f, 1.0f, 1.0f},
        {"MP_TAUNT_60.wav", 10.0f, 1.0f, 1.0f},
        {"MP_TAUNT_61.wav", 10.0f, 1.0f, 1.0f},
        {"MP_TAUNT_62.wav", 10.0f, 1.0f, 1.0f},
        {"MP_TAUNT_63.wav", 10.0f, 1.0f, 1.0f},
        {"MP_TAUNT_64.wav", 10.0f, 1.0f, 1.0f},
        {"MP_TAUNT_65.wav", 10.0f, 1.0f, 1.0f},
        {"MP_TAUNT_66.wav", 10.0f, 1.0f, 1.0f},
        {"MP_TAUNT_67.wav", 10.0f, 1.0f, 1.0f},
        {"MP_TAUNT_68.wav", 10.0f, 1.0f, 1.0f},
        {"MP_TAUNT_69.wav", 10.0f, 1.0f, 1.0f},
        {"MP_TAUNT_70.wav", 10.0f, 1.0f, 1.0f},
        {"MP_TAUNT_71.wav", 10.0f, 1.0f, 1.0f},
        {"MP_TAUNT_72.wav", 10.0f, 1.0f, 1.0f},
        {"MP_TAUNT_73.wav", 10.0f, 1.0f, 1.0f},
        {"MP_TAUNT_74.wav", 10.0f, 1.0f, 1.0f},
        {"af_spray1.ogg", 10.0f, 1.0f, 1.0f},
        {"af_award1.ogg", 10.0f, 1.0f, 1.0f},
        {"af_jeep_horn.ogg", 15.0f, 1.0f, 1.0f},
        {"af_zipline_loop1.wav", 10.0f, 1.0f, 1.0f},
    };

    for (const auto& sound : custom_sounds) 
    {
        int sound_id = rf::snd_get_handle(sound.filename, sound.min_range, sound.base_volume, sound.rolloff);
        if (sound_id >= 0) {
            //xlog::warn("Added custom sound {} at ID {}", sound.filename, sound_id);
        } else {
            xlog::error("Failed to index sound file: {}", sound.filename);
        }
    }

    g_taunt_sound_start = rf::snd_pc_find_by_name("MP_TAUNT_16.wav");
    g_radmsg_sound_start = rf::snd_pc_find_by_name("af_radmsg_000.ogg");
    g_spray_sound_id = rf::snd_pc_find_by_name("af_spray1.ogg");
    g_award_sound_id = rf::snd_pc_find_by_name("af_award1.ogg");
    g_jeep_horn_sound_id = rf::snd_pc_find_by_name("af_jeep_horn.ogg");
    if (g_jeep_horn_sound_id >= 0) {
        // Looping comes from the stock sound database, which has no record for an AF file.
        rf::sounds[g_jeep_horn_sound_id].is_looping = true;
    }
    if (const int zipline_loop = rf::snd_pc_find_by_name("af_zipline_loop1.wav"); zipline_loop >= 0) {
        rf::sounds[zipline_loop].is_looping = true;
    }

    //xlog::warn("Custom sounds added, starting at ID {}. Taunts start at ID {}", g_custom_sound_entry_start, g_taunt_sound_start);
}

CodeInjection gamesound_parse_sounds_table_patch{
    0x00434708,
    []() {
        if (!rf::is_dedicated_server && !is_headless_mode()) {
            gamesound_parse_custom_sounds();
        }
    },
};

void play_chat_sound(const std::string_view msg, const bool is_taunt) {
    if (is_taunt && !g_alpine_game_config.play_taunt_sounds) {
        return; // taunts are turned off
    }

    // Mapping of chat messages to custom sound IDs - strings must match exactly
    static const std::unordered_map<std::string_view, int> sound_map = {
        // Express
        {"Hello", 0},
        {"Goodbye", 1},
        {"Oops...", 2},
        {"RED FACTION!", 3},
        {"Quiet!", 4},
        {"Modder", 5},

        // Compliment
        {"Good job!", 6},
        {"Well played!", 7},
        {"Nice frag!", 8},
        {"You're on fire!", 9},

        // Respond
        {"Yes", 10},
        {"No", 11},
        {"I don't know", 12},
        {"Thanks", 13},
        {"Any time", 14},
        {"Got it", 15},
        {"Sorry", 16},
        {"Wait", 17},

        // Attack/Defend
        {"Attack incoming from high", 18},
        {"Attack incoming from mid", 19},
        {"Attack incoming from low", 20},
        {"Defend!", 21},
        {"Cover me!", 22},
        {"Wait for my signal", 23},

        // Enemy
        {"Enemy is going high", 24},
        {"Enemy is going mid", 25},
        {"Enemy is going low", 26},
        {"Enemy is down", 27},

        // Timing
        {"Damage Amplifier is respawning soon", 28},
        {"Fusion is respawning soon", 29},
        {"Super Armor is respawning soon", 30},
        {"Super Health is respawning soon", 31},
        {"Invulnerability is respawning soon", 32},
        {"Rail Driver is respawning soon", 33},

        // Powerup
        {"Damage Amplifier is up!", 34},
        {"Fusion is up!", 35},
        {"Super Armor is up!", 36},
        {"Super Health is up!", 37},
        {"Invulnerability is up!", 38},
        {"Rail Driver is up!", 39},

        // Flag
        {"Where's the enemy flag?", 40},
        {"Where's our flag?", 41},
        {"Take the flag from me", 42},
        {"Give me the flag", 43},
        {"I'm retrieving the flag", 44},
        {"Retrieve our flag!", 45},
        {"Our flag is secure", 46},

        // Start taunts
        // Commander 1
        {"Commence beatdown!", 0},
        {"Rest in pieces.", 1},
        {"Hey, is this your head?", 2},
        {"Aw yeah!", 3},
        {"You make a nice target.", 4},
        {"Squeegee time!", 5},
        {"Nice catch!", 6},
        {"Goodbye Mr. Gibs!", 7},

        // Commander 2
        {"Got death smarts.", 8},
        {"Just a flesh wound.", 9},
        {"Ka-ching!", 10},
        {"Frag-o-licious!", 11},
        {"Me red, you dead!", 12},
        {"Look, a jigsaw puzzle!", 13},
        {"Damn, I'm good.", 14},

        // Guard 1
        {"Here's Johnny!", 15},
        {"Lay down, play dead!", 16},
        {"Sucks to be you!", 17},
        {"You are so dead.", 18},
        {"Woohoo!", 19},
        {"Target practice!", 20},
        {"Get a load of this!", 21},
        {"Chump!", 22},

        // Guard 2
        {"Feeble!", 23},
        {"Sit down!", 24},
        {"Owned!", 25},
        {"Have a seat, son!", 26},
        {"Fresh meat!", 27},
        {"Aw yeah!", 28},
        {"Boom!", 29},

        // Enviro Guard 1
        {"Messy.", 30},
        {"Blams!", 31},
        {"Splat!", 32},
        {"Crunch time!", 33},
        {"Eat it!", 34},
        {"Annihilation!", 35},
        {"Banned.", 36},
        {"Catch!", 37},

        // Enviro Guard 2
        {"You lack discipline!", 38},
        {"Lamer!", 39},
        {"Llama!", 40},
        {"Order up!", 41},
        {"Your move, creep!", 42},
        {"What's your name, scumbag?!", 43},
        {"Arr matey!", 44},

        // Riot Guard 1
        {"I make this look good.", 45},
        {"Take off, hoser!", 46},
        {"Get on the bus!", 47},
        {"What's up, fool?!", 48},
        {"Want some more?!", 49},
        {"Give it up!", 50},
        {"Oh, I still love you!", 51},

        // Riot Guard 2
        {"Geeze, what smells?", 52},
        {"Aww, does it hurt?", 53},
        {"Bring it!", 54},
        {"Any time, anywhere!", 55},
        {"Pathetic!", 56},
        {"Sweet!", 57},
        {"Tool!", 58}
    };

    // Lookup the sound ID and play it
    const auto it = sound_map.find(msg);
    if (it != sound_map.end()) {
        const int sound_id = it->second;
        if ((sound_id <= 5 && g_alpine_game_config.play_global_rad_msg_sounds)
            || (sound_id > 5 && g_alpine_game_config.play_team_rad_msg_sounds)
        ) {
            play_local_sound_2d(get_custom_chat_message_sound_id(sound_id, is_taunt), 2, 1.0f);
            // xlog::warn("Playing custom sound {} for radio message {}", sound_id, chat_message);
        }
    }
}

extern void snd_ds_apply_patch();
extern void sound_foley_apply_patches();

void apply_sound_patches()
{
    // Sound loop fix in snd_music_play
    write_mem<u8>(0x00505D07 + 1, 0x00505D5B - (0x00505D07 + 2));

    // Start music even when muted, so raising the volume later picks it up mid-track
    snd_music_play_looping_track_hook.install();
    snd_music_play_oneshot_track_hook.install();

    // Cutscene skip support
    cutscene_play_music_hook.install();
    snd_music_play_cutscene_hook.install();

    // Fix ambient sound volume updating
    AsmWriter(0x00505FD7, 0x00505FFB)
        .mov(asm_regs::eax, *(asm_regs::esp + 0x50 + 4))
        .push(asm_regs::eax)
        .mov(asm_regs::eax, *(asm_regs::esi))
        .push(asm_regs::eax);

    // Change number of sound channels
    //write_mem<u8>(0x005055AB, asm_opcodes::jmp_rel_short); // never free sound instances, uncomment to test
    sound_instances_resize_patch.install();
    auto max_sound_instances = static_cast<i8>(std::size(rf::sound_instances));
    write_mem<i8>(0x005053F5 + 1, max_sound_instances); // snd_init_sound_instances_array
    write_mem<i8>(0x005058D8 + 2, max_sound_instances); // snd_change_3d
    write_mem<i8>(0x0050598A + 2, max_sound_instances); // snd_change
    write_mem<i8>(0x00505A36 + 2, max_sound_instances); // snd_stop_all_paused_sounds
    write_mem<i8>(0x00505A5A + 2, max_sound_instances); // snd_stop
    write_mem<i8>(0x00505C31 + 2, max_sound_instances); // snd_is_playing

    // Improve handling of instance slot allocation in snd_play
    snd_play_hook.install();

    // Use DirectSound 3D for 3D sounds
    snd_play_3d_hook.install();

    // Properly update DirectSound 3D sounds
    snd_change_3d_hook.install();
    snd_update_sounds_hook.install();

    snd_update_hook.install();

    // Defer level-event sound preloads to after level load
    snd_load_hint_defer_hook.install();
    level_read_events_snd_defer_hook.install();

    // Per-level looping sound files
    snd_pc_get_by_name_hook.install();

    // Apply patch for DirectSound specific code
    snd_ds_apply_patch();

    // Apply foley and impact sound set patches
    sound_foley_apply_patches();

    // eax_ks_property_set should not call Release, since it is a weak pointer.
    AsmWriter{0x00527EE0, 0x00527EE4}.nop();

    // Change default volume to 0.5
    write_mem<float>(0x00506192 + 1, 0.5f);

    // Log when sound file cannot be found
    snd_pc_file_exists_hook.install();

    // Do not update sounds array in dedicated server mode
    snd_get_handle_hook.install();

    // Add custom sounds to sounds array
    gamesound_parse_sounds_table_patch.install();

    // Play the fighter's held-fire weapon loop in 3D so it attenuates with distance
    entity_process_post_fighter_fire_loop_injection.install();
}

void register_sound_commands()
{
    level_sounds_cmd.register_cmd();
    master_volume_cmd.register_cmd();
    sound_enabled_cmd.register_cmd();
#ifdef DEBUG
    sound_stress_test_cmd.register_cmd();
#endif
}
