#include "test_util.h"
#include "core/csr.h"
#include "core/core_internal.h"
#include "system/machine.h"

static SimMemory memory;
static SimMachine machine;
static unsigned cases;

static uint64_t read_bus(uint64_t address, unsigned width)
{
    SimBus bus = sim_memory_bus(&memory);
    uint64_t value;
    CHECK(bus.read(bus.opaque, address, width, &value) == 0);
    return value;
}

static void write_bus(uint64_t address, unsigned width, uint64_t value)
{
    SimBus bus = sim_memory_bus(&memory);
    CHECK(bus.write(bus.opaque, address, width, value) == 0);
}

static void reset(void)
{
    sim_memory_end(&memory);
    CHECK(sim_memory_init(&memory, BASE, 8192) == 0);
    sim_machine_init(&machine, &memory, &(SimMachineSetup){
        .base = BASE, .entry = BASE, .config = {.unrestricted_fetch = 1}});
    csr_store(&machine.cpu, CSR_PMPADDR0, PMPADDR_MASK);
    csr_store(&machine.cpu, CSR_PMPCFG0, 15);
    write_bus(BASE, 4, jal(0, 0));
    cases++;
}

static void enable_source(unsigned source, unsigned context, unsigned priority)
{
    write_bus(SIM_PLIC_BASE + source * 4, 4, priority);
    write_bus(SIM_PLIC_ENABLE(context), 4,
              read_bus(SIM_PLIC_ENABLE(context), 4) | (UINT32_C(1) << source));
}

static void test_plic(void)
{
    reset();
    SimBus bus = sim_memory_bus(&memory);
    CHECK(bus.probe(bus.opaque, SIM_PLIC_CLAIM(1), 4, 0) == 0);
    CHECK(bus.probe(bus.opaque, SIM_PLIC_CLAIM(1), 8, 0) != 0);
    CHECK(bus.probe(bus.opaque, SIM_PLIC_CLAIM(1) + 1, 4, 0) != 0);
    CHECK(bus.probe(bus.opaque, SIM_PLIC_CLAIM(1), 4, 2) != 0);
    CHECK(bus.probe(bus.opaque, SIM_PLIC_CLAIM(1), 4, 3) != 0);
    CHECK(bus.probe(bus.opaque, SIM_PLIC_BASE + 0x1004, 4, 0) != 0);
    CHECK(sim_memory_init(&(SimMemory){0}, SIM_PLIC_BASE, 4096) != 0);
    write_bus(SIM_PLIC_BASE, 4, 7);
    CHECK(read_bus(SIM_PLIC_BASE, 4) == 0);
    write_bus(SIM_PLIC_ENABLE(0), 4, 1);
    CHECK(read_bus(SIM_PLIC_ENABLE(0), 4) == 0);
    CHECK(read_bus(SIM_PLIC_CLAIM(0), 4) == 0);

    enable_source(1, 1, 1);
    enable_source(10, 1, 1);
    sim_plic_set_level(&memory.plic, 10, 1);
    sim_plic_set_level(&memory.plic, 1, 1);
    CHECK(sim_plic_pending(&memory.plic, 1) && !sim_plic_pending(&memory.plic, 0));
    uint32_t pending = memory.plic.pending;
    CHECK(bus.probe(bus.opaque, SIM_PLIC_CLAIM(1), 4, 0) == 0);
    CHECK(memory.plic.pending == pending); /* Probe cannot claim. */
    write_bus(SIM_PLIC_BASE + 0x1000, 4, 0);
    CHECK(read_bus(SIM_PLIC_BASE + 0x1000, 4) == pending);
    write_bus(SIM_PLIC_THRESHOLD(1), 4, 1);
    CHECK(!sim_plic_pending(&memory.plic, 1));
    CHECK(read_bus(SIM_PLIC_CLAIM(1), 4) == 1); /* Tie break; threshold does not mask claim. */
    sim_plic_set_level(&memory.plic, 1, 1);
    CHECK(!(memory.plic.pending & 2)); /* No second request while in service. */
    write_bus(SIM_PLIC_CLAIM(1), 4, 0);
    write_bus(SIM_PLIC_CLAIM(1), 4, 32);
    CHECK(!(memory.plic.pending & 2));
    write_bus(SIM_PLIC_CLAIM(0), 4, 1); /* Source not enabled in this context. */
    CHECK(!(memory.plic.pending & 2));
    write_bus(SIM_PLIC_CLAIM(1), 4, (UINT64_C(1) << 32) | 1); /* SW keeps only low 32 bits. */
    CHECK(memory.plic.pending & 2); /* Completion with level high requeues. */
    CHECK(read_bus(SIM_PLIC_CLAIM(1), 4) == 1);
    sim_plic_set_level(&memory.plic, 1, 0);
    write_bus(SIM_PLIC_CLAIM(1), 4, 1);
    CHECK(!(memory.plic.active & 2));
    sim_plic_set_level(&memory.plic, 10, 0);
    CHECK(read_bus(SIM_PLIC_CLAIM(1), 4) == 10); /* Pending survives level falling. */
    write_bus(SIM_PLIC_CLAIM(1), 4, 10);
    CHECK(!memory.plic.active && !memory.plic.pending);

    reset();
    enable_source(1, 0, 1);
    enable_source(10, 0, 7);
    enable_source(10, 1, 7);
    sim_plic_set_level(&memory.plic, 1, 1);
    sim_plic_set_level(&memory.plic, 10, 1);
    CHECK(read_bus(SIM_PLIC_CLAIM(0), 4) == 10);
    CHECK(read_bus(SIM_PLIC_CLAIM(1), 4) == 0); /* Shared pending, one claim wins. */
    CHECK(read_bus(SIM_PLIC_CLAIM(0), 4) == 1);
}

static void test_uart_irq(void)
{
    reset();
    SimUart *uart = &memory.uart;
    CHECK(sim_uart_receive(uart, 'A') == 0 && !sim_uart_irq(uart));
    write_bus(SIM_UART_BASE + 1, 1, UART_IER_RX | UART_IER_TX);
    CHECK(sim_uart_irq(uart));
    CHECK(read_bus(SIM_UART_BASE + 2, 1) == 4); /* RX wins and is not acknowledged by IIR. */
    CHECK(read_bus(SIM_UART_BASE + 2, 1) == 4);
    CHECK(read_bus(SIM_UART_BASE, 1) == 'A');
    CHECK(read_bus(SIM_UART_BASE + 2, 1) == 2);
    CHECK(!sim_uart_irq(uart));
    CHECK(read_bus(SIM_UART_BASE + 2, 1) == 1);
    write_bus(SIM_UART_BASE + 1, 1, 0);
    write_bus(SIM_UART_BASE + 1, 1, UART_IER_TX);
    CHECK(sim_uart_irq(uart));
    write_bus(SIM_UART_BASE + 3, 1, UART_LCR_DLAB);
    write_bus(SIM_UART_BASE, 1, 42);
    write_bus(SIM_UART_BASE + 1, 1, 0);
    CHECK(sim_uart_irq(uart)); /* Divisor accesses do not acknowledge TX or change IER. */
    write_bus(SIM_UART_BASE + 3, 1, 3);
    write_bus(SIM_UART_BASE, 1, 'B');
    CHECK(!sim_uart_irq(uart));
    write_bus(SIM_UART_BASE + 1, 1, UART_IER_RX);
    CHECK(sim_uart_receive(uart, 'C') == 0 && sim_uart_irq(uart));
    write_bus(SIM_UART_BASE + 2, 1, 7);
    CHECK(!sim_uart_irq(uart));
}

static void test_csr_and_time(void)
{
    reset();
    RISCVSIMCPUState *cpu = &machine.cpu;
    uint64_t value;
    cpu->interrupt_lines = MIP_SEIP | MIP_MTIP | MIP_MEIP;
    CHECK(csr_read(cpu, CSR_MIP, &value) == 0 && value == cpu->interrupt_lines);
    CHECK(csr_access(cpu, CSR_MIP, CSR_F3_RS, 1, MIP_SSIP, &value) == 0);
    CHECK(value == cpu->interrupt_lines && cpu->csr[CSR_MIP] == MIP_SSIP);
    CHECK(csr_access(cpu, CSR_MIP, CSR_F3_RC, 1, MIP_SEIP, &value) == 0);
    CHECK(csr_interrupt_pending(cpu) & MIP_SEIP);
    cpu->interrupt_lines = 0;
    CHECK(csr_interrupt_pending(cpu) == MIP_SSIP); /* Hardware SEIP never latched in SW. */
    csr_store(cpu, CSR_MIDELEG, MIP_SSIP | MIP_SEIP);
    csr_store(cpu, CSR_SIE, UINT64_MAX);
    CHECK(cpu->csr[CSR_MIE] == (MIP_SSIP | MIP_SEIP));
    csr_store(cpu, CSR_MIP, MIP_STIP | MIP_SEIP | MIP_SSIP | MIP_MTIP);
    csr_store(cpu, CSR_SIP, 0);
    CHECK(cpu->csr[CSR_MIP] == (MIP_STIP | MIP_SEIP)); /* Only delegated SSIP is writable. */
    csr_store(cpu, CSR_MIDELEG, 0);
    CHECK(csr_read(cpu, CSR_SIP, &value) == 0 && value == 0);
    CHECK(csr_read(cpu, CSR_SIE, &value) == 0 && value == 0);

    reset();
    CHECK(sim_timer_init(&memory.timer, 3) == 0);
    memory.timer.mtime = UINT64_C(0x1234567887654321);
    write_bus(BASE, 4, csr(CSR_F3_RS, 3, 0, CSR_TIME));
    machine.core.config.stop_pc_valid = 1;
    machine.core.config.stop_pc = BASE;
    CHECK(sim_machine_run(&machine, 100) == SIM_MACHINE_COMPLETE);
    CHECK(machine.cpu.regs[3] == rv_word(memory.timer.mtime));
    CHECK(csr_read(&machine.cpu, CSR_TIME, &value) == 0 && value == rv_word(memory.timer.mtime));
    CHECK(value != rv_word(machine.cpu.clock));
#if RISCV_XLEN == 32
    CHECK(csr_read(&machine.cpu, CSR_TIMEH, &value) == 0 && value == memory.timer.mtime >> 32);
#endif
    machine.cpu.priv = PRIV_S;
    CHECK(csr_read(&machine.cpu, CSR_TIME, &value) != 0);
    csr_store(&machine.cpu, CSR_MCOUNTEREN, COUNTER_TIME);
    CHECK(csr_read(&machine.cpu, CSR_TIME, &value) == 0);
    machine.cpu.priv = PRIV_U;
    CHECK(csr_read(&machine.cpu, CSR_TIME, &value) != 0);
    csr_store(&machine.cpu, CSR_SCOUNTEREN, COUNTER_TIME);
    CHECK(csr_read(&machine.cpu, CSR_TIME, &value) == 0);
}

static void test_priority_and_masks(void)
{
    const struct
    {
        unsigned priv;
        uint64_t pending, delegation, status;
        int code;
    } checks[] = {
        {PRIV_M, MIP_MTIP, 0, 0, -1},
        {PRIV_M, MIP_MTIP, 0, MSTATUS_MIE, 7},
        {PRIV_S, MIP_MTIP, 0, 0, 7},
        {PRIV_U, MIP_MTIP, 0, 0, 7},
        {PRIV_M, MIP_SSIP, MIP_SSIP, MSTATUS_MIE | MSTATUS_SIE, -1},
        {PRIV_S, MIP_SSIP, MIP_SSIP, 0, -1},
        {PRIV_S, MIP_SSIP, MIP_SSIP, MSTATUS_SIE, 1},
        {PRIV_U, MIP_SSIP, MIP_SSIP, 0, 1},
        {PRIV_S, MIP_SEIP, MIP_SEIP, MSTATUS_SIE, 9},
        {PRIV_S, MIP_STIP, MIP_STIP, MSTATUS_SIE, 5},
        {PRIV_S, MIP_SSIP, 0, 0, 1},
        {PRIV_M, INTERRUPT_BITS, 0, MSTATUS_MIE, 11},
        {PRIV_S, MIP_MTIP | MIP_SEIP, MIP_SEIP, MSTATUS_SIE, 7},
        {PRIV_S, S_INTERRUPT_BITS, S_INTERRUPT_BITS, MSTATUS_SIE, 9},
        {PRIV_S, MIP_SSIP | MIP_STIP, S_INTERRUPT_BITS, MSTATUS_SIE, 1},
        {PRIV_S, MIP_STIP | MIP_SSIP, MIP_STIP, MSTATUS_SIE, 1}
    };
    for (unsigned i = 0; i < sizeof(checks) / sizeof(checks[0]); ++i)
    {
        reset();
        machine.cpu.priv = checks[i].priv;
        machine.cpu.interrupt_lines = checks[i].pending;
        machine.cpu.csr[CSR_MIE] = INTERRUPT_BITS;
        machine.cpu.csr[CSR_MIDELEG] = checks[i].delegation;
        machine.cpu.csr[CSR_MSTATUS] = checks[i].status;
        CHECK(csr_next_interrupt(&machine.cpu) == checks[i].code);
        machine.cpu.csr[CSR_MIE] = 0;
        CHECK(csr_next_interrupt(&machine.cpu) == -1);
    }
}

/* WB must see both a store that raises an IRQ and a read that claims one.
 * Sampling only at the start of the cycle would make both a cycle late. */
static void test_mmio_at_writeback(void)
{
    reset();
    memory.timer.mtimecmp = 5;
    machine.cpu.regs[1] = SIM_MTIME;
    machine.cpu.regs[2] = 7;
    write_bus(BASE, 4, store(2, 2, 1, 0));
    write_bus(BASE + 4, 4, jal(0, 0));
    CHECK(sim_machine_run(&machine, 4) == SIM_MACHINE_TIMEOUT);
    CHECK(machine.cpu.time == 0 && !(machine.cpu.interrupt_lines & MIP_MTIP));
    sim_machine_step(&machine);
    CHECK(machine.cpu.time == 7 && (machine.cpu.interrupt_lines & MIP_MTIP));
    CHECK(machine.core.stats.retired == 1);

    reset();
    enable_source(SIM_PLIC_UART_IRQ, 0, 1);
    write_bus(SIM_UART_BASE + 1, 1, UART_IER_RX);
    CHECK(sim_uart_receive(&memory.uart, 'X') == 0);
    machine.cpu.regs[1] = SIM_PLIC_CLAIM(0);
    write_bus(BASE, 4, imm(3, 3, 2, 1, 0));
    write_bus(BASE + 4, 4, store(2, 3, 1, 0));
    write_bus(BASE + 8, 4, jal(0, 0));
    CHECK(sim_machine_run(&machine, 4) == SIM_MACHINE_TIMEOUT);
    CHECK(machine.cpu.interrupt_lines & MIP_MEIP);
    sim_machine_step(&machine);
    CHECK(machine.cpu.regs[3] == SIM_PLIC_UART_IRQ);
    CHECK(!(machine.cpu.interrupt_lines & MIP_MEIP));
    CHECK(sim_machine_run(&machine, 2) == SIM_MACHINE_TIMEOUT);
    CHECK(machine.cpu.interrupt_lines & MIP_MEIP); /* RX still asserted at completion. */
    CHECK(machine.core.stats.retired == 2);
}

static void test_uart_delivery(void)
{
    reset();
    enable_source(SIM_PLIC_UART_IRQ, 1, 1);
    write_bus(SIM_UART_BASE + 1, 1, UART_IER_RX);
    write_bus(BASE + 0x100, 4, imm(3, 3, 2, 1, 0)); /* claim */
    write_bus(BASE + 0x104, 4, imm(3, 4, 4, 2, 0)); /* RHR */
    write_bus(BASE + 0x108, 4, store(0, 4, 2, 0)); /* echo */
    write_bus(BASE + 0x10c, 4, store(2, 3, 1, 0)); /* complete */
    write_bus(BASE + 0x110, 4, INSN_SRET);
    machine.cpu.priv = PRIV_S;
    machine.cpu.csr[CSR_STVEC] = BASE + 0x100;
    machine.cpu.csr[CSR_MIDELEG] = MIP_SEIP;
    machine.cpu.csr[CSR_MIE] = MIP_SEIP;
    machine.cpu.regs[1] = SIM_PLIC_CLAIM(1);
    machine.cpu.regs[2] = SIM_UART_BASE;
    FILE *output = tmpfile();
    CHECK(output != NULL);
    sim_uart_attach(&memory.uart, -1, output);
    CHECK(sim_uart_receive(&memory.uart, 'Z') == 0);
    CHECK(sim_machine_run(&machine, 50) == SIM_MACHINE_TIMEOUT);
    CHECK(!machine.cpu.csr[CSR_SCAUSE]); /* Global SIE masked, device remains pending. */
    CHECK(memory.plic.pending & (1u << SIM_PLIC_UART_IRQ));
    csr_store(&machine.cpu, CSR_SSTATUS, MSTATUS_SIE);
    for (unsigned i = 0; i < 100 && !machine.cpu.csr[CSR_SCAUSE]; ++i)
        sim_machine_step(&machine);
    CHECK(machine.cpu.csr[CSR_SCAUSE] == (RV_SIGN | 9));
    CHECK(machine.cpu.csr[CSR_SEPC] == BASE && machine.cpu.csr[CSR_STVAL] == 0);
    CHECK(!(machine.cpu.csr[CSR_MSTATUS] & MSTATUS_SIE));
    CHECK((machine.cpu.csr[CSR_MSTATUS] & (MSTATUS_SPIE | MSTATUS_SPP)) ==
          (MSTATUS_SPIE | MSTATUS_SPP));
    machine.core.config.stop_pc_valid = 1;
    machine.core.config.stop_pc = BASE + 0x110;
    CHECK(sim_machine_run(&machine, 200) == SIM_MACHINE_COMPLETE);
    CHECK(machine.cpu.regs[3] == 10 && machine.cpu.regs[4] == 'Z');
    CHECK(machine.cpu.priv == PRIV_S && (machine.cpu.csr[CSR_MSTATUS] & MSTATUS_SIE));
    CHECK(!memory.plic.pending && !memory.plic.active && !memory.uart.count);
    CHECK(!(csr_interrupt_pending(&machine.cpu) & MIP_SEIP));
    rewind(output);
    CHECK(fgetc(output) == 'Z' && fgetc(output) == EOF);
    fclose(output);
}

static void test_timer_forwarding(void)
{
    reset();
    /* M handler rearms timer, forwards SSIP, and returns to interrupted S code. */
    write_bus(BASE + 0x100, 4, store(2, 11, 10, 0));
    write_bus(BASE + 0x104, 4, csr(CSR_F3_RSI, 0, 2, CSR_SIP));
    write_bus(BASE + 0x108, 4, INSN_MRET);
    /* S handler acknowledges SSIP then returns. */
    write_bus(BASE + 0x200, 4, csr(CSR_F3_RS, 3, 0, CSR_SEPC));
    write_bus(BASE + 0x204, 4, csr(CSR_F3_RCI, 0, 2, CSR_SIP));
    write_bus(BASE + 0x208, 4, INSN_SRET);
    machine.cpu.priv = PRIV_S;
    machine.cpu.csr[CSR_MTVEC] = BASE + 0x100;
    machine.cpu.csr[CSR_STVEC] = BASE + 0x200;
    machine.cpu.csr[CSR_MIDELEG] = MIP_SSIP;
    machine.cpu.csr[CSR_MIE] = MIP_MTIP | MIP_SSIP;
    machine.cpu.csr[CSR_MSTATUS] = MSTATUS_SIE; /* MIE=0 does not mask M interrupts in S. */
    machine.cpu.regs[10] = SIM_MTIMECMP;
    machine.cpu.regs[11] = 1000;
    memory.timer.mtimecmp = 0;
    machine.core.config.stop_pc_valid = 1;
    machine.core.config.stop_pc = BASE + 0x208;
    CHECK(sim_machine_run(&machine, 200) == SIM_MACHINE_COMPLETE);
    CHECK(machine.cpu.csr[CSR_MCAUSE] == (RV_SIGN | 7));
    CHECK(machine.cpu.csr[CSR_SCAUSE] == (RV_SIGN | 1));
    CHECK(machine.cpu.csr[CSR_MEPC] == BASE && machine.cpu.regs[3] == BASE);
    CHECK(machine.cpu.priv == PRIV_S && (machine.cpu.csr[CSR_MSTATUS] & MSTATUS_SIE));
    CHECK(!(csr_interrupt_pending(&machine.cpu) & (MIP_SSIP | MIP_MTIP)));
}

static void test_external_routing(void)
{
    const unsigned contexts[] = {0, 1, 1};
    const unsigned privileges[] = {PRIV_S, PRIV_U, PRIV_M};
    for (unsigned i = 0; i < 3; ++i)
    {
        reset();
        enable_source(SIM_PLIC_VIRTIO_IRQ, contexts[i], 1);
        sim_plic_set_level(&memory.plic, SIM_PLIC_VIRTIO_IRQ, 1);
        machine.cpu.priv = privileges[i];
        machine.cpu.csr[CSR_MTVEC] = BASE + 0x100;
        machine.cpu.csr[CSR_STVEC] = BASE + 0x100;
        machine.cpu.csr[CSR_MIDELEG] = MIP_SEIP;
        machine.cpu.csr[CSR_MIE] = MIP_SEIP | MIP_MEIP;
        machine.cpu.csr[CSR_MSTATUS] = MSTATUS_MIE;
        write_bus(BASE + 0x100, 4, imm(0x13, 7, 0, 0, 42));
        machine.core.config.stop_pc_valid = 1;
        machine.core.config.stop_pc = BASE + 0x100;
        SimMachineResult result = sim_machine_run(&machine, 100);
        if (i == 2)
        {
            CHECK(result == SIM_MACHINE_TIMEOUT && machine.cpu.priv == PRIV_M);
            CHECK(csr_interrupt_pending(&machine.cpu) & MIP_SEIP);
            CHECK(!machine.cpu.csr[CSR_MCAUSE] && !machine.cpu.csr[CSR_SCAUSE]);
        }
        else
        {
            CHECK(result == SIM_MACHINE_COMPLETE && machine.cpu.regs[7] == 42);
            CHECK(machine.cpu.priv == (i ? PRIV_S : PRIV_M));
            CHECK(machine.cpu.csr[i ? CSR_SCAUSE : CSR_MCAUSE] == (RV_SIGN | (i ? 9u : 11u)));
            CHECK(machine.cpu.csr[i ? CSR_SEPC : CSR_MEPC] == BASE);
        }
    }
}

static void test_vectors_and_squash(void)
{
    for (unsigned delegated = 0; delegated < 2; ++delegated)
    {
        reset();
        machine.cpu.priv = delegated ? PRIV_U : PRIV_S;
        machine.cpu.csr[CSR_MIDELEG] = delegated ? MIP_SSIP : 0;
        unsigned vector = delegated ? CSR_STVEC : CSR_MTVEC;
        csr_store(&machine.cpu, vector, BASE + 0x100 + 1);
        CHECK(machine.cpu.csr[vector] == BASE + 0x101);
        CHECK(in_core_enter_trap(&machine.core, RV_SIGN | 1, BASE, 0) == 1);
        CHECK(machine.core.fetch_pc == BASE + 0x104);
        /* Synchronous exceptions use BASE even when the vector is in mode 1. */
        machine.cpu.priv = delegated ? PRIV_U : PRIV_S;
        machine.cpu.csr[CSR_MEDELEG] = delegated ? 4 : 0;
        CHECK(in_core_enter_trap(&machine.core, 2, BASE, 0) == 1);
        CHECK(machine.core.fetch_pc == BASE + 0x100);
    }
    reset();
    enable_source(1, 1, 1);
    sim_plic_set_level(&memory.plic, 1, 1);
    write_bus(BASE, 4, jal(0, 8));
    write_bus(BASE + 4, 4, imm(3, 3, 2, 1, 0)); /* Squashed claim read. */
    write_bus(BASE + 8, 4, imm(0x13, 7, 0, 0, 42));
    machine.cpu.regs[1] = SIM_PLIC_CLAIM(1);
    machine.core.config.stop_pc_valid = 1;
    machine.core.config.stop_pc = BASE + 8;
    CHECK(sim_machine_run(&machine, 100) == SIM_MACHINE_COMPLETE);
    CHECK(machine.cpu.regs[7] == 42 && machine.cpu.regs[3] == 0);
    CHECK(memory.plic.pending == 2);
}

static void test_precise_boundary(void)
{
    reset();
    write_bus(BASE, 4, amo(0, 3, 1, 2, 3));
    write_bus(BASE + 4, 4, imm(0x13, 7, 0, 0, 99));
    write_bus(BASE + 8, 4, jal(0, 0));
    write_bus(BASE + 0x100, 4, csr(CSR_F3_RCI, 0, 2, CSR_SIP));
    write_bus(BASE + 0x104, 4, INSN_SRET);
    write_bus(BASE + 0x400, 4, 5);
    machine.cpu.regs[1] = BASE + 0x400;
    machine.cpu.regs[2] = 3;
    machine.cpu.priv = PRIV_S;
    machine.cpu.csr[CSR_MIDELEG] = MIP_SSIP;
    machine.cpu.csr[CSR_MIE] = MIP_SSIP;
    machine.cpu.csr[CSR_MSTATUS] = MSTATUS_SIE;
    machine.cpu.csr[CSR_STVEC] = BASE + 0x100;
    for (unsigned i = 0; i < 50 && !machine.core.memory_stalled; ++i)
        sim_machine_step(&machine);
    CHECK(machine.core.memory_stalled);
    csr_store(&machine.cpu, CSR_MIP, MIP_SSIP); /* Assert during a multi-cycle AMO. */
    for (unsigned i = 0; i < 100 && !machine.cpu.csr[CSR_SCAUSE]; ++i)
        sim_machine_step(&machine);
    CHECK(machine.cpu.csr[CSR_SCAUSE] == (RV_SIGN | 1));
    CHECK(machine.cpu.regs[3] == 5 && read_bus(BASE + 0x400, 4) == 8);
    CHECK(machine.cpu.csr[CSR_SEPC] == BASE + 8 && machine.cpu.regs[7] == 99);
    CHECK(!machine.core.memory.has_data && !machine.core.commit.has_data);
    machine.core.config.stop_pc_valid = 1;
    machine.core.config.stop_pc = BASE + 0x104;
    CHECK(sim_machine_run(&machine, 100) == SIM_MACHINE_COMPLETE);
    CHECK(read_bus(BASE + 0x400, 4) == 8 && machine.cpu.priv == PRIV_S);

    reset();
    write_bus(BASE, 4, UINT32_MAX);
    write_bus(BASE + 0x100, 4, imm(0x13, 7, 0, 0, 42));
    machine.cpu.priv = PRIV_S;
    machine.cpu.csr[CSR_MIDELEG] = MIP_SSIP;
    machine.cpu.csr[CSR_MEDELEG] = 4;
    machine.cpu.csr[CSR_MIE] = MIP_SSIP;
    machine.cpu.csr[CSR_MSTATUS] = MSTATUS_SIE;
    machine.cpu.csr[CSR_STVEC] = BASE + 0x100;
    for (unsigned i = 0; i < 50 && !machine.core.commit.latch.has_exception; ++i)
        sim_machine_step(&machine);
    CHECK(machine.core.commit.latch.has_exception);
    CHECK(machine.core.commit.latch.exception_cause == EXC_ILLEGAL_INSN);
    csr_store(&machine.cpu, CSR_MIP, MIP_SSIP);
    machine.core.config.stop_pc_valid = 1;
    machine.core.config.stop_pc = BASE + 0x100;
    CHECK(sim_machine_run(&machine, 100) == SIM_MACHINE_COMPLETE);
    CHECK(machine.cpu.csr[CSR_SCAUSE] == 2 && machine.cpu.csr[CSR_SEPC] == BASE);
    CHECK(machine.cpu.csr[CSR_STVAL] == UINT32_MAX && machine.cpu.regs[7] == 42);
    CHECK(csr_interrupt_pending(&machine.cpu) & MIP_SSIP);
}

int main(void)
{
    test_plic();
    test_uart_irq();
    test_csr_and_time();
    test_priority_and_masks();
    test_mmio_at_writeback();
    test_uart_delivery();
    test_timer_forwarding();
    test_external_routing();
    test_vectors_and_squash();
    test_precise_boundary();
    sim_memory_end(&memory);
    printf("Interrupts: %u directed configurations passed (RV%d)\n", cases, RISCV_XLEN);
    return 0;
}
