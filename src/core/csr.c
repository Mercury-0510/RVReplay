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
    if (!pending)
        return -1;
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
    case CSR_SATP: {
#if RISCV_XLEN == 64
        /* WARL: Bare and Sv39 only; unsupported MODE leaves the entire CSR unchanged.
         * ASIDLEN=0, so ASID reads zero. Bare always normalizes to zero. */
        const uint64_t mode = value & SATP_MODE_MASK;
        if (mode == SATP_MODE_BARE)
            cpu->csr[addr] = 0;
        else if (mode == SATP_MODE_SV39)
            cpu->csr[addr] = SATP_MODE_SV39 | (value & SATP_PPN_MASK);
        else
            return;
        mmu_flush_tlb(cpu);
#else
        cpu->csr[addr] = 0; /* No Sv32 implementation. */
#endif
        return;
    }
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
            for (unsigned i = 0; i < PMP_ENTRIES_PER_CFG; ++i)
                masked |= (uint64_t)((value >> (i * 8)) & PMP_CFG_WRITABLE_MASK) << (i * 8);
            if (cpu->csr[addr] != masked)
                mmu_flush_tlb(cpu);
            cpu->csr[addr] = masked;
            return;
        }
        if (addr >= CSR_PMPADDR0 && addr <= CSR_PMPADDR0 + PMP_ENTRY_COUNT - 1u)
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

    if (csr_writes(funct3, rs1_field))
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
