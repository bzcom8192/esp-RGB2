#include "ota_crypto.h"
#include <mbedtls/ecdsa.h>
#include <mbedtls/ecp.h>
#include <mbedtls/md.h>

static mbedtls_md_context_t streamCtx;
static bool streamActive = false;

bool sha256(const uint8_t* data, size_t len, uint8_t out[SHA256_SIZE]) {
    return mbedtls_md(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), data, len, out) == 0;
}

static void streamFree() {
    if (streamActive) mbedtls_md_free(&streamCtx);
    streamActive = false;
}

bool sha256StreamBegin() {
    streamFree();
    mbedtls_md_init(&streamCtx);
    streamActive = true;
    if (mbedtls_md_setup(&streamCtx, mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), 0) == 0 &&
        mbedtls_md_starts(&streamCtx) == 0) return true;
    streamFree();
    return false;
}

bool sha256StreamUpdate(const uint8_t* data, size_t len) {
    return streamActive && mbedtls_md_update(&streamCtx, data, len) == 0;
}

bool sha256StreamFinish(uint8_t out[SHA256_SIZE]) {
    bool ok = streamActive && mbedtls_md_finish(&streamCtx, out) == 0;
    streamFree();
    return ok;
}

static bool loadPublicKey(mbedtls_ecp_group* group, mbedtls_ecp_point* point, const uint8_t* key) {
    return key[0] == 0x04 &&
           mbedtls_ecp_group_load(group, MBEDTLS_ECP_DP_SECP256R1) == 0 &&
           mbedtls_ecp_point_read_binary(group, point, key, P256_PUBLIC_KEY_SIZE) == 0 &&
           mbedtls_ecp_check_pubkey(group, point) == 0;
}

bool p256PublicKeyValid(const uint8_t key[P256_PUBLIC_KEY_SIZE]) {
    mbedtls_ecp_group group;
    mbedtls_ecp_point point;
    mbedtls_ecp_group_init(&group);
    mbedtls_ecp_point_init(&point);
    bool ok = loadPublicKey(&group, &point, key);
    mbedtls_ecp_point_free(&point);
    mbedtls_ecp_group_free(&group);
    return ok;
}

bool p256Verify(const uint8_t key[P256_PUBLIC_KEY_SIZE], const uint8_t* message, size_t len,
                const uint8_t signature[P256_SIGNATURE_SIZE]) {
    uint8_t digest[SHA256_SIZE];
    if (!sha256(message, len, digest)) return false;

    mbedtls_ecp_group group;
    mbedtls_ecp_point point;
    mbedtls_mpi r, s;
    mbedtls_ecp_group_init(&group);
    mbedtls_ecp_point_init(&point);
    mbedtls_mpi_init(&r);
    mbedtls_mpi_init(&s);
    bool ok = loadPublicKey(&group, &point, key) &&
              mbedtls_mpi_read_binary(&r, signature, 32) == 0 &&
              mbedtls_mpi_read_binary(&s, signature + 32, 32) == 0 &&
              mbedtls_ecdsa_verify(&group, digest, sizeof(digest), &point, &r, &s) == 0;
    mbedtls_mpi_free(&s);
    mbedtls_mpi_free(&r);
    mbedtls_ecp_point_free(&point);
    mbedtls_ecp_group_free(&group);
    return ok;
}
