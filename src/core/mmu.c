#include "mmu.h"
#include "csr.h"
#include "pmp.h"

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
    return access == MMU_FETCH ? EXC_INSN_ACCESS
         : access == MMU_LOAD ? EXC_LOAD_ACCESS : EXC_STORE_ACCESS;
}

static unsigned required_permission(MmuAccess access)
{
    switch (access)
    {
    case MMU_FETCH: return PMP_ACCESS_FETCH;
    case MMU_LOAD: return PMP_ACCESS_LOAD;
    case MMU_STORE: return PMP_ACCESS_STORE;
    case MMU_AMO: return PMP_ACCESS_AMO;
    }
    return 0;
}

static int physical_access_ok(const INCore *core, uint64_t pa, unsigned width,
                              unsigned priv, MmuAccess access)
{
    int bus_access = access == MMU_FETCH ? 2 : access == MMU_LOAD ? 0
                     : access == MMU_STORE ? 1 : 3;
    return pmp_ok_for_priv(core->simcpu, pa, width, required_permission(access), priv) &&
           (!core->bus.probe || !core->bus.probe(core->bus.opaque, pa, width, bus_access));
}

#if RISCV_XLEN == 64
#define PAGE_SHIFT 12
#define PAGE_MASK ((UINT64_C(1) << PAGE_SHIFT) - 1)

static int pte_access_ok(const INCore *core, uint64_t address, unsigned need)
{
    /* Atomic-RAM probe excludes MMIO, including side-effecting UART reads. */
    return core->bus.probe &&
           !core->bus.probe(core->bus.opaque, address, 8, SIM_BUS_ATOMIC_RAM) &&
           pmp_ok_for_priv(core->simcpu, address, 8, need, PRIV_S);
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

static int walk_sv39(INCore *core, uint64_t va, unsigned width, unsigned priv, MmuAccess access,
                     unsigned ad_bits, int update_ad, Sv39TlbEntry *entry, uint64_t *pa)
{
    const RISCVSIMCPUState *cpu = core->simcpu;
    const int page_fault = access == MMU_FETCH ? EXC_INSN_PAGE_FAULT
                        : access == MMU_LOAD ? EXC_LOAD_PAGE_FAULT : EXC_STORE_PAGE_FAULT;
    uint64_t upper = va >> 39;
    if (upper != ((va & (UINT64_C(1) << 38)) ? (UINT64_C(1) << 25) - 1 : 0))
        return page_fault;
    uint64_t satp = cpu->csr[CSR_SATP];
    uint64_t table = (satp & SATP_PPN_MASK) << PAGE_SHIFT;
    for (int level = 2; level >= 0; --level)
    {
        unsigned shift = PAGE_SHIFT + 9u * (unsigned)level;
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
            table = ppn << PAGE_SHIFT;
            continue;
        }
        uint64_t offset_mask = (UINT64_C(1) << shift) - 1;
        if (((ppn << PAGE_SHIFT) & offset_mask) ||
            !leaf_permission_ok(pte, priv, cpu->csr[CSR_MSTATUS], access))
            return page_fault;
        *pa = (ppn << PAGE_SHIFT) | (va & offset_mask);
        if (!physical_access_ok(core, *pa, width, priv, access))
            return access_fault(access);
        if (update_ad && (pte & ad_bits) != ad_bits)
        {
            if (!pte_access_ok(core, address, PMP_W) || !core->bus.write ||
                core->bus.write(core->bus.opaque, address, 8, pte | ad_bits))
                return access_fault(access);
            pte |= ad_bits;
        }
        if (pte & PTE_A)
        {
            *entry = (Sv39TlbEntry){
                .vpn = va >> PAGE_SHIFT,
                .satp = satp,
                .generation = cpu->tlb_generation,
                .page_and_flags = (*pa & ~PAGE_MASK) | (pte & PAGE_MASK),
            };
        }
        return 0;
    }
    return page_fault;
}

static int translate_sv39(INCore *core, uint64_t va, unsigned width, unsigned priv,
                          MmuAccess access, int update_ad, uint64_t *pa)
{
    const RISCVSIMCPUState *cpu = core->simcpu;
    uint64_t vpn = va >> PAGE_SHIFT;
    Sv39TlbEntry *tlb = access == MMU_FETCH ? core->itlb : core->dtlb;
    Sv39TlbEntry *entry = &tlb[vpn & (SV39_TLB_ENTRIES - 1)];
    unsigned ad_bits = PTE_A | (access == MMU_STORE || access == MMU_AMO ? PTE_D : 0);
    uint64_t page_and_flags = entry->page_and_flags;
    /* Walk again if A/D is missing, even for a probe. SC must check its
     * reservation against the same translation it uses to update A/D. */
    if ((page_and_flags & ad_bits) == ad_bits && entry->vpn == vpn &&
        entry->satp == cpu->csr[CSR_SATP] && entry->generation == cpu->tlb_generation &&
        leaf_permission_ok(page_and_flags, priv, cpu->csr[CSR_MSTATUS], access))
    {
        *pa = (page_and_flags & ~PAGE_MASK) | (va & PAGE_MASK);
        return physical_access_ok(core, *pa, width, priv, access) ? 0 : access_fault(access);
    }
    return walk_sv39(core, va, width, priv, access, ad_bits, update_ad, entry, pa);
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
    if (priv != PRIV_M && (core->simcpu->csr[CSR_SATP] & SATP_MODE_MASK) == SATP_MODE_SV39)
        return translate_sv39(core, va, width, priv, access, update_ad, pa);
#else
    (void)update_ad;
#endif
    *pa = va;
    return physical_access_ok(core, *pa, width, priv, access) ? 0 : access_fault(access);
}
