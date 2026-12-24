#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>
#define U_FLASH 0
struct FakeUpdate {
    bool running = false, failWrites = false, bootable = false;     // bootable: end() accepted an image
    int begins = 0;
    std::vector<uint8_t> image;
    bool begin(size_t, int) {
        if (running) return false;
        begins++;
        image.clear();
        return running = true;
    }
    size_t write(uint8_t* data, size_t len) {
        if (failWrites) return 0;
        image.insert(image.end(), data, data + len);
        return len;
    }
    bool end(bool) { running = false; return bootable = true; }
    void abort() { running = false; }
    bool isRunning() { return running; }
    size_t progress() { return image.size(); }
    template <typename T> void printError(T&) {}
};
extern FakeUpdate Update;
