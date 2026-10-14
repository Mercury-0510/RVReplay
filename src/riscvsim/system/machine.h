#ifndef SIM_MACHINE_H
#define SIM_MACHINE_H

#include "memory.h"
#include "../core/cpu_state.h"

typedef struct SimMachineSetup {
    uint64_t base, entry;
    size_t count;
    CoreConfig config;
    FILE *commit_trace;
    int stage_trace;
} SimMachineSetup;

typedef struct SimMachine {
    RISCVSIMCPUState cpu;
    INCore core;
    SimMemory *memory;
} SimMachine;

typedef enum SimMachineResult {
    SIM_MACHINE_COMPLETE,
    SIM_MACHINE_TRAP,
    SIM_MACHINE_TIMEOUT
} SimMachineResult;

void sim_machine_init(SimMachine *machine, SimMemory *memory, const SimMachineSetup *setup);

void sim_machine_step(SimMachine *machine);
SimMachineResult sim_machine_run(SimMachine *machine, uint64_t cycles);

#endif
