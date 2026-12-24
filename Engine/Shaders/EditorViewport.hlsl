// Slang numbers SPIR-V buffers by declaration, so the slot next to the sky constants is explicit.
[[vk::binding(0, 0)]]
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

#ifndef GE_READ_ONLY_TEXTURE_CAPACITY
#define GE_READ_ONLY_TEXTURE_CAPACITY 4096
#endif

Texture2D ReadOnlyTextures[GE_READ_ONLY_TEXTURE_CAPACITY] : register(t0, space1);
SamplerState ReadOnlySamplers[GE_READ_ONLY_TEXTURE_CAPACITY] : register(s0, space1);
#ifndef GE_SCENE_LIGHT_PAYLOAD
#define GE_SCENE_LIGHT_PAYLOAD 0
#endif
// Fixed renderer-owned Scene payload. Production PSMain validates and consumes
// the bounded global/clustered light lists directly from this immutable ABI.
#if GE_SCENE_LIGHT_PAYLOAD
StructuredBuffer<uint4> SceneLightPayload : register(t0, space3);
#endif
// Samples per pixel of the depth that a see-through layer is peeled from; zero without peeling.
#ifndef GE_SCENE_PEEL_SAMPLES
#define GE_SCENE_PEEL_SAMPLES 0
#endif
#if GE_SCENE_PEEL_SAMPLES > 1
Texture2DMS<float> PeelDepth : register(t0, space2);
#elif GE_SCENE_PEEL_SAMPLES
Texture2D<float> PeelDepth : register(t0, space2);
#endif
#if GE_SCENE_PEEL_SAMPLES
SamplerState PeelDepthSampler : register(s0, space2);
#endif
#ifndef GE_SCENE_SHADOW_MAP
#define GE_SCENE_SHADOW_MAP 0
#endif
#if GE_SCENE_SHADOW_MAP
Texture2D<float> SceneShadowDepth : register(t0, space2);
SamplerState SceneShadowSampler : register(s0, space2);
// Red is the visible share of the surroundings, green the view depth it was found at.
Texture2D<float2> SceneAmbientOcclusionMap : register(t1, space2);

// The map holds one surface per pixel, but with multisampling several can share a pixel. A surface
// takes the value found at its own depth, from a neighbor if need be, so that no edge gets the
// darkness of what is behind it. `slope` is the screen derivative of 1 / viewZ.
float SceneAmbientVisibility(float2 position, float viewZ, float2 slope)
{
    uint width, height;
    SceneAmbientOcclusionMap.GetDimensions(width, height);
    const int2 pixel = int2(position);
    const int2 last = int2(width, height) - 1;
    const float2 centre = SceneAmbientOcclusionMap.Load(int3(clamp(pixel, 0, last), 0));
    if (abs(centre.y / viewZ - 1.0f) <= min(0.002f + 0.5f * (abs(slope.x) + abs(slope.y)) * viewZ, 0.05f))
        return centre.x;
    float sum = 0.0f;
    float count = 0.0f;
    float nearest = 1.0f;
    float nearestError = 0.1f;
    [loop] for (int y = -1; y <= 1; ++y)
    {
        [loop] for (int x = -1; x <= 1; ++x)
        {
            const float2 found = SceneAmbientOcclusionMap.Load(int3(clamp(pixel + int2(x, y), 0, last), 0));
            const float error = abs(found.y * (1.0f / viewZ + dot(slope, float2(x, y))) - 1.0f);
            if (error < 0.01f)
            {
                sum += found.x;
                count += 1.0f;
            }
            else if (error < nearestError)
            {
                nearestError = error;
                nearest = found.x;
            }
        }
    }
    return count > 0.0f ? sum / count : nearest;
}
#endif

float4 StoreSceneLinearHdr(float3 sceneLinear, float alpha, float preExposure)
{
    if (!all(isfinite(sceneLinear)) || !isfinite(alpha)
        || !isfinite(preExposure) || !(preExposure > 0.0f))
        return float4(4.0f, 0.0f, 4.0f, 1.0f);
#if GE_SCENE_LIGHT_PAYLOAD
    const float maximumInput = 65504.0f / preExposure;
    if (!isfinite(maximumInput) || !(maximumInput > 0.0f))
        return float4(4.0f, 0.0f, 4.0f, 1.0f);
    const float3 nonnegative = max(sceneLinear, 0.0f);
    const float3 exposed = min(nonnegative, maximumInput.xxx) * preExposure;
    return float4(min(exposed, 65504.0f), saturate(alpha));
#else
    return float4(max(sceneLinear, 0.0f), saturate(alpha));
#endif
}

struct VSInput
{
    float3 Position : POSITION;
    float3 Normal : NORMAL;
    float3 Color : COLOR;
    float2 UV : TEXCOORD;
    float4 Tangent : TANGENT;
};

// Bits of TextureIndices1.z (SceneSurfaceFlags).
static const uint SurfaceTwoSided = 1u;
static const uint SurfaceMirrored = 2u;
static const uint SurfaceAmbientOcclusion = 4u;

struct VSOutput
{
    float4 Position : SV_Position;
    float3 Color : COLOR0;
    float2 UV : TEXCOORD0;
    float3 GeometricNormal : NORMAL0;
    float3 ViewPosition : TEXCOORD1;
    float3 ViewNormal : NORMAL1;
    float4 ShadowPosition : TEXCOORD2;
    // Unit at the vertices and interpolated without renormalization, as MikkTSpace requires.
    float3 BasisNormal : NORMAL2;
    float4 BasisTangent : TANGENT0;
};

VSOutput VSMain(VSInput input)
{
    VSOutput output;
    output.Position = mul(float4(input.Position, 1.0f), ViewProjection);
    output.GeometricNormal = normalize(mul(float4(input.Normal, 0.0f), NormalTransform).xyz);
    output.ViewPosition = mul(float4(input.Position, 1.0f), ModelView).xyz;
    output.ViewNormal = mul(float4(input.Normal, 0.0f), NormalViewTransform).xyz;
    output.ShadowPosition = mul(float4(input.Position, 1.0f), ShadowViewProjection);
    output.Color = input.Color;
    output.UV = input.UV;
    output.BasisNormal = normalize(output.ViewNormal);
    output.BasisTangent = float4(normalize(mul(input.Tangent.xyz, (float3x3)ModelView)),
        (TextureIndices1.z & SurfaceMirrored) != 0u ? -input.Tangent.w : input.Tangent.w);
    return output;
}

struct ShadowVSOutput
{
    float4 Position : SV_Position;
    float2 UV : TEXCOORD0;
};

ShadowVSOutput VSShadowCaster(VSInput input)
{
    ShadowVSOutput output;
    output.Position = mul(float4(input.Position, 1.0f), ShadowViewProjection);
    output.UV = input.UV;
    return output;
}

float SampledAlpha(float2 uv)
{
    float alpha = 1.0f;
    if ((TextureState.x & (1u << 0u)) != 0u)
        alpha *= ReadOnlyTextures[TextureIndices0.x].Sample(ReadOnlySamplers[TextureIndices0.x], uv).a;
    if ((TextureState.x & (1u << 4u)) != 0u)
        alpha *= ReadOnlyTextures[TextureIndices1.x].Sample(ReadOnlySamplers[TextureIndices1.x], uv).x;
    return alpha;
}

#if GE_SCENE_PEEL_SAMPLES
// Depth peeling (Everitt 2001), back to front: with a depth test that keeps the greatest value,
// this leaves in each sample the farthest see-through surface nearer than `PeelDepth`.
// The shader runs per sample, so crossing surfaces stay antialiased. The depth needs `sample`:
// otherwise it is the pixel centre's, and a sloped surface would be found again as its own next layer.
struct PeelInput
{
    sample float4 Position : SV_Position;
    float3 Color : COLOR0;
    float2 UV : TEXCOORD0;
};

void PeelSceneLayer(PeelInput input, uint sampleIndex, bool touching)
{
#if GE_SCENE_PEEL_SAMPLES > 1
    const float behind = PeelDepth.Load(int2(input.Position.xy), sampleIndex);
#else
    const float behind = PeelDepth.Load(int3(input.Position.xy, 0));
#endif
    const float depth = input.Position.z;
    // A texel with no coverage draws nothing, so it must not use up a layer.
    const bool empty = TextureState.z == 2u && !(SampledAlpha(input.UV) * BaseColorAndAlphaCutoff.a > 0.0f);
    if (empty || depth > behind || (!touching && depth == behind))
        discard;
}

// Against the opaque depth, which a film lying on a solid surface may equal.
void PSPeelFirstLayer(PeelInput input, uint sampleIndex : SV_SampleIndex)
{
    PeelSceneLayer(input, sampleIndex, true);
}

void PSPeelNextLayer(PeelInput input, uint sampleIndex : SV_SampleIndex)
{
    PeelSceneLayer(input, sampleIndex, false);
}
#endif

uint SceneShadowCasterMode()
{
    return ShadowState.w & 255u;
}

void PSShadowCaster(ShadowVSOutput input)
{
    if (SceneShadowCasterMode() == 1u)
    {
        clip(SampledAlpha(input.UV) - BaseColorAndAlphaCutoff.a);
    }
    else if (SceneShadowCasterMode() > 2u)
    {
        clip(-1.0f);
    }
}

// Smoke-only readback entry point. The production vertex input and b0 payload
// are unchanged; ordinary Editor output continues to compile PSMain.
float4 PSSurfaceBasisMaterialProbe(VSOutput input) : SV_Target0
{
    if (MaterialState.x != 1u || MaterialState.y != 0u)
        return float4(0.7f, 0.0f, 0.0f, 1.0f);
    return float4(0.5f + input.GeometricNormal * 0.25f, 1.0f);
}

#if GE_SCENE_LIGHT_PAYLOAD
float4 EncodeSceneLightPayloadByte(uint4 word, uint byteIndex)
{
    const uint shift = byteIndex * 8u;
    return float4(
        (word.x >> shift) & 255u,
        (word.y >> shift) & 255u,
        (word.z >> shift) & 255u,
        (word.w >> shift) & 255u);
}

// Mutually exclusive native diagnostic entry. Its horizontal cells sample
// all four bytes of varied words from every payload section without changing
// production PSMain light evaluation.
float4 PSLightPayloadProbe(VSOutput input) : SV_Target0
{
    const uint pixelX = (uint)input.Position.x;
    const uint cell = min(pixelX / 4u, 15u);
    const uint4 header1 = SceneLightPayload[1];
    const uint4 header2 = SceneLightPayload[2];
    const uint records = header1.x;
    uint4 word = SceneLightPayload[0];
    if (cell == 1u) word = header1;
    else if (cell == 2u) word = header2;
    else if (cell == 3u) word = SceneLightPayload[5];
    else if (cell == 4u) word = SceneLightPayload[records + 0u];
    else if (cell == 5u) word = SceneLightPayload[records + 1u];
    else if (cell == 6u) word = SceneLightPayload[records + 6u];
    else if (cell == 7u) word = SceneLightPayload[records + 7u];
    else if (cell == 8u) word = SceneLightPayload[records + 13u];
    else if (cell == 9u) word = SceneLightPayload[records + 14u];
    else if (cell == 10u) word = SceneLightPayload[records + 17u];
    else if (cell == 11u) word = SceneLightPayload[records + 18u];
    else if (cell == 12u) word = SceneLightPayload[records + 20u];
    else if (cell == 13u) word = SceneLightPayload[header1.z];
    else if (cell == 14u) word = SceneLightPayload[header2.x + 1u];
    else if (cell == 15u) word = SceneLightPayload[header2.z];
    return EncodeSceneLightPayloadByte(word, pixelX & 3u);
}
#endif

float3 NormalizeOrFallback(float3 value, float3 fallback)
{
    if (!all(isfinite(value)))
        return fallback;
    const float maximumComponent = max(abs(value.x), max(abs(value.y), abs(value.z)));
    if (!(maximumComponent > 0.0f))
        return fallback;
    const float3 scaled = value / maximumComponent;
    const float lengthSquared = dot(scaled, scaled);
    return isfinite(lengthSquared) && lengthSquared > 0.0f
        ? scaled * rsqrt(lengthSquared) : fallback;
}

// Column 1 of the inverse-transpose model matrix times ModelView leaves the
// view-space world up, whatever the model rotation and scale are.
float3 ViewSpaceWorldUp()
{
    return NormalizeOrFallback(mul(float3(NormalTransform[0][1],
        NormalTransform[1][1], NormalTransform[2][1]), (float3x3)ModelView),
        float3(0.0f, 1.0f, 0.0f));
}

float3 SceneDebugMaterialIdColor(uint persistentMaterialHash)
{
    // MaterialState.w is the deterministic fold of the persistent 64-bit
    // MaterialAsset handle. Avalanche that stable input rather than the
    // frame-local material-row index in MaterialState.x so unrelated visibility
    // changes cannot recolor an unchanged material.
    uint value = persistentMaterialHash * 0x9e3779b9u + 0x7f4a7c15u;
    value ^= value >> 16u;
    value *= 0x85ebca6bu;
    value ^= value >> 13u;
    value *= 0xc2b2ae35u;
    value ^= value >> 16u;
    return float3(
        0.15f + 0.5f * ((value & 255u) / 255.0f),
        0.15f + 0.5f * (((value >> 8u) & 255u) / 255.0f),
        0.15f + 0.5f * (((value >> 16u) & 255u) / 255.0f));
}

float4 StoreSceneDebugColor(float3 displayLinear, float preExposure)
{
    return StoreSceneLinearHdr(displayLinear / preExposure,
        1.0f, preExposure);
}

#if GE_SCENE_LIGHT_PAYLOAD
struct SceneLightHeader
{
    uint Length;
    uint LightCount;
    uint DirectionalOffset;
    uint DirectionalCount;
    uint OffsetsOffset;
    uint OffsetCount;
    uint LocalOffset;
    uint LocalCount;
    uint ViewportWidth;
    uint ViewportHeight;
    uint TileSize;
    uint DepthSliceCount;
    uint TileCountX;
    uint TileCountY;
    uint MaximumLocalLights;
    float NearClip;
    float FarClip;
    float PreExposure;
};

bool ValidateSceneLightPayload(out SceneLightHeader header)
{
    header = (SceneLightHeader)0;
    // No GetDimensions here: D3D12 binds this buffer as a root SRV, which has
    // no size, so the query returns garbage and rejects a valid payload.
    const uint4 h0 = SceneLightPayload[0];
    // The slot buffer is capacity-bucketed: the payload header declares the
    // used word count, and every index below is validated against that count,
    // never against the (larger) buffer.
    const uint length = h0.z;
    if (length < 6u || length > 4194304u)
        return false;
    const uint4 h1 = SceneLightPayload[1];
    const uint4 h2 = SceneLightPayload[2];
    const uint4 h3 = SceneLightPayload[3];
    const uint4 h4 = SceneLightPayload[4];
    const uint4 h5 = SceneLightPayload[5];
    if (h0.x != 0x504C5347u || h0.y != 3u
        || h0.w != 6u || h1.x != 6u || h5.z != 7u
        || h1.w > 16u || h1.w > h1.y || h5.x == 0u || h5.x > 64u
        || h3.x == 0u || h3.y == 0u || h3.z == 0u || h3.z > 4096u
        || h3.w == 0u || h3.w > 128u || h4.x == 0u || h4.y == 0u)
        return false;
    const float nearClip = asfloat(h4.z);
    const float farClip = asfloat(h4.w);
    const float preExposure = asfloat(h5.w);
    if (!isfinite(nearClip) || !isfinite(farClip) || !(nearClip > 0.0f)
        || !(farClip > nearClip) || !isfinite(preExposure) || !(preExposure > 0.0f))
        return false;

    if (h1.y > (length - 6u) / 7u)
        return false;
    const uint recordsEnd = 6u + h1.y * 7u;
    if (recordsEnd != h1.z)
        return false;

    const uint maximumScalarCount = length * 4u;
    if (h2.y > maximumScalarCount || h2.w > maximumScalarCount)
        return false;
    const uint directionalWords = (h1.w + 3u) / 4u;
    const uint offsetWords = (h2.y + 3u) / 4u;
    const uint localWords = (h2.w + 3u) / 4u;
    if (h1.z > length || directionalWords > length - h1.z
        || h2.x != h1.z + directionalWords || h2.x > length
        || offsetWords > length - h2.x
        || h2.z != h2.x + offsetWords || h2.z > length
        || localWords != length - h2.z)
        return false;

    if (h4.x != 1u + (h3.x - 1u) / h3.z
        || h4.y != 1u + (h3.y - 1u) / h3.z
        || h4.y > 4194304u / h4.x)
        return false;
    const uint tileCount = h4.x * h4.y;
    if (h3.w > 4194304u / tileCount)
        return false;
    const uint clusterCount = tileCount * h3.w;
    if (h2.y != clusterCount + 1u
        || h2.w > clusterCount * h5.x)
        return false;

    header.Length = length;
    header.LightCount = h1.y;
    header.DirectionalOffset = h1.z;
    header.DirectionalCount = h1.w;
    header.OffsetsOffset = h2.x;
    header.OffsetCount = h2.y;
    header.LocalOffset = h2.z;
    header.LocalCount = h2.w;
    header.ViewportWidth = h3.x;
    header.ViewportHeight = h3.y;
    header.TileSize = h3.z;
    header.DepthSliceCount = h3.w;
    header.TileCountX = h4.x;
    header.TileCountY = h4.y;
    header.MaximumLocalLights = h5.x;
    header.NearClip = nearClip;
    header.FarClip = farClip;
    header.PreExposure = preExposure;
    return true;
}

uint LoadPackedScalar(uint sectionOffset, uint scalarIndex)
{
    return SceneLightPayload[sectionOffset + scalarIndex / 4u][scalarIndex % 4u];
}

bool TryNormalizeDirection(float3 value, out float3 normalized)
{
    normalized = 0.0f.xxx;
    if (!all(isfinite(value)))
        return false;
    const float largest = max(abs(value.x), max(abs(value.y), abs(value.z)));
    if (!(largest > 0.0f))
        return false;
    const float3 scaled = value / largest;
    const float lengthSquared = dot(scaled, scaled);
    if (!isfinite(lengthSquared) || !(lengthSquared > 0.0f))
        return false;
    normalized = scaled * rsqrt(lengthSquared);
    return all(isfinite(normalized));
}
#endif

// The share of light entering a non-metal that passes through it (KHR_materials_transmission).
float SceneTransmission()
{
    return asfloat(TextureIndices1.w);
}

// Only solid surfaces are in the ambient occlusion map. A see-through one takes nothing from it: the
// value at its pixel belongs to what is behind, which already has it.
bool ReadsAmbientOcclusionMap()
{
    return (TextureIndices1.z & SurfaceAmbientOcclusion) != 0u && TextureState.z != 2u && !(SceneTransmission() > 0.0f);
}

float3 EvaluateDirectBrdf(float3 surfaceBaseColor, float metallic,
    float perceptualRoughness, float3 N, float3 V, float3 L,
    float3 incidentIlluminance)
{
    const float NoV = saturate(dot(N, V));
    const float NoL = saturate(dot(N, L));
    if (!(NoV > 0.0f) || !(NoL > 0.0f))
        return 0.0f.xxx;
    const float3 H = NormalizeOrFallback(V + L, N);
    const float NoH = saturate(dot(N, H));
    const float VoH = saturate(dot(V, H));
    const float alphaRoughness = perceptualRoughness * perceptualRoughness;
    const float alphaSquared = alphaRoughness * alphaRoughness;
    const float distributionDenominator = NoH * NoH * (alphaSquared - 1.0f) + 1.0f;
    const float D = alphaSquared / max(3.14159265359f
        * distributionDenominator * distributionDenominator, 0.000001f);
    const float smithV = NoL * sqrt(NoV * NoV * (1.0f - alphaSquared) + alphaSquared);
    const float smithL = NoV * sqrt(NoL * NoL * (1.0f - alphaSquared) + alphaSquared);
    const float visibility = 0.5f / max(smithV + smithL, 0.000001f);
    const float3 F0 = lerp(0.04f.xxx, surfaceBaseColor, metallic);
    const float fresnelFactor = pow(1.0f - VoH, 5.0f);
    const float3 F = F0 + (1.0f - F0) * fresnelFactor;
    const float3 specularBrdf = D * visibility * F;
    const float fd90 = 0.5f + 2.0f * alphaRoughness * VoH * VoH;
    const float lightScatter = 1.0f + (fd90 - 1.0f) * pow(1.0f - NoL, 5.0f);
    const float viewScatter = 1.0f + (fd90 - 1.0f) * pow(1.0f - NoV, 5.0f);
    const float3 diffuseBrdf = surfaceBaseColor * (1.0f - metallic) * (1.0f - SceneTransmission())
        * lightScatter * viewScatter / 3.14159265359f;
    return (diffuseBrdf + specularBrdf) * incidentIlluminance * NoL;
}

// Interim environment reflection, replaced by the Phase 8 specular environment.
// It mirrors the mean sky radiance and the visible ground radiance; the sun disk
// is left out because direct lighting already reflects it.
float3 EvaluateInterimSkyReflection(float3 F0, float perceptualRoughness,
    float3 N, float3 V, out float3 specularAlbedo)
{
    // Karis' analytic fit of the split-sum environment BRDF.
    const float NoV = saturate(dot(N, V));
    const float4 r = perceptualRoughness * float4(-1.0f, -0.0275f, -0.572f, 0.022f)
        + float4(1.0f, 0.0425f, 1.04f, -0.04f);
    const float a004 = min(r.x * r.x, exp2(-9.28f * NoV)) * r.x + r.y;
    const float2 scaleAndBias = float2(-1.04f, 1.04f) * a004 + r.zw;
    specularAlbedo = saturate(F0 * scaleAndBias.x + scaleAndBias.y);

    const float3 worldUp = ViewSpaceWorldUp();
    // The horizon is as sharp as the visible one for a mirror and fades to the
    // diffuse hemisphere blend at full roughness.
    const float width = lerp(0.02f, 1.0f, perceptualRoughness);
    const float skyWeight = smoothstep(-width, width, dot(reflect(-V, N), worldUp));
    return specularAlbedo * lerp(SkyIrradianceLower.rgb, SkyIrradianceUpper.rgb, skyWeight)
        / 3.14159265359f;
}

#if GE_SCENE_SHADOW_MAP
bool ValidateSceneShadowState()
{
    if (ShadowState.x > 1u || ShadowState.z < 64u || ShadowState.z > 8192u
        || !all(isfinite(ShadowParameters)) || !(ShadowParameters.x > 0.0f)
        || ShadowParameters.y < 0.0f || ShadowParameters.z < ShadowParameters.y
        || ShadowParameters.w < 0.0f)
        return false;
    const float expectedInverseResolution = 1.0f / (float)ShadowState.z;
    return abs(ShadowParameters.x - expectedInverseResolution) <= 0.0000001f;
}

// PCF with bilinearly weighted comparisons: the width * width comparisons share
// (width + 1)^2 texels, whose per-axis weights are (1-f, 1, ..., 1, f). Unweighted
// comparisons quantize visibility and show the texel grid. Where texels are
// smaller than pixels the taps spread out to cover the pixel.
float FilterPrimaryDirectionalShadow(int width, float2 uv, float receiverDepth, float2 filterTexels)
{
    const float2 texel = uv * (float)ShadowState.z - 0.5f;
    const float2 f = texel - floor(texel);
    float visibility = 0.0f;
    [unroll] for (int y = 0; y <= width; ++y)
    {
        [unroll] for (int x = 0; x <= width; ++x)
        {
            const float2 offset = (float2(x, y) - 0.5f * (float)(width - 1) - f) * filterTexels;
            const float sampledDepth = SceneShadowDepth.SampleLevel(SceneShadowSampler,
                uv + offset * ShadowParameters.x, 0.0f);
            const float weightX = x == 0 ? 1.0f - f.x : (x == width ? f.x : 1.0f);
            const float weightY = y == 0 ? 1.0f - f.y : (y == width ? f.y : 1.0f);
            visibility += receiverDepth <= sampledDepth ? weightX * weightY : 0.0f;
        }
    }
    return visibility / (float)(width * width);
}

float EvaluatePrimaryDirectionalShadow(float4 shadowPosition, float2 filterTexels,
    float3 N, float3 L)
{
    if (ShadowState.x == 0u)
        return 1.0f;
    if (!all(isfinite(shadowPosition)) || !(abs(shadowPosition.w) > 0.000001f))
        return 0.0f;
    const float3 projected = shadowPosition.xyz / shadowPosition.w;
    const float2 uv = float2(projected.x * 0.5f + 0.5f,
        0.5f - projected.y * 0.5f);
    if (projected.z < 0.0f || projected.z > 1.0f
        || any(uv < 0.0f) || any(uv > 1.0f))
        return 1.0f;
    const uint filterWidth = ShadowState.w >> 8u;
    const float bias = (ShadowParameters.y
        + ShadowParameters.z * (1.0f - saturate(dot(N, L))))
        * max(filterTexels.x, filterTexels.y)
        // A wider filter reaches further along a sloped receiver.
        * (filterWidth == 5u ? 5.0f / 3.0f : 1.0f);
    const float receiverDepth = projected.z - bias;
    if (filterWidth == 1u)
        return FilterPrimaryDirectionalShadow(1, uv, receiverDepth, filterTexels);
    if (filterWidth == 5u)
        return FilterPrimaryDirectionalShadow(5, uv, receiverDepth, filterTexels);
    return FilterPrimaryDirectionalShadow(3, uv, receiverDepth, filterTexels);
}
#endif

#if GE_SCENE_LIGHT_PAYLOAD
bool EvaluateSceneLightRecord(uint lightIndex, bool requireDirectional,
    float3 viewPosition, float4 shadowPosition, float2 shadowFilterTexels,
    float3 surfaceBaseColor, float metallic,
    float perceptualRoughness, float3 geometricN, float3 N, float3 V, inout float3 direct)
{
    const uint base = 6u + lightIndex * 7u;
    const uint4 meta = SceneLightPayload[base];
    const float photometricValue = asfloat(SceneLightPayload[base + 1u].z);
    const float4 positionAndRange = asfloat(SceneLightPayload[base + 2u]);
    const float4 worldDirectionAndInner = asfloat(SceneLightPayload[base + 3u]);
    const float4 viewDirectionAndOuter = asfloat(SceneLightPayload[base + 4u]);
    const float4 authoredColorAndInverseSpan = asfloat(SceneLightPayload[base + 5u]);
    const float4 coefficientAndInverseRange = asfloat(SceneLightPayload[base + 6u]);
    if (meta.x == 0u || meta.w > 1u || !isfinite(photometricValue)
        || photometricValue < 0.0f || !all(isfinite(positionAndRange))
        || !all(isfinite(worldDirectionAndInner)) || !all(isfinite(viewDirectionAndOuter))
        || !all(isfinite(authoredColorAndInverseSpan))
        || !all(isfinite(coefficientAndInverseRange))
        || any(authoredColorAndInverseSpan.xyz < 0.0f)
        || any(coefficientAndInverseRange.xyz < 0.0f)
        || positionAndRange.w < 0.0f || authoredColorAndInverseSpan.w < 0.0f
        || coefficientAndInverseRange.w < 0.0f)
        return false;

    if (requireDirectional)
    {
        if (meta.y != 0u || meta.z != 0u
            || authoredColorAndInverseSpan.w != 0.0f
            || coefficientAndInverseRange.w != 0.0f)
            return false;
        float3 emission;
        if (!TryNormalizeDirection(viewDirectionAndOuter.xyz, emission))
            return false;
        const float3 L = -emission;
        float shadowVisibility = 1.0f;
#if GE_SCENE_SHADOW_MAP
        if (ShadowState.x == 1u && lightIndex == ShadowState.y)
        {
            if (meta.w != 1u)
                return false;
            shadowVisibility = EvaluatePrimaryDirectionalShadow(
                shadowPosition, shadowFilterTexels, geometricN, L);
        }
#endif
        const float3 contribution = EvaluateDirectBrdf(surfaceBaseColor, metallic,
            perceptualRoughness, N, V, L,
            coefficientAndInverseRange.xyz * shadowVisibility);
        direct += contribution;
        return all(isfinite(direct));
    }

    if ((meta.y != 1u && meta.y != 2u) || meta.z != 1u)
        return false;
    const float range = positionAndRange.w;
    const float inverseRange = coefficientAndInverseRange.w;
    if ((range == 0.0f) != (inverseRange == 0.0f))
        return false;
    if (meta.y == 1u && authoredColorAndInverseSpan.w != 0.0f)
        return false;
    if (meta.y == 2u)
    {
        const float inner = worldDirectionAndInner.w;
        const float outer = viewDirectionAndOuter.w;
        if (inner < -1.0f || inner > 1.0f || outer < -1.0f
            || outer > 1.0f || inner < outer
            || (inner == 1.0f && outer == 1.0f && photometricValue > 0.0f)
            || ((inner > outer) != (authoredColorAndInverseSpan.w > 0.0f)))
            return false;
    }
    const float3 delta = positionAndRange.xyz - viewPosition;
    const float distanceSquared = dot(delta, delta);
    if (!isfinite(distanceSquared) || !(distanceSquared > 0.0f) || !(range > 0.0f))
        return isfinite(distanceSquared) && distanceSquared >= 0.0f;
    const float distance = sqrt(distanceSquared);
    const float3 L = delta / distance;
    const float distanceOverRangeSquared = distanceSquared * inverseRange * inverseRange;
    const float rangeWindowBase = saturate(1.0f
        - distanceOverRangeSquared * distanceOverRangeSquared);
    float attenuation = rangeWindowBase * rangeWindowBase
        / max(distanceSquared, 0.0001f);
    if (meta.y == 2u)
    {
        float3 emission;
        if (!TryNormalizeDirection(viewDirectionAndOuter.xyz, emission))
            return false;
        const float inner = worldDirectionAndInner.w;
        const float outer = viewDirectionAndOuter.w;
        const float angular = inner == outer
            ? (dot(emission, -L) >= outer ? 1.0f : 0.0f)
            : saturate((dot(emission, -L) - outer)
                * authoredColorAndInverseSpan.w);
        attenuation *= inner == outer ? angular : angular * angular;
    }
    direct += EvaluateDirectBrdf(surfaceBaseColor, metallic,
        perceptualRoughness, N, V, L, coefficientAndInverseRange.xyz * attenuation);
    return all(isfinite(direct));
}
#endif

float3 ApplySceneHaze(float3 radiance, float3 viewPosition)
{
#if GE_SCENE_LIGHT_PAYLOAD
    const float distance = length(viewPosition);
    return distance > 0.0f ? ApplySkyHaze(radiance, viewPosition / distance, distance) : radiance;
#else
    return radiance;
#endif
}

// What one see-through pixel adds, for color = result.rgb + behind * (1 - result.a).
// glTF separates two kinds. Alpha is coverage: it says how much surface there is, so highlights
// fade with it and nothing is left at zero. Transmission is clear material: only its body gives
// way to what is behind, dimmed by the base colour, and its reflections stay whole.
// `behind` already holds the haze between the viewer and this surface, so that part is taken out
// of the light passing through.
// shortcut: one grey factor for all channels, so coloured glass darkens but does not tint;
// upgrade with the pass that reads a copy of the scene.
float4 StoreSceneSeeThrough(float3 shaded, float3 passing, float alpha, float3 viewPosition, float preExposure)
{
    const float coverage = TextureState.z == 2u ? saturate(alpha * BaseColorAndAlphaCutoff.a) : 1.0f;
    const float through = saturate(dot(passing, float3(0.2126f, 0.7152f, 0.0722f)));
    const float3 light = ApplySceneHaze(shaded, viewPosition)
        - (through > 0.0f ? through * ApplySceneHaze(0.0f.xxx, viewPosition) : 0.0f.xxx);
    if (!all(isfinite(light)))
        return StoreSceneLinearHdr(float3(4.0f, 0.0f, 4.0f), 1.0f, preExposure);
    return StoreSceneLinearHdr(coverage * light, coverage * (1.0f - through), preExposure);
}

float4 PSMain(VSOutput input, bool frontFacing : SV_IsFrontFace) : SV_Target0
{
    float preExposure = 1.0f;
#if GE_SCENE_LIGHT_PAYLOAD
    SceneLightHeader lightHeader;
    if (!ValidateSceneLightPayload(lightHeader))
        return float4(4.0f, 0.0f, 4.0f, 1.0f);
    preExposure = lightHeader.PreExposure;
#endif
    if (MaterialState.z > 4u)
        return float4(4.0f, 0.0f, 4.0f, 1.0f);
#if GE_SCENE_SHADOW_MAP
    if (!ValidateSceneShadowState())
        return float4(4.0f, 0.0f, 4.0f, 1.0f);
#endif
    if (!all(isfinite(SkyIrradianceUpper))
        || !all(isfinite(SkyIrradianceLower))
        || any(SkyIrradianceUpper.rgb < 0.0f)
        || any(SkyIrradianceLower.rgb < 0.0f)
        || (SkyIrradianceUpper.w != 0.0f && SkyIrradianceUpper.w != 1.0f)
        || SkyIrradianceLower.w != 0.0f)
        return float4(4.0f, 0.0f, 4.0f, 1.0f);
    // Row zero is never a persistent material identity. It is a deliberately
    // obvious deterministic error result in scene-linear HDR.
    if (MaterialState.x == 0u || MaterialState.y != 0u)
        return StoreSceneLinearHdr(float3(4.0f, 0.0f, 4.0f), 1.0f, preExposure);

    const float2 uv = input.UV;
    const uint declared = TextureState.x;
    float4 baseSample = float4(1.0f, 1.0f, 1.0f, 1.0f);
    float3 ormSample = float3(1.0f, 1.0f, 1.0f);
    float3 emissiveSample = float3(1.0f, 1.0f, 1.0f);
    float opacitySample = 1.0f;
    if ((declared & (1u << 0u)) != 0u)
        baseSample = ReadOnlyTextures[TextureIndices0.x].Sample(ReadOnlySamplers[TextureIndices0.x], uv);
    if ((declared & (1u << 2u)) != 0u)
        ormSample = ReadOnlyTextures[TextureIndices0.z].Sample(ReadOnlySamplers[TextureIndices0.z], uv).xyz;
    if ((declared & (1u << 3u)) != 0u)
        emissiveSample = ReadOnlyTextures[TextureIndices0.w].Sample(ReadOnlySamplers[TextureIndices0.w], uv).xyz;
    if ((declared & (1u << 4u)) != 0u)
        opacitySample = ReadOnlyTextures[TextureIndices1.x].Sample(ReadOnlySamplers[TextureIndices1.x], uv).x;
    const float3 baseColor = max(BaseColorAndAlphaCutoff.rgb * baseSample.rgb, 0.0f);
    const float perceptualRoughness = max(saturate(SurfaceFactors.y * ormSample.g), 0.045f);
    const float metallic = saturate(SurfaceFactors.x * ormSample.b);
    const float3 surfaceBaseColor = baseColor;

    const float alpha = saturate(baseSample.a * opacitySample);
    if (TextureState.z == 1u)
        clip(alpha - BaseColorAndAlphaCutoff.a);
    if (MaterialState.z == 1u)
        return StoreSceneDebugColor(
            SceneDebugMaterialIdColor(MaterialState.w), preExposure);
    if (MaterialState.z == 2u)
    {
        const float3 debugNormal = NormalizeOrFallback(input.GeometricNormal,
            float3(0.0f, 1.0f, 0.0f));
        return StoreSceneDebugColor(0.35f * (debugNormal + 1.0f),
            preExposure);
    }
    if (MaterialState.z == 3u)
    {
        float3 casterColor = float3(0.12f, 0.12f, 0.12f);
        if (SceneShadowCasterMode() == 0u)
            casterColor = float3(0.12f, 0.62f, 0.26f);
        else if (SceneShadowCasterMode() == 1u)
            casterColor = float3(0.68f, 0.42f, 0.08f);
        else if (SceneShadowCasterMode() == 2u)
            casterColor = float3(0.68f, 0.0f, 0.68f);
        else if (SceneShadowCasterMode() != 3u)
            return float4(4.0f, 0.0f, 4.0f, 1.0f);
        return StoreSceneDebugColor(casterColor, preExposure);
    }
    // Of the surroundings only: direct light has shadows of its own.
    float screenVisibility = 1.0f;
#if GE_SCENE_SHADOW_MAP
    if (ReadsAmbientOcclusionMap())
    {
        const float inverseDepth = 1.0f / input.ViewPosition.z;
        screenVisibility = SceneAmbientVisibility(input.Position.xy, input.ViewPosition.z,
            float2(ddx(inverseDepth), ddy(inverseDepth)));
    }
#endif
    if (MaterialState.z == 4u)
        return StoreSceneDebugColor(screenVisibility.xxx, preExposure);
    const float3 emissive = max(EmissiveAndStrength.rgb, 0.0f)
        * max(EmissiveAndStrength.a, 0.0f) * emissiveSample;
    if (TextureState.w == 1u && TextureState.z == 2u)
        return StoreSceneSeeThrough(baseColor + emissive, 0.0f.xxx, alpha, input.ViewPosition, preExposure);
    if (TextureState.w == 1u)
        return StoreSceneLinearHdr(ApplySceneHaze(baseColor + emissive, input.ViewPosition), 1.0f, preExposure);

    const float3 surfaceN = NormalizeOrFallback(input.ViewNormal, float3(0.0f, 0.0f, -1.0f));
    const float3 V = NormalizeOrFallback(-input.ViewPosition, surfaceN);
    // glTF: the back of a two-sided surface is lit with its normal reversed.
    const float side = (TextureIndices1.z & SurfaceTwoSided) != 0u
        && frontFacing == ((TextureIndices1.z & SurfaceMirrored) != 0u) ? -1.0f : 1.0f;
    const float3 geometricN = side * surfaceN;
    // A texture that failed to load (TextureState.y) counts as a flat normal map.
    const bool normalMapped = (declared & ~TextureState.y & (1u << 1u)) != 0u;
    float3 N = geometricN;
    if (normalMapped)
    {
        float3 mapped = ReadOnlyTextures[TextureIndices0.y]
            .Sample(ReadOnlySamplers[TextureIndices0.y], uv).xyz * 2.0f - 1.0f;
        mapped.xy *= SurfaceFactors.z;
        const float3 bitangent = input.BasisTangent.w * cross(input.BasisNormal, input.BasisTangent.xyz);
        N = side * NormalizeOrFallback(mapped.x * input.BasisTangent.xyz + mapped.y * bitangent
            + mapped.z * input.BasisNormal, surfaceN);
        // A visible point cannot face away from the viewer; without this, steep
        // relief turns black at grazing angles.
        const float facing = dot(N, V);
        if (facing < 0.001f && dot(geometricN, V) > 0.0f)
            N = normalize(N + V * (0.001f - facing));
    }
    float3 specularAlbedo = 0.0f.xxx;
#if GE_SCENE_LIGHT_PAYLOAD
    // Shadow texels per tap: three quarters of the pixel's footprint, at least one.
    // Taken here because derivatives are undefined inside the light loops.
    const float2 shadowFilterTexels = clamp(fwidth(input.ShadowPosition.xy)
        * (0.375f * (float)ShadowState.z), 1.0f, 6.0f);
    float3 direct = 0.0f.xxx;
    [loop] for (uint i = 0u; i < lightHeader.DirectionalCount; ++i)
    {
        const uint index = LoadPackedScalar(lightHeader.DirectionalOffset, i);
        if (index >= lightHeader.LightCount || !EvaluateSceneLightRecord(index,
            true, input.ViewPosition, input.ShadowPosition, shadowFilterTexels, surfaceBaseColor, metallic,
            perceptualRoughness, geometricN, N, V, direct))
            return StoreSceneLinearHdr(float3(4.0f, 0.0f, 4.0f), 1.0f, preExposure);
    }

    if (!all(isfinite(input.Position.xy)) || !isfinite(input.ViewPosition.z))
        return StoreSceneLinearHdr(float3(4.0f, 0.0f, 4.0f), 1.0f, preExposure);
    const uint tileX = min((uint)max(input.Position.x, 0.0f)
        / lightHeader.TileSize, lightHeader.TileCountX - 1u);
    const uint tileY = min((uint)max(input.Position.y, 0.0f)
        / lightHeader.TileSize, lightHeader.TileCountY - 1u);
    const float clampedDepth = clamp(input.ViewPosition.z,
        lightHeader.NearClip, lightHeader.FarClip);
    const float normalizedDepth = log(clampedDepth / lightHeader.NearClip)
        / log(lightHeader.FarClip / lightHeader.NearClip);
    if (!isfinite(normalizedDepth))
        return StoreSceneLinearHdr(float3(4.0f, 0.0f, 4.0f), 1.0f, preExposure);
    const uint depthSlice = min((uint)(saturate(normalizedDepth)
        * lightHeader.DepthSliceCount), lightHeader.DepthSliceCount - 1u);
    const uint clusterIndex = (depthSlice * lightHeader.TileCountY + tileY)
        * lightHeader.TileCountX + tileX;
    const uint begin = LoadPackedScalar(lightHeader.OffsetsOffset, clusterIndex);
    const uint end = LoadPackedScalar(lightHeader.OffsetsOffset, clusterIndex + 1u);
    if (begin > end || end > lightHeader.LocalCount
        || end - begin > lightHeader.MaximumLocalLights || end - begin > 64u)
        return StoreSceneLinearHdr(float3(4.0f, 0.0f, 4.0f), 1.0f, preExposure);
    [loop] for (uint cursor = begin; cursor < end; ++cursor)
    {
        const uint index = LoadPackedScalar(lightHeader.LocalOffset, cursor);
        if (index >= lightHeader.LightCount || !EvaluateSceneLightRecord(index,
            false, input.ViewPosition, input.ShadowPosition, shadowFilterTexels, surfaceBaseColor, metallic,
            perceptualRoughness, geometricN, N, V, direct))
            return StoreSceneLinearHdr(float3(4.0f, 0.0f, 4.0f), 1.0f, preExposure);
    }
    const float worldNormalY = normalMapped ? dot(N, ViewSpaceWorldUp())
        : side * input.GeometricNormal.y;
    const float skyWeight = saturate(worldNormalY * 0.5f + 0.5f);
    const float3 skyIrradiance = lerp(SkyIrradianceLower.rgb,
        SkyIrradianceUpper.rgb, skyWeight) * SkyIrradianceUpper.w;
    const float ambientOcclusion = lerp(1.0f, saturate(ormSample.r),
        saturate(SurfaceFactors.w));
    // The material's map and the screen describe the same crevices, so the darker one counts once.
    float diffuseVisibility = ambientOcclusion;
    float specularVisibility = ambientOcclusion;
    if (ReadsAmbientOcclusionMap())
    {
        diffuseVisibility = min(ambientOcclusion, screenVisibility);
        // Lagarde and de Rousiers 2014: a mirror is occluded only where its reflection is.
        specularVisibility = min(ambientOcclusion, saturate(pow(saturate(dot(N, V)) + screenVisibility,
            exp2(-16.0f * perceptualRoughness * perceptualRoughness - 1.0f)) - 1.0f + screenVisibility));
    }
    const float3 skySpecular = EvaluateInterimSkyReflection(
        lerp(0.04f.xxx, surfaceBaseColor, metallic), perceptualRoughness, N, V, specularAlbedo)
        * SkyIrradianceUpper.w * specularVisibility;
    const float3 skyDiffuse = surfaceBaseColor * (1.0f - metallic) * (1.0f - SceneTransmission()) * (1.0f - specularAlbedo)
        * skyIrradiance * diffuseVisibility / 3.14159265359f;
    const float3 shaded = direct + skyDiffuse + skySpecular + emissive;
#else
    // Shader-tool probes without the Scene payload retain deterministic
    // illumination, but every production Scene permutation defines it.
    const float3 previewL = normalize(float3(0.96f, 0.0f, -0.28f));
    const float3 shaded = EvaluateDirectBrdf(surfaceBaseColor, metallic,
        perceptualRoughness, N, V, previewL, 4.0f.xxx) + emissive;
#endif
    if (TextureState.z == 2u || SceneTransmission() > 0.0f)
        return StoreSceneSeeThrough(all(isfinite(shaded)) ? max(shaded, 0.0f) : shaded,
            SceneTransmission() * (1.0f - metallic) * surfaceBaseColor * (1.0f - specularAlbedo),
            alpha, input.ViewPosition, preExposure);
    const float3 finiteShaded = all(isfinite(shaded))
        ? ApplySceneHaze(max(shaded, 0.0f), input.ViewPosition) : float3(4.0f, 0.0f, 4.0f);
    return StoreSceneLinearHdr(finiteShaded, 1.0f, preExposure);
}

// Native cross-backend acceptance entry point. Each eight-pixel cell exposes
// one material texture semantic without the display shading used by PSMain.
// The production constants and sampled-table layout remain identical.
float4 PSMaterialProbe(VSOutput input) : SV_Target0
{
    const uint cell = min((uint)(input.Position.x / 8.0f), 7u);
    const uint declared = TextureState.x;
    if (cell == 0u)
        return (declared & (1u << 0u)) != 0u
            ? ReadOnlyTextures[TextureIndices0.x].SampleLevel(ReadOnlySamplers[TextureIndices0.x], float2(0.25f, 0.25f), 0.0f)
            : float4(1.0f, 1.0f, 1.0f, 1.0f);
    if (cell == 1u)
        return (declared & (1u << 0u)) != 0u
            ? ReadOnlyTextures[TextureIndices0.x].SampleLevel(ReadOnlySamplers[TextureIndices0.x], float2(0.25f, 0.25f), 1.0f)
            : float4(1.0f, 1.0f, 1.0f, 1.0f);
    if (cell == 2u)
        return (declared & (1u << 1u)) != 0u
            ? ReadOnlyTextures[TextureIndices0.y].SampleLevel(ReadOnlySamplers[TextureIndices0.y], float2(0.25f, 0.25f), 0.0f)
            : float4(0.5f, 0.5f, 1.0f, 1.0f);
    if (cell == 3u)
        return (declared & (1u << 2u)) != 0u
            ? ReadOnlyTextures[TextureIndices0.z].SampleLevel(ReadOnlySamplers[TextureIndices0.z], float2(0.25f, 0.25f), 0.0f)
            : float4(1.0f, 1.0f, 1.0f, 1.0f);
    if (cell == 4u)
        return (declared & (1u << 3u)) != 0u
            ? ReadOnlyTextures[TextureIndices0.w].SampleLevel(ReadOnlySamplers[TextureIndices0.w], float2(0.25f, 0.25f), 0.0f)
            : float4(0.0f, 0.0f, 0.0f, 1.0f);
    if (cell == 5u)
        return (declared & (1u << 4u)) != 0u
            ? ReadOnlyTextures[TextureIndices1.x].SampleLevel(ReadOnlySamplers[TextureIndices1.x], float2(1.25f, 0.25f), 0.0f)
            : float4(1.0f, 1.0f, 1.0f, 1.0f);
    if (cell == 6u)
        return (declared & (1u << 5u)) != 0u
            ? ReadOnlyTextures[TextureIndices1.y].SampleLevel(ReadOnlySamplers[TextureIndices1.y], float2(1.25f, 0.25f), 0.0f)
            : float4(1.0f, 1.0f, 1.0f, 1.0f);
    return TextureState.y == 0u
        ? float4(0.0f, 1.0f, 0.0f, 1.0f)
        : float4(1.0f, 0.0f, 0.0f, 1.0f);
}
