#include "core_internal.h"
#include "csr.h"
#include "mmu.h"
#include "../utils/trace.h"

void in_core_fetch(INCore *core)
{
    if (core->fetch_done || core->irq_draining)
        return;
    uint64_t pc = core->fetch_pc;
    uint64_t offset = pc - core->program_base;

    if (!core->config.unrestricted_fetch && !(pc & 3) &&
        (uint64_t)offset == (uint64_t)core->program_size * 4)
    {
        core->fetch_done = 1;
        return;
    }
    core->fetch.has_data = 1;
    InsnLatch *l = &core->fetch.latch;
    l->pc = pc;
    if (pc & 3)
    {
        latch_set_exception(l, EXC_INSN_MISALIGNED);
        l->tval = pc;
    }
    else if (!core->config.unrestricted_fetch &&
             (pc < core->program_base || offset / 4 >= core->program_size))
    {
        latch_set_exception(l, EXC_INSN_ACCESS);
        l->tval = pc;
    }
    else
    {
        uint64_t pa;
        int cause = mmu_translate(core, pc, 4, MMU_FETCH, 1, &pa);
        if (cause)
        {
            latch_set_exception(l, (unsigned)cause);
            l->tval = pc;
        }
        else if (core->bus.read) {
            uint64_t insn = 0;
            if (core->bus.read(core->bus.opaque, pa, 4, &insn)) {
                latch_set_exception(l, EXC_INSN_ACCESS);
                l->tval = pc;
            }
            l->insn = (uint32_t)insn;
        } else if (pc >= core->program_base && offset / 4 < core->program_size) {
            l->insn = core->program[offset / 4];
        } else {
            latch_set_exception(l, EXC_INSN_ACCESS);
            l->tval = pc;
        }
    }
    l->predicted_pc = rv_word(pc + 4);
    if (core->config.branch_prediction != BRANCH_PREDICT_NONE && !l->has_exception)
        l->predicted_pc = branch_predict_next(&core->predictor, core->config.branch_prediction,
                                              pc, l->insn);
#if ENABLE_TRACE
    if (core->trace && !l->has_exception && branch_predict_uses_history(core->config.branch_prediction) &&
        (l->insn & OPCODE_MASK) == OPCODE_BRANCH && rv_valid_branch_funct3(insn_funct3(l->insn)))
        l->prediction_counter = branch_predict_counter(&core->predictor, pc);
#endif
    core->fetch_pc = l->predicted_pc;
}
