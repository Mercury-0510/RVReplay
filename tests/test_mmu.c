#include "test_util.h"
#include "core/csr.h"
#include "core/mmu.h"
#include "core/opcodes.h"
#include "system/machine.h"

static SimMemory memory;
static SimMachine machine;
static unsigned cases;

enum { RAM_SIZE = 0x40000, V = 1, R = 2, W = 4, X = 8, U = 16, A = 64, D = 128 };
static const uint64_t ROOT = BASE + 0x1000;
static const uint64_t CODE = BASE + 0x10000;
static const uint64_t DATA = BASE + 0x18000;
#if RISCV_XLEN == 64
static uint64_t next_table;
#endif

static uint64_t read_phys(uint64_t address, unsigned width)
{
    uint64_t value;
    SimBus bus = sim_memory_bus(&memory);
    CHECK(bus.read(bus.opaque, address, width, &value) == 0);
    return value;
}

static void write_phys(uint64_t address, unsigned width, uint64_t value)
{
    SimBus bus = sim_memory_bus(&memory);
    CHECK(bus.write(bus.opaque, address, width, value) == 0);
}

static void reset(void)
{
    sim_memory_end(&memory);
    CHECK(sim_memory_init(&memory, BASE, RAM_SIZE) == 0);
    sim_machine_init(&machine, &memory, &(SimMachineSetup){
        .base = BASE, .entry = CODE, .count = RAM_SIZE / 4,
        .config = {.unrestricted_fetch = 1}});
    machine.cpu.priv = PRIV_S;
    csr_store(&machine.cpu, CSR_PMPADDR0, PMPADDR_MASK);
    csr_store(&machine.cpu, CSR_PMPCFG0, 15);
#if RISCV_XLEN == 64
    next_table = BASE + 0x2000;
#endif
    cases++;
}

static void run_at(uint64_t entry, unsigned instructions)
{
    machine.core.fetch_pc = entry;
    machine.core.config.stop_pc = entry + (instructions - 1) * 4;
    machine.core.config.stop_pc_valid = 1;
}

static void test_csr_and_fence(void)
{
    reset();
    machine.cpu.priv = PRIV_M;
    csr_store(&machine.cpu, CSR_SATP, SATP_MODE_SV39 | (UINT64_C(0xffff) << 44) | (ROOT >> 12));
#if RISCV_XLEN == 64
    CHECK(machine.cpu.csr[CSR_SATP] == (SATP_MODE_SV39 | (ROOT >> 12)));
    csr_store(&machine.cpu, CSR_SATP, UINT64_C(9) << 60);
    CHECK(machine.cpu.csr[CSR_SATP] == (SATP_MODE_SV39 | (ROOT >> 12)));
#else
    CHECK(machine.cpu.csr[CSR_SATP] == 0);
#endif
    csr_store(&machine.cpu, CSR_SATP, 1234);
    CHECK(machine.cpu.csr[CSR_SATP] == 0);
    machine.cpu.priv = PRIV_S;
    csr_store(&machine.cpu, CSR_MSTATUS, MSTATUS_TVM);
    uint64_t old;
    CHECK(csr_access(&machine.cpu, CSR_SATP, CSR_F3_RS, 0, 0, &old) != 0);
    CHECK(csr_access(&machine.cpu, CSR_SATP, CSR_F3_RW, 1, 0, &old) != 0);
    machine.cpu.priv = PRIV_M;
    CHECK(csr_access(&machine.cpu, CSR_SATP, CSR_F3_RS, 0, 0, &old) == 0);

    const unsigned privileges[] = {PRIV_M, PRIV_S, PRIV_U, PRIV_S};
    for (unsigned i = 0; i < 4; ++i)
    {
        reset();
        machine.cpu.priv = privileges[i];
        if (i == 3)
            csr_store(&machine.cpu, CSR_MSTATUS, MSTATUS_TVM);
        uint32_t fence = INSN_SFENCE_VMA | (1u << 15) | (2u << 20);
        write_phys(CODE, 4, fence);
        run_at(CODE, 1);
        SimMachineResult result = sim_machine_run(&machine, 100);
        if (i >= 2)
        {
            CHECK(result == SIM_MACHINE_TRAP && machine.cpu.trap_cause == 2);
            CHECK(machine.cpu.trap_value == fence && machine.core.stats.retired == 0);
        }
        else
            CHECK(result == SIM_MACHINE_COMPLETE && machine.core.stats.retired == 1);
    }

    for (unsigned i = 0; i < 2; ++i)
    {
        reset();
        machine.cpu.priv = PRIV_M;
        csr_store(&machine.cpu, CSR_MSTATUS, MSTATUS_MPRV | MSTATUS_SPP |
                   ((uint64_t)PRIV_S << MSTATUS_MPP_SHIFT));
        machine.cpu.csr[CSR_MEPC] = CODE + 4;
        machine.cpu.csr[CSR_SEPC] = CODE + 4;
        write_phys(CODE, 4, i ? INSN_SRET : INSN_MRET);
        run_at(CODE, 1);
        CHECK(sim_machine_run(&machine, 100) == SIM_MACHINE_COMPLETE);
        CHECK(machine.cpu.priv == PRIV_S && !(machine.cpu.csr[CSR_MSTATUS] & MSTATUS_MPRV));
    }

    reset();
    csr_store(&machine.cpu, CSR_SATP, 0);
    uint64_t pa;
    CHECK(mmu_translate(&machine.core, DATA, 8, MMU_LOAD, 1, &pa) == 0 && pa == DATA);
    CHECK(read_phys(DATA, 8) == 0);

    reset();
    write_phys(CODE, 4, imm(0x13, 7, 0, 0, 27));
    sim_machine_init(&machine, &memory, &(SimMachineSetup){
        .entry = CODE, .config = {.unrestricted_fetch = 1, .stop_pc = CODE, .stop_pc_valid = 1}});
    CHECK(sim_machine_run(&machine, 100) == SIM_MACHINE_COMPLETE && machine.cpu.regs[7] == 27);
}

#if RISCV_XLEN == 64
static uint64_t table_page(void)
{
    uint64_t result = next_table;
    next_table += 4096;
    CHECK(next_table <= CODE);
    return result;
}

static uint64_t pte_value(uint64_t pa, uint64_t flags)
{
    return ((pa >> 12) << 10) | V | flags;
}

static uint64_t map_page(uint64_t root, uint64_t va, uint64_t pa, int leaf, uint64_t flags)
{
    uint64_t table = root;
    for (int level = 2; level >= leaf; --level)
    {
        uint64_t address = table + ((va >> (12 + 9 * level)) & 511u) * 8;
        if (level == leaf)
        {
            write_phys(address, 8, pte_value(pa, flags));
            return address;
        }
        uint64_t pte = read_phys(address, 8);
        if (!(pte & V))
        {
            pte = pte_value(table_page(), 0);
            write_phys(address, 8, pte);
        }
        table = (pte >> 10) << 12;
    }
    CHECK(0);
    return 0;
}

static void paging(uint64_t root)
{
    csr_store(&machine.cpu, CSR_SATP, SATP_MODE_SV39 | (root >> 12));
}

static void test_page_sizes_and_addresses(void)
{
    const uint64_t addresses[] = {UINT64_C(0x40000000), UINT64_C(0x200000),
                                 UINT64_C(0x40000), UINT64_C(0xffffffc000004000),
                                 UINT64_C(0x3ffffff000)};
    const int levels[] = {2, 1, 0, 0, 0};
    for (unsigned i = 0; i < 5; ++i)
    {
        reset();
        uint64_t physical = i < 2 ? BASE : DATA;
        uint64_t offset = i < 2 ? 0x18400 : 0x400;
        uint64_t pte = map_page(ROOT, addresses[i], physical, levels[i], R | W | X);
        paging(ROOT);
        for (unsigned width = 1; width <= 8; width *= 2)
        {
            uint64_t pa;
            CHECK(mmu_translate(&machine.core, addresses[i] + offset, width, MMU_LOAD, 0, &pa) == 0);
            CHECK(pa == physical + offset);
        }
        CHECK(!(read_phys(pte, 8) & (A | D)));
        uint64_t pa;
        CHECK(mmu_translate(&machine.core, addresses[i] + offset, 8, MMU_LOAD, 1, &pa) == 0);
        uint64_t reads = memory.reads;
        CHECK(mmu_translate(&machine.core, addresses[i] + offset + 8, 8, MMU_LOAD, 1, &pa) == 0);
        CHECK(pa == physical + offset + 8 && memory.reads == reads);
        if (levels[i])
        {
            CHECK(mmu_translate(&machine.core, addresses[i] + offset + 4096, 8,
                                MMU_LOAD, 1, &pa) == 0);
            CHECK(pa == physical + offset + 4096 && memory.reads == reads + 3u - levels[i]);
        }
    }
    reset();
    paging(ROOT);
    uint64_t pa;
    CHECK(mmu_translate(&machine.core, UINT64_C(0x4000000000), 4, MMU_FETCH, 1, &pa) == 12);
    CHECK(mmu_translate(&machine.core, UINT64_C(0xffffff8000000000), 8, MMU_LOAD, 1, &pa) == 13);
    CHECK(mmu_translate(&machine.core, UINT64_C(0x4000000000), 8, MMU_STORE, 1, &pa) == 15);
}

static void test_pte_validation(void)
{
    const uint64_t bad_flags[] = {W, R | (UINT64_C(1) << 54), R | (UINT64_C(1) << 63)};
    for (unsigned i = 0; i < 3; ++i)
    {
        reset();
        map_page(ROOT, 0x40000, DATA, 0, bad_flags[i]);
        paging(ROOT);
        uint64_t pa;
        CHECK(mmu_translate(&machine.core, 0x40000, 8, MMU_LOAD, 1, &pa) == 13);
    }
    for (unsigned bit = U; bit <= D; bit *= 2)
    {
        if (bit == 32)
            continue;
        reset();
        map_page(ROOT, 0x40000, DATA, 0, R);
        write_phys(ROOT, 8, read_phys(ROOT, 8) | bit);
        paging(ROOT);
        uint64_t pa;
        CHECK(mmu_translate(&machine.core, 0x40000, 8, MMU_LOAD, 1, &pa) == 13);
    }
    for (int level = 1; level <= 2; ++level)
    {
        reset();
        map_page(ROOT, 0, BASE + 4096, level, R);
        paging(ROOT);
        uint64_t pa;
        CHECK(mmu_translate(&machine.core, 0x18000, 8, MMU_LOAD, 1, &pa) == 13);
    }
    reset();
    map_page(ROOT, 0x40000, DATA, 0, 0); /* Non-leaf at level zero. */
    paging(ROOT);
    uint64_t pa;
    CHECK(mmu_translate(&machine.core, 0x40000, 8, MMU_LOAD, 1, &pa) == 13);
    reset();
    uint64_t pte = map_page(ROOT, 0x40000, DATA, 0, R | 0x300); /* RSW ignored. */
    paging(ROOT);
    CHECK(mmu_translate(&machine.core, 0x40000, 8, MMU_LOAD, 1, &pa) == 0);
    CHECK((read_phys(pte, 8) & 0x300) == 0x300);
}

static void test_permissions(void)
{
    const struct
    {
        unsigned flags, priv;
        uint64_t status;
        MmuAccess access;
        int cause;
    } checks[] = {
        {R | U, PRIV_U, 0, MMU_LOAD, 0},
        {R, PRIV_U, 0, MMU_LOAD, 13},
        {R | U, PRIV_S, 0, MMU_LOAD, 13},
        {R | U, PRIV_S, MSTATUS_SUM, MMU_LOAD, 0},
        {R | W | U, PRIV_S, MSTATUS_SUM, MMU_STORE, 0},
        {R | X | U, PRIV_S, MSTATUS_SUM, MMU_FETCH, 12},
        {X, PRIV_S, 0, MMU_FETCH, 0},
        {X | U, PRIV_U, 0, MMU_LOAD, 13},
        {X | U, PRIV_U, MSTATUS_MXR, MMU_LOAD, 0},
        {X, PRIV_S, MSTATUS_MXR, MMU_LOAD, 0},
        {R, PRIV_S, 0, MMU_FETCH, 12},
        {R, PRIV_S, 0, MMU_STORE, 15},
        {R | W, PRIV_S, 0, MMU_AMO, 0},
        {R | X, PRIV_S, MSTATUS_MXR, MMU_AMO, 15}
    };
    for (unsigned i = 0; i < sizeof(checks) / sizeof(checks[0]); ++i)
    {
        reset();
        uint64_t pte = map_page(ROOT, 0x40000, DATA, 0, checks[i].flags);
        paging(ROOT);
        machine.cpu.priv = checks[i].priv;
        csr_store(&machine.cpu, CSR_MSTATUS, checks[i].status);
        uint64_t pa;
        CHECK(mmu_translate(&machine.core, 0x40000, 8, checks[i].access, 1, &pa) == checks[i].cause);
        if (checks[i].cause)
            CHECK(!(read_phys(pte, 8) & (A | D)));
    }
}

static void test_tlb_permissions(void)
{
    const uint64_t va = UINT64_C(0xffffffc000040000);
    uint64_t pa;
    reset();
    map_page(ROOT, va, DATA, 0, X | U | A);
    paging(ROOT);
    machine.cpu.priv = PRIV_U;
    csr_store(&machine.cpu, CSR_MSTATUS, MSTATUS_MXR);
    uint64_t reads = memory.reads;
    CHECK(mmu_translate(&machine.core, va, 4, MMU_FETCH, 1, &pa) == 0 && pa == DATA);
    CHECK(memory.reads == reads + 3);
    CHECK(mmu_translate(&machine.core, va, 8, MMU_LOAD, 1, &pa) == 0 && pa == DATA);
    CHECK(memory.reads == reads + 6); /* Fetch and data caches are separate. */
    CHECK(mmu_translate(&machine.core, va + 4, 4, MMU_FETCH, 1, &pa) == 0 && pa == DATA + 4);
    CHECK(mmu_translate(&machine.core, va + 8, 8, MMU_LOAD, 1, &pa) == 0 && pa == DATA + 8);
    CHECK(memory.reads == reads + 6);
    CHECK(mmu_translate(&machine.core, va & ((UINT64_C(1) << 39) - 1), 4,
                        MMU_FETCH, 1, &pa) == 12); /* Same low VPN, noncanonical VA. */

    csr_store(&machine.cpu, CSR_MSTATUS, 0);
    CHECK(mmu_translate(&machine.core, va, 8, MMU_LOAD, 1, &pa) == 13);
    machine.cpu.priv = PRIV_S;
    csr_store(&machine.cpu, CSR_MSTATUS, MSTATUS_MXR);
    CHECK(mmu_translate(&machine.core, va, 8, MMU_LOAD, 1, &pa) == 13);
    csr_store(&machine.cpu, CSR_MSTATUS, MSTATUS_SUM | MSTATUS_MXR);
    CHECK(mmu_translate(&machine.core, va, 8, MMU_LOAD, 1, &pa) == 0 && pa == DATA);
    CHECK(mmu_translate(&machine.core, va, 4, MMU_FETCH, 1, &pa) == 12);

    reset();
    map_page(ROOT, va, DATA, 0, R | A);
    paging(ROOT);
    /* The first half of the 16-byte range is readable, the second is not. */
    csr_store(&machine.cpu, CSR_PMPADDR0, (DATA + 8) >> 2);
    csr_store(&machine.cpu, CSR_PMPADDR0 + 1, (BASE + RAM_SIZE) >> 2);
    csr_store(&machine.cpu, CSR_PMPCFG0, UINT64_C(0x080f));
    CHECK(mmu_translate(&machine.core, va, 8, MMU_LOAD, 1, &pa) == 0 && pa == DATA);
    reads = memory.reads;
    CHECK(mmu_translate(&machine.core, va + 8, 8, MMU_LOAD, 1, &pa) == 5);
    CHECK(memory.reads == reads); /* PMP still checks the PA on a hit. */

    /* Revoke page-table access while leaving the cached destination allowed. */
    csr_store(&machine.cpu, CSR_PMPCFG0, UINT64_C(0x0f0f));
    csr_store(&machine.cpu, CSR_PMPADDR0, DATA >> 2);
    CHECK(mmu_translate(&machine.core, va, 8, MMU_LOAD, 1, &pa) == 0);
    csr_store(&machine.cpu, CSR_PMPCFG0, UINT64_C(0x0f08));
    CHECK(mmu_translate(&machine.core, va, 8, MMU_LOAD, 1, &pa) == 5);
    csr_store(&machine.cpu, CSR_PMPADDR0, ROOT >> 2);
    CHECK(mmu_translate(&machine.core, va, 8, MMU_LOAD, 1, &pa) == 0);
    csr_store(&machine.cpu, CSR_PMPADDR0, DATA >> 2);
    CHECK(mmu_translate(&machine.core, va, 8, MMU_LOAD, 1, &pa) == 5);
}

static void test_tlb_invalidation(void)
{
    const uint64_t va = UINT64_C(0x40000000);
    uint64_t pa;
    reset();
    uint64_t pte = map_page(ROOT, va, DATA, 0, R | X | A);
    map_page(ROOT, va + 4096, CODE, 0, X | A);
    paging(ROOT);
    CHECK(mmu_translate(&machine.core, va, 8, MMU_LOAD, 1, &pa) == 0 && pa == DATA);
    CHECK(mmu_translate(&machine.core, va, 4, MMU_FETCH, 1, &pa) == 0 && pa == DATA);
    write_phys(pte, 8, pte_value(DATA + 4096, R | X | A));
    write_phys(CODE, 4, INSN_SFENCE_VMA | (1u << 15) | (2u << 20));
    run_at(va + 4096, 1);
    CHECK(sim_machine_run(&machine, 100) == SIM_MACHINE_COMPLETE);
    CHECK(mmu_translate(&machine.core, va, 8, MMU_LOAD, 1, &pa) == 0 && pa == DATA + 4096);
    CHECK(mmu_translate(&machine.core, va, 4, MMU_FETCH, 1, &pa) == 0 && pa == DATA + 4096);

    write_phys(pte, 8, pte_value(DATA, R | X | A));
    paging(ROOT); /* A valid satp write also invalidates a same-root translation. */
    CHECK(mmu_translate(&machine.core, va, 8, MMU_LOAD, 1, &pa) == 0 && pa == DATA);
}

static void test_tlb_ad_update(void)
{
    const uint64_t va = UINT64_C(0x40000);
    uint64_t pa;
    reset();
    uint64_t pte = map_page(ROOT, va, DATA, 0, R | W | A);
    paging(ROOT);
    CHECK(mmu_translate(&machine.core, va, 8, MMU_LOAD, 1, &pa) == 0 && pa == DATA);
    uint64_t new_pte = pte_value(DATA + 4096, R | W | A);
    write_phys(pte, 8, new_pte);
    CHECK(mmu_translate(&machine.core, va, 8, MMU_STORE, 0, &pa) == 0 && pa == DATA + 4096);
    CHECK(read_phys(pte, 8) == new_pte);
    CHECK(mmu_translate(&machine.core, va, 8, MMU_STORE, 1, &pa) == 0 && pa == DATA + 4096);
    CHECK(read_phys(pte, 8) == (new_pte | D));
    uint64_t reads = memory.reads;
    CHECK(mmu_translate(&machine.core, va, 8, MMU_STORE, 1, &pa) == 0 && pa == DATA + 4096);
    CHECK(memory.reads == reads);
}

static void test_ad_and_physical_faults(void)
{
    uint64_t pa;
    reset();
    uint64_t pte = map_page(ROOT, 0x40000, DATA, 0, R | W | X);
    paging(ROOT);
    CHECK(mmu_translate(&machine.core, 0x40000, 8, MMU_LOAD, 0, &pa) == 0);
    CHECK(!(read_phys(pte, 8) & (A | D)));
    CHECK(mmu_translate(&machine.core, 0x40000, 8, MMU_LOAD, 1, &pa) == 0);
    CHECK((read_phys(pte, 8) & (A | D)) == A);
    CHECK(mmu_translate(&machine.core, 0x40000, 8, MMU_STORE, 1, &pa) == 0);
    CHECK((read_phys(pte, 8) & (A | D)) == (A | D));

    reset();
    pte = map_page(ROOT, 0x40000, DATA, 0, R | W);
    paging(ROOT);
    /* Page-table region is read-only; target data region is writable. */
    csr_store(&machine.cpu, CSR_PMPADDR0, CODE >> 2);
    csr_store(&machine.cpu, CSR_PMPADDR0 + 1, (BASE + RAM_SIZE) >> 2);
    csr_store(&machine.cpu, CSR_PMPCFG0, UINT64_C(0x0f09));
    CHECK(mmu_translate(&machine.core, 0x40000, 8, MMU_LOAD, 0, &pa) == 0);
    CHECK(mmu_translate(&machine.core, 0x40000, 8, MMU_LOAD, 1, &pa) == 5);
    CHECK(mmu_translate(&machine.core, 0x40000, 8, MMU_STORE, 1, &pa) == 7);
    write_phys(pte, 8, read_phys(pte, 8) | A | D);
    CHECK(mmu_translate(&machine.core, 0x40000, 8, MMU_STORE, 1, &pa) == 0);

    reset();
    pte = map_page(ROOT, 0x40000, DATA, 0, R | W | X);
    paging(ROOT);
    csr_store(&machine.cpu, CSR_PMPADDR0, DATA >> 2);
    csr_store(&machine.cpu, CSR_PMPADDR0 + 1, (BASE + RAM_SIZE) >> 2);
    csr_store(&machine.cpu, CSR_PMPCFG0, UINT64_C(0x0d0f));
    CHECK(mmu_translate(&machine.core, 0x40000, 8, MMU_STORE, 1, &pa) == 7);
    CHECK(!(read_phys(pte, 8) & (A | D)));
    csr_store(&machine.cpu, CSR_PMPCFG0, 12); /* No read permission for page walk. */
    CHECK(mmu_translate(&machine.core, 0x40000, 8, MMU_LOAD, 1, &pa) == 5);
    CHECK(mmu_translate(&machine.core, 0x40000, 4, MMU_FETCH, 1, &pa) == 1);

    reset();
    pte = map_page(ROOT, 0x40000, BASE + RAM_SIZE, 0, R | W);
    paging(ROOT);
    CHECK(mmu_translate(&machine.core, 0x40000, 8, MMU_LOAD, 1, &pa) == 5);
    CHECK(!(read_phys(pte, 8) & (A | D)));
    paging(SIM_UART_BASE);
    CHECK(mmu_translate(&machine.core, 0x40000, 8, MMU_LOAD, 1, &pa) == 5);
    CHECK(memory.device_reads == 0 && memory.device_writes == 0);
}

static void test_mprv(void)
{
    reset();
    uint64_t va = DATA;
    uint64_t pte = map_page(ROOT, va, DATA + 4096, 0, R | X);
    paging(ROOT);
    machine.cpu.priv = PRIV_M;
    uint64_t pa;
    CHECK(mmu_translate(&machine.core, va, 8, MMU_LOAD, 1, &pa) == 0 && pa == va);
    csr_store(&machine.cpu, CSR_MSTATUS, MSTATUS_MPRV | ((uint64_t)PRIV_S << MSTATUS_MPP_SHIFT));
    CHECK(mmu_translate(&machine.core, va, 8, MMU_LOAD, 1, &pa) == 0 && pa == DATA + 4096);
    CHECK(mmu_translate(&machine.core, va, 4, MMU_FETCH, 1, &pa) == 0 && pa == va);
    csr_store(&machine.cpu, CSR_MSTATUS, MSTATUS_MPRV);
    CHECK(mmu_translate(&machine.core, va, 8, MMU_LOAD, 1, &pa) == 13);
    write_phys(pte, 8, read_phys(pte, 8) | U);
    CHECK(mmu_translate(&machine.core, va, 8, MMU_LOAD, 1, &pa) == 0 && pa == DATA + 4096);
    csr_store(&machine.cpu, CSR_MSTATUS, MSTATUS_MPRV | ((uint64_t)PRIV_S << MSTATUS_MPP_SHIFT));
    CHECK(mmu_translate(&machine.core, va, 8, MMU_LOAD, 1, &pa) == 13);
    csr_store(&machine.cpu, CSR_MSTATUS, MSTATUS_MPRV | MSTATUS_SUM |
               ((uint64_t)PRIV_S << MSTATUS_MPP_SHIFT));
    CHECK(mmu_translate(&machine.core, va, 8, MMU_LOAD, 1, &pa) == 0 && pa == DATA + 4096);
}

static int (*saved_write)(void *, uint64_t, unsigned, uint64_t);
static uint64_t blocked_pte;

static int fail_pte_write(void *opaque, uint64_t address, unsigned width, uint64_t value)
{
    return address == blocked_pte ? -1 : saved_write(opaque, address, width, value);
}

static void test_pte_write_failure(void)
{
    reset();
    blocked_pte = map_page(ROOT, 0x40000, DATA, 0, R | W);
    paging(ROOT);
    saved_write = machine.core.bus.write;
    machine.core.bus.write = fail_pte_write;
    uint64_t pa;
    CHECK(mmu_translate(&machine.core, 0x40000, 8, MMU_LOAD, 1, &pa) == 5);
    CHECK(!(read_phys(blocked_pte, 8) & (A | D)));
    CHECK(mmu_translate(&machine.core, 0x40000, 8, MMU_STORE, 1, &pa) == 7);
    CHECK(read_phys(DATA, 8) == 0);
}

static void test_virtual_mmio(void)
{
    const uint64_t code_va = UINT64_C(0x40000000);
    const uint64_t io_va = UINT64_C(0x20000000);
    reset();
    map_page(ROOT, code_va, CODE, 0, R | X | A);
    uint64_t pte = map_page(ROOT, io_va, SIM_UART_BASE, 0, R | W);
    paging(ROOT);
    FILE *output = tmpfile();
    CHECK(output != NULL);
    sim_uart_attach(&memory.uart, -1, output);
    CHECK(sim_uart_receive(&memory.uart, 'A') == 0);
    write_phys(CODE, 4, imm(3, 3, 4, 1, 0));
    write_phys(CODE + 4, 4, store(0, 3, 1, 0));
    machine.cpu.regs[1] = io_va;
    run_at(code_va, 2);
    CHECK(sim_machine_run(&machine, 100) == SIM_MACHINE_COMPLETE);
    CHECK(memory.uart.count == 0 && memory.device_reads == 1 && memory.device_writes == 1);
    CHECK((read_phys(pte, 8) & (A | D)) == (A | D));
    rewind(output);
    CHECK(fgetc(output) == 'A' && fgetc(output) == EOF);
    fclose(output);

    reset();
    map_page(ROOT, code_va, CODE, 0, R | X | A);
    pte = map_page(ROOT, io_va, SIM_UART_BASE, 0, R | W);
    paging(ROOT);
    CHECK(sim_uart_receive(&memory.uart, 'B') == 0);
    write_phys(CODE, 4, imm(3, 3, 3, 2, 0));
    write_phys(CODE + 4, 4, imm(3, 3, 4, 1, 0));
    machine.cpu.regs[1] = io_va;
    machine.cpu.regs[2] = UINT64_C(0x30000000);
    run_at(code_va, 2);
    CHECK(sim_machine_run(&machine, 100) == SIM_MACHINE_TRAP);
    CHECK(machine.cpu.trap_cause == 13 && machine.cpu.trap_value == UINT64_C(0x30000000));
    CHECK(memory.uart.count == 1 && !memory.device_reads && !memory.device_writes);
    CHECK(!(read_phys(pte, 8) & (A | D)));
}

static void test_switch_and_fence_refetch(void)
{
    const uint64_t va = UINT64_C(0x40000000);
    reset();
    map_page(ROOT, va, CODE, 0, R | X | A);
    uint64_t root2 = table_page();
    map_page(root2, va, CODE + 4096, 0, R | X | A);
    paging(ROOT);
    write_phys(CODE, 4, csr(CSR_F3_RW, 0, 5, CSR_SATP));
    write_phys(CODE + 4, 4, imm(0x13, 7, 0, 0, 1));
    write_phys(CODE + 4096 + 4, 4, imm(0x13, 7, 0, 0, 2));
    machine.cpu.regs[5] = SATP_MODE_SV39 | (root2 >> 12);
    run_at(va, 2);
    CHECK(sim_machine_run(&machine, 100) == SIM_MACHINE_COMPLETE);
    CHECK(machine.cpu.regs[7] == 2);

    reset();
    uint64_t pte = map_page(ROOT, va, CODE, 0, R | X | A);
    const uint64_t alias = UINT64_C(0x60000000);
    map_page(ROOT, alias, pte & ~UINT64_C(4095), 0, R | W | A | D);
    paging(ROOT);
    write_phys(CODE, 4, store(3, 6, 5, 0));
    write_phys(CODE + 4, 4, INSN_SFENCE_VMA);
    write_phys(CODE + 8, 4, imm(0x13, 7, 0, 0, 1));
    write_phys(CODE + 4096 + 4, 4, INSN_SFENCE_VMA);
    write_phys(CODE + 4096 + 8, 4, imm(0x13, 7, 0, 0, 2));
    machine.cpu.regs[5] = alias + (pte & 4095);
    machine.cpu.regs[6] = pte_value(CODE + 4096, R | X | A);
    run_at(va, 3);
    CHECK(sim_machine_run(&machine, 100) == SIM_MACHINE_COMPLETE);
    CHECK(machine.cpu.regs[7] == 2);
}

static uint32_t atomic64(unsigned op, unsigned rd, unsigned base, unsigned operand)
{
    return (amo(op, rd, base, operand, 0) & ~(7u << 12)) | (3u << 12);
}

static void test_virtual_memory_operations(void)
{
    const uint64_t code_va = UINT64_C(0x3ffffff000);
    const uint64_t data_va = UINT64_C(0x20000000);
    reset();
    map_page(ROOT, code_va, CODE, 0, R | X);
    uint64_t pte = map_page(ROOT, data_va, DATA, 0, R | W);
    paging(ROOT);
    const uint32_t program[] = {imm(3, 3, 3, 1, 0), store(3, 2, 1, 8), atomic64(0, 4, 1, 2)};
    for (unsigned i = 0; i < 3; ++i)
        write_phys(CODE + i * 4, 4, program[i]);
    write_phys(DATA, 8, 5);
    machine.cpu.regs[1] = data_va;
    machine.cpu.regs[2] = 3;
    run_at(code_va, 3);
    CHECK(sim_machine_run(&machine, 100) == SIM_MACHINE_COMPLETE);
    CHECK(machine.cpu.regs[3] == 5 && machine.cpu.regs[4] == 5);
    CHECK(read_phys(DATA, 8) == 8 && read_phys(DATA + 8, 8) == 3);
    CHECK((read_phys(pte, 8) & (A | D)) == (A | D));

    reset();
    map_page(ROOT, code_va, CODE, 0, R | X | A);
    uint64_t pte1 = map_page(ROOT, data_va, DATA, 0, R | W);
    uint64_t pte2 = map_page(ROOT, data_va + 4096, DATA, 0, R | W);
    uint64_t failed_pte = map_page(ROOT, data_va + 8192, DATA + 4096, 0, R | W);
    paging(ROOT);
    write_phys(CODE, 4, atomic64(2, 3, 1, 0));
    write_phys(CODE + 4, 4, atomic64(3, 4, 5, 2));
    write_phys(CODE + 8, 4, atomic64(3, 6, 7, 2));
    machine.cpu.regs[1] = data_va;
    machine.cpu.regs[5] = data_va + 4096;
    machine.cpu.regs[7] = data_va + 8192;
    machine.cpu.regs[2] = 9;
    run_at(code_va, 3);
    CHECK(sim_machine_run(&machine, 100) == SIM_MACHINE_COMPLETE);
    CHECK(machine.cpu.regs[4] == 0 && machine.cpu.regs[6] == 1);
    CHECK(read_phys(DATA, 8) == 9);
    CHECK((read_phys(pte1, 8) & (A | D)) == A);
    CHECK((read_phys(pte2, 8) & (A | D)) == (A | D));
    CHECK(!(read_phys(failed_pte, 8) & (A | D)));

    reset();
    map_page(ROOT, code_va, CODE, 0, R | X | A);
    map_page(ROOT, data_va, DATA, 0, R | W | A | D);
    map_page(ROOT, data_va + 4096, DATA, 0, R | W | A | D);
    paging(ROOT);
    write_phys(CODE, 4, atomic64(2, 3, 1, 0));
    write_phys(CODE + 4, 4, store(3, 2, 5, 0));
    write_phys(CODE + 8, 4, atomic64(3, 4, 1, 2));
    machine.cpu.regs[1] = data_va;
    machine.cpu.regs[5] = data_va + 4096;
    machine.cpu.regs[2] = 17;
    run_at(code_va, 3);
    CHECK(sim_machine_run(&machine, 100) == SIM_MACHINE_COMPLETE);
    CHECK(machine.cpu.regs[4] == 1 && read_phys(DATA, 8) == 17);
}

static void test_fault_delivery_and_squash(void)
{
    const uint64_t code_va = UINT64_C(0x40000000);
    const uint64_t handler_va = UINT64_C(0xffffffc000008000);
    const uint64_t bad_va = UINT64_C(0x20000000);
    for (unsigned i = 0; i < 3; ++i)
    {
        reset();
        map_page(ROOT, code_va, CODE, 0, R | U | (i == 0 ? 0 : X));
        map_page(ROOT, handler_va, CODE + 4096, 0, R | X);
        paging(ROOT);
        machine.cpu.priv = PRIV_U;
        machine.cpu.csr[CSR_MEDELEG] = (UINT64_C(1) << 12) | (UINT64_C(1) << 13) | (UINT64_C(1) << 15);
        machine.cpu.csr[CSR_STVEC] = handler_va;
        write_phys(CODE, 4, i == 2 ? store(3, 2, 1, 0) : imm(3, 3, 3, 1, 0));
        write_phys(CODE + 4096, 4, imm(0x13, 7, 0, 0, 42));
        machine.cpu.regs[1] = bad_va;
        run_at(code_va, 1);
        machine.core.config.stop_pc = handler_va;
        CHECK(sim_machine_run(&machine, 100) == SIM_MACHINE_COMPLETE);
        CHECK(machine.cpu.priv == PRIV_S && machine.cpu.regs[7] == 42 && machine.cpu.regs[3] == 0);
        CHECK(machine.cpu.csr[CSR_SCAUSE] == (i == 0 ? 12u : i == 1 ? 13u : 15u));
        CHECK(machine.cpu.csr[CSR_SEPC] == code_va);
        CHECK(machine.cpu.csr[CSR_STVAL] == (i == 0 ? code_va : bad_va));
    }

    reset();
    map_page(ROOT, code_va, CODE, 0, R | X);
    uint64_t pte = map_page(ROOT, bad_va, DATA, 0, R | W);
    paging(ROOT);
    write_phys(CODE, 4, 0xffffffffu);
    write_phys(CODE + 4, 4, store(3, 2, 1, 0));
    machine.cpu.regs[1] = bad_va;
    machine.cpu.regs[2] = 99;
    run_at(code_va, 2);
    CHECK(sim_machine_run(&machine, 100) == SIM_MACHINE_TRAP);
    CHECK(machine.cpu.trap_cause == 2 && read_phys(DATA, 8) == 0);
    CHECK(!(read_phys(pte, 8) & (A | D)));

    reset();
    map_page(ROOT, code_va, CODE, 0, R | X);
    pte = map_page(ROOT, bad_va, DATA, 0, R | W);
    paging(ROOT);
    write_phys(CODE, 4, jal(0, 8));
    write_phys(CODE + 4, 4, store(3, 2, 1, 0));
    write_phys(CODE + 8, 4, imm(0x13, 7, 0, 0, 1));
    machine.cpu.regs[1] = bad_va;
    run_at(code_va, 3);
    CHECK(sim_machine_run(&machine, 100) == SIM_MACHINE_COMPLETE);
    CHECK(!(read_phys(pte, 8) & D) && read_phys(DATA, 8) == 0);
}
#endif

int main(void)
{
    test_csr_and_fence();
#if RISCV_XLEN == 64
    test_page_sizes_and_addresses();
    test_pte_validation();
    test_permissions();
    test_tlb_permissions();
    test_tlb_invalidation();
    test_tlb_ad_update();
    test_ad_and_physical_faults();
    test_mprv();
    test_pte_write_failure();
    test_virtual_mmio();
    test_switch_and_fence_refetch();
    test_virtual_memory_operations();
    test_fault_delivery_and_squash();
#endif
    sim_memory_end(&memory);
    printf("MMU: %u directed configurations passed (RV%d)\n", cases, RISCV_XLEN);
    return 0;
}
