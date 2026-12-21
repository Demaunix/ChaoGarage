# Native mod development: the existing SDK

ChaoGarage provides an **x86 Windows DLL interface**, not a game scripting engine. The public header is [src/common/mod_api.h](../src/common/mod_api.h); dependencies are [bootstrap_api.h](../src/common/bootstrap_api.h) and [loader_info.h](../src/common/loader_info.h). They are MIT-licensed. The [starter runtime](../examples/starter-runtime/runtime.cpp) and [runtime feature check](../examples/mod-runtime-check) demonstrate the entry points. The [mod creator](FIRST-MOD.md) copies these into a project.

## ABI 1 contract

| Field of SsasrHostApiV1 | Meaning |
|---|---|
| size, version | validate before dereferencing later fields; version 1 |
| game_image, game_directory | game module and its directory |
| flags | startup state; SSASR_HOST_NATIVE_CRT_GATE is set at the gate |
| initializing_thread_id | thread running startup |
| native_gate_rva | native startup gate RVA |
| initialization_is_active | safe query of whether the initialization gate remains active |
| log | host logger for wide-string messages |

Export these exact undecorated case-sensitive names from a 32-bit DLL, using a .def file:

```cpp
extern "C" HRESULT __cdecl SsasrModInitialize(
    const SsasrHostApiV1* api, const wchar_t* mod_directory);
extern "C" HRESULT __cdecl SsasrModRollback();
```

- Initialize is invoked outside DllMain but **before the game's own C runtime and initialization**. Never call native game functions from this entry point. DLLs are loaded before their initialize calls; keep DllMain inert.
- Validate the API size and version, check your exact target bytes before any patch, and log explicit errors. Do not assume all Steam threads are absent.
- Return S_OK only when initialization completed; return a failing HRESULT otherwise.
- Track resources and original data you actually own. Roll back even a partially initialized runtime; make cleanup safe when called after your own failure and when later mods fail. Revert your own hooks/configuration only. Host retains loaded DLLs until process exit.
- If rollback is unsuccessful, report failure; the host aborts rather than continuing with partially applied code. A post-failure skip may not be possible; see [the design](DESIGN.md).
- There is no runtime hot reload, generic hook installation API, priority field, or general game object/character/track registration API exposed by ABI 1. Game-specific native addresses, data formats and logic are mod responsibilities, not guarantees from the loader.

## Optional exports

Resolve via GetModuleHandleW(L"ChaoGarage.dll") and GetProcAddress; check absence and the returned structure version/size. Do not assume an older loader has them.

| Export | Introduced | Purpose |
|---|---|---|
| ChaoGarageGetLoaderInfo | 1.1.0 | release, capability names and interface versions |
| ChaoGarageSteamGameCode | 1.4.0 | host found the expected Steam code before mods started; still check your own exact target bytes |
| ChaoGarageGetModStates | 1.4.0 | versioned table of startup decisions; before finished, read on initializing thread; afterward final |

Use capability names instead of a version guess. See [MOD-AUTHORS.md](MOD-AUTHORS.md) for declarations, precise state values, lifetime rules and old-loader runtime checks.

## Native code and multiplayer
Declare overlapping patch ranges and exclusive capabilities for the manager/checker; these are not enforced by the host. Test native mods alone, then specific combinations. ChaoGarage does not synchronize mod sets or gameplay state over the network. Compare active mod states only after initialization finishes when possible, and define how your networking code handles mismatches. Do not claim compatibility until tested, and never bypass a refusal to make a warning disappear.
