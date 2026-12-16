// A synthetic mod runtime for the end-to-end tests. It does nothing in any game: it records each call in
// <game folder>\calls.log and behaves as its mod folder's behavior.txt says: ok (default), fail, unrecoverable,
// rollback-fails, and (1.4.0, a mod skipped alone) fail-rollback-fails (fails and can't undo), fail-expire-gate (the
// game's start-up moves on, then it fails), fail-damage:<folder> (deletes that mod folder's plan.json, then fails),
// fail-after-game-read (opens and closes Resource\test.xpac through the game's file functions, then fails).
#include "mod_api.h"
#include "fixture_states.h"
#include <string>

static std::wstring g_dir, g_game;
static std::wstring Leaf(const std::wstring& p) { auto i = p.find_last_of(L"\\/"); return i == std::wstring::npos ? p : p.substr(i + 1); }
static void Append(const std::wstring& line) {
    if (g_game.empty()) return;
    HANDLE h = CreateFileW((g_game + L"\\calls.log").c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;
    std::wstring w = line + L"\n";
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s((size_t)n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), s.data(), n, nullptr, nullptr);
    DWORD k = 0; WriteFile(h, s.data(), (DWORD)s.size(), &k, nullptr); CloseHandle(h);
}
static std::string Behavior() {
    HANDLE h = CreateFileW((g_dir + L"\\behavior.txt").c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return "ok";
    char b[64]{}; DWORD got = 0; ReadFile(h, b, sizeof(b) - 1, &got, nullptr); CloseHandle(h);
    std::string s(b, got); while (!s.empty() && (s.back() == '\n' || s.back() == '\r' || s.back() == ' ')) s.pop_back();
    return s;
}
extern "C" HRESULT __cdecl SsasrModInitialize(const SsasrHostApiV1* api, const wchar_t* dir) {
    if (!api || !dir || api->size != sizeof(SsasrHostApiV1) || api->version != SSASR_HOST_ABI_V1) return E_INVALIDARG;
    g_dir = dir; g_game = api->game_directory ? api->game_directory : L"";
    Append(L"init " + Leaf(g_dir));
    {   // 1.4.0: what ChaoGarageGetModStates says while this mod starts (states-seen.log, one line per start of a mod)
        std::string s;
        for (wchar_t ch : Leaf(g_dir)) s += (ch > 0 && ch < 128) ? (char)ch : '?';
        s += " sees " + FixtureStatesText(GetModuleHandleW(L"ChaoGarage.dll")) + "\n";
        HANDLE h = CreateFileW((g_game + L"\\states-seen.log").c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h != INVALID_HANDLE_VALUE) { DWORD k = 0; WriteFile(h, s.data(), (DWORD)s.size(), &k, nullptr); CloseHandle(h); }
    }
    auto b = Behavior();
    if (b == "fail" || b == "fail-rollback-fails") return E_FAIL;
    if (b == "unrecoverable") return SSASR_HOST_ROLLBACK_FAILED;
    if (b == "fail-expire-gate") {   // fixture_game exports this; it makes initialization_is_active() false from now on
        auto expire = (void(__cdecl*)())GetProcAddress(GetModuleHandleW(nullptr), "FixtureExpireGate");
        if (expire) expire();
        return E_FAIL;
    }
    if (b.rfind("fail-damage:", 0) == 0) {
        std::wstring folder(b.begin() + 12, b.end());
        DeleteFileW((g_game + L"\\mods\\" + folder + L"\\plan.json").c_str());
        return E_FAIL;
    }
    if (b == "fail-after-game-read") {   // through the game's own import slots (fixture_game sits at 0x400000), so through the loader
        using Open = HANDLE(WINAPI*)(LPCSTR, DWORD, DWORD, LPSECURITY_ATTRIBUTES, DWORD, DWORD, HANDLE);
        using Close = BOOL(WINAPI*)(HANDLE);
        int n = WideCharToMultiByte(CP_ACP, 0, g_game.c_str(), -1, nullptr, 0, nullptr, nullptr);
        std::string path((size_t)(n > 0 ? n - 1 : 0), '\0');
        if (n > 0) WideCharToMultiByte(CP_ACP, 0, g_game.c_str(), -1, path.data(), n, nullptr, nullptr);
        path += "\\Resource\\test.xpac";
        HANDLE h = (*(Open*)0x67D04C)(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        Append(h == INVALID_HANDLE_VALUE ? L"game-read failed" : L"game-read ok");
        if (h != INVALID_HANDLE_VALUE) (*(Close*)0x67D03C)(h);
        return E_FAIL;
    }
    return S_OK;
}
extern "C" HRESULT __cdecl SsasrModRollback() {
    Append(L"rollback " + Leaf(g_dir));
    auto b = Behavior();
    return b == "rollback-fails" || b == "fail-rollback-fails" ? E_FAIL : S_OK;
}
