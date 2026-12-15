/* RVT2 writer: captures cycle frames and encodes them asynchronously. */
#include "trace.h"
#include "trace_encoder.h"
#include "../core/core_internal.h"
#include "../core/cpu_state.h"
#include "../core/csr.h"
#include <errno.h>
#include <stdlib.h>
#include <string.h>

/* 支持 C11 线程的平台异步写出；其他系统（如 Windows/macOS）同步单线程写出。 */
#ifndef RISCV_TRACE_ASYNC
#if !defined(_WIN32) && defined(__has_include)
#if __has_include(<threads.h>) && __has_include(<stdatomic.h>)
#define RISCV_TRACE_ASYNC 1
#else
#define RISCV_TRACE_ASYNC 0
#endif
#else
#define RISCV_TRACE_ASYNC 0
#endif
#endif

#if RISCV_TRACE_ASYNC
#include <stdatomic.h>
#include <threads.h>

enum { TRACE_BUFFERS = 2 };
#endif

struct TraceWriter
{
    gzFile file;
#if RISCV_TRACE_ASYNC
    atomic_int failed;
    mtx_t mutex;
    cnd_t ready;
    cnd_t free_slots;
    thrd_t thread;
    unsigned produced, consumed;
    unsigned count;
    int closing;
    TraceBuffer buffers[TRACE_BUFFERS];
#else
    int failed;
    unsigned count;
    TraceBuffer buffer;
#endif
};

#if RISCV_TRACE_ASYNC
static int trace_writer_main(void *argument);
#endif

static void trace_mark_failed(TraceWriter *trace)
{
#if RISCV_TRACE_ASYNC
    atomic_store_explicit(&trace->failed, 1, memory_order_release);
#else
    trace->failed = 1;
#endif
}

TraceWriter *trace_open(const char *path, BranchPredictionMode branch_prediction)
{
    TraceWriter *trace = malloc(sizeof(*trace));
    if (!trace) return NULL;
    errno = 0;
    /* Use fast gzip compression to reduce per-cycle recording overhead. */
    trace->file = gzopen(path, "wb1");
    if (!trace->file)
    {
        const int error = errno;
        free(trace);
        errno = error ? error : ENOMEM;
        return NULL;
    }
#if RISCV_TRACE_ASYNC
    atomic_init(&trace->failed, 0);
    trace->produced = trace->consumed = trace->count = 0;
    trace->closing = 0;
#else
    trace->failed = 0;
    trace->count = 0;
#endif
    (void)gzbuffer(trace->file, 65536);
    const uint8_t header[RVT2_HEADER_SIZE] = {'R', 'V', 'T', '2', RISCV_XLEN, (uint8_t)branch_prediction};
    if (trace_write_bytes(trace->file, header, sizeof(header)))
        trace_mark_failed(trace);

#if RISCV_TRACE_ASYNC
    if (mtx_init(&trace->mutex, mtx_plain) != thrd_success)
        goto fail_sync;
    if (cnd_init(&trace->ready) != thrd_success)
        goto fail_ready;
    if (cnd_init(&trace->free_slots) != thrd_success)
        goto fail_free_slots;
    if (thrd_create(&trace->thread, trace_writer_main, trace) != thrd_success)
        goto fail_thread;
#endif
    return trace;

#if RISCV_TRACE_ASYNC
fail_thread:
    cnd_destroy(&trace->free_slots);
fail_free_slots:
    cnd_destroy(&trace->ready);
fail_ready:
    mtx_destroy(&trace->mutex);
fail_sync:
    gzclose(trace->file);
    free(trace);
    errno = ENOMEM;
    return NULL;
#endif
}

int trace_failed(const TraceWriter *trace)
{
#if RISCV_TRACE_ASYNC
    return trace && atomic_load_explicit(&trace->failed, memory_order_acquire);
#else
    return trace && trace->failed;
#endif
}

#if RISCV_TRACE_ASYNC
static int trace_writer_main(void *argument)
{
    TraceWriter *trace = argument;
    int failed = atomic_load_explicit(&trace->failed, memory_order_acquire);
    for (;;)
    {
        mtx_lock(&trace->mutex);
        while (trace->consumed == trace->produced && !trace->closing)
            cnd_wait(&trace->ready, &trace->mutex);
        if (trace->consumed == trace->produced)
        {
            mtx_unlock(&trace->mutex);
            break;
        }
        const unsigned index = trace->consumed % TRACE_BUFFERS;
        const TraceBuffer *buffer = &trace->buffers[index];
        mtx_unlock(&trace->mutex);

        if (!failed && trace_encode_block(trace->file, buffer))
        {
            failed = 1;
            trace_mark_failed(trace);
        }

        mtx_lock(&trace->mutex);
        trace->consumed++;
        cnd_signal(&trace->free_slots);
        mtx_unlock(&trace->mutex);
    }
    if (!failed)
    {
        const uint8_t end[RVT2_END_MARKER_SIZE] = {0, 0};
        if (trace_write_bytes(trace->file, end, sizeof(end)))
        {
            failed = 1;
            trace_mark_failed(trace);
        }
    }
    if (gzclose(trace->file) != Z_OK)
    {
        failed = 1;
        trace_mark_failed(trace);
    }
    return failed;
}
#endif

int trace_close(TraceWriter *trace)
{
    if (!trace) return 0;
#if RISCV_TRACE_ASYNC
    mtx_lock(&trace->mutex);
    if (trace->count && !atomic_load_explicit(&trace->failed, memory_order_acquire))
    {
        const unsigned index = trace->produced % TRACE_BUFFERS;
        trace->buffers[index].count = trace->count;
        trace->count = 0;
        trace->produced++;
        cnd_signal(&trace->ready);
    }
    trace->closing = 1;
    cnd_signal(&trace->ready);
    mtx_unlock(&trace->mutex);

    int failed = 0;
    if (thrd_join(trace->thread, &failed) != thrd_success)
        failed = 1;
    mtx_destroy(&trace->mutex);
    cnd_destroy(&trace->ready);
    cnd_destroy(&trace->free_slots);
    failed = failed || atomic_load_explicit(&trace->failed, memory_order_acquire);
#else
    int failed = trace->failed;
    if (trace->count && !failed)
    {
        trace->buffer.count = trace->count;
        trace->count = 0;
        if (trace_encode_block(trace->file, &trace->buffer))
            failed = trace->failed = 1;
    }
    if (!failed)
    {
        const uint8_t end[RVT2_END_MARKER_SIZE] = {0, 0};
        if (trace_write_bytes(trace->file, end, sizeof(end)))
            failed = trace->failed = 1;
    }
    if (gzclose(trace->file) != Z_OK)
        failed = trace->failed = 1;
#endif
    free(trace);
    return failed;
}

static int is_memory_instruction(uint32_t insn)
{
    const unsigned op = insn & OPCODE_MASK;
    return op == OPCODE_LOAD || op == OPCODE_STORE || op == OPCODE_AMO;
}

static void capture_stage(uint64_t *out, const CPUStage *stage, enum StageState state,
                          enum StageFields fields)
{
    if (!stage || !stage->has_data) return;
    const InsnLatch *l = &stage->latch;
    out[ST_STATE] = state;
    out[ST_PC] = rv_word(l->pc);
    out[ST_INSN] = l->insn;
    if (l->has_exception)
    {
        out[ST_CAUSE] = (uint64_t)l->exception_cause + 1; /* RVT2 stores cause + 1. */
        out[ST_TVAL] = rv_word(l->tval);
        if (state == TRAP && is_memory_instruction(l->insn)) out[ST_VA] = l->mem_addr;
    }
    else if (fields == OPERANDS || fields == EXECUTION)
    {
        out[ST_RS1] = rv_word(l->rs1_value);
        out[ST_RS2] = rv_word(l->rs2_value);
        out[ST_IMM] = rv_word(l->imm);
        if (l->writes_rd) out[ST_RD] = l->rd;
        if ((l->insn & OPCODE_MASK) == OPCODE_SYSTEM && insn_funct3(l->insn))
            out[ST_CSR] = l->csr_addr;
        if (fields == EXECUTION)
        {
            out[ST_RESULT] = rv_word(l->result);
            out[ST_EX_CYCLES] = l->ex_cycles_left;
        }
    }
    else if (fields == ADDRESSES && is_memory_instruction(l->insn))
    {
        out[ST_VA] = l->mem_addr;
        out[ST_PA] = rv_word(l->mem_paddr);
    }
}

static void capture_events(uint64_t *out, const CPUStage *commit, int interrupt, unsigned irq_priv)
{
    if (interrupt >= 0)
        out[EVENT] = ((unsigned)(interrupt + 1) << EVENT_IRQ_SHIFT) |
                     ((unsigned)irq_priv << EVENT_IRQ_PRIV_SHIFT);
    const InsnLatch *l = &commit->latch;
    if (!commit->has_data || l->has_exception) return;
    if (l->writes_rd && l->rd)
    {
        out[EVENT] |= (uint64_t)l->rd & EVENT_RD_MASK;
        out[WRITE_VALUE] = l->result;
    }

    const unsigned op = l->insn & OPCODE_MASK;
    if (op == OPCODE_BRANCH)
    {
        const bool missed = rv_control_next_pc(l, l->branch_taken) != l->predicted_pc;
        out[EVENT] |= (1u << EVENT_BRANCH_SHIFT) |
                      ((unsigned)missed << EVENT_BRANCH_MISS_SHIFT) |
                      ((unsigned)l->branch_taken << EVENT_BRANCH_TAKEN_SHIFT) |
                      ((unsigned)l->counter_before << EVENT_COUNTER_BEFORE_SHIFT) |
                      ((unsigned)l->counter_after << EVENT_COUNTER_AFTER_SHIFT);
    }
    const unsigned atomic_op = insn_amo_op(l->insn);
    unsigned width = 0;
    if (op == OPCODE_STORE) width = rv_insn_width(l->insn);
    if (op == OPCODE_AMO && atomic_op != AMO_OP_LR && (atomic_op != AMO_OP_SC || !l->result))
        width = rv_insn_width(l->insn);
    if (width)
    {
        out[EVENT] |= width << EVENT_WIDTH_SHIFT;
        const uint64_t value = op == OPCODE_AMO ? l->mem_value : l->rs2_value;
        out[STORE_VALUE] = width < 8 ? value & ((UINT64_C(1) << (width * 8)) - 1) : value;
    }
}

static bool has_control_transfer(const CPUStage *stage)
{
    if (!stage || !stage->has_data || stage->latch.has_exception)
        return false;
    const uint32_t insn = stage->latch.insn;
    const unsigned funct3 = insn_funct3(insn);
    switch (insn & OPCODE_MASK)
    {
    case OPCODE_BRANCH: return rv_valid_branch_funct3(funct3);
    case OPCODE_JAL: return true;
    case OPCODE_JALR: return funct3 == 0;
    default: return false;
    }
}

static void capture_prediction(uint64_t *out, const CPUStage *fetch, const CPUStage *execute)
{
    if (has_control_transfer(fetch))
        out[FLAGS] |= (1u << FLAGS_IF_FLOW_SHIFT) |
                      ((unsigned)fetch->latch.prediction_counter << FLAGS_IF_COUNTER_SHIFT);
    if (!has_control_transfer(execute))
        return;

    const InsnLatch *l = &execute->latch;
    const uint64_t actual_pc = rv_control_next_pc(l, l->branch_taken);
    const bool branch_missed = (l->insn & OPCODE_MASK) == OPCODE_BRANCH && actual_pc != l->predicted_pc;
    out[FLAGS] |= (1u << FLAGS_EX_RESOLVED_SHIFT) |
                  ((unsigned)l->branch_taken << FLAGS_EX_TAKEN_SHIFT) |
                  ((unsigned)branch_missed << FLAGS_EX_MISS_SHIFT) |
                  ((unsigned)l->prediction_counter << FLAGS_EX_COUNTER_SHIFT);
    out[EX_PREDICTED_PC] = l->predicted_pc;
    out[EX_ACTUAL_PC] = actual_pc;
}

static void capture_control(uint64_t *out, const RISCVSIMCPUState *cpu)
{
    out[TIME] = cpu->time;
    out[IRQ_LINES] = rv_word(cpu->interrupt_lines);
#if RISCV_XLEN == 64
    out[TLB_GENERATION] = cpu->tlb_generation;
#endif
    if (cpu->reservation_valid)
    {
        out[RESERVATION_PA] = rv_word(cpu->reservation_addr);
        out[RESERVATION_WIDTH] = cpu->reservation_width;
    }
    const uint64_t *csr = cpu->csr;
    const uint64_t pending = csr_interrupt_pending(cpu);
    const uint64_t delegated = csr[CSR_MIDELEG];
    const uint64_t registers[] = {
        csr[CSR_MSTATUS], csr[CSR_MSTATUS] & SSTATUS_MASK,
        csr[CSR_MIE], pending, csr[CSR_MIE] & delegated, pending & delegated,
        delegated, csr[CSR_MEDELEG], csr[CSR_SATP], csr[CSR_MTVEC], csr[CSR_MEPC],
        csr[CSR_MCAUSE], csr[CSR_MTVAL], csr[CSR_MSCRATCH], csr[CSR_STVEC], csr[CSR_SEPC],
        csr[CSR_SCAUSE], csr[CSR_STVAL], csr[CSR_SSCRATCH], csr[CSR_MCOUNTEREN], csr[CSR_SCOUNTEREN]
    };
    _Static_assert(sizeof(registers) / sizeof(*registers) == CSR_COUNT, "RVT2 CSR count");
    for (unsigned index = 0; index < CSR_COUNT; ++index)
        out[CSR_START + index] = rv_word(registers[index]);
}

void trace_cycle(const INCore *core, uint64_t fetch_pc, unsigned priv,
                 PipelineFlush flush, int interrupt, unsigned irq_priv)
{
    TraceWriter *trace = core->trace;
#if RISCV_TRACE_ASYNC
    if (atomic_load_explicit(&trace->failed, memory_order_acquire)) return;
    if (trace->count == 0)
    {
        mtx_lock(&trace->mutex);
        while (trace->produced - trace->consumed >= TRACE_BUFFERS)
            cnd_wait(&trace->free_slots, &trace->mutex);
        mtx_unlock(&trace->mutex);
    }
    TraceBuffer *buffer = &trace->buffers[trace->produced % TRACE_BUFFERS];
#else
    if (trace->failed) return;
    TraceBuffer *buffer = &trace->buffer;
#endif
    uint64_t *out = buffer->frames[trace->count++];
    memset(out, 0, sizeof(buffer->frames[0]));

    const bool hold_ex = core->memory_stalled;
    const bool hold_id = hold_ex || core->execute_stalled;
    const bool issue = !hold_id && !core->stalled && flush < FLUSH_EX;
    const bool execute = !hold_ex && flush < FLUSH_MEM;
    const unsigned redirect = core->redirected ? TRACE_REDIRECT_EX
                            : flush == FLUSH_WB && !core->halted ? TRACE_REDIRECT_CONTROL
                            : TRACE_REDIRECT_NONE;
    const unsigned stall = core->memory_stalled ? TRACE_STALL_MEM
                          : core->execute_stalled ? TRACE_STALL_EX
                          : core->stalled ? TRACE_STALL_ID
                          : core->irq_draining ? TRACE_STALL_IRQ : TRACE_STALL_NONE;

    out[FETCH_PC] = rv_word(fetch_pc);
    out[NEXT_PC] = rv_word(core->fetch_pc);
    out[FLAGS] = priv | (redirect << FLAGS_REDIRECT_SHIFT) |
                 ((unsigned)core->halted << FLAGS_HALTED_SHIFT) |
                 ((unsigned)core->irq_draining << FLAGS_IRQ_DRAINING_SHIFT) |
                 (stall << FLAGS_STALL_SHIFT) | ((unsigned)flush << FLAGS_FLUSH_SHIFT) |
                 ((unsigned)core->simcpu->priv << FLAGS_PRIV_SHIFT);
    capture_prediction(out, &core->fetch, execute && !core->execute_stalled ? &core->execute : NULL);
    capture_stage(out + STAGE_IF, &core->fetch, ADVANCE, LATCH_ONLY);
    capture_stage(out + STAGE_ID, &core->decode,
                  issue ? ADVANCE : core->stalled ? WAITING : hold_id ? HELD : FLUSHED,
                  issue ? OPERANDS : LATCH_ONLY);
    capture_stage(out + STAGE_EX, &core->execute,
                  hold_ex ? HELD : core->execute_stalled ? WAITING : execute ? ADVANCE : FLUSHED,
                  execute ? EXECUTION : LATCH_ONLY);
    capture_stage(out + STAGE_MEM, &core->memory,
                  core->memory_stalled ? WAITING : flush == FLUSH_WB ? FLUSHED : ADVANCE,
                  flush == FLUSH_WB ? LATCH_ONLY : ADDRESSES);
    capture_stage(out + STAGE_WB, &core->commit,
                  core->commit.latch.has_exception ? TRAP : RETIRED, ADDRESSES);
    capture_events(out, &core->commit, interrupt, irq_priv);
    capture_control(out, core->simcpu);
    if (trace->count == BLOCK_CYCLES)
    {
#if RISCV_TRACE_ASYNC
        mtx_lock(&trace->mutex);
        buffer->count = trace->count;
        trace->count = 0;
        trace->produced++;
        cnd_signal(&trace->ready);
        mtx_unlock(&trace->mutex);
#else
        buffer->count = trace->count;
        trace->count = 0;
        if (trace_encode_block(trace->file, buffer))
            trace->failed = 1;
#endif
    }
}
