#include "otaKeys.h"

#include <algorithm>

#include "config.h"
#include "otaSignature.h"
#include "otaTestKey.h"

namespace {

/** Production key 0x100. Its private key signs the field releases and is not in the repository. */
constexpr uint32_t OTA_PROD_0100_KEY_ID = 0x00000100;
constexpr uint8_t OTA_PROD_0100_PUBLIC_KEY[65] = {
    0x04, 0x4F, 0x62, 0xFB, 0xDE, 0xE5, 0x90, 0xDF, 0x16, 0xE7, 0xEE, 0x86, 0x5E,
    0xFF, 0x76, 0xF8, 0xA5, 0xD9, 0xC2, 0xF8, 0x4A, 0x38, 0xAE, 0xAA, 0xD0, 0x71,
    0xEF, 0xDF, 0xE3, 0x23, 0xE2, 0x48, 0xD2, 0x9E, 0xED, 0x83, 0x9D, 0xCF, 0x6E,
    0xB2, 0x5E, 0xE7, 0x33, 0xE2, 0x99, 0x17, 0x10, 0xC6, 0xBE, 0xBF, 0x9C, 0x31,
    0x59, 0xE5, 0xCF, 0x78, 0xAA, 0xC4, 0xED, 0xB4, 0x26, 0xAF, 0xA9, 0xFA, 0x92,
};

TrustedKey makeKey(uint32_t keyId, const uint8_t (&publicKey)[65], bool test) {
    TrustedKey key{keyId, {}, test};
    std::copy(publicKey, publicKey + sizeof(publicKey), key.publicKey.begin());
    return key;
}

}  // namespace

const std::vector<TrustedKey>& otaTrustedKeys() {
    static const std::vector<TrustedKey> keys = {
        makeKey(OTA_TEST_KEY_ID, OTA_TEST_PUBLIC_KEY, true),
        makeKey(OTA_PROD_0100_KEY_ID, OTA_PROD_0100_PUBLIC_KEY, false),
    };
    return keys;
}

bool otaAcceptTestKeys() {
#ifdef OTA_PRODUCTION
    return false;
#else
    return true;
#endif
}

bool otaSignaturePathWorks() {
    OtaManifest manifest;
    return verifySignedManifest(OTA_SELF_TEST_MANIFEST, sizeof(OTA_SELF_TEST_MANIFEST),
                                otaTrustedKeys(), true, verifyP256Sha256,
                                manifest) == ManifestCheck::OK;
}
