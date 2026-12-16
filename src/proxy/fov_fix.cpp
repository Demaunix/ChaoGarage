#include "fov_fix.h"
#include <math.h>
#include <string.h>

namespace ssasr {
const uint8_t kAltFovSha256[32] = {
    0x60,0xd9,0x31,0xaf,0x18,0xab,0xcb,0x2f,0x7a,0x27,0x0b,0x2b,0x61,0xf3,0x61,0x95,
    0x9f,0xe7,0xfe,0x1d,0xd7,0x07,0x3c,0xaf,0xbb,0xa9,0xfc,0x02,0x95,0x6b,0x6e,0x30
};
const uint8_t kFovHudSha256[2][32] = {
    {0xb5,0xc1,0x06,0x73,0x2b,0x3d,0xc4,0x7d,0x9a,0xa5,0xfe,0xd0,0xa1,0x98,0x85,0x92,
     0x31,0x70,0x49,0xfd,0x5e,0x12,0x51,0x18,0xf9,0x01,0x98,0xf3,0xdb,0xdd,0x6a,0xd9},
    {0x6e,0x2f,0xb1,0x48,0x3e,0x05,0x96,0xcf,0x1e,0xca,0xa6,0x35,0xd3,0x94,0x53,0xcf,
     0x0c,0x1a,0xc5,0x21,0xdb,0x17,0xcd,0x8c,0x8c,0x39,0xc3,0xd3,0xe6,0x0e,0x5f,0x53}
};

namespace {
float FromBits(uint32_t bits) { float f; memcpy(&f, &bits, 4); return f; }
/* 16:9 as the fix stores it */
const float kWide = FromBits(0x3FE38E39);
/* The screen's aspect as the game's two integers give it, rounded to a float. */
float Aspect(int32_t width, int32_t height) { return static_cast<float>(static_cast<double>(width) / height); }
}

bool FovValue(uint32_t bits, float& value) {
    const float f = FromBits(bits);
    if (isfinite(f) && f >= 0.1f && f <= 10.0f) { value = f; return true; }
    value = 1.0f; return false;
}

bool FovProjection(double y, int32_t width, int32_t height, float fov, Projection& out) {
    if (width <= 0 || height <= 0 || !isfinite(y) || !(fov > 0.0f)) return false;
    const float aspect = Aspect(width, height);
    if (aspect >= kWide) {
        /* as wide as 16:9 or wider: the height's view is kept, the sides grow */
        out.aspect = aspect;
        out.xscale = static_cast<float>(y / aspect / fov);
        out.yscale = static_cast<float>(static_cast<float>(y) / fov);
    } else {
        /* narrower: the 16:9 width's view is kept, the top and bottom grow */
        float shrink = static_cast<float>(0.5625 / (static_cast<double>(height) / width));
        if (shrink > 1.0f) shrink = 1.0f;
        out.aspect = kWide;
        out.yscale = static_cast<float>(static_cast<float>(y * shrink) / fov);
        out.xscale = static_cast<float>(y / kWide / fov);
    }
    out.znear = fov;
    return true;
}

bool FovRect(int32_t width, int32_t height, float fov, float out[4]) {
    if (width <= 0 || height <= 0 || !(fov > 0.0f)) return false;
    const float aspect = Aspect(width, height);
    const double x = (aspect < kWide ? 1.0 / aspect : 1.0) / fov;
    const double y = (aspect > kWide ? 1.0 / (static_cast<double>(aspect) / kWide) : 1.0) / fov;
    out[0] = static_cast<float>(-y); out[1] = static_cast<float>(-x);
    out[2] = static_cast<float>(y);  out[3] = static_cast<float>(x);
    return true;
}

bool FovHudOrtho(float l, float r, float b, float t, float zn, float zf, int32_t width, int32_t height, float fov,
                 float out[16]) {
    (void)zn;  /* the fix replaces the near plane with 1.0 for the HUD */
    if (width <= 0 || height <= 0 || !(fov > 0.0f)) return false;
    const double aspect = static_cast<double>(width) / height;
    const float rounded = static_cast<float>(aspect);
    /* the right edge is pushed out so the HUD keeps its 16:9 shape on wider screens */
    const double across = static_cast<double>(r) * (aspect / (rounded > kWide ? kWide : rounded) * fov);
    const float inverse_x = static_cast<float>(1.0 / (across - l));
    /* the height grows on narrower screens */
    const double narrow = 0.5625 / (static_cast<double>(height) / width);
    const double down = (static_cast<double>(t) - b) / (static_cast<float>(narrow) > 1.0f ? 1.0 : narrow) * fov;
    const float inverse_y = static_cast<float>(1.0 / down);
    const float near_plane = 1.0f;
    const float depth = static_cast<float>(1.0 / (static_cast<double>(zf) - near_plane));
    memset(out, 0, 16 * sizeof(float));
    out[0] = static_cast<float>(inverse_x * 2.0);
    out[5] = static_cast<float>(inverse_y * 2.0);
    out[10] = depth;
    out[12] = static_cast<float>(-((static_cast<double>(l) + r) * inverse_x));
    out[13] = static_cast<float>(-((static_cast<double>(b) + t) * inverse_y));
    out[14] = static_cast<float>(-static_cast<double>(depth) * near_plane);
    out[15] = 1.0f;
    return true;
}

bool PatchFovSites(uint8_t* text, uint32_t text_va, size_t text_size, uint32_t projection_stub, uint32_t rect_stub) {
    struct Site { uint32_t va, size, stub; };
    const Site sites[2] = {{kProjectionHookVa, kProjectionHookSize, projection_stub}, {kRectHookVa, kRectHookSize, rect_stub}};
    for (const Site& s : sites)
        if (!text || s.va < text_va || static_cast<uint64_t>(s.va) + s.size > static_cast<uint64_t>(text_va) + text_size) return false;
    for (const Site& s : sites) {
        uint8_t* p = text + (s.va - text_va);
        const uint32_t distance = s.stub - (s.va + 5);
        p[0] = 0xE9; memcpy(p + 1, &distance, 4);
        for (uint32_t i = 5; i < s.size; ++i) p[i] = 0x90;
    }
    return true;
}
}
