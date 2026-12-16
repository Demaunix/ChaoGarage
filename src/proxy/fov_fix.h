#pragma once
#include <stddef.h>
#include <stdint.h>

/* A widely used widescreen FOV fix ships the other PC build's executable with three small code changes (camera projection
   and the full-screen rectangle) and an optional d3dx9_42.dll that keeps the HUD unstretched. After the layout rebuild its
   changes are gone (their code space holds Steam code again), so the proxy re-creates the same behaviour with its own code,
   installed after the mods started. Everything here is plain arithmetic, testable without the game. */
namespace ssasr {
/* The FOV value the fix's users edit (a float, 1.0 by default), at this file offset and address in its executable. */
constexpr size_t kFovValueFileOffset = 0x28B10;
constexpr uint32_t kFovValueVa = 0x429710;
constexpr uint32_t kFovValueDefault = 0x3F800000;
/* Its executable with the FOV value at its default and the large-address byte stock. */
extern const uint8_t kAltFovSha256[32];
/* The fix's two d3dx9_42.dll versions; the second one reads the FOV value from the executable's code space. */
extern const uint8_t kFovHudSha256[2][32];

/* Game addresses (the Steam layout). */
constexpr uint32_t kProjectionHookVa = 0x48A591, kProjectionHookSize = 7, kProjectionBackVa = 0x48A598;
constexpr uint32_t kRectHookVa = 0x41095D, kRectHookSize = 8, kRectBackVa = 0x410972;
constexpr uint32_t kScreenWidthVa = 0x6F7CB0, kScreenHeightVa = 0x6F7CB4;
constexpr uint32_t kOrthoOffCenterIatVa = 0x67D27C;  /* D3DXMatrixOrthoOffCenterLH */
constexpr uint32_t kHudCallerReturnVa = 0x402EA5;     /* the HUD's call chain, 0x28 bytes above the D3DX call's return address */

/* The FOV value as used: a finite value from 0.1 to 10; anything else reads as 1.0 (returns false). */
bool FovValue(uint32_t bits, float& value);

/* Camera projection (the game's function at 0x48A540, after it computed y = 1 / tan(fovY / 2)). The view is the 16:9 view:
   wider screens see more at the sides, narrower ones more at the top and bottom; the FOV value zooms out. The fix also leaves
   the aspect it used and the FOV value in the function's aspect and near-plane arguments; the game reads the near plane
   afterwards, so that is part of its behaviour. */
struct Projection { float yscale, xscale, aspect, znear; };
bool FovProjection(double y, int32_t width, int32_t height, float fov, Projection& out);

/* The full-screen rectangle (the game's function at 0x410950): the four floats it passes, in stack order. */
bool FovRect(int32_t width, int32_t height, float fov, float out[4]);

/* The HUD's D3DXMatrixOrthoOffCenterLH as the fix's second d3dx9_42.dll computes it (row-major 4x4). */
bool FovHudOrtho(float l, float r, float b, float t, float zn, float zf, int32_t width, int32_t height, float fov,
                 float out[16]);

/* Writes the two jumps (rel32) into a copy of the game's .text (based at text_va) and checks that nothing else changed
   size: returns false if a site is out of range. `projection_stub` and `rect_stub` are the stubs' addresses. */
bool PatchFovSites(uint8_t* text, uint32_t text_va, size_t text_size, uint32_t projection_stub, uint32_t rect_stub);
}
