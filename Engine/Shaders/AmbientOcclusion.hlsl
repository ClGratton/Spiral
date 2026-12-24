// Spatial ground-truth style ambient occlusion (Jimenez et al. 2016, "Practical Realtime Strategies
// for Accurate Indirect Occlusion"). GE_AMBIENT_OCCLUSION_PASS selects the step: 0 writes the depth and
// normal of the nearest surface, 1 integrates the horizons, 2 averages the 4x4 sampling pattern away.
#ifndef GE_AMBIENT_OCCLUSION_PASS
#define GE_AMBIENT_OCCLUSION_PASS 0
#endif

// The integral keeps two pixels around the image, so the 5x5 average is complete at the border.
static const int OcclusionBorder = 3;

#if GE_AMBIENT_OCCLUSION_PASS == 0

// The surface constants of EditorViewport.hlsl.
cbuffer ViewportConstants : register(b0)
{
    row_major float4x4 ViewProjection;
    row_major float4x4 NormalTransform;
    float4 BaseColorAndAlphaCutoff;
    float4 EmissiveAndStrength;
    float4 SurfaceFactors;
    float4 CallistoFactors;
    uint4 TextureIndices0;
    uint4 TextureIndices1;
    uint4 TextureState;
    uint4 MaterialState;
    row_major float4x4 ModelView;
    row_major float4x4 NormalViewTransform;
    row_major float4x4 ShadowViewProjection;
    float4 ShadowParameters;
    uint4 ShadowState;
    float4 SkyIrradianceUpper;
    float4 SkyIrradianceLower;
};

Texture2D ReadOnlyTextures[GE_READ_ONLY_TEXTURE_CAPACITY] : register(t0, space1);
SamplerState ReadOnlySamplers[GE_READ_ONLY_TEXTURE_CAPACITY] : register(s0, space1);

// SceneAmbientOcclusionPass draws into a viewport larger by the inverse of this.
static const float ViewScale = 0.8f;

struct VSInput
{
    float3 Position : POSITION;
    float3 Normal : NORMAL;
    float3 Color : COLOR;
    float2 UV : TEXCOORD;
    float4 Tangent : TANGENT;
};

struct VSOutput
{
    float4 Position : SV_Position;
    float2 UV : TEXCOORD0;
    float3 ViewPosition : TEXCOORD1;
};

VSOutput VSMain(VSInput input)
{
    VSOutput output;
    output.Position = mul(float4(input.Position, 1.0f), ViewProjection);
    output.Position.xy *= ViewScale;
    output.UV = input.UV;
    output.ViewPosition = mul(float4(input.Position, 1.0f), ModelView).xyz;
    return output;
}

// Octahedral, 12 bits an axis, as a whole number a float holds exactly. Zero means no surface.
// The scale is even, so that floors and walls along the axes come back exact.
float PackNormal(float3 n)
{
    float2 e = n.xy / (abs(n.x) + abs(n.y) + abs(n.z));
    if (n.z < 0.0f)
        e = (1.0f - abs(e.yx)) * float2(e.x >= 0.0f ? 1.0f : -1.0f, e.y >= 0.0f ? 1.0f : -1.0f);
    const float2 q = round(saturate(e * 0.5f + 0.5f) * 4094.0f);
    return 1.0f + q.x + q.y * 4096.0f;
}

float2 PSMain(VSOutput input) : SV_Target0
{
    // The real triangle, not its interpolated normal: a flat floor must not shade itself.
    float3 normal = cross(ddx(input.ViewPosition), ddy(input.ViewPosition));
    const float size = dot(normal, normal);
    normal = size > 0.0f ? normal / sqrt(size) : -normalize(input.ViewPosition);
    if (dot(normal, input.ViewPosition) > 0.0f)
        normal = -normal;
    // Transparent surfaces neither receive nor cast.
    if (TextureState.z == 2u)
        clip(-1.0f);
    if (TextureState.z == 1u)
    {
        float alpha = 1.0f;
        if ((TextureState.x & (1u << 0u)) != 0u)
            alpha *= ReadOnlyTextures[TextureIndices0.x].Sample(ReadOnlySamplers[TextureIndices0.x], input.UV).a;
        if ((TextureState.x & (1u << 4u)) != 0u)
            alpha *= ReadOnlyTextures[TextureIndices1.x].Sample(ReadOnlySamplers[TextureIndices1.x], input.UV).x;
        clip(saturate(alpha) - BaseColorAndAlphaCutoff.a);
    }
    return float2(input.ViewPosition.z, PackNormal(normal));
}

#else

cbuffer AmbientOcclusionConstants : register(b0)
{
    // Projection scale x and y, image width and height.
    float4 ProjectionAndExtent;
    // Radius in world units, strength, and the guard band's width and height in pixels.
    float4 RadiusStrengthAndGuard;
    // Slices, samples a side.
    uint4 Samples;
};

SamplerState SourceSampler : register(s0, space2);

struct VSOutput
{
    float4 Position : SV_Position;
};

VSOutput VSMain(float3 position : POSITION)
{
    VSOutput output;
    output.Position = float4(position, 1.0f);
    return output;
}

float3 UnpackNormal(float packed)
{
    const float value = packed - 1.0f;
    const float y = floor(value / 4096.0f);
    const float2 e = float2(value - y * 4096.0f, y) / 4094.0f * 2.0f - 1.0f;
    float3 n = float3(e, 1.0f - abs(e.x) - abs(e.y));
    if (n.z < 0.0f)
        n.xy = (1.0f - abs(n.yx)) * float2(n.x >= 0.0f ? 1.0f : -1.0f, n.y >= 0.0f ? 1.0f : -1.0f);
    return normalize(n);
}

// `pixel` counts from the image's own corner, so the guard band is negative.
float3 ViewPositionAt(int2 pixel, float viewZ)
{
    const float2 uv = (float2(pixel) + 0.5f) / ProjectionAndExtent.zw;
    return float3(float2(uv.x * 2.0f - 1.0f, 1.0f - uv.y * 2.0f) / ProjectionAndExtent.xy, 1.0f) * viewZ;
}

#if GE_AMBIENT_OCCLUSION_PASS == 1

Texture2D<float2> GeometryTexture : register(t0, space2);

static const float Pi = 3.14159265359f;

// Cosine-weighted share of a slice between the view direction and the angle `h`.
float SliceArc(float h, float n, float cosN, float sinN)
{
    return 0.25f * (cosN + 2.0f * h * sinN - cos(2.0f * h - n));
}

// How much something this far away still counts: all of it nearby, none from the radius on.
float Nearness(float distance, float radius)
{
    return saturate((radius - distance) / (0.615f * radius));
}

float2 PSMain(VSOutput input) : SV_Target0
{
    const int2 pixel = int2(input.Position.xy) - OcclusionBorder;
    const int2 guard = int2(RadiusStrengthAndGuard.zw);
    const int2 last = int2(ProjectionAndExtent.zw) + guard;
    const float2 centre = GeometryTexture.Load(int3(pixel + guard, 0));
    if (centre.y == 0.0f)
        return float2(1.0f, 0.0f);
    const float3 P = ViewPositionAt(pixel, centre.x);
    const float3 V = normalize(-P);
    const float3 N = UnpackNormal(centre.y);
    const float radius = RadiusStrengthAndGuard.x;
    const float2 radiusPixels = 0.5f * ProjectionAndExtent.xy * ProjectionAndExtent.zw * radius / centre.x;
    const float reach = min(radiusPixels.x, radiusPixels.y);
    // A radius inside one pixel says nothing about the surroundings.
    if (reach <= 1.0f)
        return float2(1.0f, centre.x);
    // Every 4x4 block holds sixteen directions and four distances, which the 5x5 average combines.
    const float turn = (float)((((pixel.x + pixel.y) & 3) << 2) + (pixel.x & 3)) / 16.0f;
    const float shift = ((float)((pixel.y - pixel.x) & 3) + 0.5f) / 4.0f;
    float visible = 0.0f;
    float open = 0.0f;
    [loop] for (uint slice = 0u; slice < Samples.x; ++slice)
    {
        const float angle = ((float)slice + turn) * Pi / (float)Samples.x;
        const float3 direction = float3(cos(angle), sin(angle), 0.0f);
        const float3 along = direction - dot(direction, V) * V;
        const float3 axis = normalize(cross(direction, V));
        const float3 projected = N - axis * dot(N, axis);
        const float projectedLength = length(projected);
        // Edge-on to the surface: a sliver of the light, and no sample falls in it reliably.
        if (projectedLength < 0.05f)
            continue;
        // Moves a point into the slice along the surface, so its height above the surface stays.
        const float3 sideways = (axis - N * dot(N, axis)) / (projectedLength * projectedLength);
        const float cosN = clamp(dot(projected, V) / projectedLength, -1.0f, 1.0f);
        const float n = (dot(along, projected) < 0.0f ? -1.0f : 1.0f) * acos(cosN);
        const float sinN = sin(n);
        float2 horizonCos = float2(-sinN, sinN);
        float2 arc = float2(SliceArc(n + 0.5f * Pi, n, cosN, sinN), SliceArc(n - 0.5f * Pi, n, cosN, sinN));
        const float unblocked = arc.x + arc.y;
        float blocked = 0.0f;
        float3 before[2] = { float3(0.0f, 0.0f, 0.0f), float3(0.0f, 0.0f, 0.0f) };
        [loop] for (uint step = 0u; step < Samples.y; ++step)
        {
            const float t = ((float)step + shift) / (float)Samples.y;
            // Denser near the point; never the point's own pixel.
            const float2 offset = float2(direction.x, -direction.y) * (radiusPixels * t * t + 1.3f);
            [unroll] for (int side = 0; side < 2; ++side)
            {
                const int2 at = pixel + int2(round(side == 0 ? offset : -offset));
                if (any(at < -guard) || any(at >= last))
                    continue;
                const float2 found = GeometryTexture.Load(int3(at + guard, 0));
                if (found.y == 0.0f)
                    continue;
                const float3 delta = ViewPositionAt(at, found.x) - P;
                // The nearest pixel is seldom exactly in the slice, and what is left of it
                // there may be too short to have a direction, or point the other way.
                const float3 within = delta - sideways * dot(delta, axis);
                if (dot(within, along) * (side == 0 ? 1.0f : -1.0f) <= 0.25f * abs(dot(delta, along)))
                    continue;
                const float near = Nearness(length(delta), radius);
                // Between two samples the surface goes on, unless a gap in depth separates them, so
                // what lies between is hidden at a distance between theirs.
                const float hides = lerp(near, 0.5f * (near + Nearness(length(before[side]), radius)),
                    Nearness(length(delta - before[side]), radius));
                before[side] = delta;
                const float horizon = dot(within, V) / max(length(within), 1.0e-6f);
                // Interpolated positions on a large flat triangle are off by a fraction of a degree.
                if (horizon <= horizonCos[side] + 0.004f)
                    continue;
                // The directions this sample newly hides end at its distance, so each part of the
                // slice fades with the distance of what blocks it, as a traced ray does. Nothing
                // beyond the radius darkens anything.
                const float angleHere = acos(min(horizon, 1.0f));
                const float next = SliceArc(side == 0 ? angleHere : -angleHere, n, cosN, sinN);
                blocked += hides * (arc[side] - next);
                arc[side] = next;
                horizonCos[side] = horizon;
            }
        }
        visible += projectedLength * (unblocked - blocked);
        open += projectedLength * unblocked;
    }
    const float visibility = open > 0.0f ? saturate(visible / open) : 1.0f;
    return float2(lerp(1.0f, visibility, saturate((reach - 1.0f) / 3.0f)), centre.x);
}

#else

Texture2D<float2> OcclusionTexture : register(t0, space2);
Texture2D<float2> GeometryTexture : register(t1, space2);

float2 PSMain(VSOutput input) : SV_Target0
{
    const int2 pixel = int2(input.Position.xy);
    const int2 guard = int2(RadiusStrengthAndGuard.zw);
    const float2 centre = GeometryTexture.Load(int3(pixel + guard, 0));
    if (centre.y == 0.0f)
        return float2(1.0f, 0.0f);
    const float3 P = ViewPositionAt(pixel, centre.x);
    const float3 N = UnpackNormal(centre.y);
    const float pixelSize = 2.0f * centre.x / (ProjectionAndExtent.y * ProjectionAndExtent.w);
    float sum = 0.0f;
    float weights = 0.0f;
    [loop] for (int y = -3; y <= 3; ++y)
    {
        [loop] for (int x = -3; x <= 3; ++x)
        {
            const int2 at = pixel + int2(x, y);
            const float2 geometry = GeometryTexture.Load(int3(at + guard, 0));
            if (geometry.y == 0.0f)
                continue;
            // A tent four pixels wide gives every place in the 4x4 pattern the same share.
            float weight = (float)((4 - abs(x)) * (4 - abs(y)));
            weight *= saturate(2.0f - abs(dot(N, ViewPositionAt(at, geometry.x) - P)) / pixelSize);
            weight *= saturate((dot(N, UnpackNormal(geometry.y)) - 0.5f) * 4.0f);
            sum += weight * OcclusionTexture.Load(int3(at + OcclusionBorder, 0)).x;
            weights += weight;
        }
    }
    return float2(pow(saturate(sum / weights), RadiusStrengthAndGuard.y), centre.x);
}

#endif
#endif
