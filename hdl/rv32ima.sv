// Single-hart, in-order RV32IMA/RV64IMA core with a bounded instruction window.
module rv32ima #(
    parameter int XLEN = 32,
    parameter logic [XLEN-1:0] RESET_PC = XLEN'(32'h80000000),
    parameter int unsigned MUL_CYCLES = 1,
    parameter int unsigned DIV_CYCLES = 1,
    parameter bit FORWARD = 0,
    parameter bit WB_BYPASS = 0,
    parameter logic [XLEN:0] DATA_LIMIT = 0
) (
    input logic clk, reset,
    output logic [XLEN-1:0] fetch_pc,
    input logic [31:0] imem_data,
    input logic imem_end, imem_fault,
    output logic mem_valid,
    output logic [XLEN-1:0] mem_addr, mem_wdata,
    output logic [XLEN/8-1:0] mem_wstrb,
    output logic [1:0] mem_size,
    input logic mem_ready, mem_fault,
    input logic [XLEN-1:0] mem_rdata,
    output logic done, trapped,
    output logic [XLEN-1:0] trap_pc, trap_cause, trap_value,
    output logic [63:0] retired,
    output logic commit_valid,
    output logic [XLEN-1:0] commit_pc, commit_value,
    output logic [31:0] commit_insn,
    output logic [4:0] commit_rd,
    output logic [3:0] stage_valid,
    output logic [4*XLEN-1:0] stage_pc,
    output logic [127:0] stage_insn,
    output logic stall_raw, stall_ex, stall_mem, flush,
    input logic [4:0] debug_reg,
    output logic [XLEN-1:0] debug_value
);
    localparam logic [6:0] LOAD=7'h03, STORE=7'h23, ATOMIC=7'h2f,
        OPW=7'h3b, OPIMMW=7'h1b, OPIMM=7'h13, OP=7'h33, LUI=7'h37, AUIPC=7'h17, BRANCH=7'h63,
        JAL=7'h6f, JALR=7'h67, FENCE=7'h0f, SYSTEM=7'h73;

    typedef struct packed {
        logic valid, write_rd, late_a, late_b;
        logic [XLEN-1:0] pc, a, b, imm, result;
        logic [31:0] insn;
        logic [4:0] fault;  // Architectural exception cause plus one.
        logic [XLEN-1:0] tval;
        logic [31:0] remaining;
        logic [1:0] phase;
        logic [XLEN-1:0] atomic_data;
    } stage_t;

    stage_t id, ex_reg, ex, mem, wb, id_next, ex_next, mem_next, wb_next;
    stage_t decoded, executed, accessed;
    logic [XLEN-1:0] regs [0:31];
    logic [XLEN-1:0] pc_next, reserve_addr, reserve_addr_next;
    logic reserve_d, reserve_d_next;
    logic fetch_done, fetch_done_next, reserved, reserved_next;
    logic use_a, use_b, legal, branch_taken, wb_wait, atomic_wait;
    logic [XLEN-1:0] redirect_pc, writeback;
    logic [4:0] cause;
    logic [XLEN-1:0] cause_value;
    logic [4:0] rs1, rs2;
    logic [6:0] id_op, ex_op, mem_op, wb_op;
    logic [2:0] id_f3, ex_f3, wb_f3;
    logic [4:0] amo;
    logic [XLEN-1:0] alu_b;
    logic [31:0] ex_latency;

    assign stage_valid = {wb.valid, mem.valid, ex.valid, id.valid};
    assign stage_pc = {wb.pc, mem.pc, ex.pc, id.pc};
    assign stage_insn = {wb.insn, mem.insn, ex.insn, id.insn};
    assign debug_value = regs[debug_reg];
    assign done = trapped || (fetch_done && stage_valid == 0);
    assign id_op = id.insn[6:0];
    assign ex_op = ex.insn[6:0];
    assign mem_op = mem.insn[6:0];
    assign wb_op = wb.insn[6:0];
    assign id_f3 = id.insn[14:12];
    assign ex_f3 = ex.insn[14:12];
    assign wb_f3 = wb.insn[14:12];
    assign rs1 = id.insn[19:15];
    assign rs2 = id.insn[24:20];
    assign amo = mem.insn[31:27];
    assign alu_b = (ex_op inside {OPIMM, OPIMMW}) ? ex.imm : ex.b;
    assign ex_latency = ((ex_op inside {OP, OPW}) && ex.insn[31:25] == 1)
                        ? (ex_f3 < 4 ? MUL_CYCLES : DIV_CYCLES) : 1;

    function automatic logic depends(input stage_t s, input logic [4:0] r);
        return r != 0 && s.valid && s.write_rd && s.insn[11:7] == r;
    endfunction

    function automatic logic [XLEN-1:0] muldiv(
        input logic [2:0] f, input logic [XLEN-1:0] a, b
    );
        logic signed [2*XLEN-1:0] sa, sb, product;
        sa = (2*XLEN)'($signed(a));
        sb = (2*XLEN)'($signed(b));
        case (f)
            0: return a * b;
            1: begin product = sa * sb; return product[2*XLEN-1:XLEN]; end
            2: begin product = sa * $signed({{XLEN{1'b0}}, b}); return product[2*XLEN-1:XLEN]; end
            3: begin product = $signed({{XLEN{1'b0}}, a}) * $signed({{XLEN{1'b0}}, b}); return product[2*XLEN-1:XLEN]; end
            4: begin
                if (b == 0) return '1;
                if (a == {1'b1, {(XLEN-1){1'b0}}} && b == '1) return a;
                return $signed(a) / $signed(b);
            end
            5: return b == 0 ? '1 : a / b;
            6: begin
                if (b == 0) return a;
                if (a == {1'b1, {(XLEN-1){1'b0}}} && b == '1) return 0;
                return $signed(a) % $signed(b);
            end
            7: return b == 0 ? a : a % b;
            default: return 0;
        endcase
    endfunction

    function automatic logic [XLEN-1:0] atomic_result(
        input logic [4:0] op, input logic [XLEN-1:0] a, b
    );
        case (op)
            0: return a + b;
            1: return b;
            4: return a ^ b;
            8: return a | b;
            12: return a & b;
            16: return $signed(a) < $signed(b) ? a : b;
            20: return $signed(a) > $signed(b) ? a : b;
            24: return a < b ? a : b;
            28: return a > b ? a : b;
            default: return 0;
        endcase
    endfunction

    always_comb begin
        decoded = id;
        decoded.late_a = WB_BYPASS && !depends(ex, rs1) && depends(mem, rs1) && mem_op == LOAD;
        decoded.late_b = WB_BYPASS && !depends(ex, rs2) && depends(mem, rs2) && mem_op == LOAD;
        decoded.imm = XLEN'($signed({{20{id.insn[31]}}, id.insn[31:20]}));
        use_a = 0;
        use_b = 0;
        legal = 1;
        case (id_op)
            LUI, AUIPC: begin
                decoded.write_rd = 1;
                decoded.imm = XLEN'($signed({id.insn[31:12], 12'b0}));
            end
            JAL: begin
                decoded.write_rd = 1;
                decoded.imm = XLEN'($signed({{12{id.insn[31]}}, id.insn[19:12], id.insn[20], id.insn[30:21], 1'b0}));
            end
            JALR, LOAD, OPIMM: begin
                decoded.write_rd = 1;
                use_a = 1;
                case (id_op)
                    JALR: legal = id_f3 == 0;
                    LOAD: legal = (id_f3 inside {0, 1, 2, 4, 5}) || (XLEN == 64 && (id_f3 inside {3, 6}));
                    default: begin
                        if (id_f3 == 1) legal = id.insn[31:20+$clog2(XLEN)] == 0;
                        if (id_f3 == 5) legal = id.insn[31] == 0 && id.insn[29:20+$clog2(XLEN)] == 0;
                    end
                endcase
            end
            BRANCH: begin
                use_a = 1;
                use_b = 1;
                legal = !(id_f3 inside {2, 3});
                decoded.imm = XLEN'($signed({{20{id.insn[31]}}, id.insn[7], id.insn[30:25], id.insn[11:8], 1'b0}));
            end
            STORE: begin
                use_a = 1;
                use_b = 1;
                legal = id_f3 <= (XLEN == 64 ? 3 : 2);
                decoded.imm = XLEN'($signed({{20{id.insn[31]}}, id.insn[31:25], id.insn[11:7]}));
            end
            OPIMMW, OPW: begin
                use_a = 1;
                use_b = id_op == OPW;
                decoded.write_rd = 1;
                legal = XLEN == 64 && (
                    (id_op == OPIMMW && id_f3 == 0) ||
                    (id.insn[31:25] == 0 && (id_f3 inside {0,1,5})) ||
                    (id.insn[31:25] == 7'h20 && (id_f3 == 5 || (use_b && id_f3 == 0))) ||
                    (use_b && id.insn[31:25] == 1 && (id_f3 == 0 || id_f3 >= 4)));
            end
            OP: begin
                use_a = 1;
                use_b = 1;
                decoded.write_rd = 1;
                legal = (id.insn[31:25] inside {0, 1})
                        || (id.insn[31:25] == 7'h20 && (id_f3 inside {0, 5}));
            end
            ATOMIC: begin
                use_a = 1;
                use_b = id.insn[31:27] != 2;
                decoded.write_rd = 1;
                legal = (id_f3 == 2 || (XLEN == 64 && id_f3 == 3)) && (id.insn[31:27] inside {0,1,2,3,4,8,12,16,20,24,28})
                        && (use_b || rs2 == 0);
            end
            FENCE: legal = id_f3 == 0;
            SYSTEM: begin
                legal = id.insn inside {32'h00000073, 32'h00100073};
                if (id.fault == 0 && legal) begin
                    decoded.fault = id.insn[20] ? 5'd4 : 5'd12;
                    decoded.tval = id.insn[20] ? id.pc : 0;
                end
            end
            default: legal = 0;
        endcase
        if (id.fault == 0 && !legal) begin
            decoded.fault = 3;
            decoded.tval = XLEN'(id.insn);
        end
        decoded.a = read_operand(rs1);
        decoded.b = read_operand(rs2);
    end

    // MEM loads produce data in WB. Capture it even when EX must hold.
    always_comb begin
        ex = ex_reg;
        if (commit_valid) begin
            if (ex_reg.late_a) ex.a = writeback;
            if (ex_reg.late_b) ex.b = writeback;
            ex.late_a = 0;
            ex.late_b = 0;
        end
    end

    function automatic logic can_forward(input stage_t s);
        return FORWARD && s.fault == 0 && !(s.insn[6:0] inside {LOAD, ATOMIC});
    endfunction

    function automatic logic [XLEN-1:0] read_operand(input logic [4:0] index);
        if (depends(ex, index) && can_forward(executed)) return executed.result;
        if (WB_BYPASS && depends(mem, index) && mem_op == ATOMIC) return accessed.result;
        if (depends(mem, index) && can_forward(mem)) return mem.result;
        if (commit_valid && commit_rd != 0 && commit_rd == index) return commit_value;
        return regs[index];
    endfunction

    always_comb begin
        executed = ex;
        branch_taken = 0;
        redirect_pc = ex.pc + ex.imm;
        if (ex.valid && ex.fault == 0) begin
            case (ex_op)
                LUI: executed.result = ex.imm;
                AUIPC: executed.result = ex.pc + ex.imm;
                LOAD, STORE: executed.result = ex.a + ex.imm;
                ATOMIC: executed.result = ex.a;
                JAL, JALR: begin
                    executed.result = ex.pc + 4;
                    branch_taken = 1;
                    if (ex_op == JALR) redirect_pc = (ex.a + ex.imm) & ~XLEN'(1);
                end
                BRANCH: begin
                    case (ex_f3)
                        0: branch_taken = ex.a == ex.b;
                        1: branch_taken = ex.a != ex.b;
                        4: branch_taken = $signed(ex.a) < $signed(ex.b);
                        5: branch_taken = $signed(ex.a) >= $signed(ex.b);
                        6: branch_taken = ex.a < ex.b;
                        7: branch_taken = ex.a >= ex.b;
                        default: branch_taken = 0;
                    endcase
                end
                OPIMMW, OPW: begin
                    logic [31:0] a, b, result;
                    a = ex.a[31:0];
                    b = alu_b[31:0];
                    if (ex_op == OPW && ex.insn[31:25] == 1) begin
                        // W division uses the low words even when the high halves differ.
                        case (ex_f3)
                            0: result = a * b;
                            4: result = b == 0 ? '1 : (a == 32'h80000000 && b == '1)
                                ? a : $unsigned($signed(a) / $signed(b));
                            5: result = b == 0 ? '1 : a / b;
                            6: result = b == 0 ? a : (a == 32'h80000000 && b == '1)
                                ? 0 : $unsigned($signed(a) % $signed(b));
                            default: result = b == 0 ? a : a % b;
                        endcase
                    end else begin
                        case (ex_f3)
                            0: result = ex_op == OPW && ex.insn[30] ? a - b : a + b;
                            1: result = a << b[4:0];
                            default: result = ex.insn[30] ? $unsigned($signed(a) >>> b[4:0]) : a >> b[4:0];
                        endcase
                    end
                    executed.result = XLEN'($signed(result));
                end
                OPIMM, OP: begin
                    if ((ex_op inside {OP, OPW}) && ex.insn[31:25] == 1)
                        executed.result = muldiv(ex_f3, ex.a, ex.b);
                    else begin
                        case (ex_f3)
                            0: executed.result = ex_op == OP && ex.insn[30] ? ex.a - alu_b : ex.a + alu_b;
                            1: executed.result = ex.a << alu_b[$clog2(XLEN)-1:0];
                            2: executed.result = {{(XLEN-1){1'b0}}, $signed(ex.a) < $signed(alu_b)};
                            3: executed.result = {{(XLEN-1){1'b0}}, ex.a < alu_b};
                            4: executed.result = ex.a ^ alu_b;
                            5: begin
                                if (ex.insn[30]) executed.result = $unsigned($signed(ex.a) >>> alu_b[$clog2(XLEN)-1:0]);
                                else executed.result = ex.a >> alu_b[$clog2(XLEN)-1:0];
                            end
                            6: executed.result = ex.a | alu_b;
                            7: executed.result = ex.a & alu_b;
                        endcase
                    end
                end
                default: ;
            endcase
            if (branch_taken && redirect_pc[1:0] != 0) begin
                executed.fault = 1;
                executed.tval = redirect_pc;
                branch_taken = 0;
            end
        end
    end

    function automatic logic overlap(input logic [XLEN-1:0] addr, input logic [1:0] size);
        return addr >= reserve_addr ? addr - reserve_addr < (reserve_d ? 8 : 4)
                                    : reserve_addr - addr < (XLEN'(1) << size);
    endfunction

    function automatic logic misaligned(input logic [XLEN-1:0] addr, input logic [1:0] size);
        return (size == 3 && addr[2:0] != 0) || (size == 2 && addr[1:0] != 0) || (size == 1 && addr[0]);
    endfunction

    function automatic logic outside_ram(input logic [XLEN-1:0] addr, input logic [1:0] size);
        return DATA_LIMIT != 0 && ({1'b0, addr} + ((XLEN+1)'(1) << size)) > DATA_LIMIT;
    endfunction

    // The older WB access owns the data port. The target accepts a request
    // exactly once on a rising edge with mem_valid && mem_ready && !mem_fault.
    always_comb begin
        mem_valid = 0;
        mem_addr = wb.result;
        mem_size = wb_f3[1:0];
        mem_wdata = wb.b;
        mem_wstrb = 0;
        if (!reset && !trapped && wb.valid && wb.fault == 0 && (wb_op inside {LOAD, STORE})) begin
            mem_valid = 1;
            if (wb_op == STORE) mem_wstrb = '1 >> (XLEN/8 - (1 << mem_size));
        end else if (!reset && !trapped && !(wb.valid && wb.fault != 0)
                     && mem.valid && mem.fault == 0 && mem_op == ATOMIC && !misaligned(mem.result, mem.insn[13:12]) && !outside_ram(mem.result, mem.insn[13:12])) begin
            mem_addr = mem.result;
            mem_size = mem.insn[13:12];
            mem_wdata = mem.atomic_data;
            if (mem.phase == 0 && amo != 3) mem_valid = 1;
            if (mem.phase == 2 && (amo != 3 || mem.atomic_data == 0)) begin
                mem_valid = 1;
                mem_wstrb = '1 >> (XLEN/8 - (1 << mem_size));
                if (amo == 3) mem_wdata = mem.b;
            end
        end
    end

    always_comb begin
        cause = wb.fault;
        cause_value = wb.tval;
        writeback = wb.result;
        wb_wait = 0;
        if (wb.valid && wb.fault == 0 && (wb_op inside {LOAD, STORE})) begin
            wb_wait = !mem_ready;
            if (mem_ready && mem_fault) begin
                cause = wb_op == LOAD ? 5'd6 : 5'd8;
                cause_value = wb.result;
            end
            if (wb_op == LOAD) begin
                case (wb_f3)
                    0: writeback = XLEN'($signed(mem_rdata[7:0]));
                    1: writeback = XLEN'($signed(mem_rdata[15:0]));
                    4: writeback = XLEN'($unsigned(mem_rdata[7:0]));
                    5: writeback = XLEN'($unsigned(mem_rdata[15:0]));
                    2: writeback = XLEN'($signed(mem_rdata[31:0]));
                    6: writeback = XLEN'(mem_rdata[31:0]);
                    default: writeback = mem_rdata;
                endcase
            end
        end
        commit_valid = !reset && !trapped && wb.valid && !wb_wait && cause == 0;
        commit_pc = wb.pc;
        commit_insn = wb.insn;
        commit_rd = wb.write_rd ? wb.insn[11:7] : 0;
        commit_value = writeback;
    end

    always_comb begin
        accessed = mem;
        reserved_next = reserved;
        reserve_addr_next = reserve_addr;
        reserve_d_next = reserve_d;
        atomic_wait = 0;
        if (commit_valid && wb_op == STORE && overlap(wb.result, wb_f3[1:0]))
            reserved_next = 0;
        if (mem.valid && mem.fault == 0) begin
            case (mem_op)
                LOAD, STORE: if (misaligned(mem.result, mem.insn[13:12])) begin
                    accessed.fault = mem_op == LOAD ? 5'd5 : 5'd7;
                    accessed.tval = mem.result;
                end else if (outside_ram(mem.result, mem.insn[13:12])) begin
                    accessed.fault = mem_op == LOAD ? 5'd6 : 5'd8;
                    accessed.tval = mem.result;
                end
                ATOMIC: begin
                    if (misaligned(mem.result, mem.insn[13:12])) begin
                        accessed.fault = amo == 2 ? 5'd5 : 5'd7;
                        accessed.tval = mem.result;
                    end else if (outside_ram(mem.result, mem.insn[13:12])) begin
                        accessed.fault = amo == 2 ? 5'd6 : 5'd8;
                        accessed.tval = mem.result;
                    end else if (wb.valid && (wb_op inside {LOAD, STORE})) begin
                        atomic_wait = 1;
                    end else if (mem_valid && !mem_ready) begin
                        atomic_wait = 1;
                    end else if (mem_valid && mem_fault) begin
                        accessed.fault = amo == 2 ? 5'd6 : 5'd8;
                        accessed.tval = mem.result;
                    end else begin
                        case (mem.phase)
                            0: begin
                                if (amo == 3) begin
                                    accessed.atomic_data = {{(XLEN-1){1'b0}}, !(reserved && reserve_addr == mem.result && reserve_d == mem.insn[12])};
                                    accessed.phase = 2;
                                    reserved_next = 0;
                                    atomic_wait = 1;
                                end else begin
                                    accessed.atomic_data = mem_rdata;
                                    if (amo == 2) begin
                                        accessed.result = mem.insn[12] ? mem_rdata : XLEN'($signed(mem_rdata[31:0]));
                                        reserved_next = 1;
                                        reserve_addr_next = mem.result;
                                        reserve_d_next = mem.insn[12];
                                    end else begin
                                        accessed.a = mem.insn[12] ? mem_rdata : XLEN'($signed(mem_rdata[31:0]));
                                        accessed.phase = 1;
                                        atomic_wait = 1;
                                    end
                                end
                            end
                            1: begin
                                accessed.phase = 2;
                                accessed.atomic_data = atomic_result(amo,
                                    mem.insn[12] ? mem.atomic_data : XLEN'($signed(mem.atomic_data[31:0])),
                                    mem.insn[12] ? mem.b : XLEN'($signed(mem.b[31:0])));
                                atomic_wait = 1;
                            end
                            default: begin
                                // Retain the address in result until the write completes.
                                accessed.result = amo == 3 ? mem.atomic_data : mem.a;
                                if (reserved && overlap(mem.result, mem.insn[13:12])) reserved_next = 0;
                            end
                        endcase
                    end
                end
                default: ;
            endcase
        end
    end

    always_comb begin
        id_next = '0;
        ex_next = '0;
        mem_next = '0;
        wb_next = '0;
        pc_next = fetch_pc;
        fetch_done_next = fetch_done;
        stall_raw = 0;
        stall_ex = 0;
        stall_mem = 0;
        flush = 0;
        if (!trapped && !(wb.valid && cause != 0)) begin
            if (wb_wait) begin
                stall_mem = 1;
                wb_next = wb;
                mem_next = mem;
                ex_next = ex;
                id_next = id;
            end else if (atomic_wait) begin
                stall_mem = 1;
                mem_next = accessed;
                ex_next = ex;
                id_next = id;
            end else begin
                wb_next = accessed;
                if (!accessed.valid || accessed.fault == 0) begin
                    if (ex.valid && ex.fault == 0 &&
                        ((ex.remaining == 0 && ex_latency > 1) || ex.remaining > 1)) begin
                        stall_ex = 1;
                        ex_next = ex;
                        ex_next.remaining = ex.remaining == 0 ? ex_latency - 1 : ex.remaining - 1;
                        id_next = id;
                    end else begin
                        mem_next = executed;
                        if (branch_taken) begin
                            flush = 1;
                            pc_next = redirect_pc;
                            fetch_done_next = 0;
                        end else if (!executed.valid || executed.fault == 0) begin
                            stall_raw = id.valid && decoded.fault == 0
                                && ((use_a && raw_hazard(rs1)) || (use_b && raw_hazard(rs2)));
                            if (stall_raw) id_next = id;
                            else begin
                                ex_next = decoded;
                                if ((!decoded.valid || decoded.fault == 0) && !fetch_done) begin
                                    if (imem_end && fetch_pc[1:0] == 0) fetch_done_next = 1;
                                    else begin
                                        id_next.valid = 1;
                                        id_next.pc = fetch_pc;
                                        id_next.insn = imem_fault ? 0 : imem_data;
                                        if (fetch_pc[1:0] != 0 || imem_fault) begin
                                            id_next.fault = fetch_pc[1:0] != 0 ? 5'd1 : 5'd2;
                                            id_next.tval = fetch_pc;
                                        end
                                        pc_next = fetch_pc + 4;
                                    end
                                end
                            end
                        end
                    end
                end
            end
        end
    end

    function automatic logic raw_hazard(input logic [4:0] index);
        if (depends(ex, index)) return !can_forward(executed);
        return depends(mem, index) && !WB_BYPASS && !can_forward(mem);
    endfunction

    always_ff @(posedge clk) begin
        if (reset) begin
            id <= '0;
            ex_reg <= '0;
            mem <= '0;
            wb <= '0;
            fetch_pc <= RESET_PC;
            fetch_done <= 0;
            reserved <= 0;
            reserve_addr <= 0;
            reserve_d <= 0;
            retired <= 0;
            trapped <= 0;
            trap_pc <= 0;
            trap_cause <= 0;
            trap_value <= 0;
            for (int i = 0; i < 32; i++) regs[i] <= 0;
        end else if (!done) begin
            id <= id_next;
            ex_reg <= ex_next;
            mem <= mem_next;
            wb <= wb_next;
            fetch_pc <= pc_next;
            fetch_done <= fetch_done_next;
            if (!wb_wait && !(wb.valid && cause != 0)) begin
                reserved <= reserved_next;
                reserve_addr <= reserve_addr_next;
                reserve_d <= reserve_d_next;
            end
            if (wb.valid && cause != 0) begin
                trapped <= 1;
                trap_pc <= wb.pc;
                trap_cause <= {{(XLEN-5){1'b0}}, cause} - 1;
                trap_value <= cause_value;
            end
            if (commit_valid) begin
                retired <= retired + 1;
                if (commit_rd != 0) regs[commit_rd] <= commit_value;
            end
        end
    end
endmodule
