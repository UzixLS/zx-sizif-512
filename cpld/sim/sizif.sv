`timescale 1ps/1ps
// Only board wiring and read-only probes. Original CPLD and CPU sources are
// compiled directly. C++ connects the separate raw CPU and delayed board pins.
module sizif (
    input clk28, reset_n, cpu_clock, cpu_reset_n, cpu_int_n, cpu_nmi_n, cmos_cpu,
    input [7:0] cpu_in,
    output [15:0] cpu_addr,
    output [7:0] cpu_out,
    output cpu_rd_n, cpu_wr_n, cpu_mreq_n, cpu_iorq_n, cpu_m1_n, cpu_rfsh_n,
    output cpu_data_oe, cpu_halt_n,
    input [15:0] addr,
    input rd_n, wr_n, mreq_n, iorq_n, m1_n, rfsh_n,
    inout [7:0] xd, vd,
    inout reset_bus, nmi_bus,
    output [18:0] va,
    output [3:0] ra,
    output n_vrd, n_vwr, n_romcs, ula_clock, int_n,
    input [39:0] keys,
    input magic_n, ps2_clock, ps2_data, shift_out,
    output shift_clk, shift_pl, joy_sel,
    input sd_cd, sd_miso,
    output sd_mosi, sd_sck, sd_cs,
    output [8:0] video_x, video_y,
    output [1:0] video_phase,
    output [7:0] video_rgb,
    output [2:0] machine_kind, turbo,
    output up_active, bright_boost,
    output [9:0] audio_l, audio_r,
    output [15:0] debug_pc,
    output [7:0] debug_7ffd, debug_dffd, debug_1ffd,
    output debug_magic, debug_div, debug_cmos,
    output video_sample, ram_latch, up_latch, cpu_sample,
    output [11:0] debug_joy,
    output [4:0] debug_ps2_keys
);
    sizif_cpu cpu (
        .clk(cpu_clock), .reset_n(cpu_reset_n), .int_n(cpu_int_n),
        .nmi_n(cpu_nmi_n), .cmos_cpu(cmos_cpu), .data_in(cpu_in),
        .data_oe(cpu_data_oe), .addr(cpu_addr), .data_out(cpu_out), .rd_n(cpu_rd_n),
        .wr_n(cpu_wr_n), .mreq_n(cpu_mreq_n), .iorq_n(cpu_iorq_n),
        .m1_n(cpu_m1_n), .rfsh_n(cpu_rfsh_n), .halt_n(cpu_halt_n),
        .dbg_pc(debug_pc), .sample_data(cpu_sample)
    );
    reg [4:0] kd;
    integer row;
    always @* begin
        kd = 5'b11111;
        for (row = 0; row < 8; row = row + 1)
            if (!addr[row+8]) kd = kd & keys[row*5 +: 5];
    end
    zx_ula ula (
        .rst_n(reset_n), .clk28(clk28), .n_rstcpu(reset_bus),
        .clkcpu(ula_clock), .n_clkcpu(), .xa(addr), .xd(xd), .va(va),
        .vd(vd), .ra(ra), .n_vrd(n_vrd), .n_vwr(n_vwr), .n_romcs(n_romcs),
        .n_rd(rd_n), .n_wr(wr_n), .n_mreq(mreq_n), .n_iorqge(iorq_n),
        .n_m1(m1_n), .n_rfsh(rfsh_n), .n_int(int_n), .n_nmi(nmi_bus),
        .r(), .g(), .b(), .csync(), .hsync(), .vsync(),
        .ay_clk(), .ay_bdir(), .ay_bc1(), .ay_abc(), .ay_mono(),
        .snd_l(), .snd_r(), .kd(kd), .n_magic(magic_n),
        .shift_out(shift_out), .shift_clk(shift_clk), .shift_pl(shift_pl),
        .joy_sel(joy_sel), .sd_cd(sd_cd), .sd_miso(sd_miso),
        .sd_mosi(sd_mosi), .sd_sck(sd_sck), .sd_cs(sd_cs),
        .plus3_drd(), .plus3_dwr(), .plus3_mtr(),
        .ps2_clk(ps2_clock), .ps2_dat(ps2_data), .bus0(), .bus1(1'b1)
    );
    assign video_x = ula.hc;
    assign video_y = ula.vc;
    assign video_phase = ula.video0.hc0[1:0];
    assign video_rgb = {ula.g0, ula.r0, ula.b0};
    assign machine_kind = ula.machine;
    assign turbo = ula.turbo;
    assign up_active = ula.up_active;
    assign bright_boost = ula.bright_boost;
    assign audio_l = ula.mixer0.dac_next_l;
    assign audio_r = ula.mixer0.dac_next_r;
    assign debug_7ffd = {2'b00, ula.ports0.lock_7ffd, ula.rom_page128,
                        ula.video_page, ula.ram_page128};
    assign debug_dffd = {3'b000, ula.port_dffd};
    assign debug_1ffd = {5'b00000, ula.port_1ffd};
    assign debug_magic = ula.magic_map;
    assign debug_div = ula.div_map;
    assign debug_cmos = ula.magic0.cmoscpu;
    assign video_sample = ula.video_read_data_valid;
    assign ram_latch = ula.mem0.cpu_data_latchen;
    assign up_latch = ula.mem0.up_data_latchen;
    assign debug_joy = {ula.joysega0.joy_mode, ula.joysega0.joy_start,
        ula.joysega0.joy_z, ula.joysega0.joy_y, ula.joysega0.joy_x,
        ula.joysega0.joy_b3, ula.joysega0.joy_b2, ula.joysega0.joy_b1,
        ula.joysega0.joy_right, ula.joysega0.joy_left,
        ula.joysega0.joy_down, ula.joysega0.joy_up};
    assign debug_ps2_keys = ula.ps2_kd;
endmodule
