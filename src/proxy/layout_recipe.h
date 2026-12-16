#pragma once
#include <windows.h>
#include <stddef.h>
#include <stdint.h>

/* The other PC build of the game is the same compile as the Steam build, but about 1,500 of its functions sit at other places
   in memory. A layout recipe (layout_alt.bin, a resource of the proxy) puts every byte of .text and PSFD00 back where the Steam
   build has it, using only that build's own bytes: copies, branches, fillers and small XOR deltas. Afterwards the
   code is checked against the Steam build's section hashes, so every mod hook sees exactly the Steam code. */
namespace ssasr {
constexpr uint32_t kTextVa = 0x401000, kTextSize = 0x27985B;
constexpr uint32_t kPsfdVa = 0x67B000, kPsfdSize = 0x1E6A;
constexpr uint32_t kSecuVa = 0xEF8000, kSecuSize = 0x32110;
/* The C runtime start-up code that is running while the recipe is applied; no operation may write there. */
constexpr uint32_t kKeepFrom = 0x648F00, kKeepTo = 0x649200;
extern const uint8_t kAltSha256[32];          /* that build's executable file */
extern const uint8_t kSteamTextSha256[32];    /* the Steam build's .text, first kTextSize bytes, after Steam's wrapper */
extern const uint8_t kSteamPsfdSha256[32];    /* the Steam build's PSFD00, first kPsfdSize bytes */

struct LayoutSource { uint32_t va; const BYTE* bytes; size_t size; };
enum class LayoutResult { Applied, BadRecipe, WrongHashes, OutOfBounds, KeepRange };

/* Applies the recipe to text (kTextSize bytes) and psfd (kPsfdSize bytes), which the caller has filled with the original
   section bytes. Sources are read only from `sources` (the original .text, .secu and PSFD00), never from the outputs.
   Refuses a recipe whose header names other hashes than the Steam build's, any write outside the two sections or into the
   start-up range, and any read outside the sources. The caller still hashes both outputs before using them. */
LayoutResult ApplyLayoutRecipe(const BYTE* recipe, size_t size, const LayoutSource (&sources)[3], BYTE* text, BYTE* psfd);
}
