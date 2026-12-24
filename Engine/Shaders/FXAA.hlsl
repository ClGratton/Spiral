// Fast approximate antialiasing (after T. Lottes, FXAA 3.11) on sRGB-encoded color.
// This is an engine implementation of the published method, not NVIDIA's source.
[[vk::image_format("rgba8")]] RWTexture2D<unorm float4> OutputColor : register(u0);
Texture2D<float4> SourceColor : register(t0);

static const float kMinimumContrast = 0.0312f;
static const float kRelativeContrast = 0.125f;
static const float kSubpixelAmount = 0.75f;
static const int kSearchSteps = 12;
static const int kSearchStride[kSearchSteps] = { 1, 1, 1, 1, 1, 1, 1, 1, 2, 2, 4, 8 };

float3 LoadColor(int2 pixel)
{
    int2 size;
    SourceColor.GetDimensions(size.x, size.y);
    return SourceColor.Load(int3(clamp(pixel, int2(0, 0), size - 1), 0)).rgb;
}

float Luma(int2 pixel)
{
    return dot(LoadColor(pixel), float3(0.299f, 0.587f, 0.114f));
}

float3 Filter(int2 pixel)
{
    const float3 center = LoadColor(pixel);
    const float m = dot(center, float3(0.299f, 0.587f, 0.114f));
    const float n = Luma(pixel + int2(0, -1));
    const float s = Luma(pixel + int2(0, 1));
    const float w = Luma(pixel + int2(-1, 0));
    const float e = Luma(pixel + int2(1, 0));
    const float highest = max(m, max(max(n, s), max(w, e)));
    const float range = highest - min(m, min(min(n, s), min(w, e)));
    if (range < max(kMinimumContrast, highest * kRelativeContrast))
        return center;

    const float nw = Luma(pixel + int2(-1, -1));
    const float ne = Luma(pixel + int2(1, -1));
    const float sw = Luma(pixel + int2(-1, 1));
    const float se = Luma(pixel + int2(1, 1));
    const float average = (2.0f * (n + s + w + e) + nw + ne + sw + se) / 12.0f;
    const float subpixel = smoothstep(0.0f, 1.0f, saturate(abs(average - m) / range));

    const float horizontalEdge = abs(nw + sw - 2.0f * w) + 2.0f * abs(n + s - 2.0f * m) + abs(ne + se - 2.0f * e);
    const float verticalEdge = abs(nw + ne - 2.0f * n) + 2.0f * abs(w + e - 2.0f * m) + abs(sw + se - 2.0f * s);
    const bool horizontal = horizontalEdge >= verticalEdge;
    const float before = horizontal ? n : w;
    const float after = horizontal ? s : e;
    const bool towardBefore = abs(before - m) >= abs(after - m);
    const int2 across = (horizontal ? int2(0, 1) : int2(1, 0)) * (towardBefore ? -1 : 1);
    const int2 along = horizontal ? int2(1, 0) : int2(0, 1);
    const float edgeLuma = 0.5f * (m + (towardBefore ? before : after));
    const float endContrast = 0.25f * max(abs(before - m), abs(after - m));

    // Walk both ways along the pixel boundary until its luma leaves the edge.
    int2 distance = int2(0, 0);
    float2 endDelta = 0.0f;
    for (int side = 0; side < 2; ++side)
    {
        for (int index = 0; index < kSearchSteps; ++index)
        {
            distance[side] += kSearchStride[index];
            const int2 position = pixel + along * (side == 0 ? -distance[side] : distance[side]);
            endDelta[side] = 0.5f * (Luma(position) + Luma(position + across)) - edgeLuma;
            if (abs(endDelta[side]) >= endContrast)
                break;
        }
    }
    const int nearest = distance.x < distance.y ? 0 : 1;
    const bool crosses = (endDelta[nearest] < 0.0f) != (m - edgeLuma < 0.0f);
    const float edgeOffset = crosses
        ? 0.5f - (float)distance[nearest] / (float)(distance.x + distance.y) : 0.0f;
    return lerp(center, LoadColor(pixel + across),
        max(edgeOffset, subpixel * subpixel * kSubpixelAmount));
}

[numthreads(8, 8, 1)]
void FilterCS(uint3 pixel : SV_DispatchThreadID)
{
    OutputColor[pixel.xy] = float4(Filter(int2(pixel.xy)), 1.0f);
}
