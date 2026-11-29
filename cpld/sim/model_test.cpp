#include "memory.h"
#include "peripherals.h"
#include "sdcard.h"
#include "audio.h"

#include <iostream>
#include <fstream>
#include <array>
#include <algorithm>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <winioctl.h>
#endif

static void require(bool ok, const char* message) {
    if (!ok) {
        throw std::runtime_error(message);
    }
}

static void cpu_timing_test() {
    // PS017801-0602 pp. 35-36 and 38-39. Each row is a transition at the
    // CPU pins. Columns are NMOS 4/6/8 followed by CMOS 4/6/8/10/20 MHz.
    struct Transition {
        CpuPin pin;
        unsigned value;
        bool clock_high;
        std::array<unsigned, 8> delay_ns;
    };

    const Transition transitions[] = {
        {CpuPin::Rd, 0, false, {95, 80, 70, 95, 80, 70, 65, 40}}, // Fetch or memory read
        {CpuPin::Rd, 0, true, {85, 70, 60, 85, 70, 60, 55, 40}},  // Port read
        {CpuPin::Rd, 1, true, {85, 70, 60, 85, 70, 60, 55, 40}},
        {CpuPin::Rd, 1, false, {85, 70, 60, 85, 70, 60, 55, 40}},
        {CpuPin::Wr, 0, false, {80, 70, 60, 80, 70, 60, 55, 40}}, // Memory write
        {CpuPin::Wr, 0, true, {65, 60, 55, 65, 60, 60, 50, 40}},  // Port write
        {CpuPin::Wr, 1, false, {80, 70, 60, 80, 70, 60, 55, 40}},
        {CpuPin::Iorq, 0, true, {75, 65, 55, 75, 65, 55, 50, 40}}, // I/O
        {CpuPin::Iorq, 1, false, {85, 70, 60, 85, 70, 60, 55, 40}},
        {CpuPin::Iorq, 0, false, {85, 70, 60, 85, 70, 60, 55, 45}}, // INT ACK
        {CpuPin::Iorq, 1, true, {85, 70, 60, 85, 70, 60, 55, 45}},
        {CpuPin::Data, 0xff, false, {150, 130, 115, 150, 130, 115, 110, 75}},
        {CpuPin::Data, CpuDataHighZ, true, {90, 80, 70, 90, 80, 70, 65, 40}},
        {CpuPin::Rfsh, 0, true, {130, 110, 95, 130, 110, 95, 80, 60}},
        {CpuPin::Rfsh, 1, true, {120, 100, 85, 120, 100, 85, 80, 60}},
    };
    const std::array<unsigned, 8> grades{4, 6, 8, 4, 6, 8, 10, 20};
    for (unsigned i = 0; i < grades.size(); ++i) {
        const bool cmos = i >= 3;
        const auto cpu = CpuTiming::make(cmos, grades[i]);
        for (const auto& edge : transitions) {
            if (cpu.output_delay(edge.pin, edge.value, edge.clock_high) != ns(edge.delay_ns[i])) {
                throw std::runtime_error(cpu.name() + " wrong delay for pin " +
                                         std::to_string(static_cast<unsigned>(edge.pin)) +
                                         " value " + std::to_string(edge.value) + " CLK " +
                                         std::to_string(edge.clock_high));
            }
        }
        require(cpu.reset_hold == ns(cmos ? 10 : 0), "RESET hold");
    }

    CpuResetPulse reset;
    // Assert partway through a slow clock phase. A long pause adds no edges.
    reset.begin(ns(45), ns(20));
    for (unsigned t : {120u, 220u, 320u, 420u, 520u}) {
        reset.clock_edge(ns(t));
    }
    require(reset.completed_cycles(ns(1600)) == 2, "RESET with stopped CLK");
    reset.clock_edge(ns(1620));
    require(reset.completed_cycles(ns(1645) - 1) == 2, "short RESET");
    require(reset.completed_cycles(ns(1645)) == 3, "three complete RESET periods");
    // Assert and release exactly on clock edges, after a different clock rate.
    reset.begin(ns(1700), ns(1700));
    for (unsigned t = 1700; t <= 1760; t += 10) {
        reset.clock_edge(ns(t));
    }
    require(reset.completed_cycles(ns(1760)) == 3, "edge-aligned RESET");
}

static void memory_test() {
    for (unsigned grade : {55u, 70u, 85u, 100u, 120u, 150u, 200u}) {
        for (bool is_flash : {false, true}) {
            TimingMonitor monitor;
            Memory m(MemoryTiming::make(is_flash, grade), monitor);
            require(m.timing.access == ns(grade), "access grade");
            require(m.timing.address_setup == 0, "synthetic zero setup changed");
            require(m.timing.synthetic() == (grade > 70), "profile kind");
            if (grade > 70) {
                for (auto [key, value] : MemoryTiming::make(is_flash, 70).parameters()) {
                    require(m.timing.parameters().at(key) == (value * grade + 69) / 70,
                        "synthetic parameter scaling/ceil");
                }
            }
            m.bytes[0] = 0x51;
            m.bytes[1] = 0xa7;
            m.update(0, 0, false, false, true, 0xff);
            m.update(ns(grade) - 1, 0, false, false, true, 0xff);
            require(!m.valid, "memory became valid too early");
            m.update(ns(grade), 0, false, false, true, 0xff);
            require(m.valid && m.driving && m.output == 0x51, "memory access boundary");
            Time at = ns(grade + 10);
            m.update(at, 1, false, false, true, 0xff);
            m.sampled(at, "intentional_early_sample");
            require(monitor.total == 1, "early sample report");
            m.update(at + ns(grade), 1, false, false, true, 0xff);
            require(m.output == 0xa7, "address access");
            at += ns(grade + 10);
            m.update(at, 1, true, true, true, 0xff);
            require(m.driving, "high-Z too early");
            m.update(at + m.timing.high_z, 1, true, true, true, 0xff);
            require(!m.driving, "high-Z deadline");
            // Isolate OE and CE access from address access, including the exact edge.
            at += ns(1000);
            m.update(at, 1, true, true, true, 0xff);
            at += ns(1000);
            m.update(at, 1, false, true, true, 0xff);
            at += ns(1000);
            m.update(at, 1, false, false, true, 0xff);
            m.update(at + m.timing.oe - 1, 1, false, false, true, 0xff);
            require(!m.valid, "OE access too early");
            m.update(at + m.timing.oe, 1, false, false, true, 0xff);
            require(m.valid, "OE access boundary");
            at += ns(1000);
            m.update(at, 1, true, false, true, 0xff);
            at += ns(1000);
            m.update(at, 1, false, false, true, 0xff);
            m.update(at + m.timing.ce - 1, 1, false, false, true, 0xff);
            require(!m.valid, "CE access too early");
            m.update(at + m.timing.ce, 1, false, false, true, 0xff);
            require(m.valid, "CE access boundary");

            for (bool too_short : {false, true}) {
                TimingMonitor check;
                Memory w(m.timing, check);
                w.update(0, 12, true, true, true, 0x51);
                w.update(ns(1000), 12, false, true, false, 0x51);
                Time end = ns(2000);
                w.update(
                    end - w.timing.data_setup + (too_short ? 1 : 0), 12, false, true, false, 0xa7);
                w.update(end, 12, false, true, true, 0xa7);
                require((check.counts[is_flash ? "flash.data_setup" : "sram.data_setup"] != 0) ==
                            too_short,
                    "write data setup boundary");
            }
        }
    }
    TimingMonitor mon;
    Memory ram(MemoryTiming::make(false, 55), mon);
    ram.update(0, 12, false, true, true, 0xab);
    ram.update(ns(100), 12, false, true, false, 0xab);
    require(ram.bytes[12] == 0, "SRAM wrote before trailing edge");
    ram.update(ns(145), 12, false, true, true, 0xab);
    require(ram.bytes[12] == 0xab && mon.total == 0, "valid SRAM write rejected");
    ram.update(ns(200), 13, false, true, false, 0x42);
    ram.update(ns(210), 13, false, true, true, 0x42);
    require(mon.total > 0, "short SRAM write not diagnosed");
    TimingMonitor strict;
    strict.strict = true;
    bool caught = false;
    try {
        strict.minimum(100, "test", "setup", 1, 2);
    } catch (const TimingViolation&) {
        caught = true;
    }
    require(caught && strict.total == 1, "strict timing monitor");
}

static void flash_test() {
    for (unsigned grade : {55u, 70u, 85u, 100u, 120u, 150u, 200u}) {
        TimingMonitor monitor;
        Memory m(MemoryTiming::make(true, grade), monitor);
        Time time = ns(1000);
        const auto write = [&](uint32_t a, uint8_t d) {
            time += ns(1000);
            m.update(time, a, false, true, true, d);
            time += ns(200);
            m.update(time, a, false, true, false, d);
            time += ns(500);
            m.update(time, a, false, true, true, d);
        };
        const auto unlock = [&]() {
            write(0x5555, 0xaa);
            write(0x2aaa, 0x55);
        };
        unlock();
        write(0x5555, 0x90);
        time += ns(1000);
        m.update(time, 0, false, false, true, 0xff);
        time += ns(1000);
        m.update(time, 0, false, false, true, 0xff);
        require(m.output == 0xbf, "SST manufacturer ID");
        time += ns(1000);
        m.update(time, 0x4001, false, false, true, 0xff);
        time += ns(1000);
        m.update(time, 0x4001, false, false, true, 0xff);
        require(m.output == 0xb7, "SST device ID");
        write(0x5555, 0xf0);
        unlock();
        write(0x5555, 0xa0);
        write(0x8234, 0x5a);
        require(m.busy_until - time == ns(20000), "grade changed internal program time");
        require(m.bytes[0x8234] == 0xff, "program completed before busy elapsed");
        time += ns(1000);
        m.update(time, 0x8234, false, false, true, 0xff);
        time += ns(1000);
        m.update(time, 0x8234, false, false, true, 0xff);
        uint8_t busy1 = m.output;
        time += ns(1000);
        m.update(time, 0x8234, false, true, true, 0xff);
        time += ns(1000);
        m.update(time, 0x8234, false, false, true, 0xff);
        time += ns(1000);
        m.update(time, 0x8234, false, false, true, 0xff);
        require(((busy1 ^ m.output) & 0x40) && (m.output & 0x80), "DQ6 toggle / DQ7 data polling");
        time = m.busy_until;
        m.update(time, 0, true, true, true, 0xff);
        require(m.bytes[0x8234] == 0x5a, "flash program");
        unlock();
        write(0x5555, 0x80);
        unlock();
        write(0x8234, 0x30);
        require(m.busy_until - time == ns(25000000), "grade changed internal erase time");
        time = m.busy_until;
        m.update(time, 0, true, true, true, 0xff);
        require(m.bytes[0x8234] == 0xff, "sector erase");
        require(monitor.total == 0, "valid flash sequence timing");
        m.source_hash = 123;
        m.save_state("out/tests/model.flash");
        Memory other(m.timing, monitor);
        other.source_hash = 123;
        other.load_state("out/tests/model.flash");
        require(other.bytes == m.bytes, "flash persistence");
        bool caught = false;
        other.source_hash = 124;
        try {
            other.load_state("out/tests/model.flash");
        } catch (const std::runtime_error&) {
            caught = true;
        }
        require(caught, "flash source mismatch accepted");
    }
}

static void write_boundaries() {
    for (unsigned grade : {55u, 70u, 85u, 100u, 120u, 150u, 200u}) {
        for (bool flash : {false, true}) {
            const auto t = MemoryTiming::make(flash, grade);
            const std::string device = flash ? "flash." : "sram.";
            for (bool early : {false, true}) {
                const Time delta = early ? 1 : 0;
                const Time begin = ns(1000);
                const Time end = ns(2000);
                const auto checked = [&](const char* rule, const auto& exercise) {
                    TimingMonitor monitor;
                    Memory m(t, monitor);
                    m.update(0, 12, false, true, true, 0xa7);
                    exercise(m);
                    require(bool(monitor.counts[device + rule]) == early, rule);
                };
                checked("write_pulse", [&](Memory& m) {
                    m.update(begin, 12, false, true, false, 0xa7);
                    m.update(begin + t.write_pulse - delta, 12, false, true, true, 0xa7);
                });
                checked("write_cycle", [&](Memory& m) {
                    m.update(begin, 12, false, true, false, 0xa7);
                    m.update(begin + t.write_pulse, 12, false, true, true, 0xa7);
                    m.update(begin + t.write_cycle - delta, 12, false, true, false, 0xa7);
                });
                if (!flash) {
                    checked("address_valid", [&](Memory& m) {
                        m.update(begin, 12, false, true, false, 0xa7);
                        m.update(end - t.address_valid + delta, 13, false, true, false, 0xa7);
                        m.update(end, 13, false, true, true, 0xa7);
                    });
                    checked("ce_write", [&](Memory& m) {
                        m.update(begin, 12, true, true, false, 0xa7);
                        m.update(end - t.ce_write + delta, 12, false, true, false, 0xa7);
                        m.update(end, 12, false, true, true, 0xa7);
                    });
                } else {
                    checked("address_hold", [&](Memory& m) {
                        m.update(begin, 12, false, true, false, 0xa7);
                        m.update(begin + t.address_hold - delta, 13, false, true, false, 0xa7);
                        m.update(end, 13, false, true, true, 0xa7);
                    });
                    checked("oe_hold", [&](Memory& m) {
                        m.update(begin, 12, false, true, false, 0xa7);
                        m.update(end, 12, false, true, true, 0xa7);
                        m.update(end + t.oe_hold - delta, 12, false, false, true, 0xa7);
                    });
                    checked("write_high", [&](Memory& m) {
                        m.update(begin, 12, false, true, false, 0xa7);
                        m.update(end, 12, false, true, true, 0xa7);
                        m.update(end + t.write_high - delta, 12, false, true, false, 0xa7);
                    });
                    TimingMonitor monitor;
                    Memory m(t, monitor);
                    m.update(0, 12, false, true, true, 0xa7);
                    m.update(begin, 12, false, true, false, 0xa7);
                    m.update(end, 12, false, false, true, 0xa7);
                    require(
                        monitor.counts[device + "oe_hold"] == 1, "coincident OE/write end hold");
                }
            }
        }
    }
}

static uint8_t command(SdCard& sd, unsigned cmd, uint32_t arg = 0) {
    std::array<uint8_t, 6> bytes{uint8_t(0x40 | cmd),
        uint8_t(arg >> 24),
        uint8_t(arg >> 16),
        uint8_t(arg >> 8),
        uint8_t(arg),
        0};
    bytes[5] = SdCard::crc7(bytes.data(), 5);
    for (auto b : bytes) {
        sd.exchange(b);
    }
    for (int i = 0; i < 32; ++i) {
        auto r = sd.exchange(0xff);
        if (r != 0xff) {
            return r;
        }
    }
    throw std::runtime_error("SD no response");
}

static void sd_init(SdCard& sd) {
    require(command(sd, 0) == 1, "CMD0");
    require(command(sd, 8, 0x1aa) == 1, "CMD8");
    require(sd.exchange(0xff) == 0 && sd.exchange(0xff) == 0 && sd.exchange(0xff) == 1 &&
                sd.exchange(0xff) == 0xaa,
        "R7");
    require(command(sd, 55) == 1, "CMD55");
    require(command(sd, 41, 0x40000000) == 0, "ACMD41");
}

static void sd_test() {
    const char* path = "out/tests/model.img";
    {
        std::ofstream f(path, std::ios::binary);
        f.seekp(16 * 1024 * 1024 - 1);
        f.put(0);
    }
    std::array<uint8_t, 512> data{};
    for (unsigned i = 0; i < data.size(); ++i) {
        data[i] = uint8_t(i ^ 0x5a);
    }
    for (bool ro : {false, true}) {
        SdCard sd;
        sd.open(path, ro);
        sd_init(sd);
        require(command(sd, 24, 512) == 0, "CMD24");
        sd.exchange(0xfe);
        for (auto b : data) {
            sd.exchange(b);
        }
        sd.exchange(0xff);
        sd.exchange(0xff);
        require((sd.exchange(0xff) & 31) == (ro ? 13 : 5), "write response / read-only");
        while (sd.exchange(0xff) != 0xff) {
        }
        require(sd.writes == (ro ? 0u : 1u), "SD write count");
        require(command(sd, 17, 512) == 0, "CMD17");
        uint8_t token = 0xff;
        for (unsigned i = 0; i < 16 && token == 0xff; ++i) {
            token = sd.exchange(0xff);
        }
        require(token == 0xfe, "read token");
        for (auto b : data) {
            require(sd.exchange(0xff) == b, "persistent sector data");
        }
        auto crc = uint16_t(sd.exchange(0xff)) << 8;
        crc |= sd.exchange(0xff);
        require(crc == SdCard::crc16(data.data(), data.size()), "read CRC16");
        require(command(sd, 17, 16 * 1024 * 1024) == 0x20, "out-of-range SD read");
        require(command(sd, 63) == 4, "illegal SD command");
        require(command(sd, 59, 1) == 0, "enable CRC");
        for (uint8_t b :
            {uint8_t(0x50), uint8_t(0), uint8_t(0), uint8_t(2), uint8_t(0), uint8_t(0)}) {
            sd.exchange(b);
        }
        require(sd.exchange(0xff) == 8, "command CRC error");
    }
    SdCard pins;
    pins.open(path, true);
    pins.pins(false, false, true);
    const auto byte = [&](uint8_t b) {
        uint8_t result = 0;
        for (int i = 7; i >= 0; --i) {
            pins.pins(false, false, (b >> i) & 1);
            result = uint8_t((result << 1) | pins.miso);
            pins.pins(false, true, (b >> i) & 1);
            pins.pins(false, false, (b >> i) & 1);
        }
        return result;
    };
    for (uint8_t b :
        {uint8_t(0x40), uint8_t(0), uint8_t(0), uint8_t(0), uint8_t(0), uint8_t(0x95)}) {
        byte(b);
    }
    require(byte(0xff) == 1, "pin-level SPI CMD0");
    pins.pins(true, false, true);
    require(pins.miso, "deselected MISO pull-up");
    SdCard multi;
    multi.open(path, false);
    sd_init(multi);
    require(command(multi, 25, 1024) == 0, "CMD25");
    for (unsigned block = 0; block < 2; ++block) {
        multi.exchange(0xfc);
        for (unsigned i = 0; i < 512; ++i) {
            multi.exchange(uint8_t(i + block));
        }
        multi.exchange(0xff);
        multi.exchange(0xff);
        require(multi.exchange(0xff) == 5, "multi write response");
        while (multi.exchange(0xff) != 0xff) {
        }
    }
    multi.exchange(0xfd);
    while (multi.exchange(0xff) != 0xff) {
    }
    require(command(multi, 18, 1024) == 0, "CMD18");
    for (unsigned block = 0; block < 2; ++block) {
        uint8_t token;
        do {
            token = multi.exchange(0xff);
        } while (token == 0xff);
        require(token == 0xfe, "multi read token");
        for (unsigned i = 0; i < 512; ++i) {
            require(multi.exchange(0xff) == uint8_t(i + block), "multi read payload");
        }
        multi.exchange(0xff);
        multi.exchange(0xff);
    }
    require(command(multi, 12) == 0, "CMD12");
    while (multi.exchange(0xff) != 0xff) {
    }
    require(command(multi, 59, 1) == 0 && command(multi, 24, 2048) == 0, "CRC write setup");
    multi.exchange(0xfe);
    for (unsigned i = 0; i < 512; ++i) {
        multi.exchange(0x5a);
    }
    multi.exchange(0);
    multi.exchange(0);
    require(multi.exchange(0xff) == 0x0b, "write CRC rejection");
}

static void peripheral_test() {
    Ps2Keyboard ps2;
    ps2.enqueue({0xe0, 0xf0, 0x75});
    std::vector<uint16_t> frames;
    unsigned bit = 0;
    uint16_t packet = 0;
    for (unsigned event = 0; event < 100 && ps2.next_event() != Never; ++event) {
        bool old = ps2.clock;
        ps2.update(ps2.next_event());
        if (old && !ps2.clock) {
            packet |= unsigned(ps2.data) << bit;
            if (++bit == 11) {
                frames.push_back(packet);
                bit = packet = 0;
            }
        }
    }
    require(frames.size() == 3, "PS/2 packet count");
    for (unsigned i = 0; i < 3; ++i) {
        auto p = frames[i];
        require(!(p & 1) && (p & 1024), "PS/2 framing");
        unsigned count = 0;
        for (unsigned b = 1; b < 10; ++b) {
            count += (p >> b) & 1;
        }
        require((count & 1) == 1, "PS/2 odd parity");
    }
    require(((frames[2] >> 1) & 255) == 0x75, "PS/2 Set 2 payload");
    SegaPort pad;
    pad.buttons = J_UP | J_A | J_B | J_C | J_X | J_Y | J_Z | J_START | J_MODE;
    Time t = 0;
    for (unsigned i = 0; i < 3; ++i) {
        t += ns(10000);
        pad.update(t, true, false, true);
        t += ns(10000);
        if (i != 2) {
            pad.update(t, false, false, true);
        }
    }
    require((pad.parallel(t, true) & 0xe4) == 0, "Sega extended buttons");
    pad.update(t + ns(2000000), true, false, true);
    require((pad.parallel(t + ns(2000000), true) & 0x15) == 0, "Sega timeout / ordinary buttons");
    Audio audio(false, "out/tests/model.wav");
    for (unsigned tick = 0; tick < 280000; ++tick) {
        audio.tick((tick / 14000) & 1 ? 256 : 0, 0);
    }
    audio.finish();
    require(audio.samples == 480, "audio rational sample count");
    require(std::filesystem::file_size("out/tests/model.wav") == 44 + 480 * 4, "WAV size");
}

static void sdhc_test() {
    const std::filesystem::path path = "out/tests/sdhc.img";
#ifdef _WIN32
    HANDLE h = CreateFileW(
        path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    require(h != INVALID_HANDLE_VALUE, "create SDHC image");
    DWORD returned = 0;
    const bool sparse =
        DeviceIoControl(h, FSCTL_SET_SPARSE, nullptr, 0, nullptr, 0, &returned, nullptr);
    CloseHandle(h);
    require(sparse, "mark SDHC test image sparse");
#endif
    {
        std::ofstream f(path, std::ios::binary);
        f.seekp(uint64_t(4) * 1024 * 1024 * 1024 - 1);
        f.put(0);
        require(bool(f), "size sparse SDHC image");
    }
    SdCard sd;
    sd.open(path, false);
    sd_init(sd);
    require(command(sd, 58) == 0 && sd.exchange(0xff) == 0xc0, "SDHC OCR CCS");
    sd.exchange(0xff);
    sd.exchange(0xff);
    sd.exchange(0xff);
    require(command(sd, 9) == 0, "SDHC CSD");
    while (sd.exchange(0xff) != 0xfe) {
    }
    require(sd.exchange(0xff) == 0x40, "SDHC CSD v2");
    for (int i = 0; i < 17; ++i) {
        sd.exchange(0xff);
    }
    require(command(sd, 24, 1) == 0, "SDHC block addressed write");
    sd.exchange(0xfe);
    for (unsigned i = 0; i < 512; ++i) {
        sd.exchange(uint8_t(i ^ 0x37));
    }
    sd.exchange(0xff);
    sd.exchange(0xff);
    require(sd.exchange(0xff) == 5, "SDHC write response");
    while (sd.exchange(0xff) != 0xff) {
    }
    require(command(sd, 17, 1) == 0, "SDHC block addressed read");
    while (sd.exchange(0xff) != 0xfe) {
    }
    for (unsigned i = 0; i < 512; ++i) {
        require(sd.exchange(0xff) == uint8_t(i ^ 0x37), "SDHC sector data");
    }
}

int main() {
    try {
        std::filesystem::create_directories("out/tests");
        cpu_timing_test();
        memory_test();
        write_boundaries();
        flash_test();
        sd_test();
        sdhc_test();
        peripheral_test();
        std::cout
            << "PASS: CPU pin delays/reset, memory timing/boundaries, flash/persistence, SD/SPI/CRC/read-only, PS2, Sega, audio\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "FAIL: " << e.what() << '\n';
        return 1;
    }
}
