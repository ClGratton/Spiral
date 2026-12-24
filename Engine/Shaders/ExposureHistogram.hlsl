// Histogram of the stored (pre-exposed) scene luminance, read back without a wait.
// SceneExposure.cpp owns the layout and turns it into an exposure value.
#if GE_SCENE_SAMPLE_COUNT > 1
Texture2DMS<float4> HdrScene : register(t0);
#else
Texture2D<float4> HdrScene : register(t0);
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
        // Alpha is the share of the pixel that is light: zero for a background that is a picked
        // colour, and in front of it only what a see-through surface itself adds counts.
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
