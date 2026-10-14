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
    case CSR_MTVEC:
        cpu->csr[addr] = value & ~MTVEC_MODE_MASK;
        return;
    case CSR_MEPC:
        cpu->csr[addr] = value & MEPC_MASK;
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
