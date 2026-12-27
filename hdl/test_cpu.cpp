#include "Vrv32ima.h"
extern "C" {
#include "core.h"
#include "cpu_state.h"
}
#include <array>
#include <cstdlib>
#include <iostream>
#include <sstream>
#include <random>
#include <string>
#include <vector>

namespace {
constexpr uint64_t base = RISCV_XLEN == 64 ? 0x180000000ULL : 0x80000000ULL;
constexpr uint32_t I(unsigned op, unsigned rd, unsigned f, unsigned a, unsigned imm)
{
    return ((imm & 4095) << 20) | (a << 15) | (f << 12) | (rd << 7) | op;
}

constexpr uint32_t R(unsigned rd, unsigned f, unsigned a, unsigned b, unsigned f7 = 0)
{
    return (f7 << 25) | (b << 20) | (a << 15) | (f << 12) | (rd << 7) | 0x33;
}

constexpr uint32_t S(unsigned f, unsigned a, unsigned b, unsigned imm)
{
    return ((imm & 0xfe0) << 20) | (b << 20) | (a << 15) | (f << 12)
           | ((imm & 31) << 7) | 0x23;
}

constexpr uint32_t A(unsigned op, unsigned rd, unsigned a, unsigned b)
{
    return (op << 27) | (b << 20) | (a << 15) | (2 << 12) | (rd << 7) | 0x2f;
}

struct Run {
    std::array<uint64_t, 32> registers{};
    uint64_t trap = UINT64_MAX, tval = 0;
    unsigned cycles = 0, raw = 0, ex = 0, wait = 0, writes = 0;
};

[[noreturn]] void mismatch(const std::string &name, unsigned cycle, const std::string &field,
                           uint64_t actual, uint64_t expected)
{
    std::cerr << name << " first difference at cycle " << cycle << " (" << field
              << "): RTL=0x" << std::hex << actual << " expected=0x" << expected << '\n';
    std::exit(EXIT_FAILURE);
}

Run run(const std::string &name, const std::vector<uint32_t> &program, bool compare = true,
        unsigned response_wait = 0)
{
    static unsigned sequence = 0;
    const unsigned id = ++sequence;
    const bool trace = std::getenv("HDL_TRACE") != nullptr;
    Vrv32ima rtl;
    INCore core;
    RISCVSIMCPUState cpu;
    std::array<uint8_t, 256> ram{}, reference_ram{};
    CoreSetup setup{};
    setup.program = program.data();
    setup.count = program.size();
    setup.data = reference_ram.data();
    setup.data_size = reference_ram.size();
    setup.base = setup.entry = base;
    in_core_init(&core, &cpu, &setup);

    rtl.clk = 0;
    rtl.reset = 1;
    rtl.eval();
    rtl.clk = 1;
    rtl.eval();
    rtl.clk = 0;
    rtl.reset = 0;

    unsigned waiting = 0;
    Run result;
    for (unsigned cycle = 1; cycle <= 5000; ++cycle) {
        std::ostringstream snapshot;
        std::string first;
        uint64_t got = 0, want = 0;
        const auto check = [&](const std::string &field, uint64_t actual, uint64_t expected) {
            if (trace && (field.rfind("RAM byte ", 0) != 0 || actual || expected))
                snapshot << '\t' << field << '\t' << std::hex << expected << '\t' << actual;
            if (actual != expected && first.empty()) {
                first = field;
                got = actual;
                want = expected;
            }
        };

        rtl.eval();
        const uint64_t index = (rtl.fetch_pc - base) / 4;
        rtl.imem_end = index == program.size();
        rtl.imem_fault = index >= program.size();
        rtl.imem_data = index < program.size() ? program[index] : 0;
        rtl.eval();

        const unsigned width = 1u << rtl.mem_size;
        const uint64_t addr = rtl.mem_addr;
        rtl.mem_fault = addr > ram.size() - width;
        rtl.mem_ready = waiting == response_wait;
        rtl.mem_rdata = 0;
        if (rtl.mem_valid && !rtl.mem_fault)
            for (unsigned i = 0; i < width; ++i)
                rtl.mem_rdata |= uint64_t(ram[addr + i]) << (8 * i);
        rtl.eval();

        const bool committed = rtl.commit_valid;
        const uint64_t commit_pc = rtl.commit_pc;
        const uint32_t commit_insn = rtl.commit_insn;
        const CPUStage old_wb = core.commit;
        result.raw += rtl.stall_raw;
        result.ex += rtl.stall_ex;
        result.wait += rtl.stall_mem;
        const bool raw_stall = rtl.stall_raw;
        const bool ex_stall = rtl.stall_ex;
        const bool mem_stall = rtl.stall_mem;
        const bool branch_flush = rtl.flush;
        const uint64_t old_retired = core.stats.retired;

        if (rtl.mem_valid && rtl.mem_ready) {
            bool wrote = false;
            if (!rtl.mem_fault) {
                for (unsigned lane = 0; lane < width; ++lane) {
                    if (rtl.mem_wstrb & (1u << lane)) {
                        ram[addr + lane] = uint8_t(rtl.mem_wdata >> (8 * lane));
                        wrote = true;
                    }
                }
            }
            result.writes += wrote;
            waiting = 0;
        } else if (rtl.mem_valid) {
            ++waiting;
        } else {
            waiting = 0;
        }

        if (trace) {
            std::cout << "TRACE," << compare << ',' << id << ',' << response_wait << ','
                      << cycle << ',' << raw_stall << ',' << mem_stall << ',' << ex_stall
                      << ',' << branch_flush << ',' << committed << ',' << result.writes
                      << ',' << rtl.retired << ",\"" << name << "\"\n";
        }
        rtl.clk = 1;
        rtl.eval();
        rtl.clk = 0;
        rtl.eval();
        result.cycles = cycle;

        if (compare) {
            in_core_run(&core, 1);
            check("IF next PC", rtl.fetch_pc, core.fetch_pc);
            check("retired", rtl.retired, core.stats.retired);
            check("commit valid", committed, core.stats.retired != old_retired);
            if (committed) {
                check("commit PC", commit_pc, old_wb.latch.pc);
                check("commit instruction", commit_insn, old_wb.latch.insn);
            }
            check("RAW stall", raw_stall, core.stalled);
            check("EX stall", ex_stall, core.execute_stalled);
            check("MEM stall", mem_stall, core.memory_stalled);
            check("branch flush", branch_flush, core.redirected);
            const CPUStage *stages[] = {&core.decode, &core.execute, &core.memory, &core.commit};
            const char *stage_names[] = {"ID", "EX", "MEM", "WB"};
            for (unsigned i = 0; i < 4; ++i) {
                const auto &stage = *stages[i];
                check(std::string(stage_names[i]) + " valid", (rtl.stage_valid >> i) & 1, stage.has_data);
                if (stage.has_data) {
#if RISCV_XLEN == 64
                    const uint64_t stage_pc = rtl.stage_pc[2*i] | (uint64_t(rtl.stage_pc[2*i+1]) << 32);
#else
                    const uint32_t stage_pc = rtl.stage_pc[i];
#endif
                    check(std::string(stage_names[i]) + " PC", stage_pc, stage.latch.pc);
                    check(std::string(stage_names[i]) + " instruction", rtl.stage_insn[i], stage.latch.insn);
                }
            }
            check("trap valid", rtl.trapped, cpu.trapped);
            if (rtl.trapped) {
                check("trap PC", rtl.trap_pc, cpu.trap_pc);
                check("trap cause", rtl.trap_cause, cpu.trap_cause);
                check("trap value", rtl.trap_value, cpu.trap_value);
            }
            for (unsigned i = 0; i < ram.size(); ++i)
                check("RAM byte " + std::to_string(i), ram[i], reference_ram[i]);
            check("done", rtl.done, in_core_finished(&core));
        }
        for (unsigned i = 0; i < 32; ++i) {
            rtl.debug_reg = i;
            rtl.eval();
            result.registers[i] = rtl.debug_value;
            if (compare) check("x" + std::to_string(i), rtl.debug_value, cpu.regs[i]);
        }

        if (compare && trace)
            std::cout << "PAIR\t" << id << '\t' << cycle << '\t' << name << snapshot.str() << '\n';
        if (!first.empty()) mismatch(name, cycle, first, got, want);
        if (rtl.done) {
            if (rtl.trapped) {
                result.trap = rtl.trap_cause;
                result.tval = rtl.trap_value;
            }
            return result;
        }
    }
    mismatch(name, 5000, "completion", 0, 1);
}

void expect(const std::string &name, uint64_t actual, uint64_t expected)
{
    if (actual != expected) mismatch(name, 0, "directed assertion", actual, expected);
}
} // namespace

int main(int argc, char **argv)
{
    if (argc == 2 && std::string(argv[1]) == "--wait-and-forward") {
        const std::vector<uint32_t> workload =
            {I(0x13, 1, 0, 0, 42), R(2, 0, 1, 1), S(2, 0, 2, 12),
             I(3, 3, 2, 0, 12), R(4, 0, 3, 1), R(5, 0, 4, 1, 1),
             R(6, 4, 5, 1, 1)};
        const Run r = run("latency sweep", workload, false, 2);
        expect("two-cycle response", r.cycles, 50);
        expect("forwarded add", r.registers[2], 84);
        expect("load use", r.registers[4], 126);
        expect("multiply", r.registers[5], 5292);
        expect("divide", r.registers[6], 126);
        expect("load dependency stalls", r.raw, 2);
        expect("two memory requests with two wait cycles each", r.wait, 4);
        expect("store accepted once", r.writes, 1);
        expect("blocking MUL and DIV stalls", r.ex, 33);
        const Run contention = run("WB store before MEM AMO on a single port",
            {I(0x13, 1, 0, 0, 7), S(2, 0, 1, 0), A(0, 2, 0, 1),
             I(3, 3, 2, 0, 0)}, false, 2);
        expect("AMO sees the older store", contention.registers[2], 7);
        expect("subsequent load sees AMO write", contention.registers[3], 14);
        expect("store and AMO each write once", contention.writes, 2);
        std::cout << "PASS forwarding, variable memory response and multi-cycle EX (" << r.cycles
                  << " cycles), plus single-port AMO arbitration\n";
        for (unsigned w : {0u, 1u, 3u, 4u, 8u}) {
            const Run sample = run("latency sweep", workload, false, w);
            expect("final quotient", sample.registers[6], 126);
            expect("one store", sample.writes, 1);
            expect("memory stalls", sample.wait, 2 * w);
            expect("total latency", sample.cycles, 46 + 2 * w);
        }
        std::cout << "PASS memory response sweep (0, 1, 2, 3, 4, 8)\n";
        return 0;
    }
    if (argc != 1) {
        std::cerr << "usage: Vrv32ima [--wait-and-forward]\n";
        return 2;
    }

    expect("N+4 cycles", run("independent", {I(0x13, 1, 0, 0, 5), I(0x13, 2, 0, 0, 9),
                                           I(0x13, 3, 0, 0, 11)}).cycles, 7);
    const Run branch = run("dependencies and taken branch",
        {I(0x13, 1, 0, 0, 5), R(2, 0, 1, 1), 0x00220463,
         I(0x13, 3, 0, 0, 7), 0x00000463, S(2, 0, 2, 0),
         I(0x13, 4, 0, 2, 7)});
    expect("squashed store", branch.writes, 0);
    expect("branch result", branch.registers[4], 17);

    run("load/store widths and signedness",
        {I(0x13, 1, 0, 0, -1), S(0, 0, 1, 3), S(1, 0, 1, 4),
         I(3, 2, 0, 0, 3), I(3, 3, 4, 0, 3), I(3, 4, 1, 0, 4),
         I(3, 5, 5, 0, 4), I(3, 6, 2, 0, 0), R(7, 0, 6, 6)});
    run("JAL and JALR links", {0x008000ef, I(0x13, 1, 0, 0, 99),
                              I(0x67, 2, 0, 1, 12), I(0x13, 2, 0, 0, 99)});
    for (const uint32_t fault : {0xffffffffu, 0x00100073u, 0x00000073u, I(3, 1, 2, 0, 1),
                                 I(3, 1, 2, 0, 256), S(2, 0, 0, 256), 0x0020006fu}) {
        const Run trapped = run("precise exception", {I(0x13, 1, 0, 0, 7), fault, S(2, 0, 1, 0)});
        expect("younger store suppressed", trapped.writes, 0);
    }

    std::vector<uint32_t> atomics = {I(0x13, 1, 0, 0, 4), I(0x13, 2, 0, 0, -5),
                                    A(2, 3, 1, 0), A(3, 4, 1, 2), A(3, 5, 1, 2),
                                    A(2, 6, 1, 0), S(0, 0, 0, 5), 0x0000000f, A(3, 7, 1, 2)};
    for (const auto op : {0, 1, 4, 8, 12, 16, 20, 24, 28}) atomics.push_back(A(op, 8, 1, 2));
    const Run atomic = run("all AMO operations and LR/SC", atomics);
    expect("successful SC", atomic.registers[4], 0);
    expect("failed SC", atomic.registers[5], 1);
    expect("overlapping byte store invalidates reservation", atomic.registers[7], 1);

    std::vector<uint32_t> random = {0x800000b7, I(0x13, 2, 0, 0, -1)};
    for (unsigned f = 0; f < 8; ++f) {
        random.push_back(R(3 + f, f, 1, 2, 1));
        random.push_back(R(3 + f, f, 1, 0, 1));
    }
    std::mt19937 gen(20261204);
    for (unsigned i = 0; i < 256; ++i) {
        const unsigned f = gen() % 8, a = gen() % 32, b = gen() % 32, rd = gen() % 32;
        random.push_back(R(rd, f, a, b, gen() % 2));
    }
    const Run random_result = run("fixed-seed RV32I/M", random);
    const Run load = run("WB bypass to both operands",
        {I(0x13, 1, 0, 0, 7), S(2, 0, 1, 0), I(3, 2, 2, 0, 0), R(3, 0, 2, 2)});
    expect("load-use stall", load.raw, 1);
    expect("loaded twice", load.registers[3], 14);
    const Run shadow = run("EX shadows older load",
        {I(3, 1, 2, 0, 0), I(0x13, 1, 0, 0, 9), R(2, 0, 1, 1)});
    expect("youngest writer", shadow.registers[2], 18);
    expect("no false stall", shadow.raw, 0);
#if RISCV_XLEN == 64
    const Run wide = run("SD LD LW LWU and high shifts", {
        I(0x13, 1, 0, 0, -1), S(3, 0, 1, 8), I(3, 2, 3, 0, 8),
        I(3, 3, 2, 0, 8), I(3, 4, 6, 0, 8), I(0x13, 5, 1, 1, 63),
        I(0x13, 6, 5, 5, 63), I(0x13, 7, 5, 5, 0x43f)});
    expect("LD", wide.registers[2], UINT64_MAX);
    expect("LW", wide.registers[3], UINT64_MAX);
    expect("LWU", wide.registers[4], UINT32_MAX);
    expect("SLLI", wide.registers[5], uint64_t(1) << 63);
    expect("SRLI", wide.registers[6], 1);
    expect("SRAI", wide.registers[7], UINT64_MAX);

    std::vector<uint32_t> words = {I(0x13, 1, 0, 0, -1), I(0x1b, 2, 1, 1, 31),
        I(0x1b, 3, 5, 2, 31), I(0x1b, 4, 5, 2, 0x41f), I(0x1b, 5, 0, 2, -1)};
    for (unsigned f : {0, 1, 5}) words.push_back(R(6, f, 2, 3) | 8);
    for (unsigned f : {0, 5}) words.push_back(R(7, f, 2, 3, 32) | 8);
    for (unsigned f : {0, 4, 5, 6, 7})
        for (unsigned b : {0, 1, 5}) words.push_back(R(8 + f, f, 2, b, 1) | 8);
    const Run w = run("RV64 word operations", words);
    expect("SLLIW", w.registers[2], 0xffffffff80000000ULL);
    expect("SRLIW", w.registers[3], 1);
    expect("SRAIW", w.registers[4], UINT64_MAX);
    expect("ADDIW overflow", w.registers[5], 0x7fffffff);

    const auto D = [](unsigned op, unsigned rd, unsigned rs) { return A(op, rd, 0, rs) | 0x1000; };
    std::vector<uint32_t> doubles = {I(0x13, 1, 0, 0, -1), D(2, 2, 0), D(3, 3, 1),
        D(2, 4, 0), S(0, 0, 0, 7), 0x0000000f, D(3, 5, 1)};
    for (unsigned op : {0, 1, 4, 8, 12, 16, 20, 24, 28}) doubles.push_back(D(op, 6, 1));
    const Run atom = run("LR.D SC.D and all AMO.D", doubles);
    expect("SC.D success", atom.registers[3], 0);
    expect("LR.D full width", atom.registers[4], UINT64_MAX);
    expect("byte 7 invalidates LR.D", atom.registers[5], 1);
    const Run high = run("high address fault", {I(0x13, 1, 0, 0, 1),
        I(0x13, 1, 1, 1, 32), S(3, 1, 1, 0)});
    expect("no address truncation", high.writes, 0);
    expect("store access fault", high.trap, 7);
    expect("full fault address", high.tval, 1ULL << 32);
    expect("LD misaligned", run("unaligned LD", {I(3, 1, 3, 0, 4)}).trap, 4);
    expect("SD misaligned", run("unaligned SD", {S(3, 0, 0, 4)}).trap, 6);
    const Run pc = run("high PC AUIPC", {0x00000097});
    expect("high PC", pc.registers[1], base);
#endif
    std::cout << "PASS cycle-by-cycle C/RTL comparisons, including " << random.size()
              << " RV" << RISCV_XLEN << "I/M instructions over " << random_result.cycles << " cycles\n";
}
