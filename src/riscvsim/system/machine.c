#include "machine.h"

static int machine_timer_pending(void *opaque)
{
    const SimMemory *memory = opaque;
    return sim_timer_pending(&memory->timer);
}

void sim_machine_init(SimMachine *machine, SimMemory *memory, const SimMachineSetup *setup)
{
    machine->memory = memory;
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
    if ((machine->cpu.clock & 255u) == 0)
        sim_uart_poll(&machine->memory->uart);
    sim_timer_advance(&machine->memory->timer, 1);
    in_core_run(&machine->core, 1);
}

SimMachineResult sim_machine_run(SimMachine *machine, uint64_t cycles)
{
    for (uint64_t i = 0; i < cycles && !in_core_finished(&machine->core); ++i)
        sim_machine_step(machine);
    if (machine->cpu.trapped)
        return SIM_MACHINE_TRAP;
    return in_core_finished(&machine->core) ? SIM_MACHINE_COMPLETE : SIM_MACHINE_TIMEOUT;
}
