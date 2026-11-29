// Board-facing pins for the dr.Titus NMOS core (upstream controls are active high).
module sizif_cpu (
    input clk, reset_n, int_n, nmi_n, cmos_cpu,
    input [7:0] data_in,
    output [15:0] addr,
    output [7:0] data_out,
    output data_oe,
    output mreq_n, iorq_n, rd_n, wr_n, m1_n, rfsh_n, halt_n,
    output [15:0] dbg_pc,
    output sample_data
);
    wire mreq, iorq, rd, wr, m1, rfsh, halt;
    wire data_z, addr_z, controls_z;
    wire [15:0] core_addr;
    wire [7:0] core_data;

    Z80 cpu (
        .clk(clk), .reset(~reset_n), .p_int(~int_n), .nmi(~nmi_n),
        .p_wait(1'b0), .busrq(1'b0), .busack(),
        .data_in(data_in), .data_out(core_data), .adr(core_addr),
        .mreq(mreq), .iorq(iorq), .rd(rd), .wr(wr), .p_m1(m1),
        .rfsh(rfsh), .halt(halt), .data_z(data_z), .adr_z(addr_z),
        .controls_z(controls_z)
    );

    assign addr = addr_z ? 16'hffff : core_addr;
    assign {mreq_n, iorq_n, rd_n, wr_n} =
        controls_z ? 4'b1111 : ~{mreq, iorq, rd, wr};
    assign {m1_n, rfsh_n, halt_n} = ~{m1, rfsh, halt};
    assign data_oe = ~data_z;
    // The existing CMOS profile drives FF for the undocumented OUT (C),0.
    assign data_out = (cmos_cpu && cpu.ed_set && cpu.command == 8'h71) ? 8'hff : core_data;
    assign dbg_pc = {cpu.registers.reg_pch, cpu.registers.reg_pcl};

    // Observed immediately BEFORE the clock transition in Machine::settle.
    // Fetch/vector at T3 rising, ordinary memory and port reads at T3 falling.
    assign sample_data = cpu.t[3] && (cpu.m[1] ? (!clk && (rd || iorq)) : (clk && rd));
endmodule
