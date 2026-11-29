#include "timing.h"

#include <algorithm>
#include <fstream>
#include <iomanip>
#include <iostream>

MemoryTiming MemoryTiming::make(bool flash, unsigned grade) {
    const std::vector<unsigned> grades{55, 70, 85, 100, 120, 150, 200};
    if (std::find(grades.begin(), grades.end(), grade) == grades.end()) {
        throw std::invalid_argument("Memory grade must be 55/70/85/100/120/150/200 ns");
    }
    const auto base = grade == 55 ? 55u : 70u;
    // AS6C4008 AC tables; SST39SF DS20005022F tables 6-4/6-5.
    MemoryTiming timing{};
    timing.grade = grade;
    timing.flash = flash;
    timing.access = ns(base);
    timing.ce = ns(base);
    timing.cycle = ns(base);
    timing.oe = ns(flash ? 35 : (base == 55 ? 30 : 35));
    timing.hold = ns(flash ? 0 : 10);
    timing.low_z = ns(flash ? 0 : 5);
    timing.ce_low_z = ns(flash ? 0 : 10);
    timing.write_low_z = ns(flash ? 0 : 5);
    timing.id_access = ns(flash ? 150 : 0);
    timing.high_z = ns(base == 55 ? 20 : 25);
    timing.write_z = ns(flash ? 0 : (base == 55 ? 20 : 25));
    timing.write_cycle = ns(flash ? 70 : base);
    timing.write_pulse = ns(flash ? 40 : (base == 55 ? 45 : 55));
    timing.write_high = ns(flash ? 30 : 0);
    timing.address_setup = 0;
    timing.address_valid = ns(flash ? 0 : (base == 55 ? 50 : 60));
    timing.address_hold = ns(flash ? 30 : 0);
    timing.data_setup = ns(flash ? 40 : (base == 55 ? 25 : 30));
    timing.data_hold = 0;
    timing.ce_write = ns(flash ? 0 : (base == 55 ? 50 : 60));
    timing.oe_setup = 0;
    timing.oe_hold = ns(flash ? 10 : 0);
    if (grade > 70) {
        Time* fields[]{&timing.access,
            &timing.ce,
            &timing.oe,
            &timing.hold,
            &timing.low_z,
            &timing.high_z,
            &timing.write_z,
            &timing.ce_low_z,
            &timing.write_low_z,
            &timing.id_access,
            &timing.cycle,
            &timing.write_cycle,
            &timing.write_pulse,
            &timing.write_high,
            &timing.address_setup,
            &timing.address_valid,
            &timing.address_hold,
            &timing.data_setup,
            &timing.data_hold,
            &timing.ce_write,
            &timing.oe_setup,
            &timing.oe_hold};
        for (auto field : fields) {
            *field = (*field * grade + 69) / 70;
        }
    }
    return timing;
}

std::map<std::string, Time> MemoryTiming::parameters() const {
    return {{"access", access},
        {"ce", ce},
        {"oe", oe},
        {"hold", hold},
        {"oe_low_z", low_z},
        {"ce_low_z", ce_low_z},
        {"write_low_z", write_low_z},
        {"id_access", id_access},
        {"high_z", high_z},
        {"write_z", write_z},
        {"cycle", cycle},
        {"write_cycle", write_cycle},
        {"write_pulse", write_pulse},
        {"write_high", write_high},
        {"address_setup", address_setup},
        {"address_valid", address_valid},
        {"address_hold", address_hold},
        {"data_setup", data_setup},
        {"data_hold", data_hold},
        {"ce_write", ce_write},
        {"oe_setup", oe_setup},
        {"oe_hold", oe_hold}};
}

std::string MemoryTiming::name() const {
    return std::string(flash ? "SST39SF" : "AS6C4008") + "-" + std::to_string(grade) +
           (synthetic() ? "-synthetic" : "-datasheet");
}

CpuTiming CpuTiming::make(bool cmos, unsigned grade) {
    if ((grade != 4 && grade != 6 && grade != 8 && grade != 10 && grade != 20) ||
        (!cmos && grade > 8)) {
        throw std::invalid_argument("CPU grades: NMOS 4/6/8, CMOS 4/6/8/10/20 MHz");
    }

    CpuTiming timing{};
    timing.cmos = cmos;
    timing.grade = grade;

    // Zilog PS017801-0602 AC characteristics. The values below are in
    // nanoseconds; ns() converts them to the scheduler's picosecond units.
    // NMOS and CMOS share these values except where the type is explicit.
    switch (grade) {
    case 4:
        timing.address = ns(110);
        timing.data = ns(150);
        timing.data_float = ns(90);
        timing.mreq = ns(85);
        timing.rd = ns(95);
        timing.rd_other = ns(85);
        timing.wr = ns(80);
        timing.wr_io = ns(65);
        timing.iorq = ns(75);
        timing.m1 = ns(100);
        timing.rfsh = ns(130);

        timing.period = ns(250);
        timing.high = ns(110);
        timing.low = ns(110);
        timing.data_setup = ns(35);
        timing.int_setup = ns(80);
        timing.nmi_pulse = ns(80);
        timing.reset_setup = ns(60);

        timing.rfsh_release = ns(120);
        timing.iorq_release = ns(85);
        timing.iorq_ack = ns(85);
        timing.data_setup_other = ns(50);
        break;

    case 6:
        timing.address = ns(90);
        timing.data = ns(130);
        timing.data_float = ns(80);
        timing.mreq = ns(70);
        timing.rd = ns(80);
        timing.rd_other = ns(70);
        timing.wr = ns(70);
        timing.wr_io = ns(60);
        timing.iorq = ns(65);
        timing.m1 = ns(80);
        timing.rfsh = ns(110);

        timing.period = ns(162);
        timing.high = ns(65);
        timing.low = ns(65);
        timing.data_setup = ns(30);
        timing.int_setup = ns(70);
        timing.nmi_pulse = ns(cmos ? 60 : 70);
        timing.reset_setup = ns(60);

        timing.rfsh_release = ns(100);
        timing.iorq_release = ns(70);
        timing.iorq_ack = ns(70);
        timing.data_setup_other = ns(40);
        break;

    case 8:
        timing.address = ns(80);
        timing.data = ns(115);
        timing.data_float = ns(70);
        timing.mreq = ns(60);
        timing.rd = ns(70);
        timing.rd_other = ns(60);
        timing.wr = ns(60);
        timing.wr_io = ns(cmos ? 60 : 55);
        timing.iorq = ns(55);
        timing.m1 = ns(70);
        timing.rfsh = ns(95);

        timing.period = ns(125);
        timing.high = ns(55);
        timing.low = ns(55);
        timing.data_setup = ns(30);
        timing.int_setup = ns(55);
        timing.nmi_pulse = ns(60);
        timing.reset_setup = ns(45);

        timing.rfsh_release = ns(85);
        timing.iorq_release = ns(60);
        timing.iorq_ack = ns(60);
        timing.data_setup_other = ns(30);
        break;

    case 10:
        timing.address = ns(65);
        timing.data = ns(110);
        timing.data_float = ns(65);
        timing.mreq = ns(55);
        timing.rd = ns(65);
        timing.rd_other = ns(55);
        timing.wr = ns(55);
        timing.wr_io = ns(50);
        timing.iorq = ns(50);
        timing.m1 = ns(65);
        timing.rfsh = ns(80);

        timing.period = ns(100);
        timing.high = ns(40);
        timing.low = ns(40);
        timing.data_setup = ns(25);
        timing.int_setup = ns(50);
        timing.nmi_pulse = ns(60);
        timing.reset_setup = ns(40);

        timing.rfsh_release = ns(80);
        timing.iorq_release = ns(55);
        timing.iorq_ack = ns(55);
        timing.data_setup_other = ns(25);
        break;

    case 20:
        timing.address = ns(57);
        timing.data = ns(75);
        timing.data_float = ns(40);
        timing.mreq = ns(40);
        timing.rd = ns(40);
        timing.rd_other = ns(40);
        timing.wr = ns(40);
        timing.wr_io = ns(40);
        timing.iorq = ns(40);
        timing.m1 = ns(45);
        timing.rfsh = ns(60);

        timing.period = ns(50);
        timing.high = ns(20);
        timing.low = ns(20);
        timing.data_setup = ns(12);
        timing.int_setup = ns(15);
        timing.nmi_pulse = ns(60);
        timing.reset_setup = ns(15);

        timing.rfsh_release = ns(60);
        timing.iorq_release = ns(40);
        timing.iorq_ack = ns(45);
        timing.data_setup_other = ns(12);
        break;
    }

    timing.max_period = cmos ? Never : ns(2000);
    timing.data_hold = 0;
    timing.int_hold = ns(cmos ? 10 : 0);
    timing.reset_hold = ns(cmos ? 10 : 0);

    return timing;
}

Time CpuTiming::output_delay(CpuPin pin, unsigned value, bool clock_high) const {
    // New raw pin value and CPU clock level immediately AFTER the launching edge.
    // PS017801-0602 figures 5-8. Numbers refer to the AC characteristics tables.
    switch (pin) {
    case CpuPin::Address:
        return address; // #6
    case CpuPin::Data:
        return value == CpuDataHighZ ? data_float : data; // #42 / #53
    case CpuPin::Rd:
        return !clock_high && !value ? rd : rd_other; // #13 memory, #24 I/O, #14/#23 release
    case CpuPin::Wr:
        return clock_high && !value ? wr_io : wr; // #34 I/O, #30/#32 otherwise
    case CpuPin::Mreq:
        return mreq; // #8/#9/#12
    case CpuPin::Iorq:
        // I/O asserts on CLK rise and releases on fall. INT ACK uses the opposite edges.
        if (value) {
            return clock_high ? iorq_ack : iorq_release; // #52 / #28
        }
        return clock_high ? iorq : iorq_ack; // #27 / #51
    case CpuPin::M1:
        return m1; // #19/#20
    case CpuPin::Rfsh:
        return value ? rfsh_release : rfsh; // #22 / #21
    }
    throw std::logic_error("Unknown CPU pin");
}

void CpuResetPulse::begin(Time now, Time last_clock_edge) {
    start = now;
    phase_offset = now - last_clock_edge;
    edges = 0;
}

void CpuResetPulse::clock_edge(Time now) {
    if (now > start && edges < 7) {
        ++edges;
        last_edge = now;
    }
}

unsigned CpuResetPulse::completed_cycles(Time now) const {
    // After an even number of transitions we are back in the starting phase.
    // If assertion fell inside that phase, its elapsed portion must also pass
    // in the last phase. Seven transitions always enclose three full periods.
    unsigned cycles = edges / 2;
    if (edges && edges % 2 == 0 && now - last_edge < phase_offset) {
        --cycles;
    }
    return cycles;
}

std::string CpuTiming::name() const {
    return std::string(cmos ? "Z84C00-" : "Z8400-") + std::to_string(grade);
}

void TimingMonitor::minimum(Time now,
    const std::string& device,
    const std::string& signal,
    Time actual,
    Time required,
    const char* unit) {
    if (armed && actual < required) {
        violation({now, device, signal, required, actual, false, unit});
    }
}

void TimingMonitor::maximum(
    Time now, const std::string& device, const std::string& signal, Time actual, Time required) {
    if (armed && actual > required) {
        violation({now, device, signal, required, actual, true});
    }
}

void TimingMonitor::violation(Event event) {
    ++total;
    auto& count = counts[event.device + "." + event.signal];
    ++count;
    if (examples.size() < 256 || count == 1) {
        examples.push_back(event);
    }
    if (count != 1 && !strict) {
        return;
    }
    const auto message =
        "Timing: " + event.device + "." + event.signal + " at " + std::to_string(event.time) +
        " ps: actual=" + std::to_string(event.actual) + " " + event.unit + ", " +
        (event.maximum ? "max=" : "min=") + std::to_string(event.required) + " " + event.unit;
    if (count == 1) {
        std::cerr << message << '\n';
    }
    if (strict) {
        throw TimingViolation(message);
    }
}

void TimingMonitor::report(const std::filesystem::path& path,
    const CpuTiming& cpu,
    const MemoryTiming& ram,
    const MemoryTiming& rom) const {
    if (path.empty()) {
        return;
    }
    if (path.has_parent_path()) {
        std::filesystem::create_directories(path.parent_path());
    }
    std::ofstream output(path);
    output << "{\n  \"profiles\": {\"cpu\": " << std::quoted(cpu.name())
           << ", \"sram\": " << std::quoted(ram.name())
           << ", \"flash\": " << std::quoted(rom.name()) << "},\n  \"memory_parameters_ps\": {";
    bool first_device = true;
    for (const auto* timing : {&ram, &rom}) {
        if (!first_device) {
            output << ',';
        }
        first_device = false;
        output << '\n' << std::quoted(timing->flash ? "flash" : "sram") << ": {";
        bool first_param = true;
        for (const auto& [name, value] : timing->parameters()) {
            if (!first_param) {
                output << ',';
            }
            first_param = false;
            output << std::quoted(name) << ':' << value;
        }
        output << '}';
    }
    output << "\n  },\n  \"total\": " << total << ",\n  \"counts\": {";
    bool first = true;
    for (const auto& [name, count] : counts) {
        if (!first) {
            output << ',';
        }
        first = false;
        output << '\n' << std::quoted(name) << ": " << count;
    }
    output << "\n  },\n  \"examples\": [";
    first = true;
    for (const auto& event : examples) {
        if (!first) {
            output << ',';
        }
        first = false;
        output << "\n    {\"time_ps\":" << event.time << ",\"device\":" << std::quoted(event.device)
               << ",\"signal\":" << std::quoted(event.signal) << ",\"required_" << event.unit
               << "\":" << event.required << ",\"actual_" << event.unit << "\":" << event.actual
               << ",\"bound\":\"" << (event.maximum ? "max" : "min") << "\"}";
    }
    output << "\n  ]\n}\n";
    if (!output) {
        throw std::runtime_error("Cannot write timing report: " + path.string());
    }
}
