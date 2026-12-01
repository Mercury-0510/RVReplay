#include "test_util.h"
#include "system/machine.h"
#include "core/csr.h"
#include "core/cpu_state.h"
#include "system/memory.h"

#if RISCV_XLEN == 64
static SimMemory memory;
static SimMachine machine;
static const uint64_t HIGH_BASE = UINT64_C(0x1234567800000000);

static uint32_t atomic(unsigned op, unsigned rd, unsigned width)
{
    return (amo(op, rd, 1, op == 2 ? 0 : 2, 3) & ~(7u << 12)) | width << 12;
}

static void setup(const uint32_t *program, size_t count)
{
    sim_memory_end(&memory);
    CHECK(sim_memory_init(&memory, HIGH_BASE, 4096) == 0);
    SimBus bus = sim_memory_bus(&memory);
    for (size_t i = 0; i < count; i++)
        CHECK(bus.write(bus.opaque, HIGH_BASE + i * 4, 4, program[i]) == 0);
    sim_machine_init(&machine, &memory, &(SimMachineSetup){
        .base = HIGH_BASE, .entry = HIGH_BASE, .count = count});
    machine.cpu.regs[1] = HIGH_BASE + 256;
    machine.cpu.regs[2] = UINT64_C(0x89abcdef87654321);
}

static uint64_t read_data(unsigned width)
{
    uint64_t value;
    SimBus bus = sim_memory_bus(&memory);
    CHECK(bus.read(bus.opaque, HIGH_BASE + 256, width, &value) == 0);
    return value;
}

static void test_load_store(void)
{
    uint32_t program[] = {store(3,2,1,0), imm(3,3,3,1,0), imm(3,4,2,1,0),
                          imm(3,5,6,1,0), jal(6,8), 0xffffffff, imm(0x13,7,0,6,0)};
    setup(program, sizeof(program)/sizeof(program[0]));
    CHECK(sim_machine_run(&machine, 200) == SIM_MACHINE_COMPLETE);
    CHECK(machine.cpu.regs[3] == UINT64_C(0x89abcdef87654321));
    CHECK(machine.cpu.regs[4] == UINT64_C(0xffffffff87654321));
    CHECK(machine.cpu.regs[5] == UINT64_C(0x87654321));
    CHECK(machine.cpu.regs[6] == HIGH_BASE + 20 && machine.cpu.regs[7] == HIGH_BASE + 20);
    CHECK(read_data(8) == machine.cpu.regs[2]);
}

static void test_amo(void)
{
    const unsigned ops[] = {0,1,4,8,12,16,20,24,28};
    const uint64_t expected[] = {UINT64_C(0x8000000000000003), 3,
        UINT64_C(0x8000000000000003), UINT64_C(0x8000000000000003), 0,
        UINT64_C(0x8000000000000000), 3, 3, UINT64_C(0x8000000000000000)};
    for (unsigned i = 0; i < sizeof(ops)/sizeof(ops[0]); i++) {
        uint32_t program[] = {atomic(ops[i],3,3)};
        setup(program,1);
        SimBus bus = sim_memory_bus(&memory);
        CHECK(bus.write(bus.opaque, HIGH_BASE+256, 8, UINT64_C(0x8000000000000000)) == 0);
        machine.cpu.regs[2] = 3;
        CHECK(sim_machine_run(&machine,200) == SIM_MACHINE_COMPLETE);
        CHECK(machine.cpu.regs[3] == UINT64_C(0x8000000000000000));
        CHECK(read_data(8) == expected[i]);
    }
    uint32_t word = atomic(1,3,2);
    setup(&word,1);
    SimBus bus = sim_memory_bus(&memory);
    CHECK(bus.write(bus.opaque, HIGH_BASE+256, 8, UINT64_C(0x1122334480000000)) == 0);
    CHECK(sim_machine_run(&machine,200) == SIM_MACHINE_COMPLETE);
    CHECK(machine.cpu.regs[3] == UINT64_C(0xffffffff80000000));
    CHECK(read_data(8) == UINT64_C(0x1122334487654321));
}

static void test_lr_sc(void)
{
    for (unsigned invalidate = 0; invalidate < 3; invalidate++) {
        uint32_t program[] = {atomic(2,3,3),
            invalidate == 1 ? store(0,2,1,7) : imm(0x13,0,0,0,0),
            atomic(3,4,invalidate == 2 ? 2 : 3), atomic(3,5,3)};
        setup(program,4);
        CHECK(sim_machine_run(&machine,200) == SIM_MACHINE_COMPLETE);
        CHECK(machine.cpu.regs[3] == 0);
        CHECK(machine.cpu.regs[4] == (invalidate ? 1u : 0u));
        CHECK(machine.cpu.regs[5] == 1 && !machine.cpu.reservation_valid);
        CHECK(read_data(8) == (invalidate == 0 ? UINT64_C(0x89abcdef87654321)
                            : invalidate == 1 ? UINT64_C(0x2100000000000000) : 0));
    }
}

static void test_faults(void)
{
    uint32_t program[] = {store(3,2,1,4), atomic(1,3,3)};
    setup(program,2);
    CHECK(sim_machine_run(&machine,200) == SIM_MACHINE_TRAP);
    CHECK(machine.cpu.trap_value == HIGH_BASE + 260 && machine.cpu.trap_cause == 6);
    CHECK(read_data(8) == 0 && machine.cpu.regs[3] == 0);
    uint32_t instruction = atomic(0,3,3);
    setup(&instruction,1);
    machine.cpu.regs[1] = SIM_UART_BASE;
    CHECK(sim_machine_run(&machine,200) == SIM_MACHINE_TRAP);
    CHECK(machine.cpu.trap_cause == 7 && !memory.device_reads && !memory.device_writes);
}

static void test_rv64_system(void)
{
    test_load_store(); test_amo(); test_lr_sc(); test_faults();
    sim_memory_end(&memory);
    puts("RV64 system: high addresses, LD/SD/LWU, bus AMOs and reservations passed");
}

#endif

static void test_machine(void)
{
    SimMemory memory;
    CHECK(sim_memory_init(&memory, BASE, 4096) == 0);
    SimBus bus = sim_memory_bus(&memory);
    CHECK(bus.write(bus.opaque, BASE, 4, jal(0, 0)) == 0);
    SimMachine machine;
    SimMachineSetup setup = {.base = BASE, .entry = BASE, .count = 1};
    sim_machine_init(&machine, &memory, &setup);
    CHECK(sim_machine_run(&machine, 0) == SIM_MACHINE_TIMEOUT);
    CHECK(machine.cpu.clock == 0 && memory.timer.mtime == 0);
    CHECK(sim_machine_run(&machine, 199) == SIM_MACHINE_TIMEOUT);
    CHECK(machine.cpu.clock == 199 && memory.timer.mtime == 1);
    CHECK(memory.timer.remainder == 99);
    sim_machine_step(&machine);
    CHECK(machine.cpu.clock == 200 && memory.timer.mtime == 2);

    memory.timer.mtimecmp = 2;
    machine.cpu.csr[CSR_MIE] = MIP_MTIP;
    machine.cpu.csr[CSR_MSTATUS] = MSTATUS_MIE;
    CHECK(sim_machine_run(&machine, 100) == SIM_MACHINE_TRAP);
    CHECK(machine.cpu.trap_cause == (RV_SIGN | 7));
    uint64_t clock = machine.cpu.clock;
    SimTimer timer = memory.timer;
    sim_machine_step(&machine);
    CHECK(sim_machine_run(&machine, 100) == SIM_MACHINE_TRAP);
    CHECK(machine.cpu.clock == clock && memory.timer.mtime == timer.mtime &&
          memory.timer.remainder == timer.remainder);

    setup.config = (CoreConfig){.stop_pc = BASE, .stop_pc_valid = 1};
    sim_machine_init(&machine, &memory, &setup);
    CHECK(sim_machine_run(&machine, 100) == SIM_MACHINE_COMPLETE);
    CHECK(machine.core.stats.retired == 1);
    clock = machine.cpu.clock;
    timer = memory.timer;
    CHECK(sim_machine_run(&machine, 100) == SIM_MACHINE_COMPLETE);
    CHECK(machine.cpu.clock == clock && memory.timer.mtime == timer.mtime &&
          memory.timer.remainder == timer.remainder);
    sim_memory_end(&memory);
    puts("Machine: device time, interrupt wiring, run results and stop behavior passed");
}

static uint64_t pending(void *opaque)
{
    return sim_timer_pending(&((SimMemory *)opaque)->timer) ? MIP_MTIP : 0;
}

static void test_interrupts(void)
{
    SimMemory memory;
    CHECK(sim_memory_init(&memory, BASE, 4096) == 0);
    SimBus bus = sim_memory_bus(&memory);
    const uint32_t program[] = {
        imm(0x13, 1, 0, 1, 1),
        jal(0, -4),
        csr(CSR_F3_RS, 2, 0, CSR_MCAUSE),
        csr(CSR_F3_RS, 3, 0, CSR_MEPC),
        csr(CSR_F3_RS, 4, 0, CSR_MSTATUS),
        store(2, 11, 10, 0),
        0x30200073,
    };
    for (unsigned i = 0; i < sizeof(program) / sizeof(program[0]); ++i)
        CHECK(bus.write(bus.opaque, BASE + i * 4, 4, program[i]) == 0);
    RISCVSIMCPUState cpu;
    INCore core;
    in_core_init(&core, &cpu, &(CoreSetup){.base = BASE, .entry = BASE,
        .count = sizeof(program) / sizeof(program[0]), .bus = bus, .interrupt_pending = pending});
    cpu.csr[CSR_MTVEC] = BASE + 8;
    cpu.csr[CSR_MIE] = MIP_MTIP;
    cpu.regs[10] = SIM_MTIMECMP;
    cpu.regs[11] = 1000;
    memory.timer.mtimecmp = 1;
    sim_timer_advance(&memory.timer, 100);

    in_core_run(&core, 25);
    CHECK(cpu.regs[1] > 0 && cpu.regs[2] == 0);
    CHECK(csr_interrupt_pending(&cpu) & MIP_MTIP);
    csr_store(&cpu, CSR_MIP, 0);
    CHECK(csr_interrupt_pending(&cpu) & MIP_MTIP);
    cpu.csr[CSR_MSTATUS] = MSTATUS_MIE;
    cpu.csr[CSR_MIE] = 0;
    in_core_run(&core, 10);
    CHECK(cpu.csr[CSR_MCAUSE] == 0);
    cpu.csr[CSR_MIE] = MIP_MTIP;
    unsigned waited = 0;
    while (cpu.csr[CSR_MCAUSE] == 0 && waited++ < 100)
        in_core_run(&core, 1);
    CHECK(cpu.csr[CSR_MCAUSE] == (RV_SIGN | 7));

    uint32_t resume = BASE + (core.stats.retired % 2 ? 4 : 0);
    CHECK(cpu.csr[CSR_MEPC] == resume);
    CHECK(cpu.regs[1] == (core.stats.retired + 1) / 2);
    CHECK(!core.decode.has_data && !core.execute.has_data &&
          !core.memory.has_data && !core.commit.has_data);
    in_core_run(&core, 100);
    CHECK(!cpu.trapped);
    CHECK(cpu.regs[2] == (RV_SIGN | 7));
    CHECK(cpu.regs[3] == resume);
    CHECK(cpu.regs[4] == (MSTATUS_MPP | MSTATUS_MPIE));
    CHECK(cpu.csr[CSR_MTVAL] == 0 && cpu.priv == PRIV_M);
    CHECK(cpu.csr[CSR_MSTATUS] & MSTATUS_MIE);
    CHECK(!(csr_interrupt_pending(&cpu) & MIP_MTIP));
    CHECK(memory.timer.mtimecmp == 1000 && cpu.regs[1] > 1);
    CHECK(core.stats.retired == cpu.instret);
    sim_memory_end(&memory);
    puts("Machine timer interrupt: masking, branch resume, rearm and MRET passed");
}

int main(void)
{
#if RISCV_XLEN == 64
    test_rv64_system();
#endif
    test_machine(); test_interrupts();
    return 0;
}
