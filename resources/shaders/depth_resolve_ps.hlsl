// Sample 0 of the MSAA depth buffer, or with FARTHEST the farthest sample (reversed-Z), written into the single-sample
// copy the liquid surface pass reads. ps_4_1 only: an unsized Texture2DMS is illegal in ps_4_0. With SINGLE_SAMPLE the
// depth buffer has no other samples.

struct PsInput
{
    float4 pos : SV_POSITION;
    float2 uv : TEXCOORD0;
};

#ifdef SINGLE_SAMPLE
Texture2D<float> depth_tex : register(t0);
#else
Texture2DMS<float> depth_ms : register(t0);
#endif

float main(PsInput input) : SV_Depth
{
#ifdef SINGLE_SAMPLE
    return depth_tex.Load(int3(int2(input.pos.xy), 0));
#else
    float depth = depth_ms.Load(int2(input.pos.xy), 0);
#ifdef FARTHEST
    uint width, height, samples;
    depth_ms.GetDimensions(width, height, samples);
    [loop] for (uint i = 1; i < samples; ++i) {
        depth = min(depth, depth_ms.Load(int2(input.pos.xy), i));
    }
#endif
    return depth;
#endif
}
