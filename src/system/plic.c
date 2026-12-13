#include "plic.h"

void sim_plic_init(SimPlic *plic)
{
    *plic = (SimPlic){0};
}

void sim_plic_set_level(SimPlic *plic, unsigned source, int level)
{
    if (!source || source >= SIM_PLIC_SOURCES)
        return;
    uint32_t bit = UINT32_C(1) << source;
    if (level)
    {
        plic->level |= bit;
        if (!(plic->active & bit))
        {
            plic->pending |= bit;
            plic->active |= bit;
        }
    }
    else
        plic->level &= ~bit; /* A queued request survives deassertion. */
}

static unsigned best_source(const SimPlic *plic, unsigned context)
{
    unsigned best = 0;
    uint32_t candidates = plic->pending & plic->enable[context];
    if (!candidates)
        return 0;
    for (unsigned source = 1; source < SIM_PLIC_SOURCES; ++source)
        if ((candidates & (UINT32_C(1) << source)) &&
            plic->priority[source] > plic->priority[best])
            best = source; /* Ascending scan breaks equal priorities by lowest ID. */
    return best;
}

int sim_plic_pending(const SimPlic *plic, unsigned context)
{
    if (context >= SIM_PLIC_CONTEXTS)
        return 0;
    unsigned source = best_source(plic, context);
    return source && plic->priority[source] > plic->threshold[context];
}

int sim_plic_probe(uint64_t addr, unsigned width, int access)
{
    if (width != 4 || (addr & 3) || (access != 0 && access != 1) || addr < SIM_PLIC_BASE)
        return -1;
    uint64_t offset = addr - SIM_PLIC_BASE;
    if (offset < SIM_PLIC_SOURCES * 4u || offset == 0x1000u)
        return 0;
    for (unsigned c = 0; c < SIM_PLIC_CONTEXTS; ++c)
        if (addr == SIM_PLIC_ENABLE(c) || addr == SIM_PLIC_THRESHOLD(c) ||
            addr == SIM_PLIC_CLAIM(c))
            return 0;
    return -1;
}

int sim_plic_read(SimPlic *plic, uint64_t addr, uint64_t *value)
{
    if (sim_plic_probe(addr, 4, 0))
        return -1;
    uint64_t offset = addr - SIM_PLIC_BASE;
    if (offset < SIM_PLIC_SOURCES * 4u)
        *value = plic->priority[offset / 4];
    else if (offset == 0x1000u)
        *value = plic->pending;
    else
        for (unsigned c = 0; c < SIM_PLIC_CONTEXTS; ++c)
        {
            if (addr == SIM_PLIC_ENABLE(c))
                *value = plic->enable[c];
            else if (addr == SIM_PLIC_THRESHOLD(c))
                *value = plic->threshold[c];
            else if (addr == SIM_PLIC_CLAIM(c))
            {
                unsigned source = best_source(plic, c); /* Claim ignores threshold. */
                *value = source;
                plic->pending &= ~(UINT32_C(1) << source);
            }
        }
    return 0;
}

int sim_plic_write(SimPlic *plic, uint64_t addr, uint64_t value)
{
    if (sim_plic_probe(addr, 4, 1))
        return -1;
    value = (uint32_t)value;
    uint64_t offset = addr - SIM_PLIC_BASE;
    if (offset < SIM_PLIC_SOURCES * 4u)
    {
        if (offset) /* Source 0 always has priority zero. */
            plic->priority[offset / 4] = (uint32_t)value & 7u;
    }
    else
        for (unsigned c = 0; c < SIM_PLIC_CONTEXTS; ++c)
        {
            if (addr == SIM_PLIC_ENABLE(c))
                plic->enable[c] = (uint32_t)value & ~UINT32_C(1);
            else if (addr == SIM_PLIC_THRESHOLD(c))
                plic->threshold[c] = (uint32_t)value & 7u;
            else if (addr == SIM_PLIC_CLAIM(c) && value > 0 && value < SIM_PLIC_SOURCES)
            {
                uint32_t bit = UINT32_C(1) << value;
                /* Ignore disabled IDs and completions with no outstanding claim. */
                if ((plic->enable[c] & bit) && (plic->active & bit) && !(plic->pending & bit))
                {
                    plic->active &= ~bit;
                    sim_plic_set_level(plic, (unsigned)value, (plic->level & bit) != 0);
                }
            }
        }
    return 0; /* Pending register is read-only. */
}
