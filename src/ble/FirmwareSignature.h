#pragma once

#include "FirmwareUpdateSession.h"

#include <mbedtls/ecp.h>
#include <mbedtls/md.h>

namespace ota
{
// Verifies ECDSA P-256 signatures over the SHA-256 of an image with mbedTLS. Fails closed: a key that is not
// a point on the curve, or any error while hashing, makes every verify() return false.
class SignatureVerifier final : public Verifier
{
public:
    // publicKey is an uncompressed point: 0x04, X, Y.
    explicit SignatureVerifier(const uint8_t (&publicKey)[65]);
    ~SignatureVerifier();
    SignatureVerifier(const SignatureVerifier &) = delete;
    SignatureVerifier &operator=(const SignatureVerifier &) = delete;

    void begin() override;
    void update(const uint8_t *data, size_t size) override;
    bool verify(const uint8_t (&signature)[signatureSize]) override;

private:
    mbedtls_md_context_t hash;
    mbedtls_ecp_group group;
    mbedtls_ecp_point key;
    bool keyValid = false;
    bool hashing = false; // begin() succeeded and no update() failed since.
};
} // namespace ota
