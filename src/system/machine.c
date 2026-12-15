#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L /* 让 glibc 声明 nanosleep（限速演示用） */
#endif

#include "machine.h"
#include "../core/csr.h"

#ifdef _WIN32
#include <windows.h>
#else
#include <time.h>
#endif

/* --throttle：把模拟速度降到“每秒 cps 个周期”，方便终端里现场交互演示。
 * 不设置时保持全速（行为与原实现一致）。 */
static void throttle_wait(uint64_t cps)
{
    if (!cps)
        return;
#ifdef _WIN32
    unsigned ms = (unsigned)(1000u / cps);
    Sleep(ms ? ms : 1u);
#else
    const uint64_t ns = 1000000000ULL / cps;
    const struct timespec req = {
        .tv_sec = (time_t)(ns / 1000000000ULL),
        .tv_nsec = ns ? (long)(ns % 1000000000ULL) : 1,
    };
    (void)nanosleep(&req, NULL);
#endif
}

static void update_level(SimPlic *plic, unsigned source, int level)
{
    /* Completion requeues a level that is still asserted inside the PLIC. */
    if (level != !!(plic->level & (UINT32_C(1) << source)))
        sim_plic_set_level(plic, source, level);
}

static uint64_t machine_interrupt_pending(void *opaque)
{
    SimMemory *memory = opaque;
    SimPlic *plic = &memory->plic;
    update_level(plic, SIM_PLIC_UART_IRQ, sim_uart_irq(&memory->uart));
    update_level(plic, SIM_PLIC_VIRTIO_IRQ, sim_virtio_irq(&memory->disk));
    uint64_t lines = sim_timer_pending(&memory->timer) ? MIP_MTIP : 0;
    if (plic->pending)
    {
        if (sim_plic_pending(plic, 0)) lines |= MIP_MEIP;
        if (sim_plic_pending(plic, 1)) lines |= MIP_SEIP;
    }
    return lines;
}

static uint64_t machine_time(void *opaque)
{
    return ((const SimMemory *)opaque)->timer.mtime;
}

static void machine_dma_written(void *opaque)
{
    /* Conservative allowed LR/SC failure: any device write clears the reservation. */
    ((SimMachine *)opaque)->cpu.reservation_valid = false;
}

void sim_machine_init(SimMachine *machine, SimMemory *memory, const SimMachineSetup *setup)
{
    machine->memory = memory;
    machine->throttle = setup->throttle;
    memory->disk.dma_opaque = machine;
    memory->disk.dma_written = machine_dma_written;
    in_core_init(&machine->core, &machine->cpu, &(CoreSetup){
        .count = setup->count,
        .base = setup->base,
        .entry = setup->entry,
        .bus = sim_memory_bus(memory),
        .interrupt_pending = machine_interrupt_pending,
        .read_time = machine_time,
        .trace = setup->trace,
        .config = setup->config,
    });
}

static int machine_cycle(SimMachine *machine)
{
    /* 停顿也计时；宿主机运行速度不影响设备时间。 */
    /* 限速演示时每拍都检查串口输入，保证键盘输入能及时被 CPU 看到。 */
    if (machine->throttle || (machine->cpu.clock & 255u) == 0)
        sim_uart_poll(&machine->memory->uart);
    sim_timer_advance(&machine->memory->timer, 1);
    return in_core_step(&machine->core);
}

void sim_machine_step(SimMachine *machine)
{
    if (!in_core_finished(&machine->core))
        machine_cycle(machine);
}

SimMachineResult sim_machine_run(SimMachine *machine, uint64_t cycles)
{
    int finished = in_core_finished(&machine->core);
    for (uint64_t i = 0; i < cycles && !finished; ++i)
    {
        finished = machine_cycle(machine);
        throttle_wait(machine->throttle);
    }
    if (machine->cpu.trapped)
        return SIM_MACHINE_TRAP;
    return finished ? SIM_MACHINE_COMPLETE : SIM_MACHINE_TIMEOUT;
}
