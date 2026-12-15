#include "core_internal.h"
#include "cpu_state.h"
#include "csr.h"

typedef enum OperandSource
{
    OPERAND_REGISTER,
    OPERAND_FORWARDED,
    OPERAND_WB,
    OPERAND_WAIT
} OperandSource;

static int pending(const CPUStage *stage, unsigned reg)
{
    return reg && stage->has_data && stage->latch.writes_rd && stage->latch.rd == reg;
}

static int result_in_wb(unsigned op)
{
    /* The SYSTEM instructions that write rd are CSR accesses. */
    return op == OPCODE_LOAD || op == OPCODE_SYSTEM;
}

static OperandSource read_operand(const INCore *core, unsigned reg, int used, uint64_t *value)
{
    /* A younger producer shadows any older write to the same register. */
    if (used && pending(&core->execute, reg))
    {
        unsigned op = core->execute.latch.insn & OPCODE_MASK;
        if (result_in_wb(op) || op == OPCODE_AMO)
            return OPERAND_WAIT;
        *value = core->execute.latch.result;
        return OPERAND_FORWARDED;
    }
    if (used && pending(&core->memory, reg))
    {
        /* WB runs before the next EX cycle and may trap before the consumer executes. */
        if (result_in_wb(core->memory.latch.insn & OPCODE_MASK))
            return OPERAND_WB;
        *value = core->memory.latch.result;
        return OPERAND_FORWARDED;
    }
    *value = reg ? rv_word(core->simcpu->regs[reg]) : 0;
    return OPERAND_REGISTER;
}

void in_core_decode(INCore *core)
{
    if (!core->decode.has_data)
        return;
    InsnLatch *l = &core->decode.latch;
    const uint32_t i = l->insn;

    const unsigned op = i & OPCODE_MASK;
    const unsigned f3 = insn_funct3(i);
    const unsigned f7 = insn_funct7(i);
    int use1 = 0, use2 = 0, legal = 1;
    l->rd = (uint8_t)insn_rd(i);
    l->rs1 = (uint8_t)insn_rs1(i);
    l->rs2 = (uint8_t)insn_rs2(i);
    if (l->has_exception)
        return;
    switch (op)
    {
    case OPCODE_LUI:
    case OPCODE_AUIPC:
        l->writes_rd = 1;
        l->imm = rv_u_imm(i);
        break;
    case OPCODE_JAL:
        l->writes_rd = 1;
        l->imm = rv_jal_offset(i);
        break;
    case OPCODE_JALR:
        use1 = l->writes_rd = 1;
        l->imm = rv_i_imm(i);
        legal = f3 == 0;
        break;
    case OPCODE_BRANCH:
        use1 = use2 = 1;
        l->imm = rv_branch_offset(i);
        legal = rv_valid_branch_funct3(f3);
        break;
    case OPCODE_LOAD:
        use1 = l->writes_rd = 1;
        l->imm = rv_i_imm(i);
        legal = f3 <= 2 || f3 == 4 || f3 == 5 || (RISCV_XLEN == 64 && (f3 == 3 || f3 == 6));
        break;
    case OPCODE_STORE:
        use1 = use2 = 1;

        l->imm = rv_s_imm(i);
        legal = f3 <= (RISCV_XLEN == 64 ? 3u : 2u);
        break;
    case OPCODE_OP_IMM:
        use1 = l->writes_rd = 1;
        l->imm = rv_i_imm(i);

        if (f3 == 1)
            legal = RISCV_XLEN == 64 ? insn_shift_funct6(i) == 0 : f7 == 0;
        if (f3 == 5)
            legal = RISCV_XLEN == 64 ? insn_shift_funct6(i) == 0 ||
                                       insn_shift_funct6(i) == FUNCT7_SHIFT_ALT
                                     : f7 == 0 || f7 == FUNCT7_ALT;
        break;
    case OPCODE_OP:
        use1 = use2 = l->writes_rd = 1;

        legal = f7 == 0 || f7 == FUNCT7_MULDIV ||
                (f7 == FUNCT7_ALT && (f3 == 0 || f3 == 5));
        break;
    case OPCODE_OP_IMM_32:
        use1 = l->writes_rd = 1;
        l->imm = rv_i_imm(i);
        legal = RISCV_XLEN == 64 && (f3 == 0 || (f3 == 1 && f7 == 0) ||
                (f3 == 5 && (f7 == 0 || f7 == FUNCT7_ALT)));
        break;
    case OPCODE_OP_32:
        use1 = use2 = l->writes_rd = 1;
        legal = RISCV_XLEN == 64 && ((f7 == 0 && (f3 == 0 || f3 == 1 || f3 == 5)) ||
                (f7 == FUNCT7_ALT && (f3 == 0 || f3 == 5)) ||
                (f7 == FUNCT7_MULDIV && (f3 == 0 || f3 >= 4)));
        break;
    case OPCODE_AMO:
        use1 = use2 = l->writes_rd = 1;

        switch (insn_amo_op(i))
        {
        case AMO_OP_LR:
            use2 = 0;
            legal = (f3 == 2 || (RISCV_XLEN == 64 && f3 == 3)) && l->rs2 == 0;
            break;
        case AMO_OP_SC:
        case AMO_OP_SWAP:
        case AMO_OP_ADD:
        case AMO_OP_XOR:
        case AMO_OP_OR:
        case AMO_OP_AND:
        case AMO_OP_MIN:
        case AMO_OP_MAX:
        case AMO_OP_MINU:
        case AMO_OP_MAXU:
            legal = f3 == 2 || (RISCV_XLEN == 64 && f3 == 3);
            break;
        default:
            legal = 0;
        }
        break;
    case OPCODE_MISC_MEM:
        legal = f3 == 0;
        break;
    case OPCODE_SYSTEM:
        if (f3 == 0)
        {
            if (i == INSN_ECALL)
            {
                /* ECALL 的陷阱原因码取决于发起时的特权级：U=8、S=9、M=11。 */
                const unsigned cause = core->simcpu->priv == PRIV_M ? EXC_ECALL_M
                                     : core->simcpu->priv == PRIV_S ? EXC_ECALL_S : EXC_ECALL_U;
                latch_set_exception(l, cause);
            }
            else if (i == INSN_EBREAK)
                latch_set_exception(l, EXC_BREAKPOINT);
            else if ((i & SFENCE_VMA_MASK) == INSN_SFENCE_VMA)
                use1 = use2 = 1;
            else if (i != INSN_MRET && i != INSN_SRET && i != INSN_WFI)
                legal = 0;

            l->tval = i == INSN_EBREAK ? l->pc : 0;
        }
        else if (f3 != 4)
        {
            l->csr_addr = (uint16_t)(i >> 20);
            l->writes_rd = 1;
            use1 = f3 <= 3;
        }
        else
            legal = 0;
        break;
    default:
        legal = 0;
    }
    if (!legal)
    {
        latch_set_exception(l, EXC_ILLEGAL_INSN);
        l->tval = i;
    }

    /* Decode fields are invariant on a retry. Publish operand values only
     * when both are ready, since a stall can change the forwarding sources. */
    uint64_t a = 0, b = 0;
    const OperandSource src1 = read_operand(core, l->rs1, use1 && !l->has_exception, &a);
    const OperandSource src2 = read_operand(core, l->rs2, use2 && !l->has_exception, &b);
    if (src1 == OPERAND_WAIT || src2 == OPERAND_WAIT)
    {
        core->stalled = true;
        core->stats.stalls++;
        return;
    }
    l->rs1_value = a;
    l->rs2_value = b;
    l->rs1_from_wb = src1 == OPERAND_WB;
    l->rs2_from_wb = src2 == OPERAND_WB;
    core->stats.forwarded_operands += (src1 != OPERAND_REGISTER) + (src2 != OPERAND_REGISTER);
}
