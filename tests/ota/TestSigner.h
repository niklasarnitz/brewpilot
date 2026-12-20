#pragma once

// Makes a throwaway ECDSA P-256 key and signs images with mbedTLS, the way tools/sign-firmware.py does with openssl.
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <mbedtls/bignum.h>
#include <mbedtls/ctr_drbg.h>
#include <mbedtls/ecdsa.h>
#include <mbedtls/entropy.h>
#include <mbedtls/md.h>

class TestSigner
{
public:
    uint8_t publicKey[65];

    TestSigner()
    {
        mbedtls_entropy_init(&entropy);
        mbedtls_ctr_drbg_init(&drbg);
        mbedtls_ecp_group_init(&group);
        mbedtls_mpi_init(&secret);
        mbedtls_ecp_point point;
        mbedtls_ecp_point_init(&point);
        size_t length = 0;
        ok(mbedtls_ctr_drbg_seed(&drbg, mbedtls_entropy_func, &entropy, nullptr, 0));
        ok(mbedtls_ecp_group_load(&group, MBEDTLS_ECP_DP_SECP256R1));
        ok(mbedtls_ecp_gen_keypair(&group, &secret, &point, mbedtls_ctr_drbg_random, &drbg));
        ok(mbedtls_ecp_point_write_binary(&group, &point, MBEDTLS_ECP_PF_UNCOMPRESSED, &length, publicKey,
                                          sizeof(publicKey)));
        mbedtls_ecp_point_free(&point);
        if (length != sizeof(publicKey))
            ok(-1);
    }

    ~TestSigner()
    {
        mbedtls_mpi_free(&secret);
        mbedtls_ecp_group_free(&group);
        mbedtls_ctr_drbg_free(&drbg);
        mbedtls_entropy_free(&entropy);
    }

    // The 64-byte signature (r, then s) over the SHA-256 of the image.
    std::array<uint8_t, 64> sign(const uint8_t *image, size_t size)
    {
        unsigned char digest[32];
        ok(mbedtls_md(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), image, size, digest));
        mbedtls_mpi r, s;
        mbedtls_mpi_init(&r);
        mbedtls_mpi_init(&s);
        ok(mbedtls_ecdsa_sign(&group, &r, &s, &secret, digest, sizeof(digest), mbedtls_ctr_drbg_random, &drbg));
        std::array<uint8_t, 64> signature{};
        ok(mbedtls_mpi_write_binary(&r, signature.data(), 32));
        ok(mbedtls_mpi_write_binary(&s, signature.data() + 32, 32));
        mbedtls_mpi_free(&r);
        mbedtls_mpi_free(&s);
        return signature;
    }

private:
    static void ok(int code)
    {
        if (code)
        {
            std::fprintf(stderr, "FAIL: mbedTLS error -0x%04x in the test signer\n", unsigned(-code));
            std::exit(1);
        }
    }

    mbedtls_entropy_context entropy;
    mbedtls_ctr_drbg_context drbg;
    mbedtls_ecp_group group;
    mbedtls_mpi secret;
};
