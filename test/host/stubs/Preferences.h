#pragma once
#include <cstdint>
#include <cstring>
#include <vector>
extern std::vector<uint8_t> fakeNvs;
extern bool failNvs;
extern int nvsWrites;       // attempts, including failed ones
struct Preferences {
    bool begin(const char*, bool) { return true; }
    void end() {}
    size_t getBytes(const char*, void* out, size_t max) {
        if (fakeNvs.empty() || fakeNvs.size() > max) return 0;
        memcpy(out, fakeNvs.data(), fakeNvs.size());
        return fakeNvs.size();
    }
    size_t putBytes(const char*, const void* data, size_t len) {
        nvsWrites++;
        if (failNvs) return 0;
        fakeNvs.assign((const uint8_t*)data, (const uint8_t*)data + len);
        return len;
    }
};
