#ifndef RISCVSIM_OPCODES_H
#define RISCVSIM_OPCODES_H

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

#endif
