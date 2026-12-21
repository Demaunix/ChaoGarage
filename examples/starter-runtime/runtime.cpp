// MIT-licensed starter runtime. It changes nothing in the game.
#include "mod_api.h"
#include "chaogarage_require.h"

static const char* const kNeeds[] = { "startup-requirements-check", nullptr };

extern "C" HRESULT __cdecl SsasrModInitialize(const SsasrHostApiV1* api, const wchar_t* mod_directory) {
    HRESULT hr = ChaoGarageRequire(L"Starter Mod", kNeeds);
    if (FAILED(hr)) return hr;
    if (!api || api->size < sizeof(SsasrHostApiV1) || api->version != SSASR_HOST_ABI_V1 ||
        !mod_directory || !api->log) return E_INVALIDARG;
    api->log(L"Starter runtime initialized.");
    // No game functions can be called at this point.
    return S_OK;
}

extern "C" HRESULT __cdecl SsasrModRollback() {
    // If you add hooks, undo only your own changes here, even after partial initialization.
    return S_OK;
}
