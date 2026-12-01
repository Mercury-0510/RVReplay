/* 只在 ENABLE_TRACE=1 时参与编译。关闭时 trace.h 把两个函数定义成宏，本文件
 * 里的函数定义会展开成非法语句，所以由 CMakeLists.txt 从源列表里整体去掉，
 * 而不是在本文件里加条件编译。 */
#include "trace.h"
#include "../core/core.h"
#include "../core/cpu_state.h"
#include "../core/opcodes.h"
#include <inttypes.h>
#include <stdio.h>

void trace_stage(const INCore *core, const char *name, CPUStage stage)
{
    if (!core->trace || !stage.has_data) return;
    printf("cycle=%" PRIu64 " %-3s pc=0x%016" PRIx64 " insn=0x%08" PRIx32 "\n",
           core->simcpu->clock + 1, name, stage.latch.pc, stage.latch.insn);
}

static void trace_event(const INCore *core, const InsnLatch *l, int trap,
                        unsigned priv, int interrupt)
{
    if (!core->commit_trace) return;
    unsigned op = l->insn & OPCODE_MASK;
    unsigned width = op == OPCODE_STORE ? 1u << ((l->insn >> 12) & 3) : 0;
    unsigned atomic_op = l->insn >> 27;
    if (op == OPCODE_AMO && atomic_op != 2 && (atomic_op != 3 || !l->result))
        width = 1u << ((l->insn >> 12) & 7);
    unsigned mask = !trap && width ? (1u << width) - 1u : 0;
    int wen = !trap && l->writes_rd && l->rd;
    uint64_t data = mask ? (op == OPCODE_AMO ? l->mem_value : l->rs2_value) : 0;
    if (mask && width < 8) data &= (UINT64_C(1) << (width * 8)) - 1;
    fprintf(core->commit_trace,
        "{\"type\":\"%s\",\"cycle\":%" PRIu64 ",\"seq\":%" PRIu64
        ",\"priv\":%u,\"pc\":\"0x%016" PRIx64 "\",\"insn\":\"0x%08" PRIx32
        "\",\"wen\":%d,\"rd\":%u,\"wdata\":\"0x%016" PRIx64
        "\",\"mem_addr\":\"0x%016" PRIx64 "\",\"mem_wmask\":%u,"
        "\"mem_wdata\":\"0x%016" PRIx64 "\",\"trap\":%s,\"cause\":%" PRIu64 ","
        "\"tval\":\"0x%016" PRIx64 "\"}\n",
        interrupt ? "interrupt" : trap ? "trap" : "commit", core->simcpu->clock + 1,
        core->stats.retired, priv, l->pc, l->insn, wen, wen ? l->rd : 0,
        wen ? l->result : 0, (op == OPCODE_LOAD || op == OPCODE_STORE || op == OPCODE_AMO) ? l->mem_addr : 0,
        mask, data, trap ? "true" : "false",
        trap ? core->simcpu->trap_cause : 0, trap ? l->tval : 0);
}

void trace_commit(const INCore *core, int trap, unsigned priv)
{
    trace_event(core, &core->commit.latch, trap, priv, 0);
}

void trace_interrupt(const INCore *core, uint64_t pc)
{
    const InsnLatch event = {.pc = pc};
    trace_event(core, &event, 1, core->simcpu->priv, 1);
}
