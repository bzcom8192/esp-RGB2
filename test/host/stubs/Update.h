// Follows UpdateClass of the ESP32 core: end(false) refuses an incomplete image, end(true) does not.
#pragma once
#include <cstddef>
#include <cstdint>
#define U_FLASH 0
struct FakeUpdate {
    bool running = false, failWrites = false, activated = false;
    size_t size = 0, received = 0;
    bool begin(size_t n, int) {
        if (running || n == 0) return false;
        size = n;
        received = 0;
        activated = false;
        return running = true;
    }
    size_t write(uint8_t*, size_t len) {
        if (failWrites || received + len > size) return 0;
        received += len;
        return len;
    }
    bool end(bool evenIfRemaining) {
        bool ok = running && (evenIfRemaining || received == size);
        running = false;
        return activated = ok;
    }
    void abort() { running = false; }
    bool isRunning() { return running; }
    template <typename T> void printError(T&) {}
};
extern FakeUpdate Update;
