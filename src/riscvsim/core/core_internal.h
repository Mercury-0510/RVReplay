#ifndef RISCVSIM_CORE_INTERNAL_H
#define RISCVSIM_CORE_INTERNAL_H

#include "core.h"
#include "opcodes.h"

/* Unsigned arithmetic keeps sign extension independent of host signed shifts. */
static inline uint64_t rv_sext(uint64_t value, unsigned bits)
{
    uint64_t sign = UINT64_C(1) << (bits - 1);
    uint64_t mask = bits == 64 ? UINT64_MAX : (UINT64_C(1) << bits) - 1;
    return ((value & mask) ^ sign) - sign;
}

static inline uint64_t rv_branch_offset(uint32_t insn)
{
    return rv_sext(((insn >> 31) << 12) | (((insn >> 7) & 1) << 11) |
                   (((insn >> 25) & 63) << 5) | (((insn >> 8) & 15) << 1), 13);
}

static inline bool rv_valid_branch_funct3(unsigned funct3)
{
    return funct3 != 2 && funct3 != 3;
}

static inline uint64_t rv_jal_offset(uint32_t insn)
{
    return rv_sext(((insn >> 31) << 20) | (((insn >> 12) & 255) << 12) |
                   (((insn >> 20) & 1) << 11) | (((insn >> 21) & 1023) << 1), 21);
}

static inline uint64_t rv_control_next_pc(const InsnLatch *latch, bool taken)
{
    if (!taken)
        return rv_word(latch->pc + 4);
    if ((latch->insn & OPCODE_MASK) == OPCODE_JALR)
        return rv_word((latch->rs1_value + latch->imm) & ~UINT64_C(1));
    return rv_word(latch->pc + latch->imm);
}

int in_core_commit(INCore *core);
int in_core_enter_trap(INCore *core, uint64_t cause, uint64_t pc, uint64_t tval);
void in_core_memory(INCore *core);
void in_core_atomic_memory(INCore *core);
void in_core_execute(INCore *core);
void in_core_decode(INCore *core);
void in_core_fetch(INCore *core);

void in_core_invalidate_reservation(INCore *core, uint64_t address, unsigned width);

#endif
