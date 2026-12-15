#include "core_internal.h"
#include "csr.h"
#include "cpu_state.h"
#include "../utils/trace.h"
#include <string.h>

void in_core_init(INCore *core, RISCVSIMCPUState *cpu, const CoreSetup *setup)
{
    memset(core, 0, sizeof(*core));
    memset(cpu, 0, sizeof(*cpu));
    cpu->priv = PRIV_M; /* 复位后运行在 M 模式 */
    core->simcpu = cpu;
    core->program = setup->program;
    core->program_size = setup->count;
    core->program_base = setup->base;
    core->fetch_pc = rv_word(setup->entry);
    core->data = setup->data;
    core->data_size = setup->data_size;
    core->bus = setup->bus;
    core->interrupt_pending = setup->interrupt_pending;
    core->read_time = setup->read_time;
    core->trace = setup->trace;
    core->config = setup->config;
    core->fetch_done = !core->config.unrestricted_fetch && setup->count == 0;
}

int in_core_finished(const INCore *core)
{
    return core->halted ||
           (core->fetch_done &&
            !core->decode.has_data &&
            !core->execute.has_data &&
            !core->memory.has_data &&
            !core->commit.has_data);
}

static void sample_devices(INCore *core)
{
    RISCVSIMCPUState *cpu = core->simcpu;
    if (core->read_time)
        cpu->time = core->read_time(core->bus.opaque);
    if (core->interrupt_pending)
        cpu->interrupt_lines = core->interrupt_pending(core->bus.opaque) & INTERRUPT_BITS;
}

/* Evaluate oldest first. Each stage updates only its own latch, so ID sees
 * forwarded EX/MEM results but no instruction can enter a second stage yet. */
static PipelineFlush evaluate_stages(INCore *core)
{
    in_core_memory(core);
    if (core->memory_stalled)
    {
        /* A pending ID fault holds the IF squash while the faulting latch is
         * blocked at EX. Only advance the squash to EX when MEM accepts it. */
        return core->execute.latch.has_exception ? FLUSH_ID : FLUSH_NONE;
    }
    if (core->memory.latch.has_exception)
        return FLUSH_MEM;

    in_core_execute(core);
    if (core->execute_stalled)
        return FLUSH_NONE;
    if (core->execute.latch.has_exception || core->redirected)
        return FLUSH_EX;

    in_core_decode(core);
    if (core->decode.latch.has_exception)
        return FLUSH_ID;
    if (!core->stalled)
        in_core_fetch(core);
    return FLUSH_NONE;
}

/* Move once, after tracing. A stalled stage and its younger neighbours stay
 * in place. Insert a bubble downstream so older work cannot retire twice. */
static void clock_latches(INCore *core, PipelineFlush flush)
{
    if (core->memory_stalled)
    {
        core->commit = (CPUStage){0};
        return;
    }
    core->commit = flush == FLUSH_WB ? (CPUStage){0} : core->memory;
    if (core->execute_stalled)
    {
        core->memory = (CPUStage){0};
        return;
    }
    core->memory = flush >= FLUSH_MEM ? (CPUStage){0} : core->execute;
    if (core->stalled)
    {
        core->execute = (CPUStage){0};
        return;
    }
    core->execute = flush >= FLUSH_EX ? (CPUStage){0} : core->decode;
    core->decode = core->fetch;
}

int in_core_run_5_stage(INCore *core)
{
    RISCVSIMCPUState *cpu = core->simcpu;
#if ENABLE_TRACE
    const uint64_t fetch_pc = core->fetch_pc;
    const unsigned priv = cpu->priv;
#endif
    core->fetch = (CPUStage){0};
    core->stalled = core->redirected = core->memory_stalled = core->execute_stalled = false;
    sample_devices(core);
    bool redirected = in_core_commit(core);

    /* Only loads/stores can touch the bus in WB, including read-to-clear MMIO.
     * CSR changes are already visible to csr_next_interrupt. AMOs use RAM in MEM. */
    const unsigned op = core->commit.latch.insn & OPCODE_MASK;
    if (core->commit.has_data && (op == OPCODE_LOAD || op == OPCODE_STORE))
        sample_devices(core);
    const int interrupt = csr_next_interrupt(cpu);
    core->irq_draining = interrupt >= 0;
    /* Drain older work, including any blocking AMO. A WB redirect takes priority. */
    const bool take_interrupt = !redirected && core->irq_draining && !core->memory.has_data &&
                                !core->execute.has_data && !core->decode.has_data;
#if ENABLE_TRACE
    const unsigned irq_priv = cpu->priv;
#endif
    if (take_interrupt)
    {
        redirected = in_core_enter_trap(core, RV_SIGN | (unsigned)interrupt, core->fetch_pc, 0) != 0;
        core->irq_draining = false;
    }
    const PipelineFlush flush = redirected ? FLUSH_WB : evaluate_stages(core);
#if ENABLE_TRACE
    if (core->trace)
        trace_cycle(core, fetch_pc, priv, flush, take_interrupt ? interrupt : -1, irq_priv);
#endif
    clock_latches(core, flush);
    return in_core_finished(core);
}

int in_core_step(INCore *core)
{
    const int stop = in_core_run_5_stage(core);
    ++core->simcpu->clock;
    return stop;
}

void in_core_run(INCore *core, uint64_t cycles)
{
    if (in_core_finished(core))
        return;
    for (uint64_t i = 0; i < cycles; ++i)
        if (in_core_step(core))
            break;
}
