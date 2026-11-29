#pragma once

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <vector>
struct SDL_AudioStream;

class Audio {
public:
    Audio(bool playback, const std::filesystem::path& wav);
    ~Audio();
    void tick(unsigned left, unsigned right);
    void clear();
    void finish();
    uint64_t samples = 0;

private:
    SDL_AudioStream* stream = nullptr;
    bool initialized = false;
    std::ofstream wav;
    uint64_t phase = 0;
    uint64_t sum_l = 0;
    uint64_t sum_r = 0;
    double old_l = 0;
    double old_r = 0;
    double filtered_l = 0;
    double filtered_r = 0;
    std::vector<int16_t> buffer;
    void flush();
    void header(uint32_t bytes);
};
