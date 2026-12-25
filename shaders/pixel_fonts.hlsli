// Original bitmap designs. Six rows, five bits per row, low bit on the left.
// Each face has ten brightness levels followed by eight directional marks.
#define ROWS(a,b,c,d,e,f) ((a) | ((b)<<5) | ((c)<<10) | ((d)<<15) | ((e)<<20) | ((f)<<25))
static const uint fontMasks[54] = {
    // Terminal: fine monospaced punctuation and letters
    ROWS(0,0,0,0,0,4),       ROWS(0,4,0,0,4,0),
    ROWS(0,0,14,0,0,0),      ROWS(0,4,14,4,0,0),
    ROWS(0,14,0,14,0,0),     ROWS(0,17,10,4,10,17),
    ROWS(4,21,14,4,14,21),   ROWS(14,17,21,21,9,22),
    ROWS(10,31,10,10,31,10), ROWS(14,17,29,21,29,1),
    ROWS(0,0,31,0,0,0),      ROWS(0,0,3,12,16,0),
    ROWS(0,1,2,4,8,16),      ROWS(2,2,4,4,8,8),
    ROWS(4,4,4,4,4,4),       ROWS(8,8,4,4,2,2),
    ROWS(0,16,8,4,2,1),      ROWS(0,0,24,6,1,0),

    // Arcade: squared, heavy strokes with cut corners
    ROWS(0,0,0,0,6,6),       ROWS(0,0,15,0,0,0),
    ROWS(0,6,15,6,0,0),      ROWS(4,14,4,4,4,14),
    ROWS(14,17,17,17,17,14), ROWS(17,27,21,17,17,17),
    ROWS(14,27,27,31,27,27), ROWS(15,27,15,27,27,15),
    ROWS(31,27,31,27,27,31), ROWS(27,31,31,21,31,27),
    ROWS(0,0,31,31,0,0),     ROWS(0,3,15,30,24,0),
    ROWS(3,7,14,28,24,0),    ROWS(3,3,7,14,12,12),
    ROWS(6,6,6,6,6,6),       ROWS(24,24,28,14,6,6),
    ROWS(24,28,14,7,3,0),    ROWS(0,24,30,15,3,0),

    // Dots: separated matrix points, with denser lights at the top of the ramp
    ROWS(0,0,4,0,0,0),       ROWS(4,0,0,0,4,0),
    ROWS(4,0,4,0,4,0),       ROWS(17,0,0,0,17,0),
    ROWS(17,0,4,0,17,0),     ROWS(17,0,17,0,17,0),
    ROWS(17,0,21,0,17,0),    ROWS(21,0,17,0,21,0),
    ROWS(21,0,21,0,21,0),    ROWS(21,10,21,10,21,10),
    ROWS(0,0,21,0,0,0),      ROWS(0,1,4,16,0,0),
    ROWS(1,0,4,0,16,0),      ROWS(2,0,2,0,8,0),
    ROWS(4,0,4,0,4,0),       ROWS(8,0,8,0,2,0),
    ROWS(16,0,4,0,1,0),      ROWS(0,16,4,1,0,0)
};
#undef ROWS

uint fontGlyph(uint index)
{
    uint slot = index < 10 ? index : 10 + (index-10)%8;
    return fontMasks[18*(clamp(glyphOptions.y,1u,3u)-1u) + slot];
}

bool glyphInk(uint mask, float2 coord, float2 size)
{
    bool ink = false;
    if (size.y < 7) {
        // Collapse thin strokes without dropping isolated dots.
        float2 pos = floor(frac(coord)*size);
        float2 step = float2(5,6)/size;
        uint2 lo = (uint2)round(pos*step), hi = (uint2)round((pos+1)*step);
        uint bits = ((1u << (hi.x-lo.x))-1u) << lo.x;
        uint covered = 0;
        [loop] for (uint row=lo.y; row<hi.y; ++row)
            covered |= (mask >> (row*5)) & bits;
        ink = covered != 0;
    } else {
        uint2 pixel = (uint2)(frac(coord)*float2(5,7));
        ink = pixel.y < 6 && ((mask >> (pixel.y*5+pixel.x)) & 1u) != 0;
    }
    return ink;
}
