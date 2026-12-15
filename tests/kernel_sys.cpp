// No game data: the extra EE kernel system calls (Copy, OSD config 2, iDeleteSema, GetEntryAddress,
// TLB/memory-mode stubs) and enabling/disabling installed interrupt handlers.
#include "hw.hpp"
#include "kernel.hpp"
#include "ps2/cpu.hpp"
#include "ps2/generated.hpp"
#include "ps2/memory.hpp"
#include "ps2/system.hpp"

#include <cstdio>
#include <cstring>
#include <string>

namespace {
namespace hw = ps2::hw;

int failed = 0;
void check(bool ok, const char *message) {
    if (!ok) { ++failed; std::fprintf(stdout, "FAIL: %s\n", message); }
}

constexpr std::uint32_t kCaller = 0x00100000u;
constexpr std::uint32_t kEie = 0x10000u, kIe = 0x1u;

std::int64_t syscall_with(std::uint32_t n, std::uint32_t a0 = 0, std::uint32_t a1 = 0, std::uint32_t a2 = 0, std::uint32_t a3 = 0) {
    ps2::Cpu &c = ps2::g_cpu;
    c.r[3].sd[0] = n;
    c.r[4].sd[0] = a0;
    c.r[5].sd[0] = a1;
    c.r[6].sd[0] = a2;
    c.r[7].sd[0] = a3;
    c.pc = kCaller + 4;
    ps2::syscall(c, kCaller);
    return c.r[2].sd[0];
}

void take(std::int32_t answer) {
    ps2::Cpu &c = ps2::g_cpu;
    c.r[2].sd[0] = answer;
    c.pc = kCaller + 4;
    ps2::kernel::service(c);
    c.pc &= ~ps2::kUnwind;
}
}

int main() {
    if (!std::freopen("kernel_sys_test.log", "wb", stderr)) { std::printf("cannot redirect stderr\n"); return 1; }
    ps2::Cpu &c = ps2::g_cpu;
    hw::reset();
    ps2::kernel::reset();
    c.cop0[12] = kEie | kIe;

    // Copy (0x5A): bytes through a KSeg0 mirror into plain memory.
    for (int i = 0; i < 16; ++i) ps2::st8(0x00100000u + static_cast<std::uint32_t>(i), static_cast<std::uint8_t>(0xA0 + i));
    check(syscall_with(0x5A, 0x80101000u, 0x00100000u, 16) == 0, "Copy returns 0");
    bool copied = true;
    for (int i = 0; i < 16; ++i)
        if (ps2::ld8(0x00101000u + static_cast<std::uint32_t>(i)) != static_cast<std::uint8_t>(0xA0 + i)) copied = false;
    check(copied, "Copy(0x5A) copies bytes through a KSeg0 mirror");

    // OSD config 2 (0x6E Set, 0x6F Get): size and offset, bounded to the 128-byte buffer.
    const std::uint32_t src = 0x00120000u, dst = 0x00120010u;
    for (int i = 0; i < 4; ++i) ps2::st8(src + static_cast<std::uint32_t>(i), static_cast<std::uint8_t>(0x10 + i));
    check(syscall_with(0x6E, src, 4, 0) == 0, "SetOsdConfigParam2 returns 0");
    for (int i = 0; i < 4; ++i) ps2::st8(dst + static_cast<std::uint32_t>(i), 0xEE);
    check(syscall_with(0x6F, dst, 2, 2) == 0, "GetOsdConfigParam2 returns 0");
    check(ps2::ld8(dst) == 0x12 && ps2::ld8(dst + 1) == 0x13 && ps2::ld8(dst + 2) == 0xEE,
          "GetOsdConfigParam2 copies size bytes at offset");
    check(syscall_with(0x6E, src, 4, 126) == 0, "SetOsdConfigParam2 near the end is accepted");
    for (int i = 0; i < 4; ++i) ps2::st8(dst + static_cast<std::uint32_t>(i), 0xDD);
    check(syscall_with(0x6F, dst, 4, 126) == 0, "GetOsdConfigParam2 near the end is accepted");
    check(ps2::ld8(dst) == 0x10 && ps2::ld8(dst + 1) == 0x11 && ps2::ld8(dst + 2) == 0xDD && ps2::ld8(dst + 3) == 0xDD,
          "OSD config 2 copy stops at its 128-byte buffer");

    // DeleteSema through its interrupt variant -0x49.
    const std::uint32_t para = 0x00110000u;
    ps2::st32(para + 0, 1);  // count
    ps2::st32(para + 4, 4);  // max_count
    ps2::st32(para + 8, 1);  // init_count
    ps2::st32(para + 12, 0);
    ps2::st32(para + 16, 0);
    ps2::st32(para + 20, 0);
    const int sid = static_cast<int>(syscall_with(0x40, para));
    check(sid >= 0, "CreateSema returns an id");
    check(syscall_with(0x45, static_cast<std::uint32_t>(sid)) == sid, "PollSema takes the initial count");
    check(syscall_with(0x45, static_cast<std::uint32_t>(sid)) < 0, "PollSema with an empty semaphore fails");
    check(syscall_with(static_cast<std::uint32_t>(-0x49), static_cast<std::uint32_t>(sid)) == sid, "iDeleteSema (-0x49) deletes the semaphore");
    check(syscall_with(0x45, static_cast<std::uint32_t>(sid)) < 0, "PollSema after iDeleteSema fails");

    // TLB / memory-mode / reset stubs.
    check(syscall_with(0x82) == 0, "InitTLB returns 0");
    check(syscall_with(0x85, 0) == 0, "SetMemoryMode returns 0");
    check(syscall_with(0x86) == 1, "GetMemoryMode reports the 32 MiB mode");
    check(syscall_with(0x01, 0x7F) == 0, "ResetEE returns 0");

    // FindAddress (0x83): exact match and KSeg0 alias match.
    ps2::st32(0x00130004u, 0x12345678u);
    ps2::st32(0x00130008u, 0x00123456u);
    check(syscall_with(0x83, 0x00130000u, 0x00130020u, 0x12345678u) == 0x00130004u, "FindAddress finds an exact word");
    check(syscall_with(0x83, 0x00130000u, 0x00130020u, 0x80123456u) == 0x00130008u, "FindAddress matches a KSeg0 alias");
    check(syscall_with(0x83, 0x00130000u, 0x00130020u, 0x0BADF00Du) == 0, "FindAddress returns 0 when the word is absent");

    // Enable/DisableIntcHandler: a disabled handler is skipped by the interrupt chain and can be enabled again.
    ps2::kernel::reset();
    hw::reset();
    c.cop0[12] = kEie | kIe;
    ps2::kernel::g_trace_irq = true;
    const int id = static_cast<int>(syscall_with(0x10, 2, ps2::kHandlerReturn, 0xFFFFFFFFu, 0));
    check(id > 0, "AddIntcHandler returns a handler id");
    syscall_with(0x14, 2);  // EnableIntc(2)
    hw::intc_raise(2);
    take(0);
    std::string report = ps2::kernel::interrupt_report("> ");
    check(report.find("ran 1 times") != std::string::npos, "the INTC handler ran once");
    check(syscall_with(0x5D, 2, static_cast<std::uint32_t>(id)) == 0, "DisableIntcHandler(cause, id) returns 0");
    hw::intc_raise(2);
    take(0);
    report = ps2::kernel::interrupt_report("> ");
    check(report.find("ran 1 times") != std::string::npos && report.find("ran 2 times") == std::string::npos,
          "a disabled INTC handler does not run");
    check(syscall_with(0x5C, 2, static_cast<std::uint32_t>(id)) == 0, "EnableIntcHandler(cause, id) returns 0");
    hw::intc_raise(2);
    take(0);
    report = ps2::kernel::interrupt_report("> ");
    check(report.find("ran 2 times") != std::string::npos, "a re-enabled INTC handler runs again");
    check(syscall_with(0x5D, static_cast<std::uint32_t>(id), 0) == 0, "DisableIntcHandler(id) also finds the handler");
    hw::intc_raise(2);
    take(0);
    report = ps2::kernel::interrupt_report("> ");
    check(report.find("ran 2 times") != std::string::npos && report.find("ran 3 times") == std::string::npos,
          "disabling with the id in a0 also works");
    check(syscall_with(0x5C, static_cast<std::uint32_t>(id), 0) == 0, "EnableIntcHandler(id) also finds the handler");

    // DMAC handler disabling, including the interrupt variant -0x5F (fresh kernel so the report only has this handler).
    ps2::kernel::reset();
    hw::reset();
    c.cop0[12] = kEie | kIe;
    const int did = static_cast<int>(syscall_with(0x12, 5, ps2::kHandlerReturn, 0xFFFFFFFFu, 0));
    syscall_with(0x16, 5);  // EnableDmac(5)
    hw::dmac_raise(5);
    take(0);
    report = ps2::kernel::interrupt_report("> ");
    check(report.find("DMAC 5 (SIF0)") != std::string::npos && report.find("ran 1 times") != std::string::npos, "the DMAC handler ran once");
    syscall_with(static_cast<std::uint32_t>(-0x5F), 5, static_cast<std::uint32_t>(did));
    hw::dmac_raise(5);
    take(0);
    report = ps2::kernel::interrupt_report("> ");
    check(report.find("DMAC 5 (SIF0)") != std::string::npos && report.find("ran 1 times") != std::string::npos &&
              report.find("ran 2 times") == std::string::npos,
          "iDisableDmacHandler (-0x5F) skips the handler");
    syscall_with(static_cast<std::uint32_t>(-0x5E), 5, static_cast<std::uint32_t>(did));  // iEnableDmacHandler

    // GetEntryAddress reads the handler table SetSyscall writes.
    check(syscall_with(0x5B, 0x55) == 0, "GetEntryAddress of an unset entry is 0");
    check(syscall_with(0x74, 0x55, 0x00123456u) == 0, "SetSyscall accepts an entry");
    check(syscall_with(0x5B, 0x55) == 0x00123456u, "GetEntryAddress returns the handler SetSyscall installed");

    std::printf("kernel sys: %d failed\n", failed);
    return failed ? 1 : 0;
}
