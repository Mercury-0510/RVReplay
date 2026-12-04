#ifndef RISCVSIM_BRANCH_PREDICTOR_H
#define RISCVSIM_BRANCH_PREDICTOR_H

#include <stdbool.h>
#include <stdint.h>

typedef enum BranchPredictionMode
{
    BRANCH_PREDICT_NONE,    /* Sequential fetch. */
    BRANCH_PREDICT_STATIC,  /* Backward taken, forward not taken. */
    BRANCH_PREDICT_ONE_BIT, /* Predict the last outcome. */
    BRANCH_PREDICT_TWO_BIT  /* Two-bit saturating counter. */
} BranchPredictionMode;

#define BRANCH_PREDICTOR_ENTRIES 256u

typedef struct BranchPredictor
{
    /* Untagged PC-indexed history. A zeroed table starts strongly not taken. */
    uint8_t counter[BRANCH_PREDICTOR_ENTRIES];
} BranchPredictor;

static inline bool branch_predict_uses_history(BranchPredictionMode mode)
{
    return mode == BRANCH_PREDICT_ONE_BIT || mode == BRANCH_PREDICT_TWO_BIT;
}

uint8_t branch_predict_counter(const BranchPredictor *predictor, uint64_t pc);

/* Enabled modes predict direct JAL targets. JALR remains sequential until EX. */
uint64_t branch_predict_next(const BranchPredictor *predictor, BranchPredictionMode mode,
                             uint64_t pc, uint32_t insn);
/* Train once per retired conditional branch. */
void branch_predict_update(BranchPredictor *predictor, BranchPredictionMode mode,
                           uint64_t pc, bool taken);

#endif
