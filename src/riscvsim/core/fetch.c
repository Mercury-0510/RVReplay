#include "core_internal.h"
#include "csr.h"
#include "../utils/trace.h"

void in_core_fetch(INCore *core)
{
    core->fetch = (CPUStage){0};
    if (core->fetch_done || core->irq_draining)
        return;
    uint64_t pc = core->fetch_pc;
    uint64_t offset = pc - core->program_base;

    if (!(pc & 3) && (uint64_t)offset == (uint64_t)core->program_size * 4)
    {
        core->fetch_done = 1;
        return;
    }
    core->fetch.has_data = 1;
    InsnLatch *l = &core->fetch.latch;
    l->pc = pc;
    if (pc & 3)
    {
        l->exception = 1;
        l->tval = pc;
    }
    else if (pc < core->program_base || offset / 4 >= core->program_size)
    {
        l->exception = 2;
        l->tval = pc;
    }
    else if (!csr_pmp_ok(core->simcpu, pc, 4, PMP_ACCESS_FETCH))
    {
        /* S/U 模式下取指被 PMP 拒绝：指令访问异常（cause 1）。 */
        l->exception = 2;
        l->tval = pc;
    }
    else
    {
        core->fetch_index = offset / 4;
        if (core->bus.read) {
            uint64_t insn = 0;
            if (core->bus.probe(core->bus.opaque, pc, 4, 2) ||
                core->bus.read(core->bus.opaque, pc, 4, &insn)) {
                l->exception = 2; l->tval = pc;
            }
            l->insn = (uint32_t)insn;
        } else {
            l->insn = core->program[core->fetch_index];
        }
        core->fetch_index++;
    }
    core->fetch_pc = rv_word(pc + 4);
    trace_stage(core, "IF", core->fetch);
    core->next_decode = core->fetch;
    core->fetch = (CPUStage){0};
}
