#include "core_internal.h"
#include "csr.h"
#include "mmu.h"
#include "../utils/trace.h"

void in_core_memory(INCore *core)
{
    if (!core->memory.has_data)
        return;
    trace_stage(core, "MEM", core->memory);
    if (!core->memory.latch.exception &&
        (core->memory.latch.insn & OPCODE_MASK) == OPCODE_AMO)
    {
        in_core_atomic_memory(core);
        return;
    }
    core->next_commit = core->memory;
    InsnLatch *l = &core->next_commit.latch;

    unsigned op = l->insn & OPCODE_MASK, f3 = (l->insn >> 12) & 7;
    if (l->exception || (op != OPCODE_LOAD && op != OPCODE_STORE))
        return;
    unsigned width = 1u << (f3 & 3);
    uint64_t address = l->result;
    l->mem_addr = address;
    if (address & (width - 1))
        l->exception = op == OPCODE_LOAD ? 5 : 7;
    else
    {
        int cause = mmu_translate(core, address, width, op == OPCODE_LOAD ? MMU_LOAD : MMU_STORE,
                                   0, &l->mem_paddr);
        if (cause)
            l->exception = cause + 1;
        else if (!core->bus.probe && (!core->data || l->mem_paddr > core->data_size ||
                                      width > core->data_size - l->mem_paddr))
            l->exception = op == OPCODE_LOAD ? 6 : 8;
    }
    if (l->exception)
    {
        l->tval = address;
        return;
    }
    /* Actual accesses and A/D updates occur at retirement for both backends. */
}
