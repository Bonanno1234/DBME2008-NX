#include "cpu.h"
#include "hle_runtime.h"
#include "switch_overlay.h"
#include "bgm_player.h"
#include <cstdio>
#ifndef __SWITCH__
#include <signal.h>
#include <execinfo.h>
#include <unistd.h>
static void segv_handler(int sig) {
    void* bt[32];
    int n = backtrace(bt, 32);
    fprintf(stderr, "\n=== CRASH SIGNAL %d ===\n", sig);
    backtrace_symbols_fd(bt, n, STDERR_FILENO);
    _exit(128 + sig);
}
#endif

#include <cstdlib>
#include <cstring>
#include <string>
#include <unistd.h>

#ifdef __SWITCH__
#include <switch.h>
#endif

static std::string derive_base_dir(int argc, char** argv) {
    if (argc > 0 && argv[0] && argv[0][0]) {
        std::string p(argv[0]);
        size_t sl = p.find_last_of("/\\");
        if (sl != std::string::npos) return p.substr(0, sl);
    }
#ifdef __SWITCH__
    return "sdmc:/switch/DBME2008-NX";
#else
    return ".";
#endif
}

int main(int argc, char** argv) {
#ifndef __SWITCH__
    signal(SIGSEGV, segv_handler);
    signal(SIGABRT, segv_handler);
#endif

#ifdef __SWITCH__
    romfsInit();
#endif
    std::string base_dir = derive_base_dir(argc, argv);
    chdir(base_dir.c_str());

    CPU cpu;
    if (!hle_init(cpu, base_dir)) {
        hle_shutdown();
#ifdef __SWITCH__
        romfsExit();
#endif
        return 1;
    }

    // Call PE entry point (0x00494A80)
    cpu.push32(0xDEAD0000u);
    dispatch_call(cpu, 0x00494A80u);

    hle_shutdown();
#ifdef __SWITCH__
    romfsExit();
#endif
    return 0;
}
