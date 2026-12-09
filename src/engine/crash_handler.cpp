#include "engine/crash_handler.h"
#include "engine/log.h"

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <string>

#if defined(_WIN32)
#  define NOMINMAX
#  define WIN32_LEAN_AND_MEAN
#  include <windows.h>
#  include <DbgHelp.h>
#  include <TlHelp32.h>
#  include <thread>
#  pragma comment(lib, "Dbghelp.lib")
#endif

namespace vibe::crash {

namespace {

std::atomic<bool> g_installed{false};

#if defined(_WIN32)

void log_line(const char* line) {
    vibe::log::error(line);
    std::fprintf(stderr, "%s\n", line);
}

// Walk the given thread CONTEXT and log up to `max_frames` resolved frames.
// Uses DbgHelp's StackWalk64 — works without /Zi PDBs (we still get module +
// rva), much better with PDBs (file:line + symbol name).
void dump_stack_from_context(CONTEXT* ctx, int max_frames = 32, HANDLE thread = nullptr) {
    HANDLE process = GetCurrentProcess();
    if (!thread) thread = GetCurrentThread();

    // SymInitialize is idempotent-ish — calling twice without SymCleanup is
    // tolerated. We don't SymCleanup because the process is dying anyway.
    static std::atomic<bool> sym_initialized{false};
    bool expected = false;
    if (sym_initialized.compare_exchange_strong(expected, true)) {
        SymSetOptions(SYMOPT_LOAD_LINES | SYMOPT_DEFERRED_LOADS |
                      SYMOPT_UNDNAME);
        SymInitialize(process, nullptr, TRUE);
    }

    STACKFRAME64 frame{};
    DWORD machine = 0;
#if defined(_M_X64)
    machine = IMAGE_FILE_MACHINE_AMD64;
    frame.AddrPC.Offset    = ctx->Rip;
    frame.AddrFrame.Offset = ctx->Rbp;
    frame.AddrStack.Offset = ctx->Rsp;
#elif defined(_M_IX86)
    machine = IMAGE_FILE_MACHINE_I386;
    frame.AddrPC.Offset    = ctx->Eip;
    frame.AddrFrame.Offset = ctx->Ebp;
    frame.AddrStack.Offset = ctx->Esp;
#elif defined(_M_ARM64)
    machine = IMAGE_FILE_MACHINE_ARM64;
    frame.AddrPC.Offset    = ctx->Pc;
    frame.AddrFrame.Offset = ctx->Fp;
    frame.AddrStack.Offset = ctx->Sp;
#else
    log_line("[crash] unsupported arch for stack walk");
    return;
#endif
    frame.AddrPC.Mode    = AddrModeFlat;
    frame.AddrFrame.Mode = AddrModeFlat;
    frame.AddrStack.Mode = AddrModeFlat;

    char sym_buf[sizeof(SYMBOL_INFO) + 512];
    auto* sym = reinterpret_cast<SYMBOL_INFO*>(sym_buf);
    sym->SizeOfStruct = sizeof(SYMBOL_INFO);
    sym->MaxNameLen   = 511;

    log_line("[crash] --- begin stack trace ---");
    for (int i = 0; i < max_frames; ++i) {
        BOOL ok = StackWalk64(machine, process, thread, &frame, ctx,
                              nullptr, SymFunctionTableAccess64,
                              SymGetModuleBase64, nullptr);
        if (!ok || frame.AddrPC.Offset == 0) break;

        DWORD64 addr = frame.AddrPC.Offset;
        DWORD64 displacement = 0;
        const char* name = "?";
        if (SymFromAddr(process, addr, &displacement, sym)) {
            name = sym->Name;
        }

        // THE MODULE AND THE OFFSET IN IT (2026-12-07): without the PDB beside the exe (the test PC) the name is
        // only the nearest export - meaningless. "vibe.exe+0xC1BB53" is resolved later with the PDB of the same
        // build: dumpbin /disasm /linenumbers /range, or any symboliser (docs/ARCHITECTURE.md, the crash bullet).
        char mod[64] = "?";
        unsigned long long rva = 0;
        HMODULE hm = nullptr;
        if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                               reinterpret_cast<LPCSTR>(addr), &hm) && hm) {
            char path[MAX_PATH];
            const DWORD n = GetModuleFileNameA(hm, path, MAX_PATH);
            if (n > 0 && n < MAX_PATH) {
                const char* base = path;
                for (const char* p = path; *p; ++p) if (*p == '\\' || *p == '/') base = p + 1;
                std::snprintf(mod, sizeof(mod), "%s", base);
            }
            rva = static_cast<unsigned long long>(addr) - reinterpret_cast<unsigned long long>(hm);
        }
        IMAGEHLP_LINE64 line{};
        line.SizeOfStruct = sizeof(line);
        DWORD line_disp = 0;
        char buf[1024];
        if (SymGetLineFromAddr64(process, addr, &line_disp, &line)) {
            std::snprintf(buf, sizeof(buf),
                          "[crash] #%2d  0x%016llX  %s+0x%llX  %s  (%s:%lu +%lu)",
                          i, static_cast<unsigned long long>(addr), mod, rva,
                          name, line.FileName,
                          static_cast<unsigned long>(line.LineNumber),
                          static_cast<unsigned long>(line_disp));
        } else {
            std::snprintf(buf, sizeof(buf),
                          "[crash] #%2d  0x%016llX  %s+0x%llX  (%s +0x%llX)",
                          i, static_cast<unsigned long long>(addr), mod, rva,
                          name, static_cast<unsigned long long>(displacement));
        }
        log_line(buf);
    }
    log_line("[crash] --- end stack trace ---");
}

const char* seh_code_name(DWORD code) {
    switch (code) {
        case EXCEPTION_ACCESS_VIOLATION:         return "ACCESS_VIOLATION";
        case EXCEPTION_ARRAY_BOUNDS_EXCEEDED:    return "ARRAY_BOUNDS_EXCEEDED";
        case EXCEPTION_BREAKPOINT:               return "BREAKPOINT";
        case EXCEPTION_DATATYPE_MISALIGNMENT:    return "DATATYPE_MISALIGNMENT";
        case EXCEPTION_FLT_DENORMAL_OPERAND:     return "FLT_DENORMAL_OPERAND";
        case EXCEPTION_FLT_DIVIDE_BY_ZERO:       return "FLT_DIVIDE_BY_ZERO";
        case EXCEPTION_FLT_INEXACT_RESULT:       return "FLT_INEXACT_RESULT";
        case EXCEPTION_FLT_INVALID_OPERATION:    return "FLT_INVALID_OPERATION";
        case EXCEPTION_FLT_OVERFLOW:             return "FLT_OVERFLOW";
        case EXCEPTION_FLT_STACK_CHECK:          return "FLT_STACK_CHECK";
        case EXCEPTION_FLT_UNDERFLOW:            return "FLT_UNDERFLOW";
        case EXCEPTION_ILLEGAL_INSTRUCTION:      return "ILLEGAL_INSTRUCTION";
        case EXCEPTION_IN_PAGE_ERROR:            return "IN_PAGE_ERROR";
        case EXCEPTION_INT_DIVIDE_BY_ZERO:       return "INT_DIVIDE_BY_ZERO";
        case EXCEPTION_INT_OVERFLOW:             return "INT_OVERFLOW";
        case EXCEPTION_INVALID_DISPOSITION:      return "INVALID_DISPOSITION";
        case EXCEPTION_NONCONTINUABLE_EXCEPTION: return "NONCONTINUABLE_EXCEPTION";
        case EXCEPTION_PRIV_INSTRUCTION:         return "PRIV_INSTRUCTION";
        case EXCEPTION_SINGLE_STEP:              return "SINGLE_STEP";
        case EXCEPTION_STACK_OVERFLOW:           return "STACK_OVERFLOW";
        default:                                  return "UNKNOWN";
    }
}

LONG WINAPI seh_filter(EXCEPTION_POINTERS* ep) {
    if (!ep || !ep->ExceptionRecord || !ep->ContextRecord) {
        return EXCEPTION_CONTINUE_SEARCH;
    }
    DWORD code = ep->ExceptionRecord->ExceptionCode;
    char buf[256];
    std::snprintf(buf, sizeof(buf),
                  "[crash] SEH 0x%08lX (%s) at 0x%016llX",
                  static_cast<unsigned long>(code),
                  seh_code_name(code),
                  reinterpret_cast<unsigned long long>(
                      ep->ExceptionRecord->ExceptionAddress));
    log_line(buf);

    // For AV, the first parameter is the operation (0=read, 1=write, 8=DEP),
    // second is the offending address.
    if (code == EXCEPTION_ACCESS_VIOLATION &&
        ep->ExceptionRecord->NumberParameters >= 2) {
        const ULONG_PTR op   = ep->ExceptionRecord->ExceptionInformation[0];
        const ULONG_PTR addr = ep->ExceptionRecord->ExceptionInformation[1];
        const char* opname = (op == 0 ? "read" :
                              op == 1 ? "write" :
                              op == 8 ? "DEP"   : "?");
        std::snprintf(buf, sizeof(buf),
                      "[crash] AV: %s of 0x%016llX",
                      opname, static_cast<unsigned long long>(addr));
        log_line(buf);
    }

    dump_stack_from_context(ep->ContextRecord);
    vibe::log::close();    // flush
    return EXCEPTION_EXECUTE_HANDLER;   // process will die after we return
}

void terminate_handler() {
    log_line("[crash] std::terminate called");
    if (auto p = std::current_exception()) {
        try {
            std::rethrow_exception(p);
        } catch (const std::exception& e) {
            char buf[1024];
            std::snprintf(buf, sizeof(buf),
                          "[crash] terminate via std::exception: %s",
                          e.what() ? e.what() : "(null)");
            log_line(buf);
        } catch (...) {
            log_line("[crash] terminate via non-std exception");
        }
    } else {
        log_line("[crash] terminate without active exception");
    }
    // Stack at this point is the terminate site, not the throw site —
    // still useful as a coarse pointer.
    CONTEXT ctx{};
    RtlCaptureContext(&ctx);
    dump_stack_from_context(&ctx);
    vibe::log::close();
    std::abort();
}

// Every other thread's stack (the hang watchdog): each thread is stopped only while its registers are
// copied, then walked from the copy (a hung thread does not move meanwhile).
void dump_all_threads() {
    const DWORD self = GetCurrentThreadId(), pid = GetCurrentProcessId();
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snap == INVALID_HANDLE_VALUE) return;
    THREADENTRY32 te{};
    te.dwSize = sizeof(te);
    for (BOOL ok = Thread32First(snap, &te); ok; ok = Thread32Next(snap, &te)) {
        if (te.th32OwnerProcessID != pid || te.th32ThreadID == self) continue;
        HANDLE th = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_LIMITED_INFORMATION, FALSE, te.th32ThreadID);
        if (!th) continue;
        CONTEXT ctx{};
        ctx.ContextFlags = CONTEXT_FULL;
        bool got = false;
        if (SuspendThread(th) != DWORD(-1)) { got = GetThreadContext(th, &ctx) != 0; ResumeThread(th); }
        char name[128] = "";
        PWSTR wn = nullptr;
        if (SUCCEEDED(GetThreadDescription(th, &wn)) && wn) {
            WideCharToMultiByte(CP_UTF8, 0, wn, -1, name, sizeof(name), nullptr, nullptr);
            LocalFree(wn);
        }
        char buf[256];
        std::snprintf(buf, sizeof(buf), "[hang] thread %lu \"%s\"", static_cast<unsigned long>(te.th32ThreadID), name);
        log_line(buf);
        if (got) dump_stack_from_context(&ctx, 48, th);
        CloseHandle(th);
    }
    CloseHandle(snap);
}

#endif  // _WIN32

} // namespace

void hang_watchdog() {
#if defined(_WIN32)
    const char* e = std::getenv("VIBE_HANG_DUMP");      // VIBE_HANG_DUMP=<s>: a run still going after <s> seconds logs every thread's stack and ends
    const int secs = e ? std::atoi(e) : 0;
    if (secs <= 0) return;
    std::thread([secs] {
        Sleep(DWORD(secs) * 1000u);
        char buf[96];
        std::snprintf(buf, sizeof(buf), "[hang] still running after %d s: every thread's stack follows", secs);
        log_line(buf);
        dump_all_threads();
        vibe::log::close();
        TerminateProcess(GetCurrentProcess(), 7);
    }).detach();
#endif
}

void install() {
#if defined(_WIN32)
    bool expected = false;
    if (!g_installed.compare_exchange_strong(expected, true)) return;
    SetUnhandledExceptionFilter(seh_filter);
    std::set_terminate(terminate_handler);
    // (the exe's link stamp and image size: which build's PDB resolves a stack of this run - dumpbin /headers shows both)
    unsigned long stamp = 0, image = 0;
    if (const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(GetModuleHandleA(nullptr)); dos && dos->e_magic == IMAGE_DOS_SIGNATURE) {
        const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(reinterpret_cast<const char*>(dos) + dos->e_lfanew);
        stamp = nt->FileHeader.TimeDateStamp; image = nt->OptionalHeader.SizeOfImage;
    }
    vibe::log::infof("[crash] handler installed (SEH + set_terminate); exe stamp %08lX, image 0x%lX - a stack's frames are module+offset", stamp, image);
#endif
}

// ---- Start again (the video driver is coming back after it fell over) ----
namespace { std::atomic<const char*> g_again_why{nullptr}; }

void want_start_again(const char* why) { g_again_why.store(why); }

bool start_again() {
    const char* why = g_again_why.load();
    if (!why) return false;
#if defined(_WIN32)
    // VIBE_START_AGAIN=<n>: set by the game itself for the copy it starts - how many times in a row it has started again
    const char* e = std::getenv("VIBE_START_AGAIN");
    const int n = e ? std::atoi(e) : 0;
    static const int kWait[4] = { 4, 8, 15, 30 };
    if (n >= 4) {
        vibe::log::errorf("[start] %s - and four more starts did not help: giving up", why);
        return false;
    }
    vibe::log::warnf("[start] %s - the video driver may still be coming back: starting again in %d s (try %d of 4)", why, kWait[n], n + 1);
    Sleep(DWORD(kWait[n]) * 1000u);
    char num[8];
    std::snprintf(num, sizeof(num), "%d", n + 1);
    SetEnvironmentVariableA("VIBE_START_AGAIN", num);
    vibe::log::info("[start] starting again now");
    vibe::log::close();                    // (the new copy writes the same log file)
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    std::wstring cmd = GetCommandLineW();
    if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) return false;
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
#else
    return false;
#endif
}

} // namespace vibe::crash
