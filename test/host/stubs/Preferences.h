#pragma once
#include <cstdint>
#include <cstring>
#include <map>
#include <string>
#include <vector>
extern std::vector<uint8_t> fakeNvs;                            // the "ledcfg" settings blob
extern std::map<std::string, std::vector<uint8_t>> fakeKeyNvs;  // every other namespace
extern bool failNvsWrites;
struct Preferences {
    std::string space;
    std::vector<uint8_t>& data() { return space == "ledcfg" ? fakeNvs : fakeKeyNvs[space]; }
    void begin(const char* name, bool) { space = name; }
    void end() {}
    size_t getBytes(const char*, void* out, size_t max) {
        if (data().empty() || data().size() > max) return 0;
        memcpy(out, data().data(), data().size());
        return data().size();
    }
    size_t putBytes(const char*, const void* bytes, size_t len) {
        if (failNvsWrites) return 0;
        data().assign((const uint8_t*)bytes, (const uint8_t*)bytes + len);
        return len;
    }
};
