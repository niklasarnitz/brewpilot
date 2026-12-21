#pragma once

// Exercise failure paths with the real mbedTLS library on all other calls.
#include <mbedtls/ctr_drbg.h>
#include <mbedtls/sha256.h>
#include <mbedtls/version.h>
#include <mbedtls/x509_crt.h>

namespace cryptoFaults
{
enum Call { None, Seed, Random, Setup, Key, Serial, Subject, Issuer, Validity, KeyUsage, CertDer, KeyDer, Hash };
inline Call next = None;
inline unsigned skip = 0;

template <Call call, auto real, typename... Args> int invoke(Args... args)
{
    if (next == call && skip-- == 0)
    {
        next = None;
        return -1;
    }
    return real(args...);
}

inline int random(void *context, unsigned char *output, size_t size)
{
    return invoke<Random, mbedtls_ctr_drbg_random>(context, output, size);
}
}

#define mbedtls_ctr_drbg_seed cryptoFaults::invoke<cryptoFaults::Seed, mbedtls_ctr_drbg_seed>
#define mbedtls_ctr_drbg_random cryptoFaults::random
#define mbedtls_pk_setup cryptoFaults::invoke<cryptoFaults::Setup, mbedtls_pk_setup>
#define mbedtls_ecp_gen_key cryptoFaults::invoke<cryptoFaults::Key, mbedtls_ecp_gen_key>
#if MBEDTLS_VERSION_MAJOR >= 3
#define mbedtls_x509write_crt_set_serial_raw cryptoFaults::invoke<cryptoFaults::Serial, mbedtls_x509write_crt_set_serial_raw>
#define mbedtls_sha256 cryptoFaults::invoke<cryptoFaults::Hash, mbedtls_sha256>
#else
#define mbedtls_mpi_read_binary cryptoFaults::invoke<cryptoFaults::Serial, mbedtls_mpi_read_binary>
#define mbedtls_x509write_crt_set_serial cryptoFaults::invoke<cryptoFaults::Serial, mbedtls_x509write_crt_set_serial>
#define mbedtls_sha256_ret cryptoFaults::invoke<cryptoFaults::Hash, mbedtls_sha256_ret>
#endif
#define mbedtls_x509write_crt_set_subject_name cryptoFaults::invoke<cryptoFaults::Subject, mbedtls_x509write_crt_set_subject_name>
#define mbedtls_x509write_crt_set_issuer_name cryptoFaults::invoke<cryptoFaults::Issuer, mbedtls_x509write_crt_set_issuer_name>
#define mbedtls_x509write_crt_set_validity cryptoFaults::invoke<cryptoFaults::Validity, mbedtls_x509write_crt_set_validity>
#define mbedtls_x509write_crt_set_key_usage cryptoFaults::invoke<cryptoFaults::KeyUsage, mbedtls_x509write_crt_set_key_usage>
#define mbedtls_x509write_crt_der cryptoFaults::invoke<cryptoFaults::CertDer, mbedtls_x509write_crt_der>
#define mbedtls_pk_write_key_der cryptoFaults::invoke<cryptoFaults::KeyDer, mbedtls_pk_write_key_der>
