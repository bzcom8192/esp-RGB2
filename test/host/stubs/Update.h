#pragma once
#include <cstddef>
#include <cstdint>
#define U_FLASH 0
struct FakeUpdate {
    bool running = false, failWrites = false;
    bool begin(size_t, int) { return running ? false : (running = true); }
    size_t write(uint8_t*, size_t len) { return failWrites ? 0 : len; }
    bool end(bool) { running = false; return true; }
    void abort() { running = false; }
    bool isRunning() { return running; }
    size_t progress() { return 0; }
    template <typename T> void printError(T&) {}
};
extern FakeUpdate Update;
