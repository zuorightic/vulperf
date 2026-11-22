// Handwritten RV64IMFD five-stage core, matching vulsrc/core/Core.hpp.
// Instruction memory is combinational; data memory uses a same-cycle
// valid/ready transaction with aligned 64-bit data and byte write enables.
module Core #(parameter logic [63:0] RESET_PC=0) (
    input logic clk, rstn,
    output logic ifetch_valid,
    output logic [63:0] ifetch_addr,
    input logic [31:0] ifetch_inst,
    output logic dmem_valid, dmem_write,
    output logic [63:0] dmem_addr, dmem_wdata,
    output logic [7:0] dmem_wmask,
    input logic dmem_ready,
    input logic [63:0] dmem_rdata,
    output logic [63:0] cycle_count, instret_count, next_fetch_pc,
    output logic [63:0] registers [0:31], float_registers [0:31],
    output logic [4:0] fflags,
    output logic [2:0] frm,
    output logic [3:0] pipeline_valid,
    output logic muldiv_busy, fpu_busy,
    output logic [5:0] muldiv_remaining,
    output logic error_pending,
    output logic [2:0] error_code,
    output logic [63:0] error_pc, error_value,
    output logic [31:0] error_inst,
    output logic [63:0] prediction_count, misprediction_count, btb_hit_count
);
    localparam logic [3:0] ADD=0,SUB=1,SLL=2,SLT=3,SLTU=4,XOR_=5,SRL=6,SRA=7,OR_=8,AND_=9;
    typedef struct packed {
        logic legal, writes_rd, writes_frd, use_rs1, use_rs2;
        logic use_frs1,use_frs2,use_frs3,use_imm,word_op;
        logic is_lui,is_auipc,is_jal,is_jalr,is_branch,is_load,is_store;
        logic is_fence,is_muldiv,is_fpu,is_float_mem,is_fp_csr;
        logic [4:0] rd,rs1,rs2,frs3;
        logic [3:0] alu_op,muldiv_op,mem_width;
        logic [2:0] branch_op;
        logic mem_unsigned;
        logic [31:0] inst;
        logic [63:0] imm;
    } decoded_t;
    typedef struct packed {
        logic valid, prediction_hit;
        logic [63:0] pc,predicted_next_pc;
        logic [31:0] inst;
    } ifid_t;
    typedef struct packed {
        logic valid,prediction_hit;
        logic [63:0] pc,predicted_next_pc,rs1_value,rs2_value;
        logic [63:0] frs1_value,frs2_value,frs3_value;
        decoded_t dec;
    } idex_t;
    // WB uses the same payload layout; memory fields are ignored there.
    typedef struct packed {
        logic valid,writes_rd,writes_frd,is_load,is_store,is_float_mem;
        logic mem_unsigned,writes_fflags,writes_frm,error;
        logic [63:0] pc,result,mem_addr,store_data,error_value;
        logic [31:0] inst;
        logic [4:0] rd,fflags,new_fflags;
        logic [2:0] new_frm,error_code;
        logic [3:0] mem_width;
    } result_t;

    function automatic logic [63:0] sext32(input logic [31:0] x);
        return {{32{x[31]}},x};
    endfunction
    function automatic decoded_t decode(input logic [31:0] ins);
        decoded_t d;
        logic [6:0] op,f7;
        logic [2:0] f3;
        logic [4:0] fp_op;
        logic valid_rm;
        begin
            d='0; d.legal=1; d.inst=ins; d.mem_width=8;
            d.rd=ins[11:7]; d.rs1=ins[19:15]; d.rs2=ins[24:20]; d.frs3=ins[31:27];
            op=ins[6:0]; f3=ins[14:12]; f7=ins[31:25]; fp_op=ins[31:27];
            valid_rm=f3<=4 || f3==7;
            d.imm={{52{ins[31]}},ins[31:20]};
            case(op)
                7'h37,7'h17: begin
                    d.is_lui=op==7'h37; d.is_auipc=op==7'h17; d.writes_rd=1;
                    d.imm=sext32({ins[31:12],12'd0});
                end
                7'h6f: begin
                    d.is_jal=1; d.writes_rd=1;
                    d.imm={{43{ins[31]}},ins[31],ins[19:12],ins[20],ins[30:21],1'b0};
                end
                7'h67: begin d.is_jalr=1; d.writes_rd=1; d.use_rs1=1; d.legal=f3==0; end
                7'h63: begin
                    d.is_branch=1; d.use_rs1=1; d.use_rs2=1; d.branch_op=f3;
                    d.imm={{51{ins[31]}},ins[31],ins[7],ins[30:25],ins[11:8],1'b0};
                    d.legal=f3==0 || f3==1 || f3>=4;
                end
                7'h03,7'h07,7'h23,7'h27: begin
                    d.is_store=op==7'h23 || op==7'h27; d.is_load=!d.is_store;
                    d.is_float_mem=op==7'h07 || op==7'h27;
                    d.use_rs1=1; d.use_rs2=d.is_store && !d.is_float_mem;
                    d.use_frs2=d.is_store && d.is_float_mem;
                    d.writes_rd=d.is_load && !d.is_float_mem;
                    d.writes_frd=d.is_load && d.is_float_mem;
                    if(d.is_store) d.imm={{52{ins[31]}},ins[31:25],ins[11:7]};
                    d.mem_width=4'd1<<f3[1:0]; d.mem_unsigned=f3[2];
                    if(d.is_float_mem) d.legal=f3==2 || f3==3;
                    else d.legal=d.is_store ? f3<=3 : f3<=6;
                end
                7'h43,7'h47,7'h4b,7'h4f: begin
                    d.is_fpu=1; d.writes_frd=1; d.use_frs1=1; d.use_frs2=1; d.use_frs3=1;
                    d.legal=ins[26:25]<=1 && valid_rm;
                end
                7'h53: begin
                    d.is_fpu=1; d.legal=ins[26:25]<=1;
                    case(fp_op)
                        0,1,2,3: begin d.writes_frd=1; d.use_frs1=1; d.use_frs2=1; d.legal=d.legal && valid_rm; end
                        11: begin d.writes_frd=1; d.use_frs1=1; d.legal=d.legal && d.rs2==0 && valid_rm; end
                        4,5: begin d.writes_frd=1; d.use_frs1=1; d.use_frs2=1; d.legal=d.legal && (fp_op==4 ? f3<=2 : f3<=1); end
                        8: begin
                            d.writes_frd=1; d.use_frs1=1;
                            d.legal=d.legal && valid_rm && ((f7==7'h20 && d.rs2==1) || (f7==7'h21 && d.rs2==0));
                        end
                        20: begin d.writes_rd=1; d.use_frs1=1; d.use_frs2=1; d.legal=d.legal && f3<=2; end
                        24: begin d.writes_rd=1; d.use_frs1=1; d.legal=d.legal && d.rs2<=3 && valid_rm; end
                        26: begin d.writes_frd=1; d.use_rs1=1; d.legal=d.legal && d.rs2<=3 && valid_rm; end
                        28: begin d.writes_rd=1; d.use_frs1=1; d.legal=d.legal && d.rs2==0 && f3<=1; end
                        30: begin d.writes_frd=1; d.use_rs1=1; d.legal=d.legal && d.rs2==0 && f3==0; end
                        default: d.legal=0;
                    endcase
                end
                7'h13,7'h1b,7'h33,7'h3b: begin
                    d.writes_rd=1; d.use_rs1=1; d.use_imm=!op[5]; d.use_rs2=op[5]; d.word_op=op[3];
                    case(f3)
                        0: d.alu_op=ADD; 1: d.alu_op=SLL; 2: d.alu_op=SLT; 3: d.alu_op=SLTU;
                        4: d.alu_op=XOR_; 5: d.alu_op=SRL; 6: d.alu_op=OR_; 7: d.alu_op=AND_;
                    endcase
                    if(d.word_op && !(f3==0 || f3==1 || f3==5)) d.legal=0;
                    if(d.use_imm) begin
                        if(f3==1 || f3==5) begin
                            d.imm=d.word_op ? {59'd0,ins[24:20]} : {58'd0,ins[25:20]};
                            if(f3==1) d.legal=d.word_op ? f7==0 : ins[31:26]==0;
                            else begin
                                d.alu_op=ins[30] ? SRA : SRL;
                                d.legal=d.word_op ? (f7==0 || f7==7'h20) : (ins[31:26]==0 || ins[31:26]==6'h10);
                            end
                        end
                    end else if(f7==1) begin
                        d.is_muldiv=1; d.muldiv_op={1'b0,f3}+4'd1;
                        d.legal=!d.word_op || f3==0 || f3>=4;
                    end else if(f7==7'h20) begin
                        d.legal=f3==0 || f3==5; d.alu_op=f3==0 ? SUB : SRA;
                    end else if(f7!=0) d.legal=0;
                end
                7'h73: begin
                    d.is_fp_csr=1; d.writes_rd=1; d.use_rs1=f3>=1 && f3<=3;
                    d.legal=f3!=0 && f3!=4 && ins[31:20]>=1 && ins[31:20]<=3;
                end
                7'h0f: begin d.is_fence=1; d.legal=f3==0 && d.rd==0 && d.rs1==0; end
                default: d.legal=0;
            endcase
            if(!d.legal) begin
                d.writes_rd=0; d.writes_frd=0; d.use_rs1=0; d.use_rs2=0;
                d.use_frs1=0; d.use_frs2=0; d.use_frs3=0;
                d.is_load=0; d.is_store=0; d.is_muldiv=0; d.is_fpu=0; d.is_float_mem=0; d.is_fp_csr=0;
            end
            return d;
        end
    endfunction

    function automatic logic [63:0] alu(input decoded_t d, input logic [63:0] a,b);
        logic [63:0] r;
        logic [5:0] sh;
        begin
            sh=d.word_op ? {1'b0,b[4:0]} : b[5:0]; r=0;
            case(d.alu_op)
                ADD:r=a+b; SUB:r=a-b; SLL:r=a<<sh;
                SLT:r={63'd0,$signed(a)<$signed(b)}; SLTU:r={63'd0,a<b};
                XOR_:r=a^b; OR_:r=a|b; AND_:r=a&b;
                SRL:r=d.word_op ? {32'd0,a[31:0]}>>sh : a>>sh;
                SRA:r=d.word_op ? sext32($signed(a[31:0])>>>sh) : $unsigned($signed(a)>>>sh);
                default:r=0;
            endcase
            return d.word_op ? sext32(r[31:0]) : r;
        end
    endfunction
    function automatic result_t execute(input idex_t id, input logic [63:0] a,b);
        result_t e;
        begin
            e='0; e.valid=id.valid; e.pc=id.pc; e.inst=id.dec.inst;
            e.writes_rd=id.dec.writes_rd; e.writes_frd=id.dec.writes_frd; e.rd=id.dec.rd;
            e.is_load=id.dec.is_load; e.is_store=id.dec.is_store; e.is_float_mem=id.dec.is_float_mem;
            e.mem_width=id.dec.mem_width; e.mem_unsigned=id.dec.mem_unsigned;
            e.mem_addr=a+id.dec.imm; e.store_data=b;
            if(!id.dec.legal) begin e.error=1; e.error_code=1; e.error_value={32'd0,id.dec.inst}; end
            else if(id.dec.is_lui) e.result=id.dec.imm;
            else if(id.dec.is_auipc) e.result=id.pc+id.dec.imm;
            else if(id.dec.is_jal || id.dec.is_jalr) e.result=id.pc+4;
            else if(id.dec.is_load || id.dec.is_store) begin
                if((e.mem_addr & ({60'd0,e.mem_width}-1))!=0) begin
                    e.error=1; e.error_code=id.dec.is_load ? 3 : 4; e.error_value=e.mem_addr;
                end
            end else if(!id.dec.is_branch && !id.dec.is_fence) e.result=alu(id.dec,a,id.dec.use_imm ? id.dec.imm : b);
            if(e.error) begin e.writes_rd=0; e.writes_frd=0; end
            return e;
        end
    endfunction
    function automatic logic [63:0] forward_value(input logic [63:0] original,
        input logic used, floating, input logic [4:0] rs, input result_t ex,wb);
        begin
            if(!used || (!floating && rs==0)) return 0;
            if(ex.valid && !ex.error && !ex.is_load && ex.rd==rs && (floating ? ex.writes_frd : ex.writes_rd)) return ex.result;
            if(wb.valid && !wb.error && wb.rd==rs && (floating ? wb.writes_frd : wb.writes_rd)) return wb.result;
            return original;
        end
    endfunction

    ifid_t if_id, next_if;
    idex_t id_ex, next_id;
    result_t ex_mem,mem_wb,next_ex,next_wb;
    decoded_t decoded;
    logic [63:0] fetch_pc,next_pc,lhs,rhs,frs1,frs2,frs3,lane_data;
    logic [4:0] forwarded_fflags;
    logic [2:0] forwarded_frm;
    logic memory_stall,redirect,load_hazard;
    logic [63:0] predicted_pc,branch_target,actual_pc;
    logic predicted_hit,predicted_taken,branch_update,branch_taken;
    logic mdu_in,mdu_out,mdu_in_ready,mdu_out_ready;
    logic fpu_in,fpu_out,fpu_in_ready,fpu_out_ready;
    logic [63:0] mdu_result,fpu_result;
    logic [4:0] fpu_flags;
    logic [63:0] csr_old,csr_source,csr_new;
    logic csr_write;
    logic [7:0] base_mask;

    BranchPredictor #(.ENABLE_DYNAMIC(1'b1)) branch_predictor(
        .clk,.rstn,.predict_pc(fetch_pc),.predicted_next_pc(predicted_pc),
        .predicted_hit,.predicted_taken,.update_valid(branch_update),.update_pc(id_ex.pc),
        .update_target(branch_target),.update_actual_next_pc(actual_pc),
        .update_predicted_next_pc(id_ex.predicted_next_pc),.update_predicted_hit(id_ex.prediction_hit),
        .update_conditional(id_ex.dec.is_branch),.update_taken(branch_taken),
        .prediction_count,.misprediction_count,.btb_hit_count);
    MDU mdu(.clk,.rstn,.s1_valid(mdu_in),.s1_ready(mdu_in_ready),.s1_op(id_ex.dec.muldiv_op),
        .s1_word(id_ex.dec.word_op),.s1_lhs(lhs),.s1_rhs(rhs),.sn_valid(mdu_out),
        .sn_ready(mdu_out_ready),.sn_result(mdu_result),.busy(muldiv_busy),.remaining(muldiv_remaining));
    FPU fpu(.clk,.rstn,.s1_valid(fpu_in),.s1_ready(fpu_in_ready),.s1_inst(id_ex.dec.inst),
        .s1_rs1(id_ex.dec.use_frs1 ? frs1 : lhs),.s1_rs2(frs2),.s1_rs3(frs3),
        .s1_frm({5'd0,forwarded_frm}),.sn_valid(fpu_out),.sn_ready(fpu_out_ready),
        .sn_result(fpu_result),.sn_fflags(fpu_flags),.busy(fpu_busy));
    assign next_fetch_pc=fetch_pc;
    assign pipeline_valid={mem_wb.valid,ex_mem.valid,id_ex.valid,if_id.valid};
    assign error_pending=mem_wb.valid && mem_wb.error;
    assign error_code=mem_wb.error_code;
    assign error_pc=mem_wb.pc;
    assign error_inst=mem_wb.inst;
    assign error_value=mem_wb.error_value;
    assign ifetch_addr=fetch_pc;
    assign lhs=forward_value(id_ex.rs1_value,id_ex.dec.use_rs1,0,id_ex.dec.rs1,ex_mem,mem_wb);
    assign rhs=forward_value(id_ex.rs2_value,id_ex.dec.use_rs2,0,id_ex.dec.rs2,ex_mem,mem_wb);
    assign frs1=forward_value(id_ex.frs1_value,id_ex.dec.use_frs1,1,id_ex.dec.rs1,ex_mem,mem_wb);
    assign frs2=forward_value(id_ex.frs2_value,id_ex.dec.use_frs2,1,id_ex.dec.rs2,ex_mem,mem_wb);
    assign frs3=forward_value(id_ex.frs3_value,id_ex.dec.use_frs3,1,id_ex.dec.frs3,ex_mem,mem_wb);

    // Next-state flow follows WB -> MEM -> EX -> ID -> IF. These are
    // combinational decisions on OLD stage registers, not same-cycle bypass
    // through multiple pipeline stages.
    always_comb begin
        next_pc=fetch_pc; next_if=if_id; next_id=id_ex; next_ex='0; next_wb='0;
        forwarded_fflags=fflags; forwarded_frm=frm;
        if(mem_wb.valid && !mem_wb.error) begin
            forwarded_fflags=mem_wb.writes_fflags ? mem_wb.new_fflags : forwarded_fflags|mem_wb.fflags;
            if(mem_wb.writes_frm) forwarded_frm=mem_wb.new_frm;
        end
        if(ex_mem.valid && !ex_mem.error) begin
            forwarded_fflags=ex_mem.writes_fflags ? ex_mem.new_fflags : forwarded_fflags|ex_mem.fflags;
            if(ex_mem.writes_frm) forwarded_frm=ex_mem.new_frm;
        end
        dmem_valid=ex_mem.valid && !ex_mem.error && (ex_mem.is_load || ex_mem.is_store);
        dmem_addr={ex_mem.mem_addr[63:3],3'd0}; dmem_write=ex_mem.is_store;
        dmem_wdata=ex_mem.store_data << {ex_mem.mem_addr[2:0],3'd0};
        base_mask=ex_mem.mem_width==8 ? 8'hff : (8'd1<<ex_mem.mem_width)-8'd1;
        dmem_wmask=ex_mem.is_store ? base_mask<<ex_mem.mem_addr[2:0] : 8'd0;
        lane_data=dmem_rdata >> {ex_mem.mem_addr[2:0],3'd0};
        memory_stall=dmem_valid && !dmem_ready;
        if(ex_mem.valid) begin
            if(memory_stall) next_ex=ex_mem;
            else begin
                next_wb=ex_mem;
                if(dmem_valid && ex_mem.is_load) begin
                    if(ex_mem.is_float_mem) next_wb.result=ex_mem.mem_width==4 ? {32'hffffffff,lane_data[31:0]} : lane_data;
                    else case(ex_mem.mem_width)
                        1:next_wb.result={{56{!ex_mem.mem_unsigned && lane_data[7]}},lane_data[7:0]};
                        2:next_wb.result={{48{!ex_mem.mem_unsigned && lane_data[15]}},lane_data[15:0]};
                        4:next_wb.result={{32{!ex_mem.mem_unsigned && lane_data[31]}},lane_data[31:0]};
                        default:next_wb.result=lane_data;
                    endcase
                end
            end
        end
        redirect=0; branch_update=0; branch_taken=0; branch_target=fetch_pc; actual_pc=fetch_pc;
        mdu_in=0; mdu_out=0; fpu_in=0; fpu_out=0;
        csr_old=0; csr_source=0; csr_new=0; csr_write=0;
        if(!memory_stall && id_ex.valid) begin
            if(id_ex.dec.is_muldiv && id_ex.dec.legal) begin
                mdu_out=muldiv_busy; mdu_in=!muldiv_busy;
                if(muldiv_busy && mdu_out_ready) begin
                    next_ex=execute(id_ex,lhs,rhs); next_ex.result=mdu_result; next_id='0;
                end
            end else if(id_ex.dec.is_fpu && id_ex.dec.legal) begin
                fpu_out=fpu_busy;
                if(fpu_busy && fpu_out_ready) begin
                    next_ex=execute(id_ex,lhs,rhs); next_ex.result=fpu_result; next_ex.fflags=fpu_flags; next_id='0;
                end else if(!fpu_busy) begin
                    if(id_ex.dec.inst[14:12]==7 && forwarded_frm>4) begin
                        next_ex=execute(id_ex,lhs,rhs); next_ex.error=1; next_ex.error_code=1;
                        next_ex.error_value={32'd0,id_ex.dec.inst}; next_ex.writes_rd=0; next_ex.writes_frd=0; next_id='0;
                    end else fpu_in=1;
                end
            end else begin
                next_ex=execute(id_ex,lhs,id_ex.dec.use_frs2 ? frs2 : rhs); next_id='0;
                if(id_ex.dec.legal && id_ex.dec.is_fp_csr) begin
                    case(id_ex.dec.inst[31:20])
                        1:csr_old={59'd0,forwarded_fflags};
                        2:csr_old={61'd0,forwarded_frm};
                        default:csr_old={56'd0,forwarded_frm,forwarded_fflags};
                    endcase
                    csr_source=id_ex.dec.inst[14] ? {59'd0,id_ex.dec.rs1} : lhs;
                    csr_write=id_ex.dec.inst[13:12]==1 || csr_source!=0;
                    case(id_ex.dec.inst[13:12])
                        2:csr_new=csr_old|csr_source;
                        3:csr_new=csr_old&~csr_source;
                        default:csr_new=csr_source;
                    endcase
                    next_ex.result=csr_old;
                    if(csr_write && id_ex.dec.inst[31:20]!=2) begin next_ex.writes_fflags=1; next_ex.new_fflags=csr_new[4:0]; end
                    if(csr_write && id_ex.dec.inst[31:20]!=1) begin
                        next_ex.writes_frm=1; next_ex.new_frm=id_ex.dec.inst[31:20]==3 ? csr_new[7:5] : csr_new[2:0];
                    end
                end
                if(id_ex.dec.legal && (id_ex.dec.is_jal || id_ex.dec.is_jalr || id_ex.dec.is_branch)) begin
                    branch_taken=id_ex.dec.is_jal || id_ex.dec.is_jalr;
                    if(id_ex.dec.is_branch) case(id_ex.dec.branch_op)
                        0:branch_taken=lhs==rhs; 1:branch_taken=lhs!=rhs;
                        4:branch_taken=$signed(lhs)<$signed(rhs); 5:branch_taken=$signed(lhs)>=$signed(rhs);
                        6:branch_taken=lhs<rhs; 7:branch_taken=lhs>=rhs;
                        default:branch_taken=0;
                    endcase
                    branch_target=id_ex.dec.is_jalr ? (lhs+id_ex.dec.imm)&~64'd1 : id_ex.pc+id_ex.dec.imm;
                    if(branch_taken && branch_target[1:0]!=0) begin
                        next_ex.error=1; next_ex.writes_rd=0; next_ex.error_code=2; next_ex.error_value=branch_target;
                    end else begin
                        actual_pc=branch_taken ? branch_target : id_ex.pc+4;
                        branch_update=1; redirect=actual_pc!=id_ex.predicted_next_pc;
                    end
                end
            end
        end
        decoded=decode(if_id.inst);
        load_hazard=id_ex.valid && id_ex.dec.legal && id_ex.dec.is_load &&
            ((id_ex.dec.writes_rd && id_ex.dec.rd!=0 &&
                ((decoded.use_rs1 && decoded.rs1==id_ex.dec.rd) || (decoded.use_rs2 && decoded.rs2==id_ex.dec.rd))) ||
             (id_ex.dec.writes_frd &&
                ((decoded.use_frs1 && decoded.rs1==id_ex.dec.rd) || (decoded.use_frs2 && decoded.rs2==id_ex.dec.rd) ||
                 (decoded.use_frs3 && decoded.frs3==id_ex.dec.rd))));
        if(memory_stall) begin
            next_if=if_id; next_id=id_ex; next_pc=fetch_pc;
            // WB still retires while MEM is blocked. Preserve its bypass
            // before that producer disappears from the pipeline. This fixes
            // the stale ID operand corner case in the VUL reference's stall
            // path without changing zero-wait pipeline timing.
            next_id.rs1_value=lhs; next_id.rs2_value=rhs;
            next_id.frs1_value=frs1; next_id.frs2_value=frs2; next_id.frs3_value=frs3;
        end
        else if(redirect) begin next_if='0; next_id='0; next_pc=actual_pc; end
        else if(!next_id.valid && if_id.valid && !load_hazard) begin
            next_id='0; next_id.valid=1; next_id.pc=if_id.pc; next_id.predicted_next_pc=if_id.predicted_next_pc;
            next_id.prediction_hit=if_id.prediction_hit; next_id.dec=decoded;
            next_id.rs1_value=decoded.rs1==0 ? 64'd0 : registers[decoded.rs1];
            next_id.rs2_value=decoded.rs2==0 ? 64'd0 : registers[decoded.rs2];
            next_id.frs1_value=float_registers[decoded.rs1]; next_id.frs2_value=float_registers[decoded.rs2];
            next_id.frs3_value=float_registers[decoded.frs3];
            if(mem_wb.valid && !mem_wb.error) begin
                if(mem_wb.writes_rd && mem_wb.rd!=0) begin
                    if(decoded.use_rs1 && decoded.rs1==mem_wb.rd) next_id.rs1_value=mem_wb.result;
                    if(decoded.use_rs2 && decoded.rs2==mem_wb.rd) next_id.rs2_value=mem_wb.result;
                end
                if(mem_wb.writes_frd) begin
                    if(decoded.use_frs1 && decoded.rs1==mem_wb.rd) next_id.frs1_value=mem_wb.result;
                    if(decoded.use_frs2 && decoded.rs2==mem_wb.rd) next_id.frs2_value=mem_wb.result;
                    if(decoded.use_frs3 && decoded.frs3==mem_wb.rd) next_id.frs3_value=mem_wb.result;
                end
            end
            next_if='0;
        end
        ifetch_valid=!memory_stall && !redirect && !next_if.valid;
        if(ifetch_valid) begin
            next_if.valid=1; next_if.pc=fetch_pc; next_if.predicted_next_pc=predicted_pc;
            next_if.prediction_hit=predicted_hit; next_if.inst=ifetch_inst; next_pc=predicted_pc;
        end
    end
    always_ff @(posedge clk) begin
        if(!rstn) begin
            cycle_count<=0; instret_count<=0; fetch_pc<=RESET_PC;
            if_id<='0; id_ex<='0; ex_mem<='0; mem_wb<='0; fflags<=0; frm<=0;
            for(int i=0;i<32;i++) begin registers[i]<=0; float_registers[i]<=0; end
        end else begin
            cycle_count<=cycle_count+1; fetch_pc<=next_pc;
            if_id<=next_if; id_ex<=next_id; ex_mem<=next_ex; mem_wb<=next_wb;
            if(mem_wb.valid && !mem_wb.error) begin
                instret_count<=instret_count+1;
                if(mem_wb.writes_rd && mem_wb.rd!=0) registers[mem_wb.rd]<=mem_wb.result;
                if(mem_wb.writes_frd) float_registers[mem_wb.rd]<=mem_wb.result;
                fflags<=mem_wb.writes_fflags ? mem_wb.new_fflags : fflags|mem_wb.fflags;
                if(mem_wb.writes_frm) frm<=mem_wb.new_frm;
            end
        end
    end
endmodule
