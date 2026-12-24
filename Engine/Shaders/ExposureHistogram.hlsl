// Histogram of the stored (pre-exposed) scene luminance, read back without a wait.
// SceneExposure.cpp owns the layout and turns it into an exposure value.
#if !GE_EXPOSURE_FIRST_LIGHT
#if GE_SCENE_SAMPLE_COUNT > 1
Texture2DMS<float4> HdrScene : register(t0);
#else
Texture2D<float4> HdrScene : register(t0);
#endif
#endif
RWStructuredBuffer<uint> Histogram : register(u0);

static const uint kBins = 256;
static const uint kBlack = kBins;
static const uint kSlots = kBins + 1;
static const float kMinimumLog2 = -24.0f;
static const float kBinsPerStop = 6.4f;
// Each pixel is shared between its two nearest bins, so the mean does not step
// when the exposure moves the image across bin edges.
static const float kWeight = 32.0f;

#if GE_EXPOSURE_FIRST_LIGHT
// A view that has shown no light yet: when light appears, the frame that shows it must be
// right, and the CPU learns of it only later. This sets the tone mapper's scale in the same
// frame, by the rule of MeterSceneExposure.
// [0], [1] = the constants of ToneMap.hlsl; y of the first is written here.
// [2] = the EV100 the frame is stored with, the EV100 that shows it while it is black,
//       and the lowest and highest metered EV100.
// [3] = compensation; w is the EV100 the frame is shown with, written here.
RWStructuredBuffer<float4> FirstLight : register(u1);
static const float kBlackLog2Luminance = -10.0f;
static const float kMinimumLitFraction = 0.001f;
static const float kLowFraction = 0.10f;
static const float kHighFraction = 0.90f;
static const float kMiddleGrey = 0.18f;

float SceneLog2(uint bin)
{
    return kMinimumLog2 + bin / kBinsPerStop + FirstLight[2].x;
}

[numthreads(1, 1, 1)]
void FirstLightCS()
{
    float lit = 0.0f;
    float black = Histogram[kBlack];
    uint bin;
    for (bin = 0; bin < kBins; ++bin)
    {
        if (SceneLog2(bin) < kBlackLog2Luminance)
            black += Histogram[bin];
        else
            lit += Histogram[bin];
    }
    float shown = FirstLight[2].y;
    if (lit > 0.0f && lit >= (lit + black) * kMinimumLitFraction)
    {
        float below = 0.0f;
        float sum = 0.0f;
        for (bin = 0; bin < kBins; ++bin)
        {
            if (SceneLog2(bin) < kBlackLog2Luminance)
                continue;
            const float above = below + Histogram[bin];
            sum += max(min(above, lit * kHighFraction) - max(below, lit * kLowFraction), 0.0f) * SceneLog2(bin);
            below = above;
        }
        const float metered = sum / (lit * (kHighFraction - kLowFraction)) - log2(kMiddleGrey);
        shown = clamp(clamp(metered, FirstLight[2].z, FirstLight[2].w) - FirstLight[3].x,
            FirstLight[3].y, FirstLight[3].z);
    }
    FirstLight[0].y = exp2(FirstLight[2].x - shown);
    FirstLight[3].w = shown;
}
#else

groupshared uint GroupHistogram[kSlots];

[numthreads(kSlots, 1, 1)]
void ResetCS(uint3 id : SV_DispatchThreadID)
{
    Histogram[id.x] = 0;
}

// Reads one pixel in four: every other column and row.
[numthreads(16, 16, 1)]
void MeterCS(uint3 id : SV_DispatchThreadID, uint index : SV_GroupIndex)
{
    GroupHistogram[index] = 0;
    if (index == 0)
        GroupHistogram[kBlack] = 0;
    GroupMemoryBarrierWithGroupSync();

    uint2 size;
#if GE_SCENE_SAMPLE_COUNT > 1
    uint samples;
    HdrScene.GetDimensions(size.x, size.y, samples);
#else
    HdrScene.GetDimensions(size.x, size.y);
#endif
    const uint2 pixel = id.xy * 2;
    if (all(pixel < size))
    {
#if GE_SCENE_SAMPLE_COUNT > 1
        const float4 stored = HdrScene.Load(int2(pixel), 0);
#else
        const float4 stored = HdrScene.Load(int3(pixel, 0));
#endif
        const float luminance = dot(stored.rgb, float3(0.2126f, 0.7152f, 0.0722f));
        // Alpha zero marks a background that is a picked colour, not light. In front of one, a
        // see-through surface counts for its own share of the pixel.
        const uint weight = (uint)round(saturate(stored.a) * kWeight);
        if (stored.a > 0.0f && isfinite(luminance))
        {
            const float position = luminance > 0.0f
                ? (log2(luminance) - kMinimumLog2) * kBinsPerStop : -1.0f;
            if (position < 0.0f)
                InterlockedAdd(GroupHistogram[kBlack], weight);
            else
            {
                const float bounded = min(position, kBins - 1.0f);
                const uint low = (uint)bounded;
                const uint high = min(low + 1, kBins - 1);
                const uint highWeight = (uint)round((bounded - low) * weight);
                InterlockedAdd(GroupHistogram[low], weight - highWeight);
                InterlockedAdd(GroupHistogram[high], highWeight);
            }
        }
    }
    GroupMemoryBarrierWithGroupSync();

    uint count = GroupHistogram[index];
    if (count != 0)
        InterlockedAdd(Histogram[index], count);
    count = GroupHistogram[kBlack];
    if (index == 0 && count != 0)
        InterlockedAdd(Histogram[kBlack], count);
}
#endif
