#include "bootstrap_policy.h"
#include "chaogarage_release.h"
#include "layout_recipe.h"
#include "fov_fix.h"
#include <stdio.h>
#include <string.h>

namespace ssasr {
const uint8_t kGameSha256[32] = {
    0xc1,0x10,0xb4,0xd3,0xb9,0x72,0x93,0x17,0xa9,0x3e,0x95,0x6f,0x1a,0x49,0xbe,0x98,
    0x9c,0x7a,0xd3,0xc2,0xaa,0xba,0x7c,0x54,0xc4,0x13,0x19,0xc1,0x04,0x38,0x1b,0x03
};
GameBuild DetectBuild(const BYTE* image, size_t size) {
    if (!image || size < sizeof(IMAGE_DOS_HEADER)) return GameBuild::Unknown;
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(image);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew < 0x40 || dos->e_lfanew > 0x400) return GameBuild::Unknown;
    const size_t offset = static_cast<size_t>(dos->e_lfanew);
    if (offset + sizeof(IMAGE_NT_HEADERS32) > size) return GameBuild::Unknown;
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS32*>(image + offset);
    const bool common = nt->Signature == IMAGE_NT_SIGNATURE && nt->FileHeader.Machine == IMAGE_FILE_MACHINE_I386 &&
        nt->FileHeader.TimeDateStamp == 0x4B700995 && nt->FileHeader.NumberOfSections == 6 &&
        nt->FileHeader.SizeOfOptionalHeader == sizeof(IMAGE_OPTIONAL_HEADER32) &&
        nt->OptionalHeader.Magic == IMAGE_NT_OPTIONAL_HDR32_MAGIC &&
        nt->OptionalHeader.ImageBase == kGameBase &&
        nt->OptionalHeader.NumberOfRvaAndSizes == IMAGE_NUMBEROF_DIRECTORY_ENTRIES &&
        nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_TLS].VirtualAddress == 0 &&
        nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT].VirtualAddress == 0x2E71C4 &&
        nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT].Size == 0x118 &&
        nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IAT].VirtualAddress == 0x27D000 &&
        nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IAT].Size == 0x2CC;
    if (!common) return GameBuild::Unknown;
    if (nt->OptionalHeader.SizeOfImage == kImageSize && nt->OptionalHeader.AddressOfEntryPoint == 0xAF82ED) return GameBuild::Steam;
    if (nt->OptionalHeader.SizeOfImage == kAltImageSize && nt->OptionalHeader.AddressOfEntryPoint == 0x249111) return GameBuild::Alternate;
    return GameBuild::Unknown;
}
bool SupportedMetadata(const BYTE* image, size_t size) { return DetectBuild(image, size) != GameBuild::Unknown; }
bool EqualAltSha256(const uint8_t hash[32]) {
    unsigned difference = 0;
    for (size_t i=0;i<32;++i) difference |= hash[i]^kAltSha256[i];
    return difference == 0;
}
bool EqualAltFovSha256(const uint8_t hash[32]) {
    unsigned difference = 0;
    for (size_t i=0;i<32;++i) difference |= hash[i]^kAltFovSha256[i];
    return difference == 0;
}
bool SupportedStartupCaller(const BYTE* image, size_t size, uintptr_t caller) {
    if (reinterpret_cast<uintptr_t>(image) != kGameBase || caller != kGameBase+kStartupReturnRva ||
        size < kStartupReturnRva+7) return false;
    return SupportedStartupSpan(reinterpret_cast<uintptr_t>(image),caller,image+0x248F31,size-0x248F31);
}
bool SupportedStartupSpan(uintptr_t image_base,uintptr_t caller,const BYTE* span,size_t size) {
    if (image_base!=kGameBase || caller!=kGameBase+kStartupReturnRva || !span) return false;
    /* Full contiguous native call/prologue and continuation, after Steam has
       decrypted the game .text. Never accept the later CRT IO helper caller. */
    static const BYTE before[] = {
        0x6a,0x60,0x68,0xc8,0x6b,0x6e,0x00,0xe8,0x1f,0x0c,0x00,0x00,
        0x83,0x65,0xfc,0x00,0x8d,0x45,0x90,0x50,0xff,0x15,0x28,0xd1,0x67,0x00,
        0xc7,0x45,0xfc,0xfe,0xff,0xff,0xff
    };
    return size>=sizeof(before) && memcmp(span,before,sizeof(before)) == 0;
}
bool EqualSha256(const uint8_t hash[32]) {
    unsigned difference = 0;
    for (size_t i=0;i<32;++i) difference |= hash[i]^kGameSha256[i];
    return difference == 0;
}
/* Order: nothing is said when the proxy is not next to the game or there are no mods
   (an unmodded game must start exactly as before). From there on every refusal is
   explained once; when the host was called it explains its own refusals. */
InitResult Initialize(InitEnvironment& environment) {
    if (!environment.ResolveLocation()) return InitResult::InvalidLocation;
    if (!environment.HasCandidateMod()) return InitResult::NoMods;
    uint8_t hash[32]{},restored[32]{},fov_hash[32]{};
    if (!environment.HashExecutable(hash,restored,fov_hash)) { environment.Warn(Warning::ExecutableUnreadable,0); return InitResult::UnknownExecutable; }
    /* Accepted: the stock Steam executable as it is; the other PC build (layout_recipe.h), also with the large-address byte
       set; and that build with a widely used FOV fix (fov_fix.h), any FOV value, with or without the large-address byte.
       A Steam executable with the large-address byte set is refused, as before: Steam's wrapper does not start it either. */
    const bool fov=!EqualAltSha256(hash) && !EqualAltSha256(restored) && EqualAltFovSha256(fov_hash);
    const bool alternate=EqualAltSha256(hash) || EqualAltSha256(restored) || fov;
    if (!EqualSha256(hash) && !alternate) { environment.Warn(Warning::UnsupportedExecutable,0); return InitResult::UnknownExecutable; }
    DWORD error=0;
    switch (environment.LoadHost(error)) {
    case HostLoad::Loaded: break;
    case HostLoad::NotFound: environment.Warn(Warning::HostMissing,error); return InitResult::HostUnavailable;
    case HostLoad::LoadFailed: environment.Warn(Warning::HostNotLoadable,error); return InitResult::HostUnavailable;
    case HostLoad::NotALoader: environment.Warn(Warning::HostNotALoader,0); return InitResult::HostUnavailable;
    }
    switch (environment.CheckPair()) {
    case Pairing::Match: break;
    case Pairing::Older: environment.Warn(Warning::HostOlder,0); return InitResult::PairMismatch;
    case Pairing::OtherRelease: environment.Warn(Warning::HostOtherRelease,0); return InitResult::PairMismatch;
    case Pairing::InvalidInfo: environment.Warn(Warning::HostInvalid,0); return InitResult::PairMismatch;
    }
    /* Only once the host is ready: its code is put in the Steam layout and checked, right before the host runs (so a
       missing or mismatched host leaves the game as it is). The host and every mod then see the Steam build's code, so
       they are given the Steam build's hash. */
    const uint8_t* game_hash=hash;
    if (alternate) {
        if (!environment.PrepareLayout(fov)) { environment.Warn(Warning::LayoutNotPrepared,0); return InitResult::UnknownExecutable; }
        game_hash=kGameSha256;
    }
    /* steam_code: the stock Steam executable file, or the other build's code after its check above */
    const HRESULT result=environment.InitializeHost(game_hash,EqualSha256(game_hash));
    if (result==SSASR_HOST_ROLLBACK_FAILED) return InitResult::UnrecoverablePartialPublication;
    /* After the mods started (they check the Steam code first): the FOV fix's behaviour, with the proxy's own code. */
    if (fov) environment.InstallFovFix();
    if (result==S_FALSE) return InitResult::NoMods;
    if (SUCCEEDED(result)) return InitResult::Loaded;
    if (result!=CHAOGARAGE_HOST_NOT_STARTED_WARNED) environment.Warn(Warning::HostUnexpected,static_cast<DWORD>(result));
    return InitResult::HostRejected;
}
const wchar_t* WarningTitle() { return L"ChaoGarage " CHAOGARAGE_RELEASE_W L" - mods were not started"; }
std::wstring CleanRelease(const wchar_t* text, size_t readable) {
    std::wstring out;
    for (size_t i=0;text && i<readable && text[i];++i) {
        if (out.size()==32) { out+=L"..."; break; }
        out+=(text[i]>L' ' && text[i]<=L'~') ? text[i] : L'?';
    }
    return out;
}
std::wstring WarningText(Warning warning, DWORD code, const std::wstring& host_release) {
    const std::wstring both = L"Install both ChaoGarage.dll and dinput8.dll from the same ChaoGarage release:\r\n" CHAOGARAGE_RELEASES_URL_W;
    wchar_t number[32]{};
    std::wstring text = L"The game will start without mods.\r\n\r\n";
    switch (warning) {
    case Warning::ExecutableUnreadable:
        text += L"The game's executable could not be read to confirm its version, so the mods were not started.";
        break;
    case Warning::UnsupportedExecutable:
        text += L"This game executable is not a version ChaoGarage supports, so the mods were not started.\r\n"
                L"A changed executable (for example a large-address patch) is not supported. On Steam, restoring the original "
                L"executable fixes this (Properties > Installed Files > Verify integrity of game files). "
                L"Updating the loader does not change this.";
        break;
    case Warning::HostMissing:
        text += L"There are mods in the mods folder, but ChaoGarage.dll is not next to the game's executable.\r\n\r\n" + both;
        break;
    case Warning::HostNotLoadable:
        swprintf_s(number, L"%lu", static_cast<unsigned long>(code));
        text += std::wstring(L"ChaoGarage.dll could not be loaded (Windows error ") + number + L"). It may be damaged or not the 32-bit loader file.\r\n\r\n" + both;
        break;
    case Warning::HostNotALoader:
        text += L"ChaoGarage.dll is not a ChaoGarage loader file (it has no SsasrModsHostInitialize entry point).\r\n\r\n" + both;
        break;
    case Warning::HostOlder:
        text += L"ChaoGarage.dll and dinput8.dll are from different releases: dinput8.dll is release " CHAOGARAGE_RELEASE_W
                L", ChaoGarage.dll is from an earlier release (before 1.1.0).\r\n\r\n" + both;
        break;
    case Warning::HostOtherRelease:
        text += L"ChaoGarage.dll and dinput8.dll are from different releases: dinput8.dll is release " CHAOGARAGE_RELEASE_W
                L", ChaoGarage.dll is release " + (host_release.empty() ? std::wstring(L"(unnamed)") : host_release) + L".\r\n\r\n" + both;
        break;
    case Warning::HostInvalid:
        text += L"ChaoGarage.dll reports release information this dinput8.dll cannot read; the file may be damaged.\r\n\r\n" + both;
        break;
    case Warning::LayoutNotPrepared:
        text += L"This copy of the game could not be prepared for the mods (its code did not check out), so the mods were not "
                L"started. Nothing in the game was changed.";
        break;
    case Warning::HostUnexpected:
        swprintf_s(number, L"0x%08lX", static_cast<unsigned long>(code));
        text += std::wstring(L"ChaoGarage.dll reported an unexpected error (") + number + L"). Details may be in mods\\SsasrMods.log.";
        break;
    }
    text += L"\r\n\r\nPress Ctrl+C to copy this message. Nothing was downloaded or opened.";
    return text;
}
IatResult ReplaceIat(IatOperations& operations, void* volatile* slot, void* expected, void* replacement) {
    DWORD protection = 0;
    if (!operations.Writable(const_cast<void*>(reinterpret_cast<const volatile void*>(slot)),protection))
        return IatResult::ProtectedFailure;
    void* previous = operations.CompareExchange(slot,replacement,expected);
    if (!operations.RestoreProtection(const_cast<void*>(reinterpret_cast<const volatile void*>(slot)),protection)) {
        /* While still writable, undo only our exact write. Never overwrite a
           foreign writer. A protection failure disables host initialization. */
        if (previous == expected) operations.CompareExchange(slot,expected,replacement);
        operations.RestoreProtection(const_cast<void*>(reinterpret_cast<const volatile void*>(slot)),protection);
        return IatResult::RestoreFailure;
    }
    return previous == expected ? IatResult::Replaced : IatResult::ForeignPointer;
}
const char* const kSystemDinputExportNames[kSystemDinputExports] = {"DirectInput8Create","DllCanUnloadNow",
    "DllGetClassObject","DllRegisterServer","DllUnregisterServer","GetdfDIJoystick"};
bool UsableSystemDinput(const FARPROC (&addresses)[kSystemDinputExports]) {
    for (int i=0;i<kSystemDinputExports-1;++i) if (!addresses[i]) return false;
    return true;
}
}
