// Directional ASCII glyphs adapted from living-ascii
// 510bd644, copyright (c) 2026 Yusen. MIT, see vendor/living-ascii/LICENSE.
// Top-down 5x7 cells (blank last row). Density ramp followed by the four
// weights of eight fitted strokes from font5x7.js and ascii.js.
static const uint glyphs[42] = {
    0x00000000u, 0x08000000u, 0x08001000u, 0x00070000u, 0x00471000u, 0x00e03800u, 0x19293000u, 0x09575480u, 0x15f57d40u, 0x382d6a4cu,
    0x00038000u, 0x00038000u, 0x00111000u, 0x00210800u, 0x00210800u, 0x00210800u, 0x00410400u, 0x00038000u,
    0x00078000u, 0x0013b000u, 0x00339800u, 0x02210884u, 0x04210842u, 0x08210821u, 0x00638c00u, 0x00c38400u,
    0x00779c00u, 0x0037b900u, 0x0233b880u, 0x063118c4u, 0x04739c40u, 0x0c610c61u, 0x08e38c20u, 0x10e78c00u,
    0x00f7bc00u, 0x0277bd80u, 0x0677bcc0u, 0x063399ccu, 0x0e739ce0u, 0x1c638c63u, 0x0cf79c60u, 0x18f79c20u,
};

static const float TAU = 6.28318530718;
float luminance(float3 c) { return dot(c, float3(.2126, .7152, .0722)); }
float2 glyphSize() { return float2(max(2,round(effects.w*5/7)),effects.w); }

// Only the projected scene contributes to the cell. Average premultiplied
// color and derive an edge tangent from opposite sides of the same cell.
float4 psCells(Compose p) : SV_Target
{
    float2 size = glyphSize()/effects.yz;
    float2 center = (floor(p.position.xy)+.5)*size;
    float4 ground = 0;
    float2 gradient = 0;
    if (effects.w == 2) {
        // Four output pixel centers, with no samples outside this 2x2 cell.
        float2 d = .25*size;
        float4 a = linearScene.SampleLevel(smoothSampler,center-d,0);
        float4 b = linearScene.SampleLevel(smoothSampler,center+float2(d.x,-d.y),0);
        float4 c = linearScene.SampleLevel(smoothSampler,center+float2(-d.x,d.y),0);
        float4 e = linearScene.SampleLevel(smoothSampler,center+d,0);
        ground = (a+b+c+e)*.25;
        gradient = .5*float2(edgeLuma(b)+edgeLuma(e)-edgeLuma(a)-edgeLuma(c),
                             edgeLuma(c)+edgeLuma(e)-edgeLuma(a)-edgeLuma(b));
    } else {
        [unroll] for (int y=0;y<4;++y) [unroll] for (int x=0;x<3;++x) {
            float2 offset = float2((x-1)/3.,(y-1.5)/4.);
            float4 sampleColor = linearScene.SampleLevel(smoothSampler,center+offset*size,0);
            ground += sampleColor/12;
            gradient += edgeLuma(sampleColor)*float2((x-1)*.25,sign(y-1.5)/6.);
        }
    }
    if (ground.a < .005) return 0;
    float4 graded = desktopColor(ground,center);
    float3 c = graded.rgb / max(graded.a,.001);
    float v = smoothstep(0,.8,luminance(c));
    uint index = min(9u,(uint)(pow(v,1.3)*10));
    if (dot(gradient,gradient) > .12*.12 && v > .03) {
        float angle = atan2(gradient.x,-gradient.y);
        uint bin = (uint)round(8 + angle*16/TAU) % 8;
        index = 10 + 8*(v < .12 ? 0 : v < .35 ? 1 : v < .65 ? 2 : 3) + bin;
    }
    return float4(c,index+.5*ground.a);
}

float4 asciiCell(float2 uv)
{
    float2 coord = uv*effects.yz/glyphSize();
    float4 cell = linearScene.Load(int3(floor(coord),0));
    float alpha = saturate(2*frac(cell.a));
    if (alpha <= 0) return 0;
    uint index = min(41u,(uint)cell.a);
    uint mask = glyphOptions.y ? fontGlyph(index) : glyphs[index];
    bool ink;
    float f;
    if (effects.w == 2) {
        // Collapse the 5x6 ink rows into quadrants. Keep a gap when all
        // four would be lit, so bright faces still read as discrete cells.
        const uint left = 3u | (3u<<5) | (3u<<10);
        const uint right = 28u | (28u<<5) | (28u<<10);
        uint bits = (mask & left ? 1u : 0u) | (mask & right ? 2u : 0u)
                  | (mask & (left<<15) ? 4u : 0u) | (mask & (right<<15) ? 8u : 0u);
        if (bits == 15u) bits = 7u;
        uint2 pos = (uint2)(frac(coord)*2);
        ink = ((bits >> (pos.y*2+pos.x)) & 1u) != 0;
        f = countbits(bits)*.25;
    } else {
        ink = glyphInk(mask, coord, glyphSize());
        f = countbits(mask)/35.;
    }
    float3 c = cell.rgb;
    float l = luminance(c);
    float target = l*(.82+.17*smoothstep(.15,.7,l));
    float mx = max(max(c.r,c.g),max(c.b,1e-4));
    float3 hue = c/mx;
    float gv = min(saturate(mx*lerp(2,1.3,smoothstep(.2,.7,l))),target/max(f*luminance(hue),1e-4));
    float3 stroke = hue*gv;
    float backing = clamp((target-f*luminance(stroke))/max((1-f)*l,1e-4),0,1/mx);
    // Keep glyphs distinct even on a completely white unlit surface.
    if (displayColor.w || glyphOptions.y || effects.w == 2) backing = min(backing, .45);
    float3 col = saturate(ink ? stroke : c*backing);
    if (!ink && !glyphOptions.x) return 0;
    return float4(col*alpha,alpha);
}

float4 psAscii(Compose p) : SV_Target { return asciiCell(p.uv); }
