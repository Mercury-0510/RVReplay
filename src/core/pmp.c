#include "pmp.h"
#include "csr.h"
#include "cpu_state.h"

/* Resolve one PMP entry to an inclusive byte range [start, last].
 * TOR, NA4 and NAPOT are implemented; A=OFF returns 0. */
static int pmp_entry_range(const struct RISCVSIMCPUState *cpu, unsigned index,
                           unsigned mode, uint64_t *start, uint64_t *last)
{
    if (mode == PMP_A_OFF)
        return 0;
    const uint64_t address = cpu->csr[CSR_PMPADDR0 + index];
    if (mode == PMP_A_TOR)
    {
        *start = index ? (cpu->csr[CSR_PMPADDR0 + index - 1] << 2) : 0;
        const uint64_t limit = address << 2;
        if (limit <= *start)
            return 0;
        *last = limit - 1;
        return 1;
    }
    /* NAPOT: adding 1 flips the k trailing ones and the next bit. The mask
     * spans k+3 bits in byte addresses. An inclusive last byte also represents
     * a full-width range without shifting by 64 or wrapping the upper bound. */
    if (mode != PMP_A_NA4 && mode != PMP_A_NAPOT)
        return 0;
    const uint64_t mask = mode == PMP_A_NA4 ? 3 :
                          rv_word(((address ^ (address + 1)) << 2) | 3);
    *start = (address << 2) & ~mask;
    *last = *start | mask;
    return 1;
}

int pmp_ok(const struct RISCVSIMCPUState *cpu, uint64_t addr, unsigned width, unsigned need)
{
    return pmp_ok_for_priv(cpu, addr, width, need, cpu->priv);
}

int pmp_ok_for_priv(const struct RISCVSIMCPUState *cpu, uint64_t addr, unsigned width,
                    unsigned need, unsigned priv)
{
    if (priv == PRIV_M)
        return 1;
    if (width == 0 || width > 8)
        return 0;
    for (unsigned i = 0; i < PMP_ENTRY_COUNT; ++i)
    {
        const uint64_t cfg_reg = cpu->csr[CSR_PMPCFG0 + i / PMP_ENTRIES_PER_CFG];
        const unsigned cfg = (unsigned)((cfg_reg >> ((i % PMP_ENTRIES_PER_CFG) * 8)) &
                                        PMP_CFG_BYTE_MASK);
        uint64_t start, last;
        if (!pmp_entry_range(cpu, i, cfg & PMP_A_MASK, &start, &last))
            continue;
        if (addr < start || addr > last || width - 1 > last - addr)
            continue;
        return (cfg & need) == need;
    }
    /* No matching entry: S/U mode denies by default. */
    return 0;
}
