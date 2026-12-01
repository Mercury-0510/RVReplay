#ifndef RISCVSIM_MMU_H
#define RISCVSIM_MMU_H

#include "core.h"

#define SATP_MODE_SV39 (UINT64_C(8) << 60)
#define SATP_PPN_MASK ((UINT64_C(1) << 44) - 1)

typedef enum MmuAccess
{
    MMU_FETCH,
    MMU_LOAD,
    MMU_STORE,
    MMU_AMO
} MmuAccess;

/* Translate a naturally aligned access and check physical PMP/PMA permissions.
 * Returns 0 on success, otherwise an architectural access/page-fault cause.
 * The caller supplies the original VA as tval. update_ad permits hardware A/D
 * updates; use 0 for speculative data probes and 1 for an actual access.
 * Page tables must reside in RAM. No TLB or page-walk cycle timing is modeled. */
int mmu_translate(INCore *core, uint64_t va, unsigned width, MmuAccess access,
                  int update_ad, uint64_t *pa);

#endif
