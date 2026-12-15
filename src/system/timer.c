#include "timer.h"

int sim_timer_init(SimTimer *timer, uint32_t cycles_per_tick)
{
    if (!cycles_per_tick)
        return -1;
    *timer = (SimTimer){.mtimecmp = UINT64_MAX, .cycles_per_tick = cycles_per_tick};
    return 0;
}

void sim_timer_advance(SimTimer *timer, uint64_t cycles)
{
    /* The machine advances even on stalls. Avoid division on this hot path. */
    if (cycles == 1)
    {
        if (++timer->remainder == timer->cycles_per_tick)
        {
            timer->remainder = 0;
            ++timer->mtime;
        }
        return;
    }
    /* 先除后加，避免 cycles + remainder 在大批量推进时溢出。 */
    uint64_t remainder = cycles % timer->cycles_per_tick + timer->remainder;
    timer->mtime += cycles / timer->cycles_per_tick + remainder / timer->cycles_per_tick;
    timer->remainder = (uint32_t)(remainder % timer->cycles_per_tick);
}

int sim_timer_pending(const SimTimer *timer)
{
    return timer->mtime >= timer->mtimecmp;
}

int sim_timer_probe(uint64_t addr, unsigned width, int access)
{
    return (width == 4 || width == 8) && (access == 0 || access == 1) &&
           (addr == SIM_MTIME || (width == 4 && addr == SIM_MTIME + 4) ||
            addr == SIM_MTIMECMP || (width == 4 && addr == SIM_MTIMECMP + 4)) ? 0 : -1;
}

int sim_timer_read(const SimTimer *timer, uint64_t addr, unsigned width, uint64_t *value)
{
    if (sim_timer_probe(addr, width, 0))
        return -1;
    uint64_t reg = addr >= SIM_MTIME ? timer->mtime : timer->mtimecmp;
    *value = width == 8 ? reg : (uint32_t)(reg >> ((addr & 4) ? 32 : 0));
    return 0;
}

int sim_timer_write(SimTimer *timer, uint64_t addr, unsigned width, uint64_t value)
{
    if (sim_timer_probe(addr, width, 1))
        return -1;
    uint64_t *reg = addr >= SIM_MTIME ? &timer->mtime : &timer->mtimecmp;
    if (width == 8) { *reg = value; return 0; }
    value = (uint32_t)value;
    unsigned shift = (addr & 4) ? 32 : 0;
    *reg = (*reg & ~(UINT64_C(0xffffffff) << shift)) | ((uint64_t)value << shift);
    return 0;
}
