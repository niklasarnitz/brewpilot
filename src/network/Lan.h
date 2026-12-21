#pragma once

#include <array>
#include <cstdint>

struct httpd_req;

namespace lan
{
struct Enrollment
{
    std::array<char, 65> bearer;
    std::array<uint8_t, 32> certificateSha256;
};

enum class EnrollmentState : uint8_t { Ready, Pending, Retry, Corrupt, Idle };
// Authorized BLE only. Call from one serialized worker with the radio active, off the machine loop.
// Returns the existing enrollment or creates it once; never returns the TLS private key.
EnrollmentState enroll(Enrollment &out);
bool identityCorrupt();
// Machine loop only, after outputs are applied and settings writes are safe.
void persistIdentity();

// Network task only. The TXT id is the immutable factory ID, separate from the service name.
void poll(const char *name, const char *factoryId, uint32_t now);
void stop();

// HTTPS command handlers must check authorization before reading or dispatching a command.
bool authorized(httpd_req *request);
}
