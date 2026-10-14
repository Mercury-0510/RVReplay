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

int in_core_commit(INCore *core);
int in_core_enter_trap(INCore *core, uint64_t cause, uint64_t pc, uint64_t tval);
void in_core_memory(INCore *core);
void in_core_atomic_memory(INCore *core);
void in_core_execute(INCore *core);
void in_core_decode(INCore *core);
void in_core_fetch(INCore *core);

void in_core_invalidate_reservation(INCore *core, uint64_t address, unsigned width);

#endif
