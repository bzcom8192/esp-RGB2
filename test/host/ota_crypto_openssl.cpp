// ota_crypto.h for the host tests: real SHA-256 and P-256 from OpenSSL, plus a signer that plays
// the phone. The mbedTLS version in src/ota_crypto.cpp is only compiled for the board.
#include <memory>
#include <vector>
#include <openssl/bn.h>
#include <openssl/core_names.h>
#include <openssl/ec.h>
#include <openssl/evp.h>
#include <openssl/param_build.h>
#include "../../src/ota_crypto.h"

typedef std::vector<uint8_t> Bytes;
static std::shared_ptr<EVP_MD_CTX> stream;

bool sha256(const uint8_t* data, size_t len, uint8_t out[SHA256_SIZE]) {
    return EVP_Digest(data, len, out, nullptr, EVP_sha256(), nullptr) == 1;
}
bool sha256StreamBegin() {
    stream.reset(EVP_MD_CTX_new(), EVP_MD_CTX_free);
    return EVP_DigestInit_ex(stream.get(), EVP_sha256(), nullptr) == 1;
}
bool sha256StreamUpdate(const uint8_t* data, size_t len) {
    return stream && EVP_DigestUpdate(stream.get(), data, len) == 1;
}
bool sha256StreamFinish(uint8_t out[SHA256_SIZE]) {
    bool ok = stream && EVP_DigestFinal_ex(stream.get(), out, nullptr) == 1;
    stream.reset();
    return ok;
}

static std::shared_ptr<EVP_PKEY> loadKey(const uint8_t* key) {
    std::shared_ptr<EVP_PKEY_CTX> ctx(EVP_PKEY_CTX_new_from_name(nullptr, "EC", nullptr), EVP_PKEY_CTX_free);
    char group[] = "prime256v1";
    OSSL_PARAM params[] = {
        OSSL_PARAM_construct_utf8_string(OSSL_PKEY_PARAM_GROUP_NAME, group, 0),
        OSSL_PARAM_construct_octet_string(OSSL_PKEY_PARAM_PUB_KEY, const_cast<uint8_t*>(key), P256_PUBLIC_KEY_SIZE),
        OSSL_PARAM_construct_end()};
    EVP_PKEY* pkey = nullptr;
    if (EVP_PKEY_fromdata_init(ctx.get()) != 1 ||
        EVP_PKEY_fromdata(ctx.get(), &pkey, EVP_PKEY_PUBLIC_KEY, params) != 1) return nullptr;
    return std::shared_ptr<EVP_PKEY>(pkey, EVP_PKEY_free);
}
bool p256PublicKeyValid(const uint8_t key[P256_PUBLIC_KEY_SIZE]) {
    return loadKey(key) != nullptr;
}
bool p256Verify(const uint8_t key[P256_PUBLIC_KEY_SIZE], const uint8_t* message, size_t len,
                const uint8_t signature[P256_SIGNATURE_SIZE]) {
    auto pkey = loadKey(key);
    if (!pkey) return false;
    std::shared_ptr<ECDSA_SIG> sig(ECDSA_SIG_new(), ECDSA_SIG_free);
    ECDSA_SIG_set0(sig.get(), BN_bin2bn(signature, 32, nullptr), BN_bin2bn(signature + 32, 32, nullptr));
    uint8_t der[80], *end = der;
    int derLen = i2d_ECDSA_SIG(sig.get(), &end);
    std::shared_ptr<EVP_MD_CTX> ctx(EVP_MD_CTX_new(), EVP_MD_CTX_free);
    return EVP_DigestVerifyInit(ctx.get(), nullptr, EVP_sha256(), nullptr, pkey.get()) == 1 &&
           EVP_DigestVerify(ctx.get(), der, derLen, message, len) == 1;
}

// A phone with its own key, made fresh for every test run
struct Phone {
    std::shared_ptr<EVP_PKEY> pkey{EVP_EC_gen("P-256"), EVP_PKEY_free};

    Bytes publicKey() const {
        Bytes key(P256_PUBLIC_KEY_SIZE);
        size_t len = 0;
        EVP_PKEY_get_octet_string_param(pkey.get(), OSSL_PKEY_PARAM_PUB_KEY, key.data(), key.size(), &len);
        return key;
    }
    Bytes sign(const Bytes& message) const {
        std::shared_ptr<EVP_MD_CTX> ctx(EVP_MD_CTX_new(), EVP_MD_CTX_free);
        uint8_t der[80];
        size_t len = sizeof(der);
        EVP_DigestSignInit(ctx.get(), nullptr, EVP_sha256(), nullptr, pkey.get());
        EVP_DigestSign(ctx.get(), der, &len, message.data(), message.size());
        const uint8_t* p = der;
        std::shared_ptr<ECDSA_SIG> sig(d2i_ECDSA_SIG(nullptr, &p, len), ECDSA_SIG_free);
        Bytes raw(P256_SIGNATURE_SIZE);
        BN_bn2binpad(ECDSA_SIG_get0_r(sig.get()), &raw[0], 32);
        BN_bn2binpad(ECDSA_SIG_get0_s(sig.get()), &raw[32], 32);
        return raw;
    }
};
