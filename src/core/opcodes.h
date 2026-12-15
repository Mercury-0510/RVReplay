#ifndef RISCVSIM_OPCODES_H
#define RISCVSIM_OPCODES_H

#include <stdbool.h>
#include <stdint.h>

#define NUM_INT_REG 32

#define OPCODE_MASK     0x7fu
#define OPCODE_LUI      0x37u
#define OPCODE_AUIPC    0x17u
#define OPCODE_JAL      0x6fu
#define OPCODE_JALR     0x67u
#define OPCODE_BRANCH   0x63u
#define OPCODE_LOAD     0x03u
#define OPCODE_STORE    0x23u
#define OPCODE_AMO      0x2fu
#define OPCODE_OP_IMM   0x13u
#define OPCODE_OP_IMM_32 0x1bu
#define OPCODE_OP_32     0x3bu
#define OPCODE_OP       0x33u
#define OPCODE_MISC_MEM 0x0fu
#define OPCODE_SYSTEM   0x73u

#define INSN_ECALL 0x00000073u
#define INSN_EBREAK 0x00100073u
#define INSN_MRET 0x30200073u
#define INSN_SRET 0x10200073u
#define INSN_WFI 0x10500073u
#define INSN_SFENCE_VMA 0x12000073u
#define SFENCE_VMA_MASK 0xfe007fffu

#define FUNCT7_MULDIV 0x01u
#define FUNCT7_ALT 0x20u
#define FUNCT7_SHIFT_ALT (FUNCT7_ALT >> 1)

/* Instruction field extraction. */
static inline unsigned insn_rd(uint32_t insn) { return (insn >> 7) & 31u; }
static inline unsigned insn_rs1(uint32_t insn) { return (insn >> 15) & 31u; }
static inline unsigned insn_rs2(uint32_t insn) { return (insn >> 20) & 31u; }
static inline unsigned insn_funct3(uint32_t insn) { return (insn >> 12) & 7u; }
static inline unsigned insn_funct7(uint32_t insn) { return insn >> 25; }
static inline unsigned insn_shift_funct6(uint32_t insn) { return insn_funct7(insn) >> 1; }
static inline unsigned insn_amo_op(uint32_t insn) { return insn >> 27; }
static inline unsigned rv_mem_width(unsigned funct3) { return 1u << (funct3 & 3u); }
static inline unsigned rv_insn_width(uint32_t insn) { return rv_mem_width(insn_funct3(insn)); }

typedef enum BranchCondition
{
    BRANCH_BEQ = 0,
    BRANCH_BNE = 1,
    BRANCH_BLT = 4,
    BRANCH_BGE = 5,
    BRANCH_BLTU = 6,
    BRANCH_BGEU = 7
} BranchCondition;

static inline bool rv_valid_branch_funct3(unsigned funct3)
{
    return funct3 == BRANCH_BEQ || funct3 == BRANCH_BNE || funct3 == BRANCH_BLT ||
           funct3 == BRANCH_BGE || funct3 == BRANCH_BLTU || funct3 == BRANCH_BGEU;
}

typedef enum MulDivOperation
{
    MULDIV_MUL = 0,
    MULDIV_MULH = 1,
    MULDIV_MULHSU = 2,
    MULDIV_MULHU = 3,
    MULDIV_DIV = 4,
    MULDIV_DIVU = 5,
    MULDIV_REM = 6,
    MULDIV_REMU = 7
} MulDivOperation;

typedef enum AmoOperation
{
    AMO_OP_ADD = 0x00,
    AMO_OP_SWAP = 0x01,
    AMO_OP_LR = 0x02,
    AMO_OP_SC = 0x03,
    AMO_OP_XOR = 0x04,
    AMO_OP_OR = 0x08,
    AMO_OP_AND = 0x0c,
    AMO_OP_MIN = 0x10,
    AMO_OP_MAX = 0x14,
    AMO_OP_MINU = 0x18,
    AMO_OP_MAXU = 0x1c
} AmoOperation;

#endif
