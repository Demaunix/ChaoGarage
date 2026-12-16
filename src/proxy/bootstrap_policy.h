#pragma once
#include "bootstrap_api.h"
#include <stddef.h>
#include <string>

namespace ssasr {
constexpr uintptr_t kGameBase = 0x400000;
constexpr DWORD kImageSize = 0xB4E000;
constexpr DWORD kGetStartupInfoIatRva = 0x27D128;
constexpr DWORD kStartupCallRva = 0x248F45;
constexpr DWORD kStartupReturnRva = 0x248F4B;
extern const uint8_t kGameSha256[32];
/* The other PC build: same compile, other entry point and image size (see layout_recipe.h). */
constexpr DWORD kAltImageSize = 0xB2B000;
enum class GameBuild { Unknown, Steam, Alternate };

GameBuild DetectBuild(const BYTE* image, size_t readable_size);
bool SupportedMetadata(const BYTE* image, size_t readable_size);
bool EqualAltSha256(const uint8_t actual[32]);
bool EqualAltFovSha256(const uint8_t actual[32]);
bool SupportedStartupCaller(const BYTE* image, size_t readable_size, uintptr_t caller);
bool SupportedStartupSpan(uintptr_t image_base,uintptr_t caller,const BYTE* span,size_t size);
bool EqualSha256(const uint8_t actual[32]);
/* The large-address (4 GB) patch some tools apply: one byte of the PE header (file offset 0x116, Characteristics low
   byte) changes from 0x03 to 0x23. The other PC build still starts with it, so the proxy also hashes the file with that
   one byte set back to 0x03. (Steam's wrapper refuses a Steam executable with it.) */
constexpr size_t kLargeAddressOffset = 0x116;
constexpr uint8_t kLargeAddressStock = 0x03;
constexpr uint8_t kLargeAddressPatched = 0x23;

enum class InitResult : DWORD {
    NeverCalled, NoMods, UnknownExecutable, InvalidLocation, HostUnavailable,
    HostRejected, Loaded, UnrecoverablePartialPublication, PairMismatch
};
enum class HostLoad { Loaded, NotFound, LoadFailed, NotALoader };
enum class Pairing { Match, Older, OtherRelease, InvalidInfo };
/* Situations in which the proxy itself tells the player that mods were not started.
   At most one per start; the host shows its own warning for everything it checks. */
enum class Warning {
    ExecutableUnreadable, UnsupportedExecutable, HostMissing, HostNotLoadable, HostNotALoader,
    HostOlder, HostOtherRelease, HostInvalid, HostUnexpected, LayoutNotPrepared
};

/* Dependency injection keeps the exact production decision order executable
   in native fixtures without loading the game or altering an installed file. */
struct InitEnvironment {
    virtual bool ResolveLocation() = 0;
    virtual bool HasCandidateMod() = 0;
    /* hash = the file as read; restored = the same bytes with the large-address byte set back to 0x03 when it reads
       0x23 (equal to hash otherwise); fov = restored with the FOV value (fov_fix.h, 4 bytes at kFovValueFileOffset) set to
       its default, so the FOV-fixed executable is recognised whatever value its user picked. */
    virtual bool HashExecutable(uint8_t hash[32], uint8_t restored[32], uint8_t fov[32]) = 0;
    /* The other PC build only: put its code in the Steam layout (layout_recipe.h) and check it; true only when both section
       hashes match and the code was written. On false nothing in the game was changed. fov: the FOV-fixed executable
       (fov_fix.h), whose own changes are undone first and whose FOV value is kept for InstallFovFix. */
    virtual bool PrepareLayout(bool fov) = 0;
    /* After the host ran (whatever it answered), for the FOV-fixed executable whose layout was prepared: the fix's behaviour
       with the proxy's own code. A failure is logged; the game then runs without the FOV change. */
    virtual void InstallFovFix() = 0;
    virtual HostLoad LoadHost(DWORD& error) = 0;
    virtual Pairing CheckPair() = 0;
    /* steam_code: Initialize checked the game's code is the Steam build's (SSASR_BOOTSTRAP_STEAM_CODE) */
    virtual HRESULT InitializeHost(const uint8_t hash[32], bool steam_code) = 0;
    virtual void Warn(Warning warning, DWORD code) = 0;
    virtual ~InitEnvironment() = default;
};
InitResult Initialize(InitEnvironment& environment);

/* The warning text: fixed sentences, numbers and the host's release name (already
   limited to 32 printable characters by the caller). Nothing is opened. */
const wchar_t* WarningTitle();
std::wstring WarningText(Warning warning, DWORD code, const std::wstring& host_release);
/* Keeps a release name to at most 32 printable ASCII characters; anything else becomes '?'. */
std::wstring CleanRelease(const wchar_t* text, size_t readable);

struct IatOperations {
    virtual bool Writable(void* address, DWORD& old_protection) = 0;
    virtual void* CompareExchange(void* volatile* address, void* replacement, void* expected) = 0;
    virtual bool RestoreProtection(void* address, DWORD old_protection) = 0;
    virtual ~IatOperations() = default;
};
enum class IatResult { Replaced, ProtectedFailure, ForeignPointer, RestoreFailure };
IatResult ReplaceIat(IatOperations& operations, void* volatile* slot, void* expected, void* replacement);

/* The system dinput8.dll exports the proxy forwards, in the proxy's ordinal order. GetdfDIJoystick
   (the last) is optional: Wine's dinput8.dll, which Proton uses, does not export it, and the game
   imports only DirectInput8Create. Every other export must be there, or nothing is forwarded. */
constexpr int kSystemDinputExports = 6;
extern const char* const kSystemDinputExportNames[kSystemDinputExports];
bool UsableSystemDinput(const FARPROC (&addresses)[kSystemDinputExports]);
}
