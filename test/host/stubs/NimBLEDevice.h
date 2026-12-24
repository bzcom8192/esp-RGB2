#pragma once
#include <cstdint>
#include <string>
#include <vector>
struct ble_gap_conn_desc { uint16_t conn_handle; };
struct NimBLECharacteristic;
struct NimBLEServer;
struct NimBLECharacteristicCallbacks {
    virtual ~NimBLECharacteristicCallbacks() {}
    virtual void onWrite(NimBLECharacteristic*) {}
};
struct NimBLEServerCallbacks {
    virtual ~NimBLEServerCallbacks() {}
    virtual void onConnect(NimBLEServer*, ble_gap_conn_desc*) {}
    virtual void onDisconnect(NimBLEServer*) {}
    virtual void onMTUChange(uint16_t, ble_gap_conn_desc*) {}
};
struct NimBLECharacteristic {
    std::string value;
    std::vector<std::string> sent;
    NimBLECharacteristicCallbacks* callbacks = nullptr;
    std::string getValue() { return value; }
    void setValue(const uint8_t* d, size_t n) { value.assign((const char*)d, n); }
    void notify() { sent.push_back(value); }
    void setCallbacks(NimBLECharacteristicCallbacks* c) { callbacks = c; }
};
namespace NIMBLE_PROPERTY { enum { WRITE = 1, WRITE_NR = 2, NOTIFY = 4 }; }
#define BLE_HS_IO_NO_INPUT_OUTPUT 3
struct NimBLEService {
    NimBLECharacteristic chars[2];
    int used = 0;
    NimBLECharacteristic* createCharacteristic(const char*, int) { return &chars[used++]; }
    void start() {}
};
struct NimBLEServer {
    NimBLEService service;
    NimBLEServerCallbacks* callbacks = nullptr;
    int connections = 0;
    void setCallbacks(NimBLEServerCallbacks* c) { callbacks = c; }
    NimBLEService* createService(const char*) { return &service; }
    size_t getConnectedCount() { return connections; }
    void updateConnParams(uint16_t, uint16_t, uint16_t, uint16_t, uint16_t) {}
};
struct NimBLEAdvertising {
    bool active = false;
    bool isAdvertising() { return active; }
    void addServiceUUID(const char*) {}
    void setScanResponse(bool) {}
    void setMinInterval(uint16_t) {}
    void setMaxInterval(uint16_t) {}
};
extern NimBLEServer fakeServer;
extern NimBLEAdvertising fakeAdvertising;
extern bool failAdvertising;
struct NimBLEDevice {
    static void init(const char*) {}
    static void setSecurityAuth(bool, bool, bool) {}
    static void setSecurityIOCap(int) {}
    static void setMTU(uint16_t) {}
    static NimBLEServer* createServer() { return &fakeServer; }
    static NimBLEAdvertising* getAdvertising() { return &fakeAdvertising; }
    static bool startAdvertising() { return fakeAdvertising.active = !failAdvertising; }
};
