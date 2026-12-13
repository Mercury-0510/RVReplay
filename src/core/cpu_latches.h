#ifndef RISCVSIM_CPU_LATCHES_H
#define RISCVSIM_CPU_LATCHES_H

#include <stdint.h>

typedef enum AtomicPhase
{
    ATOMIC_READ = 0,
    ATOMIC_MODIFY,
    ATOMIC_WRITE
} AtomicPhase;

typedef struct InsnLatch
{
    uint64_t pc;
    uint64_t predicted_pc;
    uint32_t insn;
    int branch_taken;
    uint64_t rs1_value;
    uint64_t rs2_value;
    int rs1_from_wb;
    int rs2_from_wb;
    uint64_t imm;
    uint64_t result;
    uint64_t mem_addr;
    uint64_t mem_paddr; /* Physical address; mem_addr remains the architectural VA. */
    uint64_t mem_value;
    AtomicPhase atomic_phase;
    int m_result_ready;
    unsigned ex_cycles_left;
    unsigned rd;
    unsigned rs1;
    unsigned rs2;
    int writes_rd;
    int exception; /* cause + 1; zero means no exception. */
    uint64_t tval;
    uint32_t csr_addr;
    uint8_t prediction_counter; /* History read in IF, carried to EX for tracing. */
    uint8_t counter_before, counter_after; /* WB training of the same history entry. */
} InsnLatch;

typedef struct CPUStage
{
    int has_data;
    InsnLatch latch;
} CPUStage;

#endif
