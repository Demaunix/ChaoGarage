// The layout recipe engine for the other PC build (src/proxy/layout_recipe.cpp): every operation on synthetic sections, every refusal, and the
// shipped recipe file. Usage: test_layout <layout_alt.bin> [<executable of the other PC build>]. With that executable, the recipe is applied to
// its sections and both results must equal the Steam build's section hashes. The FOV fix's behaviour (fov_fix.h) always; its pre-step
// (layout_alt_fov.bin next to the recipe) against the FOV-fixed executable when CHAOGARAGE_ALT_FOV_EXE names one. No game is started.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <bcrypt.h>
#include <stdio.h>
#include <string.h>
#include <string>
#include <vector>
#include <math.h>
#include <stdlib.h>
#include "layout_recipe.h"
#include "fov_fix.h"

using ssasr::LayoutResult;
static unsigned passed = 0;
#define CHECK(x) do { if (!(x)) { printf("FAIL %s:%d: %s\n",__FILE__,__LINE__,#x); return false; } } while (0)

struct Recipe {
    std::vector<BYTE> b; uint32_t count = 0;
    Recipe() {
        const BYTE head[] = {'C','G','L','R',1,0,0,0,0,0,0,0};
        b.assign(head, head + sizeof(head));
        b.insert(b.end(), ssasr::kSteamTextSha256, ssasr::kSteamTextSha256 + 32);
        b.insert(b.end(), ssasr::kSteamPsfdSha256, ssasr::kSteamPsfdSha256 + 32);
    }
    void u8(uint32_t v) { b.push_back(BYTE(v)); }
    void u32(uint32_t v) { for (int i = 0; i < 4; ++i) b.push_back(BYTE(v >> (8 * i))); }
    void op(uint32_t code, uint32_t dst) { u8(code); u32(dst); ++count; }
    std::vector<BYTE> done() const { std::vector<BYTE> out = b; for (int i = 0; i < 4; ++i) out[8 + i] = BYTE(count >> (8 * i)); return out; }
};

struct Sections {
    std::vector<BYTE> text, secu, psfd, out_text, out_psfd;
    ssasr::LayoutSource src[3];
    Sections() : text(ssasr::kTextSize), secu(ssasr::kSecuSize), psfd(ssasr::kPsfdSize) {
        for (size_t i = 0; i < text.size(); ++i) text[i] = BYTE(i * 7 + 1);
        for (size_t i = 0; i < secu.size(); ++i) secu[i] = BYTE(i * 13 + 5);
        for (size_t i = 0; i < psfd.size(); ++i) psfd[i] = BYTE(i * 3 + 9);
        src[0] = {ssasr::kTextVa, text.data(), text.size()};
        src[1] = {ssasr::kSecuVa, secu.data(), secu.size()};
        src[2] = {ssasr::kPsfdVa, psfd.data(), psfd.size()};
    }
    LayoutResult Run(const std::vector<BYTE>& recipe) {
        out_text = text; out_psfd = psfd;
        return ssasr::ApplyLayoutRecipe(recipe.data(), recipe.size(), src, out_text.data(), out_psfd.data());
    }
    const BYTE* T(uint32_t va) const { return out_text.data() + (va - ssasr::kTextVa); }
    const BYTE* P(uint32_t va) const { return out_psfd.data() + (va - ssasr::kPsfdVa); }
};

bool Operations() {
    Sections s;
    Recipe r;
    r.op(1, 0x401100); r.u32(0xEF8010); r.u32(8);                     // COPY from .secu
    r.op(2, 0x401200); r.u32(0x401300); r.u8(3); r.u8(0xFF); r.u8(0x00); r.u8(0x0F);  // XOR
    r.op(3, 0x401400); r.u8(0); r.u8(0); r.u32(0x402000);             // call
    r.op(3, 0x401410); r.u8(1); r.u8(0); r.u32(0x401400);             // jmp short back
    r.op(3, 0x401420); r.u8(2); r.u8(0); r.u32(0x500000);             // jmp long
    r.op(3, 0x401430); r.u8(3); r.u8(4); r.u32(0x401440);             // je short
    r.op(3, 0x401450); r.u8(4); r.u8(4); r.u32(0x400F00);             // je long, backwards
    r.op(3, 0x401460); r.u8(5); r.u8(0xE2); r.u32(0x401460);          // loop to itself
    r.op(4, 0x401470); r.u8(6);                                       // filler of 6
    r.op(5, 0x401480); r.u32(3);                                      // int3 x3
    r.op(6, 0x401490); r.u32(0x401234);                               // jump-table dword
    r.op(1, 0x67B010); r.u32(0x401000); r.u32(4);                     // write into PSFD00 from .text
    CHECK(s.Run(r.done()) == LayoutResult::Applied); ++passed;
    CHECK(memcmp(s.T(0x401100), s.secu.data() + 0x10, 8) == 0); ++passed;
    const BYTE* x = s.text.data() + 0x300;
    CHECK(s.T(0x401200)[0] == BYTE(x[0] ^ 0xFF) && s.T(0x401200)[1] == x[1] && s.T(0x401200)[2] == BYTE(x[2] ^ 0x0F)); ++passed;
    const BYTE call[] = {0xE8, 0xFB, 0x0B, 0x00, 0x00}; CHECK(memcmp(s.T(0x401400), call, 5) == 0); ++passed;
    const BYTE jmp8[] = {0xEB, 0xEE}; CHECK(memcmp(s.T(0x401410), jmp8, 2) == 0); ++passed;
    const BYTE jmp32[] = {0xE9, 0xDB, 0xEB, 0x0F, 0x00}; CHECK(memcmp(s.T(0x401420), jmp32, 5) == 0); ++passed;
    const BYTE je8[] = {0x74, 0x0E}; CHECK(memcmp(s.T(0x401430), je8, 2) == 0); ++passed;
    const BYTE je32[] = {0x0F, 0x84, 0xAA, 0xFA, 0xFF, 0xFF}; CHECK(memcmp(s.T(0x401450), je32, 6) == 0); ++passed;
    const BYTE loop8[] = {0xE2, 0xFE}; CHECK(memcmp(s.T(0x401460), loop8, 2) == 0); ++passed;
    const BYTE fill6[] = {0x8D, 0x9B, 0, 0, 0, 0}; CHECK(memcmp(s.T(0x401470), fill6, 6) == 0); ++passed;
    CHECK(s.T(0x401480)[0] == 0xCC && s.T(0x401480)[2] == 0xCC && s.T(0x401480)[3] == s.text[0x483]); ++passed;
    const BYTE dword[] = {0x34, 0x12, 0x40, 0x00}; CHECK(memcmp(s.T(0x401490), dword, 4) == 0); ++passed;
    CHECK(memcmp(s.P(0x67B010), s.text.data(), 4) == 0); ++passed;
    /* untouched bytes stay as they were */
    CHECK(s.T(0x401000)[0] == s.text[0] && s.T(0x4014A0)[0] == s.text[0x4A0]); ++passed;
    return true;
}

LayoutResult One(void (*build)(Recipe&), bool keep_count = true) {
    Sections s; Recipe r; build(r);
    std::vector<BYTE> blob = r.done();
    if (!keep_count) blob[8] = BYTE(blob[8] + 1);
    return s.Run(blob);
}

bool Refusals() {
    Sections s;
    std::vector<BYTE> blob = Recipe().done();
    CHECK(s.Run(blob) == LayoutResult::Applied); ++passed;                    /* an empty recipe changes nothing */
    CHECK(s.out_text == s.text && s.out_psfd == s.psfd); ++passed;
    auto bad = blob; bad[0] = 'X'; CHECK(s.Run(bad) == LayoutResult::BadRecipe); ++passed;
    bad = blob; bad[4] = 2; CHECK(s.Run(bad) == LayoutResult::BadRecipe); ++passed;
    bad = blob; bad[12] ^= 1; CHECK(s.Run(bad) == LayoutResult::WrongHashes); ++passed;
    bad = blob; bad[12 + 32] ^= 1; CHECK(s.Run(bad) == LayoutResult::WrongHashes); ++passed;
    bad = blob; bad.push_back(0); CHECK(s.Run(bad) == LayoutResult::BadRecipe); ++passed;      /* trailing byte */
    bad.assign(blob.begin(), blob.begin() + 40); CHECK(s.Run(bad) == LayoutResult::BadRecipe); ++passed;  /* cut header */
    CHECK(ssasr::ApplyLayoutRecipe(nullptr, 0, s.src, s.out_text.data(), s.out_psfd.data()) == LayoutResult::BadRecipe); ++passed;
    CHECK(One([](Recipe& r) { r.op(1, 0x401000); r.u32(0x401100); r.u32(4); }, false) == LayoutResult::BadRecipe); ++passed;  /* count too high */
    CHECK(One([](Recipe& r) { r.op(9, 0x401000); }) == LayoutResult::BadRecipe); ++passed;                    /* unknown op */
    CHECK(One([](Recipe& r) { r.op(1, 0x648F30); r.u32(0x401100); r.u32(2); }) == LayoutResult::KeepRange); ++passed;
    CHECK(One([](Recipe& r) { r.op(5, 0x649100); r.u32(1); }) == LayoutResult::KeepRange); ++passed;
    CHECK(One([](Recipe& r) { r.op(6, 0x6491FE); r.u32(0); }) == LayoutResult::KeepRange); ++passed;          /* straddles the end */
    CHECK(One([](Recipe& r) { r.op(5, 0x648EFF); r.u32(1); }) == LayoutResult::Applied); ++passed;           /* just before it */
    CHECK(One([](Recipe& r) { r.op(5, 0x400FFF); r.u32(1); }) == LayoutResult::OutOfBounds); ++passed;
    CHECK(One([](Recipe& r) { r.op(5, ssasr::kTextVa + ssasr::kTextSize - 1); r.u32(2); }) == LayoutResult::OutOfBounds); ++passed;
    CHECK(One([](Recipe& r) { r.op(5, ssasr::kPsfdVa + ssasr::kPsfdSize); r.u32(1); }) == LayoutResult::OutOfBounds); ++passed;
    CHECK(One([](Recipe& r) { r.op(6, 0x6E9000); r.u32(0); }) == LayoutResult::OutOfBounds); ++passed;       /* .rdata/.data never */
    CHECK(One([](Recipe& r) { r.op(1, 0x401000); r.u32(0x6E9000); r.u32(4); }) == LayoutResult::OutOfBounds); ++passed;  /* source not a section */
    CHECK(One([](Recipe& r) { r.op(1, 0x401000); r.u32(ssasr::kSecuVa + ssasr::kSecuSize - 2); r.u32(4); }) == LayoutResult::OutOfBounds); ++passed;
    CHECK(One([](Recipe& r) { r.op(1, 0x401000); r.u32(0x401100); r.u32(0); }) == LayoutResult::BadRecipe); ++passed;
    CHECK(One([](Recipe& r) { r.op(5, 0x401000); r.u32(0xFFFFFFF0); }) == LayoutResult::BadRecipe); ++passed;
    CHECK(One([](Recipe& r) { r.op(3, 0x401000); r.u8(1); r.u8(0); r.u32(0x401200); }) == LayoutResult::BadRecipe); ++passed;  /* short out of range */
    CHECK(One([](Recipe& r) { r.op(3, 0x401000); r.u8(6); r.u8(0); r.u32(0x401000); }) == LayoutResult::BadRecipe); ++passed;  /* unknown kind */
    CHECK(One([](Recipe& r) { r.op(3, 0x401000); r.u8(3); r.u8(16); r.u32(0x401000); }) == LayoutResult::BadRecipe); ++passed; /* bad condition */
    CHECK(One([](Recipe& r) { r.op(4, 0x401000); r.u8(0); }) == LayoutResult::BadRecipe); ++passed;
    CHECK(One([](Recipe& r) { r.op(4, 0x401000); r.u8(16); }) == LayoutResult::BadRecipe); ++passed;
    CHECK(One([](Recipe& r) { r.op(2, 0x401000); r.u32(0x401100); r.u8(4); r.u8(1); }) == LayoutResult::BadRecipe); ++passed;  /* mask cut */
    return true;
}

bool ReadFile(const char* path, std::vector<BYTE>& out) {
    FILE* f = nullptr;
    if (fopen_s(&f, path, "rb") || !f) return false;
    fseek(f, 0, SEEK_END); const long n = ftell(f); fseek(f, 0, SEEK_SET);
    out.resize(static_cast<size_t>(n));
    const bool ok = n > 0 && fread(out.data(), 1, out.size(), f) == out.size();
    fclose(f); return ok;
}
bool Sha256(const BYTE* data, size_t size, BYTE out[32]) {
    BCRYPT_ALG_HANDLE a = nullptr; BCRYPT_HASH_HANDLE h = nullptr;
    bool ok = BCryptOpenAlgorithmProvider(&a, BCRYPT_SHA256_ALGORITHM, nullptr, 0) >= 0;
    if (ok) ok = BCryptCreateHash(a, &h, nullptr, 0, nullptr, 0, 0) >= 0;
    if (ok) ok = BCryptHashData(h, const_cast<PUCHAR>(data), static_cast<ULONG>(size), 0) >= 0;
    if (ok) ok = BCryptFinishHash(h, out, 32, 0) >= 0;
    if (h) BCryptDestroyHash(h);
    if (a) BCryptCloseAlgorithmProvider(a, 0);
    return ok;
}

/* The shipped recipe: well formed, every write inside the two sections and outside the start-up code, every read inside
   the three sources (checked on zero-filled sections). With that executable: both results match the Steam hashes, and a
   one-byte change to the recipe or the executable is caught by those hashes. */
bool Shipped(const char* recipe_path, const char* exe_path) {
    std::vector<BYTE> recipe; CHECK(ReadFile(recipe_path, recipe)); ++passed;
    {
        std::vector<BYTE> t(ssasr::kTextSize), x(ssasr::kSecuSize), p(ssasr::kPsfdSize), ot(t.size()), op(p.size());
        ssasr::LayoutSource src[3] = {{ssasr::kTextVa, t.data(), t.size()}, {ssasr::kSecuVa, x.data(), x.size()},
                                      {ssasr::kPsfdVa, p.data(), p.size()}};
        CHECK(ssasr::ApplyLayoutRecipe(recipe.data(), recipe.size(), src, ot.data(), op.data()) == LayoutResult::Applied); ++passed;
    }
    if (!exe_path) { printf("note: no other PC build's executable given; the recipe's results were not hashed\n"); return true; }
    std::vector<BYTE> exe; CHECK(ReadFile(exe_path, exe)); ++passed;
    BYTE h[32]; CHECK(Sha256(exe.data(), exe.size(), h) && memcmp(h, ssasr::kAltSha256, 32) == 0); ++passed;
    auto run = [&](const std::vector<BYTE>& file, const std::vector<BYTE>& rec, bool& match) -> bool {
        const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(file.data());
        const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS32*>(file.data() + dos->e_lfanew);
        const auto* sec = IMAGE_FIRST_SECTION(nt);
        std::vector<BYTE> parts[3];
        const char* names[3] = {".text", ".secu", "PSFD00"};
        const uint32_t vas[3] = {ssasr::kTextVa, ssasr::kSecuVa, ssasr::kPsfdVa};
        const uint32_t sizes[3] = {ssasr::kTextSize, ssasr::kSecuSize, ssasr::kPsfdSize};
        for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i)
            for (int k = 0; k < 3; ++k)
                if (strncmp(reinterpret_cast<const char*>(sec[i].Name), names[k], 8) == 0) {
                    parts[k].assign(sizes[k], 0);
                    memcpy(parts[k].data(), file.data() + sec[i].PointerToRawData, min(sizes[k], sec[i].SizeOfRawData));
                }
        for (auto& part : parts) if (part.empty()) return false;
        ssasr::LayoutSource src[3];
        for (int k = 0; k < 3; ++k) src[k] = {vas[k], parts[k].data(), parts[k].size()};
        std::vector<BYTE> ot = parts[0], op = parts[2];
        match = false;
        if (ssasr::ApplyLayoutRecipe(rec.data(), rec.size(), src, ot.data(), op.data()) != LayoutResult::Applied) return true;
        BYTE a[32], b[32];
        if (!Sha256(ot.data(), ot.size(), a) || !Sha256(op.data(), op.size(), b)) return false;
        match = memcmp(a, ssasr::kSteamTextSha256, 32) == 0 && memcmp(b, ssasr::kSteamPsfdSha256, 32) == 0;
        return true;
    };
    bool match = false;
    CHECK(run(exe, recipe, match) && match); ++passed;
    auto planted = recipe; planted[planted.size() / 2] ^= 0x01;
    CHECK(run(exe, planted, match) && !match); ++passed;
    auto changed = exe; changed[0x400 + (0x649000 - ssasr::kTextVa)] ^= 0x01;   /* in the start-up range: never written */
    CHECK(run(changed, recipe, match) && !match); ++passed;
    auto large = exe; large[0x116] |= 0x20;                 /* the large-address byte: header only, the code is the same */
    CHECK(run(large, recipe, match) && match); ++passed;
    return true;
}

/* ---- The FOV fix's behaviour (fov_fix.h): the arithmetic, worked out by hand from what the fix does, and the two jumps ---- */
bool Near(double a, double b) { return fabs(a - b) <= 1e-6 * (fabs(b) > 1.0 ? fabs(b) : 1.0); }
bool Fov() {
    float v = 0;
    CHECK(ssasr::FovValue(0x3F800000, v) && v == 1.0f); ++passed;
    CHECK(ssasr::FovValue(0x3F99999A, v) && Near(v, 1.2)); ++passed;
    CHECK(!ssasr::FovValue(0, v) && v == 1.0f); ++passed;                 /* zero, not a number, too big: 1.0 */
    CHECK(!ssasr::FovValue(0x7FC00000, v) && v == 1.0f); ++passed;
    CHECK(!ssasr::FovValue(0x41300000, v) && v == 1.0f); ++passed;
    ssasr::Projection p{};
    /* 16:9: the game's own projection, the near plane becomes the FOV value */
    CHECK(ssasr::FovProjection(1.0, 1280, 720, 1.0f, p) && Near(p.xscale, 0.5625) && p.yscale == 1.0f && Near(p.aspect, 16.0 / 9) && p.znear == 1.0f); ++passed;
    /* 4:3: the 16:9 width's view, more at the top and bottom */
    CHECK(ssasr::FovProjection(1.0, 1024, 768, 1.0f, p) && Near(p.xscale, 0.5625) && Near(p.yscale, 0.75) && Near(p.aspect, 16.0 / 9)); ++passed;
    /* 21:9 (2560x1080): the height's view, more at the sides */
    CHECK(ssasr::FovProjection(1.0, 2560, 1080, 1.0f, p) && Near(p.xscale, 0.421875) && p.yscale == 1.0f && Near(p.aspect, 2560.0 / 1080)); ++passed;
    /* the FOV value zooms out and is the near plane */
    CHECK(ssasr::FovProjection(2.0, 1280, 720, 2.0f, p) && Near(p.xscale, 0.5625) && p.yscale == 1.0f && p.znear == 2.0f); ++passed;
    CHECK(!ssasr::FovProjection(1.0, 0, 720, 1.0f, p) && !ssasr::FovProjection(1.0, 1280, -1, 1.0f, p)); ++passed;
    float r[4] = {};
    CHECK(ssasr::FovRect(1280, 720, 1.0f, r) && r[0] == -1.0f && r[1] == -1.0f && r[2] == 1.0f && r[3] == 1.0f); ++passed;
    CHECK(ssasr::FovRect(1024, 768, 1.0f, r) && Near(r[0], -1) && Near(r[1], -0.75) && Near(r[2], 1) && Near(r[3], 0.75)); ++passed;
    CHECK(ssasr::FovRect(2560, 1080, 1.0f, r) && Near(r[0], -0.75) && Near(r[1], -1) && Near(r[2], 0.75) && Near(r[3], 1)); ++passed;
    CHECK(ssasr::FovRect(1280, 720, 2.0f, r) && Near(r[0], -0.5) && Near(r[1], -0.5) && Near(r[2], 0.5) && Near(r[3], 0.5)); ++passed;
    float m[16] = {};
    /* the HUD at 16:9: the plain screen matrix, with the near plane 1.0 */
    CHECK(ssasr::FovHudOrtho(0, 1280, 720, 0, 0, 100, 1280, 720, 1.0f, m) && Near(m[0], 2.0 / 1280) && Near(m[5], -2.0 / 720) &&
          Near(m[10], 1.0 / 99) && Near(m[12], -1) && Near(m[13], 1) && Near(m[14], -1.0 / 99) && m[15] == 1.0f &&
          m[1] == 0 && m[4] == 0 && m[11] == 0); ++passed;
    /* 21:9: the right edge pushed out by 4/3, so the HUD keeps its 16:9 shape */
    CHECK(ssasr::FovHudOrtho(0, 1280, 720, 0, 0, 100, 2560, 1080, 1.0f, m) && Near(m[0], 2.0 / (1280 * 4.0 / 3)) &&
          Near(m[12], -0.75) && Near(m[5], -2.0 / 720) && Near(m[13], 1)); ++passed;
    /* 4:3: the height grows by 4/3 */
    CHECK(ssasr::FovHudOrtho(0, 1280, 720, 0, 0, 100, 1024, 768, 1.0f, m) && Near(m[0], 2.0 / 1280) && Near(m[5], -2.0 / 960) &&
          Near(m[13], 0.75)); ++passed;
    /* the second HUD file's FOV value scales both */
    CHECK(ssasr::FovHudOrtho(0, 1280, 720, 0, 0, 100, 1280, 720, 2.0f, m) && Near(m[0], 2.0 / 2560) && Near(m[12], -0.5) &&
          Near(m[5], -2.0 / 1440) && Near(m[13], 0.5)); ++passed;
    /* the two jumps: 15 bytes change, nothing else; out of range is refused */
    std::vector<BYTE> text(ssasr::kTextSize, 0x5A), before = text;
    CHECK(ssasr::PatchFovSites(text.data(), ssasr::kTextVa, text.size(), 0x10001000, 0x10002000)); ++passed;
    size_t changed = 0;
    for (size_t i = 0; i < text.size(); ++i) changed += text[i] != before[i];
    CHECK(changed == 15); ++passed;
    const BYTE* a = text.data() + (ssasr::kProjectionHookVa - ssasr::kTextVa);
    const BYTE* b = text.data() + (ssasr::kRectHookVa - ssasr::kTextVa);
    uint32_t da = 0, db = 0; memcpy(&da, a + 1, 4); memcpy(&db, b + 1, 4);
    CHECK(a[0] == 0xE9 && da == 0x10001000u - (ssasr::kProjectionHookVa + 5) && a[5] == 0x90 && a[6] == 0x90); ++passed;
    CHECK(b[0] == 0xE9 && db == 0x10002000u - (ssasr::kRectHookVa + 5) && b[5] == 0x90 && b[6] == 0x90 && b[7] == 0x90); ++passed;
    CHECK(!ssasr::PatchFovSites(text.data(), ssasr::kTextVa, 0x10000, 1, 2)); ++passed;
    return true;
}

/* The FOV-fixed executable (given by CHAOGARAGE_ALT_FOV_EXE): the pre-step then the layout recipe give both Steam hashes for any
   FOV value; a one-byte change to the pre-step is caught; after the two jumps the rebuilt .text differs from the Steam layout
   in exactly those 15 bytes. */
bool ShippedFov(const char* pre_path, const char* recipe_path, const char* exe_path) {
    std::vector<BYTE> pre, recipe; CHECK(ReadFile(pre_path, pre) && ReadFile(recipe_path, recipe)); ++passed;
    {
        std::vector<BYTE> t(ssasr::kTextSize), x(ssasr::kSecuSize), p(ssasr::kPsfdSize), ot(t.size()), op(p.size());
        ssasr::LayoutSource src[3] = {{ssasr::kTextVa, t.data(), t.size()}, {ssasr::kSecuVa, x.data(), x.size()},
                                      {ssasr::kPsfdVa, p.data(), p.size()}};
        CHECK(ssasr::ApplyLayoutRecipe(pre.data(), pre.size(), src, ot.data(), op.data()) == LayoutResult::Applied); ++passed;
    }
    if (!exe_path) { printf("note: no FOV-fixed executable given; the pre-step's results were not hashed\n"); return true; }
    std::vector<BYTE> exe; CHECK(ReadFile(exe_path, exe)); ++passed;
    BYTE h[32]; CHECK(Sha256(exe.data(), exe.size(), h) && memcmp(h, ssasr::kAltFovSha256, 32) == 0); ++passed;
    CHECK(exe[0x116] == 0x03 && exe.size() > ssasr::kFovValueFileOffset + 4); ++passed;   /* stock large-address byte */
    uint32_t value = 0; memcpy(&value, exe.data() + ssasr::kFovValueFileOffset, 4);
    CHECK(value == ssasr::kFovValueDefault); ++passed;
    auto run = [&](const std::vector<BYTE>& file, const std::vector<BYTE>& pre_rec, bool& match, std::vector<BYTE>* text_out) -> bool {
        const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(file.data());
        const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS32*>(file.data() + dos->e_lfanew);
        const auto* sec = IMAGE_FIRST_SECTION(nt);
        std::vector<BYTE> parts[3];
        const char* names[3] = {".text", ".secu", "PSFD00"};
        const uint32_t vas[3] = {ssasr::kTextVa, ssasr::kSecuVa, ssasr::kPsfdVa};
        const uint32_t sizes[3] = {ssasr::kTextSize, ssasr::kSecuSize, ssasr::kPsfdSize};
        for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i)
            for (int k = 0; k < 3; ++k)
                if (strncmp(reinterpret_cast<const char*>(sec[i].Name), names[k], 8) == 0) {
                    parts[k].assign(sizes[k], 0);
                    memcpy(parts[k].data(), file.data() + sec[i].PointerToRawData, min(sizes[k], sec[i].SizeOfRawData));
                }
        for (auto& part : parts) if (part.empty()) return false;
        ssasr::LayoutSource src[3];
        for (int k = 0; k < 3; ++k) src[k] = {vas[k], parts[k].data(), parts[k].size()};
        /* as the proxy does: the pre-step into a copy of .text, which the layout recipe then reads instead */
        std::vector<BYTE> plain = parts[0], scratch = parts[2];
        match = false;
        if (ssasr::ApplyLayoutRecipe(pre_rec.data(), pre_rec.size(), src, plain.data(), scratch.data()) != LayoutResult::Applied) return true;
        src[0].bytes = plain.data();
        std::vector<BYTE> ot = plain, op = parts[2];
        if (ssasr::ApplyLayoutRecipe(recipe.data(), recipe.size(), src, ot.data(), op.data()) != LayoutResult::Applied) return true;
        BYTE a[32], b[32];
        if (!Sha256(ot.data(), ot.size(), a) || !Sha256(op.data(), op.size(), b)) return false;
        match = memcmp(a, ssasr::kSteamTextSha256, 32) == 0 && memcmp(b, ssasr::kSteamPsfdSha256, 32) == 0;
        if (text_out) *text_out = ot;
        return true;
    };
    bool match = false; std::vector<BYTE> steam;
    CHECK(run(exe, pre, match, &steam) && match); ++passed;
    auto other = exe; const BYTE wide[4] = {0x9A, 0x99, 0x99, 0x3F};   /* the user's own FOV value (1.2) */
    memcpy(other.data() + ssasr::kFovValueFileOffset, wide, 4);
    CHECK(run(other, pre, match, nullptr) && match); ++passed;
    auto planted = pre; planted[planted.size() - 3] ^= 0x01;
    CHECK(run(exe, planted, match, nullptr) && !match); ++passed;
    CHECK(run(exe, recipe, match, nullptr) && !match); ++passed;        /* without the pre-step the hashes do not match */
    auto hooked = steam;
    CHECK(ssasr::PatchFovSites(hooked.data(), ssasr::kTextVa, hooked.size(), 0x10001000, 0x10002000)); ++passed;
    size_t changed = 0, outside = 0;
    for (size_t i = 0; i < hooked.size(); ++i) {
        if (hooked[i] == steam[i]) continue;
        ++changed;
        const uint32_t va = ssasr::kTextVa + static_cast<uint32_t>(i);
        const bool in = (va >= ssasr::kProjectionHookVa && va < ssasr::kProjectionHookVa + ssasr::kProjectionHookSize) ||
                        (va >= ssasr::kRectHookVa && va < ssasr::kRectHookVa + ssasr::kRectHookSize);
        outside += in ? 0 : 1;
    }
    CHECK(changed > 0 && changed <= 15 && outside == 0); ++passed;
    return true;
}

/* The fix's two HUD files (CHAOGARAGE_FOV_HUD_V1 / _V2 name them): each hashes to its constant, and not to the other's. */
bool HudFiles() {
    for (int v = 0; v < 2; ++v) {
        char* path = nullptr; size_t len = 0;
        if (_dupenv_s(&path, &len, v == 0 ? "CHAOGARAGE_FOV_HUD_V1" : "CHAOGARAGE_FOV_HUD_V2") != 0 || !path || !*path) {
            free(path); printf("note: HUD file %d not given; its hash was not checked\n", v + 1); continue;
        }
        std::vector<BYTE> file; const bool read = ReadFile(path, file); free(path);
        CHECK(read); ++passed;
        BYTE h[32]; CHECK(Sha256(file.data(), file.size(), h)); ++passed;
        CHECK(memcmp(h, ssasr::kFovHudSha256[v], 32) == 0 && memcmp(h, ssasr::kFovHudSha256[1 - v], 32) != 0); ++passed;
    }
    return true;
}

int main(int argc, char** argv) {
    if (argc < 2) { printf("usage: test_layout <layout_alt.bin> [<executable of the other PC build>]\n"); return 2; }
    std::string pre = argv[1];
    const size_t slash = pre.find_last_of("\\/");
    pre = (slash == std::string::npos ? std::string() : pre.substr(0, slash + 1)) + "layout_alt_fov.bin";
    char* fov_exe = nullptr; size_t fov_len = 0;
    if (_dupenv_s(&fov_exe, &fov_len, "CHAOGARAGE_ALT_FOV_EXE") != 0) fov_exe = nullptr;
    const bool okay = Operations() && Refusals() && Shipped(argv[1], argc > 2 ? argv[2] : nullptr) && Fov() &&
                      ShippedFov(pre.c_str(), argv[1], fov_exe && *fov_exe ? fov_exe : nullptr) && HudFiles();
    free(fov_exe);
    if (!okay) return 1;
    printf("PASS: %u layout recipe cases%s.\n", passed, argc > 2 ? " (with the other PC build's executable)" : "");
    return 0;
}
