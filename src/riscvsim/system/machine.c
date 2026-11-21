#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L /* 让 glibc 声明 nanosleep（限速演示用） */
#endif

#include "machine.h"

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
    struct timespec req;
    req.tv_sec = 0;
    req.tv_nsec = (long)(1000000000ULL / cps);
    if (req.tv_nsec < 1)
        req.tv_nsec = 1;
    (void)nanosleep(&req, NULL);
#endif
}

static int machine_timer_pending(void *opaque)
{
    const SimMemory *memory = opaque;
    return sim_timer_pending(&memory->timer);
}

void sim_machine_init(SimMachine *machine, SimMemory *memory, const SimMachineSetup *setup)
{
    machine->memory = memory;
    machine->throttle = setup->throttle;
    in_core_init(&machine->core, &machine->cpu, &(CoreSetup){
        .count = setup->count,
        .base = setup->base,
        .entry = setup->entry,
        .bus = sim_memory_bus(memory),
        .timer_pending = machine_timer_pending,
        .commit_trace = setup->commit_trace,
        .stage_trace = setup->stage_trace,
        .config = setup->config,
    });
}

void sim_machine_step(SimMachine *machine)
{
    if (in_core_finished(&machine->core))
        return;
    /* 停顿也计时；宿主机运行速度不影响设备时间。 */
    /* 限速演示时每拍都检查串口输入，保证键盘输入能及时被 CPU 看到。 */
    if (machine->throttle || (machine->cpu.clock & 255u) == 0)
        sim_uart_poll(&machine->memory->uart);
    sim_timer_advance(&machine->memory->timer, 1);
    in_core_run(&machine->core, 1);
}

SimMachineResult sim_machine_run(SimMachine *machine, uint64_t cycles)
{
    for (uint64_t i = 0; i < cycles && !in_core_finished(&machine->core); ++i)
    {
        sim_machine_step(machine);
        throttle_wait(machine->throttle);
    }
    if (machine->cpu.trapped)
        return SIM_MACHINE_TRAP;
    return in_core_finished(&machine->core) ? SIM_MACHINE_COMPLETE : SIM_MACHINE_TIMEOUT;
}
