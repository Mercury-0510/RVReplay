#ifndef RISCVSIM_CORE_H
#define RISCVSIM_CORE_H

#include "branch_predictor.h"
#include "cpu_latches.h"
#include "xlen.h"
#include <stdint.h>
#include <stddef.h>

struct RISCVSIMCPUState;
struct TraceWriter;

typedef enum SimBusAccess
{
    SIM_BUS_READ = 0,
    SIM_BUS_WRITE = 1,
    SIM_BUS_FETCH = 2,
    SIM_BUS_ATOMIC_RAM = 3
} SimBusAccess;

/* Physical bus: probe has no side effects. access uses SimBusAccess. */
typedef struct SimBus
{
    void *opaque;
    int (*probe)(void *, uint64_t, unsigned, int);
    int (*read)(void *, uint64_t, unsigned, uint64_t *);
    int (*write)(void *, uint64_t, unsigned, uint64_t);
} SimBus;

/* Defaults for builds outside CMake. Blocking EX latency includes the issue cycle. */
#ifndef M_EX_MUL_CYCLES
#define M_EX_MUL_CYCLES 1
#endif
#ifndef M_EX_DIV_CYCLES
#define M_EX_DIV_CYCLES 1
#endif

typedef struct CoreConfig
{
    uint64_t stop_pc;
    bool stop_pc_valid;
    bool unrestricted_fetch; /* System/ELF execution may fetch anywhere allowed by MMU/PMP. */
    BranchPredictionMode branch_prediction;
} CoreConfig;

typedef struct CoreSetup
{
    const uint32_t *program;
    size_t count; /* Bounded fetch window size in words; ignored by unrestricted bus fetch. */
    uint8_t *data;
    size_t data_size;

    uint64_t base, entry; /* Fetch window base and reset PC. */

    SimBus bus;
    uint64_t (*interrupt_pending)(void *); /* Physical MTIP/MEIP/SEIP levels. */
    uint64_t (*read_time)(void *);
    struct TraceWriter *trace;

    CoreConfig config;
} CoreSetup;

typedef struct CoreStats
{
    uint64_t stalls;
    uint64_t flushes;
    uint64_t memory_stalls;
    uint64_t execute_stalls;
    uint64_t retired;
    uint64_t forwarded_operands;
    uint64_t conditional_branches;
    uint64_t branch_mispredictions;
} CoreStats;

#if RISCV_XLEN == 64
#define SV39_TLB_ENTRIES 64

typedef struct Sv39TlbEntry
{
    uint64_t vpn;
    uint64_t satp;
    uint64_t generation;
    uint64_t page_and_flags; /* 4 KiB physical page with leaf PTE flags in the low bits. */
} Sv39TlbEntry;
#endif

typedef struct INCore
{
    /* Configuration and statistics. */
    CoreConfig config;
    CoreStats stats;
    BranchPredictor predictor;

    /* Pipeline registers: each stage owns its instruction until the clock edge.
     * IF is scratch for this cycle. */
    CPUStage fetch;
    CPUStage decode;
    CPUStage execute;
    CPUStage memory;
    CPUStage commit;
    uint64_t fetch_pc;
    bool fetch_done;
    bool stalled, redirected, halted;
    bool memory_stalled;
    bool execute_stalled;
    bool irq_draining;

    /* Immutable or externally owned execution resources. */
    const uint32_t *program;
    size_t program_size;
    uint64_t program_base;
    uint8_t *data;
    size_t data_size;
    SimBus bus;
    uint64_t (*interrupt_pending)(void *);
    uint64_t (*read_time)(void *);
    struct TraceWriter *trace;
    struct RISCVSIMCPUState *simcpu;

    /* Address-translation caches (RV64 Sv39). */
#if RISCV_XLEN == 64
    Sv39TlbEntry itlb[SV39_TLB_ENTRIES];
    Sv39TlbEntry dtlb[SV39_TLB_ENTRIES];
#endif
} INCore;

void in_core_init(INCore *core, struct RISCVSIMCPUState *cpu, const CoreSetup *setup);

int in_core_finished(const INCore *core);

void in_core_run(INCore *core, uint64_t cycles);
/* Advance a running core by one cycle, returning nonzero when it stops. */
int in_core_step(INCore *core);
/* Evaluate a live pipeline and latch its results. The caller advances the clock. */
int in_core_run_5_stage(INCore *core);

#endif
