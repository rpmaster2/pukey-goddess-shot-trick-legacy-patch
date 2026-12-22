// version.dll proxy for PUKEY GODDESS SHOT TRICK
// 1) Replaces unsupported POPCNT (SSE4.2) instructions in the game executable
//    with software popcount trampolines so it can run on pre-Nehalem CPUs.
// 2) Bypasses the game's own SSE4.2 capability check.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdint.h>
#include <string.h>
#include <wchar.h>
#include "tramp_table.h"

extern void pc_swar_asm(void); // custom asm helper: rax=value -> rax=popcount, clobbers rcx/rdx
extern uint32_t fast_count_3e75b80(const void *arr); // SSSE3 replacement for exe RVA 0x3E75B80

static void log_line(const char *s) {
    wchar_t tmp[MAX_PATH];
    DWORD n = GetTempPathW(MAX_PATH, tmp);
    if (!n || n + 32 >= MAX_PATH) return;
    wcscat(tmp, L"pkey_proxy.log");
    HANDLE h = CreateFileW(tmp, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return;
    SetFilePointer(h, 0, NULL, FILE_END);
    DWORD wr;
    WriteFile(h, s, (DWORD)strlen(s), &wr, NULL);
    WriteFile(h, "\r\n", 2, &wr, NULL);
    CloseHandle(h);
}

static void log_hex(const char *prefix, uint64_t v) {
    char buf[128];
    int i = 0;
    while (prefix[i] && i < 60) { buf[i] = prefix[i]; i++; }
    buf[i++] = '0'; buf[i++] = 'x';
    int started = 0;
    for (int sh = 60; sh >= 0; sh -= 4) {
        int d = (int)((v >> sh) & 0xF);
        if (d || started || sh == 0) { buf[i++] = (char)(d < 10 ? '0' + d : 'a' + d - 10); started = 1; }
    }
    buf[i] = 0;
    log_line(buf);
}

static uint8_t *find_trampoline_region(uint8_t *base, size_t imageSize, size_t need) {
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    uintptr_t gran = si.dwAllocationGranularity ? si.dwAllocationGranularity : 0x10000;
    uintptr_t imageEnd = (uintptr_t)base + imageSize;
    uintptr_t start = (imageEnd + gran - 1) & ~(gran - 1);
    const uintptr_t LIMIT = 0x60000000ULL;
    for (uintptr_t cand = start; cand < start + LIMIT; cand += gran) {
        void *p = VirtualAlloc((void *)cand, need, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE);
        if (p) {
            uintptr_t d = (uintptr_t)p - (uintptr_t)base;
            if (d < 0x70000000ULL) return (uint8_t *)p;
            VirtualFree(p, 0, MEM_RELEASE);
        }
    }
    uintptr_t cand = (uintptr_t)base & ~(gran - 1);
    for (int k = 0; k < 22000 && cand > gran + 0x10000; k++) {
        cand -= gran;
        void *p = VirtualAlloc((void *)cand, need, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE);
        if (p) {
            uintptr_t d = (uintptr_t)base - (uintptr_t)p;
            if (d < 0x70000000ULL) return (uint8_t *)p;
            VirtualFree(p, 0, MEM_RELEASE);
        }
    }
    return NULL;
}

typedef struct { uint32_t rva; uint32_t len; uint8_t orig[8]; uint8_t patch[8]; } ExtraPatch;

// The game runs a hardware check early in startup and refuses to run when the CPU
// reports no SSE4.2/POPCNT support, quietly setting GIsRequestingExit.
// 0x1325C27: jne short 0x1325c91 (skip the "CPU does not support SSE4.2" error path)
//            -> jmp short 0x1325c91
static const ExtraPatch g_extra[] = {
    { 0x1325C27u, 2, {0x75,0x68,0,0,0,0,0,0}, {0xEB,0x68,0,0,0,0,0,0} },
    // SIMD library (libsamplerate-style) CPU dispatch: detectors return 1 (SSE4.1 only)
    // on this CPU, and every dispatch stub aborts when level < 2. Force level 2 in all
    // 42 identical detector copies (one was hit in the audio mixer thread, another on
    // the game thread during map load).
#include "detectors.h"
};

static void patch_game(void) {
    uint8_t *base = (uint8_t *)GetModuleHandleW(NULL);
    if (!base) return;
    IMAGE_DOS_HEADER *dos = (IMAGE_DOS_HEADER *)base;
    if (dos->e_magic != 0x5A4D) return;
    IMAGE_NT_HEADERS64 *nt = (IMAGE_NT_HEADERS64 *)(base + dos->e_lfanew);
    if (nt->Signature != 0x00004550 || nt->OptionalHeader.Magic != 0x20B) return;

    // Only act on the exact executable build these patches were generated for.
    for (uint32_t i = 0; i < TRAMP_REC_COUNT; i++) {
        const TrampRec *rec = &g_tramp_recs[i];
        if (memcmp(base + rec->rva, rec->orig, rec->cover) != 0) {
            log_hex("site mismatch at rva ", rec->rva);
            return;
        }
    }

    SYSTEM_INFO si;
    GetSystemInfo(&si);
    uintptr_t gran = si.dwAllocationGranularity ? si.dwAllocationGranularity : 0x10000;
    size_t need = (TRAMP_BLOB_SIZE + gran - 1) & ~(gran - 1);
    uint8_t *mem = find_trampoline_region(base, nt->OptionalHeader.SizeOfImage, need);
    if (!mem) { log_line("trampoline alloc failed"); return; }

    memcpy(mem, g_tramp_blob, TRAMP_BLOB_SIZE);
    uint32_t patched = 0;
    for (uint32_t i = 0; i < TRAMP_REC_COUNT; i++) {
        const TrampRec *rec = &g_tramp_recs[i];
        uint8_t *tramp = mem + rec->blob_off;
        *(uint64_t *)(void *)(tramp + rec->helper_slot) = (uint64_t)(uintptr_t)&pc_swar_asm;
        *(uint64_t *)(void *)(tramp + rec->back_slot) = (uint64_t)(uintptr_t)(base + rec->rva + rec->cover);
        uint8_t *site = base + rec->rva;
        intptr_t delta = (intptr_t)tramp - (intptr_t)(site + 5);
        if (delta < -0x7FFFFFFFLL || delta > 0x7FFFFFFFLL) continue;
        DWORD oldProt = 0;
        if (!VirtualProtect(site, rec->cover, PAGE_EXECUTE_READWRITE, &oldProt)) continue;
        site[0] = 0xE9;
        int32_t rel = (int32_t)delta;
        memcpy(site + 1, &rel, 4);
        for (uint32_t k = 5; k < rec->cover; k++) site[k] = 0x90;
        FlushInstructionCache(GetCurrentProcess(), site, rec->cover);
        DWORD tmp;
        VirtualProtect(site, rec->cover, oldProt, &tmp);
        patched++;
    }
    log_hex("patched popcnt sites: ", patched);

    uint32_t extra_done = 0;
    for (uint32_t i = 0; i < sizeof(g_extra) / sizeof(g_extra[0]); i++) {
        const ExtraPatch *ep = &g_extra[i];
        uint8_t *site = base + ep->rva;
        if (memcmp(site, ep->orig, ep->len) != 0) { log_hex("extra patch mismatch at rva ", ep->rva); continue; }
        DWORD oldProt = 0;
        if (!VirtualProtect(site, ep->len, PAGE_EXECUTE_READWRITE, &oldProt)) continue;
        memcpy(site, ep->patch, ep->len);
        FlushInstructionCache(GetCurrentProcess(), site, ep->len);
        DWORD tmp;
        VirtualProtect(site, ep->len, oldProt, &tmp);
        extra_done++;
    }
    // Fast replacement for hot bit-counting function exe RVA 0x3E75B80 (uses 4 POPCNTs in
    // a loop; software trampolines made it ~50x slower, stalling map loading for minutes).
    // Patch entry: mov rax, &fast_count_3e75b80 ; jmp rax  (12 bytes, overwrites prologue)
    {
        static const uint8_t orig12[12] = {0x48,0x89,0x74,0x24,0x20,0x41,0x56,0x4C,0x8B,0x01,0x33,0xF6};
        uint8_t *site = base + 0x3E75B80u;
        if (memcmp(site, orig12, 12) == 0) {
            uint8_t code[12] = {0x48,0xB8,0,0,0,0,0,0,0,0,0xFF,0xE0};
            uint64_t addr = (uint64_t)(uintptr_t)&fast_count_3e75b80;
            memcpy(code + 2, &addr, 8);
            DWORD oldProt = 0;
            if (VirtualProtect(site, 12, PAGE_EXECUTE_READWRITE, &oldProt)) {
                memcpy(site, code, 12);
                FlushInstructionCache(GetCurrentProcess(), site, 12);
                DWORD tmp;
                VirtualProtect(site, 12, oldProt, &tmp);
                extra_done++;
            }
        } else {
            log_line("fast_count patch mismatch");
        }
    }
    log_hex("extra patches: ", extra_done);
    log_hex("trampoline region: ", (uint64_t)(uintptr_t)mem);
}

// ---- real version.dll forwarding ----
static HMODULE get_real_version(void) {
    static HMODULE real = NULL;
    HMODULE h = (HMODULE)InterlockedCompareExchangePointer((PVOID volatile *)&real, NULL, NULL);
    if (!h) {
        HMODULE loaded = LoadLibraryW(L"C:\\Windows\\System32\\version.dll");
        if (loaded) {
            InterlockedCompareExchangePointer((PVOID volatile *)&real, loaded, NULL);
            h = loaded;
        }
    }
    return h;
}

static FARPROC real_proc(const char *name) {
    HMODULE m = get_real_version();
    return m ? GetProcAddress(m, name) : NULL;
}

#define FWD_0(ret, name, args, callargs) \
    ret WINAPI name args { \
        typedef ret (WINAPI *F) args; \
        F f = (F)(void *)real_proc(#name); \
        return f ? f callargs : (ret)0; \
    }

FWD_0(DWORD, GetFileVersionInfoSizeA, (LPCSTR a, LPDWORD b), (a, b))
FWD_0(DWORD, GetFileVersionInfoSizeW, (LPCWSTR a, LPDWORD b), (a, b))
FWD_0(DWORD, GetFileVersionInfoSizeExA, (DWORD fl, LPCSTR a, LPDWORD b), (fl, a, b))
FWD_0(DWORD, GetFileVersionInfoSizeExW, (DWORD fl, LPCWSTR a, LPDWORD b), (fl, a, b))
FWD_0(BOOL, GetFileVersionInfoA, (LPCSTR a, DWORD h, DWORD l, LPVOID d), (a, h, l, d))
FWD_0(BOOL, GetFileVersionInfoW, (LPCWSTR a, DWORD h, DWORD l, LPVOID d), (a, h, l, d))
FWD_0(BOOL, GetFileVersionInfoExA, (DWORD fl, LPCSTR a, DWORD h, DWORD l, LPVOID d), (fl, a, h, l, d))
FWD_0(BOOL, GetFileVersionInfoExW, (DWORD fl, LPCWSTR a, DWORD h, DWORD l, LPVOID d), (fl, a, h, l, d))
FWD_0(BOOL, GetFileVersionInfoByHandle, (DWORD fl, HANDLE hf, LPVOID d, DWORD l), (fl, hf, d, l))
FWD_0(BOOL, VerQueryValueA, (LPCVOID b, LPCSTR s, LPVOID *p, PUINT l), (b, s, p, l))
FWD_0(BOOL, VerQueryValueW, (LPCVOID b, LPCWSTR s, LPVOID *p, PUINT l), (b, s, p, l))
FWD_0(DWORD, VerFindFileA, (DWORD fl, LPSTR fn, LPSTR wd, LPSTR ad, LPSTR cd, PUINT cdl, LPSTR dd, PUINT ddl), (fl, fn, wd, ad, cd, cdl, dd, ddl))
FWD_0(DWORD, VerFindFileW, (DWORD fl, LPWSTR fn, LPWSTR wd, LPWSTR ad, LPWSTR cd, PUINT cdl, LPWSTR dd, PUINT ddl), (fl, fn, wd, ad, cd, cdl, dd, ddl))
FWD_0(DWORD, VerInstallFileA, (DWORD fl, LPSTR sf, LPSTR df, LPSTR sd, LPSTR dd, LPSTR cd, LPSTR tf, PUINT tfl), (fl, sf, df, sd, dd, cd, tf, tfl))
FWD_0(DWORD, VerInstallFileW, (DWORD fl, LPWSTR sf, LPWSTR df, LPWSTR sd, LPWSTR dd, LPWSTR cd, LPWSTR tf, PUINT tfl), (fl, sf, df, sd, dd, cd, tf, tfl))
FWD_0(DWORD, VerLanguageNameA, (DWORD lang, LPSTR buf, DWORD cch), (lang, buf, cch))
FWD_0(DWORD, VerLanguageNameW, (DWORD lang, LPWSTR buf, DWORD cch), (lang, buf, cch))

BOOL WINAPI DllMain(HINSTANCE hinstDLL, DWORD fdwReason, LPVOID lpvReserved) {
    if (fdwReason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(hinstDLL);
        log_line("proxy attached");
        patch_game();
    }
    return TRUE;
}
