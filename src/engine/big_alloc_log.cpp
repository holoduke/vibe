// VIBE_LOG_BIG_ALLOC=<MB>: every allocation of at least that many megabytes made by the game's own
// code (its import table: malloc / HeapAlloc / VirtualAlloc - std::vector, new, Jolt, the libraries
// linked into the exe) is logged with the size and the calling functions. Allocations by DLLs (the GPU
// driver, the upscaler SDKs) are not seen - what RAM remains unexplained after these is theirs.
// install_big_alloc_log() at start-up; nothing happens without the variable.
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <dbghelp.h>
#pragma comment(lib, "dbghelp.lib")

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "engine/log.h"

namespace vibe {
namespace {

size_t g_min_bytes = 0;
thread_local int t_depth = 0;
std::atomic<bool> g_sym{ false };
SRWLOCK g_sym_lock = SRWLOCK_INIT;

using MallocFn = void* (__cdecl*)(size_t);
using HeapAllocFn = LPVOID(WINAPI*)(HANDLE, DWORD, SIZE_T);
using VirtualAllocFn = LPVOID(WINAPI*)(LPVOID, SIZE_T, DWORD, DWORD);
MallocFn g_malloc = nullptr;
HeapAllocFn g_heap_alloc = nullptr;
VirtualAllocFn g_virtual_alloc = nullptr;

void report(const char* what, size_t bytes, const void* p) {
    if (t_depth > 0) return;
    ++t_depth;
    void* frames[14];
    const USHORT n = CaptureStackBackTrace(2, 14, frames, nullptr);
    char line[1400];
    int at = std::snprintf(line, sizeof(line), "[big-alloc] %s %.1f MB at %p:", what, double(bytes) / 1048576.0, p);
    AcquireSRWLockExclusive(&g_sym_lock);
    if (!g_sym.exchange(true)) {
        SymSetOptions(SYMOPT_DEFERRED_LOADS | SYMOPT_UNDNAME);
        SymInitialize(GetCurrentProcess(), nullptr, TRUE);
    }
    alignas(SYMBOL_INFO) char buf[sizeof(SYMBOL_INFO) + 256];
    int shown = 0;
    for (USHORT i = 0; i < n && shown < 7 && at < int(sizeof(line)) - 140; ++i) {
        auto* sym = reinterpret_cast<SYMBOL_INFO*>(buf);
        std::memset(buf, 0, sizeof(buf));
        sym->SizeOfStruct = sizeof(SYMBOL_INFO);
        sym->MaxNameLen = 255;
        DWORD64 disp = 0;
        if (!SymFromAddr(GetCurrentProcess(), DWORD64(frames[i]), &disp, sym)) continue;
        const char* nm = sym->Name;
        // (the allocator's own frames say nothing)
        if (std::strstr(nm, "operator new") || std::strstr(nm, "malloc") || std::strstr(nm, "allocate") ||
            std::strstr(nm, "_Allocate") || std::strstr(nm, "std::") == nm) continue;
        at += std::snprintf(line + at, sizeof(line) - size_t(at), " <- %.110s", nm);
        ++shown;
    }
    ReleaseSRWLockExclusive(&g_sym_lock);
    log::info(line);
    --t_depth;
}

void* __cdecl hook_malloc(size_t n) {
    void* p = g_malloc(n);
    if (n >= g_min_bytes) report("malloc", n, p);
    return p;
}
LPVOID WINAPI hook_heap_alloc(HANDLE h, DWORD f, SIZE_T n) {
    LPVOID p = g_heap_alloc(h, f, n);
    if (n >= g_min_bytes) report("HeapAlloc", n, p);
    return p;
}
LPVOID WINAPI hook_virtual_alloc(LPVOID a, SIZE_T n, DWORD type, DWORD prot) {
    LPVOID p = g_virtual_alloc(a, n, type, prot);
    if (n >= g_min_bytes && (type & MEM_COMMIT)) report("VirtualAlloc", n, p);
    return p;
}

// Points the exe's import of `name` at `hook`; the original into `orig`.
int patch_import(HMODULE mod, const char* name, void* hook, void** orig) {
    int patched = 0;
    auto* base = reinterpret_cast<unsigned char*>(mod);
    auto* dos = reinterpret_cast<IMAGE_DOS_HEADER*>(base);
    auto* nt = reinterpret_cast<IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
    const IMAGE_DATA_DIRECTORY& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!dir.VirtualAddress) return 0;
    for (auto* imp = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(base + dir.VirtualAddress); imp->Name; ++imp) {
        if (!imp->OriginalFirstThunk) continue;
        auto* names = reinterpret_cast<IMAGE_THUNK_DATA*>(base + imp->OriginalFirstThunk);
        auto* addrs = reinterpret_cast<IMAGE_THUNK_DATA*>(base + imp->FirstThunk);
        for (; names->u1.AddressOfData; ++names, ++addrs) {
            if (IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal)) continue;
            auto* ibn = reinterpret_cast<IMAGE_IMPORT_BY_NAME*>(base + names->u1.AddressOfData);
            if (std::strcmp(reinterpret_cast<const char*>(ibn->Name), name) != 0) continue;
            DWORD old = 0;
            if (!VirtualProtect(&addrs->u1.Function, sizeof(void*), PAGE_READWRITE, &old)) continue;
            if (!*orig) *orig = reinterpret_cast<void*>(addrs->u1.Function);
            addrs->u1.Function = reinterpret_cast<ULONG_PTR>(hook);
            VirtualProtect(&addrs->u1.Function, sizeof(void*), old, &old);
            ++patched;
        }
    }
    return patched;
}

// The calling functions of the code that called this, as one log line "[stack] <tag>: <- a <- b ..."
// (the validation layer's errors: helpers.cpp debug_callback - the layer calls back on the thread that
// made the bad Vulkan call, so this names the code path behind the error).
void log_call_stack_impl(const char* tag) {
    void* frames[24];
    const USHORT n = CaptureStackBackTrace(1, 24, frames, nullptr);
    char line[2000];
    int at = std::snprintf(line, sizeof(line), "[stack] %.80s:", tag);
    AcquireSRWLockExclusive(&g_sym_lock);
    if (!g_sym.exchange(true)) {
        SymSetOptions(SYMOPT_DEFERRED_LOADS | SYMOPT_UNDNAME);
        SymInitialize(GetCurrentProcess(), nullptr, TRUE);
    }
    alignas(SYMBOL_INFO) char buf[sizeof(SYMBOL_INFO) + 256];
    int shown = 0;
    for (USHORT i = 0; i < n && shown < 12 && at < int(sizeof(line)) - 140; ++i) {
        auto* sym = reinterpret_cast<SYMBOL_INFO*>(buf);
        std::memset(buf, 0, sizeof(buf));
        sym->SizeOfStruct = sizeof(SYMBOL_INFO);
        sym->MaxNameLen = 255;
        DWORD64 disp = 0;
        if (!SymFromAddr(GetCurrentProcess(), DWORD64(frames[i]), &disp, sym)) continue;
        at += std::snprintf(line + at, sizeof(line) - size_t(at), " <- %.110s", sym->Name);
        ++shown;
    }
    ReleaseSRWLockExclusive(&g_sym_lock);
    log::info(line);
}

}  // namespace

// Called once at start-up (VulkanEngine::init) after the log is open.
void log_call_stack(const char* tag) { log_call_stack_impl(tag); }

void install_big_alloc_log() {
        const char* e = std::getenv("VIBE_LOG_BIG_ALLOC");
        if (!e) return;
        g_min_bytes = size_t((std::max)(1.0, std::atof(e)) * 1048576.0);
        HMODULE exe = GetModuleHandleW(nullptr);
        const int a = patch_import(exe, "malloc", reinterpret_cast<void*>(&hook_malloc), reinterpret_cast<void**>(&g_malloc));
        const int b = patch_import(exe, "HeapAlloc", reinterpret_cast<void*>(&hook_heap_alloc), reinterpret_cast<void**>(&g_heap_alloc));
        const int c = patch_import(exe, "VirtualAlloc", reinterpret_cast<void*>(&hook_virtual_alloc), reinterpret_cast<void**>(&g_virtual_alloc));
        log::infof("[big-alloc] allocations of %.0f MB and more are logged (imports hooked: malloc %d, HeapAlloc %d, VirtualAlloc %d)", double(g_min_bytes) / 1048576.0, a, b, c);
}
}  // namespace vibe
#endif
