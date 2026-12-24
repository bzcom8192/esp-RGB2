#ifndef __OTA_CRYPTO_H__
#define __OTA_CRYPTO_H__

// The few crypto operations the OTA check needs. ota_crypto.cpp implements them with the mbedTLS
// that ships with the ESP32 core; the host tests implement the same functions with OpenSSL.

#include <stddef.h>
#include <stdint.h>

#define P256_PUBLIC_KEY_SIZE    65      // 0x04, X (32), Y (32)
#define P256_SIGNATURE_SIZE     64      // r (32), s (32)
#define SHA256_SIZE             32

bool sha256(const uint8_t* data, size_t len, uint8_t out[SHA256_SIZE]);

// One running hash, for the firmware image
bool sha256StreamBegin();
bool sha256StreamUpdate(const uint8_t* data, size_t len);
bool sha256StreamFinish(uint8_t out[SHA256_SIZE]);

bool p256PublicKeyValid(const uint8_t key[P256_PUBLIC_KEY_SIZE]);

// ECDSA with SHA-256 over `message`. Slow and stack-hungry: call it from loop(), not a BLE callback.
bool p256Verify(const uint8_t key[P256_PUBLIC_KEY_SIZE], const uint8_t* message, size_t len,
                const uint8_t signature[P256_SIGNATURE_SIZE]);

#endif // __OTA_CRYPTO_H__
