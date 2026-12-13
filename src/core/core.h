#ifndef RISCVSIM_CORE_H
#define RISCVSIM_CORE_H

#include "branch_predictor.h"
#include "cpu_latches.h"
#include "xlen.h"
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>

struct RISCVSIMCPUState;
struct TraceWriter;

/* Physical bus: probe has no side effects. access: read=0, write=1, fetch=2, atomic RAM=3. */
typedef struct SimBus
{
    void *opaque;
    int (*probe)(void *, uint64_t, unsigned, int);
    int (*read)(void *, uint64_t, unsigned, uint64_t *);
    int (*write)(void *, uint64_t, unsigned, uint64_t);
} SimBus;

/* Blocking EX latency in simulated cycles. */
#define M_EX_MUL_CYCLES 1
#define M_EX_DIV_CYCLES 1

typedef struct CoreConfig
{
    uint64_t stop_pc;
    int stop_pc_valid;
    int unrestricted_fetch; /* System/ELF execution may fetch anywhere allowed by MMU/PMP. */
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
    CoreConfig config;
    CoreStats stats;
    BranchPredictor predictor;

    CPUStage fetch;
    CPUStage decode;
    CPUStage execute;
    CPUStage memory;
    CPUStage commit;

    CPUStage next_decode, next_execute, next_memory, next_commit;

    const uint32_t *program;
    size_t program_size;
    size_t fetch_index;
    uint64_t program_base;
    uint64_t fetch_pc;
    int fetch_done, stalled, redirected, halted;
    int memory_stalled;
    int execute_stalled;

    uint8_t *data;
    size_t data_size;

    SimBus bus;
    uint64_t (*interrupt_pending)(void *);
    uint64_t (*read_time)(void *);
    int irq_draining;
    struct TraceWriter *trace;
    struct RISCVSIMCPUState *simcpu;
#if RISCV_XLEN == 64
    Sv39TlbEntry itlb[SV39_TLB_ENTRIES];
    Sv39TlbEntry dtlb[SV39_TLB_ENTRIES];
#endif
} INCore;

void in_core_init(INCore *core, struct RISCVSIMCPUState *cpu, const CoreSetup *setup);

int in_core_finished(const INCore *core);

void in_core_run(INCore *core, uint64_t cycles);
int in_core_run_5_stage(INCore *core);

#endif
