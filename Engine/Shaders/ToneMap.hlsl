cbuffer ToneMapConstants : register(b0)
{
    // x = nonzero for diagnostic colors, which must not be averaged at edges
    // (exposure is applied before RGBA16F storage),
    // y = paper-white scale, times the exposure correction of a view that waits for its
    // first light (ExposureHistogram.hlsl),
    // z = post-tone-map saturation, w = post-tone-map contrast.
    float4 ExposureAndOutput;
    // A picked background colour. While exposure is metered the scene holds light only, and its
    // alpha says how much of this colour it covers. Otherwise zero.
    float4 Background;
};

#if GE_SCENE_SAMPLE_COUNT > 1
Texture2DMS<float4> HdrScene : register(t0, space2);
#else
Texture2D HdrScene : register(t0, space2);
#endif
SamplerState HdrSceneSampler : register(s0, space2);

struct VSInput
{
    float3 Position : POSITION;
    float3 Color : COLOR;
    float2 UV : TEXCOORD;
};

struct VSOutput
{
    float4 Position : SV_Position;
    float2 UV : TEXCOORD0;
};

VSOutput VSMain(VSInput input)
{
    VSOutput output;
    output.Position = float4(input.Position.xy, 0.0f, 1.0f);
    output.UV = input.UV;
    return output;
}

// Khronos PBR Neutral tone mapping. It preserves neutral colors and avoids the
// strong hue shifts of independent per-channel compression.
float3 NeutralToneMap(float3 color)
{
    const float startCompression = 0.76f;
    const float desaturation = 0.15f;
    color = min(color, 6.25f);

    float offset = min(color.r, min(color.g, color.b));
    offset = offset < 0.08f ? offset - 6.25f * offset * offset : 0.04f;
    color -= offset;

    const float peak = max(color.r, max(color.g, color.b));
    if (peak < startCompression)
        return color;

    const float distance = 1.0f - startCompression;
    const float newPeak = 1.0f - distance * distance / (peak + distance - startCompression);
    color *= newPeak / peak;
    const float desaturationAmount = 1.0f - 1.0f / (desaturation * (peak - newPeak) + 1.0f);
    return lerp(color, newPeak.xxx, desaturationAmount);
}

float3 LinearToSrgb(float3 color)
{
    const float3 low = color * 12.92f;
    const float3 high = 1.055f * pow(max(color, 0.0f), 1.0f / 2.4f) - 0.055f;
    return lerp(high, low, step(color, 0.0031308f));
}

float3 ApplyPostToneMapGrade(float3 displayLinear)
{
    // Preserve the pre-grading output path exactly for project defaults. The
    // algebraic identity form can still round at float/UNORM boundaries.
    if (ExposureAndOutput.z == 1.0f && ExposureAndOutput.w == 1.0f)
        return displayLinear;

    const float luminance = dot(displayLinear, float3(0.2126f, 0.7152f, 0.0722f));
    const float3 saturated = lerp(luminance.xxx, displayLinear, ExposureAndOutput.z);
    return (saturated - 0.5f) * ExposureAndOutput.w + 0.5f;
}

float3 ToDisplayLinear(float4 hdr)
{
    const float3 displayLinear = saturate(NeutralToneMap(max(hdr.rgb, 0.0f) * ExposureAndOutput.y
        + Background.rgb * (1.0f - saturate(hdr.a))));
    return saturate(ApplyPostToneMapGrade(displayLinear));
}

float4 PSMain(VSOutput input) : SV_Target0
{
#if GE_SCENE_SAMPLE_COUNT > 1
    // Tone map each sample before averaging: averaging HDR first lets one very
    // bright sample decide the whole pixel, which leaves that edge jagged.
    const int2 pixel = int2(input.Position.xy);
    float3 graded = ToDisplayLinear(HdrScene.Load(pixel, 0));
    if (ExposureAndOutput.x == 0.0f)
    {
        [unroll] for (int index = 1; index < GE_SCENE_SAMPLE_COUNT; ++index)
            graded += ToDisplayLinear(HdrScene.Load(pixel, index));
        graded /= (float)GE_SCENE_SAMPLE_COUNT;
    }
#else
    const float3 graded = ToDisplayLinear(
        HdrScene.SampleLevel(HdrSceneSampler, input.UV, 0.0f));
#endif
    return float4(LinearToSrgb(graded), 1.0f);
}
