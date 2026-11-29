#include "sdcard.h"

#include <stdexcept>
#include <algorithm>

uint16_t SdCard::crc16(const uint8_t* p, size_t n) {
    uint16_t c = 0;
    while (n--) {
        c ^= uint16_t(*p++) << 8;
        for (int i = 0; i < 8; ++i) {
            c = uint16_t((c << 1) ^ ((c & 0x8000) ? 0x1021 : 0));
        }
    }
    return c;
}

uint8_t SdCard::crc7(const uint8_t* p, size_t n) {
    uint8_t c = 0;
    while (n--) {
        auto b = *p++;
        for (int i = 0; i < 8; ++i) {
            c <<= 1;
            if ((b ^ c) & 0x80) {
                c ^= 9;
            }
            b <<= 1;
        }
    }
    return uint8_t((c << 1) | 1);
}

void SdCard::open(const std::filesystem::path& p, bool ro) {
    if (p.empty()) {
        return;
    }
    size = std::filesystem::file_size(p);
    if (size < 524288 || size % 524288 || size > uint64_t(32) * 1024 * 1024 * 1024) {
        throw std::runtime_error("SD image must be 512 KiB..32 GiB, a multiple of 512 KiB");
    }
    file.open(p, std::ios::binary | std::ios::in | (ro ? std::ios::openmode(0) : std::ios::out));
    if (!file) {
        throw std::runtime_error("Cannot open SD image: " + p.string());
    }
    readonly = ro;
    sectors = size / 512;
    high_capacity = size > uint64_t(2) * 1024 * 1024 * 1024;
    present = true;
}

void SdCard::deselect() {
    command.clear();
    output.clear();
    write_data.clear();
    waiting_token = false;
    read_multiple = write_multiple = false;
    rx = 0;
    tx = 0xff;
    bit = 0;
    miso = true;
}

void SdCard::update(Time now) {
    time = now;
    if (busy_until <= now) {
        busy_until = Never;
    }
}

void SdCard::pins(Time now, bool cs, bool clock, bool mosi_bit) {
    update(now);
    if (!present || cs) {
        if (!old_cs) {
            deselect();
        }
        miso = true;
        old_cs = cs;
        old_clock = clock;
        return;
    }
    if (old_cs) {
        bit = 0;
        rx = 0;
        tx = 0xff;
        miso = true;
    }
    if (clock && !old_clock) {
        rx = uint8_t((rx << 1) | mosi_bit);
        bit = (bit + 1) & 7;
        if (!bit) {
            receive(rx);
            rx = 0;
        }
    }
    if (!clock && old_clock) {
        if (!bit) {
            tx = next_byte();
        }
        miso = (tx >> (7 - bit)) & 1;
    }
    old_cs = false;
    old_clock = clock;
}

uint8_t SdCard::exchange(uint8_t b) {
    update(time + ns(1000));
    const auto out = next_byte();
    receive(b);
    return out;
}

uint8_t SdCard::next_byte() {
    if (output.empty() && read_multiple) {
        read_block();
    }
    if (output.empty()) {
        return busy_until != Never ? 0 : 0xff;
    }
    auto b = output.front();
    output.pop_front();
    return b;
}

void SdCard::receive(uint8_t b) {
    if (!present) {
        return;
    }
    if (busy_until != Never) {
        return;
    }
    if (!write_data.empty()) {
        write_data.push_back(b);
        if (write_data.size() == 515) {
            write_block();
            write_data.clear();
            waiting_token = write_multiple;
        }
        return;
    }
    if (waiting_token) {
        if (write_multiple && b == 0xfd) {
            waiting_token = write_multiple = false;
            output.push_back(0);
            output.push_back(0xff);
        } else if ((!write_multiple && b == 0xfe) || (write_multiple && b == 0xfc)) {
            write_data.push_back(b);
        }
        return;
    }
    if (command.empty()) {
        if ((b & 0xc0) == 0x40) {
            command.push_back(b);
        }
    } else {
        command.push_back(b);
        if (command.size() == 6) {
            execute();
            command.clear();
        }
    }
}

void SdCard::data_packet(const uint8_t* data, size_t count) {
    output.push_back(0xff);
    output.push_back(0xfe);
    output.insert(output.end(), data, data + count);
    const auto crc = crc16(data, count);
    output.push_back(uint8_t(crc >> 8));
    output.push_back(uint8_t(crc));
}

std::array<uint8_t, 16> SdCard::csd() const {
    std::array<uint8_t, 16> d{};
    d[1] = 0x0e;
    d[2] = 0;
    d[3] = 0x32;
    d[4] = 0x5b;
    d[5] = 0x59;
    d[10] = 0x7f;
    d[11] = 0x80;
    d[12] = 0x0a;
    d[13] = 0x40;
    if (high_capacity) {
        d[0] = 0x40;
        auto c = uint32_t(size / 524288 - 1);
        d[7] = uint8_t((c >> 16) & 0x3f);
        d[8] = uint8_t(c >> 8);
        d[9] = uint8_t(c);
    } else {
        unsigned length = size > uint64_t(1024) * 1024 * 1024 ? 10 : 9;
        unsigned mult = 0;
        uint64_t units = size >> length;
        while (units / (4u << mult) > 4096) {
            ++mult;
        }
        auto c = uint32_t(units / (4u << mult) - 1);
        d[5] = uint8_t((d[5] & 0xf0) | length);
        d[6] = uint8_t((c >> 10) & 3);
        d[7] = uint8_t(c >> 2);
        d[8] = uint8_t((c & 3) << 6);
        d[9] = uint8_t((mult >> 1) & 3);
        d[10] = uint8_t(((mult & 1) << 7) | 0x7f);
    }
    if (readonly) {
        d[14] |= 0x10;
    }
    d[15] = crc7(d.data(), 15);
    return d;
}

void SdCard::execute() {
    unsigned cmd = command[0] & 63;
    uint32_t arg = (uint32_t(command[1]) << 24) | (uint32_t(command[2]) << 16) |
                   (uint32_t(command[3]) << 8) | command[4];
    bool application = app;
    app = false;
    if (cmd == 12) {
        output.clear();
        read_multiple = false;
        output.push_back(0xff);
    }
    const uint8_t r1 = idle ? 1 : 0;
    if ((crc_enabled || cmd == 0 || cmd == 8) && crc7(command.data(), 5) != command[5]) {
        output.push_back(r1 | 8);
        return;
    }
    if (cmd == 0) {
        idle = true;
        crc_enabled = false;
        read_multiple = false;
        waiting_token = false;
        output.push_back(1);
        return;
    }
    if (cmd == 8) {
        output.push_back(r1);
        output.push_back(0);
        output.push_back(0);
        output.push_back(command[3] & 15);
        output.push_back(command[4]);
        return;
    }
    if (cmd == 55) {
        app = true;
        output.push_back(r1);
        return;
    }
    if ((application && cmd == 41) || cmd == 1) {
        idle = false;
        output.push_back(0);
        return;
    }
    if (cmd == 58) {
        output.push_back(r1);
        output.push_back(uint8_t((idle ? 0 : 0x80) | (high_capacity ? 0x40 : 0)));
        output.push_back(0xff);
        output.push_back(0x80);
        output.push_back(0);
        return;
    }
    if (cmd == 59) {
        crc_enabled = arg & 1;
        output.push_back(r1);
        return;
    }
    if (idle) {
        output.push_back(1);
        return;
    }
    if (application && cmd == 23) {
        output.push_back(0);
        return;
    }
    switch (cmd) {
    case 9: {
        output.push_back(0);
        auto d = csd();
        data_packet(d.data(), d.size());
        break;
    }
    case 10: {
        output.push_back(0);
        std::array<uint8_t, 16> d{
            0x03, 'S', 'I', 'S', 'I', 'Z', 'I', 'F', 0x10, 0, 0, 0, 1, 0x01, 0x61, 0};
        d[15] = crc7(d.data(), 15);
        data_packet(d.data(), d.size());
        break;
    }
    case 12:
        output.push_back(0);
        output.push_back(0);
        output.push_back(0xff);
        break;
    case 13:
        output.push_back(0);
        output.push_back(status);
        status = 0;
        break;
    case 16:
        output.push_back(arg == 512 ? 0 : 0x40);
        break;
    case 17:
    case 18:
    case 24:
    case 25:
        if ((!high_capacity && arg % 512) ||
            (high_capacity ? uint64_t(arg) : uint64_t(arg) / 512) >= sectors) {
            output.push_back(0x20);
            break;
        }
        sector = high_capacity ? arg : arg / 512;
        output.push_back(0);
        if (cmd == 17 || cmd == 18) {
            read_multiple = cmd == 18;
            read_block();
        } else {
            waiting_token = true;
            write_multiple = cmd == 25;
        }
        break;
    default:
        output.push_back(4);
        break;
    }
}

void SdCard::read_block() {
    if (sector >= sectors) {
        output.push_back(0x08);
        read_multiple = false;
        return;
    }
    std::array<uint8_t, 512> block{};
    file.clear();
    file.seekg(uint64_t(sector) * 512);
    file.read(reinterpret_cast<char*>(block.data()), 512);
    if (!file) {
        throw std::runtime_error("SD image read failed");
    }
    ++sector;
    ++reads;
    data_packet(block.data(), 512);
}

void SdCard::write_block() {
    uint8_t response = 0x05;
    if (crc_enabled &&
        crc16(write_data.data() + 1, 512) != uint16_t((write_data[513] << 8) | write_data[514])) {
        response = 0x0b;
    } else if (readonly || sector >= sectors) {
        response = 0x0d;
        status = readonly ? 0x20 : 0x80;
    } else {
        file.clear();
        file.seekp(uint64_t(sector) * 512);
        file.write(reinterpret_cast<const char*>(write_data.data() + 1), 512);
        file.flush();
        if (!file) {
            throw std::runtime_error("SD image write failed");
        }
        ++writes;
    }
    ++sector;
    output.push_back(response);
    busy_until = time + ns(10000);
}
