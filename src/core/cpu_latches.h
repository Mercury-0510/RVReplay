#ifndef RISCVSIM_CPU_LATCHES_H
#define RISCVSIM_CPU_LATCHES_H

#include <stdbool.h>
#include <stdint.h>

/* The stage that invalidates all younger work. Values also encode RVT2 FLAGS. */
typedef enum PipelineFlush
{
    FLUSH_NONE,
    FLUSH_ID,
    FLUSH_EX,
    FLUSH_MEM,
    FLUSH_WB
} PipelineFlush;

typedef enum AtomicPhase
{
    ATOMIC_READ = 0,
    ATOMIC_MODIFY,
    ATOMIC_WRITE
} AtomicPhase;

/* Architectural exception causes stored in InsnLatch. */
typedef enum ExceptionCause
{
    EXC_INSN_MISALIGNED = 0,
    EXC_INSN_ACCESS = 1,
    EXC_ILLEGAL_INSN = 2,
    EXC_BREAKPOINT = 3,
    EXC_LOAD_MISALIGNED = 4,
    EXC_LOAD_ACCESS = 5,
    EXC_STORE_MISALIGNED = 6,
    EXC_STORE_ACCESS = 7,
    EXC_ECALL_U = 8,
    EXC_ECALL_S = 9,
    EXC_ECALL_M = 11,
    EXC_INSN_PAGE_FAULT = 12,
    EXC_LOAD_PAGE_FAULT = 13,
    EXC_STORE_PAGE_FAULT = 15
} ExceptionCause;

typedef struct InsnLatch
{
    uint64_t pc;              /* Instruction PC; set in IF. */
    uint64_t predicted_pc;    /* Next PC predicted in IF; consumed in EX/WB. */
    uint64_t rs1_value;       /* Operand values captured in ID (or refreshed from WB). */
    uint64_t rs2_value;
    uint64_t imm;             /* Decoded immediate; set in ID. */
    uint64_t result;          /* ALU/CSR/load result; produced in EX and finalized in WB. */
    uint64_t mem_addr;        /* Architectural effective address; set in EX. */
    uint64_t mem_paddr;       /* Physical address; mem_addr remains the architectural VA. */
    uint64_t mem_value;       /* Store/AMO write data. */
    uint64_t tval;            /* Trap value accompanying a fault or trap. */
    uint32_t insn;            /* Raw instruction bits; set in IF. */
    AtomicPhase atomic_phase; /* Blocking AMO sub-cycle state; used only in MEM. */
    unsigned ex_cycles_left;  /* Remaining blocking EX cycles for MUL/DIV. */
    uint16_t csr_addr;        /* CSR address for Zicsr instructions. */
    uint8_t rd, rs1, rs2;     /* Register indices decoded in ID. */
    bool writes_rd;           /* Instruction writes rd. */
    bool branch_taken;        /* Resolved branch/JAL/JALR outcome. */
    bool rs1_from_wb, rs2_from_wb; /* Operand must be refreshed from WB state in EX. */
    bool m_result_ready;      /* Blocking MUL/DIV result already computed. */
    uint8_t prediction_counter; /* History read in IF, carried to EX for tracing. */
    uint8_t counter_before, counter_after; /* WB training of the same history entry. */
    bool has_exception;       /* Set when exception_cause is valid. */
    uint8_t exception_cause;  /* Architectural exception cause. */
} InsnLatch;

typedef struct CPUStage
{
    bool has_data;
    InsnLatch latch;
} CPUStage;

static inline void latch_set_exception(InsnLatch *latch, unsigned cause)
{
    latch->has_exception = true;
    latch->exception_cause = (uint8_t)cause;
}

#endif
