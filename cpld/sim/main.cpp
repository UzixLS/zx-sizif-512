#include "machine.h"
#include "frontend.h"

#include <algorithm>
#include <chrono>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <thread>

namespace fs = std::filesystem;

static uint64_t number(const std::string& text) {
    if (text.empty() || text[0] == '-') {
        throw std::invalid_argument("Invalid number: " + text);
    }

    size_t end = 0;
    auto n = std::stoull(text, &end);
    if (end != text.size()) {
        throw std::invalid_argument("Invalid number: " + text);
    }
    return n;
}

static void usage() {
    std::cout
        << "Sizif-512 simulator\n"
           "  --rom FILE                 128/256/512 KiB ROM (default: repository ROM)\n"
           "  --rom-set normal|diag|zxdiag\n"
           "  --headless --frames N --unlimited --scale 1..6 --test-pattern\n"
           "  --keyboard matrix|ps2       default matrix\n"
           "  --joystick off|sega6        default sega6 on NumPad\n"
           "  --keys FILE                 frame KEY down|up, including MAGIC and JOY_*\n"
           "  --cpu-type nmos|cmos        default cmos (OUT (C),0 matches selected type)\n"
           "  --cpu-grade 4|6|8|10|20     maximum rated MHz, default 20; NMOS <=8\n"
           "  --sram-grade NS             55/70/85/100/120/150/200, default 55\n"
           "  --flash-grade NS            same choices, default 70\n"
           "      85..200 are synthetic   timing stress profiles; 55/70 are datasheet profiles\n"
           "  --timing-check warn|error   default warn; delays remain active in both modes\n"
           "  --timing-report FILE.json   profiles, counts and bounded example violations\n"
           "  --sd-image FILE.img --sd-readonly\n"
           "  --flash-state FILE --no-flash-state\n"
           "  --mute --audio-wav FILE.wav (48 kHz stereo; no AY)\n"
           "  --screenshot FILE.ppm --dump-ram FILE.ram\n"
#if VM_TRACE
           "  --trace FILE.vcd --trace-start N --trace-frames N\n"
#else
           "  VCD recording requires the diagnostic build: make build-vcd\n"
#endif
           "Ctrl+F2 reset; F3/Pause pause; Ctrl+F10 quit; F11 fullscreen.\n"
           "F5 Magic; in PS/2 mode F1/F2/F5/F10/F12 reach the real keyboard RTL.\n";
}

static fs::path simulator_root(const fs::path& executable) {
    // Release and VCD binaries live in separate directories, but share ROM
    // discovery and persistent Flash state in the simulator's out directory.
    auto directory = fs::absolute(executable).lexically_normal().parent_path();
    while (!directory.empty()) {
        if (directory.filename() == "obj_dir") {
            return directory.parent_path();
        }
        const auto parent = directory.parent_path();
        if (parent == directory) {
            break;
        }
        directory = parent;
    }
    return fs::absolute(executable).parent_path().parent_path();
}

static Options arguments(int argc, char** argv) {
    Options o;
    bool grade_given = false;
    const auto sim_root = simulator_root(argv[0]);
    o.state_root = sim_root / "out/flash";

    const auto choice = [](const std::string& value, const std::vector<std::string>& values) {
        auto it = std::find(values.begin(), values.end(), value);
        if (it == values.end()) {
            throw std::invalid_argument("Invalid option value: " + value);
        }
        return unsigned(it - values.begin());
    };

    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
#if !VM_TRACE
        if (a == "--trace" || a == "--trace-start" || a == "--trace-frames") {
            throw std::invalid_argument(a + " requires the VCD build: make build-vcd");
        }
#endif
        const auto value = [&]() {
            if (++i == argc) {
                throw std::invalid_argument("Missing value for " + a);
            }
            return std::string(argv[i]);
        };
        if (a == "--rom") {
            o.rom = value();
        } else if (a == "--rom-set") {
            o.rom_set = choice(value(), {"normal", "diag", "zxdiag"});
        } else if (a == "--headless") {
            o.headless = true;
        } else if (a == "--unlimited") {
            o.unlimited = true;
        } else if (a == "--test-pattern") {
            o.pattern = true;
        } else if (a == "--frames") {
            o.frames = number(value());
        } else if (a == "--scale") {
            auto n = number(value());
            if (n < 1 || n > 6) {
                throw std::invalid_argument("Scale must be 1..6");
            }
            o.scale = unsigned(n);
        } else if (a == "--keys") {
            o.keys = value();
        } else if (a == "--keyboard") {
            o.ps2 = choice(value(), {"matrix", "ps2"});
        } else if (a == "--joystick") {
            o.joystick = choice(value(), {"off", "sega6"});
        } else if (a == "--cpu-type") {
            o.cmos = choice(value(), {"nmos", "cmos"});
        } else if (a == "--cpu-grade") {
            auto n = number(value());
            if (n > 20) {
                throw std::invalid_argument("Invalid CPU grade");
            }
            o.cpu_grade = unsigned(n);
            grade_given = true;
        } else if (a == "--sram-grade" || a == "--flash-grade") {
            auto n = number(value());
            if (n > 200) {
                throw std::invalid_argument("Invalid memory grade");
            }
            (a == "--sram-grade" ? o.sram_grade : o.flash_grade) = unsigned(n);
        } else if (a == "--timing-check") {
            o.strict = choice(value(), {"warn", "error"});
        } else if (a == "--timing-report") {
            o.timing_report = value();
        } else if (a == "--sd-image") {
            o.sd_image = value();
        } else if (a == "--sd-readonly") {
            o.sd_readonly = true;
        } else if (a == "--flash-state") {
            o.flash_state = value();
        } else if (a == "--no-flash-state") {
            o.no_flash_state = true;
        } else if (a == "--mute") {
            o.mute = true;
        } else if (a == "--audio-wav") {
            o.audio_wav = value();
        } else if (a == "--screenshot") {
            o.screenshot = value();
        } else if (a == "--dump-ram") {
            o.dump_ram = value();
        } else if (a == "--trace") {
            o.trace = value();
        } else if (a == "--trace-start") {
            o.trace_start = number(value());
        } else if (a == "--trace-frames") {
            o.trace_frames = number(value());
        } else {
            throw std::invalid_argument("Unknown option: " + a);
        }
    }

    if (!o.cmos && !grade_given) {
        o.cpu_grade = 4;
    }
    CpuTiming::make(o.cmos, o.cpu_grade);
    MemoryTiming::make(false, o.sram_grade);
    MemoryTiming::make(true, o.flash_grade);
    if (o.headless && !o.frames) {
        o.frames = 200;
    }
    if (!o.trace_frames) {
        throw std::invalid_argument("--trace-frames must be positive");
    }
    if (o.trace_start > UINT64_MAX - o.trace_frames) {
        throw std::invalid_argument("Trace frame range overflows");
    }
    if (o.sd_readonly && o.sd_image.empty()) {
        throw std::invalid_argument("--sd-readonly requires --sd-image");
    }
    if (o.no_flash_state && !o.flash_state.empty()) {
        throw std::invalid_argument("Conflicting flash state options");
    }

    if (o.rom.empty() && !o.pattern) {
        const fs::path rom_file = "rom/sizif512-040.rom";
        for (const auto& p : {fs::path("../..") / rom_file, fs::path("..") / rom_file,
                 rom_file, sim_root.parent_path().parent_path() / rom_file}) {
            if (fs::is_regular_file(p)) {
                o.rom = fs::absolute(p).lexically_normal();
                break;
            }
        }
        if (o.rom.empty()) {
            throw std::runtime_error(
                "ROM not found: use --rom FILE or build rom_src and rom (REV=E)");
        }
    }
    return o;
}

struct KeyEvent {
    uint64_t frame;
    std::string key;
    bool down;
};

static std::vector<KeyEvent> read_keys(const fs::path& p) {
    std::vector<KeyEvent> events;
    if (p.empty()) {
        return events;
    }

    std::ifstream f(p);
    if (!f) {
        throw std::runtime_error("Cannot open key script: " + p.string());
    }

    std::string line;
    unsigned line_number = 0;
    while (std::getline(f, line)) {
        ++line_number;
        line = line.substr(0, line.find('#'));
        std::istringstream s(line);
        std::string frame, key, action, extra;
        if (!(s >> frame)) {
            continue;
        }
        if (!(s >> key >> action) || s >> extra || (action != "down" && action != "up")) {
            throw std::runtime_error("Invalid key script line " + std::to_string(line_number));
        }
        events.push_back({number(frame), key, action == "down"});
    }

    std::stable_sort(events.begin(), events.end(), [](const auto& a, const auto& b) {
        return a.frame < b.frame;
    });
    return events;
}

int main(int argc, char** argv) {
    try {
        if (argc == 2 && std::string(argv[1]) == "--help") {
            usage();
            return 0;
        }

        const auto o = arguments(argc, argv);
        const auto events = read_keys(o.keys);
        Frontend frontend(!o.headless, o.scale);
        frontend.configure(o.ps2, o.joystick);
        for (const auto& e : events) {
            frontend.key(e.key, true);
            frontend.key(e.key, false);
        }

        Machine machine(o);
        bool quit = false;
        bool reset = false;
        bool paused = false;
        uint8_t rows[8];
        size_t event_index = 0;

        auto started = std::chrono::steady_clock::now();
        auto deadline = started;
        auto speed_started = started;
        Time speed_time = 0;

        const auto poll_inputs = [&]() {
            const bool was_paused = paused;
            frontend.poll(rows, quit, reset, paused);
            if (reset) {
                machine.reset();
            }
            if (paused != was_paused) {
                machine.audio.clear();
                speed_started = std::chrono::steady_clock::now();
                speed_time = machine.now();
            }
            machine.set_keys(rows, frontend.magic(), frontend.joystick(), frontend.take_ps2());
            return !quit && !paused;
        };

        while (!quit && (!o.frames || machine.frame < o.frames)) {
            while (event_index < events.size() && events[event_index].frame <= machine.frame) {
                const auto& e = events[event_index++];
                frontend.key(e.key, e.down);
            }

            poll_inputs();
            if (quit) {
                break;
            }
            if (paused) {
                frontend.present(machine.pixels.data(), Machine::Width, Machine::Height);
                std::this_thread::sleep_for(std::chrono::milliseconds(16));
                deadline = std::chrono::steady_clock::now();
                continue;
            }

            Time before = machine.now();
            if (o.headless) {
                machine.advance_frame();
            } else {
                machine.advance_frame(poll_inputs);
            }
            frontend.present(machine.pixels.data(), Machine::Width, Machine::Height);

            if (!o.headless && !o.unlimited) {
                deadline += std::chrono::nanoseconds((machine.now() - before) / 1000);
                std::this_thread::sleep_until(deadline);
                if (std::chrono::steady_clock::now() - deadline > std::chrono::milliseconds(100)) {
                    deadline = std::chrono::steady_clock::now();
                }
            }

            auto now = std::chrono::steady_clock::now();
            double seconds = std::chrono::duration<double>(now - speed_started).count();
            if (seconds >= 0.5) {
                frontend.set_speed(double(machine.now() - speed_time) / 1e12 / seconds * 100);
                speed_started = now;
                speed_time = machine.now();
            }
        }

        machine.save_outputs();
        machine.finish();
        auto elapsed =
            std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
        std::cout << "frames=" << machine.frame << " pc=0x" << std::hex << std::setw(4)
                  << std::setfill('0') << unsigned(machine.model.debug_pc) << " paging=0x"
                  << unsigned(machine.model.debug_7ffd) << std::dec
                  << " machine=" << unsigned(machine.model.machine_kind)
                  << " turbo=" << unsigned(machine.model.turbo)
                  << " cmos=" << unsigned(machine.model.debug_cmos)
                  << " joy=" << machine.model.debug_joy << " elapsed=" << elapsed
                  << "s fps=" << (elapsed > 0 ? machine.frame / elapsed : 0)
                  << " simulated_ps=" << machine.now()
                  << " timing_violations=" << machine.monitor.total
                  << " sd_reads=" << machine.sd.reads << " sd_writes=" << machine.sd.writes << '\n';
        return 0;
    } catch (const TimingViolation& e) {
        std::cerr << "Error: " << e.what() << '\n';
        return 2;
    } catch (const std::exception& e) {
        std::cerr << "Error: " << e.what() << '\n';
        return 1;
    }
}
