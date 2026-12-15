#ifndef RISCVSIM_TRACE_H
#define RISCVSIM_TRACE_H

#include <stdint.h>

struct INCore;
typedef struct TraceWriter TraceWriter;

/* 轨迹功能的总开关，由 CMake 的 -DENABLE_TRACE=0/1 提供，默认开。不经 CMake
   直接编译（编辑器索引、手工 gcc）时按默认值处理，与构建系统保持一致。 */
#ifndef ENABLE_TRACE
#define ENABLE_TRACE 1
#endif

#if ENABLE_TRACE
#include "../core/branch_predictor.h"
#include "../core/cpu_latches.h"

TraceWriter *trace_open(const char *path, BranchPredictionMode branch_prediction);
int trace_failed(const TraceWriter *trace);
int trace_close(TraceWriter *trace);
void trace_cycle(const struct INCore *core, uint64_t fetch_pc, unsigned priv,
                 PipelineFlush flush, int interrupt, unsigned irq_priv);
#endif
#endif
