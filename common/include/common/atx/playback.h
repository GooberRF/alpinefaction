#pragma once

// How an ATX's frames advance, shared by the game and the level editor's preview

#include <algorithm>
#include <random>

#include <common/atx/spec.h>

struct AtxPlayback
{
    AtxSpec::AnimationMode animation_mode = AtxSpec::AnimationMode::Static;
    int current_frame = 0;
    int direction = 1; // ping-pong only: +1 or -1
    bool playing = false;
    float time_in_frame_s = 0.0f;

    template<typename Rng>
    void start(const AtxSpec::Header& header, int num_frames, Rng& rng)
    {
        animation_mode = header.animation_mode;
        playing = animation_mode != AtxSpec::AnimationMode::Static && header.initially_on;
        current_frame = 0;
        if (header.random_start && animation_mode != AtxSpec::AnimationMode::PlayOnce) {
            current_frame = std::uniform_int_distribution<int>{0, num_frames - 1}(rng);
        }
        const bool starts_at_end = num_frames > 1 && current_frame == num_frames - 1;
        direction = starts_at_end ? -1 : 1;
        time_in_frame_s = 0.0f;
    }

    // Whether advance can change the frame
    bool animating(int num_frames) const
    {
        return playing && animation_mode != AtxSpec::AnimationMode::Static && num_frames > 1;
    }

    // True when the frame changed. `frame_time_ms(i)` is how long frame i shows.
    template<typename FrameTime, typename Rng>
    bool advance(float dt_s, int num_frames, FrameTime&& frame_time_ms, Rng& rng)
    {
        if (!animating(num_frames)) {
            return false;
        }
        const int n = num_frames;
        const int prev = current_frame;
        time_in_frame_s += dt_s;

        float ft_s = frame_time_ms(current_frame) / 1000.0f;
        if (ft_s <= 0.0f) {
            return false;
        }

        // Cap inner-loop iterations to two full cycles. After a long stall (level transition,
        // alt-tab) `dt_s` could be huge, and a tight `frame_time_ms` would otherwise loop
        // thousands of times here. 2n advances is enough to land on the right frame for any
        // mode (Loop wraps once, PingPong needs at most 2*(n-1) to return to phase).
        // If we hit the cap, drop the leftover accumulated time so we don't carry the deficit.
        const int max_advances = std::max(2, n * 2);
        int advances = 0;
        while (playing && time_in_frame_s >= ft_s) {
            if (advances++ >= max_advances) {
                time_in_frame_s = 0.0f;
                break;
            }
            time_in_frame_s -= ft_s;
            step(n, rng);
            ft_s = frame_time_ms(current_frame) / 1000.0f;
            if (ft_s <= 0.0f) {
                break;
            }
        }
        return current_frame != prev;
    }

private:
    template<typename Rng>
    void step(int n, Rng& rng)
    {
        switch (animation_mode) {
            case AtxSpec::AnimationMode::Loop:
                current_frame = (current_frame + 1) % n;
                break;
            case AtxSpec::AnimationMode::PingPong:
                current_frame += direction;
                if (current_frame >= n - 1) {
                    current_frame = n - 1;
                    direction = -1;
                }
                else if (current_frame <= 0) {
                    current_frame = 0;
                    direction = 1;
                }
                break;
            case AtxSpec::AnimationMode::PlayOnce:
                if (current_frame < n - 1) {
                    ++current_frame;
                }
                else {
                    // Reached and held the last frame; stop the per-frame timer.
                    playing = false;
                    time_in_frame_s = 0.0f;
                }
                break;
            case AtxSpec::AnimationMode::Random: {
                const int pick = std::uniform_int_distribution<int>{0, n - 2}(rng);
                current_frame = pick < current_frame ? pick : pick + 1;
                break;
            }
            case AtxSpec::AnimationMode::Static:
                break;
        }
    }
};
