// The one sky model shared by the sky pass and the lit Scene surfaces. The
// renderer puts this file in front of SkyAtmosphere.hlsl and EditorViewport.hlsl;
// SceneSkyScattering.cpp computes the table and owns the matching CPU evaluation.
#if !defined(GE_SCENE_LIGHT_PAYLOAD)
#define GE_SKY_REGISTER b0
#define GE_SKY_BINDING 0
#elif GE_SCENE_LIGHT_PAYLOAD
#define GE_SKY_REGISTER b1
#define GE_SKY_BINDING 1
#endif

#ifdef GE_SKY_REGISTER
static const uint kSkyElevationCount = 20u;
static const uint kSkyAzimuthCount = 4u;

[[vk::binding(GE_SKY_BINDING, 0)]]
cbuffer SkyAtmosphereConstants : register(GE_SKY_REGISTER)
{
    // x=tan(verticalFov/2), y=aspect, z=pre-exposure, w=camera altitude in metres.
    float4 ProjectionAndExposure;
    // xyz=surface-to-sun direction in view space, w=cos(solar radius).
    float4 SunDirectionAndCosRadius;
    // xyz=world up in view space, w=enabled.
    float4 ViewUpAndEnabled;
    float4 SunRadiance;
    float4 GroundRadiance;
    // xyz=extinction per metre at sea level, w=1/scale height.
    float4 RayleighExtinction;
    float4 MieExtinction;
    // Rayleigh, Mie and multiple scattering for each elevation row and azimuth column.
    float4 SkyTable[240];
};

float3 SkyTableTerm(uint term, uint index, float4 weights)
{
    const uint first = term * kSkyElevationCount * kSkyAzimuthCount + index;
    return SkyTable[first].rgb * weights.x + SkyTable[first + 1u].rgb * weights.y
        + SkyTable[first + kSkyAzimuthCount].rgb * weights.z
        + SkyTable[first + kSkyAzimuthCount + 1u].rgb * weights.w;
}

// Sky radiance at the table row of rowHeight, with the phase angles of viewDirection.
float3 EvaluateSky(float3 viewDirection, float rowHeight)
{
    const float sunHeight = dot(SunDirectionAndCosRadius.xyz, ViewUpAndEnabled.xyz);
    const float viewHeight = clamp(dot(viewDirection, ViewUpAndEnabled.xyz), -1.0f, 1.0f);
    const float toSun = clamp(dot(viewDirection, SunDirectionAndCosRadius.xyz), -1.0f, 1.0f);
    const float across = sqrt(max((1.0f - viewHeight * viewHeight)
        * (1.0f - sunHeight * sunHeight), 0.0f));
    const float azimuth = across > 0.000001f
        ? clamp((toSun - viewHeight * sunHeight) / across, -1.0f, 1.0f) : 0.0f;

    const float2 cell = float2(sqrt(saturate(rowHeight)), 0.5f - 0.5f * azimuth)
        * float2(kSkyElevationCount - 1u, kSkyAzimuthCount - 1u);
    const uint2 base = min(uint2(cell), uint2(kSkyElevationCount - 2u, kSkyAzimuthCount - 2u));
    const float2 f = cell - float2(base);
    const float4 weights = float4((1.0f - f.x) * (1.0f - f.y), (1.0f - f.x) * f.y,
        f.x * (1.0f - f.y), f.x * f.y);
    const uint index = base.x * kSkyAzimuthCount + base.y;

    const float rayleighPhase = 0.0596831037f * (1.0f + toSun * toSun);
    // Cornette-Shanks with an asymmetry of 0.8.
    const float q = 1.64f - 1.6f * toSun;
    const float miePhase = 0.0162772101f * (1.0f + toSun * toSun) / (q * sqrt(q));
    return max(SkyTableTerm(0u, index, weights) * rayleighPhase
        + SkyTableTerm(1u, index, weights) * miePhase
        + SkyTableTerm(2u, index, weights), 0.0f);
}

// How much light survives a straight path that starts at the camera and climbs by rise metres.
float3 SkyTransmittance(float distance, float rise)
{
    const float2 inverseHeight = float2(RayleighExtinction.w, MieExtinction.w);
    const float altitude = ProjectionAndExposure.w;
    const float2 climb = max(rise, -altitude) * inverseHeight;
    const float2 mean = float2(
        abs(climb.x) < 0.001f ? 1.0f - 0.5f * climb.x : (1.0f - exp(-climb.x)) / climb.x,
        abs(climb.y) < 0.001f ? 1.0f - 0.5f * climb.y : (1.0f - exp(-climb.y)) / climb.y);
    const float2 depth = distance * exp(-altitude * inverseHeight) * mean;
    return exp(-(RayleighExtinction.rgb * depth.x + MieExtinction.rgb * depth.y));
}

// Aerial perspective: distance replaces a surface's light with the light of the
// horizon behind it. The air near the ground is uniform enough over visible
// distances that this matches the path-traced reference (SkyScatteringTests.cpp).
// shortcut: assumes a horizontal path, revisit for flight or space cameras.
float3 ApplySkyHaze(float3 radiance, float3 viewDirection, float distance)
{
    if (ViewUpAndEnabled.w != 1.0f)
        return radiance;
    const float3 transmittance = SkyTransmittance(distance,
        distance * dot(viewDirection, ViewUpAndEnabled.xyz));
    return lerp(EvaluateSky(viewDirection, 0.0f), radiance, transmittance);
}
#endif
