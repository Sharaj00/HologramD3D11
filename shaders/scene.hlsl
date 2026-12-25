cbuffer Material : register(b0)
{
    row_major float4x4 projection;
    row_major float4x4 world;
    row_major float4x4 normalMatrix;
    float4 color;
    float4 material; // skin enabled, shading (legacy, unlit, PBR, probe), alpha mode, cutoff
    float4 factors; // metallic, roughness, normal scale, occlusion strength
    float4 emission; // rgb factor, negative world determinant flag
    float4 toonShade, toonOutline, toonLighting;
    uint4 mapUv;
    uint4 extra; // emissive UV, material map/roughness flags, display mode, orthographic camera
    float4 uvU[7], uvV[7];
};
cbuffer Skin : register(b1)
{
    row_major float4x4 joints[MAX_SKIN_JOINTS];
};
cbuffer Scene : register(b2)
{
    float4 eye;
    float4 directions[3];
    float4 lights[3];
    float4 displayColor;
    float4 raster; // width, height, point/edge sizes or Classic crop origin
    float4 effects; // glow intensity, output width and height, ASCII height (negative for Classic, zero when off)
    float4 outputSettings; // exposure multiplier, IBL intensity, max cube mip, tone map
    uint4 glyphOptions; // x: draw cell background, y: pixel font
};
Texture2D baseColor : register(t0);
Texture2D metallicRoughness : register(t1);
Texture2D normalMap : register(t2);
Texture2D occlusion : register(t3);
Texture2D emissive : register(t4);
TextureCube irradiance : register(t5);
TextureCube radiance : register(t6);
Texture2D brdf : register(t7);
Texture2D linearScene : register(t8);
Texture2D shadeTexture : register(t9);
Texture2D taaHistory : register(t10);
Texture2D bloom : register(t14);
Texture2D opacityTexture : register(t15);
Texture2D transparencyReveal : register(t16);
SamplerState samplers[5] : register(s0);
SamplerState smoothSampler : register(s5);
SamplerState shadeSampler : register(s6);
SamplerState opacitySampler : register(s7);

struct Vertex
{
    float3 position : POSITION;
    float3 normal : NORMAL;
    float2 uv : TEXCOORD0;
    uint4 joints : BLENDINDICES;
    float4 weights : BLENDWEIGHT;
    float2 uv1 : TEXCOORD1;
    float4 tint : COLOR0;
    float4 tangent : TANGENT;
};

struct Pixel
{
    float4 position : SV_Position;
    float3 worldPos : TEXCOORD0;
    float3 normal : TEXCOORD1;
    float4 uv : TEXCOORD2;
    float4 tint : COLOR0;
    float4 tangent : TEXCOORD3;
    noperspective float3 bary : TEXCOORD4;
};

float3 norm(float3 x)
{
    return x * rsqrt(max(dot(x, x), 1e-14));
}

Pixel vsMain(Vertex v)
{
    float4 p = float4(v.position, 1);
    float3 n = v.normal;
    float3 t = v.tangent.xyz;
    if (material.x != 0)
    {
        row_major float4x4 skin = joints[v.joints.x] * v.weights.x +
            joints[v.joints.y] * v.weights.y + joints[v.joints.z] * v.weights.z +
            joints[v.joints.w] * v.weights.w;
        p = mul(p, skin);
        n = mul(float4(n, 0), skin).xyz;
        t = mul(float4(t, 0), skin).xyz;
    }
    Pixel o;
    float4 worldPosition = mul(p, world);
    o.position = mul(worldPosition, projection);
    if (material.y == 5) {
        float3 outlineNormal = norm(mul(float4(n, 0), normalMatrix).xyz);
        if (toonLighting.z == 1) {
            o.position = mul(worldPosition + float4(outlineNormal * toonOutline.w, 0), projection);
        } else {
            const float2 normalScreen = mul(float4(outlineNormal, 0), projection).xy;
            const float2 aspect = float2(raster.y / raster.x, 1);
            const float2 screen = normalScreen / aspect;
            const float2 offset = screen * rsqrt(max(dot(screen, screen), 1e-12));
            o.position.xy += offset * aspect * 2 * toonOutline.w * o.position.w;
        }
    }
    o.worldPos = worldPosition.xyz;
    o.normal = mul(float4(n, 0), normalMatrix).xyz;
    o.tangent = float4(mul(float4(t, 0), world).xyz, v.tangent.w * emission.w);
    o.uv = float4(v.uv, v.uv1);
    o.tint = v.tint;
    o.bary = 0;
    return o;
}

[maxvertexcount(3)]
void gsWire(triangle Pixel input[3], inout TriangleStream<Pixel> output)
{
    for (int i = 0; i < 3; ++i) {
        Pixel p = input[i];
        p.bary = float3(i == 0, i == 1, i == 2);
        output.Append(p);
    }
}

[maxvertexcount(4)]
void gsPoint(point Pixel input[1], inout TriangleStream<Pixel> output)
{
    Pixel p = input[0];
    const float2 d = raster.z * p.position.w / raster.xy;
    const float4 center = p.position;
    p.position.xy = center.xy + float2(-d.x, d.y); output.Append(p);
    p.position.xy = center.xy + float2(d.x, d.y); output.Append(p);
    p.position.xy = center.xy + float2(-d.x, -d.y); output.Append(p);
    p.position.xy = center.xy + float2(d.x, -d.y); output.Append(p);
}

float2 uv(Pixel input, uint set, uint channel)
{
    float2 coordinates = set == 0 ? input.uv.xy : input.uv.zw;
    if (uvU[channel].w == 0) return coordinates;
    float3 src = float3(coordinates, 1);
    return float2(dot(src, uvU[channel].xyz), dot(src, uvV[channel].xyz));
}

float3 toSrgb(float3 value)
{
    value = saturate(value);
    return lerp(value * 12.92, 1.055 * pow(value, 1.0 / 2.4) - 0.055, step(0.0031308, value));
}

float3 toLinear(float3 value)
{
    value = saturate(value);
    return lerp(value / 12.92, pow((value + 0.055) / 1.055, 2.4), step(0.04045, value));
}

float3 fresnel(float cosine, float3 f0)
{
    return f0 + (1 - f0) * pow(1 - saturate(cosine), 5);
}

float3 directLighting(float3 n, float3 v, float3 l, float3 base, float metal, float roughness, float3 f0)
{
    const float pi = 3.14159265;
    float nv = saturate(dot(n, v)), nl = saturate(dot(n, l));
    float3 h = norm(v + l);
    float nh = saturate(dot(n, h)), vh = saturate(dot(v, h));
    float a = roughness * roughness, a2 = a * a;
    float d = (nh * a2 - nh) * nh + 1;
    float ggx = a2 / max(pi * d * d, 1e-7);
    float visibility = 0.5 / max(nl * sqrt(nv * nv * (1 - a2) + a2) +
        nv * sqrt(nl * nl * (1 - a2) + a2), 1e-6);
    float3 f = fresnel(vh, f0);
    return ((1 - f) * (1 - metal) * base / pi + f * ggx * visibility) * nl;
}

float3 mappedNormal(Pixel p, float3 n)
{
    const float2 coords = uv(p, mapUv.z, 2);
    const float3 dx = ddx(p.worldPos), dy = ddy(p.worldPos);
    const float2 ux = ddx(coords), uy = ddy(coords);
    const float det = ux.x * uy.y - ux.y * uy.x;
    float3 t = p.tangent.xyz;
    float signT = p.tangent.w;
    if (abs(signT) < 0.5 || mapUv.z != 0 || uvU[2].w != 0) {
        if (abs(det) < 1e-14) return n;
        t = (dx * uy.y - dy * ux.y) * sign(det);
        float3 b = (dy * ux.x - dx * uy.x) * sign(det);
        signT = dot(cross(n, t), b) < 0 ? -1 : 1;
    }
    t = norm(t - n * dot(t, n));
    float3 b = cross(n, t) * signT;
    float3 sample = normalMap.Sample(samplers[2], coords).xyz * 2 - 1;
    sample.xy *= factors.z;
    return norm(sample.x * t + sample.y * b + sample.z * n);
}

float3 emissiveColor(Pixel p)
{
    float3 value = emission.rgb;
    [branch] if ((extra.y & 16) != 0 && any(value))
        value *= emissive.Sample(samplers[4], uv(p, extra.x, 4)).rgb;
    return value;
}

float4 psMain(Pixel p, bool frontFace : SV_IsFrontFace, out float4 glow : SV_Target1) : SV_Target0
{
    glow = 0;
    const float legacy = .48 + .52 * saturate(dot(norm(p.normal), normalize(float3(.35,.6,1))));
    if (material.y == 3) return float4(toLinear(color.rgb * legacy) * color.a, color.a);

    float4 tint = lerp(float4(1, 1, 1, 1), p.tint, displayColor.w);
    float4 base = baseColor.Sample(samplers[0], uv(p, mapUv.x, 0)) * color * tint;
    if ((extra.y & 64) != 0) base.a = color.a * tint.a;
    // A separate opacity map supplies coverage instead of the diffuse alpha.
    if ((extra.y & 32) != 0)
        base.a = opacityTexture.Sample(opacitySampler, uv(p, 0, 6)).r * color.a * tint.a;
    if (extra.z == 1) base.rgb = displayColor.rgb * tint.rgb;
    if (material.z == 1) clip(base.a - material.w);
    float alpha = material.z == 2 ? saturate(base.a) : 1;
    if ((extra.y & 128) != 0) {
        clip(alpha - .999);
        alpha = 1;
    }
    glow.a = alpha;
    if (material.y == 5) return float4(toonOutline.rgb * alpha, alpha);
    if (extra.z == 2) {
        float3 distances = p.bary / max(fwidth(p.bary), 1e-6);
        float distance = min(distances.x, min(distances.y, distances.z));
        float coverage = 1 - smoothstep(max(raster.w - .5, 0), raster.w + .5, distance);
        clip(coverage - .004);
        return float4(displayColor.rgb * tint.rgb * coverage, coverage);
    }
    if (extra.z == 3) return float4(displayColor.rgb * tint.rgb, 1);
    if (material.y == 1) return float4(base.rgb * alpha, alpha);
    float3 n = norm(p.normal) * (frontFace ? 1 : -1);
    if (material.y == 0) {
        float light = .48 + .52 * saturate(dot(n, normalize(float3(.35,.6,1))));
        return float4(base.rgb * alpha * light, alpha);
    }
    // Authored radiance is part of the material, independent of the halo.
    float3 emitted = extra.z == 0 ? emissiveColor(p) : 0;
    glow = float4(emitted * alpha, alpha);
    if ((extra.y & 1) != 0) n = mappedNormal(p, n);
    if (material.y == 4) {
        float3 shade = toonShade.rgb * shadeTexture.Sample(shadeSampler, uv(p, (uint)toonLighting.w, 5)).rgb;
        float3 light = 0;
        const float span = max(.01, 1 - toonLighting.y);
        [unroll] for (int j = 0; j < 3; ++j) {
            [branch] if (lights[j].w == 0) continue;
            float lambert = saturate((dot(n, directions[j].xyz) + toonLighting.x + span) / (2 * span));
            light += lights[j].rgb * .35 * lerp(shade, base.rgb, lambert);
        }
        if (outputSettings.y > 0) light += outputSettings.y * irradiance.Sample(smoothSampler, n).rgb * base.rgb * .4;
        light += emitted;
        return float4(light * alpha, alpha);
    }
    float3 v = extra.w ? norm(eye.xyz) : norm(eye.xyz - p.worldPos);
    float4 mr = 1;
    [branch] if ((extra.y & 4) != 0) mr = metallicRoughness.Sample(samplers[1], uv(p, mapUv.y, 1));
    float roughness = clamp(factors.y * ((extra.y & 2) != 0 ? 1 : mr.g), .045, 1);
    float metal = saturate(factors.x * mr.b);
    float3 f0 = lerp(.04, base.rgb, metal);
    float3 outRgb = 0;
    [unroll] for (int i = 0; i < 3; ++i) {
        [branch] if (lights[i].w != 0)
            outRgb += lights[i].rgb * directLighting(n, v, directions[i].xyz, base.rgb, metal, roughness, f0);
    }
    if (outputSettings.y > 0) {
        float nv = saturate(dot(n, v));
        float3 f = fresnel(nv, f0);
        float3 diffuse = irradiance.Sample(smoothSampler, n).rgb * base.rgb * (1 - f) * (1 - metal);
        float3 specular = radiance.SampleLevel(smoothSampler, reflect(-v, n), roughness * outputSettings.z).rgb;
        float2 integrate = brdf.Sample(smoothSampler, float2(nv, roughness)).rg;
        float ao = 1;
        [branch] if ((extra.y & 8) != 0 && factors.w != 0)
            ao = lerp(1, occlusion.Sample(samplers[3], uv(p, mapUv.w, 3)).r, factors.w);
        outRgb += outputSettings.y * ao * (diffuse + specular * (f0 * integrate.x + integrate.y));
    }
    outRgb += emitted;
    return float4(outRgb * alpha, alpha);
}

// Weighted blended order-independent transparency. Opaque texels are rendered
// first into the depth buffer; the remaining fragments accumulate independently.
struct TransparentPixel
{
    float4 color : SV_Target0;
    float4 glow : SV_Target1;
    float reveal : SV_Target2;
};

TransparentPixel psTransparent(Pixel p, bool frontFace : SV_IsFrontFace)
{
    TransparentPixel result;
    float4 glow;
    float4 color = psMain(p, frontFace, glow);
    if (color.a >= .999 || color.a <= .0001) discard;
    float distance = max(.01, dot(eye.xyz - p.worldPos, norm(eye.xyz)));
    float weight = clamp(4 * pow(color.a + .01, 2) / (.03 + distance * distance), .01, 8);
    result.color = color * weight;
    result.glow = glow * weight;
    result.reveal = color.a;
    return result;
}

struct Compose
{
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
};

Compose vsCompose(uint i : SV_VertexID)
{
    Compose result;
    result.uv = float2((i << 1) & 2, i & 2);
    result.position = float4(result.uv * float2(2, -2) + float2(-1, 1), 0, 1);
    return result;
}

// Resolve into the existing premultiplied scene/emission target using source-over.
float4 psResolveTransparency(Compose p) : SV_Target
{
    int3 coord = int3(int2(p.position.xy), 0);
    float4 accumulated = linearScene.Load(coord);
    float alpha = saturate(1 - transparencyReveal.Load(coord).r);
    return float4(accumulated.rgb * (alpha / max(accumulated.a, .00001)), alpha);
}

float4 toneMap(float4 scene)
{
    float alpha = saturate(scene.a);
    if (alpha <= 0.0001) return 0;
    float3 c = max(scene.rgb, 0) / alpha;
    if (outputSettings.w != 0) {
        c *= outputSettings.x;
        c = saturate((c * (2.51 * c + .03)) / (c * (2.43 * c + .59) + .14));
    }
    return float4(toSrgb(c) * alpha, alpha);
}

float4 desktopColor(float4 scene, float2 uv)
{
    [branch] if (effects.x > 0) {
        float3 halo = bloom.SampleLevel(smoothSampler, uv, 0).rgb * (2.5 * effects.x);
        scene.rgb += halo;
        scene.a += (1 - scene.a) * saturate(max(halo.r, max(halo.g, halo.b)));
    }
    return toneMap(scene);
}

float4 psCompose(Compose p) : SV_Target
{
    return desktopColor(linearScene.Sample(smoothSampler, p.uv), p.uv);
}

// Each bilinear tap integrates a pair of adjacent texels per axis. The first
// and last texels can have fractional coverage at non-integer render scales.
float2 areaPair(float first, float begin, float end)
{
    float2 overlap = saturate(min(end, first + float2(1, 2)) - max(begin, first + float2(0, 1)));
    float weight = overlap.x + overlap.y;
    return float2(first + .5 + overlap.y / max(weight, 1e-6), weight);
}

float4 psAreaLinear(Compose p) : SV_Target
{
    uint width, height;
    linearScene.GetDimensions(width, height);
    float2 size = float2(width, height);
    float2 span = min(6.0, size * float2(ddx(p.uv.x), ddy(p.uv.y)));
    float2 begin = p.uv * size - span * .5;
    float2 end = begin + span;
    float2 first = floor(begin);
    float4 sum = 0;
    [loop] for (float y = first.y; y < end.y; y += 2) {
        float2 row = areaPair(y, begin.y, end.y);
        [loop] for (float x = first.x; x < end.x; x += 2) {
            float2 col = areaPair(x, begin.x, end.x);
            float2 uv = float2(col.x, row.x) / size;
            sum += linearScene.SampleLevel(smoothSampler, uv, 0) * (col.y * row.y);
        }
    }
    return sum / (span.x * span.y);
}

float4 psArea(Compose p) : SV_Target { return desktopColor(psAreaLinear(p), p.uv); }

float edgeLuma(float4 pixel)
{
    return .5 * (dot(sqrt(saturate(pixel.rgb)), float3(.299, .587, .114)) + pixel.a);
}

float4 fxaa(float2 uv)
{
    uint width, height;
    linearScene.GetDimensions(width, height);
    const float2 texel = 1.0 / float2(width, height);
    const float4 center = linearScene.Sample(smoothSampler, uv);
    const float nw = edgeLuma(linearScene.Sample(smoothSampler, uv + texel * float2(-1, -1)));
    const float ne = edgeLuma(linearScene.Sample(smoothSampler, uv + texel * float2( 1, -1)));
    const float sw = edgeLuma(linearScene.Sample(smoothSampler, uv + texel * float2(-1,  1)));
    const float se = edgeLuma(linearScene.Sample(smoothSampler, uv + texel * float2( 1,  1)));
    const float luma = edgeLuma(center);
    const float low = min(luma, min(min(nw, ne), min(sw, se)));
    const float high = max(luma, max(max(nw, ne), max(sw, se)));
    if (high - low < max(.0312, high * .125)) return center;

    float2 direction = float2(sw + se - nw - ne, nw + sw - ne - se);
    const float reduction = max((nw + ne + sw + se) / 32.0, 1.0 / 128.0);
    direction = clamp(direction / (min(abs(direction.x), abs(direction.y)) + reduction), -8, 8) * texel;
    const float4 inner = .5 * (linearScene.Sample(smoothSampler, uv - direction / 6) +
        linearScene.Sample(smoothSampler, uv + direction / 6));
    const float4 outer = .5 * inner + .25 * (linearScene.Sample(smoothSampler, uv - direction / 2) +
        linearScene.Sample(smoothSampler, uv + direction / 2));
    const float lumaOuter = edgeLuma(outer);
    return lumaOuter < low || lumaOuter > high ? inner : outer;
}

float4 psFxaa(Compose p) : SV_Target { return desktopColor(fxaa(p.uv), p.uv); }
#include "pixel_fonts.hlsli"
#include "ascii_standard.hlsli"

// Average a cell and use its luminance gradient to align the stroke.
float4 classicCell(float2 uv)
{
    // Classic has its own size. At height 8 this is the original 6x8 grid.
    float2 cellSize = float2(round(-effects.w * .75), -effects.w);
    float2 scale = cellSize / float2(6, 8);
    float2 pixel = floor(uv * effects.yz);
    // Anchor the grid to the uncropped window across drag and spin transitions.
    float2 cell = floor((pixel + raster.zw) / cellSize) * cellSize - raster.zw;
    float2 local = floor((pixel - cell + .5) / scale) - float2(2, 3);
    bool gutter = local.x > 2 || local.y > 3;
    // At sub-native sizes keep an addressable center pixel and a gap.
    if (cellSize.y < 8) {
        float2 pos = pixel-cell;
        gutter = pos.y == cellSize.y-1 || (cellSize.x > 2 && pos.x == cellSize.x-1);
        local = pos-floor((cellSize-1)*.5);
    }
    if (gutter && !glyphOptions.x) return 0;
    float2 center = (cell + float2(2.5, 3.5) * scale) / effects.yz;
    float2 d = float2(1.5, 2) * scale / effects.yz;
    float4 a = linearScene.SampleLevel(smoothSampler, center - d, 0);
    float4 b = linearScene.SampleLevel(smoothSampler, center + float2(d.x, -d.y), 0);
    float4 c = linearScene.SampleLevel(smoothSampler, center + float2(-d.x, d.y), 0);
    float4 e = linearScene.SampleLevel(smoothSampler, center + d, 0);
    float4 avg = (a + b + c + e) * .25;
    if (avg.a < .01) return 0;
    // Filter the halo on the same grid as the glyph. The center tap catches
    // small emitters between the four quadrants of a large cell.
    [branch] if (effects.x > 0) {
        float3 halo = bloom.SampleLevel(smoothSampler, center, 0).rgb;
        halo += bloom.SampleLevel(smoothSampler, center - d, 0).rgb;
        halo += bloom.SampleLevel(smoothSampler, center + d, 0).rgb;
        halo += bloom.SampleLevel(smoothSampler, center + float2(d.x, -d.y), 0).rgb;
        halo += bloom.SampleLevel(smoothSampler, center + float2(-d.x, d.y), 0).rgb;
        avg.rgb += halo * (.5 * effects.x * avg.a);
    }
    float2 grad = float2(edgeLuma(b) + edgeLuma(e) - edgeLuma(a) - edgeLuma(c),
                         edgeLuma(c) + edgeLuma(e) - edgeLuma(a) - edgeLuma(b));
    float luma = dot(sqrt(saturate(avg.rgb / avg.a)), float3(.299, .587, .114));
    bool ink;
    if (glyphOptions.y) {
        uint index = min(9u, (uint)(luma*10));
        if (length(grad) > .12) {
            // Rotate the gradient to get the tangent, modulo half a turn.
            float angle = atan2(grad.x, -grad.y);
            index = 10 + (uint)round(8 + angle*16/TAU) % 8;
        }
        float2 extent = cellSize.y < 8 ? cellSize - float2(cellSize.x > 2,1) : scale*float2(5,7);
        ink = glyphInk(fontGlyph(index), (pixel-cell+.5)/extent, extent);
    } else if (length(grad) > .12) {
        float2 normal = round(normalize(grad) * 1.3);
        ink = abs(dot(local, normal)) <= (luma > .55 ? 1 : 0);
    } else if (luma < .16) ink = local.x == 0 && local.y == 1;
    else if (luma < .32) ink = abs(local.y) == 1 && local.x == 0;
    else if (luma < .5) ink = local.y == 0 || (local.x == 0 && abs(local.y) < 3);
    else if (luma < .72) ink = abs(local.x) == 1 || abs(local.y) == 1;
    else ink = abs(local.x) != 1 || abs(local.y) != 1;
    if (!glyphOptions.y && cellSize.y < 8 && length(grad) <= .12) {
        if (luma < .32) ink = all(local == 0) || (luma >= .16 && cellSize.y >= 5 && all(local == float2(0,-1)));
        else if (luma < .5) ink = local.x == 0 || local.y == 0;
        else if (luma < .72) ink = abs(local.x)+abs(local.y) <= 1;
        else ink = true;
    }
    if (ink && !gutter) return toneMap(float4(avg.rgb * 1.65, avg.a));
    if (!glyphOptions.x) return 0;
    float4 backing = toneMap(avg);
    return float4(backing.rgb * .45, backing.a);
}

float4 psClassic(Compose p) : SV_Target { return classicCell(p.uv); }

float psMask(Compose p) : SV_Target
{
    // Classic binds the original scene. Pick the surface through the glyph gaps.
    // Standard binds the reduced cell texture with packed coverage.
    if (effects.w > 0) {
        float2 cell = floor(p.uv * effects.yz / glyphSize());
        return saturate(2 * frac(linearScene.Load(int3(cell, 0)).a));
    }
    return psAreaLinear(p).a;
}
float psMaskFxaa(Compose p) : SV_Target { return fxaa(p.uv).a; }

cbuffer Temporal : register(b3)
{
    float historyWeight;
    float2 blurStep;
};

float4 psBloom(Compose p) : SV_Target
{
    if (historyWeight > 0) {
        float2 delta = historyWeight * .25 / raster.xy;
        float4 peak = 0;
        [unroll] for (int y = -1; y <= 1; y += 2)
            [unroll] for (int x = -1; x <= 1; x += 2)
                peak = max(peak, linearScene.SampleLevel(smoothSampler, p.uv + float2(x, y) * delta, 0));
        return peak;
    }
    float4 sum = 0;
    int radius = (int)-historyWeight;
    [loop] for (int i = -radius; i <= radius; ++i)
        sum += linearScene.SampleLevel(smoothSampler, p.uv + blurStep * i, 0) * (radius + 1 - abs(i));
    return sum / ((radius + 1) * (radius + 1));
}

float4 psAccumulate(Compose p) : SV_Target
{
    int3 pos = int3(p.position.xy, 0);
    return lerp(linearScene.Load(pos), taaHistory.Load(pos), historyWeight);
}

float4 psTaa(Compose p) : SV_Target
{
    uint width, height;
    linearScene.GetDimensions(width, height);
    const int2 pos = int2(p.position.xy);
    const float4 center = linearScene.Load(int3(pos, 0));
    float4 low = center, high = center;
    [unroll] for (int y = -1; y <= 1; ++y) {
        [unroll] for (int x = -1; x <= 1; ++x) {
            const int2 samplePos = clamp(pos + int2(x, y), 0, int2(width, height) - 1);
            const float4 current = linearScene.Load(int3(samplePos, 0));
            low = min(low, current);
            high = max(high, current);
        }
    }
    const float4 history = clamp(taaHistory.Load(int3(pos, 0)), low, high);
    return lerp(center, history, historyWeight);
}
