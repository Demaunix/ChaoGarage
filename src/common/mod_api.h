#pragma once
#include <windows.h>
#include <stdint.h>
#include "bootstrap_api.h"
#define SSASR_HOST_ABI_V1 1u
// Game initialization has not begun; this does not assert no Steam threads exist.
#define SSASR_HOST_NATIVE_CRT_GATE 1u
struct SsasrHostApiV1 {
    uint32_t size;
    uint32_t version;
    HMODULE game_image;
    const wchar_t* game_directory;
    uint32_t flags;
    uint32_t initializing_thread_id;
    uint32_t native_gate_rva;
    BOOL (WINAPI* initialization_is_active)();
    void (__cdecl* log)(const wchar_t* message);
};
// Called outside DllMain. No native game functions may be invoked yet.
// The host installs validated resource redirection before this entry, affecting
// IAT entries only; native .text remains unchanged for the first runtime guard.
typedef HRESULT (__cdecl* SsasrModInitializeFn)(const SsasrHostApiV1*, const wchar_t* mod_directory);
// Called only before game initialization if another mod's initialization fails.
// Revert owned hooks and configuration; retain memory/DLLs until process exit.
// A failed rollback aborts startup; never continue with a partial publication.
typedef HRESULT (__cdecl* SsasrModRollbackFn)();
// 1.4.0: ChaoGarage.dll exports this function. It returns TRUE when the loader checked, before any mod started, that the game's
// code in memory is the Steam build's (the code every native patch of a mod is made for). A runtime that checks the game's
// executable file itself can accept the game when the file check fails but this returns TRUE. Older loaders lack the export.
#define CHAOGARAGE_STEAM_GAME_CODE_NAME "ChaoGarageSteamGameCode"
typedef BOOL (__cdecl* ChaoGarageSteamGameCodeFn)();
// 1.4.0: ChaoGarage.dll exports this function. It returns every ChaoGarage mod folder of this start and what the loader did
// with it, so a runtime that lists the running mods (for example to compare mod sets online) follows the loader's own decisions
// instead of repeating its rules. NULL until the mod folders were checked (always set by the time the first mod starts), and
// NULL when the loader starts no mod. The table and its strings live until the process ends; rows never move or change
// order. While `finished` is 0 the start is still going on: a row may still change from PLANNED or STARTED to STARTED, SKIPPED_ERROR or ALL_OFF (read
// it on the initializing thread then, as a mod's SsasrModInitialize runs). Once `finished` is 1 nothing changes any more and any
// thread may read it. Folders another mod loader owns, and folders without a mod.ini, are not listed. Older loaders lack the
// export. The format is versioned: check size and version before reading; later versions only add fields at the end.
#define CHAOGARAGE_GET_MOD_STATES_NAME "ChaoGarageGetModStates"
#define CHAOGARAGE_MOD_STATES_V1 1u
#define CHAOGARAGE_MOD_PLANNED 1u        /* to be started this launch; its start-up code has not finished yet */
#define CHAOGARAGE_MOD_STARTED 2u        /* its start-up code succeeded: it runs */
#define CHAOGARAGE_MOD_SKIPPED_ERROR 3u  /* its start-up code failed; it was skipped alone and does not run */
/* 4 is reserved (no release uses it); a reader treats any state it does not know as "not running" */
#define CHAOGARAGE_MOD_LEFT_OUT 5u       /* left out by the loader (a racer pack next to the Metal Sonic mod) */
#define CHAOGARAGE_MOD_ALL_OFF 6u        /* not running: the loader switched every mod off after a problem (or the start stopped) */
struct ChaoGarageModStateV1 {
    const wchar_t* folder;  /* the mod folder's own name, inside the mods folder */
    const char* id;         /* its mod.ini id (UTF-8), or "" when it was not read */
    uint32_t state;         /* CHAOGARAGE_MOD_* */
};
struct ChaoGarageModStatesV1 {
    uint32_t size;          /* sizeof(ChaoGarageModStatesV1) */
    uint32_t version;       /* CHAOGARAGE_MOD_STATES_V1 */
    volatile LONG finished; /* 1 once the start is over, whether it ended at READY or with every mod off (every row final) */
    uint32_t count;
    const ChaoGarageModStateV1* mods;  /* `count` rows, sorted by folder name (case-insensitive) */
};
typedef const ChaoGarageModStatesV1* (__cdecl* ChaoGarageGetModStatesFn)();
