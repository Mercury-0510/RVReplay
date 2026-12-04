#include "branch_predictor.h"
#include "core_internal.h"

static unsigned counter_index(uint64_t pc)
{
    return (pc >> 2) & (BRANCH_PREDICTOR_ENTRIES - 1);
}

uint8_t branch_predict_counter(const BranchPredictor *predictor, uint64_t pc)
{
    return predictor->counter[counter_index(pc)];
}

static bool predict_taken(const BranchPredictor *predictor, BranchPredictionMode mode,
                          uint64_t pc, uint32_t insn)
{
    switch (mode)
    {
    case BRANCH_PREDICT_STATIC:
        return (insn >> 31) != 0; /* The sign bit of the B immediate. */
    case BRANCH_PREDICT_ONE_BIT:
        return branch_predict_counter(predictor, pc) == 1;
    case BRANCH_PREDICT_TWO_BIT:
        return branch_predict_counter(predictor, pc) >= 2;
    case BRANCH_PREDICT_NONE:
        return false;
    }
    return false;
}

uint64_t branch_predict_next(const BranchPredictor *predictor, BranchPredictionMode mode,
                             uint64_t pc, uint32_t insn)
{
    uint64_t fall_through = rv_word(pc + 4);
    if (mode == BRANCH_PREDICT_NONE)
        return fall_through;

    uint64_t offset;
    switch (insn & OPCODE_MASK)
    {
    case OPCODE_JAL:
        offset = rv_jal_offset(insn);
        break;
    case OPCODE_BRANCH: {
        unsigned funct3 = (insn >> 12) & 7;
        if (!rv_valid_branch_funct3(funct3) || !predict_taken(predictor, mode, pc, insn))
            return fall_through;
        offset = rv_branch_offset(insn);
        break;
    }
    default:
        return fall_through; /* An indirect target is resolved in EX. */
    }
    uint64_t target = rv_word(pc + offset);
    return (target & 3) ? fall_through : target;
}

void branch_predict_update(BranchPredictor *predictor, BranchPredictionMode mode,
                           uint64_t pc, bool taken)
{
    if (mode == BRANCH_PREDICT_ONE_BIT)
        predictor->counter[counter_index(pc)] = taken;
    else if (mode == BRANCH_PREDICT_TWO_BIT)
    {
        uint8_t *counter = &predictor->counter[counter_index(pc)];
        if (taken && *counter < 3)
            ++*counter;
        else if (!taken && *counter > 0)
            --*counter;
    }
}
