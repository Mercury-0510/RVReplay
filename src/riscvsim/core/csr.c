#include "csr.h"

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
    if (cpu->priv != PRIV_U)
        return 1;
    uint32_t bit = 0;
    switch (addr)
    {
    case CSR_CYCLE: case CSR_CYCLEH:     bit = COUNTER_CYCLE; break;
    case CSR_TIME: case CSR_TIMEH:       bit = COUNTER_TIME; break;
    case CSR_INSTRET: case CSR_INSTRETH: bit = COUNTER_INSTRET; break;
    default:                             return 1;
    }
    return (cpu->csr[CSR_MCOUNTEREN] & bit) != 0;
}

int csr_read(const struct RISCVSIMCPUState *cpu, uint32_t addr, uint64_t *value)
{
    if (csr_permitted(addr, cpu->priv, 0) || !counter_enabled(cpu, addr))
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

    /* time still follows core cycles; system timer CSR wiring is a later step. */
    case CSR_CYCLE: case CSR_TIME:
        *value = rv_word(cpu->clock);
        return 0;
    case CSR_INSTRET:
        *value = rv_word(cpu->instret);
        return 0;
    case CSR_CYCLEH: case CSR_TIMEH: *value = cpu->clock >> 32; return 0;
    case CSR_INSTRETH: *value = cpu->instret >> 32; return 0;
    case CSR_SSTATUS: *value = cpu->csr[CSR_MSTATUS] & SSTATUS_MASK; return 0;
    case CSR_SIE: *value = cpu->csr[CSR_MIE] & S_INTERRUPT_BITS; return 0;
    case CSR_SIP: *value = cpu->csr[CSR_MIP] & S_INTERRUPT_BITS; return 0;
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
        cpu->csr[addr] = value & MSTATUS_MASK;
        return;
    case CSR_SSTATUS:
        cpu->csr[CSR_MSTATUS] = (cpu->csr[CSR_MSTATUS] & ~SSTATUS_MASK) | (value & SSTATUS_MASK);
        return;
    case CSR_SIE:
        cpu->csr[CSR_MIE] = (cpu->csr[CSR_MIE] & ~S_INTERRUPT_BITS) | (value & S_INTERRUPT_BITS);
        return;
    case CSR_SIP:
        cpu->csr[CSR_MIP] = (cpu->csr[CSR_MIP] & ~S_INTERRUPT_BITS) | (value & S_INTERRUPT_BITS);
        return;
    case CSR_MTVEC:
        cpu->csr[addr] = value & ~MTVEC_MODE_MASK;
        return;
    case CSR_STVEC:
        cpu->csr[addr] = value & ~MTVEC_MODE_MASK;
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
        /* Sv39 将在后续阶段实现；在此之前只保存数值。 */
        cpu->csr[addr] = value;
        return;
    case CSR_MIP:

        cpu->csr[addr] = (value & ~MIP_MTIP) | (cpu->csr[addr] & MIP_MTIP);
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
            cpu->csr[addr] = masked;
            return;
        }
        if (addr >= CSR_PMPADDR0 && addr <= CSR_PMPADDR15)
        {
            cpu->csr[addr] = value & PMPADDR_MASK;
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
        uint64_t next;
        switch (funct3)
        {
        case CSR_F3_RW:  case CSR_F3_RWI: next = src; break;
        case CSR_F3_RS:  case CSR_F3_RSI: next = value | src; break;
        case CSR_F3_RC:  case CSR_F3_RCI: next = value & ~src; break;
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
    if (cpu->priv == PRIV_M)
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
