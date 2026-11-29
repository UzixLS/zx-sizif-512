#include "audio.h"

#include <SDL3/SDL.h>
#include <algorithm>
#include <cmath>
#include <iostream>
#include <stdexcept>

Audio::Audio(bool playback, const std::filesystem::path& path) {
    if (!path.empty()) {
        if (path.has_parent_path()) {
            std::filesystem::create_directories(path.parent_path());
        }
        wav.open(path, std::ios::binary | std::ios::trunc);
        if (!wav) {
            throw std::runtime_error("Cannot open WAV: " + path.string());
        }
        header(0);
    }
    if (playback) {
        initialized = SDL_InitSubSystem(SDL_INIT_AUDIO);
        SDL_AudioSpec spec{SDL_AUDIO_S16, 2, 48000};
        if (initialized) {
            stream = SDL_OpenAudioDeviceStream(
                SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, nullptr, nullptr);
        }
        if (stream) {
            SDL_ResumeAudioStreamDevice(stream);
        } else {
            std::cerr << "Audio playback unavailable: " << SDL_GetError() << '\n';
        }
    }
}

Audio::~Audio() {
    try {
        finish();
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
    }
    if (stream) {
        SDL_DestroyAudioStream(stream);
    }
    if (initialized) {
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
    }
}

void Audio::header(uint32_t bytes) {
    const auto u16 = [this](uint16_t n) {
        char b[]{char(n), char(n >> 8)};
        wav.write(b, 2);
    };
    const auto u32 = [this](uint32_t n) {
        char b[]{char(n), char(n >> 8), char(n >> 16), char(n >> 24)};
        wav.write(b, 4);
    };
    wav.seekp(0);
    wav.write("RIFF", 4);
    u32(36 + bytes);
    wav.write("WAVEfmt ", 8);
    u32(16);
    u16(1);
    u16(2);
    u32(48000);
    u32(192000);
    u16(4);
    u16(16);
    wav.write("data", 4);
    u32(bytes);
}

void Audio::tick(unsigned l, unsigned r) {
    uint64_t remaining = 48000;
    while (remaining) {
        auto portion = std::min(remaining, 28000000 - phase);
        sum_l += l * portion;
        sum_r += r * portion;
        phase += portion;
        remaining -= portion;
        if (phase == 28000000) {
            const double x_l = double(sum_l) / (28000000.0 * 1024),
                         x_r = double(sum_r) / (28000000.0 * 1024);
            // First order 20 Hz DC blocker after area-integrating each sample.
            constexpr double decay = 0.9973854300793629;
            filtered_l = x_l - old_l + decay * filtered_l;
            filtered_r = x_r - old_r + decay * filtered_r;
            old_l = x_l;
            old_r = x_r;
            buffer.push_back(int16_t(std::clamp(std::lround(filtered_l * 65534), -32768L, 32767L)));
            buffer.push_back(int16_t(std::clamp(std::lround(filtered_r * 65534), -32768L, 32767L)));
            ++samples;
            phase = sum_l = sum_r = 0;
            if (buffer.size() >= 2048) {
                flush();
            }
        }
    }
}

void Audio::flush() {
    if (buffer.empty()) {
        return;
    }
    if (wav.is_open()) {
        if (samples * 4 > UINT32_MAX - 36) {
            throw std::runtime_error("WAV exceeds RIFF 4 GiB limit");
        }
        for (auto sample : buffer) {
            char b[]{char(sample), char(uint16_t(sample) >> 8)};
            wav.write(b, 2);
        }
        if (!wav) {
            throw std::runtime_error("WAV write failed");
        }
    }
    if (stream) {
        if (SDL_GetAudioStreamQueued(stream) > 48000 * 4 / 8) {
            SDL_ClearAudioStream(stream);
        }
        if (!SDL_PutAudioStreamData(stream, buffer.data(), int(buffer.size() * 2))) {
            throw std::runtime_error(std::string("Audio queue failed: ") + SDL_GetError());
        }
    }
    buffer.clear();
}

void Audio::clear() {
    flush();
    if (stream) {
        SDL_ClearAudioStream(stream);
    }
}

void Audio::finish() {
    flush();
    if (wav.is_open()) {
        header(uint32_t(samples * 4));
        wav.flush();
        if (!wav) {
            throw std::runtime_error("WAV finalization failed");
        }
        wav.close();
    }
}
