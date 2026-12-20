// Runs the firmware's real signature check (src/ble/FirmwareSignature.cpp, mbedTLS) on a signature file.
// Usage: ota_signature (--embedded | PUBLIC_KEY_HEX) IMAGE SIGNATURE
// Exit 0: the signature is valid for the image, and the same check refuses a copy of the image with one bit
// changed. Exit 1: the signature is not valid. Anything else: the check itself misbehaved.
// --embedded uses the key compiled into the firmware (src/ble/FirmwareSigningKey.h); PUBLIC_KEY_HEX is a
// 65-byte uncompressed point, for the throwaway keys of the tests.
#include "ble/FirmwareSignature.h"
#include <ble/FirmwareSigningKey.h>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace
{
std::vector<uint8_t> read(const char *path)
{
    std::ifstream file(path, std::ios::binary);
    if (!file)
    {
        std::fprintf(stderr, "Cannot read %s\n", path);
        std::exit(4);
    }
    return {std::istreambuf_iterator<char>(file), {}};
}

// Hashes the image in pieces of `chunk` bytes, as the BLE packets arrive.
bool accepts(ota::Verifier &verifier, const std::vector<uint8_t> &image, const uint8_t (&signature)[64], size_t chunk)
{
    verifier.begin();
    for (size_t offset = 0; offset < image.size(); offset += chunk)
        verifier.update(image.data() + offset, std::min(chunk, image.size() - offset));
    return verifier.verify(signature);
}
} // namespace

int main(int argc, char **argv)
{
    if (argc != 4)
    {
        std::fputs("Usage: ota_signature (--embedded | PUBLIC_KEY_HEX) IMAGE SIGNATURE\n", stderr);
        return 4;
    }
    uint8_t key[65];
    if (std::strcmp(argv[1], "--embedded") == 0)
        std::memcpy(key, ota::signingKey, sizeof(key));
    else if (std::strlen(argv[1]) != 2 * sizeof(key))
        return std::fputs("The key must be 65 bytes as hex\n", stderr), 4;
    else
        for (size_t i = 0; i < sizeof(key); ++i)
            key[i] = uint8_t(std::stoi(std::string(argv[1] + 2 * i, 2), nullptr, 16));
    const auto image = read(argv[2]);
    const auto signatureBytes = read(argv[3]);
    if (signatureBytes.size() != 64 || image.empty())
        return std::fputs("The signature must be 64 bytes and the image not empty\n", stderr), 1;
    uint8_t signature[64];
    std::memcpy(signature, signatureBytes.data(), sizeof(signature));

    ota::SignatureVerifier verifier(key);
    auto changed = image;
    changed[image.size() / 2] ^= 1;
    // One verifier checks the changed copy first, then the real image: a rejected image leaves nothing behind.
    if (accepts(verifier, changed, signature, 508))
        return std::fputs("FAIL: a changed image was accepted\n", stderr), 3;
    const bool whole = accepts(verifier, image, signature, 508);
    for (size_t chunk : {size_t{1}, size_t{7}, image.size()})
        if (accepts(verifier, image, signature, chunk) != whole)
            return std::fputs("FAIL: the result depends on the packet size\n", stderr), 3;
    auto flipped = signatureBytes;
    flipped[63] ^= 1;
    uint8_t other[64];
    std::memcpy(other, flipped.data(), sizeof(other));
    if (whole && accepts(verifier, image, other, 508))
        return std::fputs("FAIL: a changed signature was accepted\n", stderr), 3;
    std::puts(whole ? "accepted" : "rejected");
    return whole ? 0 : 1;
}
