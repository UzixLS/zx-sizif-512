#include "memory.h"

#include <algorithm>
#include <fstream>
#include <iterator>
#include <cstring>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

Memory::Memory(MemoryTiming t, TimingMonitor& m, size_t size)
    : timing(t),
      bytes(size, t.flash ? 0xff : 0),
      physical_size(size),
      monitor(m),
      device(t.flash ? "flash" : "sram") {
}

Time Memory::next_event() const {
    return std::min({output_at, release_at, enable_at, busy_until});
}

void Memory::sampled(Time now, const char* signal) {
    if (!driving || !valid) {
        Time start = addr_changed;
        Time required = timing.access;
        if (ce_changed + timing.ce > start + required) {
            start = ce_changed;
            required = timing.ce;
        }
        if (oe_changed + timing.oe > start + required) {
            start = oe_changed;
            required = timing.oe;
        }
        if (id_ready > start + required) {
            start = id_ready - timing.id_access;
            required = timing.id_access;
        }
        monitor.minimum(now, device, signal, reading ? now - start : 0, required);
    }
}

uint8_t Memory::read_byte(uint32_t a) {
    const auto mask = physical_size - 1;
    a = (physical_size & mask) == 0 ? a & mask : a % physical_size;
    if (busy_until != Never) {
        toggle = !toggle;
        return uint8_t((bytes[a] & 0x3f) | (toggle ? 0x40 : 0) |
                       (operation == 1 ? ((~pending_data) & 0x80) : 0));
    }
    if (id_mode) {
        // SST's ID register window repeats; Magic reads device ID at 0x4001
        // because its JEDEC address adapter connects CPU A0 to Flash A14.
        if ((a & 0xff) == 0) {
            return 0xbf;
        }
        if ((a & 0xff) == 1) {
            return physical_size == 131072 ? 0xb5 : physical_size == 262144 ? 0xb6 : 0xb7;
        }
        return 0xff;
    }
    return bytes[a];
}

void Memory::finish_operation() {
    if (operation == 1) {
        bytes[pending_address] &= pending_data;
    } else if (operation == 2) {
        std::fill(bytes.begin() + (pending_address & ~4095u),
            bytes.begin() + (pending_address & ~4095u) + 4096,
            0xff);
    } else if (operation == 3) {
        std::fill(bytes.begin(), bytes.end(), 0xff);
    }
    busy_until = Never;
    operation = 0;
    dirty = true;
}

void Memory::write_byte(Time now, uint32_t a, uint8_t value) {
    const auto mask = physical_size - 1;
    a = (physical_size & mask) == 0 ? a & mask : a % physical_size;
    if (!timing.flash) {
        bytes[a] = value;
        return;
    }
    if (busy_until != Never) {
        return;
    }
    if (sequence == 3) {
        pending_address = a;
        pending_data = value;
        operation = 1;
        toggle = false;
        busy_until = now + ns(20000);
        sequence = 0;
        return;
    }
    if (value == 0xf0) {
        id_mode = false;
        id_ready = now + timing.id_access;
        sequence = 0;
        return;
    }
    const auto low = a & 0x7fff;
    switch (sequence) {
    case 0:
        sequence = (low == 0x5555 && value == 0xaa) ? 1 : 0;
        break;
    case 1:
        sequence = (low == 0x2aaa && value == 0x55) ? 2 : 0;
        break;
    case 2:
        sequence = 0;
        if (low != 0x5555) {
            break;
        }
        if (value == 0x90) {
            id_mode = true;
            id_ready = now + timing.id_access;
        } else if (value == 0xa0) {
            sequence = 3;
        } else if (value == 0x80) {
            sequence = 4;
        }
        break;
    case 4:
        sequence = (low == 0x5555 && value == 0xaa) ? 5 : 0;
        break;
    case 5:
        sequence = (low == 0x2aaa && value == 0x55) ? 6 : 0;
        break;
    case 6:
        if (value == 0x30 || (low == 0x5555 && value == 0x10)) {
            pending_address = a;
            operation = value == 0x30 ? 2 : 3;
            toggle = false;
            busy_until = now + ns(operation == 2 ? 25000000 : 100000000);
        }
        sequence = 0;
        break;
    default:
        sequence = 0;
        break;
    }
}

void Memory::update(Time now, uint32_t a, bool ce, bool oe, bool we, uint8_t d) {
    const auto mask = physical_size - 1;
    a = (physical_size & mask) == 0 ? a & mask : a % physical_size;

    // Unchanged pins still need processing exactly at an output/busy deadline.
    if (initialized && a == address && ce == ce_n && oe == oe_n && we == we_n && d == data &&
        next_event() > now) {
        return;
    }

    // Apply deadlines from the preceding bus state before processing new edges.
    bool finished = busy_until <= now;
    if (finished) {
        finish_operation();
    }
    if (output_at <= now) {
        output = pending_output;
        valid = true;
        driving = true;
        output_at = Never;
    }
    if (enable_at <= now) {
        driving = true;
        enable_at = Never;
    }
    if (release_at <= now) {
        driving = false;
        valid = false;
        release_at = Never;
    }

    // Retain the previous setup timestamps for a write ending on this edge.
    const Time old_addr_changed = addr_changed;
    const Time old_ce_changed = ce_changed;
    const Time old_data_changed = data_changed;
    const bool address_change = !initialized || a != address;
    const bool data_change = !initialized || d != data;
    if (address_change) {
        if (initialized && now < addr_hold_until) {
            monitor.minimum(now,
                device,
                "address_hold",
                timing.address_hold - (addr_hold_until - now),
                timing.address_hold);
        }
        addr_changed = now;
    }
    if (data_change) {
        if (initialized && now < data_hold_until) {
            monitor.minimum(now,
                device,
                "data_hold",
                timing.data_hold - (data_hold_until - now),
                timing.data_hold);
        }
        data_changed = now;
    }
    if (ce != ce_n || !initialized) {
        ce_changed = now;
    }
    if (oe != oe_n || !initialized) {
        if (initialized && now < oe_hold_until) {
            monitor.minimum(
                now, device, "oe_hold", timing.oe_hold - (oe_hold_until - now), timing.oe_hold);
        }
        oe_changed = now;
    }

    const bool write = !ce && !we && (!timing.flash || oe);
    const bool read = !ce && !oe && we;
    if (writing && !write) {
        monitor.minimum(now, device, "write_pulse", now - write_started, timing.write_pulse);
        // At coincident WE/address/data edges, sample the values held immediately
        // before the edge. Zero hold time explicitly permits changing them here.
        monitor.minimum(now, device, "data_setup", now - old_data_changed, timing.data_setup);
        monitor.minimum(now, device, "address_valid", now - old_addr_changed, timing.address_valid);
        monitor.minimum(now, device, "ce_write", now - old_ce_changed, timing.ce_write);
        data_hold_until = now + timing.data_hold;
        oe_hold_until = now + timing.oe_hold;
        if (oe != oe_n) {
            monitor.minimum(now, device, "oe_hold", 0, timing.oe_hold);
        }
        if (!timing.flash) {
            addr_hold_until = now + timing.address_hold;
        }
        // Flash latches address at the beginning, SRAM at the end of write.
        write_byte(now, timing.flash ? write_address : address, data);
        write_ended = now;
    }

    if (write && !writing) {
        if (write_ended) {
            monitor.minimum(now, device, "write_high", now - write_ended, timing.write_high);
        }
        if (write_started) {
            monitor.minimum(now, device, "write_cycle", now - write_started, timing.write_cycle);
        }
        monitor.minimum(now, device, "address_setup", now - addr_changed, timing.address_setup);
        if (timing.flash) {
            monitor.minimum(now, device, "oe_setup", oe ? now - oe_changed : 0, timing.oe_setup);
        }
        write_started = now;
        write_address = a;
        if (timing.flash) {
            addr_hold_until = now + timing.address_hold;
        }
    }

    // Reads schedule data and bus ownership independently.
    if (read && (!reading || address_change || finished)) {
        if (address_change && initialized && reading) {
            monitor.minimum(now, device, "read_cycle", now - old_addr_changed, timing.cycle);
        }
        output_at = std::max({now,
            id_ready,
            addr_changed + timing.access,
            ce_changed + timing.ce,
            oe_changed + timing.oe});
        pending_output = read_byte(a);
        valid = false;
        release_at = Never;
        if (!driving) {
            enable_at = std::max({now,
                ce_changed + timing.ce_low_z,
                oe_changed + timing.low_z,
                write_ended ? write_ended + timing.write_low_z : Time(0)});
        }
    } else if (!read && reading) {
        output_at = enable_at = Never;
        release_at = now + (write ? timing.write_z : timing.high_z);
        valid = false;
    }

    address = a;
    data = d;
    ce_n = ce;
    oe_n = oe;
    we_n = we;
    reading = read;
    writing = write;
    initialized = true;

    // Zero-delay release/enable must take effect in this settle iteration.
    if (enable_at <= now) {
        driving = true;
        enable_at = Never;
    }
    if (release_at <= now) {
        driving = false;
        valid = false;
        release_at = Never;
    }
    if (output_at <= now) {
        output = pending_output;
        valid = true;
        driving = true;
        output_at = Never;
    }
}

void Memory::load(const std::filesystem::path& p) {
    std::ifstream f(p, std::ios::binary);
    if (!f) {
        throw std::runtime_error("Cannot open ROM: " + p.string());
    }
    std::vector<uint8_t> raw((std::istreambuf_iterator<char>(f)), {});
    if (raw.size() != 131072 && raw.size() != 262144 && raw.size() != 524288) {
        throw std::runtime_error("ROM must be 128, 256 or 512 KiB");
    }
    physical_size = raw.size();
    bytes = std::move(raw);
    source_hash = 14695981039346656037ULL;
    for (auto b : bytes) {
        source_hash ^= b;
        source_hash *= 1099511628211ULL;
    }
}

void Memory::load_state(const std::filesystem::path& p) {
    if (p.empty() || !std::filesystem::exists(p)) {
        return;
    }
    std::ifstream f(p, std::ios::binary);
    char magic[8]{};
    uint64_t hash = 0;
    uint64_t size = 0;
    f.read(magic, 8);
    f.read(reinterpret_cast<char*>(&hash), 8);
    f.read(reinterpret_cast<char*>(&size), 8);
    if (std::memcmp(magic, "SIZFLASH", 8) || hash != source_hash || size != physical_size) {
        throw std::runtime_error("Flash state does not match ROM: " + p.string());
    }
    std::vector<uint8_t> saved(physical_size);
    f.read(reinterpret_cast<char*>(saved.data()), saved.size());
    if (!f || f.peek() != std::char_traits<char>::eof()) {
        throw std::runtime_error("Invalid flash state: " + p.string());
    }
    bytes.swap(saved);
}

void Memory::save_state(const std::filesystem::path& p) {
    if (p.empty() || !dirty) {
        return;
    }
    if (p.has_parent_path()) {
        std::filesystem::create_directories(p.parent_path());
    }
    auto temp = p;
    temp += ".tmp";
    {
        std::ofstream f(temp, std::ios::binary | std::ios::trunc);
        uint64_t size = physical_size;
        f.write("SIZFLASH", 8);
        f.write(reinterpret_cast<const char*>(&source_hash), 8);
        f.write(reinterpret_cast<const char*>(&size), 8);
        f.write(reinterpret_cast<const char*>(bytes.data()), bytes.size());
        f.flush();
        if (!f) {
            throw std::runtime_error("Cannot save flash state: " + p.string());
        }
    }
#ifdef _WIN32
    if (!MoveFileExW(temp.c_str(), p.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        throw std::runtime_error("Cannot replace flash state: " + p.string());
    }
#else
    std::filesystem::rename(temp, p);
#endif
    dirty = false;
}
