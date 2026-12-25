#pragma once

#include "brdf.slang"
#include "material.slang"
#include "screen_space.slang"

[[vk::binding(1, 3)]] Sampler2D cameraDepth;
[[vk::binding(2, 3)]] Sampler2D normalRoughness;
[[vk::binding(3, 3)]] Sampler2D reflections;

[[vk::binding(4, 0)]] Sampler2D prefilteredSheenMap;
struct IrradianceSH
{
    float4 coefficients[9];
    float4 worldToLocal;
};
[[vk::binding(5, 0)]] ConstantBuffer<IrradianceSH> diffuseSH;
[[vk::binding(6, 0)]] Sampler2D prefilteredMap;
[[vk::binding(7, 0)]] Sampler2D brdfLut;

struct Surface
{
    float3 normal;
    float3 view;
    float nDotV;
    float3 specularDfg;
    float3 energyCompensation;
    float3 color;
    float3 dielectricF0;
    float dielectricF90;
    float metallic;
    float roughness;
    bool legacy;
    float3 tangent;
    float3 bitangent;
    float anisotropy;
    float3 coatNormal;
    float coat;
    float coatRoughness;
    float3 sheen;
    float sheenRoughness;
    float3 film; // Strength, IOR, thickness in nm.
    float transmission;
    float transmissionRoughness;
    float3 transmissionColor;
    float diffuseTransmission;
    float3 diffuseTransmissionColor;
    float retroreflection;
    float3 scatterColor;
    float3 extinction;
    float scatterDistance;
};

float maxComponent(float3 value)
{
    return max(value.x, max(value.y, value.z));
}

float3 safeNormal(float3 value, float3 fallback)
{
    const float squareLength = dot(value, value);
    return squareLength > 1e-12 ? value * rsqrt(squareLength) : fallback;
}

// RGB sensitivity fit from Belcour and Barla's Fourier expansion of thin-film interference.
float3 filmSensitivity(float opticalPath, float3 shift)
{
    const float phase = 2.0 * PI * opticalPath * 1e-9;
    const float phaseSquared = phase * phase;
    const float3 weights = float3(5.4856e-13, 4.4201e-13, 5.2481e-13);
    const float3 frequency = float3(1.6810e6, 1.7953e6, 2.2084e6);
    const float3 variance = float3(4.3278e9, 9.3046e9, 6.6121e9);
    float3 xyz = weights * sqrt(2.0 * PI * variance) * cos(frequency * phase + shift) *
                 exp(-phaseSquared * variance);
    xyz.x += 9.7470e-14 * sqrt(2.0 * PI * 4.5282e9) *
             cos(2.2399e6 * phase + shift.x) * exp(-4.5282e9 * phaseSquared);
    const float3x3 xyzToRgb = float3x3(3.2404542, -1.5371385, -0.4985314,
                                     -0.9692660, 1.8760108, 0.0415560,
                                     0.0556434, -0.2040259, 1.0572252);
    return mul(xyzToRgb, xyz / 1.0685e-7);
}

float3 filmReflectance(float cosAir, float ior, float thickness, float3 baseF0)
{
    const float filmIor = lerp(1.0, ior, smoothstep(0.0, 0.03, thickness));
    const float cosFilm = sqrt(saturate(1.0 - (1.0 - cosAir * cosAir) / (filmIor * filmIor)));
    const float ratio = (filmIor - 1.0) / (filmIor + 1.0);
    const float front = fresnelSchlick(cosAir, ratio * ratio).x;
    const float3 root = sqrt(clamp(baseF0, 0.0, 0.9999));
    const float3 baseIor = (1.0 + root) / (1.0 - root);
    const float3 backRatio = (baseIor - filmIor) / (baseIor + filmIor);
    const float3 back = fresnelSchlick(cosFilm, backRatio * backRatio);
    const float3 phase = PI * (2.0 - step(filmIor, baseIor));
    const float opticalPath = 2.0 * filmIor * thickness * cosFilm;
    const float3 product = clamp(front * back, 0.0, 0.9999);
    const float3 roundTrip = sqrt(product);
    const float transmission = 1.0 - front;
    const float3 internal = transmission * transmission * back / (1.0 - product);
    const float3 harmonic = (internal - transmission) * roundTrip;
    return saturate(front + internal + 2.0 * harmonic *
                    (filmSensitivity(opticalPath, phase) +
                     roundTrip * filmSensitivity(2.0 * opticalPath, 2.0 * phase)));
}

float3 surfaceFresnel(Surface surface, float cosine, out float diffuseWeight)
{
    const float grazing = pow(1.0 - cosine, 5.0);
    float3 dielectric = lerp(surface.dielectricF0, surface.dielectricF90, grazing);
    float3 metal = lerp(surface.color, 1.0, grazing);
    if (surface.film.x > 0.0)
    {
        if (surface.metallic < 1.0 && surface.dielectricF90 > 0.0)
            dielectric = lerp(dielectric, surface.dielectricF90 *
                filmReflectance(cosine, surface.film.y, surface.film.z,
                                surface.dielectricF0 / surface.dielectricF90), surface.film.x);
        if (surface.metallic > 0.0)
            metal = lerp(metal, filmReflectance(cosine, surface.film.y, surface.film.z,
                                               surface.color), surface.film.x);
    }
    diffuseWeight = surface.legacy ? 1.0 - maxComponent(surface.dielectricF0) :
                    (1.0 - maxComponent(dielectric)) * (1.0 - surface.metallic);
    return lerp(dielectric, metal, surface.metallic);
}

// Evaluate once per pixel. The light loop and IBL share the same GGX energy compensation.
void prepareLighting(inout Surface surface)
{
    // A normal map can tilt the shading normal past the horizon at grazing angles.
    surface.nDotV = max(1e-4, saturate(dot(surface.normal, surface.view)));
    const float2 dfg = brdfLut.SampleLevel(float2(surface.nDotV, surface.roughness), 0).rg;
    const float f90 = lerp(surface.dielectricF90, 1.0, surface.metallic);
    float3 f0 = lerp(surface.dielectricF0, surface.color, surface.metallic);
    if (surface.film.x > 0.0)
    {
        float unused;
        const float3 fresnel = surfaceFresnel(surface, surface.nDotV, unused);
        const float grazing = min(pow(1.0 - surface.nDotV, 5.0), 0.9999);
        f0 = saturate((fresnel - grazing * f90) / (1.0 - grazing));
    }
    // Generalize Filament's lerp(B, A+B, F0) to materials with a custom F90.
    surface.specularDfg = f90 * dfg.x + f0 * (dfg.y - dfg.x);
    surface.energyCompensation = 1.0 + f0 * (1.0 / max(dfg.y, 1e-4) - 1.0);
}

float specularLobe(Surface surface, float3 light, float3 halfVector, float nDotL, float nDotV)
{
    const float nDotH = saturate(dot(surface.normal, halfVector));
    const float alpha = surface.roughness * surface.roughness;
    const float alphaSquared = alpha * alpha;
    if (surface.anisotropy <= 0.0)
        return distributionGGX(nDotH, alphaSquared) * visibilitySmith(nDotL, nDotV, alphaSquared);

    const float alphaT = lerp(alpha, 1.0, surface.anisotropy * surface.anisotropy);
    const float alphaProduct = alpha * alphaT;
    const float3 h = float3(alpha * dot(surface.tangent, halfVector),
                           alphaT * dot(surface.bitangent, halfVector), alphaProduct * nDotH);
    const float distribution = pow(alphaProduct / max(dot(h, h), 1e-12), 2.0) * alphaProduct / PI;
    const float3 v = float3(alphaT * dot(surface.tangent, surface.view),
                           alpha * dot(surface.bitangent, surface.view), nDotV);
    const float3 l = float3(alphaT * dot(surface.tangent, light),
                           alpha * dot(surface.bitangent, light), nDotL);
    const float visibility = 0.5 / max(nDotL * length(v) + nDotV * length(l), 1e-6);
    return distribution * visibility;
}

float coatCoverage(Surface surface)
{
    return surface.coat * fresnelSchlick(saturate(dot(surface.coatNormal, surface.view)), 0.04).x;
}

float baseLayerWeight(Surface surface, float nDotV)
{
    const float sheen = maxComponent(surface.sheen);
    const float energy = sheen > 0.0
        ? brdfLut.SampleLevel(float2(nDotV, surface.sheenRoughness), 0).b : 0.0;
    return (1.0 - sheen * energy) * (1.0 - coatCoverage(surface));
}

float3 directBase(Surface surface, float3 light, float3 halfVector, float nDotL, float nDotV)
{
    float diffuseWeight;
    const float3 fresnel = surfaceFresnel(surface, saturate(dot(surface.view, halfVector)),
                                          diffuseWeight);
    const float diffuse = 1.0 - surface.transmission - surface.diffuseTransmission;
    return surface.color * (diffuseWeight * diffuse / PI) +
           fresnel * specularLobe(surface, light, halfVector, nDotL, nDotV) * surface.energyCompensation;
}

float3 scatterVolume(Surface surface, float3 light, float nDotV)
{
    if (surface.scatterDistance <= 0.0 || maxComponent(surface.scatterColor) <= 0.0)
        return 0.0;
    const float angle = dot(surface.normal, light);
    const float cosine = max(abs(angle), 0.05);

    // Integrate along the estimated path through a slab with the asset's local thickness.
    const float stepLength = surface.scatterDistance / 8.0;
    const float3 s = saturate(4.09712 + 4.20863 * surface.scatterColor -
        sqrt(9.59217 + surface.scatterColor * (41.6808 + 17.7126 * surface.scatterColor)));
    const float3 albedo = select(surface.scatterColor > 0.0, 1.0 - s * s, 0.0);
    float3 integrated = 0.0;
    [unroll]
    for (uint i = 0; i < 8; ++i)
    {
        const float path = (float(i) + 0.5) * stepLength;
        const float height = angle > 0.0 ? path : surface.scatterDistance - path;
        const float total = path + height * max(nDotV, 0.05) / cosine;
        integrated += exp(-surface.extinction * total);
    }
    return albedo * surface.extinction * integrated * (stepLength * abs(angle) / (4.0 * PI));
}

// Direct BRDF multiplied by projected area. Lighting and shadow visibility are applied by the caller.
float3 directSurface(Surface surface, float3 light)
{
    const float3 halfVector = safeNormal(surface.view + light, surface.normal);
    const float vDotH = saturate(dot(surface.view, halfVector));
    const float nDotV = surface.nDotV;
    const float nDotL = saturate(dot(surface.normal, light));
    float3 result = 0.0;
    if (nDotL > 0.0)
    {
        result = directBase(surface, light, halfVector, nDotL, nDotV);
        if (surface.retroreflection > 0.0)
        {
            Surface retro = surface;
            retro.view = reflect(-surface.view, surface.normal);
            const float3 retroHalf = safeNormal(retro.view + light, surface.normal);
            result = lerp(result, directBase(retro, light, retroHalf, nDotL, nDotV),
                          surface.retroreflection);
        }
        if (maxComponent(surface.sheen) > 0.0)
        {
            const float2 angles = float2(nDotV, nDotL);
            const float energy = max(brdfLut.SampleLevel(float2(angles.x, surface.sheenRoughness), 0).b,
                                     brdfLut.SampleLevel(float2(angles.y, surface.sheenRoughness), 0).b);
            result *= 1.0 - maxComponent(surface.sheen) * energy;
            result += surface.sheen * distributionCharlie(saturate(dot(surface.normal, halfVector)),
                                                           surface.sheenRoughness) *
                      visibilityNeubelt(nDotL, nDotV);
        }
        result *= nDotL;
    }
    if (surface.coat > 0.0)
    {
        result *= 1.0 - coatCoverage(surface);
        const float cV = saturate(dot(surface.coatNormal, surface.view));
        const float cL = saturate(dot(surface.coatNormal, light));
        if (cV > 0.0 && cL > 0.0)
        {
            const float a = surface.coatRoughness * surface.coatRoughness;
            result += surface.coat * fresnelSchlick(vDotH, 0.04) * cL *
                      distributionGGX(saturate(dot(surface.coatNormal, halfVector)), a * a) *
                      visibilitySmith(cL, cV, a * a);
        }
    }
    if (surface.transmission > 0.0)
    {
        const float opposite = -dot(surface.normal, light);
        if (opposite > 0.0)
        {
            const float3 throughHalf = safeNormal(surface.view + light +
                                                   2.0 * opposite * surface.normal, surface.normal);
            float diffuseWeight;
            surfaceFresnel(surface, saturate(dot(surface.view, throughHalf)), diffuseWeight);
            const float alpha = max(surface.transmissionRoughness, 0.045);
            const float alphaSquared = alpha * alpha * alpha * alpha;
            const float lobe = distributionGGX(saturate(dot(surface.normal, throughHalf)), alphaSquared) *
                               visibilitySmith(opposite, nDotV, alphaSquared);
            result += surface.transmissionColor *
                      (surface.transmission * diffuseWeight * opposite * lobe *
                       baseLayerWeight(surface, nDotV));
        }
    }
    if (surface.diffuseTransmission > 0.0 || surface.scatterDistance > 0.0)
    {
        float diffuseWeight;
        surfaceFresnel(surface, nDotV, diffuseWeight);
        const float nDotBack = saturate(dot(-surface.normal, light));
        result += (surface.diffuseTransmissionColor * (surface.diffuseTransmission * nDotBack / PI) +
                   scatterVolume(surface, light, nDotV)) *
                  (diffuseWeight * baseLayerWeight(surface, nDotV));
    }
    return result;
}

float3 filteredReflection(Sampler2D environment, float3 direction, float roughness)
{
    uint width, height, levels;
    environment.GetDimensions(0, width, height, levels);
    // Imported glTF mip chains already encode perceptual roughness linearly.
    const float lod = (constants.flags & AuthoredIblFlag) != 0
        ? roughness : roughness * (2.0 - roughness);
    const float3 local = mul((float3x3)scene.worldToEnvironment, direction);
    return environment.SampleLevel(environmentUV(local), lod * float(levels - 1)).rgb;
}

// Evaluate E / pi. Projection, cosine convolution and normalization are baked on the CPU.
float3 evaluateDiffuseSH(float3 n)
{
    n = mul((float3x3)scene.worldToEnvironment, n);
    if ((constants.flags & AuthoredIblFlag) != 0)
    {
        const float4 q = diffuseSH.worldToLocal;
        n += 2.0 * cross(q.xyz, cross(q.xyz, n) + q.w * n);
    }
    float3 result = diffuseSH.coefficients[0].rgb;
    result += diffuseSH.coefficients[1].rgb * n.y
            + diffuseSH.coefficients[2].rgb * n.z
            + diffuseSH.coefficients[3].rgb * n.x;
    result += diffuseSH.coefficients[4].rgb * (n.x * n.y)
            + diffuseSH.coefficients[5].rgb * (n.y * n.z)
            + diffuseSH.coefficients[6].rgb * (3.0 * n.z * n.z - 1.0)
            + diffuseSH.coefficients[7].rgb * (n.z * n.x)
            + diffuseSH.coefficients[8].rgb * (n.x * n.x - n.y * n.y);
    return max(result, 0.0);
}

float3 reflectionNormal(Surface surface)
{
    if (surface.anisotropy <= 0.0)
        return surface.normal;
    const float3 bent = safeNormal(cross(cross(surface.bitangent, surface.view),
                                        surface.bitangent), surface.normal);
    const float blend = pow(1.0 - surface.anisotropy * (1.0 - surface.roughness), 4.0);
    return safeNormal(lerp(bent, surface.normal, blend), surface.normal);
}

// Filter only nearby samples from similarly oriented surfaces. At silhouettes
// low support fades to IBL instead of stretching a single unrelated reflection.
float4 sampleReflection(float3 position, float3 normal, float roughness)
{
    const float4 clip = mul(scene.viewProjection, float4(position, 1.0));
    uint width, height, levels;
    reflections.GetDimensions(0, width, height, levels);
    const int2 size = int2(width, height);
    const float2 pixel = screenUV(clip) * size - 0.5;
    // At grazing angles a pixel covers more depth as the surface recedes.
    const float sigma = max(0.02 * clip.w, 0.0001);
    float4 sum = 0.0;
    float total = 0.0;
    [ForceUnroll]
    for (int i = 0; i < 4; ++i)
    {
        const int2 offset = int2(i % 2, i / 2);
        const int3 tap = int3(clamp(int2(floor(pixel)) + offset, 0, size - 1), 0);
        const float z = linearizeDepth(cameraDepth.Load(tap).r, scene.cameraProjection);
        const float4 surface = normalRoughness.Load(tap);
        float weight = depthWeight(frac(pixel), offset, z - clip.w, sigma);
        // Reject normals more than ~37 degrees apart and roughness gaps above 0.25.
        weight *= saturate(5.0 * (dot(normal, surface.xyz) - 0.8));
        weight *= saturate(1.0 - 4.0 * abs(surface.w - roughness));
        sum += reflections.Load(tap) * weight;
        total += weight;
    }
    return sum / max(total, 0.25);
}

float3 environmentSurface(Surface surface, float2 strengths, float3 position, bool useSsr)
{
    const float nDotV = surface.nDotV;
    const float3 front = evaluateDiffuseSH(surface.normal);
    const float3 back = surface.diffuseTransmission > 0.0 || surface.scatterDistance > 0.0
        ? evaluateDiffuseSH(-surface.normal) : 0.0;
    const float3 diffuseWeight = (1.0 - surface.specularDfg) * (1.0 - surface.metallic);
    float3 result = (front * surface.color * (1.0 - surface.transmission - surface.diffuseTransmission) +
                     back * surface.diffuseTransmissionColor * surface.diffuseTransmission) *
                    (diffuseWeight * strengths.x);
    if (surface.scatterDistance > 0.0)
        result += (front + back) * surface.scatterColor *
                  (1.0 - exp(-surface.extinction * surface.scatterDistance)) *
                  (diffuseWeight * strengths.x * 0.5);
    const float3 normal = reflectionNormal(surface);
    // The dominant direction of a rough GGX lobe moves towards the normal.
    const float alpha = surface.roughness * surface.roughness;
    const float3 ray = reflect(-surface.view, normal);
    const float3 reflection = lerp(ray, surface.normal, alpha * alpha);
    float3 specular = filteredReflection(prefilteredMap, safeNormal(reflection, surface.normal),
                                         surface.roughness);
    if (surface.retroreflection > 0.0)
        specular = lerp(specular, filteredReflection(prefilteredMap, surface.view, surface.roughness),
                        surface.retroreflection);
    float3 indirect = specular * surface.specularDfg * surface.energyCompensation * strengths.y;
    if (useSsr && surface.retroreflection == 0.0)
    {
        // History is already lit. Only the environment sample needs the IBL intensity.
        const float4 hit = sampleReflection(position, normal, surface.roughness);
        indirect = indirect * (1.0 - hit.a) +
                   hit.rgb * surface.specularDfg * surface.energyCompensation;
    }
    result += indirect;
    if (maxComponent(surface.sheen) > 0.0)
    {
        const float energy = brdfLut.SampleLevel(float2(nDotV, surface.sheenRoughness), 0).b;
        result = result * (1.0 - maxComponent(surface.sheen) * energy) +
                 surface.sheen * energy * strengths.y *
                 filteredReflection(prefilteredSheenMap, reflect(-surface.view, surface.normal),
                                    surface.sheenRoughness);
    }
    if (surface.coat > 0.0)
    {
        const float coatNdotV = saturate(dot(surface.coatNormal, surface.view));
        result *= 1.0 - coatCoverage(surface);
        if (coatNdotV > 0.0)
        {
            const float2 coatBrdf = brdfLut.SampleLevel(float2(coatNdotV, surface.coatRoughness), 0).rg;
            result += surface.coat * lerp(coatBrdf.x, coatBrdf.y, 0.04) * strengths.y *
                      filteredReflection(prefilteredMap, reflect(-surface.view, surface.coatNormal),
                                         surface.coatRoughness);
        }
    }
    return result;
}
