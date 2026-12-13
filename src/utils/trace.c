/* RVT2 encodes cycle records in columnar blocks inside a gzip stream. */
#include "trace.h"
#include "../core/core_internal.h"
#include "../core/cpu_state.h"
#include "../core/csr.h"
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>

enum
{
    FETCH_PC, NEXT_PC, FLAGS, TIME, IRQ_LINES, TLB_GENERATION,
    RESERVATION_PA, RESERVATION_WIDTH, EVENT, WRITE_VALUE, STORE_VALUE,
    STAGES
};

enum
{
    ST_STATE, ST_PC, ST_INSN, ST_CAUSE, ST_TVAL,
    ST_RS1, ST_RS2, ST_IMM, ST_RD, ST_CSR, ST_RESULT, ST_EX_CYCLES,
    ST_VA, ST_PA, ST_FIELDS
};

enum
{
    CSR_START = STAGES + 5 * ST_FIELDS,
    CSR_COUNT = 21,
    EX_PREDICTED_PC = CSR_START + CSR_COUNT,
    EX_ACTUAL_PC,
    FRAME_FIELDS,
    BLOCK_CYCLES = 4096
};

enum StageState { ADVANCE = 1, WAITING, HELD, FLUSHED, RETIRED, TRAP };
enum StageFields { LATCH_ONLY, OPERANDS, EXECUTION, ADDRESSES };
enum ColumnMode { ZERO, XOR, DELTA };

struct TraceWriter
{
    gzFile file;
    int failed;
    unsigned count;
    uint64_t frames[BLOCK_CYCLES][FRAME_FIELDS];
};

static void write_bytes(TraceWriter *trace, const void *data, unsigned size)
{
    if (!trace->failed && gzwrite(trace->file, data, size) != (int)size)
        trace->failed = 1;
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
    trace->failed = 0;
    trace->count = 0;
    (void)gzbuffer(trace->file, 65536);
    const uint8_t header[] = {'R', 'V', 'T', '2', RISCV_XLEN, (uint8_t)branch_prediction};
    write_bytes(trace, header, sizeof(header));
    return trace;
}

int trace_failed(const TraceWriter *trace)
{
    return trace && trace->failed;
}

static uint64_t zigzag_delta(uint64_t value, uint64_t previous)
{
    const uint64_t delta = value - previous;
    return (delta << 1) ^ (UINT64_C(0) - (delta >> 63));
}

static unsigned varint_size(uint64_t word)
{
    unsigned bytes = 1;
    for (; word >= 128; word >>= 7) ++bytes;
    return bytes;
}

static uint8_t *put_varint(uint8_t *out, uint64_t word)
{
    for (; word >= 128; word >>= 7)
        *out++ = (uint8_t)(word | 128);
    *out++ = (uint8_t)word;
    return out;
}

static enum ColumnMode column_mode(const TraceWriter *trace, unsigned field)
{
    uint64_t previous = 0;
    uint64_t nonzero = 0;
    unsigned xor_size = 0;
    unsigned delta_size = 0;
    for (unsigned row = 0; row < trace->count; ++row)
    {
        const uint64_t value = trace->frames[row][field];
        nonzero |= value;
        xor_size += varint_size(value ^ previous);
        delta_size += varint_size(zigzag_delta(value, previous));
        previous = value;
    }
    if (!nonzero) return ZERO;
    return delta_size < xor_size ? DELTA : XOR;
}

static void write_block(TraceWriter *trace)
{
    uint8_t header[2 + (FRAME_FIELDS + 3) / 4] = {
        (uint8_t)trace->count, (uint8_t)(trace->count >> 8)
    };
    enum ColumnMode modes[FRAME_FIELDS];
    for (unsigned field = 0; field < FRAME_FIELDS; ++field)
    {
        modes[field] = column_mode(trace, field);
        header[2 + field / 4] |= (uint8_t)(modes[field] << (2 * (field % 4)));
    }
    write_bytes(trace, header, sizeof(header));

    uint8_t column[BLOCK_CYCLES * 10];
    for (unsigned field = 0; field < FRAME_FIELDS && !trace->failed; ++field)
    {
        if (modes[field] == ZERO) continue;
        uint8_t *out = column;
        uint64_t previous = 0;
        for (unsigned row = 0; row < trace->count; ++row)
        {
            const uint64_t value = trace->frames[row][field];
            out = put_varint(out, modes[field] == XOR ? value ^ previous : zigzag_delta(value, previous));
            previous = value;
        }
        write_bytes(trace, column, (unsigned)(out - column));
    }
    trace->count = 0;
}

int trace_close(TraceWriter *trace)
{
    if (!trace) return 0;
    if (trace->count && !trace->failed) write_block(trace);
    const uint8_t end[] = {0, 0};
    write_bytes(trace, end, sizeof(end));
    const int failed = gzclose(trace->file) != Z_OK || trace->failed;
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
    if (l->exception)
    {
        out[ST_CAUSE] = l->exception; /* Architectural cause + 1, with zero meaning no exception. */
        out[ST_TVAL] = rv_word(l->tval);
        if (state == TRAP && is_memory_instruction(l->insn)) out[ST_VA] = l->mem_addr;
    }
    else if (fields == OPERANDS || fields == EXECUTION)
    {
        out[ST_RS1] = rv_word(l->rs1_value);
        out[ST_RS2] = rv_word(l->rs2_value);
        out[ST_IMM] = rv_word(l->imm);
        if (l->writes_rd) out[ST_RD] = l->rd;
        if ((l->insn & OPCODE_MASK) == OPCODE_SYSTEM && ((l->insn >> 12) & 7))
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
    if (interrupt >= 0) out[EVENT] = ((unsigned)(interrupt + 1) << 9) | (irq_priv << 16);
    const InsnLatch *l = &commit->latch;
    if (!commit->has_data || l->exception) return;
    if (l->writes_rd && l->rd)
    {
        out[EVENT] |= l->rd;
        out[WRITE_VALUE] = l->result;
    }

    const unsigned op = l->insn & OPCODE_MASK;
    if (op == OPCODE_BRANCH)
    {
        const bool missed = rv_control_next_pc(l, l->branch_taken) != l->predicted_pc;
        out[EVENT] |= (1u << 18) | ((unsigned)missed << 19) | ((unsigned)l->branch_taken << 20) |
                      ((unsigned)l->counter_before << 21) | ((unsigned)l->counter_after << 23);
    }
    const unsigned atomic_op = l->insn >> 27;
    unsigned width = 0;
    if (op == OPCODE_STORE) width = 1u << ((l->insn >> 12) & 3);
    if (op == OPCODE_AMO && atomic_op != 2 && (atomic_op != 3 || !l->result))
        width = 1u << ((l->insn >> 12) & 7);
    if (width)
    {
        out[EVENT] |= width << 5;
        const uint64_t value = op == OPCODE_AMO ? l->mem_value : l->rs2_value;
        out[STORE_VALUE] = width < 8 ? value & ((UINT64_C(1) << (width * 8)) - 1) : value;
    }
}

static bool has_control_transfer(const CPUStage *stage)
{
    if (!stage || !stage->has_data || stage->latch.exception)
        return false;
    const uint32_t insn = stage->latch.insn;
    const unsigned funct3 = (insn >> 12) & 7;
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
        out[FLAGS] |= (1u << 21) | ((unsigned)fetch->latch.prediction_counter << 17);
    if (!has_control_transfer(execute))
        return;

    const InsnLatch *l = &execute->latch;
    const uint64_t actual_pc = rv_control_next_pc(l, l->branch_taken);
    const bool branch_missed = (l->insn & OPCODE_MASK) == OPCODE_BRANCH && actual_pc != l->predicted_pc;
    out[FLAGS] |= (1u << 14) | ((unsigned)l->branch_taken << 15) | ((unsigned)branch_missed << 16) |
                  ((unsigned)l->prediction_counter << 19);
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
                 int control_flush, int interrupt, unsigned irq_priv)
{
    TraceWriter *trace = core->trace;
    if (trace->failed) return;
    uint64_t *out = trace->frames[trace->count++];
    memset(out, 0, sizeof(trace->frames[0]));

    const int hold_id = core->memory_stalled || core->execute_stalled || core->stalled;
    const int issue = !hold_id && core->next_execute.has_data;
    const int mem_advance = core->next_commit.has_data;
    const int ex_advance = core->next_memory.has_data && !core->memory_stalled;
    const unsigned redirect = core->redirected ? 1 : control_flush && !core->halted ? 2 : 0;
    const unsigned stall = core->memory_stalled ? 3 : core->execute_stalled ? 2 :
                           core->stalled ? 1 : core->irq_draining ? 4 : 0;
    const unsigned flush = control_flush ? 4 : core->next_commit.latch.exception ? 3 :
                           core->next_memory.latch.exception || core->redirected ? 2 :
                           core->next_execute.latch.exception ? 1 : 0;

    out[FETCH_PC] = rv_word(fetch_pc);
    out[NEXT_PC] = rv_word(core->fetch_pc);
    out[FLAGS] = priv | (redirect << 2) | ((unsigned)!!core->halted << 4) |
                 ((unsigned)!!core->irq_draining << 5) | (stall << 6) | (flush << 9) |
                 ((unsigned)core->simcpu->priv << 12);
    /* IF data is next_decode when the old ID latch has not been held. */
    const CPUStage *fetched = hold_id ? NULL : &core->next_decode;
    capture_prediction(out, fetched, ex_advance ? &core->next_memory : NULL);
    capture_stage(out + STAGES, fetched, ADVANCE, LATCH_ONLY);
    capture_stage(out + STAGES + ST_FIELDS, issue ? &core->next_execute : &core->decode,
                  issue ? ADVANCE : core->stalled ? WAITING : hold_id ? HELD : FLUSHED,
                  issue ? OPERANDS : LATCH_ONLY);
    capture_stage(out + STAGES + 2 * ST_FIELDS, ex_advance ? &core->next_memory :
                  core->execute_stalled ? &core->next_execute : &core->execute,
                  ex_advance ? ADVANCE : core->execute_stalled ? WAITING :
                  core->memory_stalled ? HELD : FLUSHED,
                  ex_advance || core->execute_stalled ? EXECUTION : LATCH_ONLY);
    capture_stage(out + STAGES + 3 * ST_FIELDS, mem_advance ? &core->next_commit :
                  core->memory_stalled ? &core->next_memory : &core->memory,
                  mem_advance ? ADVANCE : core->memory_stalled ? WAITING : FLUSHED,
                  mem_advance || core->memory_stalled ? ADDRESSES : LATCH_ONLY);
    capture_stage(out + STAGES + 4 * ST_FIELDS, &core->commit,
                  core->commit.latch.exception ? TRAP : RETIRED, ADDRESSES);
    capture_events(out, &core->commit, interrupt, irq_priv);
    capture_control(out, core->simcpu);
    if (trace->count == BLOCK_CYCLES) write_block(trace);
}
