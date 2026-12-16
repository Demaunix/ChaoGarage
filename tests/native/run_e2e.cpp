// End-to-end checks of the SHIPPED ChaoGarage.dll (and the example runtime check) through their real entry
// points, in synthetic game folders that contain no game files. Each case runs fixture_game.exe on a separate,
// invisible desktop, so the host's real MessageBoxW calls are captured without appearing on the user's screen.
//   run_e2e <out folder with the built files> <work folder> <loader-requirements.json> [--old-host <ChaoGarage.dll of 1.0>] [--prev-release <folder with the 1.1.0 pair>]
#include "files.h"
#include "json.h"
#include "chaogarage_release.h"
#include "fixture_members.h"
#include "virtual_xpac.h"   // 1.3.3: the in-process layout-record case (x01e)
#include <cstdio>
#include <functional>
#include <map>
using namespace ssasr;

static std::wstring g_out, g_work, g_desktop = L"ChaoGarageE2E";
static unsigned g_pass = 0, g_fail = 0;
static std::string g_case;
static void Check(bool ok, const std::string& what) { if (ok) ++g_pass; else { ++g_fail; std::printf("FAIL [%s] %s\n", g_case.c_str(), what.c_str()); } }
static std::string U8(const std::wstring& w) { if (w.empty()) return {}; int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr); std::string s((size_t)n, 0); WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), s.data(), n, nullptr, nullptr); return s; }
static void Put(const std::wstring& p, const std::string& bytes) { Handle f(CreateFileW(p.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr)); require(f.h != INVALID_HANDLE_VALUE, "write fixture file"); if (!bytes.empty()) write(f.h, bytes.data(), (DWORD)bytes.size()); }
static std::string Get(const std::wstring& p) { if (GetFileAttributesW(p.c_str()) == INVALID_FILE_ATTRIBUTES) return {}; return text_file(p); }
static bool Exists(const std::wstring& p) { return GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES; }
static void Dir(const std::wstring& p) { size_t i = 3; while ((i = p.find(L'\\', i + 1)) != std::wstring::npos) CreateDirectoryW(p.substr(0, i).c_str(), nullptr); CreateDirectoryW(p.c_str(), nullptr); }
static std::string Sha(const std::string& s) { Hash h; if (!s.empty()) h.add(s.data(), (DWORD)s.size()); return h.finish(); }
// Synthetic XPAC archives, laid out exactly as the loader lays out a composed archive (rows by key, 2048-byte alignment).
// 0x50 and 0x60 (1.3.0): a small SSRT table and a small menu scene, for member patches.
static const std::string g_table = fixture::table_file({{"Sheet1", {fixture::row("Item1", 10), fixture::row("Item2", 20)}}});
static const std::string g_img0 = fixture::dds('a'), g_img1 = fixture::dds('b');
static const std::string g_scene = fixture::scene_file({{0x10, "TEN"}, {0x20, "NOTHING"}}, {{0x100, 0}, {0x200, 1}}, {g_img0, g_img1});
static const std::map<uint32_t, std::string> g_xpac = {{0x10, "original ten"}, {0x20, "original twenty"}, {0x30, "original thirty"}, {0x50, g_table}, {0x60, g_scene}};
static uint64_t Align(uint64_t n) { return (n + 2047) & ~uint64_t(2047); }
static std::string Xpac(const std::map<uint32_t, std::string>& members) {
    const uint32_t start = (uint32_t)Align(24 + 20ull * members.size());
    std::string head(start, '\0'), data; const uint32_t h[6] = {0, 0, start, (uint32_t)members.size(), 0, 0}; memcpy(head.data(), h, 24);
    size_t i = 0; uint64_t cursor = start;
    for (auto& [k, b] : members) {
        const uint32_t r[5] = {k, (uint32_t)cursor, (uint32_t)b.size(), (uint32_t)b.size(), 0}; memcpy(head.data() + 24 + 20 * i++, r, 20);
        data += b; data.append((size_t)(Align(cursor + b.size()) - cursor - b.size()), '\0'); cursor = Align(cursor + b.size());
    }
    return head + data;
}
static std::string KeyText(uint32_t k) { char b[9]; sprintf_s(b, "%08X", k); return b; }
// One plan operation on Resource/test.xpac. variants: (the other mod's payload SHA-256, this mod's version for it); raw: extra JSON fields as written.
// 1.3.0: patchFormat set = a "patch" operation (patchJson, its files; bytes unused); badOnStock = a wrong expected_on_stock_sha256.
struct XOp { uint32_t key; std::string bytes; bool optional = false; std::vector<std::pair<std::string, std::string>> variants; std::string raw;
             std::string patchFormat, patchJson; std::map<std::string, std::string> patchFiles; bool badOnStock = false; };
// Removes a case folder from an earlier run. Only below the work folder, never through a link.
static void Wipe(const std::wstring& p) {
    require(_wcsnicmp(p.c_str(), g_work.c_str(), g_work.size()) == 0 && p.size() > g_work.size() + 1, "wipe outside the work folder");
    DWORD a = GetFileAttributesW(p.c_str()); if (a == INVALID_FILE_ATTRIBUTES) return;
    if (a & FILE_ATTRIBUTE_REPARSE_POINT) { require(RemoveDirectoryW(p.c_str()) || DeleteFileW(p.c_str()), "remove link"); return; }
    if (!(a & FILE_ATTRIBUTE_DIRECTORY)) { SetFileAttributesW(p.c_str(), FILE_ATTRIBUTE_NORMAL); require(DeleteFileW(p.c_str()) != 0, "delete fixture file"); return; }
    WIN32_FIND_DATAW d; HANDLE f = FindFirstFileW((p + L"\\*").c_str(), &d);
    if (f != INVALID_HANDLE_VALUE) { do { std::wstring n = d.cFileName; if (n != L"." && n != L"..") Wipe(p + L"\\" + n); } while (FindNextFileW(f, &d)); FindClose(f); }
    require(RemoveDirectoryW(p.c_str()) != 0, "remove fixture folder");
}

struct Mod {
    std::wstring folder; std::string id, iniName, sidecar, behavior, iniSchema = "1", plan;
    bool copyGroup = false, badPlanHash = false, noSidecar = true, metalCore = false;
    std::wstring runtime = L"fixture_runtime.dll";
    std::string fileGroupBase;   // when set: a "file" group replacing Resource/shared.bin whose original hash is this
    std::vector<XOp> xops;       // when set: an "xpac" group changing Resource/test.xpac (g_xpac)
};
static Mod M(const wchar_t* folder, const char* id) { Mod m; m.folder = folder; m.id = id; return m; }
static Mod& With(Mod& m, const std::string& sidecar) { m.sidecar = sidecar; m.noSidecar = false; return m; }

static std::wstring NewGame(const std::string& name, bool modsFolder = true, const wchar_t* host = L"ChaoGarage.dll", const std::wstring& from = L"") {
    g_case = name;
    auto game = g_work + L"\\" + std::wstring(name.begin(), name.end());
    Wipe(game); Dir(game);
    const auto& pair = from.empty() ? g_out : from;
    require(CopyFileW((pair + L"\\" + host).c_str(), (game + L"\\ChaoGarage.dll").c_str(), FALSE) != 0, "copy host");
    require(CopyFileW((pair + L"\\dinput8.dll").c_str(), (game + L"\\dinput8.dll").c_str(), FALSE) != 0, "copy proxy");
    if (modsFolder) Dir(game + L"\\mods");
    return game;
}
static void AddMod(const std::wstring& game, const Mod& m) {
    auto dir = game + L"\\mods\\" + m.folder;
    Dir(dir + L"\\runtime");
    auto rt = Get(g_out + L"\\" + m.runtime);
    Put(dir + L"\\runtime\\" + m.runtime, rt);
    if (m.metalCore) Put(dir + L"\\runtime\\MetalSonicMod.dll", "stand-in, never loaded");
    std::string plan = m.plan;
    if (plan.empty()) {
        plan = "{\"schema\":1,\"archive_groups\":[";
        if (m.copyGroup) {
            std::string payload = "synthetic payload of " + m.id;
            Dir(dir + L"\\payloads"); Put(dir + L"\\payloads\\data.bin", payload);
            plan += "{\"path\":\"Resource/" + m.id + ".bin\",\"format\":\"copy\",\"payload\":\"payloads/data.bin\",\"payload_sha256\":\"" + Sha(payload) + "\"}";
        }
        if (!m.fileGroupBase.empty()) {
            std::string payload = "replacement from " + m.id;
            Dir(dir + L"\\payloads"); Put(dir + L"\\payloads\\shared.bin", payload);
            plan += "{\"path\":\"Resource/shared.bin\",\"format\":\"file\",\"base_sha256\":\"" + m.fileGroupBase + "\",\"payload\":\"payloads/shared.bin\",\"payload_sha256\":\"" + Sha(payload) + "\"}";
        }
        if (!m.xops.empty()) {
            if (plan.back() != '[') plan += ",";
            Dir(dir + L"\\payloads"); auto composed = g_xpac; std::string ops;
            auto file = [&](const std::string& name, const std::string& bytes) { Put(dir + L"\\payloads\\" + std::wstring(name.begin(), name.end()), bytes); return "\"payload\":\"payloads/" + name + "\",\"payload_sha256\":\"" + Sha(bytes) + "\",\"stored_size\":" + std::to_string(bytes.size()); };
            for (auto& o : m.xops) {
                auto original = g_xpac.find(o.key);
                if (!o.patchFormat.empty()) {
                    auto keyText = KeyText(o.key); auto pdir = dir + L"\\payloads\\patch-" + std::wstring(keyText.begin(), keyText.end()); Dir(pdir);
                    for (auto& [name, bytes] : o.patchFiles) { auto f = pdir + L"\\" + std::wstring(name.begin(), name.end()); std::replace(f.begin(), f.end(), L'/', L'\\'); Dir(f.substr(0, f.find_last_of(L'\\'))); Put(f, bytes); }
                    Put(pdir + L"\\patch.json", o.patchJson);
                    std::string stock = original == g_xpac.end() ? std::string() : original->second, onStock;
                    if (original == g_xpac.end()) onStock = Sha("");   // a patch of a member the archive lacks: refused by the loader
                    else if (o.patchFormat == "ssrt-patch/1") { PatchInput<SsrtPatch> in{m.id, false, ssrt_patch_read(JsonParser(o.patchJson).parse())}; onStock = Sha(ssrt_apply(stock, {&in}).data); }
                    else { PatchInput<ScenePatch> in{m.id, false, scene_patch_read(JsonParser(o.patchJson).parse(), [&](const std::string& n) { return o.patchFiles.at(n); })}; onStock = scene_digest(scene_apply(stock, {&in}, 1).data); }
                    if (o.badOnStock) onStock = Sha("something else");
                    ops += std::string(ops.empty() ? "" : ",") + "{\"key\":\"" + KeyText(o.key) + "\",\"kind\":\"patch\",\"patch_format\":\"" + o.patchFormat + "\",\"patch\":\"payloads/patch-" + KeyText(o.key) +
                           "/patch.json\",\"patch_sha256\":\"" + Sha(o.patchJson) + "\",\"base_stored_sha256\":\"" + Sha(stock) + "\",\"expected_on_stock_sha256\":\"" + onStock + "\"" + (o.optional ? ",\"optional\":true" : "") + o.raw + "}";
                    continue;
                }
                ops += std::string(ops.empty() ? "" : ",") + "{\"key\":\"" + KeyText(o.key) + "\",\"kind\":\"" + (original == g_xpac.end() ? "add\"" : "replace\",\"base_stored_sha256\":\"" + Sha(original->second) + "\"") + "," + file(KeyText(o.key) + ".bin", o.bytes);
                if (o.optional) ops += ",\"optional\":true";
                if (!o.variants.empty()) { ops += ",\"variants\":["; int i = 0;
                    for (auto& [over, bytes] : o.variants) { ops += std::string(i ? "," : "") + "{\"over_payload_sha256\":\"" + over + "\"," + file(KeyText(o.key) + "-v" + std::to_string(i) + ".bin", bytes) + "}"; ++i; }
                    ops += "]"; }
                ops += o.raw + "}";
                composed[o.key] = o.bytes;
            }
            auto out = Xpac(composed);
            plan += "{\"path\":\"Resource/test.xpac\",\"format\":\"xpac\",\"base_sha256\":\"" + Sha(Xpac(g_xpac)) + "\",\"expected_composed_sha256\":\"" + Sha(out) + "\",\"expected_composed_size\":" + std::to_string(out.size()) +
                    ",\"expected_member_count\":" + std::to_string(composed.size()) + ",\"operations\":[" + ops + "]}";
        }
        plan += "]}";
    }
    Put(dir + L"\\plan.json", plan);
    std::string ini = "[mod]\r\nschema=" + m.iniSchema + "\r\nid=" + m.id + "\r\n";
    if (!m.iniName.empty()) ini += "name=" + m.iniName + "\r\n";
    ini += "version=1.0.0\r\nplan=plan.json\r\nplan_sha256=" + (m.badPlanHash ? std::string(64, '0') : Sha(plan)) +
           "\r\nruntime=runtime\\" + U8(m.runtime) + "\r\nruntime_sha256=" + Sha(rt) + "\r\n";
    Put(dir + L"\\mod.ini", ini);
    if (!m.noSidecar) Put(dir + L"\\allstars-mod.json", m.sidecar);
    if (!m.behavior.empty()) Put(dir + L"\\behavior.txt", m.behavior);
}

struct Result { bool ran = false, layout = false; long hr = 0, hr2 = 0; std::vector<std::pair<std::string, std::string>> dialogs; std::vector<std::string> slots, runtimes, caps; std::string release, steamCode, states; };
static Result Run(const std::wstring& game, const wchar_t* mode, const std::wstring& extra = L"") {
    Result r;
    auto result = game + L"\\result.json";
    DeleteFileW(result.c_str());
    DeleteFileW((game + L"\\read-back.bin").c_str());   // 1.3.3: every byte comparison comes from this start, never an earlier one
    std::wstring cmd = L"\"" + g_out + L"\\fixture_game.exe\" \"" + game + L"\" " + mode + L" \"" + result + L"\"" + (extra.empty() ? L"" : L" \"" + extra + L"\"");
    STARTUPINFOW si{}; si.cb = sizeof(si); std::wstring desk = L"WinSta0\\" + g_desktop; si.lpDesktop = desk.data();
    PROCESS_INFORMATION pi{};
    std::vector<wchar_t> line(cmd.begin(), cmd.end()); line.push_back(0);
    if (!CreateProcessW(nullptr, line.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, game.c_str(), &si, &pi)) { Check(false, "start fixture_game"); return r; }
    if (WaitForSingleObject(pi.hProcess, 60000) != WAIT_OBJECT_0) { TerminateProcess(pi.hProcess, 99); Check(false, "fixture_game timed out (a dialog was not dismissed?)"); }
    DWORD code = 0; GetExitCodeProcess(pi.hProcess, &code); CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
    Check(code == 0, "fixture_game exit code " + std::to_string(code));
    if (!Exists(result)) { Check(false, "no result file"); return r; }
    auto j = JsonParser(text_file(result)).parse();
    r.ran = true; r.layout = j.at("layout_ok").b;
    Check(r.layout, "fixture address layout");
    r.hr = (long)(int32_t)j.at("hr").u32(); r.hr2 = (long)(int32_t)j.at("hr2").u32();
    for (auto& d : j.at("dialogs").list()) r.dialogs.push_back({d.at("title").str(), d.at("text").str()});
    for (auto& s : j.at("slots").list()) r.slots.push_back(s.str());
    for (auto& s : j.at("loaded_runtimes").list()) r.runtimes.push_back(s.str());
    if (j.has("steam_code")) r.steamCode = j.at("steam_code").str();
    if (j.has("mod_states")) r.states = j.at("mod_states").str();
    if (j.has("info_release")) { r.release = j.at("info_release").str(); for (auto& c : j.at("info_capabilities").list()) r.caps.push_back(c.str()); }
    return r;
}
static bool Has(const std::string& s, const std::string& n) { return s.find(n) != std::string::npos; }
static bool AllSlots(const Result& r, const char* state) { if (r.slots.size() != 10) return false; for (auto& s : r.slots) if (s != state) return false; return true; }
// The block of the warning that talks about one mod (from its bullet to the next bullet).
static std::string Entry(const std::string& text, const std::string& who) {
    auto p = text.find(who); if (p == std::string::npos) return {};
    auto start = text.rfind("\xe2\x80\xa2", p); auto end = text.find("\xe2\x80\xa2", p);
    return text.substr(start == std::string::npos ? 0 : start, end == std::string::npos ? std::string::npos : end - (start == std::string::npos ? 0 : start));
}
static const long kWarned = (long)0x8004A010, kStop = (long)0x8004A001;
static const std::string kUrl = "https://github.com/Demaunix/ChaoGarage/releases/latest", kTitle = "ChaoGarage " CHAOGARAGE_RELEASE_A " - mods were not started";
static const std::string kSkipTitle1 = "ChaoGarage " CHAOGARAGE_RELEASE_A " - a mod was not started", kSkipTitleN = "ChaoGarage " CHAOGARAGE_RELEASE_A " - some mods were not started";
// 1.4.0: the one message of a start in which mods refused and were skipped alone (the other mods run).
static std::string OneSkipDialog(const Result& r, const std::string& title) { Check(r.dialogs.size() == 1, "exactly one message, got " + std::to_string(r.dialogs.size())); if (r.dialogs.empty()) return {};
    Check(r.dialogs[0].first == title, "skip message title: " + r.dialogs[0].first); return r.dialogs[0].second; }
static void OneDialog(const Result& r) { Check(r.dialogs.size() == 1, "exactly one warning, got " + std::to_string(r.dialogs.size())); if (!r.dialogs.empty()) Check(r.dialogs[0].first == kTitle, "warning title: " + r.dialogs[0].first); }
static void NothingStarted(const Result& r, const std::wstring& game) {
    Check(AllSlots(r, "original"), "no file function replaced");
    Check(r.runtimes.empty(), "no mod DLL loaded");
    Check(!Exists(game + L"\\calls.log"), "no mod code ran");
}

int wmain(int argc, wchar_t** argv) {
    try {
        require(argc >= 4, "usage: run_e2e <out> <work> <vectors> [--old-host <dll>]");
        g_out = full(argv[1]); g_work = full(argv[2]); Dir(g_work);
        std::wstring oldHost, prevRelease;
        for (int i = 4; i + 1 < argc; i += 2) { std::wstring flag = argv[i]; if (flag == L"--old-host") oldHost = full(argv[i + 1]); else if (flag == L"--prev-release") prevRelease = full(argv[i + 1]); else require(false, "unknown option"); }
        auto vectors = JsonParser(text_file(argv[3])).parse();
        std::vector<std::string> selfCaps; for (auto& c : vectors.at("self").at("capabilities").list()) selfCaps.push_back(c.str());
        HDESK desk = CreateDesktopW(g_desktop.c_str(), nullptr, nullptr, 0, GENERIC_ALL, nullptr);
        require(desk != nullptr, "create the test desktop");
        const std::string hostSha = hash_file(g_out + L"\\ChaoGarage.dll"), proxySha = hash_file(g_out + L"\\dinput8.dll");

        { auto g = NewGame("e01-empty-mods"); auto r = Run(g, L"v2");
          Check(r.hr == S_FALSE && r.dialogs.empty() && AllSlots(r, "original") && r.runtimes.empty(), "empty mods folder: S_FALSE, silent, nothing changed");
          Check(r.release == CHAOGARAGE_RELEASE_A && r.caps == selfCaps, "ChaoGarageGetLoaderInfo: this release and exactly the vector capabilities");
          Check(Has(Get(g + L"\\mods\\SsasrMods.log"), "Summary: no ChaoGarage mods to start.\r\n"), "summary (1.3.2): nothing to start");
          Check(r.states == "null", "ChaoGarageGetModStates (1.4.0): NULL when no mod starts, got " + r.states);
          Check(std::find(r.caps.begin(), r.caps.end(), "mod-states-export") != r.caps.end(), "the capability mod-states-export is listed"); }
        { auto g = NewGame("e02-no-mods-folder", false); auto r = Run(g, L"v2"); Check(r.hr == S_FALSE && r.dialogs.empty(), "no mods folder: S_FALSE, silent"); }
        { auto g = NewGame("e03-legacy-mod"); auto a = M(L"Alpha", "alpha"); a.copyGroup = true; AddMod(g, a); auto r = Run(g, L"v2");
          Check(r.hr == S_OK && r.dialogs.empty(), "legacy mod without description starts silently");
          Check(AllSlots(r, "hooked") && r.runtimes.size() == 1, "hooks published, one runtime loaded");
          Check(Get(g + L"\\calls.log") == "init Alpha\n", "runtime initialized once");
          Check(Exists(g + L"\\mods\\Alpha\\.cache"), "copy resource prepared");
          Check(Has(Get(g + L"\\mods\\SsasrMods.log"), "READY: ChaoGarage " CHAOGARAGE_RELEASE_A), "log says ready with the release");
          Check(Has(Get(g + L"\\mods\\SsasrMods.log"), "Summary: 1 mod started. Start order:\r\n") && Has(Get(g + L"\\mods\\SsasrMods.log"), "  Started: Mod \"Alpha\", version 1.0.0.\r\n"), "summary (1.3.2): the started mod and its version"); }
        { auto g = NewGame("e04-requirements-met"); auto a = M(L"Alpha", "alpha");
          With(a, "{\"manifest_schema\":\"allstars-mod/1\",\"must_understand\":[\"loader-requirements/1\"],\"loader\":{\"host_abi\":1,\"mod_ini_schema\":1,\"plan_schema\":1,\"capabilities\":[\"startup-requirements-check\",\"xpac-member-merge\"],\"host_sha256\":[\"" + hostSha + "\"],\"proxy_sha256\":\"" + proxySha + "\"}}");
          AddMod(g, a); auto r = Run(g, L"v2");
          Check(r.hr == S_OK && r.dialogs.empty() && AllSlots(r, "hooked"), "declared requirements that the shipped pair meets (including its real file hashes) start silently"); }
        { auto g = NewGame("e05-needs-newer"); auto a = M(L"Alpha", "alpha"); a.copyGroup = true; AddMod(g, a);
          auto b = M(L"Beta", "beta"); With(b, "{\"name\":\"Beta Mod\",\"loader\":{\"capabilities\":[\"teleport-v9\"]}}"); AddMod(g, b);
          auto r = Run(g, L"v2"); Check(r.hr == kWarned, "refused with the warned result"); OneDialog(r);
          auto t = r.dialogs.empty() ? std::string() : r.dialogs[0].second;
          Check(Has(t, "The game will start without mods.") && Has(t, "Mod \"Beta Mod\" (folder \"Beta\") needs a newer ChaoGarage loader.") && Has(t, "teleport-v9") && Has(t, kUrl), "names the mod, the missing feature and the download page");
          Check(!Has(t, "Alpha"), "the healthy mod is not blamed");
          NothingStarted(r, g); Check(!Exists(g + L"\\mods\\Alpha\\.cache"), "nothing prepared for any mod (checked before preparation)");
          Check(Has(Get(g + L"\\mods\\SsasrMods.log"), "teleport-v9"), "the log has the same entry"); }
        { auto g = NewGame("e06-consolidated");
          auto a = M(L"Aa", "aa"); With(a, "{\"loader\":{\"host_abi\":2}}"); AddMod(g, a);
          auto b = M(L"Bb", "bb"); With(b, "{\"homepage\":\"https://gamebanana.com/mods/123456\",\"loader\":{\"host_sha256\":\"" + std::string(63, '0') + "1\"}}"); AddMod(g, b);
          auto c = M(L"Cc", "cc"); With(c, "{\"id\":\"cc\",}"); AddMod(g, c);
          AddMod(g, M(L"Dd", "dup")); AddMod(g, M(L"Ee", "dup"));
          auto r = Run(g, L"v2"); Check(r.hr == kWarned, "refused"); OneDialog(r);
          auto t = r.dialogs.empty() ? std::string() : r.dialogs[0].second;
          auto ea = Entry(t, "\"Aa\""), eb = Entry(t, "\"Bb\""), ec = Entry(t, "\"Cc\""), ee = Entry(t, "\"Ee\"");
          Check(Has(ea, "needs a newer ChaoGarage loader") && Has(ea, "host interface version 2") && Has(ea, kUrl), "Aa: newer loader needed, with the download page");
          Check(Has(eb, "was made for a different ChaoGarage loader build") && Has(eb, "https://gamebanana.com/mods/123456") && !Has(eb, kUrl), "Bb: made for another build, points to the mod's own page, not to a loader update");
          Check(Has(ec, "description file (allstars-mod.json) that the loader cannot use") && Has(ec, "Reinstall the mod") && !Has(ec, "Install the newest") && !Has(ec, "delete"), "Cc: unreadable description, no update promise, no advice to delete it");
          Check(Has(ee, "same mod ID") && Has(ee, "\"Dd\""), "Ee: duplicate ID names the other folder");
          NothingStarted(r, g); }
        { auto g = NewGame("e07-load-order"); auto a = M(L"Alpha", "alpha"); With(a, "{\"load_order\":{\"after\":[\"beta\"]}}"); AddMod(g, a); AddMod(g, M(L"Beta", "beta"));
          auto r = Run(g, L"v2"); OneDialog(r); auto t = r.dialogs.empty() ? std::string() : r.dialogs[0].second;
          Check(Has(t, "would start in the wrong order") && Has(t, "rename the folder") && Has(t, "Updating the loader does not change the order"), "order problem explained with the rename fix"); NothingStarted(r, g); }
        { auto g = NewGame("e08-damaged-files"); auto a = M(L"Alpha", "alpha"); a.badPlanHash = true; AddMod(g, a);
          auto r = Run(g, L"v2"); Check(r.hr == kWarned, "refused"); OneDialog(r); auto t = r.dialogs.empty() ? std::string() : r.dialogs[0].second;
          Check(Has(t, "has files that are missing or do not match") && Has(t, "Required file hash mismatch") && Has(t, "Updating the loader does not fix this") && !Has(t, kUrl), "damaged files: reinstall advice, no loader update promise");
          NothingStarted(r, g); }
        // 1.4.0: a mod whose start-up code refuses is skipped alone: its own rollback is called, its files are taken out,
        // one message names it, and the other mods start. The old rule (every mod off) stays where skipping alone is not safe.
        { auto g = NewGame("e09-init-failure"); AddMod(g, M(L"Alpha", "alpha")); auto b = M(L"Beta", "beta"); b.behavior = "fail"; AddMod(g, b);
          auto r = Run(g, L"v2"); Check(r.hr == S_OK, "one refusing mod: skipped alone, the start goes on (S_OK)"); auto t = OneSkipDialog(r, kSkipTitle1);
          Check(Has(t, "The game starts with the other mods.") && Has(t, "Mod \"Beta\" reported an error while starting.") && Has(t, "0x80004005") && Has(t, "not known to be a version problem") && !Has(t, kUrl) && !Has(t, "Alpha") && !Has(t, "without mods"),
                "the message names the refusing mod only, says the others start, and is not a version problem");
          Check(Get(g + L"\\calls.log") == "init Alpha\ninit Beta\nrollback Beta\n", "only the refusing mod is rolled back (its own changes undone); the other mod keeps running");
          Check(r.states == "finished=1;Alpha:alpha=2;Beta:beta=3", "ChaoGarageGetModStates: Alpha started, Beta skipped after an error, the start finished; got " + r.states);
          Check(Get(g + L"\\states-seen.log") == "Alpha sees finished=0;Alpha:alpha=1;Beta:beta=1\nBeta sees finished=0;Alpha:alpha=2;Beta:beta=1\n",
                "while starting, each mod sees itself still planned, the mods before it started, the start not finished; got " + Get(g + L"\\states-seen.log"));
          Check(AllSlots(r, "hooked") && r.runtimes.size() == 2, "the file functions stay published for the running mod");
          auto log = Get(g + L"\\mods\\SsasrMods.log");
          Check(Has(log, "Mod \"Beta\" reported an error while starting; it was skipped alone") && Has(log, "READY: ChaoGarage"), "the log says it was skipped alone, then READY");
          Check(Has(log, "Summary: 1 mod started, 1 mod skipped after an error. Start order:") && Has(log, "  Started: Mod \"Alpha\", version 1.0.0.") &&
                Has(log, "  Skipped: Mod \"Beta\" reported an error while starting. Its start-up code returned error 0x80004005. It was skipped alone (its changes were undone; the other mods started)."), "the summary lists the started mod and the skipped one"); }
        { auto g = NewGame("e09b-only-mod-fails"); auto a = M(L"Alpha", "alpha"); a.behavior = "fail"; AddMod(g, a);
          auto r = Run(g, L"v2"); Check(r.hr == kWarned, "the only mod refuses: the old rule (the game starts without mods)"); OneDialog(r);
          Check(!r.dialogs.empty() && Has(r.dialogs[0].second, "The game will start without mods.") && Has(r.dialogs[0].second, "Mod \"Alpha\" reported an error while starting."), "the usual message");
          Check(Get(g + L"\\calls.log") == "init Alpha\nrollback Alpha\n" && AllSlots(r, "original"), "rolled back once, file functions restored");
          Check(r.states == "finished=1;Alpha:alpha=6", "ChaoGarageGetModStates: every mod off, the start over; got " + r.states);
          Check(Has(Get(g + L"\\mods\\SsasrMods.log"), "Mod \"Alpha\" could not be skipped alone (it was the only mod); every mod is switched off as before."), "the log says why the old rule"); }
        { auto g = NewGame("e09c-metal-first-fails"); AddMod(g, M(L"Alpha", "alpha")); auto z = M(L"Zeta", "metal-sonic"); z.behavior = "fail"; AddMod(g, z);
          auto r = Run(g, L"v2"); Check(r.hr == S_OK, "metal-sonic (started first) refuses: skipped alone"); OneSkipDialog(r, kSkipTitle1);
          Check(Get(g + L"\\calls.log") == "init Zeta\nrollback Zeta\ninit Alpha\n", "its changes undone before the next mod starts; the next mod starts as usual"); }
        { auto g = NewGame("e09d-two-of-three-fail"); auto a = M(L"Alpha", "alpha"); a.behavior = "fail"; AddMod(g, a); AddMod(g, M(L"Beta", "beta")); auto c = M(L"Gamma", "gamma"); c.behavior = "fail"; AddMod(g, c);
          auto r = Run(g, L"v2"); Check(r.hr == S_OK, "two refusing mods: each skipped alone"); auto t = OneSkipDialog(r, kSkipTitleN);
          Check(Has(t, "Mod \"Alpha\" reported an error") && Has(t, "Mod \"Gamma\" reported an error") && !Has(t, "\"Beta\""), "one message names both, not the running mod");
          Check(Get(g + L"\\calls.log") == "init Alpha\nrollback Alpha\ninit Beta\ninit Gamma\nrollback Gamma\n", "each refusing mod rolled back alone");
          Check(Has(Get(g + L"\\mods\\SsasrMods.log"), "Summary: 1 mod started, 2 mods skipped after an error. Start order:"), "summary counts"); }
        { auto g = NewGame("e09e-all-fail"); auto a = M(L"Alpha", "alpha"); a.behavior = "fail"; AddMod(g, a); auto b = M(L"Beta", "beta"); b.behavior = "fail"; AddMod(g, b);
          auto r = Run(g, L"v2"); Check(r.hr == kWarned, "every mod refuses: the game starts without mods"); OneDialog(r);
          auto t = r.dialogs.empty() ? std::string() : r.dialogs[0].second;
          Check(Has(t, "The game will start without mods.") && Has(t, "Mod \"Alpha\" reported an error") && Has(t, "Mod \"Beta\" reported an error"), "one message names both");
          Check(Get(g + L"\\calls.log") == "init Alpha\nrollback Alpha\ninit Beta\nrollback Beta\n" && AllSlots(r, "original"), "each rolled back once, file functions restored");
          Check(Has(Get(g + L"\\mods\\SsasrMods.log"), "Summary: no mods were started (the game runs without mods) because of 2 problems:"), "summary: both problems"); }
        { auto g = NewGame("e09f-gate-expired"); AddMod(g, M(L"Alpha", "alpha")); auto b = M(L"Beta", "beta"); b.behavior = "fail-expire-gate"; AddMod(g, b);
          auto r = Run(g, L"v2"); Check(r.hr == kWarned, "the game's start-up moved on: the old rule"); OneDialog(r);
          Check(Get(g + L"\\calls.log") == "init Alpha\ninit Beta\nrollback Beta\nrollback Alpha\n" && AllSlots(r, "original"), "every mod rolled back, newest first, file functions restored");
          Check(Has(Get(g + L"\\mods\\SsasrMods.log"), "Mod \"Beta\" could not be skipped alone (the game's start-up moved on); every mod is switched off as before."), "the log says why"); }
        { auto g = NewGame("e09g-rebuild-fails"); auto a = M(L"Alpha", "alpha"); a.copyGroup = true; AddMod(g, a); auto b = M(L"Beta", "beta"); b.behavior = "fail-damage:Alpha"; AddMod(g, b);
          auto r = Run(g, L"v2"); Check(r.hr == kWarned, "the other mods' files can't be put together again: the old rule"); OneDialog(r);
          Check(Get(g + L"\\calls.log") == "init Alpha\ninit Beta\nrollback Beta\nrollback Alpha\n" && AllSlots(r, "original"), "every mod rolled back once, file functions restored");
          Check(Has(Get(g + L"\\mods\\SsasrMods.log"), "Mod \"Beta\" could not be skipped alone (its files could not be taken out of the game files:"), "the log says why"); }
        { auto g = NewGame("e09h-skip-then-all-off"); AddMod(g, M(L"Alpha", "alpha")); auto b = M(L"Beta", "beta"); b.behavior = "fail"; AddMod(g, b); auto c = M(L"Gamma", "gamma"); c.behavior = "fail-expire-gate"; AddMod(g, c);
          auto r = Run(g, L"v2"); Check(r.hr == kWarned, "a mod skipped alone, then a later failure that can't be skipped: every mod off"); OneDialog(r); auto t = r.dialogs.empty() ? std::string() : r.dialogs[0].second;
          Check(Has(t, "The game will start without mods.") && Has(t, "Mod \"Beta\" reported an error") && Has(t, "Mod \"Gamma\" reported an error") && !Has(t, "\"Alpha\""), "one message names both refusing mods");
          Check(Get(g + L"\\calls.log") == "init Alpha\ninit Beta\nrollback Beta\ninit Gamma\nrollback Gamma\nrollback Alpha\n", "the mod started before the skip keeps its started state: it is rolled back too, the skipped one not twice");
          Check(AllSlots(r, "original"), "file functions restored");
          Check(r.states == "finished=1;Alpha:alpha=6;Beta:beta=3;Gamma:gamma=6", "ChaoGarageGetModStates: the skipped one stays skipped, the rest all off; got " + r.states); }
        // Metal Sonic skipped alone after the racer pack gave way to it: the log says the pack is off too
        { auto g = NewGame("e09i-metal-skipped-pack-waits"); std::string original = "synthetic original file"; Dir(g + L"\\Resource"); Put(g + L"\\Resource\\shared.bin", original);
          auto p = M(L"Pack", "five-racers"); p.fileGroupBase = Sha(original); AddMod(g, p); auto m = M(L"Metal", "metal-sonic"); m.fileGroupBase = Sha(original); m.behavior = "fail"; AddMod(g, m); AddMod(g, M(L"Alpha", "alpha"));
          auto r = Run(g, L"v2"); Check(r.hr == S_OK && Get(g + L"\\calls.log") == "init Metal\nrollback Metal\ninit Alpha\n", "Metal Sonic skipped alone, the other mod runs"); OneSkipDialog(r, kSkipTitle1);
          Check(Has(Get(g + L"\\mods\\SsasrMods.log"), "The racer pack was left out for the Metal Sonic mod, so it does not run this start either"), "the log says the pack is off too"); }
        { auto g = NewGame("e10-rollback-failure"); auto a = M(L"Alpha", "alpha"); a.behavior = "rollback-fails"; AddMod(g, a); auto b = M(L"Beta", "beta"); b.behavior = "fail-expire-gate"; AddMod(g, b);
          auto r = Run(g, L"v2"); Check(r.hr == kStop, "rollback failure stops the start (0x8004A001)"); OneDialog(r); auto t = r.dialogs.empty() ? std::string() : r.dialogs[0].second;
          Check(Has(t, "The game start was stopped to protect your files.") && Has(t, "Mod \"Alpha\" could not undo its changes"), "stop explained, naming the mod whose rollback failed");
          auto log = Get(g + L"\\mods\\SsasrMods.log");
          Check(Has(log, "Summary: the game start was stopped to protect your files; no mods are running.") && Has(log, "  Failed: Mod \"Beta\" reported an error while starting.") &&
                Has(log, "  Failed: Mod \"Alpha\" could not undo its changes") && !Has(log, "Not running") && !Has(log, "Refused:"), "summary (1.3.2): the stop, failures called failures, no not-running list"); }
        { auto g = NewGame("e10b-skipped-mod-cannot-undo"); AddMod(g, M(L"Alpha", "alpha")); auto b = M(L"Beta", "beta"); b.behavior = "fail-rollback-fails"; AddMod(g, b);
          auto r = Run(g, L"v2"); Check(r.hr == kStop, "the refusing mod can't undo its own changes: the start is stopped"); OneDialog(r); auto t = r.dialogs.empty() ? std::string() : r.dialogs[0].second;
          Check(Has(t, "The game start was stopped to protect your files.") && Has(t, "Mod \"Beta\" could not undo its changes"), "stop explained, naming it");
          Check(Get(g + L"\\calls.log") == "init Alpha\ninit Beta\nrollback Beta\nrollback Alpha\n" && AllSlots(r, "original"), "its rollback called once, then the others undone"); }
        { auto g = NewGame("e11-unrecoverable"); auto a = M(L"Alpha", "alpha"); a.behavior = "unrecoverable"; AddMod(g, a);
          auto r = Run(g, L"v2"); Check(r.hr == kStop, "a runtime's unrecoverable result stops the start"); OneDialog(r);
          Check(!r.dialogs.empty() && Has(r.dialogs[0].second, "The game start was stopped"), "stop explained"); }
        { auto g = NewGame("e12-old-proxy"); auto a = M(L"Alpha", "alpha"); a.copyGroup = true; AddMod(g, a);
          auto r = Run(g, L"v1"); Check(r.hr == kWarned, "a 1.0 dinput8.dll (bootstrap version 1) is refused"); OneDialog(r);
          Check(!r.dialogs.empty() && Has(r.dialogs[0].second, "ChaoGarage.dll and dinput8.dll are from different releases.") && Has(r.dialogs[0].second, "dinput8.dll is from an earlier release (before 1.1.0)") && Has(r.dialogs[0].second, kUrl), "pair mismatch explained");
          Check(Has(Get(g + L"\\mods\\SsasrMods.log"), "  Problem: Loader files: ChaoGarage.dll and dinput8.dll are from different releases."), "summary (1.3.2): the pair problem, not called a refused mod");
          Check(Has(Get(g + L"\\mods\\SsasrMods.log"), "  Not running (only because of the problem above): Mod \"Alpha\"") == false, "summary: no mod list when the mods were never read");
          NothingStarted(r, g); Check(!Exists(g + L"\\mods\\Alpha\\.cache"), "nothing prepared"); }
        { auto g = NewGame("e13-other-release"); AddMod(g, M(L"Alpha", "alpha")); auto r = Run(g, L"v2-other"); OneDialog(r);
          Check(!r.dialogs.empty() && Has(r.dialogs[0].second, "dinput8.dll is release 9.9.9"), "names the other release"); NothingStarted(r, g); }
        { auto g = NewGame("e14-unnamed-release"); AddMod(g, M(L"Alpha", "alpha")); auto r = Run(g, L"v2-null"); OneDialog(r);
          Check(!r.dialogs.empty() && Has(r.dialogs[0].second, "dinput8.dll is release unknown"), "missing release name handled"); NothingStarted(r, g); }
        { auto g = NewGame("e15-bad-flags"); AddMod(g, M(L"Alpha", "alpha")); auto r = Run(g, L"bad-flags");
          Check(r.hr == E_INVALIDARG && r.dialogs.empty(), "an invalid start-up context is rejected silently (no UI from an unverified caller)"); NothingStarted(r, g); }
        { auto g = NewGame("e16-gate-inactive"); AddMod(g, M(L"Alpha", "alpha")); auto r = Run(g, L"inactive");
          Check(r.hr == E_INVALIDARG && r.dialogs.empty(), "an expired start-up gate is rejected silently"); NothingStarted(r, g); }
        { auto g = NewGame("e17-twice"); AddMod(g, M(L"Alpha", "alpha")); auto r = Run(g, L"twice");
          Check(r.hr == S_OK && r.hr2 == (long)HRESULT_FROM_WIN32(ERROR_ALREADY_INITIALIZED) && r.dialogs.empty(), "a second call is refused without UI"); }
        { auto g = NewGame("e18-untrusted-text"); auto a = M(L"Alpha", "alpha");
          With(a, "{\"name\":\"Evil\xe2\x80\xae\\u0007txt.exe" + std::string(300, 'x') + "\",\"loader\":{\"capabilities\":[\"teleport-v9\"]}}"); AddMod(g, a);
          auto r = Run(g, L"v2"); OneDialog(r); auto t = r.dialogs.empty() ? std::string() : r.dialogs[0].second;
          Check(!Has(t, "\xe2\x80\xae") && !Has(t, "\x07") && Has(t, "\xe2\x80\xa6") && !Has(t, std::string(60, 'x')), "mod name cleaned and shortened"); }
        { auto g = NewGame("e19-metal-first"); AddMod(g, M(L"Alpha", "alpha")); AddMod(g, M(L"Zeta", "metal-sonic"));
          auto r = Run(g, L"v2"); Check(r.hr == S_OK && Get(g + L"\\calls.log") == "init Zeta\ninit Alpha\n", "metal-sonic starts first, then folder order"); }
        { auto g = NewGame("e19b-core-first"); AddMod(g, M(L"Alpha", "alpha")); auto p = M(L"Pack", "pack"); p.metalCore = true; AddMod(g, p); AddMod(g, M(L"Zeta", "zeta"));
          auto r = Run(g, L"v2"); Check(r.hr == S_OK && Get(g + L"\\calls.log") == "init Pack\ninit Alpha\ninit Zeta\n", "a mod carrying the Metal core starts before the other mods"); }
        { auto g = NewGame("e19c-metal-then-core"); AddMod(g, M(L"Alpha", "alpha")); auto p = M(L"Beta", "pack"); p.metalCore = true; AddMod(g, p); AddMod(g, M(L"Zeta", "metal-sonic"));
          auto r = Run(g, L"v2"); Check(r.hr == S_OK && Get(g + L"\\calls.log") == "init Zeta\ninit Beta\ninit Alpha\n", "metal-sonic, then the mod carrying the core, then folder order"); }
        { auto g = NewGame("e19d-before-core"); auto a = M(L"Alpha", "alpha"); With(a, "{\"load_order\":{\"before\":[\"pack\"]}}"); AddMod(g, a); auto p = M(L"Pack", "pack"); p.metalCore = true; AddMod(g, p);
          auto r = Run(g, L"v2"); OneDialog(r); Check(!r.dialogs.empty() && Has(r.dialogs[0].second, "carrying the Metal Sonic core") && !Has(r.dialogs[0].second, "rename the folder"), "starting before a mod carrying the core is refused, and renaming isn't offered"); NothingStarted(r, g); }
        { auto g = NewGame("e19e-two-cores"); auto a = M(L"Alpha", "alpha"); a.metalCore = true; With(a, "{\"load_order\":{\"after\":[\"beta\"]}}"); AddMod(g, a); auto b = M(L"Beta", "beta"); b.metalCore = true; AddMod(g, b);
          auto r = Run(g, L"v2"); OneDialog(r); Check(!r.dialogs.empty() && Has(r.dialogs[0].second, "rename the folder"), "between two mods carrying the core, a rename is offered"); NothingStarted(r, g); }
        { auto g = NewGame("e19f-metal-after-core"); auto a = M(L"Alpha", "metal-sonic"); With(a, "{\"load_order\":{\"after\":[\"pack\"]}}"); AddMod(g, a); auto p = M(L"Pack", "pack"); p.metalCore = true; AddMod(g, p);
          auto r = Run(g, L"v2"); OneDialog(r); Check(!r.dialogs.empty() && Has(r.dialogs[0].second, "no folder name changes that") && !Has(r.dialogs[0].second, "rename the folder"), "metal-sonic can't be asked to start after a mod carrying the core, and renaming isn't offered"); NothingStarted(r, g); }
        { auto g = NewGame("e20-modini-v2"); auto a = M(L"Alpha", "alpha"); a.iniSchema = "2"; AddMod(g, a);
          auto r = Run(g, L"v2"); OneDialog(r); Check(!r.dialogs.empty() && Has(r.dialogs[0].second, "mod.ini uses format version 2") && Has(r.dialogs[0].second, kUrl), "newer mod.ini format: update the loader"); NothingStarted(r, g); }
        // 1.3.2: another mod loader's mod.ini ([Main] ID=, no [mod] section) is skipped with one log line; anything else unusable is refused as before.
        { auto g = NewGame("e20b-other-loaders-mod"); AddMod(g, M(L"Alpha", "alpha")); Dir(g + L"\\mods\\Other"); Put(g + L"\\mods\\Other\\mod.ini", "[Main]\r\nID=other-mod\r\nName=Whatever\r\nVersion=1.0\r\n");
          auto r = Run(g, L"v2"); Check(r.hr == S_OK && r.dialogs.empty() && Get(g + L"\\calls.log") == "init Alpha\n", "a folder in another loader's format is skipped; the ChaoGarage mod starts with no message");
          Check(Has(Get(g + L"\\mods\\SsasrMods.log"), "Other: another mod loader's mod (ID=other-mod); not started by ChaoGarage"), "and one plain line says so"); }
        { auto g = NewGame("e20c-other-loaders-mod-alone"); Dir(g + L"\\mods\\Other"); Put(g + L"\\mods\\Other\\mod.ini", "[Main]\r\nID=other-mod\r\n");
          auto r = Run(g, L"v2"); Check(r.dialogs.empty() && Get(g + L"\\calls.log").empty(), "only another loader's mod: nothing started, no message"); }
        { auto g = NewGame("e20d-main-without-id"); AddMod(g, M(L"Alpha", "alpha")); Dir(g + L"\\mods\\Odd"); Put(g + L"\\mods\\Odd\\mod.ini", "[Main]\r\nName=Whatever\r\n");
          auto r = Run(g, L"v2"); OneDialog(r); Check(!r.dialogs.empty() && Has(r.dialogs[0].second, "Odd"), "[Main] without ID= is still refused, naming the folder"); NothingStarted(r, g); }
        { auto g = NewGame("e20e-both-sections"); AddMod(g, M(L"Alpha", "alpha")); Dir(g + L"\\mods\\Odd"); Put(g + L"\\mods\\Odd\\mod.ini", "[mod]\r\nschema=9\r\n[Main]\r\nID=odd\r\n");
          auto r = Run(g, L"v2"); OneDialog(r); Check(!r.dialogs.empty(), "a [mod] section next to [Main] is judged as before (here: refused)"); NothingStarted(r, g); }
        { auto g = NewGame("e20f-empty-ini"); AddMod(g, M(L"Alpha", "alpha")); Dir(g + L"\\mods\\Odd"); Put(g + L"\\mods\\Odd\\mod.ini", "");
          auto r = Run(g, L"v2"); OneDialog(r); Check(!r.dialogs.empty(), "an empty mod.ini is still refused"); NothingStarted(r, g); }
        // 1.3.2 (newcomer plan F1): another loader's mod.ini the way tools write it: LF line ends (as that loader's own mods), CR only, a UTF-8 byte
        // order mark (Windows' ini reader misses the first header after one), UTF-16 with its mark. A [mod] section behind a mark is judged as before.
        const std::string otherIni = "[Main]\nID=other-mod\nName=Other Mod\nVersion=1.0\nAuthor=Someone\nDescription=\"Two lines.\\r\\nSecond.\"\nConfigSchema=config.schema.json\n\n"
                                     "[Content.0]\nDirectory=ps3\nOption=Prompts.Style\nValue=ps3\n\n[DLL]\nFile0=Other.dll\n\n[Files]\nResource/SumoToolResources/**/*.stz=\n";
        auto lineEnds = [](const std::string& s, const char* end) { std::string o; for (char c : s) { if (c == '\n') o += end; else o += c; } return o; };
        auto utf16 = [](const std::string& s) { std::string o = "\xff\xfe"; for (char c : s) { o += c; o += '\0'; } return o; };
        auto otherCase = [&](const char* name, const std::string& bytes) {
            auto g = NewGame(name); AddMod(g, M(L"Alpha", "alpha")); Dir(g + L"\\mods\\Other"); Put(g + L"\\mods\\Other\\mod.ini", bytes);
            auto r = Run(g, L"v2"); auto log = Get(g + L"\\mods\\SsasrMods.log");
            Check(r.hr == S_OK && r.dialogs.empty() && Get(g + L"\\calls.log") == "init Alpha\n", "another loader's mod.ini is skipped; the ChaoGarage mod starts with no message");
            Check(Has(log, "Other: another mod loader's mod (ID=other-mod); not started by ChaoGarage"), "the skip line names its ID");
            Check(Has(log, "Summary: 1 mod started, 1 folder skipped. Start order:") && Has(log, "  Started: Mod \"Alpha\", version 1.0.0.") &&
                  Has(log, "  Skipped: folder \"Other\" (Other Mod, version 1.0): a mod for another mod loader (its ID is other-mod); ChaoGarage does not start it."), "the summary lists both"); };
        otherCase("e20g-other-lf", otherIni);
        otherCase("e20h-other-cr", lineEnds(otherIni, "\r"));
        otherCase("e20i-other-bom-crlf", "\xef\xbb\xbf" + lineEnds(otherIni, "\r\n"));
        otherCase("e20j-other-bom-lf", "\xef\xbb\xbf" + otherIni);
        otherCase("e20k-other-utf16", utf16(lineEnds(otherIni, "\r\n")));
        { auto g = NewGame("e20l-bom-mod-then-main"); AddMod(g, M(L"Alpha", "alpha")); Dir(g + L"\\mods\\Odd"); Put(g + L"\\mods\\Odd\\mod.ini", "\xef\xbb\xbf[mod]\r\nschema=1\r\n[Main]\r\nID=odd\r\n");
          auto r = Run(g, L"v2"); OneDialog(r); Check(!r.dialogs.empty() && Has(r.dialogs[0].second, "Odd"), "a [mod] section behind a byte order mark is not another loader's mod: judged as before (refused)"); NothingStarted(r, g); }
        { auto g = NewGame("e20m-lf-chaogarage-ini"); AddMod(g, M(L"Alpha", "alpha")); std::string lf; for (char c : Get(g + L"\\mods\\Alpha\\mod.ini")) if (c != '\r') lf += c; Put(g + L"\\mods\\Alpha\\mod.ini", lf);
          auto r = Run(g, L"v2"); Check(r.hr == S_OK && r.dialogs.empty() && Get(g + L"\\calls.log") == "init Alpha\n", "a ChaoGarage mod.ini with LF line ends starts as before"); }
        // 1.3.2: the summary block at the end of SsasrMods.log.
        { auto g = NewGame("e20n-summary-refused"); AddMod(g, M(L"Alpha", "alpha")); auto b = M(L"Beta", "beta"); With(b, "{\"name\":\"Beta Mod\",\"loader\":{\"capabilities\":[\"teleport-v9\"]}}"); AddMod(g, b);
          Dir(g + L"\\mods\\Other"); Put(g + L"\\mods\\Other\\mod.ini", otherIni);
          auto r = Run(g, L"v2"); OneDialog(r); auto log = Get(g + L"\\mods\\SsasrMods.log");
          Check(Has(log, "Summary: no mods were started (the game runs without mods) because of 1 problem:"), "summary: why nothing started");
          Check(Has(log, "  Refused: Mod \"Beta Mod\" (folder \"Beta\") needs a newer ChaoGarage loader.") && Has(log, "teleport-v9") && Has(log, "What to do: Install the newest ChaoGarage release"), "summary: the refused mod, its reason and what to do");
          Check(Has(log, "  Not running (only because of the problem above): Mod \"Alpha\", version 1.0.0."), "summary: the healthy mod is listed as not running, not blamed");
          Check(Has(log, "  Skipped: folder \"Other\" (Other Mod, version 1.0)"), "summary: the skipped folder");
          Check(log.rfind("Summary:") < log.rfind("  Not running"), "the block follows its first line"); NothingStarted(r, g); }
        // a [mod] header Windows reads but a strict reader might not (review finding): with a [Main] ID= next to it, the folder is never
        // skipped as another loader's mod; it is judged as before (here each has schema=1 but no other fields: refused, naming the folder).
        auto modHeaderCase = [&](const char* name, const std::string& bytes) {
            auto g = NewGame(name); AddMod(g, M(L"Alpha", "alpha")); Dir(g + L"\\mods\\Odd"); Put(g + L"\\mods\\Odd\\mod.ini", bytes);
            auto r = Run(g, L"v2"); OneDialog(r); Check(!r.dialogs.empty() && Has(r.dialogs[0].second, "Odd") && !Has(Get(g + L"\\mods\\SsasrMods.log"), "another mod loader"), "judged as before, not skipped"); NothingStarted(r, g); };
        modHeaderCase("e20q-mod-no-bracket", "[mod\r\nschema=1\r\n[Main]\r\nID=odd\r\n");
        modHeaderCase("e20r-mod-after-vt", "\x0b[mod]\r\nschema=1\r\n[Main]\r\nID=odd\r\n");
        modHeaderCase("e20s-mod-after-nul", std::string("x=1\0[mod]\r\nschema=1\r\n[Main]\r\nID=odd\r\n", 34));
        modHeaderCase("e20t-mod-comment", "[mod ;both loaders]\r\nschema=1\r\n[Main]\r\nID=odd\r\n");
        // 1.4.0: a racer pack (ID "five-racers") is left out alone, with a plain line, next to the Metal Sonic mod; otherwise it
        // starts as before. The start-up file's flag 16 (the game's code was checked) is accepted, unknown flags are not.
        {
            const char* kMetalLine = "  Skipped: folder \"Pack\" (version 1.0.0): this racer pack and the Metal Sonic mod replace the same game files, so Metal Sonic runs";
            { auto g = NewGame("e20z-pack-alone"); AddMod(g, M(L"Alpha", "alpha")); AddMod(g, M(L"Pack", "five-racers"));
              auto r = Run(g, L"v2"); Check(r.hr == S_OK && r.dialogs.empty() && Get(g + L"\\calls.log") == "init Alpha\ninit Pack\n" && !Has(Get(g + L"\\mods\\SsasrMods.log"), "racer pack"),
                                           "without Metal Sonic the pack starts as before");
              Check(r.steamCode == "no", "without flag 16 the host says the game code was not checked"); }
            { auto g = NewGame("e20za2-steam-code-flag"); AddMod(g, M(L"Alpha", "alpha")); AddMod(g, M(L"Beta", "beta"));
              auto r = Run(g, L"v2-steam-code"); Check(r.hr == S_OK && r.dialogs.empty() && Get(g + L"\\calls.log") == "init Alpha\ninit Beta\n", "flag 16 (game code checked) changes nothing else");
              Check(r.steamCode == "yes", "with flag 16 the host's ChaoGarageSteamGameCode export says the game code was checked"); }
            { auto g = NewGame("e20zb8-unknown-flag-8"); AddMod(g, M(L"Alpha", "alpha")); auto r = Run(g, L"bad-flags-8");
              Check(r.hr == E_INVALIDARG && r.dialogs.empty(), "flag 8 has no meaning and is rejected"); NothingStarted(r, g); }
            { auto g = NewGame("e20zb-unknown-flag"); AddMod(g, M(L"Alpha", "alpha")); auto r = Run(g, L"bad-flags-32");
              Check(r.hr == E_INVALIDARG && r.dialogs.empty(), "an unknown flag is still rejected"); NothingStarted(r, g); }
            { auto g = NewGame("e20zc-pack-and-metal"); std::string original = "synthetic original file"; Dir(g + L"\\Resource"); Put(g + L"\\Resource\\shared.bin", original);
              auto p = M(L"Pack", "five-racers"); p.fileGroupBase = Sha(original); AddMod(g, p); auto m = M(L"Metal", "metal-sonic"); m.fileGroupBase = Sha(original); AddMod(g, m);
              auto r = Run(g, L"v2"); auto log = Get(g + L"\\mods\\SsasrMods.log");
              Check(r.hr == S_OK && r.dialogs.empty() && Get(g + L"\\calls.log") == "init Metal\n", "the pack next to Metal Sonic (the same file): Metal Sonic runs alone, no refusal of every mod");
              Check(Has(log, "Pack: the racer pack is not started (the Metal Sonic mod is installed)") && Has(log, kMetalLine) && !Has(log, "Two mods replace the same resource"), "the summary says why, no conflict");
              Check(r.states == "finished=1;Metal:metal-sonic=2;Pack:five-racers=5", "ChaoGarageGetModStates: Metal Sonic started, the pack left out; got " + r.states); }
        }
        { auto g = NewGame("e20o-summary-not-mods"); AddMod(g, M(L"Alpha", "alpha")); Dir(g + L"\\mods\\Empty"); Dir(g + L"\\mods\\Nested\\Inner"); Put(g + L"\\mods\\Nested\\Inner\\mod.ini", "[mod]\r\nschema=1\r\n"); Dir(g + L"\\mods\\.hidden");
          auto r = Run(g, L"v2"); auto log = Get(g + L"\\mods\\SsasrMods.log");
          Check(r.hr == S_OK && r.dialogs.empty() && Get(g + L"\\calls.log") == "init Alpha\n", "folders without a mod.ini change nothing");
          Check(Has(log, "Summary: 1 mod started, 2 folders skipped. Start order:") && Has(log, "  Skipped: folder \"Empty\": it has no mod.ini, so it is not a mod for ChaoGarage.\r\n") &&
                Has(log, "  Skipped: folder \"Nested\": it has no mod.ini, so it is not a mod for ChaoGarage. Its folder \"Inner\" has one: move that folder itself into the mods folder.") && !Has(log, ".hidden"),
                "summary: folders that are not mods, the one-folder-too-deep hint, no hidden folders"); }
        { auto g = NewGame("e20p-summary-only-others"); Dir(g + L"\\mods\\Other"); Put(g + L"\\mods\\Other\\mod.ini", otherIni);
          auto r = Run(g, L"v2"); Check(r.dialogs.empty() && Get(g + L"\\calls.log").empty() && Has(Get(g + L"\\mods\\SsasrMods.log"), "Summary: no ChaoGarage mods to start; 1 folder skipped."), "summary when only another loader's mods are there"); }
        { auto g = NewGame("e21-plan-v2"); auto a = M(L"Alpha", "alpha"); a.plan = "{\"schema\":2,\"archive_groups\":[]}"; AddMod(g, a);
          auto r = Run(g, L"v2"); OneDialog(r); Check(!r.dialogs.empty() && Has(r.dialogs[0].second, "plan.json uses format version 2") && Has(r.dialogs[0].second, kUrl), "newer plan format: update the loader"); NothingStarted(r, g); }
        { auto g = NewGame("e22-target-descriptive"); auto a = M(L"Alpha", "alpha"); With(a, "{\"target\":{\"executable_sha256\":\"" + std::string(64, 'e') + "\"}}"); AddMod(g, a);
          auto r = Run(g, L"v2"); Check(r.hr == S_OK && r.dialogs.empty(), "another target build is descriptive only");
          Check(Has(Get(g + L"\\mods\\SsasrMods.log"), "descriptive only"), "and is logged"); }
        { auto g = NewGame("e23-not-a-runtime"); auto a = M(L"Alpha", "alpha"); a.runtime = L"fixture_inert_host.dll"; AddMod(g, a);
          auto r = Run(g, L"v2"); OneDialog(r); Check(!r.dialogs.empty() && Has(r.dialogs[0].second, "does not export SsasrModInitialize and SsasrModRollback") && !Has(r.dialogs[0].second, kUrl), "a DLL without the entry points is explained");
          Check(AllSlots(r, "original"), "nothing published"); }
        { auto g = NewGame("e24-same-file"); std::string original = "synthetic original file"; Dir(g + L"\\Resource"); Put(g + L"\\Resource\\shared.bin", original);
          auto a = M(L"Alpha", "alpha"); a.fileGroupBase = Sha(original); AddMod(g, a); auto b = M(L"Beta", "beta"); b.fileGroupBase = Sha(original); AddMod(g, b);
          auto r = Run(g, L"v2"); OneDialog(r); auto t = r.dialogs.empty() ? std::string() : r.dialogs[0].second;
          Check(Has(t, "cannot be used together with another installed mod") && Has(t, "Two mods replace the same resource") && !Has(t, kUrl), "two mods replacing one file: conflict, not a version problem"); NothingStarted(r, g); }
        { auto g = NewGame("e25-foreign-description"); auto a = M(L"Alpha", "alpha"); With(a, "{\"id\":\"someone-else\",\"loader\":{\"host_abi\":1}}"); AddMod(g, a);
          auto r = Run(g, L"v2"); OneDialog(r); Check(!r.dialogs.empty() && Has(r.dialogs[0].second, "is for another mod"), "description for another mod with rules is refused"); NothingStarted(r, g); }
        { auto g = NewGame("e26-example-runtime"); auto a = M(L"Example", "example"); a.runtime = L"example_runtime.dll";
          With(a, "{\"loader\":{\"capabilities\":[\"startup-requirements-check\",\"xpac-member-merge\"]}}"); AddMod(g, a);
          auto r = Run(g, L"v2"); Check(r.hr == S_OK && r.dialogs.empty() && r.runtimes.size() == 1, "the example runtime's own check passes under 1.1.0"); }
        { auto g = NewGame("e27-runtime-check-old-host", true, L"fixture_legacy_host.dll"); Put(g + L"\\example_runtime.dll", Get(g_out + L"\\example_runtime.dll"));
          auto r = Run(g, L"runtime-only", g + L"\\example_runtime.dll");
          Check(r.hr == E_FAIL, "under a host without loader info the runtime refuses");
          Check(r.dialogs.size() == 1 && r.dialogs[0].first == "Example Mod - loader too old" && Has(r.dialogs[0].second, "older than ChaoGarage 1.1.0") && Has(r.dialogs[0].second, kUrl), "and tells the player which loader to get"); }
        { auto g = NewGame("e28-runtime-check-new-host"); Put(g + L"\\example_runtime.dll", Get(g_out + L"\\example_runtime.dll"));
          auto r = Run(g, L"runtime-only", g + L"\\example_runtime.dll"); Check(r.hr == S_OK && r.dialogs.empty(), "the runtime check passes against the shipped 1.1.0 host"); }
        { auto g = NewGame("e29-plain-http-homepage"); auto a = M(L"Alpha", "alpha"); With(a, "{\"homepage\":\"http://example.com/evil\",\"loader\":{\"host_sha256\":\"" + std::string(64, '1') + "\"}}"); AddMod(g, a);
          auto r = Run(g, L"v2"); OneDialog(r); auto t = r.dialogs.empty() ? std::string() : r.dialogs[0].second;
          Check(!Has(t, "http://example.com/evil") && Has(t, "where you downloaded it"), "only https:// homepages are shown"); }
        { auto g = NewGame("e30-junction"); Dir(g + L"\\elsewhere"); auto cmd = L"cmd.exe /c mklink /J \"" + g + L"\\mods\\Linked\" \"" + g + L"\\elsewhere\" >nul";
          _wsystem(cmd.c_str()); Check(Exists(g + L"\\mods\\Linked"), "junction fixture created");
          auto r = Run(g, L"v2"); OneDialog(r); Check(!r.dialogs.empty() && Has(r.dialogs[0].second, "is a link (junction)"), "a junction in mods is explained"); NothingStarted(r, g); }
        // a description that exists but is not a plain readable file may hide a requirement: refused before anything is prepared (review N1)
        auto sidecarCase = [&](const char* name, const std::function<void(const std::wstring& modDir, const std::wstring& game)>& make, const char* says) {
            auto g = NewGame(name); auto a = M(L"Alpha", "alpha"); a.copyGroup = true; AddMod(g, a); AddMod(g, M(L"Beta", "beta"));
            make(g + L"\\mods\\Beta", g);
            auto r = Run(g, L"v2"); Check(r.hr == kWarned, "refused"); OneDialog(r);
            auto t = r.dialogs.empty() ? std::string() : r.dialogs[0].second;
            Check(Has(t, "Mod \"Beta\" has a description file (allstars-mod.json) that the loader cannot use.") && Has(t, says) && !Has(t, kUrl), std::string("explained: ") + says);
            NothingStarted(r, g); Check(!Exists(g + L"\\mods\\Alpha\\.cache"), "nothing prepared for any mod");
        };
        sidecarCase("e31-description-is-folder", [&](const std::wstring& d, const std::wstring&) { Dir(d + L"\\allstars-mod.json"); }, "is a folder, not a description file");
        sidecarCase("e32-description-is-junction", [&](const std::wstring& d, const std::wstring& g) {
            Dir(g + L"\\elsewhere"); _wsystem((L"cmd.exe /c mklink /J \"" + d + L"\\allstars-mod.json\" \"" + g + L"\\elsewhere\" >nul").c_str());
            Check(Exists(d + L"\\allstars-mod.json"), "junction fixture created"); }, "is a link");
        {   // a file symbolic link to a description with an unmet requirement: only when Windows lets this account create one (Developer Mode)
            auto probe = g_work + L"\\symlink-probe"; Wipe(probe); Dir(probe); Put(probe + L"\\target.json", "{}");
            bool can = CreateSymbolicLinkW((probe + L"\\link.json").c_str(), (probe + L"\\target.json").c_str(), SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE) != 0;
            Wipe(probe);
            if (can) sidecarCase("e33-description-is-file-link", [&](const std::wstring& d, const std::wstring& g) {
                Put(g + L"\\target.json", "{\"loader\":{\"host_abi\":2}}");
                Check(CreateSymbolicLinkW((d + L"\\allstars-mod.json").c_str(), (g + L"\\target.json").c_str(), SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE) != 0, "file link created"); }, "is a link");
            else std::printf("SKIP [e33-description-is-file-link] this account cannot create file symbolic links (Developer Mode off); the attribute rule is covered by test_compat\n");
        }
        {   // a description another program holds open exclusively: cannot be read, so the mod is refused
            auto g = NewGame("e34-description-locked"); auto a = M(L"Alpha", "alpha"); a.copyGroup = true; AddMod(g, a);
            auto b = M(L"Beta", "beta"); With(b, "{\"loader\":{\"host_abi\":2}}"); AddMod(g, b);
            Handle lock(CreateFileW((g + L"\\mods\\Beta\\allstars-mod.json").c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr));
            Check(lock.h != INVALID_HANDLE_VALUE, "lock fixture");
            auto r = Run(g, L"v2"); OneDialog(r); auto t = r.dialogs.empty() ? std::string() : r.dialogs[0].second;
            Check(Has(t, "could not be opened (Windows error 32)") && Has(t, "that the loader cannot use"), "an unreadable description is refused, never read as no requirement");
            NothingStarted(r, g); Check(!Exists(g + L"\\mods\\Alpha\\.cache"), "nothing prepared");
        }
        // 1.2.0: one archive changed by several mods, read back through the loader's redirection as the game would read it.
        auto xgame = [&](const char* name) { auto g = NewGame(name); Dir(g + L"\\Resource"); Put(g + L"\\Resource\\test.xpac", Xpac(g_xpac)); Put(g + L"\\read-back.txt", "Resource\\test.xpac"); return g; };
        auto xmod = [&](const wchar_t* folder, const char* id, std::vector<XOp> ops) { auto m = M(folder, id); m.xops = std::move(ops); return m; };
        auto composed = [&](std::map<uint32_t, std::string> changes) { auto m = g_xpac; for (auto& [k, b] : changes) m[k] = b; return Xpac(m); };
        auto started = [&](const std::wstring& g, const Result& r, const std::string& expected, const std::string& what) {
            Check(r.hr == S_OK && r.dialogs.empty() && AllSlots(r, "hooked"), what + ": started without a message");
            Check(Get(g + L"\\read-back.bin") == expected, what + ": the game reads the expected archive"); };
        auto refused = [&](const std::wstring& g, const Result& r, const std::string& says, const std::string& what) {
            Check(r.hr == kWarned, what + ": refused"); OneDialog(r); auto t = r.dialogs.empty() ? std::string() : r.dialogs[0].second;
            Check(Has(t, says) && !Has(t, kUrl), what + ": the message says \"" + says + "\" and is not a loader update"); NothingStarted(r, g); };
        auto logged = [&](const std::wstring& g, const std::string& line) { Check(Has(Get(g + L"\\mods\\SsasrMods.log"), line), "log: " + line); };
        const std::string A20 = "alpha's twenty", B20 = "beta's twenty", AB20 = "alpha's and beta's twenty";
        { auto g = xgame("x01-different-members"); AddMod(g, xmod(L"Alpha", "alpha", {{0x10, "alpha's ten"}})); AddMod(g, xmod(L"Beta", "beta", {{0x30, "beta's thirty"}}));
          auto r = Run(g, L"v2"); started(g, r, composed({{0x10, "alpha's ten"}, {0x30, "beta's thirty"}}), "two mods, different members (as in 1.1.0)"); }
        // 1.4.0: the skipped mod's members are taken out of the combined archive; the other mod's stay.
        { auto g = xgame("x01-skip-alone-files"); AddMod(g, xmod(L"Alpha", "alpha", {{0x10, "alpha's ten"}})); auto b = xmod(L"Beta", "beta", {{0x30, "beta's thirty"}}); b.behavior = "fail"; AddMod(g, b);
          auto r = Run(g, L"v2"); Check(r.hr == S_OK && AllSlots(r, "hooked"), "skipped alone: started"); OneSkipDialog(r, kSkipTitle1);
          Check(Get(g + L"\\read-back.bin") == composed({{0x10, "alpha's ten"}}), "the game reads the archive without the skipped mod's member");
          Check(Get(g + L"\\calls.log") == "init Alpha\ninit Beta\nrollback Beta\n", "only the refusing mod rolled back"); }
        { auto g = xgame("x01-skip-after-game-read"); AddMod(g, xmod(L"Alpha", "alpha", {{0x10, "alpha's ten"}})); auto b = xmod(L"Beta", "beta", {{0x30, "beta's thirty"}}); b.behavior = "fail-after-game-read"; AddMod(g, b);
          auto r = Run(g, L"v2"); Check(r.hr == kWarned && AllSlots(r, "original"), "a combined archive was already opened through the loader: the old rule"); OneDialog(r);
          Check(Get(g + L"\\calls.log") == "init Alpha\ninit Beta\ngame-read ok\nrollback Beta\nrollback Alpha\n", "every mod rolled back");
          Check(Has(Get(g + L"\\mods\\SsasrMods.log"), "Mod \"Beta\" could not be skipped alone (a combined game archive was already opened); every mod is switched off as before."), "the log says why"); }
        // 1.3.2: an original archive is hashed once per start however many mods name it, and remembered across starts.
        { auto g = xgame("x01b-archive-check-once"); AddMod(g, xmod(L"Alpha", "alpha", {{0x10, "alpha's ten"}})); AddMod(g, xmod(L"Beta", "beta", {{0x30, "beta's thirty"}}));
          auto lastLine = [&]() { auto log = Get(g + L"\\mods\\SsasrMods.log"); auto at = log.rfind("Original archives: "); if (at == std::string::npos) return std::string(); auto e = log.find('\n', at); return log.substr(at, e == std::string::npos ? e : e - at); };
          auto record = g + L"\\mods\\.chaogarage-cache\\verified-archives.txt";
          auto r = Run(g, L"v2"); started(g, r, composed({{0x10, "alpha's ten"}, {0x30, "beta's thirty"}}), "two mods naming one archive");
          auto l1 = lastLine(); Check(Has(l1, "Original archives: 1 hashed in full") && Has(l1, "1 reused from earlier in this start, 0 reused from the record"), "first start: hashed once for two mods (" + l1 + ")");
          Check(Exists(record), "first start: the verified archive is recorded");
          r = Run(g, L"v2"); started(g, r, composed({{0x10, "alpha's ten"}, {0x30, "beta's thirty"}}), "second start");
          auto l2 = lastLine(); Check(Has(l2, "Original archives: 0 hashed in full") && Has(l2, "1 reused from earlier in this start, 1 reused from the record"), "second start: not hashed, taken from the record (" + l2 + ")");
          Sleep(30); Put(g + L"\\Resource\\test.xpac", Xpac(g_xpac));   // the same bytes written again: the last-write time differs
          r = Run(g, L"v2"); started(g, r, composed({{0x10, "alpha's ten"}, {0x30, "beta's thirty"}}), "after the file was rewritten");
          auto l3 = lastLine(); Check(Has(l3, "Original archives: 1 hashed in full") && Has(l3, "0 reused from the record"), "a rewritten archive is hashed again (" + l3 + ")");
          r = Run(g, L"v2"); auto l4 = lastLine(); Check(Has(l4, "Original archives: 0 hashed in full"), "and recorded again (" + l4 + ")");
          Put(record, "garbage, not a record\n");
          r = Run(g, L"v2"); started(g, r, composed({{0x10, "alpha's ten"}, {0x30, "beta's thirty"}}), "with a damaged record");
          auto l5 = lastLine(); Check(Has(l5, "Original archives: 1 hashed in full") && Has(l5, "0 reused from the record"), "a damaged record is ignored: hashed in full (" + l5 + ")");
          Put(g + L"\\Resource\\test.xpac", Xpac(g_xpac) + std::string(1, '\x01'));   // a different file now: no record or memory may vouch for it
          r = Run(g, L"v2"); Check(r.hr == kWarned && !r.dialogs.empty(), "an archive that differs from the plan is refused even with a record"); }
        // 1.3.3: each mod's combined layout and its payload files are remembered across starts; any change is hashed again.
        { auto g = xgame("x01c-layouts-and-files-remembered"); AddMod(g, xmod(L"Alpha", "alpha", {{0x10, "alpha's ten"}})); AddMod(g, xmod(L"Beta", "beta", {{0x30, "beta's thirty"}}));
          const auto want = composed({{0x10, "alpha's ten"}, {0x30, "beta's thirty"}});
          auto line = [&](const char* head) { auto log = Get(g + L"\\mods\\SsasrMods.log"); auto at = log.rfind(head); if (at == std::string::npos) return std::string(); auto e = log.find('\n', at); return log.substr(at, e == std::string::npos ? e : e - at); };
          auto timesOf = [](const std::wstring& p, FILETIME& c, FILETIME& w) { Handle f(CreateFileW(p.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr)); FILETIME a{}; GetFileTime(f.h, &c, &a, &w); };
          // writes `bytes` at `at` inside the existing file (same file ID, same size), then puts both dates back
          auto editInPlace = [&](const std::wstring& p, uint64_t at, const std::string& bytes) { FILETIME c{}, w{}; timesOf(p, c, w); Sleep(30);
              Handle f(CreateFileW(p.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr)); seek(f.h, at); write(f.h, bytes.data(), (DWORD)bytes.size()); SetFileTime(f.h, &c, nullptr, &w); };
          auto r = Run(g, L"v2"); started(g, r, want, "first start");
          auto c1 = line("Combined archives: "), f1 = line("Archive payload files: ");
          Check(Has(c1, "Combined archives: 2 hashed in full") && Has(c1, "0 reused from the record"), "first start: both layouts hashed in full (" + c1 + ")");
          Check(Has(f1, "Archive payload files: 2 hashed in full") && Has(f1, "0 reused from the record"), "first start: both payloads hashed in full (" + f1 + ")");
          Check(Exists(g + L"\\mods\\.chaogarage-cache\\verified-composed.txt") && Exists(g + L"\\mods\\.chaogarage-cache\\verified-mod-files.txt"), "first start: both records written");
          r = Run(g, L"v2"); started(g, r, want, "second start (served the same bytes)");
          auto c2 = line("Combined archives: "), f2 = line("Archive payload files: ");
          Check(Has(c2, "Combined archives: 0 hashed in full") && Has(c2, "2 reused from the record"), "second start: layouts taken from the record (" + c2 + ")");
          Check(Has(f2, "Archive payload files: 0 hashed in full") && Has(f2, "2 reused from the record"), "second start: payloads taken from the record (" + f2 + ")");
          // a payload changed in place to other bytes of the same size, its dates put back: refused (its change time moved)
          const auto alphaPayload = g + L"\\mods\\Alpha\\payloads\\00000010.bin";
          editInPlace(alphaPayload, 0, "A");
          r = Run(g, L"v2"); Check(r.hr == kWarned && !r.dialogs.empty(), "a payload changed in place, size and dates kept: refused, no record vouches for it");
          Check(Has(Get(g + L"\\mods\\SsasrMods.log"), "Payload hash mismatch"), "(the payload check names it)");
          Put(alphaPayload, "alpha's ten");
          r = Run(g, L"v2"); started(g, r, want, "the payload put back");
          auto f3 = line("Archive payload files: "), c3 = line("Combined archives: ");
          Check(Has(f3, "Archive payload files: 1 hashed in full") && Has(f3, "1 reused from the record"), "the rewritten payload is hashed again, the other one comes from its record (" + f3 + ")");
          Check(Has(c3, "Combined archives: 0 hashed in full"), "the layouts are still the recorded ones (same plans, same checked inputs) (" + c3 + ")");
          // a member of the original that both mods keep, changed in place with size and dates put back: refused (1.3.2 caught it
          // only with the full layout hash; now the original's identity shows it)
          { const auto original = g + L"\\Resource\\test.xpac"; const auto bytes = Xpac(g_xpac); auto at = bytes.find("original twenty"); Check(at != std::string::npos, "(member 20 found)");
            editInPlace(original, at, "O");
            r = Run(g, L"v2"); Check(r.hr == kWarned && !r.dialogs.empty(), "a kept member of the original changed in place, size and dates kept: refused");
            Put(original, bytes); }
          r = Run(g, L"v2"); started(g, r, want, "the original put back");
          r = Run(g, L"v2"); auto c4 = line("Combined archives: "); Check(Has(c4, "Combined archives: 0 hashed in full") && Has(c4, "2 reused from the record"), "(back to the records) (" + c4 + ")");
          // a damaged layout record: both hashed in full, the game is served the same bytes
          Put(g + L"\\mods\\.chaogarage-cache\\verified-composed.txt", "chaogarage-verified-composed 1\ngarbage\n");
          r = Run(g, L"v2"); started(g, r, want, "with a damaged layout record");
          auto c5 = line("Combined archives: "); Check(Has(c5, "Combined archives: 2 hashed in full") && Has(c5, "0 reused from the record"), "a damaged layout record is ignored (" + c5 + ")");
          // Beta's plan changes (it adds a member): only Beta's layout is hashed again
          AddMod(g, xmod(L"Beta", "beta", {{0x30, "beta's thirty"}, {0x70, "beta's seventy"}}));
          const auto want2 = composed({{0x10, "alpha's ten"}, {0x30, "beta's thirty"}, {0x70, "beta's seventy"}});
          r = Run(g, L"v2"); started(g, r, want2, "after Beta's update");
          auto c6 = line("Combined archives: "); Check(Has(c6, "Combined archives: 1 hashed in full") && Has(c6, "1 reused from the record"), "a changed plan: that mod's layout is hashed again, the other comes from its record (" + c6 + ")");
          r = Run(g, L"v2"); started(g, r, want2, "the start after");
          auto c7 = line("Combined archives: "); Check(Has(c7, "Combined archives: 0 hashed in full") && Has(c7, "2 reused from the record"), "and then both from the record (" + c7 + ")"); }
        // 1.3.3: a plan whose promised layout hash is wrong is refused, and no record is written for it.
        { auto g = xgame("x01d-wrong-layout-hash-never-recorded"); auto m = xmod(L"Alpha", "alpha", {{0x10, "alpha's ten"}}); AddMod(g, m);
          auto planPath = g + L"\\mods\\Alpha\\plan.json"; auto plan = Get(planPath); auto at = plan.find("\"expected_composed_sha256\":\""); Check(at != std::string::npos, "(the plan names its layout hash)");
          if (at != std::string::npos) { at += 28; plan[at] = plan[at] == '0' ? '1' : '0'; Put(planPath, plan);
              auto ini = Get(g + L"\\mods\\Alpha\\mod.ini"); auto p = ini.find("plan_sha256="); if (p != std::string::npos) { auto e = ini.find_first_of("\r\n", p); ini = ini.substr(0, p) + "plan_sha256=" + Sha(plan) + ini.substr(e); Put(g + L"\\mods\\Alpha\\mod.ini", ini); } }
          auto r = Run(g, L"v2"); Check(r.hr == kWarned && !r.dialogs.empty() && Has(Get(g + L"\\mods\\SsasrMods.log"), "Virtual archive output hash mismatch"), "a wrong layout hash in the plan: refused");
          auto count = [&](const std::string& what) { auto log = Get(g + L"\\mods\\SsasrMods.log"); size_t n = 0; for (auto p = log.find(what); p != std::string::npos; p = log.find(what, p + 1)) ++n; return n; };
          auto before = count("Virtual archive output hash mismatch");
          r = Run(g, L"v2"); Check(r.hr == kWarned && count("Virtual archive output hash mismatch") > before, "and refused again by the same full check at the next start (the log is appended: this start's own line)");
          auto rec = Get(g + L"\\mods\\.chaogarage-cache\\verified-composed.txt"); Check(rec.empty() || rec.find("alpha*") == std::string::npos, "no layout record for it"); }
        // 1.3.3, in this process: virtual_xpac() itself checks the full layout hash BEFORE it remembers anything (the order that keeps a
        // record from ever vouching for a wrong hash; a refused start writes no records anyway, so only this case can see it), and a
        // remembered layout serves exactly the layout's bytes.
        { auto g = NewGame("x01e-layout-record-order"); Dir(g + L"\\Resource"); Put(g + L"\\Resource\\test.xpac", Xpac(g_xpac)); Dir(g + L"\\mods\\M"); Dir(g + L"\\mods\\M\\payloads");
          const std::string payload = "m's own ten"; Put(g + L"\\mods\\M\\payloads\\p.bin", payload);
          const auto out = composed({{0x10, payload}}); const std::string base = Sha(Xpac(g_xpac));
          auto group = [&](const std::string& expected) { return JsonParser("{\"path\":\"Resource/test.xpac\",\"format\":\"xpac\",\"base_sha256\":\"" + base + "\",\"expected_composed_sha256\":\"" + expected +
              "\",\"expected_composed_size\":" + std::to_string(out.size()) + ",\"expected_member_count\":" + std::to_string(g_xpac.size()) + ",\"operations\":[{\"key\":\"00000010\",\"kind\":\"replace\",\"base_stored_sha256\":\"" +
              Sha(g_xpac.at(0x10)) + "\",\"payload\":\"payloads/p.bin\",\"payload_sha256\":\"" + Sha(payload) + "\",\"stored_size\":" + std::to_string(payload.size()) + "}]}").parse(); };
          const std::wstring source = g + L"\\Resource\\test.xpac", mod = g + L"\\mods\\M", rec = g + L"\\mods\\.chaogarage-cache\\verified-composed.txt";
          archive_cache::set_directory(g + L"\\mods\\.chaogarage-cache"); archive_cache::set_build(Sha("e2e build"));
          const std::string wrong = Sha("not this layout"), planA = Sha("plan a"), planB = Sha("plan b");
          std::string what; try { virtual_xpac(source, mod, group(wrong), planA, 0); } catch (const std::exception& e) { what = e.what(); }
          Check(what == "Virtual archive output hash mismatch", "in process: a wrong promised layout hash throws the layout message (" + what + ")");
          auto place = archive_cache::composed_place(mod, source); auto material = archive_cache::composed_material(planA, 0, source, base, wrong, out.size(), g_xpac.size());
          Check(!archive_cache::composed_known(place, material, wrong), "in process: nothing in memory vouches for the wrong hash");
          archive_cache::forget_memory();   // the end of a "start": records are written
          Check(!archive_cache::composed_known(place, material, wrong) && !Has(Get(rec), "|" + wrong), "in process: and nothing on disk either, after the records were written");
          auto& st = archive_cache::state().stats; const auto hashed0 = st.composedHashed, known0 = st.composedFromRecord;
          auto a = virtual_xpac(source, mod, group(Sha(out)), planB, 0); archive_cache::forget_memory();
          Check(st.composedHashed == hashed0 + 1 && Has(Get(rec), "|" + Sha(out)), "in process: the right layout is hashed in full once, then recorded");
          a = virtual_xpac(source, mod, group(Sha(out)), planB, 0);
          Check(st.composedHashed == hashed0 + 1 && st.composedFromRecord == known0 + 1, "in process: at the next start it comes from the record");
          std::string got(out.size(), '\0'); DWORD n = a->readAt(0, got.data(), (DWORD)got.size());
          Check(n == out.size() && got == out, "in process: a remembered layout serves exactly the layout's bytes");
          a.reset(); archive_cache::set_directory(L""); archive_cache::set_build(""); }
        { auto g = xgame("x02-same-member"); AddMod(g, xmod(L"Alpha", "alpha", {{0x20, A20}})); AddMod(g, xmod(L"Beta", "beta", {{0x20, B20}}));
          auto r = Run(g, L"v2"); refused(g, r, "Two mods change the same archive member (alpha and beta, member 00000020)", "same member, nothing declared");
          Check(!r.dialogs.empty() && Has(r.dialogs[0].second, "cannot be used together with another installed mod"), "still the conflict message"); }
        { auto g = xgame("x03-variant-of-the-later-mod"); AddMod(g, xmod(L"Alpha", "alpha", {{0x10, "alpha's ten"}, {0x20, A20}}));
          AddMod(g, xmod(L"Beta", "beta", {{0x20, B20, false, {{Sha(A20), AB20}}}, {0x30, "beta's thirty"}}));
          auto r = Run(g, L"v2"); started(g, r, composed({{0x10, "alpha's ten"}, {0x20, AB20}, {0x30, "beta's thirty"}}), "the later mod's variant for the earlier one's content");
          logged(g, "Resource\\test.xpac, member 00000020: beta's version made for alpha's change is used (both changes)"); }
        { auto g = xgame("x04-variant-of-the-earlier-mod"); AddMod(g, xmod(L"Alpha", "alpha", {{0x20, A20, false, {{Sha(B20), AB20}}}})); AddMod(g, xmod(L"Beta", "beta", {{0x20, B20}}));
          auto r = Run(g, L"v2"); started(g, r, composed({{0x20, AB20}}), "the earlier mod's variant for the later one's content");
          logged(g, "member 00000020: alpha's version made for beta's change is used (both changes)"); }
        { auto g = xgame("x05-variant-for-other-content"); AddMod(g, xmod(L"Alpha", "alpha", {{0x20, A20}})); AddMod(g, xmod(L"Beta", "beta", {{0x20, B20, false, {{Sha("an older alpha's twenty"), AB20}}}}));
          auto r = Run(g, L"v2"); refused(g, r, "Two mods change the same archive member (alpha and beta, member 00000020)", "a variant for another version of the other mod is not used"); }
        { auto g = xgame("x06-later-optional"); AddMod(g, xmod(L"Alpha", "alpha", {{0x20, A20}})); AddMod(g, xmod(L"Beta", "beta", {{0x20, B20, true}, {0x30, "beta's thirty"}}));
          auto r = Run(g, L"v2"); started(g, r, composed({{0x20, A20}, {0x30, "beta's thirty"}}), "the later mod's optional change gives way, its others stay");
          logged(g, "member 00000020: beta's optional change is skipped; alpha's is used"); }
        { auto g = xgame("x07-earlier-optional"); AddMod(g, xmod(L"Alpha", "alpha", {{0x20, A20, true}})); AddMod(g, xmod(L"Beta", "beta", {{0x20, B20}}));
          auto r = Run(g, L"v2"); started(g, r, composed({{0x20, B20}}), "the earlier mod's optional change gives way");
          logged(g, "member 00000020: alpha's optional change is skipped; beta's is used"); }
        { auto g = xgame("x08-both-optional"); AddMod(g, xmod(L"Alpha", "alpha", {{0x20, A20, true}})); AddMod(g, xmod(L"Beta", "beta", {{0x20, B20, true}}));
          auto r = Run(g, L"v2"); started(g, r, composed({{0x20, A20}}), "both optional: the earlier (folder order) is kept"); }
        { auto g = xgame("x09-variant-before-optional"); AddMod(g, xmod(L"Alpha", "alpha", {{0x20, A20}})); AddMod(g, xmod(L"Beta", "beta", {{0x20, B20, true, {{Sha(A20), AB20}}}}));
          auto r = Run(g, L"v2"); started(g, r, composed({{0x20, AB20}}), "a fitting variant is used even when the change is optional"); }
        { auto g = xgame("x10-two-different-variants"); AddMod(g, xmod(L"Alpha", "alpha", {{0x20, A20, false, {{Sha(B20), "alpha's mix"}}}})); AddMod(g, xmod(L"Beta", "beta", {{0x20, B20, false, {{Sha(A20), "beta's mix"}}}}));
          auto r = Run(g, L"v2"); refused(g, r, "each has its own version made for the other's", "two different combined versions are not guessed between"); }
        { auto g = xgame("x11-two-equal-variants"); AddMod(g, xmod(L"Alpha", "alpha", {{0x20, A20, false, {{Sha(B20), AB20}}}})); AddMod(g, xmod(L"Beta", "beta", {{0x20, B20, false, {{Sha(A20), AB20}}}}));
          auto r = Run(g, L"v2"); started(g, r, composed({{0x20, AB20}}), "two identical combined versions"); }
        { auto g = xgame("x12-three-mods"); AddMod(g, xmod(L"Alpha", "alpha", {{0x20, A20}})); AddMod(g, xmod(L"Beta", "beta", {{0x20, B20, false, {{Sha(A20), AB20}}}}));
          AddMod(g, xmod(L"Gamma", "gamma", {{0x20, "gamma's twenty", false, {{Sha(A20), "gamma on alpha"}, {Sha(AB20), "all three"}}}}));
          auto r = Run(g, L"v2"); started(g, r, composed({{0x20, "all three"}}), "a third mod's variant for the combined content");
          logged(g, "member 00000020: gamma's version made for alpha + beta's change is used (both changes)"); }
        { auto g = xgame("x13-third-without-variant"); AddMod(g, xmod(L"Alpha", "alpha", {{0x20, A20}})); AddMod(g, xmod(L"Beta", "beta", {{0x20, B20, false, {{Sha(A20), AB20}}}}));
          AddMod(g, xmod(L"Gamma", "gamma", {{0x20, "gamma's twenty", false, {{Sha(A20), "gamma on alpha"}}}}));
          auto r = Run(g, L"v2"); refused(g, r, "Two mods change the same archive member (alpha + beta and gamma, member 00000020)", "a variant for one part of a combination is not used"); }
        { auto g = xgame("x14-added-member"); AddMod(g, xmod(L"Alpha", "alpha", {{0x40, "alpha's forty"}})); AddMod(g, xmod(L"Beta", "beta", {{0x40, "beta's forty", false, {{Sha("alpha's forty"), "both forties"}}}}));
          auto r = Run(g, L"v2"); started(g, r, composed({{0x40, "both forties"}}), "a member both mods add"); }
        { auto g = xgame("x15-optional-wrong-type"); AddMod(g, xmod(L"Alpha", "alpha", {{0x20, A20}})); AddMod(g, xmod(L"Beta", "beta", {{0x30, "beta's thirty", false, {}, ",\"optional\":\"yes\""}}));
          auto r = Run(g, L"v2"); refused(g, r, "Invalid optional flag", "a wrongly typed optional flag is never read as absent"); }
        { auto g = xgame("x16-variant-hash-in-capitals"); AddMod(g, xmod(L"Alpha", "alpha", {{0x20, A20}}));
          std::string upper = Sha(A20); for (auto& ch : upper) ch = (char)toupper((unsigned char)ch);
          AddMod(g, xmod(L"Beta", "beta", {{0x20, B20, false, {{upper, AB20}}}}));
          auto r = Run(g, L"v2"); refused(g, r, "Invalid variant over_payload_sha256", "a variant hash must be exact"); }
        { auto g = xgame("x17-variant-payload-damaged"); AddMod(g, xmod(L"Alpha", "alpha", {{0x20, A20}})); AddMod(g, xmod(L"Beta", "beta", {{0x20, B20, false, {{Sha(A20), AB20}}}}));
          Put(g + L"\\mods\\Beta\\payloads\\00000020-v0.bin", "damaged");
          auto r = Run(g, L"v2"); refused(g, r, "has files that are missing or do not match", "a damaged variant payload is refused even when unused elsewhere"); }
        { auto g = xgame("x18-variants-not-a-list"); AddMod(g, xmod(L"Beta", "beta", {{0x20, B20, false, {}, ",\"variants\":{}"}}));
          auto r = Run(g, L"v2"); refused(g, r, "Expected array", "variants must be a list"); }
        { auto g = xgame("x19-metal-and-multiplayer"); AddMod(g, xmod(L"Metal Sonic", "metal-sonic", {{0x20, "metal's twenty"}, {0x30, "metal's thirty"}}));
          auto mp = xmod(L"Steam Multiplayer", "steam-multiplayer", {{0x20, "keys on the original", false, {{Sha("metal's twenty"), "keys on metal's"}}}, {0x10, "steam tiles"}});
          With(mp, "{\"manifest_schema\":\"allstars-mod/1\",\"must_understand\":[\"loader-requirements/1\"],\"loader\":{\"capabilities\":[\"xpac-member-variants\",\"xpac-member-optional\"]}}"); AddMod(g, mp);
          auto r = Run(g, L"v2"); started(g, r, composed({{0x10, "steam tiles"}, {0x20, "keys on metal's"}, {0x30, "metal's thirty"}}), "Metal Sonic and the multiplayer mod's key pictures");
          Check(Get(g + L"\\calls.log") == "init Metal Sonic\ninit Steam Multiplayer\n", "both runtimes started, metal-sonic first");
          logged(g, "member 00000020: steam-multiplayer's version made for metal-sonic's change is used (both changes)"); }
        { auto g = xgame("x20-multiplayer-alone"); auto mp = xmod(L"Steam Multiplayer", "steam-multiplayer", {{0x20, "keys on the original", false, {{Sha("metal's twenty"), "keys on metal's"}}}});
          AddMod(g, mp); auto r = Run(g, L"v2"); started(g, r, composed({{0x20, "keys on the original"}}), "the multiplayer mod alone uses its own payload"); }
        // An earlier mod's variant after it was merged once already (its variant payload moved with its sources; review of 1.2.0).
        { auto g = xgame("x21-variant-after-a-merge"); AddMod(g, xmod(L"Alpha", "alpha", {{0x10, "alpha's ten"}}));
          AddMod(g, xmod(L"Beta", "beta", {{0x20, B20, false, {{Sha("gamma's twenty"), "beta on gamma"}}}})); AddMod(g, xmod(L"Gamma", "gamma", {{0x20, "gamma's twenty"}}));
          auto r = Run(g, L"v2"); started(g, r, composed({{0x10, "alpha's ten"}, {0x20, "beta on gamma"}}), "a variant of a mod merged before the other one");
          logged(g, "member 00000020: beta's version made for gamma's change is used (both changes)"); }
        { auto g = xgame("x22-variant-after-an-optional"); AddMod(g, xmod(L"Alpha", "alpha", {{0x20, A20, true}}));
          AddMod(g, xmod(L"Beta", "beta", {{0x20, B20, false, {{Sha("gamma's twenty"), "beta on gamma"}}}})); AddMod(g, xmod(L"Gamma", "gamma", {{0x20, "gamma's twenty"}}));
          auto r = Run(g, L"v2"); started(g, r, composed({{0x20, "beta on gamma"}}), "a variant of the change an optional one gave way to"); }
        // 1.3.0: member patches, applied after the whole-member changes, kept in mods\.chaogarage-cache. The expected members
        // are what the patch engine builds (its rules are checked by test_members); here: the loader's plan reading, order,
        // clashes, messages, cache and what the game reads.
        auto ssrtOp = [&](uint32_t key, const std::string& json, bool optional = false) { XOp o{key, {}, optional}; o.patchFormat = "ssrt-patch/1"; o.patchJson = json; return o; };
        auto sceneOp = [&](uint32_t key, const std::string& json, const std::map<std::string, std::string>& files, bool optional = false) {
            XOp o{key, {}, optional}; o.patchFormat = "scene-patch/1"; o.patchJson = json; o.patchFiles = files; return o; };
        auto ssrtBuilt = [&](const std::string& base, const std::vector<std::pair<const char*, std::string>>& list) {
            std::vector<PatchInput<SsrtPatch>> in; for (auto& [who, json] : list) in.push_back({who, false, ssrt_patch_read(JsonParser(json).parse())});
            return compose_patches<SsrtPatch>(in, [&](const std::vector<const PatchInput<SsrtPatch>*>& use) { return ssrt_apply(base, use); }).data; };
        auto cacheDirs = [&](const std::wstring& g) { std::vector<std::wstring> r; WIN32_FIND_DATAW d; HANDLE f = FindFirstFileW((g + L"\\mods\\.chaogarage-cache\\*").c_str(), &d);
            if (f != INVALID_HANDLE_VALUE) { do { std::wstring n = d.cFileName; if (n.size() == 64) r.push_back(g + L"\\mods\\.chaogarage-cache\\" + n); } while (FindNextFileW(f, &d)); FindClose(f); } return r; };
        auto lines = [&](const std::wstring& g, const std::string& what) { auto log = Get(g + L"\\mods\\SsasrMods.log"); size_t n = 0, p = 0; while ((p = log.find(what, p)) != std::string::npos) { ++n; p += what.size(); } return n; };
        const std::string egg98 = fixture::addRow("add", "Item98", 3), other98 = fixture::addRow("add", "Item98", 4);
        { auto g = xgame("pt01-table-patch"); auto egg = xmod(L"Egg Hangar", "egg-hangar", {ssrtOp(0x50, egg98)});
          With(egg, "{\"loader\":{\"capabilities\":[\"xpac-member-patch-ssrt\",\"xpac-member-patch-scene\"]}}"); AddMod(g, egg);
          auto want = composed({{0x50, ssrtBuilt(g_table, {{"egg-hangar", egg98}})}});
          auto r = Run(g, L"v2"); started(g, r, want, "a table patch alone (capabilities declared)");
          logged(g, "Resource\\test.xpac, member 00000050: patches of egg-hangar applied");
          auto dirs = cacheDirs(g); Check(dirs.size() == 1 && Exists(dirs[0] + L"\\member.bin") && Exists(dirs[0] + L"\\info.json"), "one cache entry");
          r = Run(g, L"v2"); started(g, r, want, "second start"); logged(g, "member 00000050: patches of egg-hangar applied (result reused)");
          if (!dirs.empty()) { Put(dirs[0] + L"\\member.bin", "damaged"); r = Run(g, L"v2"); started(g, r, want, "a damaged cache entry is rebuilt");
            Check(lines(g, "member 00000050: patches of egg-hangar applied\r\n") == 2, "rebuilt, not reused"); Check(cacheDirs(g).size() == 1, "still one cache entry");
            // Another copy of the game holds the same result open while this one rebuilds it (its info.json was lost).
            Put(dirs[0] + L"\\info.json", "{}");
            { Handle held(CreateFileW((dirs[0] + L"\\member.bin").c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr)); Check(held.h != INVALID_HANDLE_VALUE, "hold the cache file");
              r = Run(g, L"v2"); started(g, r, want, "the same result already published and held by another copy is used"); }
            Check(lines(g, "member 00000050: patches of egg-hangar applied\r\n") == 3, "rebuilt while held"); } }
        { auto g = xgame("pt11-patch-does-not-fit-the-original"); AddMod(g, xmod(L"Egg Hangar", "egg-hangar", {ssrtOp(0x50, egg98)}));
          // The plan pins the result of this patch, but the patch file adds a row the original has with other content.
          auto bad = fixture::addRow("add", "Item1", 99); Put(g + L"\\mods\\Egg Hangar\\payloads\\patch-00000050\\patch.json", bad);
          auto plan = Get(g + L"\\mods\\Egg Hangar\\plan.json"); auto at = plan.find(Sha(egg98)); plan.replace(at, 64, Sha(bad)); Put(g + L"\\mods\\Egg Hangar\\plan.json", plan);
          auto ini = Get(g + L"\\mods\\Egg Hangar\\mod.ini"); auto pin = ini.find("plan_sha256=") + 12; ini.replace(pin, 64, Sha(plan)); Put(g + L"\\mods\\Egg Hangar\\mod.ini", ini);
          auto r = Run(g, L"v2"); refused(g, r, "has files that are missing or do not match", "a patch that does not apply to the original member is the mod's files, not the loader");
          Check(!r.dialogs.empty() && Has(r.dialogs[0].second, "it does not apply"), "the detail says the patch does not apply"); }
        { auto g = xgame("pt02-patch-over-a-whole-member"); auto t1 = ssrtBuilt(g_table, {{"pack", fixture::addRow("add", "Item93", 9)}});
          AddMod(g, xmod(L"All-Stars Roster Pack", "allstars-roster-pack", {{0x50, t1}})); AddMod(g, xmod(L"Egg Hangar", "egg-hangar", {ssrtOp(0x50, egg98)}));
          auto r = Run(g, L"v2"); started(g, r, composed({{0x50, ssrtBuilt(t1, {{"egg-hangar", egg98}})}}), "a patch on top of another mod's whole member"); }
        { auto g = xgame("pt03-patch-over-a-later-whole-member"); auto t1 = ssrtBuilt(g_table, {{"pack", fixture::addRow("add", "Item93", 9)}});
          AddMod(g, xmod(L"Egg Hangar", "egg-hangar", {ssrtOp(0x50, egg98)})); AddMod(g, xmod(L"Zeta Pack", "zeta", {{0x50, t1}}));
          auto r = Run(g, L"v2"); started(g, r, composed({{0x50, ssrtBuilt(t1, {{"egg-hangar", egg98}})}}), "whole members first, whatever the folder order"); }
        { auto g = xgame("pt04-two-patches-clash"); AddMod(g, xmod(L"Alpha", "alpha", {ssrtOp(0x50, other98)})); AddMod(g, xmod(L"Beta", "beta", {ssrtOp(0x50, egg98)}));
          auto r = Run(g, L"v2"); refused(g, r, "Two mods change the same entry of archive member 00000050 (beta and alpha: table Sheet1 row Item98", "two patches, one row, different content");
          Check(!r.dialogs.empty() && Has(Entry(r.dialogs[0].second, "Beta"), "cannot be used together with another installed mod"), "the later mod is named, as a conflict"); }
        { auto g = xgame("pt05-optional-patch-gives-way"); AddMod(g, xmod(L"Alpha", "alpha", {ssrtOp(0x50, other98)})); AddMod(g, xmod(L"Beta", "beta", {ssrtOp(0x50, egg98, true), {0x30, "beta's thirty"}}));
          auto r = Run(g, L"v2"); started(g, r, composed({{0x30, "beta's thirty"}, {0x50, ssrtBuilt(g_table, {{"alpha", other98}})}}), "the optional patch gives way, the mod's other changes stay");
          logged(g, "member 00000050: beta's optional patch gives way (table Sheet1 row Item98 is added by both with different content; alpha kept)"); }
        { auto g = xgame("pt06-result-not-what-the-plan-names"); auto o = ssrtOp(0x50, egg98); o.badOnStock = true; AddMod(g, xmod(L"Egg Hangar", "egg-hangar", {o}));
          auto r = Run(g, L"v2"); refused(g, r, "has files that are missing or do not match", "a patch whose result differs from its plan's pin"); Check(cacheDirs(g).empty(), "nothing cached"); }
        { auto g = xgame("pt07-patch-file-damaged"); AddMod(g, xmod(L"Egg Hangar", "egg-hangar", {ssrtOp(0x50, egg98)}));
          Put(g + L"\\mods\\Egg Hangar\\payloads\\patch-00000050\\patch.json", other98);
          auto r = Run(g, L"v2"); refused(g, r, "Patch hash mismatch", "a damaged patch file"); }
        { auto g = xgame("pt08-patch-with-variants"); AddMod(g, xmod(L"Egg Hangar", "egg-hangar", {[&] { auto o = ssrtOp(0x50, egg98); o.raw = ",\"variants\":[]"; return o; }()}));
          auto r = Run(g, L"v2"); refused(g, r, "A patch takes no variants", "variants on a patch"); }
        { auto g = xgame("pt09-patch-of-a-missing-member"); AddMod(g, xmod(L"Egg Hangar", "egg-hangar", {ssrtOp(0x99, egg98)}));
          auto r = Run(g, L"v2"); refused(g, r, "Patched member absent", "a patch of a member the archive does not have"); }
        { auto g = xgame("pt10-scenes"); auto metalImg = fixture::dds('m'), eggImg = fixture::dds('e'), steamImg = fixture::dds('s');
          auto metal = fixture::scene_file({{0x10, "TEN"}, {0x15, "METAL"}, {0x20, "NOTHING"}}, {{0x100, 0}, {0x200, 1}, {0x150, 2}}, {g_img0, g_img1, metalImg});
          auto hex = [](float a) { return patch_bytes_hex(fixture::rect(a)); };
          std::string eggJson = R"({"format":"scene-patch/1","images":[{"file":"images/egg.dds","sha256":")" + Sha(eggImg) + R"("}],"pictures":[{"mode":"add_if_absent","key":"00000150","rect_hex":")" + hex(5) +
              R"(","image_sha256":")" + Sha(eggImg) + R"("},{"mode":"add","key":"00000160","rect_hex":")" + hex(6) + R"(","image_sha256":")" + Sha(eggImg) + R"("}],"texts":[{"mode":"add","key":"00000016","text":"EGG HANGAR"}]})";
          std::string steamJson = R"({"format":"scene-patch/1","replace_images":[{"old_sha256":")" + Sha(g_img1) + R"(","file":"images/steam.dds","sha256":")" + Sha(steamImg) +
              R"("}],"texts":[{"mode":"set","key":"00000020","text":"UNMUTE","expect_text":"NOTHING"}]})";
          AddMod(g, xmod(L"Egg Hangar", "egg-hangar", {sceneOp(0x60, eggJson, {{"images/egg.dds", eggImg}})}));
          AddMod(g, xmod(L"Metal Sonic", "metal-sonic", {{0x60, metal}}));
          AddMod(g, xmod(L"Steam Multiplayer", "steam-multiplayer", {sceneOp(0x60, steamJson, {{"images/steam.dds", steamImg}})}));
          std::vector<PatchInput<ScenePatch>> in{{"egg-hangar", false, scene_patch_read(JsonParser(eggJson).parse(), [&](const std::string&) { return eggImg; })},
                                                 {"steam-multiplayer", false, scene_patch_read(JsonParser(steamJson).parse(), [&](const std::string&) { return steamImg; })}};
          auto want = compose_patches<ScenePatch>(in, [&](const std::vector<const PatchInput<ScenePatch>*>& use) { return scene_apply(metal, use, 6); }).data;
          auto r = Run(g, L"v2"); started(g, r, composed({{0x60, want}}), "Metal's whole scene, then Egg's and Steam Multiplayer's patches");
          logged(g, "member 00000060: patches of egg-hangar, steam-multiplayer applied");
          logged(g, "member 00000060: picture 00000150 from egg-hangar is left as it is (already there)");
          auto back = Get(g + L"\\read-back.bin"); auto sc = scene_unpack(want); auto pics = ptex_read(sc.chunks[1][0].data);
          Check(pics.pictures.size() == 4 && pics.images[pics.pictures.at(0x150).image] == metalImg && pics.images[pics.pictures.at(0x200).image] == steamImg && pics.images[pics.pictures.at(0x160).image] == eggImg,
                "Metal's picture kept, Steam's image repainted, Egg's new picture added"); }
        // 1.3.0: several mods seed one shader cache.
        auto shaderMod = [&](const std::wstring& g, const wchar_t* folder, const char* id, const std::string& seed) {
            auto m = M(folder, id); m.plan = "{\"schema\":1,\"archive_groups\":[{\"path\":\"ShaderCache/scene~PS_46.rtsc\",\"format\":\"rtsc_merge\",\"payload\":\"payloads/seed.rtsc\",\"payload_sha256\":\"" + Sha(seed) + "\",\"key_size\":28}]}";
            AddMod(g, m); Dir(g + L"\\mods\\" + folder + L"\\payloads"); Put(g + L"\\mods\\" + folder + L"\\payloads\\seed.rtsc", seed); };
        auto shaderGame = [&](const char* name, bool original) { auto g = NewGame(name); Dir(g + L"\\ShaderCache"); Put(g + L"\\read-back.txt", "ShaderCache\\scene~PS_46.rtsc");
            if (original) Put(g + L"\\ShaderCache\\scene~PS_46.rtsc", fixture::shader_file({fixture::shader_record('g', 1), fixture::shader_record('a', 9)})); return g; };
        { auto g = shaderGame("sh01-two-mods-one-shader-cache", true);
          shaderMod(g, L"Alpha", "alpha", fixture::shader_file({fixture::shader_record('a', 2), fixture::shader_record('b', 2)})); shaderMod(g, L"Beta", "beta", fixture::shader_file({fixture::shader_record('c', 3), fixture::shader_record('b', 2)}));
          auto r = Run(g, L"v2"); Check(r.hr == S_OK && r.dialogs.empty(), "two mods seed one shader cache: started");
          Check(Get(g + L"\\read-back.bin") == fixture::shader_file({fixture::shader_record('g', 1), fixture::shader_record('a', 9), fixture::shader_record('b', 2), fixture::shader_record('c', 3)}),
                "the game's records first, then both mods' (the same record twice is fine)");
          logged(g, "ShaderCache\\scene~PS_46.rtsc: shader records of alpha, beta merged"); }
        { auto g = shaderGame("sh02-shader-records-clash", false);
          shaderMod(g, L"Alpha", "alpha", fixture::shader_file({fixture::shader_record('b', 2)})); shaderMod(g, L"Beta", "beta", fixture::shader_file({fixture::shader_record('b', 7)}));
          auto r = Run(g, L"v2"); refused(g, r, "Two mods change the same entry (beta and alpha: shader key 62626262... has different records)", "one shader key, two different records"); }
        if (!prevRelease.empty()) {
            // The previous release (1.1.0) meeting a mod that needs 1.2.0: the player is told to update the loader, before anything starts.
            { auto g = NewGame("p03-prev-release-needs-update", true, L"ChaoGarage.dll", prevRelease); Dir(g + L"\\Resource"); Put(g + L"\\Resource\\test.xpac", Xpac(g_xpac));
              AddMod(g, xmod(L"Metal Sonic", "metal-sonic", {{0x20, "metal's twenty"}}));
              auto mp = xmod(L"Steam Multiplayer", "steam-multiplayer", {{0x20, "keys on the original", false, {{Sha("metal's twenty"), "keys on metal's"}}}});
              With(mp, "{\"name\":\"Steam Multiplayer\",\"loader\":{\"capabilities\":[\"xpac-member-variants\"]}}"); AddMod(g, mp);
              auto r = Run(g, L"v2-host-release"); Check(r.hr == kWarned && r.dialogs.size() == 1, "1.1.0: refused with one message");
              auto t = r.dialogs.empty() ? std::string() : r.dialogs[0].second;
              Check(Has(Entry(t, "Steam Multiplayer"), "needs a newer ChaoGarage loader.") && Has(t, "xpac-member-variants") && Has(t, kUrl) && !Has(t, "Metal Sonic"), "1.1.0 tells the player to install a newer loader, with the download page, and does not blame Metal Sonic");
              NothingStarted(r, g); }
            { auto g = NewGame("p04-prev-release-undeclared", true, L"ChaoGarage.dll", prevRelease); Dir(g + L"\\Resource"); Put(g + L"\\Resource\\test.xpac", Xpac(g_xpac));
              AddMod(g, xmod(L"Alpha", "alpha", {{0x20, A20}})); AddMod(g, xmod(L"Beta", "beta", {{0x20, B20, false, {{Sha(A20), AB20}}}}));
              auto r = Run(g, L"v2-host-release"); Check(r.hr == kWarned && r.dialogs.size() == 1 && Has(r.dialogs[0].second, "cannot be used together"), "1.1.0 ignores variants: a mod using them must declare the capability (else this conflict)");
              NothingStarted(r, g); }
        }
        if (!oldHost.empty()) {
            // Private evidence only (needs a 1.0 ChaoGarage.dll): what an already-released host does with new mods.
            { auto g = NewGame("p01-old-host-runtime-check"); require(CopyFileW(oldHost.c_str(), (g + L"\\ChaoGarage.dll").c_str(), FALSE) != 0, "copy old host");
              auto a = M(L"Example", "example"); a.runtime = L"example_runtime.dll"; With(a, "{\"loader\":{\"capabilities\":[\"startup-requirements-check\"]}}"); AddMod(g, a);
              auto r = Run(g, L"v1"); Check(r.hr == E_FAIL, "1.0 host + mod whose runtime checks the loader: mods not started");
              Check(r.dialogs.size() == 2 && r.dialogs[0].first == "Example Mod - loader too old" && Has(r.dialogs[1].second, "The mods could not be enabled"), "the runtime's message, then the 1.0 host's own short message");
              Check(AllSlots(r, "original"), "the 1.0 host rolled back its file functions"); }
            { auto g = NewGame("p02-old-host-ignores-description"); require(CopyFileW(oldHost.c_str(), (g + L"\\ChaoGarage.dll").c_str(), FALSE) != 0, "copy old host");
              auto a = M(L"Alpha", "alpha"); With(a, "{\"loader\":{\"capabilities\":[\"teleport-v9\"],\"host_abi\":2}}"); AddMod(g, a);
              auto r = Run(g, L"v1"); Check(r.hr == S_OK && r.dialogs.empty() && Get(g + L"\\calls.log") == "init Alpha\n", "a 1.0 host never reads allstars-mod.json: declared requirements are not checked there (documented limit)"); }
        }
        CloseDesktop(desk);
        std::printf("%s: %u passed, %u failed (end-to-end, shipped ChaoGarage.dll %s)\n", g_fail ? "FAIL" : "PASS", g_pass, g_fail, hostSha.c_str());
        return g_fail ? 1 : 0;
    } catch (const std::exception& e) { std::printf("FAIL [%s] exception: %s\n", g_case.c_str(), e.what()); return 2; }
}
