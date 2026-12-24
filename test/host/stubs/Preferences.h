#pragma once
#include <cstdint>
#include <cstring>
#include <vector>
extern std::vector<uint8_t> fakeNvs;
struct Preferences {
    void begin(const char*, bool) {}
    void end() {}
    size_t getBytes(const char*, void* out, size_t max) {
        if (fakeNvs.empty() || fakeNvs.size() > max) return 0;
        memcpy(out, fakeNvs.data(), fakeNvs.size());
        return fakeNvs.size();
    }
    size_t putBytes(const char*, const void* data, size_t len) {
        fakeNvs.assign((const uint8_t*)data, (const uint8_t*)data + len);
        return len;
    }
};
