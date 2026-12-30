// A game that ends without passing the engine's shutdown (abort, a C++
// exception nobody caught, Ruby's exit!, a library calling _exit) used to
// leave nothing behind: no error report, and the launcher could not tell it
// from a normal quit. Every one of those ends in newlib's _exit (wrapped at
// link time; _exit frees newlib's state before sceKernelExitProcess, so the
// report has to be written before it), so the game session arms this guard and the RGSS thread disarms it once the game
// has really finished. An exit while armed writes an error report first and
// leaves the crash-rescue copy on the card for "Resume from crash".
#include "vita_exit_guard.h"
#include "vita_error_report.h"

#include <atomic>
#include <cstdio>
#include <cstring>
#include <exception>
#include <typeinfo>
#include <sys/stat.h>
#include <cxxabi.h>
#include <psp2/io/fcntl.h>
#include <psp2/io/stat.h>
#include <psp2/kernel/threadmgr.h>

extern "C" void __real__exit(int status);

namespace {
std::atomic<int> armed{0};
std::atomic<int> reporting{0};
char rescueBase[512];
char reason[1024];
std::terminate_handler previousTerminate;

void currentThread(char *name, size_t size) {
    SceKernelThreadInfo info;
    std::memset(&info, 0, sizeof(info));
    info.size = sizeof(info);
    if (sceKernelGetThreadInfo(sceKernelGetThreadId(), &info) >= 0)
        snprintf(name, size, "%s", info.name);
    else
        snprintf(name, size, "?");
}

void writeReport(int status) {
    if (!armed.load() || reporting.exchange(1))
        return;
    char thread[64];
    currentThread(thread, sizeof(thread));
    // Whatever the game or a library printed last is still in stderr's line
    // buffer; flush it into runtime.log next to our own line.
    std::fflush(stdout);
    std::fflush(stderr);
    std::fprintf(stderr, "Game process ended without the engine's shutdown (status %d, thread %s)%s%s\n",
                 status, thread, reason[0] ? ": " : "", reason);
    std::fflush(stderr);
    if (vitaErrorReportSavedThisSession())
        return; // A real error report is already there: keep it.
    vitaErrorReportBegin();
    vitaErrorReportFormat("Exception: UnexpectedExit\n\n");
    vitaErrorReportFormat("The game closed without an error message and without being asked to close.\n");
    vitaErrorReportFormat("Exit status: %d\nThread: %s\n", status, thread);
    if (reason[0])
        vitaErrorReportFormat("Cause: %s\n", reason);
    if (rescueBase[0]) {
        char json[560];
        struct stat st;
        snprintf(json, sizeof(json), "%s.json", rescueBase);
        vitaErrorReportFormat("\nCrash rescue: %s\n", stat(json, &st) == 0
            ? "a copy from the last map change or battle start is kept (Resume from crash)."
            : "no copy is on the card.");
    }
    vitaErrorReportSave();
}

[[noreturn]] void onTerminate() {
    // Name the exception before abort() takes the process down.
    if (std::exception_ptr current = std::current_exception()) {
        const std::type_info *type = abi::__cxa_current_exception_type();
        int demangled = -1;
        char *name = type ? abi::__cxa_demangle(type->name(), nullptr, nullptr, &demangled) : nullptr;
        const char *typeName = demangled == 0 && name ? name : (type ? type->name() : "?");
        try {
            std::rethrow_exception(current);
        } catch (const std::exception &e) {
            snprintf(reason, sizeof(reason), "uncaught C++ exception %s: %s", typeName, e.what());
        } catch (...) {
            snprintf(reason, sizeof(reason), "uncaught C++ exception %s", typeName);
        }
    } else {
        snprintf(reason, sizeof(reason), "std::terminate without an exception");
    }
    writeReport(134);
    if (previousTerminate)
        previousTerminate();
    std::abort();
}

/* Finding freezes: with ux0:/data/hardrpg/hang-dump.flag on the card, a game that has not drawn a
 * frame for HANG_SECONDS is crashed on purpose, so that the system writes a dump with the stack of
 * every thread. Without the file no thread is made. */
constexpr unsigned HANG_SECONDS = 20;
std::atomic<unsigned> frames{0};
std::atomic<int> watching{0};

int watchFrames(SceSize, void *) {
    unsigned last = 0, still = 0;
    for (;;) {
        sceKernelDelayThread(1000 * 1000);
        const unsigned now = frames.load(std::memory_order_relaxed);
        still = (now == last || !armed.load()) ? (armed.load() ? still + 1 : 0) : 0;
        last = now;
        if (now < 120 || still < HANG_SECONDS)
            continue;
        char text[96];
        const int n = snprintf(text, sizeof(text), "no frame for %u s after frame %u\n", still, now);
        const SceUID f = sceIoOpen("ux0:/data/hardrpg/hang.txt", SCE_O_WRONLY | SCE_O_CREAT | SCE_O_TRUNC, 0666);
        if (f >= 0) {
            sceIoWrite(f, text, n);
            sceIoClose(f);
        }
        *reinterpret_cast<volatile unsigned *>(4) = 0x48414E47; /* "HANG" */
    }
    return 0;
}

void watchStart() {
    SceIoStat st;
    if (watching.exchange(1) || sceIoGetstat("ux0:/data/hardrpg/hang-dump.flag", &st) < 0)
        return;
    const SceUID t = sceKernelCreateThread("hang watch", watchFrames, 64, 0x4000, 0, 0, nullptr);
    if (t >= 0)
        sceKernelStartThread(t, 0, nullptr);
}
} // namespace

extern "C" void vitaHangTick(void) { frames.fetch_add(1, std::memory_order_relaxed); }

extern "C" void __wrap__exit(int status) {
    writeReport(status);
    __real__exit(status);
}

void vitaExitGuardArm() {
    reason[0] = '\0';
    reporting.store(0);
    armed.store(1);
    std::terminate_handler old = std::set_terminate(onTerminate);
    if (old != onTerminate)
        previousTerminate = old;
    watchStart();
}

void vitaExitGuardDisarm() { armed.store(0); }

void vitaExitGuardSetRescueBase(const char *base) {
    snprintf(rescueBase, sizeof(rescueBase), "%s", base ? base : "");
}
