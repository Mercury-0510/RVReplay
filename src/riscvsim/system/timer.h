#ifndef SIM_TIMER_H
#define SIM_TIMER_H

#include <stdint.h>

/* 单核 CLINT 风格布局，只实现机器定时器，不包含软件中断寄存器。 */
#define SIM_MTIMECMP UINT32_C(0x02004000)
#define SIM_MTIME    UINT32_C(0x0200bff8)
#define SIM_TIMER_CYCLES_PER_TICK 100u

typedef struct SimTimer {
    uint64_t mtime;    /* machine time：机器时间计数，单位是定时器 tick。 */
    uint64_t mtimecmp; /* machine time compare：达到此值时中断待决。 */
    uint32_t cycles_per_tick;
    uint32_t remainder; /* 尚不足一个 tick 的模拟周期数。 */
} SimTimer;

/* 分频值必须非零；复位时 mtime=0，mtimecmp=UINT64_MAX。 */
int sim_timer_init(SimTimer *timer, uint32_t cycles_per_tick);
void sim_timer_advance(SimTimer *timer, uint64_t cycles);
/* MTIP (machine timer interrupt pending)：电平信号，与 CPU 中断使能无关。 */
int sim_timer_pending(const SimTimer *timer);
/* 支持对齐的 64 位寄存器和 32 位半部；probe 无副作用。 */
int sim_timer_probe(uint64_t addr, unsigned width, int access);
int sim_timer_read(const SimTimer *timer, uint64_t addr, unsigned width, uint64_t *value);
int sim_timer_write(SimTimer *timer, uint64_t addr, unsigned width, uint64_t value);

#endif
