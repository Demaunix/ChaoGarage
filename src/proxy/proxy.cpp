#define WIN32_LEAN_AND_MEAN
#define DIRECTINPUT_VERSION 0x0800
#include <windows.h>
#include <dinput.h>
#include <bcrypt.h>
#include <intrin.h>
#include <string>
#include "bootstrap_policy.h"
#include "layout_recipe.h"
#include "fov_fix.h"
#include "chaogarage_release.h"
#include "loader_info.h"

// A named namespace, not an anonymous one: MSVC names anonymous namespaces after the source file's full path, which would make the DLL's bytes depend on the build folder.
namespace chaogarage_proxy {
HMODULE g_self = nullptr;
BYTE* g_game = nullptr;
ssasr::GameBuild g_build = ssasr::GameBuild::Unknown;
void* g_startup_original = nullptr;
volatile LONG g_phase = 0; // 0 waiting,1 initializing,2 complete,3 disabled
DWORD g_initializing_thread = 0;
ssasr::InitResult g_result = ssasr::InitResult::NeverCalled;
INIT_ONCE g_system_once = INIT_ONCE_STATIC_INIT;
HMODULE g_system = nullptr;
FARPROC g_system_exports[ssasr::kSystemDinputExports]{};

__declspec(noreturn) void Unrecoverable() {
    OutputDebugStringW(L"SSASR loader: host could not restore partial changes; refusing to start the game.\n");
    TerminateProcess(GetCurrentProcess(),static_cast<UINT>(SSASR_HOST_ROLLBACK_FAILED));
    __fastfail(7);
}

class WindowsIat final : public ssasr::IatOperations {
    bool Writable(void* address,DWORD& old) override {
        return VirtualProtect(address,sizeof(void*),PAGE_READWRITE,&old)!=FALSE;
    }
    void* CompareExchange(void* volatile* address,void* replacement,void* expected) override {
        return InterlockedCompareExchangePointer(address,replacement,expected);
    }
    bool RestoreProtection(void* address,DWORD old) override {
        DWORD ignored=0;return VirtualProtect(address,sizeof(void*),old,&ignored)!=FALSE;
    }
};

BOOL WINAPI InitializationActive() {
    return InterlockedCompareExchange(&g_phase,0,0)==1 && GetCurrentThreadId()==g_initializing_thread;
}

bool ModulePath(HMODULE module,std::wstring& path) {
    wchar_t buffer[32768];
    DWORD n=GetModuleFileNameW(module,buffer,32768);
    if (!n || n>=32768) return false;
    path.assign(buffer,n);return true;
}
bool ParentPath(const std::wstring& path,std::wstring& parent) {
    auto index=path.find_last_of(L"\\/");
    if (index==std::wstring::npos || index==0) return false;
    parent=path.substr(0,index);return true;
}

/* The host's info, read without trusting it: a damaged host must not crash the
   start, only produce a "cannot read" warning. No C++ objects live in this frame. */
bool ReadLoaderInfo(ChaoGarageGetLoaderInfoFn get,ChaoGarageLoaderInfoV1& copy,wchar_t (&release)[40]) {
    __try {
        const ChaoGarageLoaderInfoV1* info=get();
        if (!info || info->size<sizeof(ChaoGarageLoaderInfoV1) || info->version<CHAOGARAGE_LOADER_INFO_V1) return false;
        copy=*info;
        release[0]=0;
        if (info->release) { size_t i=0; for (;i<39 && info->release[i];++i) release[i]=info->release[i]; release[i]=0; }
        return true;
    } __except(EXCEPTION_EXECUTE_HANDLER) { return false; }
}

/* The game's sections as Windows mapped them, checked against the other PC build's layout (names, places, sizes). */
bool AltSections(ssasr::LayoutSource (&sources)[3]) {
    __try {
        const auto* dos=reinterpret_cast<const IMAGE_DOS_HEADER*>(g_game);
        const auto* nt=reinterpret_cast<const IMAGE_NT_HEADERS32*>(g_game+dos->e_lfanew);
        const auto* section=IMAGE_FIRST_SECTION(nt);
        static const char* const names[3]={".text",".secu","PSFD00"};
        static const uint32_t vas[3]={ssasr::kTextVa,ssasr::kSecuVa,ssasr::kPsfdVa};
        static const uint32_t sizes[3]={ssasr::kTextSize,ssasr::kSecuSize,ssasr::kPsfdSize};
        int found=0;
        for (WORD i=0;i<nt->FileHeader.NumberOfSections;++i) {
            char name[9]{};memcpy(name,section[i].Name,8);
            for (int k=0;k<3;++k) {
                if (strcmp(name,names[k])!=0) continue;
                if (ssasr::kGameBase+section[i].VirtualAddress!=vas[k] || section[i].Misc.VirtualSize!=sizes[k]) return false;
                sources[k]={vas[k],reinterpret_cast<const BYTE*>(vas[k]),sizes[k]};
                found|=1<<k;
            }
        }
        return found==7;
    } __except(EXCEPTION_EXECUTE_HANDLER) { return false; }
}
/* Recipe applied into private copies; no C++ objects in this frame (structured exception handling). */
ssasr::LayoutResult ApplyGuarded(const BYTE* recipe,size_t size,const ssasr::LayoutSource (&sources)[3],BYTE* text,BYTE* psfd) {
    __try {
        memcpy(text,sources[0].bytes,ssasr::kTextSize);
        memcpy(psfd,sources[2].bytes,ssasr::kPsfdSize);
        return ssasr::ApplyLayoutRecipe(recipe,size,sources,text,psfd);
    } __except(EXCEPTION_EXECUTE_HANDLER) { return ssasr::LayoutResult::OutOfBounds; }
}
bool Sha256(const BYTE* data,size_t size,uint8_t out[32]) {
    BCRYPT_ALG_HANDLE algorithm=nullptr;BCRYPT_HASH_HANDLE digest=nullptr;
    bool okay=BCryptOpenAlgorithmProvider(&algorithm,BCRYPT_SHA256_ALGORITHM,nullptr,0)>=0;
    if (okay) okay=BCryptCreateHash(algorithm,&digest,nullptr,0,nullptr,0,0)>=0;
    if (okay) okay=BCryptHashData(digest,const_cast<PUCHAR>(data),static_cast<ULONG>(size),0)>=0;
    if (okay) okay=BCryptFinishHash(digest,out,32,0)>=0;
    if (digest) BCryptDestroyHash(digest);
    if (algorithm) BCryptCloseAlgorithmProvider(algorithm,0);
    return okay;
}
/* Both sections are made writable first, so either both are written or neither is. Only the start-up thread runs game
   code at this point, and the start-up code it is running is outside every write (kKeepFrom..kKeepTo). */
bool WriteLayout(const BYTE* text,const BYTE* psfd) {
    BYTE* const text_at=reinterpret_cast<BYTE*>(ssasr::kTextVa);
    BYTE* const psfd_at=reinterpret_cast<BYTE*>(ssasr::kPsfdVa);
    DWORD text_old=0,psfd_old=0,ignored=0;
    if (!VirtualProtect(text_at,ssasr::kTextSize,PAGE_EXECUTE_READWRITE,&text_old)) return false;
    if (!VirtualProtect(psfd_at,ssasr::kPsfdSize,PAGE_EXECUTE_READWRITE,&psfd_old)) {
        VirtualProtect(text_at,ssasr::kTextSize,text_old,&ignored);return false;
    }
    /* .text in two pieces around the running start-up code (the recipe never changes it, so it is never written) */
    const size_t keep_from=ssasr::kKeepFrom-ssasr::kTextVa,keep_to=ssasr::kKeepTo-ssasr::kTextVa;
    memcpy(text_at,text,keep_from);
    memcpy(text_at+keep_to,text+keep_to,ssasr::kTextSize-keep_to);
    memcpy(psfd_at,psfd,ssasr::kPsfdSize);
    VirtualProtect(psfd_at,ssasr::kPsfdSize,psfd_old,&ignored);
    VirtualProtect(text_at,ssasr::kTextSize,text_old,&ignored);
    FlushInstructionCache(GetCurrentProcess(),text_at,ssasr::kTextSize);
    FlushInstructionCache(GetCurrentProcess(),psfd_at,ssasr::kPsfdSize);
    return true;
}

const BYTE* Resource(const wchar_t* name,DWORD& size) {
    HRSRC found=FindResourceW(g_self,name,MAKEINTRESOURCEW(10)); // RT_RCDATA
    HGLOBAL loaded=found?LoadResource(g_self,found):nullptr;
    size=found?SizeofResource(g_self,found):0;
    const BYTE* data=loaded?static_cast<const BYTE*>(LockResource(loaded)):nullptr;
    return size?data:nullptr;
}

/* ---- The FOV fix's behaviour (fov_fix.h), for the FOV-fixed executable after its layout rebuild ---- */
float g_fov=1.0f;
bool g_fov_prepared=false;
BYTE g_fov_projection_site[ssasr::kProjectionHookSize]{};
BYTE g_fov_rect_site[ssasr::kRectHookSize]{};
uintptr_t g_projection_back=ssasr::kProjectionBackVa;
uintptr_t g_rect_back=ssasr::kRectBackVa;
uintptr_t g_ortho_original=0;

bool ReadFovValue(uint32_t& bits) {
    __try { memcpy(&bits,reinterpret_cast<const void*>(static_cast<uintptr_t>(ssasr::kFovValueVa)),4); return true; }
    __except(EXCEPTION_EXECUTE_HANDLER) { return false; }
}
bool ScreenSize(int32_t& width,int32_t& height) {
    __try {
        width=*reinterpret_cast<const volatile int32_t*>(static_cast<uintptr_t>(ssasr::kScreenWidthVa));
        height=*reinterpret_cast<const volatile int32_t*>(static_cast<uintptr_t>(ssasr::kScreenHeightVa));
        return true;
    } __except(EXCEPTION_EXECUTE_HANDLER) { return false; }
}

/* Called from ProjectionStub with the game's y = 1/tan(fovY/2) in *y; returns the x scale in *y, writes the y scale into the
   game's stack slot and the aspect and near-plane arguments, as the fix does. Without a usable screen size: the game's own
   result. */
extern "C" void __cdecl FovProjectionFromGame(double* y,BYTE* game_esp,BYTE* game_ebp) {
    int32_t width=0,height=0;ssasr::Projection p{};
    if (ScreenSize(width,height) && ssasr::FovProjection(*y,width,height,g_fov,p)) {
        memcpy(game_esp+0xC,&p.yscale,4);memcpy(game_ebp+0xC,&p.aspect,4);memcpy(game_ebp+0x10,&p.znear,4);
        *y=p.xscale;
    } else {
        float aspect=0,yscale=static_cast<float>(*y);memcpy(&aspect,game_ebp+0xC,4);
        memcpy(game_esp+0xC,&yscale,4);*y=*y/aspect;
    }
}
/* Called from RectStub: the four floats of the full-screen rectangle at the game's stack top. */
extern "C" void __cdecl FovRectFromGame(BYTE* game_esp) {
    int32_t width=0,height=0;float v[4]={-1.0f,-1.0f,1.0f,1.0f};
    if (!ScreenSize(width,height) || !ssasr::FovRect(width,height,g_fov,v)) { v[0]=-1.0f;v[1]=-1.0f;v[2]=1.0f;v[3]=1.0f; }
    memcpy(game_esp,v,sizeof v);
}
/* The HUD's matrix as the fix's second d3dx9_42.dll computes it; any other caller never reaches this (OrthoStub). */
extern "C" float* __stdcall FovHudOrthoFromGame(float* out,float l,float r,float b,float t,float zn,float zf) {
    int32_t width=0,height=0;
    if (!ScreenSize(width,height) || !ssasr::FovHudOrtho(l,r,b,t,zn,zf,width,height,g_fov,out)) {
        /* D3DXMatrixOrthoOffCenterLH's own result */
        memset(out,0,16*sizeof(float));
        out[0]=2.0f/(r-l);out[5]=2.0f/(t-b);out[10]=1.0f/(zf-zn);
        out[12]=(l+r)/(l-r);out[13]=(t+b)/(b-t);out[14]=zn/(zn-zf);out[15]=1.0f;
    }
    return out;
}

/* At 0x48A591 the game holds y on the x87 stack; xmm2 and xmm3 are live. Every general and SSE register is kept; the x scale
   goes back on the x87 stack for the game's next instruction (0x48A598). */
__declspec(naked) void ProjectionStub() {
    __asm {
        sub esp, 8
        fstp qword ptr [esp]
        sub esp, 128
        movups [esp], xmm0
        movups [esp+16], xmm1
        movups [esp+32], xmm2
        movups [esp+48], xmm3
        movups [esp+64], xmm4
        movups [esp+80], xmm5
        movups [esp+96], xmm6
        movups [esp+112], xmm7
        push eax
        push ecx
        push edx
        lea eax, [esp+148]
        lea ecx, [esp+140]
        push ebp
        push eax
        push ecx
        call FovProjectionFromGame
        add esp, 12
        pop edx
        pop ecx
        pop eax
        movups xmm0, [esp]
        movups xmm1, [esp+16]
        movups xmm2, [esp+32]
        movups xmm3, [esp+48]
        movups xmm4, [esp+64]
        movups xmm5, [esp+80]
        movups xmm6, [esp+96]
        movups xmm7, [esp+112]
        add esp, 128
        fld qword ptr [esp]
        add esp, 8
        jmp dword ptr [g_projection_back]
    }
}
/* At 0x41095D the game holds 1.0 on the x87 stack and its four rectangle slots are at esp; it continues at 0x410972. */
__declspec(naked) void RectStub() {
    __asm {
        fstp st(0)
        sub esp, 128
        movups [esp], xmm0
        movups [esp+16], xmm1
        movups [esp+32], xmm2
        movups [esp+48], xmm3
        movups [esp+64], xmm4
        movups [esp+80], xmm5
        movups [esp+96], xmm6
        movups [esp+112], xmm7
        push eax
        push ecx
        push edx
        lea eax, [esp+140]
        push eax
        call FovRectFromGame
        add esp, 4
        pop edx
        pop ecx
        pop eax
        movups xmm0, [esp]
        movups xmm1, [esp+16]
        movups xmm2, [esp+32]
        movups xmm3, [esp+48]
        movups xmm4, [esp+64]
        movups xmm5, [esp+80]
        movups xmm6, [esp+96]
        movups xmm7, [esp+112]
        add esp, 128
        jmp dword ptr [g_rect_back]
    }
}
/* The game's D3DXMatrixOrthoOffCenterLH import: the HUD's call (the same stack test the fix's file makes: its call chain's
   return address 0x28 bytes above this call's) gets the fix's matrix from FovHudOrthoFromGame; every other call goes on to
   the loaded d3dx9_42.dll with its stack untouched. */
__declspec(naked) void OrthoStub() {
    __asm {
        cmp dword ptr [esp+0x28], 0x402EA5
        je hud
        jmp dword ptr [g_ortho_original]
    hud:
        jmp FovHudOrthoFromGame
    }
}

/* Writes the two jumps, only if both places still hold the checked Steam bytes. */
bool WriteFovSites() {
    __try {
        BYTE* const text=reinterpret_cast<BYTE*>(static_cast<uintptr_t>(ssasr::kTextVa));
        if (memcmp(text+(ssasr::kProjectionHookVa-ssasr::kTextVa),g_fov_projection_site,ssasr::kProjectionHookSize)!=0 ||
            memcmp(text+(ssasr::kRectHookVa-ssasr::kTextVa),g_fov_rect_site,ssasr::kRectHookSize)!=0) return false;
        /* only the two places are made writable (a mod's own pages keep whatever protection it gave them) */
        BYTE* const projection=text+(ssasr::kProjectionHookVa-ssasr::kTextVa);
        BYTE* const rect=text+(ssasr::kRectHookVa-ssasr::kTextVa);
        DWORD projection_old=0,rect_old=0,ignored=0;
        if (!VirtualProtect(projection,ssasr::kProjectionHookSize,PAGE_EXECUTE_READWRITE,&projection_old)) return false;
        if (!VirtualProtect(rect,ssasr::kRectHookSize,PAGE_EXECUTE_READWRITE,&rect_old)) {
            VirtualProtect(projection,ssasr::kProjectionHookSize,projection_old,&ignored);return false;
        }
        const bool okay=ssasr::PatchFovSites(text,ssasr::kTextVa,ssasr::kTextSize,
            static_cast<uint32_t>(reinterpret_cast<uintptr_t>(&ProjectionStub)),
            static_cast<uint32_t>(reinterpret_cast<uintptr_t>(&RectStub)));
        VirtualProtect(rect,ssasr::kRectHookSize,rect_old,&ignored);
        VirtualProtect(projection,ssasr::kProjectionHookSize,projection_old,&ignored);
        FlushInstructionCache(GetCurrentProcess(),projection,ssasr::kProjectionHookSize);
        FlushInstructionCache(GetCurrentProcess(),rect,ssasr::kRectHookSize);
        return okay;
    } __except(EXCEPTION_EXECUTE_HANDLER) { return false; }
}
/* 0 or 1: which of the fix's two d3dx9_42.dll versions the file is; -1: neither (or unreadable). */
int HudVersion(const std::wstring& path) {
    HANDLE file=CreateFileW(path.c_str(),GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,0,nullptr);
    if (file==INVALID_HANDLE_VALUE) return -1;
    LARGE_INTEGER size{};std::string data;DWORD count=0;
    bool okay=GetFileSizeEx(file,&size) && size.QuadPart>0 && size.QuadPart<16*1024*1024;
    if (okay) {
        data.resize(static_cast<size_t>(size.QuadPart));
        okay=ReadFile(file,&data[0],static_cast<DWORD>(data.size()),&count,nullptr) && count==data.size();
    }
    CloseHandle(file);
    uint8_t hash[32]{};
    if (!okay || !Sha256(reinterpret_cast<const BYTE*>(data.data()),data.size(),hash)) return -1;
    for (int v=0;v<2;++v) if (memcmp(hash,ssasr::kFovHudSha256[v],32)==0) return v;
    return -1;
}

class WindowsEnvironment final : public ssasr::InitEnvironment {
    std::wstring executable_,directory_,host_release_;
    HMODULE host_=nullptr;
    SsasrModsHostInitializeFn initialize_=nullptr;
public:
    bool ResolveLocation() override {
        std::wstring proxy,parent;
        return ModulePath(nullptr,executable_) && ParentPath(executable_,directory_) &&
            ModulePath(g_self,proxy) && ParentPath(proxy,parent) &&
            CompareStringOrdinal(directory_.c_str(),-1,parent.c_str(),-1,TRUE)==CSTR_EQUAL;
    }
    bool HasCandidateMod() override {
        const std::wstring mods=directory_+L"\\mods";
        WIN32_FIND_DATAW data{};
        HANDLE search=FindFirstFileW((mods+L"\\*").c_str(),&data);
        if (search==INVALID_HANDLE_VALUE) return false;
        bool found=false;
        do {
            if (!(data.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY) ||
                wcscmp(data.cFileName,L".")==0 || wcscmp(data.cFileName,L"..")==0) continue;
            const std::wstring manifest=mods+L"\\"+data.cFileName+L"\\mod.ini";
            DWORD attributes=GetFileAttributesW(manifest.c_str());
            if (attributes!=INVALID_FILE_ATTRIBUTES && !(attributes&FILE_ATTRIBUTE_DIRECTORY)) {found=true;break;}
        } while (FindNextFileW(search,&data));
        FindClose(search);return found;
    }
    bool HashExecutable(uint8_t hash[32],uint8_t restored[32],uint8_t fov[32]) override {
        HANDLE file=CreateFileW(executable_.c_str(),GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_DELETE,
            nullptr,OPEN_EXISTING,FILE_FLAG_SEQUENTIAL_SCAN,nullptr);
        if (file==INVALID_HANDLE_VALUE) return false;
        BCRYPT_ALG_HANDLE algorithm=nullptr;BCRYPT_HASH_HANDLE digest=nullptr,second=nullptr,third=nullptr;
        bool okay=BCryptOpenAlgorithmProvider(&algorithm,BCRYPT_SHA256_ALGORITHM,nullptr,0)>=0;
        if (okay) okay=BCryptCreateHash(algorithm,&digest,nullptr,0,nullptr,0,0)>=0;
        if (okay) okay=BCryptCreateHash(algorithm,&second,nullptr,0,nullptr,0,0)>=0;
        if (okay) okay=BCryptCreateHash(algorithm,&third,nullptr,0,nullptr,0,0)>=0;
        BYTE data[16384];DWORD count=0;size_t offset=0;
        while (okay) {
            if (!ReadFile(file,data,sizeof(data),&count,nullptr)) {okay=false;break;}
            if (!count) break;
            if (BCryptHashData(digest,data,count,0)<0) {okay=false;break;}
            /* The second hash sees the large-address byte set back to stock; every other byte is the same. */
            if (offset<=ssasr::kLargeAddressOffset && ssasr::kLargeAddressOffset<offset+count &&
                data[ssasr::kLargeAddressOffset-offset]==ssasr::kLargeAddressPatched)
                data[ssasr::kLargeAddressOffset-offset]=ssasr::kLargeAddressStock;
            if (BCryptHashData(second,data,count,0)<0) {okay=false;break;}
            /* The third also sees the FOV value (fov_fix.h) at its default. */
            for (size_t i=0;i<4;++i) {
                const size_t at=ssasr::kFovValueFileOffset+i;
                if (offset<=at && at<offset+count) data[at-offset]=static_cast<BYTE>(ssasr::kFovValueDefault>>(8*i));
            }
            if (BCryptHashData(third,data,count,0)<0) {okay=false;break;}
            offset+=count;
        }
        if (okay) okay=BCryptFinishHash(digest,hash,32,0)>=0;
        if (okay) okay=BCryptFinishHash(second,restored,32,0)>=0;
        if (okay) okay=BCryptFinishHash(third,fov,32,0)>=0;
        if (third) BCryptDestroyHash(third);
        if (second) BCryptDestroyHash(second);
        if (digest) BCryptDestroyHash(digest);
        if (algorithm) BCryptCloseAlgorithmProvider(algorithm,0);
        CloseHandle(file);return okay;
    }
    bool PrepareLayout(bool fov) override {
        if (g_build!=ssasr::GameBuild::Alternate) return false;
        ssasr::LayoutSource sources[3]{};
        if (!AltSections(sources)) return false;
        DWORD size=0,pre_size=0;
        const BYTE* recipe=Resource(L"CHAOGARAGE_LAYOUT",size);
        const BYTE* pre=fov?Resource(L"CHAOGARAGE_LAYOUT_FOV",pre_size):nullptr;
        if (!recipe || (fov && !pre)) return false;
        /* scratch: the rebuilt .text and PSFD00; for the FOV-fixed executable also its .text with the fix's changes undone,
           which the layout recipe then reads instead of the game's .text */
        const size_t total=ssasr::kTextSize+ssasr::kPsfdSize+(fov?ssasr::kTextSize+ssasr::kPsfdSize:0);
        BYTE* scratch=static_cast<BYTE*>(VirtualAlloc(nullptr,total,MEM_COMMIT|MEM_RESERVE,PAGE_READWRITE));
        if (!scratch) return false;
        BYTE* text=scratch;BYTE* psfd=scratch+ssasr::kTextSize;
        bool okay=true;
        if (fov) {
            uint32_t bits=ssasr::kFovValueDefault;
            okay=ReadFovValue(bits);
            if (okay && !ssasr::FovValue(bits,g_fov))
                AppendLog(L"The FOV value in the game's executable is not usable (outside 0.1 to 10); 1.0 is used.");
            BYTE* plain=psfd+ssasr::kPsfdSize;
            if (okay) okay=ApplyGuarded(pre,pre_size,sources,plain,plain+ssasr::kTextSize)==ssasr::LayoutResult::Applied;
            sources[0].bytes=plain;
        }
        uint8_t text_hash[32]{},psfd_hash[32]{};
        okay=okay && ApplyGuarded(recipe,size,sources,text,psfd)==ssasr::LayoutResult::Applied &&
            Sha256(text,ssasr::kTextSize,text_hash) && Sha256(psfd,ssasr::kPsfdSize,psfd_hash) &&
            memcmp(text_hash,ssasr::kSteamTextSha256,32)==0 && memcmp(psfd_hash,ssasr::kSteamPsfdSha256,32)==0;
        if (okay && fov) {
            /* the checked Steam bytes at the two places the FOV code will go (compared again right before it goes in) */
            memcpy(g_fov_projection_site,text+(ssasr::kProjectionHookVa-ssasr::kTextVa),ssasr::kProjectionHookSize);
            memcpy(g_fov_rect_site,text+(ssasr::kRectHookVa-ssasr::kTextVa),ssasr::kRectHookSize);
        }
        if (okay) okay=WriteLayout(text,psfd);
        VirtualFree(scratch,0,MEM_RELEASE);
        if (okay) AppendLog(fov?L"Game code prepared for the mods (layout rebuilt; both section hashes match; FOV fix found).":
                                L"Game code prepared for the mods (layout rebuilt; both section hashes match).");
        g_fov_prepared=okay && fov;
        return okay;
    }
    /* The FOV fix's behaviour with the proxy's own code: the camera and full-screen rectangle (two jumps into this file), and
       for the fix's second d3dx9_42.dll (which reads the FOV value from where Steam code now is) the HUD's matrix. */
    void InstallFovFix() override {
        if (!g_fov_prepared) return;
        wchar_t line[200];
        if (WriteFovSites()) {
            swprintf_s(line,L"FOV fix: camera and screen rectangle handled by ChaoGarage (FOV value %.3f).",static_cast<double>(g_fov));
            AppendLog(line);
        } else {
            AppendLog(L"FOV fix: the game code at its two places changed after the layout check; the camera change is off.");
        }
        /* The HUD part does not depend on the two jumps: the second HUD file needs it whenever the layout was rebuilt. */
        int hud=-1;
        HMODULE d3dx=GetModuleHandleW(L"d3dx9_42.dll");
        std::wstring path,parent;
        const bool beside=d3dx && ModulePath(d3dx,path) && ParentPath(path,parent) &&
            CompareStringOrdinal(parent.c_str(),-1,directory_.c_str(),-1,TRUE)==CSTR_EQUAL;
        if (beside) hud=HudVersion(path);
        if (beside && hud<0) AppendLog(L"FOV fix: the d3dx9_42.dll next to the game is not one of the fix's two HUD files; it is left as it is.");
        if (hud==0) AppendLog(L"FOV fix: its HUD file (first version) works unchanged.");
        if (hud!=1) return;
        void* original=reinterpret_cast<void*>(GetProcAddress(d3dx,"D3DXMatrixOrthoOffCenterLH"));
        /* the stub's way on is set before the slot points at it */
        g_ortho_original=reinterpret_cast<uintptr_t>(original);
        WindowsIat operations;
        const auto result=original?ssasr::ReplaceIat(operations,reinterpret_cast<void* volatile*>(static_cast<uintptr_t>(ssasr::kOrthoOffCenterIatVa)),
            original,reinterpret_cast<void*>(&OrthoStub)):ssasr::IatResult::ForeignPointer;
        if (result==ssasr::IatResult::Replaced) {
            AppendLog(L"FOV fix: its HUD file (second version) reads the FOV value from code the layout replaced; the HUD's "
                      L"matrix is handled by ChaoGarage.");
        } else {
            AppendLog(L"FOV fix: the HUD's matrix function was already changed by something else; the HUD is left as it is.");
        }
    }
    ssasr::HostLoad LoadHost(DWORD& error) override {
        const std::wstring path=directory_+L"\\ChaoGarage.dll";
        if (GetFileAttributesW(path.c_str())==INVALID_FILE_ATTRIBUTES) {
            error=GetLastError();
            return error==ERROR_FILE_NOT_FOUND||error==ERROR_PATH_NOT_FOUND ? ssasr::HostLoad::NotFound : ssasr::HostLoad::LoadFailed;
        }
        host_=LoadLibraryExW(path.c_str(),nullptr,LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR|LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!host_) { error=GetLastError(); return ssasr::HostLoad::LoadFailed; }
        initialize_=reinterpret_cast<SsasrModsHostInitializeFn>(GetProcAddress(host_,"SsasrModsHostInitialize"));
        /* Even a rejected host stays resident: unloading an extension that
           might have initialized callback state would be less predictable. */
        return initialize_ ? ssasr::HostLoad::Loaded : ssasr::HostLoad::NotALoader;
    }
    /* A host from before 1.1.0 has no ChaoGarageGetLoaderInfo and accepts only bootstrap version 1;
       it is never called by this proxy. A host from another 1.x release is not called either. */
    ssasr::Pairing CheckPair() override {
        auto get=reinterpret_cast<ChaoGarageGetLoaderInfoFn>(GetProcAddress(host_,CHAOGARAGE_GET_LOADER_INFO_NAME));
        if (!get) return ssasr::Pairing::Older;
        ChaoGarageLoaderInfoV1 info{};wchar_t release[40]{};
        if (!ReadLoaderInfo(get,info,release)) return ssasr::Pairing::InvalidInfo;
        host_release_=ssasr::CleanRelease(release,40);
        if (info.bootstrap_abi!=SSASR_BOOTSTRAP_ABI_V2 || host_release_!=CHAOGARAGE_RELEASE_W) return ssasr::Pairing::OtherRelease;
        return ssasr::Pairing::Match;
    }
    HRESULT InitializeHost(const uint8_t hash[32],bool steam_code) override {
        SsasrBootstrapV2 context{};
        context.v1.size=sizeof(context);context.v1.version=SSASR_BOOTSTRAP_ABI_V2;
        context.v1.game_image=reinterpret_cast<HMODULE>(g_game);context.v1.bootstrap_image=g_self;
        context.v1.game_directory=directory_.c_str();context.v1.executable_sha256=hash;
        context.v1.flags=SSASR_BOOTSTRAP_DISK_AUTHENTICATED|SSASR_BOOTSTRAP_NATIVE_CRT_GATE|
            SSASR_BOOTSTRAP_GAME_INITIALIZATION_NOT_STARTED|(steam_code?SSASR_BOOTSTRAP_STEAM_CODE:0u);
        context.v1.initializing_thread_id=g_initializing_thread;context.v1.native_gate_rva=ssasr::kStartupCallRva;
        context.v1.initialization_is_active=&InitializationActive;
        context.bootstrap_release=CHAOGARAGE_RELEASE_W;
        try { return initialize_(&context.v1); }
        catch (...) { Unrecoverable(); }
    }
    /* Outside DllMain, on the game's main thread before its CRT starts (the host shows
       its warnings at the same point). user32 is loaded only when there is something to say. */
    void Warn(ssasr::Warning warning,DWORD code) override {
        const std::wstring text=ssasr::WarningText(warning,code,host_release_);
        AppendLog(text);
        OutputDebugStringW((L"ChaoGarage: "+text+L"\n").c_str());
        HMODULE user=LoadLibraryExW(L"user32.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
        auto box=user?reinterpret_cast<int (WINAPI*)(HWND,LPCWSTR,LPCWSTR,UINT)>(GetProcAddress(user,"MessageBoxW")):nullptr;
        if (box) box(nullptr,text.c_str(),ssasr::WarningTitle(),MB_OK|MB_ICONWARNING|MB_SETFOREGROUND);
    }
private:
    void AppendLog(const std::wstring& text) {
        const std::wstring mods=directory_+L"\\mods";
        DWORD a=GetFileAttributesW(mods.c_str());
        if (a==INVALID_FILE_ATTRIBUTES || !(a&FILE_ATTRIBUTE_DIRECTORY) || (a&FILE_ATTRIBUTE_REPARSE_POINT)) return;
        HANDLE h=CreateFileW((mods+L"\\SsasrMods.log").c_str(),FILE_APPEND_DATA,FILE_SHARE_READ,nullptr,OPEN_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr);
        if (h==INVALID_HANDLE_VALUE) return;
        SYSTEMTIME t;GetSystemTime(&t);wchar_t prefix[64];
        swprintf_s(prefix,L"%04u-%02u-%02u %02u:%02u:%02u UTC  dinput8.dll " CHAOGARAGE_RELEASE_W L": ",t.wYear,t.wMonth,t.wDay,t.wHour,t.wMinute,t.wSecond);
        std::wstring line=prefix;
        for (wchar_t c:text) line+=(c==L'\r'||c==L'\n')?L' ':c;
        line+=L"\r\n";
        int n=WideCharToMultiByte(CP_UTF8,0,line.data(),(int)line.size(),nullptr,0,nullptr,nullptr);
        if (n>0) { std::string s(n,0);WideCharToMultiByte(CP_UTF8,0,line.data(),(int)line.size(),s.data(),n,nullptr,nullptr);DWORD k;WriteFile(h,s.data(),n,&k,nullptr); }
        CloseHandle(h);
    }
};

bool ReadMetadata(BYTE* image) {
    __try {
        if (reinterpret_cast<uintptr_t>(image)!=ssasr::kGameBase) return false;
        g_build=ssasr::DetectBuild(image,0x1000);
        return g_build!=ssasr::GameBuild::Unknown;
    }
    __except(EXCEPTION_EXECUTE_HANDLER) { return false; }
}
bool ReadStartupCaller(uintptr_t caller) {
    __try { return ssasr::SupportedStartupCaller(g_game,g_build==ssasr::GameBuild::Alternate?ssasr::kAltImageSize:ssasr::kImageSize,caller); }
    __except(EXCEPTION_EXECUTE_HANDLER) { return false; }
}

void WINAPI StartupInformation(LPSTARTUPINFOA info) {
    const uintptr_t caller=reinterpret_cast<uintptr_t>(_ReturnAddress());
    reinterpret_cast<decltype(&GetStartupInfoA)>(g_startup_original)(info);
    const DWORD native_error=GetLastError();
    if (ReadStartupCaller(caller) && InterlockedCompareExchange(&g_phase,1,0)==0) {
        g_initializing_thread=GetCurrentThreadId();
        WindowsIat operations;
        auto* slot=reinterpret_cast<void* volatile*>(g_game+ssasr::kGetStartupInfoIatRva);
        const auto result=ssasr::ReplaceIat(operations,slot,reinterpret_cast<void*>(&StartupInformation),g_startup_original);
        if (result==ssasr::IatResult::Replaced) {
            try {
                WindowsEnvironment environment;
                g_result=ssasr::Initialize(environment);
                if (g_result==ssasr::InitResult::UnrecoverablePartialPublication) Unrecoverable();
            } catch (...) {
                /* Host ABI requires errors as HRESULT and complete rollback.
                   This catches C++ allocation failures in bootstrap setup. */
                g_result=ssasr::InitResult::HostRejected;
                OutputDebugStringW(L"SSASR loader: initialization failed; no late retry.\n");
            }
            InterlockedExchange(&g_phase,2);
        } else {
            InterlockedExchange(&g_phase,3);
            OutputDebugStringW(L"SSASR loader: startup gate restoration failed; mods disabled.\n");
        }
    }
    SetLastError(native_error);
}

/* No allocation, paths, hashing, LoadLibrary, worker thread, hook builder,
   host initialization, file IO, user interface or game function calls occur here. */
void Attach(HMODULE module) {
    g_self=module;
    g_game=reinterpret_cast<BYTE*>(GetModuleHandleW(nullptr));
    if (!ReadMetadata(g_game)) {g_phase=3;return;}
    WindowsIat operations;
    g_startup_original=reinterpret_cast<void*>(&GetStartupInfoA);
    auto* slot=reinterpret_cast<void* volatile*>(g_game+ssasr::kGetStartupInfoIatRva);
    if (ssasr::ReplaceIat(operations,slot,g_startup_original,reinterpret_cast<void*>(&StartupInformation))
        !=ssasr::IatResult::Replaced) g_phase=3;
}

BOOL CALLBACK LoadSystemDinput(PINIT_ONCE,PVOID,PVOID*) {
    wchar_t path[MAX_PATH+32];
    const UINT length=GetSystemDirectoryW(path,MAX_PATH);
    if (!length || length>=MAX_PATH) return TRUE;
    wcscpy_s(path+length,_countof(path)-length,L"\\dinput8.dll");
    HMODULE module=LoadLibraryExW(path,nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!module || module==g_self) return TRUE;
    /* Under Proton the system dinput8.dll has no GetdfDIJoystick. Requiring it left every
       export unforwarded: DirectInput8Create failed and the game crashed on its null result. */
    FARPROC addresses[ssasr::kSystemDinputExports]{};
    for (int i=0;i<ssasr::kSystemDinputExports;++i) addresses[i]=GetProcAddress(module,ssasr::kSystemDinputExportNames[i]);
    if (!ssasr::UsableSystemDinput(addresses)) return TRUE;
    for (int i=0;i<ssasr::kSystemDinputExports;++i) g_system_exports[i]=addresses[i];
    g_system=module;return TRUE;
}
FARPROC SystemExport(int index) {
    const DWORD native_error=GetLastError();
    InitOnceExecuteOnce(&g_system_once,LoadSystemDinput,nullptr,nullptr);
    SetLastError(native_error);
    return g_system?g_system_exports[index]:nullptr;
}
}

using namespace chaogarage_proxy;

extern "C" HRESULT WINAPI ProxyDirectInput8Create(HINSTANCE instance,DWORD version,REFIID iid,LPVOID* output,LPUNKNOWN outer) {
    auto f=reinterpret_cast<decltype(&DirectInput8Create)>(SystemExport(0));
    if (!f) {if (output)*output=nullptr;return E_FAIL;}
    return f(instance,version,iid,output,outer);
}
extern "C" HRESULT WINAPI ProxyDllCanUnloadNow() {
    auto f=reinterpret_cast<HRESULT(WINAPI*)()>(SystemExport(1));return f?f():S_FALSE;
}
extern "C" HRESULT WINAPI ProxyDllGetClassObject(REFCLSID id,REFIID iid,LPVOID* output) {
    auto f=reinterpret_cast<HRESULT(WINAPI*)(REFCLSID,REFIID,LPVOID*)>(SystemExport(2));
    if (!f) {if(output)*output=nullptr;return CLASS_E_CLASSNOTAVAILABLE;}return f(id,iid,output);
}
extern "C" HRESULT WINAPI ProxyDllRegisterServer() {
    auto f=reinterpret_cast<HRESULT(WINAPI*)()>(SystemExport(3));return f?f():E_FAIL;
}
extern "C" HRESULT WINAPI ProxyDllUnregisterServer() {
    auto f=reinterpret_cast<HRESULT(WINAPI*)()>(SystemExport(4));return f?f():E_FAIL;
}
extern "C" const DIDATAFORMAT* WINAPI ProxyGetdfDIJoystick() {
    auto f=reinterpret_cast<const DIDATAFORMAT*(WINAPI*)()>(SystemExport(5));return f?f():nullptr;
}
BOOL WINAPI DllMain(HINSTANCE instance,DWORD reason,LPVOID) {
    if (reason==DLL_PROCESS_ATTACH) Attach(instance);
    return TRUE;
}
