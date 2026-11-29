#include "machine.h"

#include <algorithm>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>

namespace fs = std::filesystem;

static VerilatedContext* configure_context(VerilatedContext& context) {
    // Set this before construction: Verilator otherwise sizes its worker pool
    // from hardware concurrency, even for a single-threaded model.
    context.threads(1);
    return &context;
}

Machine::Machine(const Options& o)
    : model(configure_context(context)),
      cpu_timing(CpuTiming::make(o.cmos, o.cpu_grade)),
      ram(MemoryTiming::make(false, o.sram_grade), monitor),
      flash(MemoryTiming::make(true, o.flash_grade), monitor),
      audio(!o.headless && !o.unlimited && !o.mute, o.audio_wav),
      pixels(Width * Height, 0xff000000),
      options(o) {
    monitor.strict = o.strict;
    monitor.armed = false; // Ignore only time-zero combinational power-up settling.
    std::cout << "Profiles: " << cpu_timing.name() << ", " << ram.timing.name() << ", "
              << flash.timing.name() << '\n';
    if (!o.pattern) {
        flash.load(o.rom);
        if (o.rom_set && flash.physical_size != 524288) {
            throw std::runtime_error("Diagnostic ROM sets require 512 KiB ROM");
        }
        if (!o.no_flash_state) {
            if (options.flash_state.empty()) {
                std::ostringstream name;
                name << "sizif512-" << std::hex << flash.source_hash << ".flash";
                options.flash_state = o.state_root / name.str();
            }
            flash.load_state(options.flash_state);
        }
        std::cout << "ROM: " << fs::absolute(o.rom).string() << " (" << flash.physical_size / 1024
                  << " KiB)\n";
    } else {
        pattern();
    }
    sd.open(o.sd_image, o.sd_readonly);
    sega.connected = o.joystick;
    model.clk28 = 0;
    model.reset_n = 0;
    model.cpu_clock = 0;
    model.cpu_reset_n = 0;
    model.cpu_int_n = model.cpu_nmi_n = 1;
    model.cmos_cpu = o.cmos;
    model.addr = 0;
    model.cpu_in = model.xd = model.vd = 0xff;
    model.rd_n = model.wr_n = model.mreq_n = model.iorq_n = model.m1_n = model.rfsh_n = 1;
    model.reset_bus = model.nmi_bus = 1;
    model.keys = (uint64_t(1) << 40) - 1;
    model.magic_n = 1;
    model.ps2_clock = model.ps2_data = 1;
    model.shift_out = 0;
    model.sd_cd = !sd.present;
    model.sd_miso = 1;
    if (!o.trace.empty()) {
#if VM_TRACE
        context.traceEverOn(true);
        trace = std::make_unique<VerilatedVcdC>();
        model.trace(trace.get(), 5);
#else
        throw std::invalid_argument("VCD requires the diagnostic build: make build-vcd");
#endif
    }
    model.eval();
    raw = {model.cpu_addr,
        model.cpu_data_oe ? unsigned(model.cpu_out) : CpuDataHighZ,
        model.cpu_rd_n,
        model.cpu_wr_n,
        model.cpu_mreq_n,
        model.cpu_iorq_n,
        model.cpu_m1_n,
        model.cpu_rfsh_n};
    reset_release = ns(2000);
    settle();
}

Machine::~Machine() {
    try {
        finish();
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
    }
    model.final();
}

void Machine::pattern() {
    for (unsigned bank : {29u, 31u}) {
        for (unsigned y = 0; y < 192; ++y) {
            unsigned line = ((y & 0xc0) << 5) | ((y & 7) << 8) | ((y & 0x38) << 2);
            for (unsigned x = 0; x < 32; ++x) {
                ram.bytes[bank * 16384 + line + x] = ((x ^ (y / 8)) & 1) ? 0xaa : 0x55;
            }
        }
        for (unsigned y = 0; y < 24; ++y) {
            for (unsigned x = 0; x < 32; ++x) {
                ram.bytes[bank * 16384 + 6144 + y * 32 + x] =
                    uint8_t((y >= 12 ? 0x40 : 0) | (x >= 24 ? 0x80 : 0) | (((x / 4) & 7) << 3) |
                            ((7 - y / 3) & 7));
            }
        }
    }
}

void Machine::apply_pin(CpuPin pin, unsigned value) {
    switch (pin) {
    case CpuPin::Address:
        model.addr = value;
        break;
    case CpuPin::Data:
        delayed_data = value;
        break;
    case CpuPin::Rd:
        model.rd_n = value;
        break;
    case CpuPin::Wr:
        model.wr_n = value;
        break;
    case CpuPin::Mreq:
        model.mreq_n = value;
        break;
    case CpuPin::Iorq:
        model.iorq_n = value;
        break;
    case CpuPin::M1:
        model.m1_n = value;
        break;
    case CpuPin::Rfsh:
        model.rfsh_n = value;
        break;
    }
}

void Machine::schedule_pins() {
    std::array<unsigned, 8> values{model.cpu_addr,
        model.cpu_data_oe ? unsigned(model.cpu_out) : CpuDataHighZ,
        model.cpu_rd_n,
        model.cpu_wr_n,
        model.cpu_mreq_n,
        model.cpu_iorq_n,
        model.cpu_m1_n,
        model.cpu_rfsh_n};
    for (unsigned i = 0; i < raw.size(); ++i) {
        if (raw[i] != values[i]) {
            const auto pin = static_cast<CpuPin>(i);
            const Time delay = cpu_timing.output_delay(pin, values[i], model.cpu_clock);
            pins.push({now() + delay, pin, values[i], pin_order++});
            raw[i] = values[i];
        }
    }
}

void Machine::settle() {
    for (unsigned iteration = 0; iteration < 32; ++iteration) {
        const Time time = now();
        if (last_ram_latch && !model.ram_latch) {
            ram.sampled(time, "cpu_latch");
        }
        if (last_up_latch && !model.up_latch) {
            ram.sampled(time, "palette_latch");
        }
        last_ram_latch = model.ram_latch;
        last_up_latch = model.up_latch;
        ram.update(time, model.va, false, model.n_vrd, model.n_vwr, uint8_t(model.vd__out));
        uint32_t rom_address = (unsigned(model.ra) << 14) | (model.addr & 0x3fff);
        if (options.rom_set) {
            rom_address =
                0x40000 | ((options.rom_set == 2 ? 1u : 0u) << 17) | (rom_address & 0x1ffff);
        }
        const bool cpu_drives = delayed_data != CpuDataHighZ;
        const uint8_t cpu_data = cpu_drives ? uint8_t(delayed_data) : 0xff;
        flash.update(time, rom_address, model.n_romcs, model.rd_n, model.wr_n, cpu_data);
        const uint8_t vd = uint8_t(
            (model.vd__out & model.vd__en) | ((ram.driving ? ram.output : 0xff) & ~model.vd__en));
        const bool rom_read = !model.n_romcs && !model.rd_n;
        const uint8_t external = cpu_drives ? cpu_data : flash.driving ? flash.output : 0xff;
        const uint8_t xd = uint8_t((model.xd__out & model.xd__en) | (external & ~model.xd__en));
        const uint8_t cpu_input = cpu_drives ? cpu_data
                                  : rom_read ? (flash.driving ? flash.output : 0xff)
                                             : xd;
        sega.buttons = options.joystick ? sega.buttons : 0;
        sega.update(time, model.joy_sel, model.shift_clk, model.shift_pl);
        sd.pins(time, model.sd_cs, model.sd_sck, model.sd_mosi);
        // The CPLD also samples its own open-drain CPU reset pin.
        const bool reset_pin = !model.reset_bus__en || model.reset_bus__out;
        const bool rst = reset_pin && !options.pattern;
        const bool nmi = model.nmi_bus__en ? bool(model.nmi_bus__out) : true;
        bool changed = model.vd != vd || model.xd != xd || model.cpu_in != cpu_input ||
                       model.shift_out != sega.shift_out || model.sd_miso != sd.miso ||
                       model.reset_bus != reset_pin || model.cpu_reset_n != rst ||
                       model.cpu_int_n != model.int_n ||
                       model.cpu_nmi_n != nmi || model.cpu_clock != model.ula_clock;
        if (!changed) {
            schedule_pins();
            return;
        }
        if (model.cpu_in != cpu_input) {
            data_changed = time;
        }
        model.vd = vd;
        model.xd = xd;
        model.cpu_in = cpu_input;
        model.shift_out = sega.shift_out;
        model.sd_miso = sd.miso;
        if (previous_int != bool(model.int_n)) {
            if (rst && clock_rise) {
                monitor.minimum(time, "cpu", "int_hold", time - clock_rise, cpu_timing.int_hold);
            }
            int_changed = time;
            previous_int = model.int_n;
        }
        if (previous_nmi != nmi) {
            if (!nmi) {
                nmi_fall = time;
            } else if (rst) {
                monitor.minimum(time, "cpu", "nmi_pulse", time - nmi_fall, cpu_timing.nmi_pulse);
            }
            previous_nmi = nmi;
        }
        const bool clock_edge = model.cpu_clock != model.ula_clock;
        if (!previous_reset && clock_edge) {
            reset_pulse.clock_edge(time);
        }
        if (previous_reset != rst) {
            if (clock_rise) {
                monitor.minimum(
                    time, "cpu", "reset_hold", time - clock_rise, cpu_timing.reset_hold);
            }
            if (rst) {
                monitor.minimum(
                    time, "cpu", "reset_duration", reset_pulse.completed_cycles(time), 3, "cycles");
            } else {
                reset_pulse.begin(time, clock_edge ? time : std::max(clock_rise, clock_fall));
            }
            reset_changed = time;
            previous_reset = rst;
        }
        model.reset_bus = reset_pin;
        model.cpu_reset_n = rst;
        model.cpu_int_n = model.int_n;
        model.cpu_nmi_n = nmi;
        if (clock_edge) {
            bool rising = model.ula_clock;
            if (rst && clock_rise && model.cpu_sample) {
                monitor.minimum(time,
                    "cpu",
                    "data_setup",
                    time - data_changed,
                    !model.cpu_m1_n ? cpu_timing.data_setup : cpu_timing.data_setup_other);
                if (rom_read) {
                    flash.sampled(time, "cpu_read");
                }
            }
            if (rising) {
                if (rst && clock_rise) {
                    monitor.minimum(
                        time, "cpu", "clock_period", time - clock_rise, cpu_timing.period);
                    monitor.minimum(time, "cpu", "clock_low", time - clock_fall, cpu_timing.low);
                    monitor.maximum(
                        time, "cpu", "clock_low_max", time - clock_fall, cpu_timing.max_period);
                    if (!model.cpu_int_n) {
                        monitor.minimum(
                            time, "cpu", "int_setup", time - int_changed, cpu_timing.int_setup);
                    }
                    monitor.minimum(
                        time, "cpu", "reset_setup", time - reset_changed, cpu_timing.reset_setup);
                }
                clock_rise = time;
            } else {
                if (rst && clock_rise) {
                    monitor.minimum(time, "cpu", "clock_high", time - clock_rise, cpu_timing.high);
                    monitor.maximum(
                        time, "cpu", "clock_high_max", time - clock_rise, cpu_timing.max_period);
                }
                clock_fall = time;
            }
            model.cpu_clock = model.ula_clock;
        }
        model.eval();
        schedule_pins();
    }
    throw std::runtime_error("Board signals did not settle");
}

void Machine::sample_video() {
    if (model.video_phase != 0) {
        return;
    }
    unsigned x = model.video_x;
    unsigned y = model.video_y;
    if (y == 0 && previous_y != 0) {
        ++frame;
    }
    previous_x = x;
    previous_y = y;
    unsigned total_x = (model.machine_kind == 1 || model.machine_kind == 2) ? 456 : 448;
    unsigned total_y = model.machine_kind == 0 ? 312 : (model.machine_kind == 3 ? 320 : 311);
    const unsigned px = (x + 48 - 13 + total_x) % total_x;
    const unsigned py = (y + 48) % total_y;
    if (px >= Width || py >= Height) {
        return;
    }
    unsigned color = model.video_rgb;
    unsigned r = (color >> 2) & 7;
    unsigned g = (color >> 5) & 7;
    unsigned b = color & 3;
    if (model.up_active) {
        r = r * 255 / 7;
        g = g * 255 / 7;
        b = b * 255 / 3;
    } else {
        // RGBI-equivalent DAC: normal primary level plus common bright bias.
        auto level = [&](unsigned c) {
            return (c & 2) ? ((c & 1) ? 255u : 205u) : ((c & 1) && !model.bright_boost ? 50u : 0u);
        };
        r = level(r >> 1);
        g = level(g >> 1);
        b = level(b);
    }
    pixels[py * Width + px] = 0xff000000 | (r << 16) | (g << 8) | b;
}

void Machine::step() {
    Time next = std::min({master_at,
        ram.next_event(),
        flash.next_event(),
        ps2.next_event(),
        sd.next_event(),
        reset_release});
    if (!pins.empty()) {
        next = std::min(next, pins.top().time);
    }
    if (next < now()) {
        next = now();
    }
    // Capture due events before advancing their queues. Arrivals coincident
    // with a master-clock edge must settle before that edge is evaluated.
    bool needs_pre_clock_settle = next != master_at || ram.next_event() <= next ||
                                  flash.next_event() <= next || ps2.next_event() <= next ||
                                  sd.next_event() <= next || reset_release <= next ||
                                  (!pins.empty() && pins.top().time <= next);
    context.timeInc(next - now());
    monitor.armed = now() != 0;
    sd.update(now());
    while (!pins.empty() && pins.top().time <= now()) {
        auto p = pins.top();
        pins.pop();
        // A faster transition (e.g. data float) can overtake an older one.
        auto& applied = applied_order[static_cast<unsigned>(p.pin)];
        if (p.order >= applied) {
            apply_pin(p.pin, p.value);
            applied = p.order;
        }
    }
    ps2.update(now());
    model.ps2_clock = ps2.clock;
    model.ps2_data = ps2.data;
    if (reset_release <= now()) {
        model.reset_n = 1;
        reset_release = Never;
    }
    // Sega's timeout can change its parallel inputs without an external edge.
    // update() also preserves transparent loading while the 74HC165 PL is low.
    if (!needs_pre_clock_settle) {
        sega.update(now(), model.joy_sel, model.shift_clk, model.shift_pl);
        needs_pre_clock_settle = model.shift_out != sega.shift_out;
    }
    if (needs_pre_clock_settle) {
        model.eval();
        settle();
    }
    if (master_at == now()) {
        if (!model.clk28) {
            if (model.reset_n && model.video_sample) {
                ram.sampled(now(), "video_read");
            }
            audio.tick(model.audio_l, model.audio_r);
        }
        model.clk28 = !model.clk28;
        model.eval();
        settle();
        if (model.clk28) {
            sample_video();
        }
        master_fraction += 1000000000000ULL;
        master_at += master_fraction / 56000000;
        master_fraction %= 56000000;
    }
#if VM_TRACE
    if (tracing) {
        trace->dump(now());
    }
#endif
}

void Machine::control_trace() {
#if VM_TRACE
    if (!trace || trace_closed) {
        return;
    }
    if (tracing && frame >= options.trace_start + options.trace_frames) {
        trace->close();
        tracing = false;
        trace_closed = true;
    }
    if (!tracing && !trace_closed && frame >= options.trace_start) {
        if (options.trace.has_parent_path()) {
            fs::create_directories(options.trace.parent_path());
        }
        trace->open(options.trace.string().c_str());
        if (!trace->isOpen()) {
            throw std::runtime_error("Cannot open trace");
        }
        tracing = true;
    }
#endif
}

void Machine::advance_frame(const std::function<bool()>& poll) {
    control_trace();
    const auto end = frame + 1;
    const auto began = now();
    Time next_poll = now() + ns(1000000);
    while (frame < end) {
        step();
        if (poll && now() >= next_poll) {
            if (!poll()) {
                return;
            }
            next_poll = now() + ns(1000000);
        }
        if (now() - began > ns(100000000)) {
            throw std::runtime_error("No video frame within 100 ms of simulated time");
        }
    }
    if (!options.no_flash_state) {
        flash.save_state(options.flash_state);
    }
}

void Machine::reset() {
    model.reset_n = 0;
    reset_release = now() + ns(2000);
    audio.clear();
    model.eval();
    settle();
}

void Machine::set_keys(
    const uint8_t rows[8], bool magic, uint16_t joystick, const std::vector<uint8_t>& bytes) {
    uint64_t keys = 0;
    for (unsigned i = 0; i < 8; ++i) {
        keys |= uint64_t(rows[i] & 31) << (i * 5);
    }
    model.keys = keys;
    model.magic_n = !magic;
    sega.buttons = joystick;
    ps2.enqueue(bytes);
    model.eval();
    settle();
}

void Machine::save_outputs() {
    const auto parent = [](const fs::path& p) {
        if (p.has_parent_path()) {
            fs::create_directories(p.parent_path());
        }
    };
    if (!options.screenshot.empty()) {
        parent(options.screenshot);
        std::ofstream f(options.screenshot, std::ios::binary);
        f << "P6\n" << Width << ' ' << Height << "\n255\n";
        for (auto rgb : pixels) {
            char p[]{char(rgb >> 16), char(rgb >> 8), char(rgb)};
            f.write(p, 3);
        }
        if (!f) {
            throw std::runtime_error("Screenshot write failed");
        }
    }
    if (!options.dump_ram.empty()) {
        parent(options.dump_ram);
        std::ofstream f(options.dump_ram, std::ios::binary);
        f.write(reinterpret_cast<const char*>(ram.bytes.data()), ram.bytes.size());
        if (!f) {
            throw std::runtime_error("RAM dump write failed");
        }
    }
}

void Machine::finish() {
    if (finished) {
        return;
    }
    monitor.report(options.timing_report, cpu_timing, ram.timing, flash.timing);
    if (!options.no_flash_state) {
        flash.save_state(options.flash_state);
    }
    audio.finish();
#if VM_TRACE
    if (trace) {
        trace->close();
    }
#endif
    finished = true;
}
