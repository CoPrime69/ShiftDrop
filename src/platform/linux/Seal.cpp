#include "platform/linux/Seal.h"

#include <cstddef>
#include <vector>

#include <linux/audit.h>
#include <linux/filter.h>
#include <linux/seccomp.h>
#include <sched.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>

// A build with a sanitizer needs calls and memory of its own: its worker runs unsealed, and says so.
#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
#define SHIFTDROP_SANITIZED 1
#else
#define SHIFTDROP_SANITIZED 0
#endif

namespace sd::platform
{
    namespace
    {
        // ---- Landlock (Linux 5.13) --------------------------------------------------------------------
        // Its numbers and its one struct, as the kernel's header has them: distributions' headers are often
        // older than their kernel.
        constexpr long kCreateRuleset = 444, kRestrictSelf = 446;
        struct Ruleset
        {
            uint64_t files, network, scoped;
        };

        bool ForbidNames()
        {
            const long version = syscall(kCreateRuleset, nullptr, 0, 1u /* LANDLOCK_CREATE_RULESET_VERSION */);
            if (version < 1)
                return false;   // not in this kernel, or turned off
            // Every right the version knows, with no rule that gives any back: of files (13 to begin with, then
            // moving between folders, truncating, a device's ioctl and reaching a Unix socket by name), and of
            // the network (TCP, then UDP). A newer kernel has more than this knows, which seccomp covers.
            Ruleset rules{};
            const int rights = version == 1 ? 13 : version == 2 ? 14 : version < 5 ? 15 : version < 9 ? 16 : 17;
            rules.files = (1ull << rights) - 1;
            size_t size = sizeof(uint64_t);
            if (version >= 4)
            {
                rules.network = version >= 10 ? 15 : 3;
                size = 2 * sizeof(uint64_t);
            }
            if (version >= 6)
            {
                rules.scoped = 3;   // abstract sockets and signals to processes outside
                size = sizeof(rules);
            }
            const long fd = syscall(kCreateRuleset, &rules, size, 0u);
            if (fd < 0)
                return false;
            const bool held = syscall(kRestrictSelf, static_cast<int>(fd), 0u) == 0;
            close(static_cast<int>(fd));
            return held;
        }

        // ---- seccomp ----------------------------------------------------------------------------------
#if defined(__x86_64__)
        constexpr uint32_t kMachine = AUDIT_ARCH_X86_64;
#elif defined(__aarch64__) && defined(__AARCH64EL__)
        constexpr uint32_t kMachine = AUDIT_ARCH_AARCH64;
#else
        constexpr uint32_t kMachine = 0;   // no list for this one: not sealed
#endif
        // All it takes to parse an open file and write to an open pipe: those two, memory, the clock,
        // random numbers, and ending. Nothing that opens, connects, starts or signals anything.
        constexpr int kAllowed[] = {
            SYS_read,   SYS_write,       SYS_readv,        SYS_writev,         SYS_lseek,       SYS_close,        SYS_fstat,       SYS_munmap,
            SYS_mremap, SYS_madvise,     SYS_brk,          SYS_futex,          SYS_sched_yield, SYS_getrandom,    SYS_getpid,      SYS_gettid,
            SYS_exit,   SYS_exit_group,  SYS_rt_sigreturn, SYS_rt_sigprocmask, SYS_gettimeofday, SYS_clock_gettime, SYS_clock_getres, SYS_restart_syscall,
        };

        bool ForbidSystemCalls()
        {
            if (kMachine == 0)
                return false;
            constexpr uint32_t kRefuse = SECCOMP_RET_ERRNO | 1;   // EPERM
            std::vector<sock_filter> program;
            const auto add = [&](uint16_t code, uint32_t k, uint8_t yes = 0, uint8_t no = 0) { program.push_back({ code, yes, no, k }); };
            add(BPF_LD | BPF_W | BPF_ABS, offsetof(seccomp_data, arch));
            add(BPF_JMP | BPF_JEQ | BPF_K, kMachine, 1, 0);
            add(BPF_RET | BPF_K, SECCOMP_RET_KILL_PROCESS);   // another machine's numbers (32-bit calls)
            add(BPF_LD | BPF_W | BPF_ABS, offsetof(seccomp_data, nr));
            for (const int call : kAllowed)
            {
                add(BPF_JMP | BPF_JEQ | BPF_K, static_cast<uint32_t>(call), 0, 1);
                add(BPF_RET | BPF_K, SECCOMP_RET_ALLOW);
            }
            // Memory, but none that can be run: there is nothing left to load.
            for (const int call : { SYS_mmap, SYS_mprotect })
            {
                add(BPF_JMP | BPF_JEQ | BPF_K, static_cast<uint32_t>(call), 0, 4);
                add(BPF_LD | BPF_W | BPF_ABS, offsetof(seccomp_data, args) + 2 * sizeof(uint64_t));   // the low half: both machines are little-endian
                add(BPF_JMP | BPF_JSET | BPF_K, PROT_EXEC, 0, 1);
                add(BPF_RET | BPF_K, kRefuse);
                add(BPF_RET | BPF_K, SECCOMP_RET_ALLOW);
            }
            add(BPF_RET | BPF_K, kRefuse);
            const sock_fprog filter{ static_cast<unsigned short>(program.size()), program.data() };
            return prctl(PR_SET_SECCOMP, SECCOMP_MODE_FILTER, &filter) == 0;
        }
    }

    unsigned SealThisProcess()
    {
        if (SHIFTDROP_SANITIZED || prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) != 0)
            return 0;
        unsigned held = 0;
        // Some distributions don't let a program make a user namespace: the other two are enough.
        if (unshare(CLONE_NEWUSER | CLONE_NEWNET) == 0)
            held |= kNetwork;
        if (ForbidNames())
            held |= kFiles;
        prctl(PR_SET_DUMPABLE, 0, 0, 0, 0);   // no other program of the user's reads its memory (a password)
        if (ForbidSystemCalls())
            held |= kSystemCalls;
        return held;
    }

    void LimitThisProcess(uint64_t memoryBytes, uint64_t cpuSeconds)
    {
        const auto limit = [](int what, uint64_t most) {
            const struct rlimit r{ static_cast<rlim_t>(most), static_cast<rlim_t>(most) };
            setrlimit(static_cast<__rlimit_resource_t>(what), &r);
        };
        limit(RLIMIT_CORE, 0);
        if (memoryBytes && !SHIFTDROP_SANITIZED)
            limit(RLIMIT_AS, memoryBytes);
        if (cpuSeconds)
            limit(RLIMIT_CPU, cpuSeconds);
    }
}
