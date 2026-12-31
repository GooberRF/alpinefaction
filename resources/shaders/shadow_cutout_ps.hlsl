// Depth of a surface with holes: the texture's alpha decides what casts a shadow

struct VsOutput
{
    float4 pos : SV_POSITION;
    float2 uv0 : TEXCOORD0;
};

cbuffer TextureScaleBuffer : register(b2)
{
    float2 tex0_uv_scale;
    float2 ghost;
    float3 detail;
    float tex0_self_illumination;
    float2 tex0_uv_offset;
    float tex0_alpha_test;
};

Texture2D tex0 : register(t0);
SamplerState samp0 : register(s0);

static const float cutout_alpha = 0.5f;

void main(VsOutput input)
{
    float alpha = tex0.Sample(samp0, (input.uv0 + tex0_uv_offset) * tex0_uv_scale).a;
    clip(alpha - (tex0_alpha_test > 0.0f ? tex0_alpha_test : cutout_alpha));
}
