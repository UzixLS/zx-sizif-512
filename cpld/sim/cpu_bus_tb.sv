// Pin-level timing at the CPU, before the board's AC delays. Zilog PS0178 figs. 5-8.
// Half-cycle 0 is the rising edge of T1 of LD A,(HL) after the setup instruction.
`timescale 1ns/1ps
module cpu_bus_tb;
    reg clk = 0, reset_n = 0, int_n = 1, late_data = 0;
    wire mreq_n, iorq_n, rd_n, wr_n, m1_n, rfsh_n, halt_n;
    wire [15:0] addr;
    wire [7:0] data_out;
    wire data_oe;
    reg [7:0] data_in;
    sizif_cpu dut(.clk(clk), .reset_n(reset_n), .int_n(int_n), .nmi_n(1'b1),
        .cmos_cpu(1'b0), .data_in(data_in), .addr(addr), .data_out(data_out), .data_oe(data_oe),
        .mreq_n(mreq_n), .iorq_n(iorq_n), .rd_n(rd_n), .wr_n(wr_n),
        .m1_n(m1_n), .rfsh_n(rfsh_n), .halt_n(halt_n));

    always @* begin
        case (addr)
            0: data_in = 8'h21; // LD HL,8000h
            1: data_in = 8'h00;
            2: data_in = 8'h80;
            3: data_in = 8'h7e; // LD A,(HL)
            4: data_in = 8'h77; // LD (HL),A
            5: data_in = 8'hd3; // OUT (34h),A
            6: data_in = 8'h34;
            7: data_in = 8'hdb; // IN A,(35h)
            8: data_in = 8'h35;
            9: data_in = 8'hfb; // EI
            10: data_in = 8'h76; // HALT
            16'h8000: data_in = late_data ? 8'ha5 : 8'h5a;
            default: data_in = 8'hff;
        endcase
    end

    localparam FETCH = 0, MEM_READ = 1, MEM_WRITE = 2, IO_READ = 3, IO_WRITE = 4;
    integer h = 0, pin_errors = 0, data_errors = 0;

    task tick;
        #99 clk = ~clk;
        #1; // sample after nonblocking assignments have settled
    endtask

    task check_cycle(input integer kind, input integer halves);
        reg m1, mreq, iorq, rd, wr, refresh;
        reg [4:0] observed;
        integer phase;
        for (phase = 0; phase < halves; phase = phase + 1) begin
            // Edges relative to T1 rising. An I/O cycle includes one Tw.
            m1 = kind == FETCH && phase < 4;
            refresh = kind == FETCH && phase >= 5 && phase < 7;
            iorq = (kind == IO_READ || kind == IO_WRITE) && phase >= 2 && phase < 7;
            mreq = (m1 && phase >= 1) || refresh ||
                   ((kind == MEM_READ || kind == MEM_WRITE) && phase >= 1 && phase < 5);
            rd = (mreq && !refresh && kind != MEM_WRITE) || (iorq && kind == IO_READ);
            wr = (kind == MEM_WRITE && phase >= 3 && phase < 5) || (iorq && kind == IO_WRITE);
            if (data_oe !== ((kind == MEM_WRITE || kind == IO_WRITE) && phase >= 1))
                $fatal(1, "half=%0d unexpected data_oe=%b", h, data_oe);
            observed = ~{m1_n, mreq_n, iorq_n, rd_n, wr_n};
            if (observed !== {m1, mreq, iorq, rd, wr} || (refresh && rfsh_n !== 1'b0)) begin
                $display("half=%0d expected=%05b observed=%05b rfsh_n=%b",
                    h, {m1, mreq, iorq, rd, wr}, observed, rfsh_n);
                pin_errors = pin_errors + 1;
            end
            if (kind == MEM_READ && addr == 16'h8000 && phase == 4)
                late_data = 1; // after T3 rising, before T3 falling
            if (kind == MEM_WRITE && phase == 4 && (addr !== 16'h8000 || data_out !== 8'ha5)) begin
                $display("late memory operand: addr=%h write=%h expected=8000/a5", addr, data_out);
                data_errors = data_errors + 1;
            end
            h = h + 1;
            tick;
        end
    endtask

    initial begin
        repeat (16) tick;
        reset_n = 1;
        while (!(clk && m1_n === 1'b0 && addr === 16'd3)) tick;
        check_cycle(FETCH, 8); // LD A,(HL)
        check_cycle(MEM_READ, 6);
        check_cycle(FETCH, 8); // LD (HL),A
        check_cycle(MEM_WRITE, 6);
        check_cycle(FETCH, 8); // OUT (34h),A
        check_cycle(MEM_READ, 6);
        check_cycle(IO_WRITE, 8);
        check_cycle(FETCH, 8); // IN A,(35h)
        check_cycle(MEM_READ, 6);
        check_cycle(IO_READ, 8);
        if (m1_n !== 1'b0 || addr !== 9) $fatal(1, "unexpected final fetch");
        while (halt_n !== 1'b0) tick;
        int_n = 0;
        while (!(m1_n === 1'b0 && iorq_n === 1'b0)) tick;
        if (clk !== 1'b0) $fatal(1, "INT ACK /IORQ asserted on wrong edge");
        while (iorq_n === 1'b0) tick;
        if (clk !== 1'b1) $fatal(1, "INT ACK /IORQ released on wrong edge");
        $display("%0d half-cycles: pin_errors=%0d late_data_errors=%0d", h, pin_errors, data_errors);
        if ((pin_errors || data_errors) && !$test$plusargs("report")) $fatal(1);
        $finish;
    end

    initial #25000 $fatal(1, "test program did not complete");
endmodule
