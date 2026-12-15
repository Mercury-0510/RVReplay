#include "test_util.h"
#include "core/core.h"
#include "core/core_internal.h"
#include "core/cpu_state.h"
#include <string.h>
#include "core/csr.h"

static INCore core;
static RISCVSIMCPUState cpu;
static uint8_t ram[64];
static unsigned cases;
static int priv_demo;

static void demo_line(const char *text)
{
    if (priv_demo)
        printf("%s\n", text);
}

static void setup(const uint32_t *p, size_t n)
{
    memset(ram, 0, sizeof(ram));
    CoreSetup core_setup = {.program = p, .count = n, .data = ram,
                            .data_size = sizeof(ram), .base = BASE, .entry = BASE};
    in_core_init(&core, &cpu, &core_setup);
    cases++;
}
static void run(void) { in_core_run(&core, 500); }
static void alu(uint32_t insn, uint64_t a, uint64_t b, uint64_t expected)
{
    setup(&insn, 1);
    cpu.regs[1] = a; cpu.regs[2] = b;
    run();
    unsigned latency = ((insn & 0x7f) == 0x33 || (insn & 0x7f) == 0x3b) && (insn >> 25) == 1
                           ? (((insn >> 12) & 7) < 4 ? M_EX_MUL_CYCLES : M_EX_DIV_CYCLES) : 1;
    CHECK(!cpu.trapped && core.stats.retired == 1 && cpu.clock == latency + 4);
    CHECK(core.stats.execute_stalls == latency - 1);
    CHECK(cpu.regs[3] == expected && cpu.regs[0] == 0);
}
/* ---------- 特权模式：S 模式 CSR、异常委托、SRET、PMP、WFI ---------- */

static void pmp_allow_all(void)
{
    csr_store(&cpu, CSR_PMPCFG0, 0x0f); /* TOR + R/W/X */
    csr_store(&cpu, CSR_PMPADDR0, PMPADDR_MASK);
}

static void setup_priv(uint32_t priv, const uint32_t *prog, size_t count)
{
    setup(prog, count);
    cpu.priv = priv;
    cpu.csr[CSR_MTVEC] = BASE + 0x40;
    cpu.csr[CSR_STVEC] = BASE + 0x40;
    core.config.stop_pc = BASE + 0x40;
    core.config.stop_pc_valid = 1;
}

static void test_sstatus_aliases(void)
{
    demo_line("[特权演示] 1/6 S 模式寄存器与别名");
    uint64_t v;
    memset(&cpu, 0, sizeof(cpu));
    cpu.priv = PRIV_M;

    csr_store(&cpu, CSR_SSTATUS, MSTATUS_SIE | MSTATUS_SPP);
    CHECK(cpu.csr[CSR_MSTATUS] == (MSTATUS_SIE | MSTATUS_SPP));
    CHECK(csr_read(&cpu, CSR_SSTATUS, &v) == 0 && v == (MSTATUS_SIE | MSTATUS_SPP));
    csr_store(&cpu, CSR_MSTATUS, MSTATUS_MIE | MSTATUS_SIE);
    CHECK(csr_read(&cpu, CSR_SSTATUS, &v) == 0 && v == MSTATUS_SIE);

    csr_store(&cpu, CSR_MIDELEG, S_INTERRUPT_BITS);
    csr_store(&cpu, CSR_SIE, MIP_SSIP | MIP_STIP | MIP_SEIP);
    CHECK(csr_read(&cpu, CSR_SIE, &v) == 0 && v == (MIP_SSIP | MIP_STIP | MIP_SEIP));
    csr_store(&cpu, CSR_SIE, MIP_MTIP); /* S 中断使能寄存器不暴露 M 级位 */
    CHECK(csr_read(&cpu, CSR_SIE, &v) == 0 && v == 0);

    csr_store(&cpu, CSR_MEDELEG, 0x1ff);
    CHECK(cpu.csr[CSR_MEDELEG] == 0x1ff);
    csr_store(&cpu, CSR_MIDELEG, 0x3ff);
    CHECK(cpu.csr[CSR_MIDELEG] == S_INTERRUPT_BITS);

    csr_store(&cpu, CSR_STVEC, UINT64_MAX);
    CHECK(cpu.csr[CSR_STVEC] == (RV_MASK & ~MTVEC_MODE_MASK));
    csr_store(&cpu, CSR_SEPC, UINT64_MAX);
    CHECK(cpu.csr[CSR_SEPC] == MEPC_MASK);
    csr_store(&cpu, CSR_PMPCFG0, 0xff);
    CHECK((cpu.csr[CSR_PMPCFG0] & 0xff) == 0x1f);
    csr_store(&cpu, CSR_PMPADDR0, UINT64_MAX);
    CHECK(cpu.csr[CSR_PMPADDR0] == PMPADDR_MASK);
    cases++;

    demo_line("  → OK：sstatus / sie / sip 与 M 模式寄存器映射正确");
}

static void test_pmp(void)
{
    demo_line("[特权演示] 2/6 内存访问保护（PMP）");
    uint32_t prog[32];

    /* M 模式不受 PMP 限制 */
    memset(prog, 0, sizeof(prog));
    prog[0] = imm(0x13, 7, 0, 0, 7);
    prog[16] = imm(0x13, 7, 0, 0, 9); /* 陷阱处理程序标记 */
    setup(prog, 1);
    csr_store(&cpu, CSR_PMPCFG0, 0);
    run();
    CHECK(!cpu.trapped && cpu.regs[7] == 7);

    /* S 模式无 PMP 配置：取指被拒绝，进入 M 模式陷阱（cause 1） */
    setup_priv(PRIV_S, prog, 32);
    run();
    CHECK(core.halted && !cpu.trapped);
    CHECK(cpu.priv == PRIV_M && cpu.csr[CSR_MCAUSE] == 1);
    CHECK(cpu.csr[CSR_MEPC] == BASE && cpu.regs[7] == 9);

    /* S 模式配置 TOR 全放行：正常执行 */
    setup_priv(PRIV_S, prog, 32);
    pmp_allow_all();
    core.config.stop_pc = BASE;
    run();
    CHECK(!cpu.trapped && cpu.regs[7] == 7 && cpu.priv == PRIV_S);

    /* S 模式只有 R/X：存数触发 store access fault（cause 7） */
    memset(prog, 0, sizeof(prog));
    prog[0] = imm(0x13, 1, 0, 0, 0);
    prog[1] = store(2, 2, 1, 0);
    prog[16] = imm(0x13, 7, 0, 0, 9);
    setup_priv(PRIV_S, prog, 32);
    csr_store(&cpu, CSR_PMPCFG0, 0x0d); /* TOR + R/X，无 W */
    csr_store(&cpu, CSR_PMPADDR0, PMPADDR_MASK);
    run();
    CHECK(core.halted && cpu.priv == PRIV_M && cpu.csr[CSR_MCAUSE] == 7);
    CHECK(cpu.csr[CSR_MTVAL] == 0);

    /* S 模式只有 X：取数触发 load access fault（cause 5） */
    memset(prog, 0, sizeof(prog));
    prog[0] = imm(0x13, 1, 0, 0, 0);
    prog[1] = imm(0x03, 3, 2, 1, 0);
    prog[16] = imm(0x13, 7, 0, 0, 9);
    setup_priv(PRIV_S, prog, 32);
    csr_store(&cpu, CSR_PMPCFG0, 0x0c); /* TOR + X only */
    csr_store(&cpu, CSR_PMPADDR0, PMPADDR_MASK);
    run();
    CHECK(core.halted && cpu.priv == PRIV_M && cpu.csr[CSR_MCAUSE] == 5);
    /* Exercise every NAPOT size, including the top of the address space. */
    setup_priv(PRIV_S, prog, 32);
    csr_store(&cpu, CSR_PMPCFG0, PMP_A_NAPOT | PMP_R);
    for (unsigned k = 0; k <= RISCV_XLEN - 3; ++k)
    {
        uint64_t mask = RV_MASK >> (RISCV_XLEN - 3 - k);
        uint64_t start = RV_MASK ^ mask;
        csr_store(&cpu, CSR_PMPADDR0, (start >> 2) | (mask >> 3));
        CHECK(pmp_ok(&cpu, start, 8, PMP_R));
        CHECK(pmp_ok(&cpu, RV_MASK - 7, 8, PMP_R));
        CHECK(!pmp_ok(&cpu, RV_MASK - 6, 8, PMP_R));
        CHECK(!pmp_ok(&cpu, start, 1, PMP_W));
        if (start)
            CHECK(!pmp_ok(&cpu, start - 1, 1, PMP_R));
    }
    csr_store(&cpu, CSR_PMPADDR0, PMPADDR_MASK);
    CHECK(pmp_ok(&cpu, 0, 8, PMP_R));
    csr_store(&cpu, CSR_PMPCFG0, PMP_A_NA4 | PMP_R);
    CHECK(pmp_ok(&cpu, RV_MASK - 3, 4, PMP_R));
    CHECK(!pmp_ok(&cpu, RV_MASK - 4, 1, PMP_R));
    cases++;

    demo_line("  → OK：M 模式不受限；S 模式未配置取指被拒、配置后放行、越权读写被拒");
}

static void ecall_case(uint32_t priv, uint64_t medeleg, uint32_t target)
{
    uint32_t prog[32];
    memset(prog, 0, sizeof(prog));
    prog[0] = 0x00000073; /* ecall */
    prog[16] = imm(0x13, 7, 0, 0, 9);
    setup_priv(priv, prog, 32);
    cpu.csr[CSR_MEDELEG] = medeleg;
    if (priv != PRIV_M)
        pmp_allow_all(); /* U/S 取指需要 PMP 放行 */
    if (target == PRIV_S)
    {
        cpu.csr[CSR_MSTATUS] = MSTATUS_SIE;
        pmp_allow_all();
    }
    run();
    CHECK(core.halted && !cpu.trapped);
    CHECK(cpu.priv == target);
    if (target == PRIV_S)
    {
        uint64_t cause = priv == PRIV_U ? UINT64_C(8) : UINT64_C(9);
        CHECK(cpu.csr[CSR_SCAUSE] == cause);
        CHECK(cpu.csr[CSR_SEPC] == BASE);
        CHECK((cpu.csr[CSR_MSTATUS] & MSTATUS_SPIE) != 0);
        CHECK((cpu.csr[CSR_MSTATUS] & MSTATUS_SIE) == 0);
        CHECK(((cpu.csr[CSR_MSTATUS] & MSTATUS_SPP) != 0) == (priv == PRIV_S));
    }
    else
    {
        uint64_t cause = priv == PRIV_M ? UINT64_C(11)
                       : priv == PRIV_S ? UINT64_C(9) : UINT64_C(8);
        CHECK(cpu.csr[CSR_MCAUSE] == cause);
        CHECK(cpu.csr[CSR_MEPC] == BASE);
    }
    cases++;
}

static void test_ecall_privilege(void)
{
    demo_line("[特权演示] 3/6 系统调用原因按特权级区分");
    ecall_case(PRIV_U, 0, PRIV_M);
    ecall_case(PRIV_S, 0, PRIV_M);
    ecall_case(PRIV_M, 0, PRIV_M);
    ecall_case(PRIV_U, UINT64_C(1) << 8, PRIV_S);
    ecall_case(PRIV_S, UINT64_C(1) << 9, PRIV_S);

    demo_line("  → OK：U=8、S=9、M=11；委托后 U→S");
}

static void test_sret(void)
{
    demo_line("[特权演示] 4/6 陷阱返回（SRET）");
    uint32_t prog[32];

    /* 1) U 模式执行 SRET：非法指令（cause 2） */
    memset(prog, 0, sizeof(prog));
    prog[0] = 0x10200073;
    prog[16] = imm(0x13, 7, 0, 0, 9);
    setup_priv(PRIV_U, prog, 32);
    pmp_allow_all();
    run();
    CHECK(core.halted && cpu.priv == PRIV_M && cpu.csr[CSR_MCAUSE] == 2);

    /* 2) 委托的 ECALL 进入 S，处理程序调整 sepc 后 SRET 回到 U */
    memset(prog, 0, sizeof(prog));
    prog[0] = 0x00000073;                     /* ecall */
    prog[1] = imm(0x13, 7, 0, 0, 7);          /* 返回后 x7=7 */
    prog[4] = imm(0x13, 1, 0, 0, 4);          /* 处理程序：x1=4 */
    prog[5] = csr(CSR_F3_RS, 0, 1, CSR_SEPC); /* sepc |= 4 */
    prog[6] = 0x10200073;                     /* sret */
    setup_priv(PRIV_U, prog, 32);
    cpu.csr[CSR_MEDELEG] = UINT64_C(1) << 8;
    cpu.csr[CSR_STVEC] = BASE + 16; /* 处理程序在 BASE+16 */
    pmp_allow_all();
    core.config.stop_pc = BASE + 4;
    run();
    CHECK(!cpu.trapped);
    CHECK(cpu.priv == PRIV_U && cpu.regs[7] == 7);
    CHECK(cpu.csr[CSR_SCAUSE] == 8 && cpu.csr[CSR_SEPC] == BASE + 4);

    /* 3) S 模式 SRET：SIE<-SPIE，SPP 决定返回 U 还是 S */
    memset(prog, 0, sizeof(prog));
    prog[0] = 0x10200073;            /* sret */
    prog[1] = imm(0x13, 7, 0, 0, 7); /* 返回到这里 */
    setup_priv(PRIV_S, prog, 32);
    cpu.csr[CSR_MSTATUS] = MSTATUS_SPIE | MSTATUS_SPP;
    cpu.csr[CSR_SEPC] = BASE + 4;
    pmp_allow_all();
    core.config.stop_pc = BASE + 4;
    run();
    CHECK(!cpu.trapped);
    CHECK(cpu.priv == PRIV_S && cpu.regs[7] == 7);
    CHECK(cpu.csr[CSR_MSTATUS] == (MSTATUS_SIE | MSTATUS_SPIE));
    cases++;

    demo_line("  → OK：S 模式返回恢复 SIE/SPIE/SPP；U 模式执行报非法指令");
}

static void test_wfi(void)
{
    demo_line("[特权演示] 5/6 空闲指令（WFI）");
    const uint32_t prog[] = {0x10500073, imm(0x13, 7, 0, 0, 7)};
    setup(prog, 2);
    run();
    CHECK(!cpu.trapped && core.stats.retired == 2 && cpu.regs[7] == 7);
    cases++;

    demo_line("  → OK：合法退休");
}

static void test_trap_delegation(void)
{
    demo_line("[特权演示] 6/6 异常/中断委托路由");
    uint32_t prog[2] = {0x00000013, 0x00000013};

    /* 异常委托到 S 模式 */
    setup(prog, 2);
    cpu.priv = PRIV_U;
    cpu.csr[CSR_MEDELEG] = UINT64_C(1) << 8;
    cpu.csr[CSR_STVEC] = BASE + 0x80;
    in_core_enter_trap(&core, 8, BASE + 0x10, 0x1234);
    CHECK(cpu.priv == PRIV_S);
    CHECK(cpu.csr[CSR_SCAUSE] == 8 && cpu.csr[CSR_SEPC] == BASE + 0x10);
    CHECK(cpu.csr[CSR_STVAL] == 0x1234);
    CHECK(core.fetch_pc == BASE + 0x80);

    /* 中断委托到 S 模式：软件中断 SSIP(bit1) */
    setup(prog, 2);
    cpu.priv = PRIV_S;
    cpu.csr[CSR_MIDELEG] = MIP_SSIP;
    cpu.csr[CSR_STVEC] = BASE + 0x80;
    in_core_enter_trap(&core, RV_SIGN | 1, BASE + 0x20, 0);
    CHECK(cpu.priv == PRIV_S && cpu.csr[CSR_SCAUSE] == (RV_SIGN | 1));

    /* M 模式的异常从不委托 */
    setup(prog, 2);
    cpu.csr[CSR_MEDELEG] = UINT64_MAX;
    cpu.csr[CSR_MTVEC] = BASE + 0x80;
    in_core_enter_trap(&core, 8, BASE + 0x30, 0);
    CHECK(cpu.priv == PRIV_M && cpu.csr[CSR_MCAUSE] == 8);
    cases++;

    demo_line("  → OK：可委托给 S 模式；M 模式异常不委托");
}

static void test_privileged_modes(void)
{
    demo_line("[特权演示] 开始运行 6 组特权模式用例");
    test_sstatus_aliases();
    test_pmp();
    test_ecall_privilege();
    test_sret();
    test_wfi();
    test_trap_delegation();

    demo_line("特权模式演示：6 组全部通过");
}

static void test_forwarding(void)
{
    const uint32_t program[] = {
        imm(0x13, 1, 0, 0, 7),
        imm(0x13, 1, 0, 1, 1),
        imm(0x13, 3, 0, 1, 2), /* Read the newer of two writes to x1. */
        imm(0x13, 4, 0, 1, 3), /* Read x1 from MEM. */
        imm(0x13, 0, 0, 0, 99),
        store(2, 4, 0, 4),
        store(2, 3, 0, 0),
        imm(0x03, 2, 2, 0, 0),
        reg(0, 0), /* Read x2 from the preceding load. */
        csr(CSR_F3_RW, 5, 3, CSR_MSCRATCH),
        imm(0x13, 6, 0, 5, 1),
    };
    const size_t count = sizeof(program) / sizeof(program[0]);

    setup(program, count);
    csr_store(&cpu, CSR_MSCRATCH, 42);
    run();

    CHECK(!cpu.trapped && core.stats.retired == count);
    CHECK(cpu.regs[0] == 0 && cpu.regs[1] == 8 && cpu.regs[2] == 10);
    CHECK(cpu.regs[3] == 18 && cpu.regs[4] == 11);
    CHECK(cpu.regs[5] == 42 && cpu.regs[6] == 43 && cpu.csr[CSR_MSCRATCH] == 18);
    CHECK(ram[0] == 10 && ram[4] == 11);
    CHECK(core.stats.stalls == 2 && cpu.clock == count + 6);
    CHECK(core.stats.forwarded_operands >= 5);

    const uint32_t fault[] = {
        csr(CSR_F3_RW, 1, 2, CSR_CYCLE), /* Illegal write detected in WB. */
        store(2, 1, 0, 0),
        imm(0x13, 3, 0, 1, 1),
    };
    setup(fault, sizeof(fault) / sizeof(fault[0]));
    cpu.regs[1] = 5;
    run();
    CHECK(cpu.trapped && cpu.trap_cause == 2 && cpu.trap_pc == BASE);
    CHECK(core.stats.retired == 0 && ram[0] == 0 && cpu.regs[3] == 0);
}

static void test_branch_prediction(void)
{
    const struct
    {
        BranchPredictionMode mode;
        uint64_t misses;
    } strategies[] = {
        {BRANCH_PREDICT_NONE, 27},
        {BRANCH_PREDICT_STATIC, 13},
        {BRANCH_PREDICT_ONE_BIT, 10},
        {BRANCH_PREDICT_TWO_BIT, 9},
    };
    const uint32_t loop[] = {
        imm(0x13, 5, 0, 5, 1),
        imm(0x13, 1, 0, 1, 1),
        branch(6, 8), /* x1 < x2: taken three times for each not-taken. */
        imm(0x13, 1, 0, 0, 0),
        branch_regs(1, 5, 6, -16), /* x5 != x6. */
        imm(0x13, 7, 0, 0, 42),
    };
    const uint32_t taken[] = {
        branch(0, 12),
        store(2, 2, 0, 0),
        0xffffffff,
        imm(0x13, 7, 0, 0, 42),
    };
    const uint32_t not_taken[] = {
        jal(5, 12),
        store(2, 2, 0, 0),
        0xffffffff,
        branch(1, -8),
        imm(0x13, 7, 0, 5, 0),
    };
    uint64_t previous_cycles = 0;

    for (size_t i = 0; i < sizeof(strategies) / sizeof(strategies[0]); ++i)
    {
        setup(loop, sizeof(loop) / sizeof(loop[0]));
        core.config.branch_prediction = strategies[i].mode;
        cpu.regs[2] = 4;
        cpu.regs[6] = 16;
        run();
        CHECK(!cpu.trapped && core.stats.retired == 69);
        CHECK(cpu.regs[1] == 0 && cpu.regs[5] == 16 && cpu.regs[7] == 42);
        CHECK(core.stats.conditional_branches == 32);
        CHECK(core.stats.branch_mispredictions == strategies[i].misses);
        if (i > 0)
            CHECK(cpu.clock < previous_cycles);
        previous_cycles = cpu.clock;

        setup(taken, sizeof(taken) / sizeof(taken[0]));
        core.config.branch_prediction = strategies[i].mode;
        cpu.regs[1] = cpu.regs[2] = 19;
        run();
        CHECK(!cpu.trapped && core.stats.retired == 2 && cpu.regs[7] == 42 && ram[0] == 0);
        CHECK(core.stats.conditional_branches == 1 && core.stats.branch_mispredictions == 1);

        setup(not_taken, sizeof(not_taken) / sizeof(not_taken[0]));
        core.config.branch_prediction = strategies[i].mode;
        cpu.regs[1] = cpu.regs[2] = 19;
        run();
        CHECK(!cpu.trapped && core.stats.retired == 3 && cpu.regs[7] == BASE + 4 && ram[0] == 0);
        CHECK(core.stats.conditional_branches == 1);
        CHECK(core.stats.branch_mispredictions == (strategies[i].mode == BRANCH_PREDICT_STATIC));
    }
}

#if RISCV_XLEN == 64
static void test_alu(void)
{
    uint64_t min = UINT64_C(1) << 63;
    alu(reg(0,0), UINT64_MAX, 1, 0);
    alu(reg(0,32), min, 1, min - 1);
    alu(reg(1,0), 1, 65, 2);
    alu(reg(2,0), min, 1, 1);
    alu(reg(3,0), min, 1, 0);
    alu(reg(4,0), 0xaa, 0x55, 0xff);
    alu(reg(5,0), min, 63, 1);
    alu(reg(5,32), min, 63, UINT64_MAX);
    alu(reg(5,32), min, 64, min);
    alu(reg(6,0), 0xa0, 5, 0xa5);
    alu(reg(7,0), 0xaa, 0xf, 0xa);
    alu(imm(0x13,3,0,1,-2048), 2047, 0, UINT64_MAX);
    alu(imm(0x13,3,2,1,-1), min, 0, 1);
    alu(imm(0x13,3,3,1,-1), 1, 0, 1);
    alu(imm(0x13,3,4,1,-1), 0x55, 0, ~UINT64_C(0x55));
    alu(imm(0x13,3,6,1,5), 0xa0, 0, 0xa5);
    alu(imm(0x13,3,7,1,15), 0xaa, 0, 0xa);
    alu(imm(0x13,3,1,1,63), 1, 0, min);
    alu(imm(0x13,3,5,1,63), min, 0, 1);
    alu(imm(0x13,3,5,1,0x43f), min, 0, UINT64_MAX);
    alu(0xabcde1b7, 0, 0, UINT64_C(0xffffffffabcde000));
    alu(0x00001197, 0, 0, BASE + 4096);
    alu(imm(0x1b,3,0,1,1), 0x7fffffff, 0, UINT64_C(0xffffffff80000000));
    alu(imm(0x1b,3,1,1,31), 1, 0, UINT64_C(0xffffffff80000000));
    alu(imm(0x1b,3,5,1,31), UINT64_MAX, 0, 1);
    alu(imm(0x1b,3,5,1,0x41f), 0x80000000, 0, UINT64_MAX);
    alu(reg(0,0) + 8, UINT64_MAX, 2, 1);
    alu(reg(0,32) + 8, 0x80000000, 1, 0x7fffffff);
    alu(reg(1,0) + 8, 1, 63, UINT64_C(0xffffffff80000000));
    alu(reg(5,0) + 8, UINT64_MAX, 63, 1);
    alu(reg(5,32) + 8, 0x80000000, 63, UINT64_MAX);
}

static void test_m(void)
{
    static const uint64_t values[] = {0, 1, 2, 3, 0x7fffffff, 0x80000000,
        UINT64_C(0x100000001), UINT64_C(0x7fffffffffffffff),
        UINT64_C(0x8000000000000000), UINT64_C(0x8000000000000001), UINT64_MAX - 2, UINT64_MAX};
    for (unsigned x = 0; x < sizeof(values)/sizeof(values[0]); x++)
        for (unsigned y = 0; y < sizeof(values)/sizeof(values[0]); y++) {
            uint64_t a = values[x], b = values[y];
            __int128 sa = a, sb = b;
            if (a >> 63) sa -= (__int128)1 << 64;
            if (b >> 63) sb -= (__int128)1 << 64;
            uint64_t expected[] = {
                a * b, (uint64_t)(((__uint128_t)(sa * sb)) >> 64),
                (uint64_t)(((__uint128_t)(sa * (__int128)b)) >> 64),
                (uint64_t)(((__uint128_t)a * b) >> 64),
                b ? (uint64_t)(sa / sb) : UINT64_MAX, b ? a / b : UINT64_MAX,
                b ? (uint64_t)(sa % sb) : a, b ? a % b : a};
            for (unsigned f = 0; f < 8; f++) alu(reg(f,1), a, b, expected[f]);
        }
    alu(reg(0,1) + 8, 0x80000000, 2, 0);
    alu(reg(4,1) + 8, 0x80000000, UINT64_MAX, UINT64_C(0xffffffff80000000));
    alu(reg(4,1) + 8, 1, 0, UINT64_MAX);
    alu(reg(5,1) + 8, 0x80000000, 1, UINT64_C(0xffffffff80000000));
    alu(reg(6,1) + 8, 0x80000000, UINT64_MAX, 0);
    alu(reg(7,1) + 8, UINT64_MAX, 2, 1);

    uint32_t p[] = {imm(0x13,1,0,0,21), imm(0x13,2,0,0,4),
                    reg(0,1), imm(0x13,1,0,3,0),
                    (reg(4,1) & ~(31u << 7)) | (1u << 7),
                    store(2,1,0,0)};
    setup(p,6); run();
    CHECK(!cpu.trapped && core.stats.retired == 6);
    CHECK(cpu.regs[3] == 84 && cpu.regs[1] == 21 && ram[0] == 21);
    const unsigned execute_stalls = M_EX_MUL_CYCLES + M_EX_DIV_CYCLES - 2;
    CHECK(core.stats.stalls == 0 && core.stats.execute_stalls == execute_stalls);
    CHECK(cpu.clock == 10 + execute_stalls);
    for (unsigned f = 0; f < 8; ++f) {
        uint32_t z[] = {reg(f,1) & ~(31u << 7), imm(0x13,3,0,0,9)};
        setup(z,2); cpu.regs[1] = 0x80000000u; cpu.regs[2] = 0; run();
        CHECK(!cpu.trapped && cpu.regs[0] == 0 && cpu.regs[3] == 9);
        CHECK(core.stats.retired == 2 && core.stats.stalls == 0);
    }
}

static void test_memory(void)
{
    const unsigned fs[] = {0,1,2,4,5};
    const uint64_t expected[] = {UINT64_C(0xffffffffffffff80),UINT64_C(0xffffffffffff8180),UINT64_C(0xffffffff83828180),0x80,0x8180};
    for (unsigned j = 0; j < 5; ++j) {
        uint32_t p = imm(3,3,fs[j],1,-4);
        setup(&p,1); cpu.regs[1] = 8;
        ram[4]=0x80; ram[5]=0x81; ram[6]=0x82; ram[7]=0x83;
        run(); CHECK(!cpu.trapped && cpu.regs[3] == expected[j]);
    }
    for (unsigned f = 0; f < 3; ++f) {
        uint32_t p[] = {store(f,2,1,-4), imm(3,3,f == 2 ? 2 : f+4,1,-4)};
        setup(p,2); cpu.regs[1]=8; cpu.regs[2]=0x12345678;
        run(); CHECK(!cpu.trapped);
        uint32_t mask = f == 2 ? 0xffffffff : (1u << ((1u << f)*8))-1;
        CHECK(cpu.regs[3] == (0x12345678 & mask));
        CHECK(ram[3] == 0 && ram[4+(1u<<f)] == 0);
    }
}
static void test_hazards(void)
{
    uint32_t p[] = {imm(0x13,1,0,0,7), imm(0x13,1,0,1,1),
                    store(2,1,0,0), imm(3,2,2,0,0), reg(0,0)};
    setup(p,5); run();
    CHECK(!cpu.trapped && cpu.regs[1]==8 && cpu.regs[2]==8 && cpu.regs[3]==16);
    CHECK(core.stats.stalls == 1 && cpu.clock == 10 && core.stats.retired == 5);
    uint32_t z[] = {imm(0x13,0,0,0,5), imm(0x13,1,0,0,3)};
    setup(z,2); run(); CHECK(cpu.regs[0]==0 && cpu.regs[1]==3 && core.stats.stalls==0);
    uint32_t independent[] = {imm(0x13,1,0,0,1),imm(0x13,2,0,0,2),imm(0x13,3,0,0,3)};
    setup(independent,3); in_core_run(&core,2); CHECK(cpu.clock==2);
    run(); CHECK(cpu.clock==7 && core.stats.retired==3);
    run(); CHECK(cpu.clock==7);
    setup(NULL,0); run(); CHECK(cpu.clock==0);
}
static void test_control(void)
{
    const unsigned f[] = {0,1,4,5,6,7};
    for (unsigned j=0;j<6;++j) for (unsigned taken=0;taken<2;++taken) {
        uint32_t p[] = {branch(f[j],8), imm(0x13,3,0,0,9), imm(0x13,4,0,0,7)};
        setup(p,3);
        if (f[j]==0) { cpu.regs[1]=1; cpu.regs[2]=taken ? 1 : 2; }
        if (f[j]==1) { cpu.regs[1]=1; cpu.regs[2]=taken ? 2 : 1; }
        if (f[j]==4) { cpu.regs[1]=taken ? UINT64_MAX : 2; cpu.regs[2]=1; }
        if (f[j]==5) { cpu.regs[1]=taken ? 1 : UINT64_MAX; cpu.regs[2]=1; }
        if (f[j]==6) { cpu.regs[1]=taken ? 1 : UINT64_MAX; cpu.regs[2]=2; }
        if (f[j]==7) { cpu.regs[1]=taken ? UINT64_MAX : 1; cpu.regs[2]=2; }
        run(); CHECK(!cpu.trapped && cpu.regs[4]==7);
        CHECK(cpu.regs[3]==(taken?0u:9u) && core.stats.flushes==taken);
        CHECK(core.stats.retired==(taken?2u:3u));
    }
    uint32_t p[] = {jal(1,8), 0xffffffff, imm(0x13,3,0,1,0)};
    setup(p,3); run(); CHECK(!cpu.trapped && cpu.regs[3]==BASE+4 && core.stats.retired==2);
    uint32_t q[] = {imm(0x67,1,0,1,0),store(2,2,0,0),imm(0x13,3,0,1,0)};
    setup(q,3); cpu.regs[1]=BASE+9; cpu.regs[2]=42; run();
    CHECK(!cpu.trapped && cpu.regs[3]==BASE+4 && ram[0]==0);
    uint32_t loop[] = {imm(0x13,1,0,1,-1),branch(1,-4)};
    setup(loop,2); cpu.regs[1]=3; run();
    CHECK(!cpu.trapped && cpu.regs[1]==0 && core.stats.retired==6 && core.stats.flushes==2);
}
static void fault(uint32_t instruction, uint32_t cause, uint32_t value)
{
    uint32_t p[] = {imm(0x13,5,0,0,7), instruction, store(2,5,0,0),imm(0x13,6,0,0,9)};
    setup(p,4); run();
    CHECK(cpu.trapped && cpu.trap_cause==cause && cpu.trap_pc==BASE+4);
    CHECK(cpu.trap_value==value && core.stats.retired==1 && cpu.regs[5]==7);
    CHECK(ram[0]==0 && cpu.regs[6]==0);
}
static void test_faults(void)
{
    fault(0xffffffff,2,0xffffffff);
    fault(reg(0,2),2,reg(0,2));
    fault(imm(0x13,3,1,0,64),2,imm(0x13,3,1,0,64));
    fault(imm(0x1b,3,1,0,32),2,imm(0x1b,3,1,0,32));
    fault(0x0000100f,2,0x0000100f);
    fault(0x00000073,11,0);
    fault(0x00100073,3,BASE+4);
    fault(imm(3,0,2,0,1),4,1);
    fault(imm(3,3,2,0,64),5,64);
    fault(store(1,5,0,1),6,1);
    fault(store(2,5,0,64),7,64);
    fault(jal(3,2),0,BASE+6);
    uint32_t p[]={branch(1,2)}; setup(p,1); run(); CHECK(!cpu.trapped);
    uint32_t q[]={jal(0,12)}; setup(q,1); run();
    CHECK(cpu.trapped && cpu.trap_cause==1 && cpu.trap_pc==BASE+12 && core.stats.retired==1);
    uint32_t fence=0x0ff0000f; setup(&fence,1); run(); CHECK(!cpu.trapped && core.stats.retired==1);
}
static void test_m_timing(void)
{
    const unsigned latencies[] = {M_EX_MUL_CYCLES, M_EX_DIV_CYCLES};
    for (unsigned kind = 0; kind < 2; ++kind)
    {
        unsigned latency = latencies[kind];
        uint32_t p[] = {reg(kind ? 4 : 0, 1), imm(0x13,4,0,0,7), imm(0x13,5,0,0,9)};
        setup(p, 3);
        cpu.regs[1] = 21; cpu.regs[2] = 4;
        in_core_run(&core, 2);
        uint64_t fetch_pc = core.fetch_pc;
        for (unsigned wait = 0; wait + 1 < latency; ++wait)
        {
            in_core_run(&core, 1);
            CHECK(core.execute_stalled && core.execute.has_data);
            CHECK(core.decode.has_data && core.decode.latch.pc == BASE + 4);
            CHECK(core.fetch_pc == fetch_pc && !core.memory.has_data);
            CHECK(core.execute.latch.ex_cycles_left == latency - wait - 1);
            CHECK(cpu.regs[3] == 0 && core.stats.retired == 0);
        }
        in_core_run(&core, 1);
        CHECK(!core.execute_stalled && core.memory.has_data && cpu.regs[3] == 0);
        in_core_run(&core, 1);
        CHECK(cpu.regs[3] == 0 && core.stats.retired == 0);
        in_core_run(&core, 1);
        CHECK(cpu.regs[3] == (kind ? 5u : 84u) && core.stats.retired == 1);
        run();
        CHECK(cpu.clock == latency + 6 && core.stats.retired == 3);
        CHECK(core.stats.execute_stalls == latency - 1 && core.stats.stalls == 0);
        CHECK(cpu.regs[4] == 7 && cpu.regs[5] == 9);
    }

    uint32_t mixed[] = {store(2,2,0,0), 0x002022af, reg(4,1), reg(0,1), imm(3,6,2,0,0)};
    setup(mixed, 5);
    cpu.regs[1] = 21; cpu.regs[2] = 4;
    in_core_run(&core, 4);
    CHECK(core.execute.latch.insn == reg(4,1));
    for (unsigned i = 0; i < 2; ++i)
    {
        in_core_run(&core, 1);
        CHECK(core.memory_stalled && !core.execute_stalled && core.stats.execute_stalls == 0);
        CHECK(!core.execute.latch.m_result_ready && core.execute.latch.ex_cycles_left == 0);
        CHECK(core.stats.retired == 1);
    }
    run();
    const unsigned execute_stalls = M_EX_MUL_CYCLES + M_EX_DIV_CYCLES - 2;
    CHECK(cpu.clock == 11 + execute_stalls && core.stats.retired == 5);
    CHECK(core.stats.execute_stalls == execute_stalls);
    CHECK(core.stats.memory_stalls == 2 && core.stats.stalls == 0);
    CHECK(cpu.regs[3] == 84 && cpu.regs[5] == 4 && cpu.regs[6] == 8 && ram[0] == 8);
    uint64_t total = cpu.clock;
    for (uint64_t split = 0; split <= total; ++split)
    {
        setup(mixed, 5);
        cpu.regs[1] = 21; cpu.regs[2] = 4;
        in_core_run(&core, split);
        run();
        CHECK(cpu.clock == total && core.stats.retired == 5 && core.stats.execute_stalls == execute_stalls);
        CHECK(cpu.regs[3] == 84 && cpu.regs[5] == 4 && cpu.regs[6] == 8 && ram[0] == 8);
    }

    uint32_t bad[] = {imm(3,8,2,0,1), reg(4,1)};
    setup(bad, 2); run();
    CHECK(cpu.trapped && cpu.trap_cause == 4 && core.stats.retired == 0);
    CHECK(core.stats.execute_stalls == 0 && !core.execute.has_data && cpu.regs[3] == 0);

    uint32_t younger[] = {reg(4,1), 0x00000073, store(2,2,0,0)};
    setup(younger, 3); cpu.regs[1] = 21; cpu.regs[2] = 4;
    run();
    CHECK(cpu.trapped && core.stats.retired == 1 && cpu.regs[3] == 5 && ram[0] == 0);
    CHECK(core.stats.execute_stalls == M_EX_DIV_CYCLES - 1 && cpu.trap_pc == BASE + 4);

    uint32_t wrong_path[] = {jal(0,8), reg(4,1), imm(0x13,4,0,0,9)};
    setup(wrong_path, 3); run();
    CHECK(!cpu.trapped && core.stats.retired == 2 && core.stats.execute_stalls == 0 && cpu.regs[4] == 9);

    uint32_t jump[] = {reg(4,1), jal(0,8), store(2,2,0,0), imm(0x13,4,0,0,9)};
    setup(jump, 4); cpu.regs[1] = 21; cpu.regs[2] = 4;
    in_core_run(&core, M_EX_DIV_CYCLES + 1);
    CHECK(core.stats.flushes == 0 && cpu.regs[4] == 0 && core.stats.retired == 0);
    run();
    CHECK(core.stats.flushes == 1 && core.stats.retired == 3 && cpu.regs[3] == 5 && cpu.regs[4] == 9);
    CHECK(ram[0] == 0 && core.stats.execute_stalls == M_EX_DIV_CYCLES - 1);
}

static void test_run_configuration(void)
{
    uint32_t p[] = {reg(0, 1), store(2, 2, 0, 0), imm(0x13, 4, 0, 0, 9)};
    setup(p, 3);
    core.config.stop_pc = BASE;
    core.config.stop_pc_valid = 1;
    cpu.regs[1] = 21;
    cpu.regs[2] = 4;
    run();

    CHECK(core.halted && !cpu.trapped && cpu.clock == M_EX_MUL_CYCLES + 4);
    CHECK(core.stats.retired == 1 && core.stats.execute_stalls == M_EX_MUL_CYCLES - 1);
    CHECK(cpu.regs[3] == 84 && cpu.regs[4] == 0 && ram[0] == 0);
    run();
    CHECK(cpu.clock == M_EX_MUL_CYCLES + 4 && core.stats.retired == 1 && ram[0] == 0);

    setup(p, 3);
    cpu.regs[1] = 21;
    cpu.regs[2] = 4;
    run();
    CHECK(!cpu.trapped && cpu.clock == M_EX_MUL_CYCLES + 6);
    CHECK(core.stats.retired == 3 && core.stats.execute_stalls == M_EX_MUL_CYCLES - 1);
    CHECK(cpu.regs[3] == 84 && cpu.regs[4] == 9 && ram[0] == 4);
}

static void test_integer(void)
{
    cases = 0;
    test_alu(); test_m(); test_memory(); test_hazards(); test_control(); test_faults();
    test_m_timing();
    test_run_configuration();
    printf("RV64IM: %u directed cases passed\n", cases);
}

static void atomic_setup(const uint32_t *program, size_t count)
{
    setup(program, count);
    cpu.regs[1] = 16;
    cpu.regs[2] = 20;
    ram[16] = 10;
}

static void test_swap_timing(void)
{
    for (unsigned order = 0; order < 4; ++order)
    {
        uint32_t p[] = {amo(1, 3, 1, 2, order), 0x00100213, 0x00200293};
        atomic_setup(p, 3);
        in_core_run(&core, 3);
        CHECK(core.memory.has_data && cpu.clock == 3);
        CPUStage held_ex = core.execute, held_id = core.decode;
        uint64_t held_pc = core.fetch_pc;
        for (unsigned tick = 0; tick < 2; ++tick)
        {
            in_core_run(&core, 1);
            CHECK(ram[16] == 10 && cpu.regs[3] == 0 && core.stats.retired == 0);
            CHECK(core.execute.latch.pc == held_ex.latch.pc);
            CHECK(core.decode.latch.pc == held_id.latch.pc && core.fetch_pc == held_pc);
            CHECK(!core.commit.has_data && core.memory_stalled);
        }
        in_core_run(&core, 1);
        CHECK(ram[16] == 20 && cpu.regs[3] == 0 && core.stats.retired == 0);
        in_core_run(&core, 1);
        CHECK(cpu.regs[3] == 10 && core.stats.retired == 1);
        in_core_run(&core, 100);
        CHECK(!cpu.trapped && core.stats.retired == 3 && cpu.clock == 9);
        CHECK(core.stats.memory_stalls == 2 && core.stats.stalls == 0);
        CHECK(cpu.regs[4] == 1 && cpu.regs[5] == 2);
        in_core_run(&core, 100);
        CHECK(cpu.clock == 9);
    }
    uint32_t p = amo(1, 0, 1, 2, 0);
    atomic_setup(&p, 1);
    in_core_run(&core, 100);
    CHECK(cpu.regs[0] == 0 && ram[16] == 20 && cpu.clock == 7);
}

static uint32_t word(unsigned address)
{
    return (uint32_t)ram[address] | (uint32_t)ram[address+1] << 8 |
           (uint32_t)ram[address+2] << 16 | (uint32_t)ram[address+3] << 24;
}

static void put_word(unsigned address, uint32_t value)
{
    for (unsigned j = 0; j < 4; ++j)
        ram[address+j] = (uint8_t)(value >> (j*8));
}

static void test_amo_values(void)
{
    static const unsigned operations[] = {0, 1, 4, 8, 12, 16, 20, 24, 28};
    static const struct { uint32_t old, operand, expected[9]; } vectors[] = {
        {10, 3, {13, 3, 9, 11, 2, 3, 10, 3, 10}},
        {0xffffffffu, 1, {0, 1, 0xfffffffeu, 0xffffffffu, 1,
                          0xffffffffu, 1, 1, 0xffffffffu}},
        {0x80000000u, 0x7fffffffu,
            {0xffffffffu, 0x7fffffffu, 0xffffffffu, 0xffffffffu, 0,
             0x80000000u, 0x7fffffffu, 0x7fffffffu, 0x80000000u}},
        {0x7fffffffu, 0x80000000u,
            {0xffffffffu, 0x80000000u, 0xffffffffu, 0xffffffffu, 0,
             0x80000000u, 0x7fffffffu, 0x7fffffffu, 0x80000000u}},
        {0x80000000u, 0x80000000u,
            {0, 0x80000000u, 0, 0x80000000u, 0x80000000u,
             0x80000000u, 0x80000000u, 0x80000000u, 0x80000000u}}
    };
    for (unsigned op = 0; op < 9; ++op)
        for (unsigned v = 0; v < sizeof(vectors)/sizeof(vectors[0]); ++v)
            for (unsigned order = 0; order < 4; ++order)
                for (unsigned rd = 0; rd < 4; ++rd)
                {
                    uint32_t p = amo(operations[op], rd, 1, 2, order);
                    atomic_setup(&p, 1);
                    put_word(16, vectors[v].old);
                    cpu.regs[2] = vectors[v].operand;
                    in_core_run(&core, 100);
                    CHECK(!cpu.trapped && cpu.clock == 7 && core.stats.retired == 1);
                    CHECK(word(16) == vectors[v].expected[op]);
                    CHECK(cpu.regs[rd] == (rd ? (uint64_t)(int64_t)(int32_t)vectors[v].old : 0));
                    CHECK(ram[15] == 0 && ram[20] == 0 && core.stats.memory_stalls == 2);
                }
}

static void test_amo_pipeline(void)
{

    uint32_t p[] = {0x01000093, 0x00300113, amo(0, 3, 1, 2, 3),
                    0x00118213, 0x0000a283, 0x0040a223};
    atomic_setup(p, 6);
    in_core_run(&core, 100);
    CHECK(!cpu.trapped && core.stats.retired == 6);
    CHECK(cpu.regs[3] == 10 && cpu.regs[4] == 11 && cpu.regs[5] == 13);
    CHECK(word(16) == 13 && word(20) == 11);

    CHECK(core.stats.stalls == 1 && core.stats.memory_stalls == 2 && cpu.clock == 13);

    uint32_t q[] = {0x0020a023, amo(0, 3, 1, 2, 0), 0x0000a203,
                    amo(0, 5, 1, 2, 0), amo(1, 6, 1, 2, 0)};
    atomic_setup(q, 5);
    in_core_run(&core, 100);
    CHECK(core.stats.retired == 5 && !cpu.trapped);
    CHECK(cpu.regs[3] == 20 && cpu.regs[4] == 40);
    CHECK(cpu.regs[5] == 40 && cpu.regs[6] == 60 && word(16) == 20);
    CHECK(core.stats.memory_stalls == 6 && core.stats.stalls == 0 && cpu.clock == 15);
}

static void test_lr_sc(void)
{
    for (unsigned order = 0; order < 4; ++order)
    {
        uint32_t p[] = {amo(2, 3, 1, 0, order), amo(3, 4, 1, 2, order)};
        atomic_setup(p, 2);
        cpu.regs[4] = 99;
        in_core_run(&core, 3);
        CHECK(!cpu.reservation_valid);
        in_core_run(&core, 1);
        CHECK(cpu.reservation_valid && cpu.reservation_addr == 16);
        CHECK(cpu.regs[3] == 0 && word(16) == 10);
        in_core_run(&core, 1);
        CHECK(cpu.regs[3] == 10 && !cpu.reservation_valid);
        CHECK(cpu.regs[4] == 99 && word(16) == 10 && core.memory_stalled);
        in_core_run(&core, 1);
        CHECK(word(16) == 20 && cpu.regs[4] == 99);
        in_core_run(&core, 1);
        CHECK(cpu.regs[4] == 0 && core.stats.retired == 2 && cpu.clock == 7);
        CHECK(core.stats.memory_stalls == 1 && core.stats.stalls == 0);

        uint32_t sc = amo(3, 3, 1, 2, order);
        atomic_setup(&sc, 1);
        in_core_run(&core, 100);
        CHECK(cpu.regs[3] == 1 && word(16) == 10 && !cpu.reservation_valid);
        CHECK(cpu.clock == 6 && core.stats.retired == 1 && core.stats.memory_stalls == 1);

        uint32_t loop[] = {amo(2, 3, 1, 0, order), 0x00118193,
                           amo(3, 4, 1, 3, order), 0xfe021ae3};
        atomic_setup(loop, 4);
        in_core_run(&core, 100);
        CHECK(!cpu.trapped && core.stats.retired == 4 && cpu.regs[4] == 0);
        CHECK(word(16) == 11 && core.stats.stalls == 2 && core.stats.memory_stalls == 1);
        CHECK(cpu.clock == 11 && !cpu.reservation_valid);
    }

    uint32_t twice[] = {amo(2, 0, 1, 0, 0), amo(3, 0, 1, 2, 0), amo(3, 3, 1, 2, 0)};
    atomic_setup(twice, 3);
    in_core_run(&core, 100);
    CHECK(cpu.regs[0] == 0 && cpu.regs[3] == 1 && word(16) == 20);
    CHECK(core.stats.retired == 3 && !cpu.reservation_valid);

    uint32_t replace[] = {amo(2, 3, 1, 0, 0), amo(2, 4, 6, 0, 0),
                          amo(3, 5, 1, 2, 0), amo(3, 7, 6, 2, 0)};
    atomic_setup(replace, 4);
    cpu.regs[6] = 20;
    put_word(20, 30);
    in_core_run(&core, 100);
    CHECK(cpu.regs[3] == 10 && cpu.regs[4] == 30);
    CHECK(cpu.regs[5] == 1 && cpu.regs[7] == 1);
    CHECK(word(16) == 10 && word(20) == 30 && !cpu.reservation_valid);

    for (unsigned rd = 0; rd < 4; ++rd)
    {
        uint32_t lr = amo(2, rd, 1, 0, 0);
        atomic_setup(&lr, 1);
        in_core_run(&core, 100);
        CHECK(cpu.regs[rd] == (rd ? 10u : 0u));
        CHECK(cpu.reservation_addr == 16 && cpu.reservation_valid && cpu.clock == 5);
        uint32_t pair[] = {amo(2, 0, 1, 0, 0), amo(3, rd, 1, 2, 0)};
        atomic_setup(pair, 2);
        in_core_run(&core, 100);
        CHECK(cpu.regs[rd] == 0 && word(16) == 20 && !cpu.reservation_valid);
    }
}

static void test_reservation_writes(void)
{
    for (unsigned f3 = 0; f3 < 3; ++f3)
        for (unsigned offset = 0; offset < 8; offset += 1u << f3)
        {
            uint32_t p[] = {amo(2, 3, 1, 0, 0), store(f3, 2, 1, offset),
                            amo(3, 4, 1, 2, 0)};
            atomic_setup(p, 3);
            in_core_run(&core, 100);
            CHECK(!cpu.trapped && core.stats.retired == 3);
            CHECK(cpu.regs[4] == (offset < 4 ? 1u : 0u));
            CHECK(!cpu.reservation_valid);
        }
    const unsigned ops[] = {0, 1, 4, 8, 12, 16, 20, 24, 28};
    for (unsigned op = 0; op < 9; ++op)
        for (unsigned overlap = 0; overlap < 2; ++overlap)
        {
            uint32_t p[] = {amo(2, 3, 1, 0, 0), amo(ops[op], 0, 6, 2, 0),
                            amo(3, 4, 1, 2, 0)};
            atomic_setup(p, 3);
            cpu.regs[6] = overlap ? 16 : 20;
            cpu.regs[2] = 10;
            in_core_run(&core, 100);
            CHECK(!cpu.trapped && core.stats.retired == 3);
            CHECK(cpu.regs[4] == overlap && !cpu.reservation_valid);
        }
}

static void check_fault(uint32_t instruction, uint32_t address, uint32_t cause, uint32_t value)
{
    uint32_t p[] = {0x00700293, instruction, store(2, 2, 0, 16), 0x00900313};
    atomic_setup(p, 4);
    cpu.regs[1] = address;
    cpu.reservation_width = 4; cpu.reservation_valid = 1;
    cpu.reservation_addr = 16;
    uint8_t before[sizeof(ram)];
    memcpy(before, ram, sizeof(ram));
    in_core_run(&core, 100);
    CHECK(cpu.trapped && core.halted && cpu.trap_cause == cause);
    CHECK(cpu.trap_pc == BASE + 4 && cpu.trap_value == value);
    CHECK(cpu.regs[5] == 7 && core.stats.retired == 1 && cpu.regs[3] == 0 && cpu.regs[6] == 0);
    CHECK(!memcmp(before, ram, sizeof(ram)) && core.stats.memory_stalls == 0);
    CHECK(cpu.reservation_valid && cpu.reservation_addr == 16);
    uint64_t stopped = cpu.clock;
    in_core_run(&core, 100);
    CHECK(cpu.clock == stopped);
}

static void test_atomic_faults(void)
{
    const unsigned ops[] = {0, 1, 2, 3, 4, 8, 12, 16, 20, 24, 28};
    for (unsigned op = 0; op < 11; ++op)
        for (unsigned order = 0; order < 4; ++order)
        {
            uint32_t p = amo(ops[op], 3, 1, ops[op] == 2 ? 0 : 2, order);
            for (unsigned offset = 1; offset < 4; ++offset)
                check_fault(p, 16 + offset, ops[op] == 2 ? 4 : 6, 16 + offset);
            check_fault(p, 64, ops[op] == 2 ? 5 : 7, 64);
            check_fault(p, 0xfffffffcu, ops[op] == 2 ? 5 : 7, 0xfffffffcu);
            for (unsigned f3 = 0; f3 < 8; ++f3)
                if (f3 != 2 && f3 != 3)
                {
                    uint32_t bad = (p & ~(7u << 12)) | f3 << 12;
                    check_fault(bad, 16, 2, bad);
                }
        }
    for (unsigned f5 = 0; f5 < 32; ++f5)
    {
        int legal = 0;
        for (unsigned i = 0; i < 11; ++i) legal |= f5 == ops[i];
        if (!legal)
        {
            uint32_t bad = amo(f5, 3, 1, 2, 0);
            check_fault(bad, 16, 2, bad);
        }
    }
    for (unsigned rs2 = 1; rs2 < 32; ++rs2)
    {
        uint32_t bad = amo(2, 3, 1, rs2, 0);
        check_fault(bad, 16, 2, bad);
    }

    check_fault(amo(1, 0, 1, 2, 0), 1, 6, 1);
    uint32_t sc = amo(3, 3, 1, 2, 0);
    atomic_setup(&sc, 1);
    cpu.regs[1] = 64;
    in_core_run(&core, 100);
    CHECK(cpu.trapped && cpu.trap_cause == 7 && core.stats.retired == 0);
    uint32_t lr = amo(2, 3, 1, 0, 0);
    atomic_setup(&lr, 1);
    core.data = NULL;
    in_core_run(&core, 100);
    CHECK(cpu.trapped && cpu.trap_cause == 5 && !cpu.reservation_valid);
}

static void test_flush_and_resume(void)
{
    const unsigned ops[] = {1, 2, 3};
    for (unsigned j = 0; j < 3; ++j)
    {
        uint32_t a = amo(ops[j], 3, 1, ops[j] == 2 ? 0 : 2, 0);
        uint32_t p[] = {0x0080006f, a, 0x00700293};
        atomic_setup(p, 3);
        cpu.reservation_width = 4; cpu.reservation_valid = 1;
        cpu.reservation_addr = 20;
        in_core_run(&core, 100);
        CHECK(!cpu.trapped && core.stats.retired == 2 && core.stats.flushes == 1);
        CHECK(word(16) == 10 && cpu.regs[3] == 0 && cpu.regs[5] == 7);
        CHECK(cpu.reservation_valid && cpu.reservation_addr == 20 && core.stats.memory_stalls == 0);

        uint32_t q[] = {0x00000073, a};
        atomic_setup(q, 2);
        in_core_run(&core, 100);
        CHECK(cpu.trapped && core.stats.retired == 0 && core.stats.memory_stalls == 0);
        CHECK(word(16) == 10 && !cpu.reservation_valid);

        uint32_t fault[] = {0x00102403, a};
        atomic_setup(fault, 2);
        in_core_run(&core, 100);
        CHECK(cpu.trapped && cpu.trap_cause == 4 && core.stats.retired == 0);
        CHECK(word(16) == 10 && !cpu.reservation_valid && core.stats.memory_stalls == 0);
    }

    uint32_t p[] = {amo(0, 3, 1, 2, 0), 0x0080006f, amo(1, 4, 1, 2, 0), 0x00700293};
    atomic_setup(p, 4);
    in_core_run(&core, 100);
    CHECK(!cpu.trapped && core.stats.retired == 3 && core.stats.flushes == 1);
    CHECK(word(16) == 30 && cpu.regs[3] == 10 && cpu.regs[4] == 0);

    uint32_t q[] = {amo(0, 3, 1, 2, 0), 0x00000073, amo(0, 4, 1, 2, 0)};
    atomic_setup(q, 3);
    in_core_run(&core, 100);
    CHECK(cpu.trapped && cpu.trap_cause == 11 && cpu.trap_pc == BASE + 4);
    CHECK(core.stats.retired == 1 && word(16) == 30 && cpu.regs[3] == 10 && cpu.regs[4] == 0);

    uint32_t r[] = {amo(2, 3, 1, 0, 0), amo(3, 4, 1, 2, 0),
                    amo(0, 5, 1, 2, 0), 0x0000a303};
    atomic_setup(r, 4);
    in_core_run(&core, 100);
    RISCVSIMCPUState expected_cpu = cpu;
    uint64_t cycles = cpu.clock, mem_stalls = core.stats.memory_stalls;
    uint8_t expected_ram[sizeof(ram)];
    memcpy(expected_ram, ram, sizeof(ram));
    for (uint64_t split = 0; split <= cycles; ++split)
    {
        atomic_setup(r, 4);
        in_core_run(&core, split);
        in_core_run(&core, 100);
        CHECK(cpu.clock == cycles && core.stats.memory_stalls == mem_stalls && core.stats.retired == 4);
        CHECK(!memcmp(cpu.regs, expected_cpu.regs, sizeof(cpu.regs)));
        CHECK(cpu.reservation_valid == expected_cpu.reservation_valid && !cpu.trapped);
        CHECK(!memcmp(expected_ram, ram, sizeof(ram)));
    }
}

static void test_ram_boundaries(void)
{
    const unsigned ops[] = {1, 2, 3};
    for (unsigned i = 0; i < 3; ++i)
    {
        uint32_t p = amo(ops[i], 3, 1, ops[i] == 2 ? 0 : 2, 0);
        for (unsigned address = 0; address <= 60; address += 60)
        {
            atomic_setup(&p, 1);
            cpu.regs[1] = address;
            cpu.reservation_width = 4; cpu.reservation_valid = 1;
            cpu.reservation_addr = address;
            put_word(address, 0x89abcdefu);
            in_core_run(&core, 100);
            CHECK(!cpu.trapped && core.stats.retired == 1);
            CHECK(cpu.regs[3] == (ops[i] == 3 ? 0u : UINT64_C(0xffffffff89abcdef)));
            CHECK(word(address) == (ops[i] == 2 ? 0x89abcdefu : 20u));
        }
        atomic_setup(&p, 1);
        core.data_size = 18;
        in_core_run(&core, 100);
        CHECK(cpu.trapped && cpu.trap_cause == (ops[i] == 2 ? 5u : 7u));
        CHECK(word(16) == 10 && !cpu.reservation_valid && core.stats.retired == 0);
    }
}

static void test_atomic(void)
{
    cases = 0;
    test_swap_timing();
    test_amo_values();
    test_amo_pipeline();
    test_lr_sc();
    test_reservation_writes();
    test_atomic_faults();
    test_flush_and_resume();
    test_ram_boundaries();
    printf("RV64A: %u directed cases passed\n", cases);
}

static void reset(uint32_t priv)
{
    memset(&cpu, 0, sizeof(cpu));
    cpu.priv = priv;
    cases++;
}

static void test_csrs(void)
{
    cases = 0;
    uint64_t v;

    reset(PRIV_M);
    CHECK(csr_access(&cpu, CSR_MSCRATCH, CSR_F3_RW, 1, 0x1234, &v) == 0 && v == 0);
    CHECK(csr_read(&cpu, CSR_MSCRATCH, &v) == 0 && v == 0x1234);

    CHECK(csr_access(&cpu, CSR_MSCRATCH, CSR_F3_RS, 1, 0x00f0, &v) == 0 && v == 0x1234);
    CHECK(csr_read(&cpu, CSR_MSCRATCH, &v) == 0 && v == 0x12f4);
    CHECK(csr_access(&cpu, CSR_MSCRATCH, CSR_F3_RC, 1, 0x0010, &v) == 0 && v == 0x12f4);
    CHECK(csr_read(&cpu, CSR_MSCRATCH, &v) == 0 && v == 0x12e4);

    CHECK(csr_access(&cpu, CSR_MSCRATCH, CSR_F3_RS, 0, 0, &v) == 0 && v == 0x12e4);
    CHECK(csr_read(&cpu, CSR_MSCRATCH, &v) == 0 && v == 0x12e4);
    CHECK(csr_access(&cpu, CSR_MSCRATCH, CSR_F3_RWI, 0, 7, &v) == 0 && v == 0x12e4);
    CHECK(csr_read(&cpu, CSR_MSCRATCH, &v) == 0 && v == 7);

    CHECK(csr_access(&cpu, CSR_MSCRATCH, CSR_F3_RSI, 0, 0, &v) == 0 && v == 7);
    CHECK(csr_access(&cpu, CSR_MSCRATCH, CSR_F3_RSI, 8, 8, &v) == 0 && v == 7);
    CHECK(csr_read(&cpu, CSR_MSCRATCH, &v) == 0 && v == 15);
    CHECK(csr_access(&cpu, CSR_MSCRATCH, CSR_F3_RCI, 1, 1, &v) == 0 && v == 15);
    CHECK(csr_read(&cpu, CSR_MSCRATCH, &v) == 0 && v == 14);

    reset(PRIV_M);
    CHECK(csr_read(&cpu, CSR_CYCLE, &v) == 0);
    CHECK(csr_access(&cpu, CSR_CYCLE, CSR_F3_RW, 1, 1, &v) == -1);
    CHECK(csr_access(&cpu, CSR_CYCLE, CSR_F3_RS, 1, 1, &v) == -1);
    CHECK(csr_access(&cpu, CSR_CYCLE, CSR_F3_RS, 0, 0, &v) == 0);

    reset(PRIV_M);
    CHECK(csr_read(&cpu, CSR_MISA, &v) == 0 && v == MISA_VALUE);
    CHECK((v & 1u) != 0);
    CHECK(csr_read(&cpu, CSR_MHARTID, &v) == 0 && v == 0);
    CHECK(csr_access(&cpu, CSR_MVENDORID, CSR_F3_RW, 1, 0, &v) == -1);

    reset(PRIV_U);
    CHECK(csr_read(&cpu, CSR_MSTATUS, &v) == -1);
    CHECK(csr_access(&cpu, CSR_MSCRATCH, CSR_F3_RW, 1, 1, &v) == -1);

    CHECK(csr_read(&cpu, CSR_CYCLE, &v) == -1);
    cpu.csr[CSR_MCOUNTEREN] = COUNTER_CYCLE | COUNTER_INSTRET;
    cpu.csr[CSR_SCOUNTEREN] = COUNTER_CYCLE | COUNTER_INSTRET;
    CHECK(csr_read(&cpu, CSR_CYCLE, &v) == 0);
    CHECK(csr_read(&cpu, CSR_INSTRET, &v) == 0);
    CHECK(csr_read(&cpu, CSR_TIME, &v) == -1);

    reset(PRIV_S);
    CHECK(csr_access(&cpu, CSR_SSCRATCH, CSR_F3_RW, 1, 0xabc, &v) == 0);
    CHECK(csr_read(&cpu, CSR_SSCRATCH, &v) == 0 && v == 0xabc);
    CHECK(csr_read(&cpu, CSR_MSCRATCH, &v) == -1);

    reset(PRIV_M);
    CHECK(csr_access(&cpu, CSR_MISA, CSR_F3_RWI, 0, 0, &v) == 0 && v == MISA_VALUE);
    CHECK(csr_read(&cpu, CSR_MISA, &v) == 0 && v == MISA_VALUE);

    reset(PRIV_M);
    cpu.clock = UINT64_C(0x123456789abcdef0);
    cpu.instret = UINT64_C(0xfedcba9876543210);
    CHECK(csr_read(&cpu, CSR_CYCLE, &v) == 0 && v == cpu.clock);
    CHECK(csr_read(&cpu, CSR_INSTRET, &v) == 0 && v == cpu.instret);
    CHECK(csr_read(&cpu, CSR_CYCLEH, &v) == -1);
    CHECK(csr_read(&cpu, CSR_TIMEH, &v) == -1);
    CHECK(csr_read(&cpu, CSR_INSTRETH, &v) == -1);
    CHECK((MISA_VALUE >> 62) == 2);
    CHECK(csr_access(&cpu, CSR_MSCRATCH, CSR_F3_RW, 1, UINT64_MAX, &v) == 0);
    CHECK(csr_read(&cpu, CSR_MSCRATCH, &v) == 0 && v == UINT64_MAX);
    csr_store(&cpu, CSR_MEPC, UINT64_C(0x1234567800001003));
    CHECK(cpu.csr[CSR_MEPC] == UINT64_C(0x1234567800001000));
    printf("CSR: %u directed cases passed\n", cases);
}

static void run_trap_program(const uint32_t *words, size_t count)
{
    in_core_init(&core, &cpu, &(CoreSetup){.program = words,
                                           .count = count,
                                           .base = BASE,
                                           .entry = BASE});
    in_core_run(&core, 200);
}

static void test_trap_entry_and_return(void)
{
    const uint32_t program[] = {
        0x00000297,
        imm(0x13, 5, 0, 5, 20),
        csr(CSR_F3_RW, 0, 5, CSR_MTVEC),
        0x00100073,
        jal(0, 24),
        csr(CSR_F3_RS, 1, 0, CSR_MEPC),
        csr(CSR_F3_RS, 2, 0, CSR_MCAUSE),
        imm(0x13, 1, 0, 1, 4),
        csr(CSR_F3_RW, 0, 1, CSR_MEPC),
        0x30200073,
        imm(0x13, 7, 0, 0, 7),
    };
    run_trap_program(program, sizeof(program) / sizeof(program[0]));

    CHECK(!cpu.trapped && in_core_finished(&core));
    CHECK(core.stats.retired == 10);
    CHECK(cpu.priv == PRIV_M);
    CHECK(cpu.csr[CSR_MTVEC] == BASE + 20);
    CHECK(cpu.csr[CSR_MEPC] == BASE + 16 && cpu.csr[CSR_MCAUSE] == 3);
    CHECK(cpu.csr[CSR_MTVAL] == BASE + 12);
    CHECK(cpu.regs[1] == BASE + 16 && cpu.regs[2] == 3);
    CHECK(cpu.regs[7] == 7);

    CHECK(cpu.csr[CSR_MSTATUS] == MSTATUS_MPIE);
    cases++;
}

static void test_status_stack(void)
{
    const uint32_t program[] = {
        csr(CSR_F3_RSI, 0, 8, CSR_MSTATUS),
        0x00000297,
        imm(0x13, 5, 0, 5, 16),
        csr(CSR_F3_RW, 0, 5, CSR_MTVEC),
        0x00100073,
        csr(CSR_F3_RS, 3, 0, CSR_MSTATUS),
        csr(CSR_F3_RS, 4, 0, CSR_MEPC),
        imm(0x13, 4, 0, 4, 24),
        csr(CSR_F3_RW, 0, 4, CSR_MEPC),
        0x30200073,
        csr(CSR_F3_RS, 5, 0, CSR_MSTATUS),
        imm(0x13, 6, 0, 0, 6),
    };
    run_trap_program(program, sizeof(program) / sizeof(program[0]));

    CHECK(!cpu.trapped && in_core_finished(&core));

    CHECK(cpu.regs[3] == (MSTATUS_MPP | MSTATUS_MPIE));
    CHECK(cpu.regs[4] == BASE + 40);

    CHECK(cpu.regs[5] == (MSTATUS_MIE | MSTATUS_MPIE));
    CHECK(cpu.priv == PRIV_M);
    cases++;
}

static void test_write_masks(void)
{
    const uint32_t program[] = {
        imm(0x13, 5, 0, 0, -1),
        csr(CSR_F3_RW, 0, 5, CSR_MSTATUS),
        csr(CSR_F3_RW, 0, 5, CSR_MTVEC),
        csr(CSR_F3_RW, 0, 5, CSR_MEPC),
        csr(CSR_F3_RS, 1, 0, CSR_MSTATUS),
        csr(CSR_F3_RS, 2, 0, CSR_MTVEC),
        csr(CSR_F3_RS, 3, 0, CSR_MEPC),
    };
    run_trap_program(program, sizeof(program) / sizeof(program[0]));

    CHECK(!cpu.trapped && in_core_finished(&core));
    CHECK(cpu.regs[1] == MSTATUS_MASK);
    CHECK(cpu.regs[2] == ~MTVEC_MODE_MASK);
    CHECK(cpu.regs[3] == MEPC_MASK);
    cases++;
}

static void test_traps(void)
{
    cases = 0;
    test_trap_entry_and_return();
    test_status_stack();
    test_write_masks();
    test_privileged_modes();
    printf("TRAPS: %u directed cases passed\n", cases);
}

int main(void)
{
    priv_demo = getenv("PRIV_DEMO") != NULL;
    test_integer(); test_atomic(); test_csrs(); test_traps();
    test_forwarding(); test_branch_prediction();
    return 0;
}

#else
int main(void)
{
    priv_demo = getenv("PRIV_DEMO") != NULL;
    alu(reg(0,0), UINT32_MAX, 1, 0);
    alu(reg(1,0), 1, 33, 2);
    alu(reg(5,32), 0x80000000, 31, UINT32_MAX);
    alu(reg(2,0), 0x80000000, 1, 1);
    alu(imm(0x13,3,0,1,-2048), 2047, 0, UINT32_MAX);
    alu(0xabcde1b7, 0, 0, 0xabcde000);
    const uint32_t values[] = {0,1,2,3,0x7fffffff,0x80000000,0x80000001,0xfffffffd,UINT32_MAX};
    for (unsigned x=0; x<sizeof(values)/sizeof(values[0]); x++)
        for (unsigned y=0; y<sizeof(values)/sizeof(values[0]); y++) {
            uint32_t a=values[x], b=values[y];
            int64_t sa=(int64_t)a - (a>>31 ? INT64_C(0x100000000) : 0);
            int64_t sb=(int64_t)b - (b>>31 ? INT64_C(0x100000000) : 0);
            uint32_t expected[]={a*b,(uint32_t)((uint64_t)(sa*sb)>>32),
                (uint32_t)((uint64_t)(sa*(int64_t)b)>>32),
                (uint32_t)(((uint64_t)a*b)>>32),
                b ? (uint32_t)(sa/sb) : UINT32_MAX, b ? a/b : UINT32_MAX,
                b ? (uint32_t)(sa%sb) : a, b ? a%b : a};
            for(unsigned f=0; f<8; f++) alu(reg(f,1),a,b,expected[f]);
        }
    const uint32_t bad[]={imm(0x13,3,1,0,32),imm(3,3,3,0,0),imm(3,3,6,0,0),
        store(3,1,0,0),imm(0x1b,3,0,0,1),reg(0,0)+8,amo(0,3,1,2,0)|(1u<<12)};
    for(unsigned i=0;i<sizeof(bad)/sizeof(bad[0]);i++) {
        setup(&bad[i],1); run();
        CHECK(cpu.trapped && cpu.trap_cause==2 && core.stats.retired==0);
    }
    uint32_t program[]={store(2,2,1,0),imm(3,3,2,1,0),amo(2,4,1,0,0),
                        amo(3,5,1,2,0),amo(3,6,1,2,0)};
    setup(program,5); cpu.regs[1]=16; cpu.regs[2]=UINT32_MAX; run();
    CHECK(!cpu.trapped && cpu.regs[3]==UINT32_MAX && cpu.regs[4]==UINT32_MAX);
    CHECK(cpu.regs[5]==0 && cpu.regs[6]==1 && core.stats.retired==5);
    uint32_t branch_program[]={branch(4,8),imm(0x13,3,0,0,9),imm(0x13,4,0,0,7)};
    setup(branch_program,3); cpu.regs[1]=UINT32_MAX; cpu.regs[2]=1; run();
    CHECK(cpu.regs[3]==0 && cpu.regs[4]==7 && core.stats.flushes==1);
    uint64_t value;
    CHECK(csr_read(&cpu,CSR_MISA,&value)==0 && value==UINT32_C(0x40001101));
    cpu.clock=UINT64_C(0x123456789abcdef0);
    CHECK(csr_read(&cpu,CSR_CYCLE,&value)==0 && value==0x9abcdef0);
    CHECK(csr_read(&cpu,CSR_CYCLEH,&value)==0 && value==0x12345678);
    csr_store(&cpu,CSR_MSCRATCH,UINT64_MAX);
    CHECK(csr_read(&cpu,CSR_MSCRATCH,&value)==0 && value==UINT32_MAX);
    test_privileged_modes();
    test_forwarding(); test_branch_prediction();
    printf("RV32IMA: %u directed cases passed (incl. privileged modes)\n",cases);
    return 0;
}
#endif
