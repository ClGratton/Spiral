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

float4 StorePreExposedSky(float3 radiance)
{
    const float preExposure = ProjectionAndExposure.z;
    if (!all(isfinite(radiance)) || !isfinite(preExposure)
        || !(preExposure > 0.0f))
        return float4(4.0f, 0.0f, 4.0f, 1.0f);
    const float maximumInput = 65504.0f / preExposure;
    if (!isfinite(maximumInput) || !(maximumInput > 0.0f))
        return float4(4.0f, 0.0f, 4.0f, 1.0f);
    return float4(min(max(radiance, 0.0f), maximumInput.xxx)
        * preExposure, 1.0f);
}

float4 PSMain(VSOutput input) : SV_Target0
{
    if (ViewUpAndEnabled.w != 1.0f
        || !all(isfinite(ProjectionAndExposure))
        || !all(isfinite(SunDirectionAndCosRadius))
        || !all(isfinite(ViewUpAndEnabled))
        || !all(isfinite(SunRadiance))
        || !all(isfinite(GroundRadiance))
        || !(ProjectionAndExposure.x > 0.0f)
        || !(ProjectionAndExposure.y > 0.0f))
        return float4(4.0f, 0.0f, 4.0f, 1.0f);

    const float2 ndc = float2(input.UV.x * 2.0f - 1.0f,
        1.0f - input.UV.y * 2.0f);
    const float3 viewDirection = normalize(float3(
        ndc.x * ProjectionAndExposure.y * ProjectionAndExposure.x,
        ndc.y * ProjectionAndExposure.x, 1.0f));
    const float height = dot(viewDirection, ViewUpAndEnabled.xyz);
    // The ground is the plane at altitude zero, so its haze reaches the
    // horizon's colour exactly where the sky starts.
    float3 radiance = height >= 0.0f ? EvaluateSky(viewDirection, height)
        : ApplySkyHaze(GroundRadiance.rgb, viewDirection,
            min(ProjectionAndExposure.w / -height, 10000000.0f));
    if (height > 0.0f
        && dot(viewDirection, SunDirectionAndCosRadius.xyz)
            >= SunDirectionAndCosRadius.w)
        radiance += SunRadiance.rgb;
    return StorePreExposedSky(radiance);
}
