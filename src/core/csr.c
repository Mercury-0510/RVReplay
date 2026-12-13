#include "csr.h"
#include "mmu.h"

static uint32_t rw_perm(uint32_t addr)
{
    return (addr >> 10) & 3u;
}

static uint32_t min_priv(uint32_t addr)
{
    return (addr >> 8) & 3u;
}

int csr_permitted(uint32_t addr, uint32_t priv, int write)
{
    if (addr > 0xfffu)
        return -1;
    uint32_t low = min_priv(addr);
    if (low == 2u)
        return -1;
    if (priv < low)
        return -1;
    if (write && rw_perm(addr) >= 2u)
        return -1;
    return 0;
}

static int counter_enabled(const struct RISCVSIMCPUState *cpu, uint32_t addr)
{
    if (cpu->priv == PRIV_M)
        return 1;
    uint32_t bit = 0;
    switch (addr)
    {
    case CSR_CYCLE: case CSR_CYCLEH:     bit = COUNTER_CYCLE; break;
    case CSR_TIME: case CSR_TIMEH:       bit = COUNTER_TIME; break;
    case CSR_INSTRET: case CSR_INSTRETH: bit = COUNTER_INSTRET; break;
    default:                             return 1;
    }
    return (cpu->csr[CSR_MCOUNTEREN] & bit) &&
           (cpu->priv != PRIV_U || (cpu->csr[CSR_SCOUNTEREN] & bit));
}

uint64_t csr_interrupt_pending(const struct RISCVSIMCPUState *cpu)
{
    return (cpu->csr[CSR_MIP] | cpu->interrupt_lines) & INTERRUPT_BITS;
}

int csr_next_interrupt(const struct RISCVSIMCPUState *cpu)
{
    static const unsigned priority[] = {11, 7, 9, 1, 5};
    uint64_t pending = csr_interrupt_pending(cpu) & cpu->csr[CSR_MIE];
    uint64_t status = cpu->csr[CSR_MSTATUS];
    uint64_t machine = pending & ~cpu->csr[CSR_MIDELEG];
    uint64_t supervisor = pending & cpu->csr[CSR_MIDELEG];
    if (cpu->priv == PRIV_M && !(status & MSTATUS_MIE))
        machine = 0;
    if (cpu->priv > PRIV_S || (cpu->priv == PRIV_S && !(status & MSTATUS_SIE)))
        supervisor = 0;
    /* All eligible M-target interrupts precede delegated S-target interrupts. */
    pending = machine ? machine : supervisor;
    if (!pending)
        return -1;
    for (unsigned i = 0; i < sizeof(priority) / sizeof(priority[0]); ++i)
        if (pending & (UINT64_C(1) << priority[i]))
            return (int)priority[i];
    return -1;
}

int csr_read(const struct RISCVSIMCPUState *cpu, uint32_t addr, uint64_t *value)
{
    if (csr_permitted(addr, cpu->priv, 0) || !counter_enabled(cpu, addr))
        return -1;
    if (addr == CSR_SATP && cpu->priv == PRIV_S && (cpu->csr[CSR_MSTATUS] & MSTATUS_TVM))
        return -1;
    if (RISCV_XLEN == 64 && (addr == CSR_CYCLEH || addr == CSR_TIMEH || addr == CSR_INSTRETH))
        return -1;
    switch (addr)
    {
    case CSR_MISA:
        *value = MISA_VALUE;
        return 0;
    case CSR_MVENDORID: case CSR_MARCHID: case CSR_MIMPID: case CSR_MHARTID:
        *value = 0;
        return 0;

    case CSR_TIME: *value = rv_word(cpu->time); return 0;
    case CSR_TIMEH: *value = cpu->time >> 32; return 0;
    case CSR_CYCLE:
        *value = rv_word(cpu->clock);
        return 0;
    case CSR_INSTRET:
        *value = rv_word(cpu->instret);
        return 0;
    case CSR_CYCLEH: *value = cpu->clock >> 32; return 0;
    case CSR_INSTRETH: *value = cpu->instret >> 32; return 0;
    case CSR_SSTATUS: *value = cpu->csr[CSR_MSTATUS] & SSTATUS_MASK; return 0;
    case CSR_SIE: *value = cpu->csr[CSR_MIE] & cpu->csr[CSR_MIDELEG]; return 0;
    case CSR_SIP: *value = csr_interrupt_pending(cpu) & cpu->csr[CSR_MIDELEG]; return 0;
    case CSR_MIP: *value = csr_interrupt_pending(cpu); return 0;
    default:
        *value = cpu->csr[addr];
        return 0;
    }
}

void csr_store(struct RISCVSIMCPUState *cpu, uint32_t addr, uint64_t value)
{
    if (addr > 0xfffu)
        return;
    value = rv_word(value);
    switch (addr)
    {
    case CSR_MSTATUS:
        value &= MSTATUS_MASK;
        if ((value & MSTATUS_MPP) == (UINT64_C(2) << MSTATUS_MPP_SHIFT))
            value &= ~MSTATUS_MPP; /* Reserved privilege encoding normalizes to U. */
        cpu->csr[addr] = value;
        return;
    case CSR_SSTATUS:
        cpu->csr[CSR_MSTATUS] = (cpu->csr[CSR_MSTATUS] & ~SSTATUS_MASK) | (value & SSTATUS_MASK);
        return;
    case CSR_SIE:
    {
        uint64_t mask = cpu->csr[CSR_MIDELEG] & S_INTERRUPT_BITS;
        cpu->csr[CSR_MIE] = (cpu->csr[CSR_MIE] & ~mask) | (value & mask);
        return;
    }
    case CSR_SIP:
    {
        uint64_t mask = cpu->csr[CSR_MIDELEG] & MIP_SSIP;
        cpu->csr[CSR_MIP] = (cpu->csr[CSR_MIP] & ~mask) | (value & mask);
        return;
    }
    case CSR_MTVEC:
    case CSR_STVEC:
        cpu->csr[addr] = (value & ~MTVEC_MODE_MASK) | ((value & MTVEC_MODE_MASK) == 1 ? 1 : 0);
        return;
    case CSR_MEPC:
    case CSR_SEPC:
        cpu->csr[addr] = value & MEPC_MASK;
        return;
    case CSR_MEDELEG:
        /* 目前把所有异常位都保存下来，由陷阱入口按位判断是否委托。 */
        cpu->csr[addr] = value;
        return;
    case CSR_MIDELEG:
        cpu->csr[addr] = value & S_INTERRUPT_BITS;
        return;
    case CSR_SATP:
#if RISCV_XLEN == 64
        /* WARL: Bare and Sv39 only; unsupported MODE leaves the entire CSR unchanged.
         * ASIDLEN=0, so ASID reads zero. Bare always normalizes to zero. */
        if ((value >> 60) == 0)
            cpu->csr[addr] = 0;
        else if ((value >> 60) == 8)
            cpu->csr[addr] = SATP_MODE_SV39 | (value & SATP_PPN_MASK);
        else
            return;
        mmu_flush_tlb(cpu);
#else
        cpu->csr[addr] = 0; /* No Sv32 implementation. */
#endif
        return;
    case CSR_MIP:
        cpu->csr[addr] = value & S_INTERRUPT_BITS;
        return;
    case CSR_MIE:
        cpu->csr[addr] = value & INTERRUPT_BITS;
        return;
    case CSR_MCOUNTEREN:
    case CSR_SCOUNTEREN:
        cpu->csr[addr] = value & (COUNTER_CYCLE | COUNTER_TIME | COUNTER_INSTRET);
        return;
    case CSR_MISA:
    case CSR_MVENDORID: case CSR_MARCHID: case CSR_MIMPID: case CSR_MHARTID:
    case CSR_CYCLE: case CSR_TIME: case CSR_INSTRET:
    case CSR_CYCLEH: case CSR_TIMEH: case CSR_INSTRETH:
        return;
    default:
        if (addr >= CSR_PMPCFG0 && addr <= CSR_PMPCFG3)
        {
            uint64_t masked = 0;
            for (unsigned i = 0; i < 8; ++i)
                masked |= (uint64_t)((value >> (i * 8)) & 0x1fu) << (i * 8);
            if (cpu->csr[addr] != masked)
                mmu_flush_tlb(cpu);
            cpu->csr[addr] = masked;
            return;
        }
        if (addr >= CSR_PMPADDR0 && addr <= CSR_PMPADDR15)
        {
            value &= PMPADDR_MASK;
            if (cpu->csr[addr] != value)
                mmu_flush_tlb(cpu);
            cpu->csr[addr] = value;
            return;
        }
        cpu->csr[addr] = value;
        return;
    }
}

int csr_access(struct RISCVSIMCPUState *cpu, uint32_t addr, unsigned funct3,
               unsigned rs1_field, uint64_t src, uint64_t *old)
{
    uint64_t value;
    if (csr_read(cpu, addr, &value))
        return -1;

    int write = (funct3 == CSR_F3_RW || funct3 == CSR_F3_RWI) ? 1 : (rs1_field != 0);
    if (write)
    {
        if (csr_permitted(addr, cpu->priv, 1))
            return -1;
        /* Hardware SEIP participates in readback, never in software RMW storage. */
        uint64_t basis = addr == CSR_MIP ? cpu->csr[CSR_MIP] : value;
        uint64_t next;
        switch (funct3)
        {
        case CSR_F3_RW:  case CSR_F3_RWI: next = src; break;
        case CSR_F3_RS:  case CSR_F3_RSI: next = basis | src; break;
        case CSR_F3_RC:  case CSR_F3_RCI: next = basis & ~src; break;
        default:                          return -1;
        }
        csr_store(cpu, addr, next);
    }
    *old = value;
    return 0;
}

/* 解析一条 PMP 表项，命中时把 [start, limit) 写回并返回 1。
 * 只实现 TOR、NA4 与 NAPOT 三种地址匹配方式；A=OFF 直接跳过。 */
static int pmp_entry_range(const struct RISCVSIMCPUState *cpu, unsigned index,
                           uint64_t *start, uint64_t *limit)
{
    uint64_t cfg_reg = cpu->csr[CSR_PMPCFG0 + index / 8];
    unsigned cfg = (unsigned)((cfg_reg >> ((index % 8) * 8)) & 0xffu);
    unsigned mode = cfg & PMP_A_MASK;
    uint64_t address = cpu->csr[CSR_PMPADDR0 + index];

    if (mode == 0)
        return 0;
    if (mode == PMP_A_TOR)
    {
        *start = index ? (cpu->csr[CSR_PMPADDR0 + index - 1] << 2) : 0;
        *limit = address << 2;
        return 1;
    }
    if (mode == PMP_A_NA4)
    {
        *start = address << 2;
        *limit = *start + 4;
        return 1;
    }
    /* NAPOT：低位连续 k 个 1 表示大小 2^(k+3)，高位为基址。 */
    {
        unsigned k = 0;
        while (k < RISCV_XLEN - 3 && ((address >> k) & 1u))
            ++k;
        uint64_t size = UINT64_C(1) << (k + 3);
        *start = (address & ~((UINT64_C(1) << k) - 1)) << 2;
        *limit = *start + size;
        return 1;
    }
}

int csr_pmp_ok(const struct RISCVSIMCPUState *cpu, uint64_t addr, unsigned width,
               unsigned need)
{
    return csr_pmp_ok_for_priv(cpu, addr, width, need, cpu->priv);
}

int csr_pmp_ok_for_priv(const struct RISCVSIMCPUState *cpu, uint64_t addr, unsigned width,
                        unsigned need, unsigned priv)
{
    if (priv == PRIV_M)
        return 1;
    if (width == 0 || width > 8)
        return 0;
    for (unsigned i = 0; i < 16; ++i)
    {
        uint64_t start, limit;
        if (!pmp_entry_range(cpu, i, &start, &limit))
            continue;
        if (addr < start || addr > limit)
            continue;
        if ((uint64_t)width > limit - addr)
            continue;
        uint64_t cfg_reg = cpu->csr[CSR_PMPCFG0 + i / 8];
        unsigned cfg = (unsigned)((cfg_reg >> ((i % 8) * 8)) & 0xffu);
        return (cfg & need) == need;
    }
    /* 没有任何匹配表项：S/U 模式默认拒绝。 */
    return 0;
}
