// The liquid rooms around the camera, and how much of a ray lies in them. Define LIQUID_BUFFER_SLOT before including it.

// Which part of a liquid room's box is the room itself. Layout owned by gr_d3d11_liquid_mask.h.
struct LiquidMaskRegion
{
    float3 origin;       float inv_cell;
    float3 dims;         float enabled;
    float3 atlas_offset; float _pad0;
    float3 atlas_scale;  float _pad1;
};

#define MAX_LIQUID_VOLUMES 16

// One liquid room. The box arrives pre-expanded and already capped at the surface plane.
struct LiquidVolume
{
    float3 bbox_min; float _pad0;
    float3 bbox_max; float _pad1;
    LiquidMaskRegion mask;
};

cbuffer LiquidBuffer : register(LIQUID_BUFFER_SLOT)
{
    float3 liq_eye_pos;        float liq_mode;         // 0 disables the block; nonzero is not inspected
    float3 liq_cam_right;      float liq_proj_sx;
    float3 liq_cam_up;         float liq_proj_sy;
    float3 liq_cam_forward;    float liq_viewport_w;
    float  liq_viewport_h;     float liq_surface_y;
    float  liq_visibility;     float liq_eye_under;
    float3 liq_color;          float liq_viewport_x;
    float3 liq_over_fog_color; float liq_over_fog_far;
    float4 liq_params;         // sigma_k, absorb_hi, absorb_lo, depth_darken
    float  liq_far_clip;       float liq_num_volumes;  // far plane the fade targets, volume count
    float  liq_dark_surface_y; float liq_viewport_y;   // blended surface, depth darkening only
    LiquidVolume liq_volumes[MAX_LIQUID_VOLUMES];
    float  liq_depth_sz;       float liq_depth_tz;     // view z = tz / (device depth - sz)
    float  liq_depth_mode;     float liq_over_fog_near; // 0 none, 1 Texture2D; level fog start
};

Texture3D<float2> liquid_mask_tex : register(t35);
SamplerState     liquid_mask_samp : register(s9);

// x: how much of the liquid room is at p, y: cells around p's over which that stays the same
float2 liquid_mask_at(LiquidMaskRegion m, float3 p)
{
    float3 tc = (p - m.origin) * m.inv_cell;
    if (any(tc < 0.0f) || any(tc > m.dims)) {
        return float2(1.0f, 0.0f);
    }
    tc = clamp(tc, 0.5f, m.dims - 0.5f);
    return liquid_mask_tex.SampleLevel(liquid_mask_samp, (tc + m.atlas_offset) * m.atlas_scale, 0.0f)
        * float2(1.0f, 255.0f);
}

// How much of the ray between t0 and t1 lies in the room rather than only in its box
float liquid_mask_length(LiquidMaskRegion m, float3 origin, float3 dir, float3 inv_dir, float t0, float t1,
                         float jitter)
{
    float len = max(t1 - t0, 0.0f);
    [branch] if (m.enabled > 0.5f && len > 0.0f) {
        float3 d0 = (m.origin - origin) * inv_dir;
        float3 d1 = (m.origin + m.dims / m.inv_cell - origin) * inv_dir;
        float3 lo = min(d0, d1);
        float3 hi = max(d0, d1);
        float a = max(max(lo.x, lo.y), max(lo.z, t0));
        float b = min(min(hi.x, hi.y), min(hi.z, t1));
        float span = b - a;
        [branch] if (span > 0.0f) {
            float3 abs_dir = abs(dir);
            float cells_per_unit = max(abs_dir.x, max(abs_dir.y, abs_dir.z)) * m.inv_cell;
            float t = a;
            float inside_len = 0.0f;
            // Even steps over what is left of the span, except that one goes on for as far as the mask stays the same
            [loop] for (float steps = clamp(ceil(span * m.inv_cell), 1.0f, 16.0f); steps > 0.5f && t < b; steps -= 1.0f) {
                float even_step = (b - t) / steps;
                float t_sample = t + even_step * jitter;
                float2 s = liquid_mask_at(m, origin + dir * t_sample);
                // Less the cells filtering reaches, both of the mask at the far end and of the count itself
                float t_same = t_sample + (s.y - 2.5f) / cells_per_unit;
                float t_next = min(max(t + even_step, t_same), b);
                // Half-inside cells border another room and carry no fog
                inside_len += saturate(s.x * 2.0f - 1.0f) * (t_next - t);
                t = t_next;
            }
            len -= span - inside_len;
        }
    }
    return len;
}

// How much of the ray lies in the liquid rooms between t_from and t_to. `end`: where the last of it ends.
float liquid_length(float3 dir, float3 inv_dir, float t_from, float t_to, float jitter, out float end)
{
    float len = 0.0f;
    end = 0.0f;
    float lowest_y = liq_eye_pos.y + min(dir.y * t_from, dir.y * t_to);
    int vol_count = min((int)liq_num_volumes, MAX_LIQUID_VOLUMES);
    for (int i = 0; i < vol_count; ++i) {
        // First, as most rays end above most of the liquid
        [branch] if (lowest_y < liq_volumes[i].bbox_max.y) {
            float3 t0 = (liq_volumes[i].bbox_min - liq_eye_pos) * inv_dir;
            float3 t1 = (liq_volumes[i].bbox_max - liq_eye_pos) * inv_dir;
            float3 tmin_v = min(t0, t1);
            float3 tmax_v = max(t0, t1);
            float t_enter = max(max(tmin_v.x, tmin_v.y), max(tmin_v.z, t_from));
            float t_exit = min(min(tmax_v.x, tmax_v.y), min(tmax_v.z, t_to));
            [branch] if (t_enter < t_exit) {
                float vol_len = liquid_mask_length(liq_volumes[i].mask, liq_eye_pos, dir, inv_dir, t_enter, t_exit,
                                                   jitter);
                len += vol_len;
                end = max(end, vol_len > 0.0f ? t_exit : 0.0f);
            }
        }
    }
    return len;
}

float3 liquid_inverse_dir(float3 dir)
{
    float3 dir_sign = step(float3(0, 0, 0), dir) * 2.0f - 1.0f;
    return 1.0f / (dir_sign * max(abs(dir), float3(1e-8f, 1e-8f, 1e-8f)));
}
