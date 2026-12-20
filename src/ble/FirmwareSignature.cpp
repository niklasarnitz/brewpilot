#include "FirmwareSignature.h"

#include <mbedtls/ecdsa.h>
#include <mbedtls/bignum.h>

namespace ota
{
SignatureVerifier::SignatureVerifier(const uint8_t (&publicKey)[65])
{
    mbedtls_md_init(&hash);
    mbedtls_ecp_group_init(&group);
    mbedtls_ecp_point_init(&key);
    keyValid = mbedtls_ecp_group_load(&group, MBEDTLS_ECP_DP_SECP256R1) == 0 &&
               mbedtls_ecp_point_read_binary(&group, &key, publicKey, sizeof(publicKey)) == 0 &&
               mbedtls_ecp_check_pubkey(&group, &key) == 0;
}

SignatureVerifier::~SignatureVerifier()
{
    mbedtls_md_free(&hash);
    mbedtls_ecp_group_free(&group);
    mbedtls_ecp_point_free(&key);
}

void SignatureVerifier::begin()
{
    mbedtls_md_free(&hash);
    hashing = mbedtls_md_setup(&hash, mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), 0) == 0 &&
              mbedtls_md_starts(&hash) == 0;
}

void SignatureVerifier::update(const uint8_t *data, size_t size)
{
    hashing = hashing && mbedtls_md_update(&hash, data, size) == 0;
}

bool SignatureVerifier::verify(const uint8_t (&signature)[signatureSize])
{
    unsigned char digest[32];
    const bool hashed = hashing && mbedtls_md_finish(&hash, digest) == 0;
    hashing = false;
    if (!hashed || !keyValid)
        return false;
    mbedtls_mpi r, s;
    mbedtls_mpi_init(&r);
    mbedtls_mpi_init(&s);
    const bool valid = mbedtls_mpi_read_binary(&r, signature, 32) == 0 &&
                       mbedtls_mpi_read_binary(&s, signature + 32, 32) == 0 &&
                       mbedtls_ecdsa_verify(&group, digest, sizeof(digest), &key, &r, &s) == 0;
    mbedtls_mpi_free(&r);
    mbedtls_mpi_free(&s);
    return valid;
}
} // namespace ota
