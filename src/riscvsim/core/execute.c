#include "core_internal.h"
#include "cpu_state.h"

static int signed_less(uint64_t a, uint64_t b)
{
    return (a ^ RV_SIGN) < (b ^ RV_SIGN);
}

static uint64_t sra(uint64_t a, unsigned shift)
{
    shift &= RISCV_XLEN - 1;
    return shift ? (a >> shift) | ((a & RV_SIGN) ? (RV_MASK << (RISCV_XLEN - shift)) : 0) : a;
}

static uint64_t execute_m(unsigned f3, uint64_t a, uint64_t b)
{
    /* MULH corrects the unsigned high product; division uses unsigned magnitudes. */
    uint64_t high = (uint64_t)(((__uint128_t)a * b) >> RISCV_XLEN);
    uint64_t ma = (a & RV_SIGN) ? rv_word(-a) : a, mb = (b & RV_SIGN) ? rv_word(-b) : b;
    switch (f3)
    {
    case 0: return a * b;
    case 1: return high - ((a & RV_SIGN) ? b : 0) - ((b & RV_SIGN) ? a : 0);
    case 2: return high - ((a & RV_SIGN) ? b : 0);
    case 3: return high;
    case 4:
        if (!b) return UINT64_MAX;
        return ((a ^ b) & RV_SIGN) ? -(ma / mb) : ma / mb;
    case 5: return b ? a / b : UINT64_MAX;
    case 6:
        if (!b) return a;
        return (a & RV_SIGN) ? -(ma % mb) : ma % mb;
    case 7: return b ? a % b : a;
    }
    return 0;
}

void in_core_execute(INCore *core)
{
    if (!core->execute.has_data)
        return;
    core->next_memory = core->execute;
    InsnLatch *l = &core->next_memory.latch;
    if (l->exception)
        return;

    if (l->rs1_from_wb)
        l->rs1_value = rv_word(core->simcpu->regs[l->rs1]);
    if (l->rs2_from_wb)
        l->rs2_value = rv_word(core->simcpu->regs[l->rs2]);
    l->rs1_from_wb = l->rs2_from_wb = 0;

    unsigned op = l->insn & OPCODE_MASK, f3 = (l->insn >> 12) & 7;
    uint64_t a = l->rs1_value, b = l->rs2_value;
    int jump = 0;
    switch (op)
    {
    case OPCODE_LUI:
        l->result = l->imm;
        break;
    case OPCODE_AUIPC:
        l->result = l->pc + l->imm;
        break;
    case OPCODE_LOAD:
    case OPCODE_STORE:
        l->result = a + l->imm;
        break;
    case OPCODE_AMO:
        l->mem_addr = a;
        break;
    case OPCODE_JAL:
    case OPCODE_JALR:
        l->result = l->pc + 4;
        jump = 1;
        break;
    case OPCODE_BRANCH:
        switch (f3)
        {
        case 0:
            jump = a == b;
            break;
        case 1:
            jump = a != b;
            break;
        case 4:
            jump = signed_less(a, b);
            break;
        case 5:
            jump = !signed_less(a, b);
            break;
        case 6:
            jump = a < b;
            break;
        case 7:
            jump = a >= b;
            break;
        }
        break;
    case OPCODE_OP_IMM_32:
    case OPCODE_OP_32:
    case OPCODE_OP_IMM:
    case OPCODE_OP: {
        int word = op == OPCODE_OP_32 || op == OPCODE_OP_IMM_32;
        int immediate = op == OPCODE_OP_IMM || op == OPCODE_OP_IMM_32;
        unsigned shift_mask = word ? 31 : RISCV_XLEN - 1;
        if (word) {
            a = rv_sext(a, 32);
            b = rv_sext(b, 32);
        }
        if (!immediate && (l->insn >> 25) == 1)
        {
            if (!l->m_result_ready)
            {
                l->result = execute_m(f3, word && (f3 == 5 || f3 == 7) ? (uint32_t)a : a,
                                              word && (f3 == 5 || f3 == 7) ? (uint32_t)b : b);
                l->result = rv_word(word ? rv_sext(l->result, 32) : l->result);
                l->ex_cycles_left = f3 < 4 ? M_EX_MUL_CYCLES : M_EX_DIV_CYCLES;
                l->m_result_ready = 1;
            }
            if (l->ex_cycles_left > 1)
            {
                --l->ex_cycles_left;
                core->next_execute = core->next_memory;
                core->next_memory = (CPUStage){0};
                core->execute_stalled = 1;
                core->stats.execute_stalls++;
                return;
            }
            l->ex_cycles_left = 0;
            break;
        }
        if (immediate)
            b = l->imm;

        switch (f3)
        {
        case 0:
            l->result = !immediate && (l->insn >> 30 & 1) ? a - b : a + b;
            break;
        case 1:
            l->result = a << (b & shift_mask);
            break;
        case 2:
            l->result = (uint64_t)signed_less(a, b);
            break;
        case 3:
            l->result = a < b;
            break;
        case 4:
            l->result = a ^ b;
            break;
        case 5:
            l->result = (l->insn >> 30 & 1) ? sra(a, b & shift_mask) : (word ? (uint32_t)a : a) >> (b & shift_mask);
            break;
        case 6:
            l->result = a | b;
            break;
        case 7:
            l->result = a & b;
            break;
        }
        if (word) l->result = rv_sext(l->result, 32);
        break;
    }
    }
    l->result = rv_word(l->result);
    l->mem_addr = rv_word(l->mem_addr);
    if (op != OPCODE_BRANCH && op != OPCODE_JAL && op != OPCODE_JALR)
        return;

    uint64_t actual_pc = rv_control_next_pc(l, jump);
    if (jump && (actual_pc & 3))
    {
        l->exception = 1;
        l->tval = actual_pc;
        return;
    }
    l->branch_taken = jump;
    int redirect = core->config.branch_prediction == BRANCH_PREDICT_NONE
                       ? jump : actual_pc != l->predicted_pc;
    if (redirect)
    {
        core->fetch_pc = actual_pc;
        core->fetch_done = 0;
        core->redirected = 1;
        core->stats.flushes++;
    }
}
