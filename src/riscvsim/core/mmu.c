#include "mmu.h"
#include "csr.h"

enum
{
    PTE_V = 1,
    PTE_R = 2,
    PTE_W = 4,
    PTE_X = 8,
    PTE_U = 16,
    PTE_A = 64,
    PTE_D = 128
};

static unsigned effective_privilege(const RISCVSIMCPUState *cpu, MmuAccess access)
{
    uint64_t status = cpu->csr[CSR_MSTATUS];
    if (access != MMU_FETCH && cpu->priv == PRIV_M && (status & MSTATUS_MPRV))
        return (unsigned)((status & MSTATUS_MPP) >> MSTATUS_MPP_SHIFT);
    return cpu->priv;
}

static int access_fault(MmuAccess access)
{
    return access == MMU_FETCH ? 1 : access == MMU_LOAD ? 5 : 7;
}

static unsigned required_permission(MmuAccess access)
{
    return access == MMU_FETCH ? PMP_X : access == MMU_LOAD ? PMP_R
           : access == MMU_STORE ? PMP_W : PMP_R | PMP_W;
}

static int physical_access_ok(const INCore *core, uint64_t pa, unsigned width,
                              unsigned priv, MmuAccess access)
{
    int bus_access = access == MMU_FETCH ? 2 : access == MMU_LOAD ? 0
                     : access == MMU_STORE ? 1 : 3;
    return csr_pmp_ok_for_priv(core->simcpu, pa, width, required_permission(access), priv) &&
           (!core->bus.probe || !core->bus.probe(core->bus.opaque, pa, width, bus_access));
}

#if RISCV_XLEN == 64
static int pte_access_ok(const INCore *core, uint64_t address, unsigned need)
{
    /* Atomic-RAM probe excludes MMIO, including side-effecting UART reads. */
    return core->bus.probe &&
           !core->bus.probe(core->bus.opaque, address, 8, 3) &&
           csr_pmp_ok_for_priv(core->simcpu, address, 8, need, PRIV_S);
}

static int leaf_permission_ok(uint64_t pte, unsigned priv, uint64_t status, MmuAccess access)
{
    if (priv == PRIV_U && !(pte & PTE_U))
        return 0;
    if (priv == PRIV_S && (pte & PTE_U) &&
        (access == MMU_FETCH || !(status & MSTATUS_SUM)))
        return 0;
    switch (access)
    {
    case MMU_FETCH:
        return (pte & PTE_X) != 0;
    case MMU_LOAD:
        return (pte & PTE_R) || ((status & MSTATUS_MXR) && (pte & PTE_X));
    case MMU_STORE:
        return (pte & PTE_W) != 0;
    case MMU_AMO:
        return (pte & (PTE_R | PTE_W)) == (PTE_R | PTE_W);
    }
    return 0;
}

static int walk_sv39(INCore *core, uint64_t va, unsigned width, unsigned priv,
                      MmuAccess access, int update_ad, uint64_t *pa)
{
    const RISCVSIMCPUState *cpu = core->simcpu;
    const int page_fault = access == MMU_FETCH ? 12 : access == MMU_LOAD ? 13 : 15;
    uint64_t upper = va >> 39;
    if (upper != ((va & (UINT64_C(1) << 38)) ? (UINT64_C(1) << 25) - 1 : 0))
        return page_fault;
    uint64_t table = (cpu->csr[CSR_SATP] & SATP_PPN_MASK) << 12;
    for (int level = 2; level >= 0; --level)
    {
        unsigned shift = 12u + 9u * (unsigned)level;
        uint64_t address = table + ((va >> shift) & 511u) * 8;
        uint64_t pte;
        if (!pte_access_ok(core, address, PMP_R) || !core->bus.read ||
            core->bus.read(core->bus.opaque, address, 8, &pte))
            return access_fault(access);
        /* Svnapot/Svpbmt and reserved high bits are not implemented. */
        if (!(pte & PTE_V) || ((pte & PTE_W) && !(pte & PTE_R)) || (pte >> 54))
            return page_fault;
        uint64_t ppn = (pte >> 10) & SATP_PPN_MASK;
        if (!(pte & (PTE_R | PTE_X)))
        {
            if (level == 0 || (pte & (PTE_U | PTE_A | PTE_D)))
                return page_fault;
            table = ppn << 12;
            continue;
        }
        uint64_t offset_mask = (UINT64_C(1) << shift) - 1;
        if (((ppn << 12) & offset_mask) ||
            !leaf_permission_ok(pte, priv, cpu->csr[CSR_MSTATUS], access))
            return page_fault;
        *pa = (ppn << 12) | (va & offset_mask);
        if (!physical_access_ok(core, *pa, width, priv, access))
            return access_fault(access);
        uint64_t bits = PTE_A | (access == MMU_STORE || access == MMU_AMO ? PTE_D : 0);
        if (update_ad && (pte & bits) != bits)
        {
            if (!pte_access_ok(core, address, PMP_W) || !core->bus.write ||
                core->bus.write(core->bus.opaque, address, 8, pte | bits))
                return access_fault(access);
        }
        return 0;
    }
    return page_fault;
}
#endif

int mmu_translate(INCore *core, uint64_t va, unsigned width, MmuAccess access,
                  int update_ad, uint64_t *pa)
{
    if ((width != 1 && width != 2 && width != 4 && width != 8) ||
        (unsigned)access > MMU_AMO || width - 1 > UINT64_MAX - va)
        return access_fault(access);
    unsigned priv = effective_privilege(core->simcpu, access);
#if RISCV_XLEN == 64
    if (priv != PRIV_M && (core->simcpu->csr[CSR_SATP] >> 60) == 8)
        return walk_sv39(core, va, width, priv, access, update_ad, pa);
#else
    (void)update_ad;
#endif
    *pa = va;
    return physical_access_ok(core, *pa, width, priv, access) ? 0 : access_fault(access);
}
