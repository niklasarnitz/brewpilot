#pragma once

// Force-include for the instrumented OTA test. Only a selected failing call is replaced; all other calls,
// including public key validation and ECDSA verification, still use mbedTLS.
#include <mbedtls/ecdsa.h>
#include <mbedtls/md.h>

#define OTA_SIGNATURE_FAULTS 1

namespace signatureFaults
{
enum Call { None, GroupLoad, HashSetup, HashStart, HashUpdate, HashFinish, ReadScalar };
inline Call next = None;
inline unsigned skip = 0;
inline void (*onHashFinish)() = nullptr;

template <Call call, auto real, typename... Args> int invoke(Args... args)
{
    if constexpr (call == HashFinish)
        if (onHashFinish)
            onHashFinish();
    if (next == call)
    {
        if (skip == 0)
        {
            next = None;
            return -1;
        }
        --skip;
    }
    return real(args...);
}
} // namespace signatureFaults

#define mbedtls_ecp_group_load signatureFaults::invoke<signatureFaults::GroupLoad, mbedtls_ecp_group_load>
#define mbedtls_md_setup signatureFaults::invoke<signatureFaults::HashSetup, mbedtls_md_setup>
#define mbedtls_md_starts signatureFaults::invoke<signatureFaults::HashStart, mbedtls_md_starts>
#define mbedtls_md_update signatureFaults::invoke<signatureFaults::HashUpdate, mbedtls_md_update>
#define mbedtls_md_finish signatureFaults::invoke<signatureFaults::HashFinish, mbedtls_md_finish>
#define mbedtls_mpi_read_binary signatureFaults::invoke<signatureFaults::ReadScalar, mbedtls_mpi_read_binary>
