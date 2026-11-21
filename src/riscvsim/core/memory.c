#include "core_internal.h"
#include "csr.h"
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
    else if (!csr_pmp_ok(core->simcpu, address, width,
                         op == OPCODE_LOAD ? PMP_ACCESS_LOAD : PMP_ACCESS_STORE))
        l->exception = op == OPCODE_LOAD ? 6 : 8;
    else if (core->bus.probe
             ? core->bus.probe(core->bus.opaque, address, width, op == OPCODE_STORE)
             : (!core->data || address > core->data_size || width > core->data_size - address))
        l->exception = op == OPCODE_LOAD ? 6 : 8;
    if (l->exception)
    {
        l->tval = address;
        return;
    }
    if (op == OPCODE_LOAD)
    {
        if (core->bus.read) return;
        uint64_t value = 0;
        for (unsigned j = 0; j < width; ++j)
            value |= (uint64_t)core->data[address + j] << (j * 8);

        if (f3 < 3) value = rv_sext(value, width * 8);
        l->result = value;
    }
}
