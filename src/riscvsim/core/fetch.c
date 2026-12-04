#include "core_internal.h"
#include "csr.h"
#include "mmu.h"
#include "../utils/trace.h"

void in_core_fetch(INCore *core)
{
    core->fetch = (CPUStage){0};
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
        l->exception = 1;
        l->tval = pc;
    }
    else if (!core->config.unrestricted_fetch &&
             (pc < core->program_base || offset / 4 >= core->program_size))
    {
        l->exception = 2;
        l->tval = pc;
    }
    else
    {
        core->fetch_index = offset / 4;
        uint64_t pa;
        int cause = mmu_translate(core, pc, 4, MMU_FETCH, 1, &pa);
        if (cause)
        {
            l->exception = cause + 1;
            l->tval = pc;
        }
        else if (core->bus.read) {
            uint64_t insn = 0;
            if (core->bus.read(core->bus.opaque, pa, 4, &insn)) {
                l->exception = 2; l->tval = pc;
            }
            l->insn = (uint32_t)insn;
        } else if (pc >= core->program_base && offset / 4 < core->program_size) {
            l->insn = core->program[core->fetch_index];
        } else {
            l->exception = 2;
            l->tval = pc;
        }
        core->fetch_index++;
    }
    l->predicted_pc = rv_word(pc + 4);
    if (core->config.branch_prediction != BRANCH_PREDICT_NONE && !l->exception)
        l->predicted_pc = branch_predict_next(&core->predictor, core->config.branch_prediction,
                                              pc, l->insn);
#if ENABLE_TRACE
    if (core->trace && !l->exception && branch_predict_uses_history(core->config.branch_prediction) &&
        (l->insn & OPCODE_MASK) == OPCODE_BRANCH && rv_valid_branch_funct3((l->insn >> 12) & 7))
        l->prediction_counter = branch_predict_counter(&core->predictor, pc);
#endif
    core->fetch_pc = l->predicted_pc;
    core->next_decode = core->fetch;
    core->fetch = (CPUStage){0};
}
