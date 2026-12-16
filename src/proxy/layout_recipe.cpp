#include "layout_recipe.h"
#include <string.h>

namespace ssasr {
const uint8_t kAltSha256[32] = {
    0x9e,0x5b,0x81,0x44,0xc6,0xd3,0xa2,0x37,0xd3,0x92,0x0a,0xb4,0x3b,0xc6,0xf8,0x0a,
    0xf1,0x11,0xef,0x9c,0x2d,0x7e,0x9b,0x4c,0x94,0x95,0x3e,0x0e,0x2c,0xec,0x1d,0xba
};
const uint8_t kSteamTextSha256[32] = {
    0x9f,0x5e,0xa9,0x12,0x07,0xb9,0x94,0x7e,0x69,0x38,0x8c,0x96,0x66,0x9e,0x6b,0x32,
    0xd6,0x36,0x41,0x03,0x53,0x0a,0x0b,0x7b,0x6c,0x74,0x6f,0xd0,0x18,0x8b,0xc5,0x32
};
const uint8_t kSteamPsfdSha256[32] = {
    0xdc,0x85,0xae,0x74,0xc0,0xd3,0x13,0x3c,0xed,0xf8,0x13,0x27,0x85,0xaf,0x1b,0xbe,
    0x25,0xc5,0xfc,0x46,0xfa,0x94,0x49,0x05,0xab,0xe7,0xba,0xde,0x75,0xec,0x37,0x73
};

namespace {
/* MSVC's alignment fillers by length (the same table as the offline generator's). */
const char* const kFiller[16] = {
    nullptr, "\x90", "\x8b\xff", "\x8d\x49\x00", "\x8d\x64\x24\x00", "\x8d\x64\x24\x00\x90", "\x8d\x9b\x00\x00\x00\x00",
    "\x8d\xa4\x24\x00\x00\x00\x00", "\x8d\xa4\x24\x00\x00\x00\x00\x90", "\x8d\xa4\x24\x00\x00\x00\x00\x8b\xff",
    "\x8d\xa4\x24\x00\x00\x00\x00\x8d\x49\x00", "\x8d\xa4\x24\x00\x00\x00\x00\x8d\x64\x24\x00",
    "\x8d\xa4\x24\x00\x00\x00\x00\x8d\x64\x24\x00\x90", "\x8d\xa4\x24\x00\x00\x00\x00\x8d\x9b\x00\x00\x00\x00",
    "\x8d\xa4\x24\x00\x00\x00\x00\x8d\xa4\x24\x00\x00\x00\x00",
    "\x8d\xa4\x24\x00\x00\x00\x00\x8d\xa4\x24\x00\x00\x00\x00\x90"
};
enum : BYTE { kCopy = 1, kXor = 2, kBranch = 3, kFill = 4, kInt3 = 5, kDword = 6 };
enum : BYTE { kCall, kJmpShort, kJmpLong, kJccShort, kJccLong, kShortOp };

struct Reader {
    const BYTE* p; size_t left;
    bool u8(uint32_t& v) { if (left < 1) return false; v = *p; ++p; --left; return true; }
    bool u16(uint32_t& v) { if (left < 2) return false; v = p[0] | (p[1] << 8); p += 2; left -= 2; return true; }
    bool u32(uint32_t& v) {
        if (left < 4) return false;
        v = static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) | (static_cast<uint32_t>(p[2]) << 16) |
            (static_cast<uint32_t>(p[3]) << 24);
        p += 4; left -= 4; return true;
    }
    bool bytes(const BYTE*& out, size_t n) { if (left < n) return false; out = p; p += n; left -= n; return true; }
};

struct Writer {
    BYTE* text; BYTE* psfd;
    /* Where n bytes at va may be written, or null. */
    BYTE* at(uint32_t va, size_t n, LayoutResult& why) const {
        if (n == 0 || n > 0x100000) { why = LayoutResult::BadRecipe; return nullptr; }
        const uint64_t end = static_cast<uint64_t>(va) + n;
        if (end > kKeepFrom && va < kKeepTo) { why = LayoutResult::KeepRange; return nullptr; }
        if (va >= kTextVa && end <= static_cast<uint64_t>(kTextVa) + kTextSize) return text + (va - kTextVa);
        if (va >= kPsfdVa && end <= static_cast<uint64_t>(kPsfdVa) + kPsfdSize) return psfd + (va - kPsfdVa);
        why = LayoutResult::OutOfBounds; return nullptr;
    }
};

const BYTE* Source(const LayoutSource (&sources)[3], uint32_t va, size_t n) {
    for (const auto& s : sources) {
        if (va >= s.va && static_cast<uint64_t>(va) + n <= static_cast<uint64_t>(s.va) + s.size) return s.bytes + (va - s.va);
    }
    return nullptr;
}

void Put32(BYTE* p, uint32_t v) { p[0] = BYTE(v); p[1] = BYTE(v >> 8); p[2] = BYTE(v >> 16); p[3] = BYTE(v >> 24); }
}

LayoutResult ApplyLayoutRecipe(const BYTE* recipe, size_t size, const LayoutSource (&sources)[3], BYTE* text, BYTE* psfd) {
    if (!recipe || !text || !psfd || size < 76 || memcmp(recipe, "CGLR", 4) != 0) return LayoutResult::BadRecipe;
    Reader r{recipe + 4, size - 4};
    uint32_t version = 0, reserved = 0, count = 0;
    if (!r.u16(version) || !r.u16(reserved) || !r.u32(count) || version != 1 || reserved != 0) return LayoutResult::BadRecipe;
    const BYTE* hashes = nullptr;
    if (!r.bytes(hashes, 64)) return LayoutResult::BadRecipe;
    if (memcmp(hashes, kSteamTextSha256, 32) != 0 || memcmp(hashes + 32, kSteamPsfdSha256, 32) != 0)
        return LayoutResult::WrongHashes;
    const Writer w{text, psfd};
    LayoutResult why = LayoutResult::BadRecipe;
    for (uint32_t k = 0; k < count; ++k) {
        uint32_t code = 0, dst = 0;
        if (!r.u8(code) || !r.u32(dst)) return LayoutResult::BadRecipe;
        switch (code) {
        case kCopy: {
            uint32_t src = 0, n = 0;
            if (!r.u32(src) || !r.u32(n)) return LayoutResult::BadRecipe;
            BYTE* out = w.at(dst, n, why); if (!out) return why;
            const BYTE* in = Source(sources, src, n); if (!in) return LayoutResult::OutOfBounds;
            memcpy(out, in, n);
            break;
        }
        case kXor: {
            uint32_t src = 0, n = 0; const BYTE* mask = nullptr;
            if (!r.u32(src) || !r.u8(n) || !r.bytes(mask, n)) return LayoutResult::BadRecipe;
            BYTE* out = w.at(dst, n, why); if (!out) return why;
            const BYTE* in = Source(sources, src, n); if (!in) return LayoutResult::OutOfBounds;
            for (uint32_t i = 0; i < n; ++i) out[i] = static_cast<BYTE>(in[i] ^ mask[i]);
            break;
        }
        case kBranch: {
            uint32_t kind = 0, cc = 0, target = 0;
            if (!r.u8(kind) || !r.u8(cc) || !r.u32(target)) return LayoutResult::BadRecipe;
            const size_t n = kind == kCall || kind == kJmpLong ? 5 : kind == kJccLong ? 6 : 2;
            if (kind > kShortOp || ((kind == kJccShort || kind == kJccLong) && cc > 15)) return LayoutResult::BadRecipe;
            BYTE* out = w.at(dst, n, why); if (!out) return why;
            const int64_t d = static_cast<int64_t>(target) - (static_cast<int64_t>(dst) + static_cast<int64_t>(n));
            if (n == 2) {
                if (d < -128 || d > 127) return LayoutResult::BadRecipe;
                out[0] = static_cast<BYTE>(kind == kJmpShort ? 0xEB : kind == kJccShort ? 0x70 | cc : cc);
                out[1] = static_cast<BYTE>(d & 0xFF);
            } else if (n == 5) {
                out[0] = kind == kCall ? 0xE8 : 0xE9; Put32(out + 1, static_cast<uint32_t>(d));
            } else {
                out[0] = 0x0F; out[1] = static_cast<BYTE>(0x80 | cc); Put32(out + 2, static_cast<uint32_t>(d));
            }
            break;
        }
        case kFill: {
            uint32_t n = 0;
            if (!r.u8(n) || n < 1 || n > 15) return LayoutResult::BadRecipe;
            BYTE* out = w.at(dst, n, why); if (!out) return why;
            memcpy(out, kFiller[n], n);
            break;
        }
        case kInt3: {
            uint32_t n = 0;
            if (!r.u32(n)) return LayoutResult::BadRecipe;
            BYTE* out = w.at(dst, n, why); if (!out) return why;
            memset(out, 0xCC, n);
            break;
        }
        case kDword: {
            uint32_t value = 0;
            if (!r.u32(value)) return LayoutResult::BadRecipe;
            BYTE* out = w.at(dst, 4, why); if (!out) return why;
            Put32(out, value);
            break;
        }
        default: return LayoutResult::BadRecipe;
        }
    }
    return r.left == 0 ? LayoutResult::Applied : LayoutResult::BadRecipe;
}
}
