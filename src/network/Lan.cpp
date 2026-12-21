#include "Lan.h"
#include "LanCommands.h"
#include "Log.h"
#include "ble/Ble.h"
#include "network/ReleaseService.h"
#include <esp_https_server.h>
#include <esp_random.h>
#include <esp_timer.h>
#include <mdns.h>
#include <mbedtls/ctr_drbg.h>
#include <mbedtls/entropy.h>
#include <mbedtls/platform_util.h>
#include <mbedtls/sha256.h>
#include <mbedtls/version.h>
#include <mbedtls/x509_crt.h>
#include <nvs.h>
#include <atomic>
#include <string_view>

extern "C" {
#include <mbedtls/constant_time.h> // The pinned ESP32 header omits C++ linkage guards.
}

namespace lan
{
namespace
{
constexpr char storageNamespace[] = "lan";
constexpr char storageKey[] = "identity";
constexpr char issuedKey[] = "issued";
constexpr char service[] = "_brewpilot";
constexpr char transport[] = "_tcp";
constexpr uint16_t port = 443;
constexpr std::string_view bearerPrefix = "Bearer ";

struct Identity
{
    uint32_t version = 1;
    uint16_t certSize = 0;
    uint16_t keySize = 0;
    std::array<uint8_t, 32> secret{};
    // mbedTLS writes DER at the end of each buffer.
    std::array<uint8_t, 512> cert{};
    std::array<uint8_t, 128> key{};

    const uint8_t *certificate() const { return cert.data() + (cert.size() - certSize); }
    const uint8_t *privateKey() const { return key.data() + (key.size() - keySize); }
};
static_assert(sizeof(Identity) == 680);

// The network task owns the candidate except while the machine loop persists it.
Identity credentials;
Identity candidate;
bool pendingSave = false;
enum class Save { Idle, Pending, Saved, Failed };
std::atomic identitySave{Save::Idle};
std::atomic corrupt{false};
enum class Stored { Missing, Unmarked, Ready, Retry, Corrupt };

Stored read()
{
    nvs_handle_t store;
    const auto opened = nvs_open(storageNamespace, NVS_READONLY, &store);
    if (opened != ESP_OK)
        return opened == ESP_ERR_NVS_NOT_FOUND ? Stored::Missing : Stored::Retry;
    size_t size = sizeof(credentials);
    const auto loaded = nvs_get_blob(store, storageKey, &credentials, &size);
    uint8_t issued = 0;
    const auto marked = nvs_get_u8(store, issuedKey, &issued);
    nvs_close(store);
    if (loaded == ESP_ERR_NVS_TYPE_MISMATCH || loaded == ESP_ERR_NVS_INVALID_LENGTH ||
        marked == ESP_ERR_NVS_TYPE_MISMATCH || (marked == ESP_OK && issued != 1))
        return Stored::Corrupt;
    if (marked != ESP_OK && marked != ESP_ERR_NVS_NOT_FOUND)
        return Stored::Retry;
    if (loaded == ESP_ERR_NVS_NOT_FOUND)
        return marked == ESP_OK ? Stored::Corrupt : Stored::Missing;
    if (loaded != ESP_OK)
        return Stored::Retry;
    if (size != sizeof(credentials) || credentials.version != 1 || !credentials.certSize ||
        credentials.certSize > credentials.cert.size() || !credentials.keySize || credentials.keySize > credentials.key.size())
        return Stored::Corrupt;
    return marked == ESP_OK ? Stored::Ready : Stored::Unmarked;
}

Stored load()
{
    const auto stored = read();
    if (stored == Stored::Corrupt && !corrupt.exchange(true))
        appLog("LAN", "Stored LAN identity is corrupt");
    return stored;
}

bool save(const Identity &identity)
{
    nvs_handle_t store;
    if (nvs_open(storageNamespace, NVS_READWRITE, &store) != ESP_OK)
        return false;
    const bool saved = nvs_set_blob(store, storageKey, &identity, sizeof(identity)) == ESP_OK &&
                       nvs_set_u8(store, issuedKey, 1) == ESP_OK &&
                       nvs_commit(store) == ESP_OK;
    nvs_close(store);
    return saved;
}

bool generate(Identity &identity)
{
    static mbedtls_entropy_context entropy;
    static mbedtls_ctr_drbg_context rng;
    mbedtls_pk_context key;
    mbedtls_x509write_cert cert;
    identity.version = 1;
    mbedtls_entropy_init(&entropy);
    mbedtls_ctr_drbg_init(&rng);
    mbedtls_pk_init(&key);
    mbedtls_x509write_crt_init(&cert);
    const auto random = mbedtls_ctr_drbg_random;
    const auto seed = mbedtls_ctr_drbg_seed(&rng, mbedtls_entropy_func, &entropy, nullptr, 0);
    std::array<uint8_t, 16> serial{};
    serial[0] = 1; // Positive and nonzero.
    bool ok = seed == 0 && random(&rng, serial.data() + 1, serial.size() - 1) == 0 &&
              random(&rng, identity.secret.data(), identity.secret.size()) == 0 &&
              mbedtls_pk_setup(&key, mbedtls_pk_info_from_type(MBEDTLS_PK_ECKEY)) == 0 &&
              mbedtls_ecp_gen_key(MBEDTLS_ECP_DP_SECP256R1, mbedtls_pk_ec(key), random, &rng) == 0;
    if (ok)
    {
        mbedtls_x509write_crt_set_subject_key(&cert, &key);
        mbedtls_x509write_crt_set_issuer_key(&cert, &key);
        mbedtls_x509write_crt_set_md_alg(&cert, MBEDTLS_MD_SHA256);
        mbedtls_x509write_crt_set_version(&cert, MBEDTLS_X509_CRT_VERSION_3);
#if MBEDTLS_VERSION_MAJOR >= 3
        ok = mbedtls_x509write_crt_set_serial_raw(&cert, serial.data(), serial.size()) == 0;
#else
        mbedtls_mpi number;
        mbedtls_mpi_init(&number);
        ok = mbedtls_mpi_read_binary(&number, serial.data(), serial.size()) == 0 &&
             mbedtls_x509write_crt_set_serial(&cert, &number) == 0;
        mbedtls_mpi_free(&number);
#endif
        ok = ok && mbedtls_x509write_crt_set_subject_name(&cert, "CN=BrewPilot LAN") == 0 &&
             mbedtls_x509write_crt_set_issuer_name(&cert, "CN=BrewPilot LAN") == 0 &&
             mbedtls_x509write_crt_set_validity(&cert, "20240101000000", "20500101000000") == 0 &&
             mbedtls_x509write_crt_set_key_usage(&cert, MBEDTLS_X509_KU_DIGITAL_SIGNATURE) == 0;
    }
    if (ok)
    {
        const int certSize = mbedtls_x509write_crt_der(&cert, identity.cert.data(), identity.cert.size(), random, &rng);
        const int keySize = mbedtls_pk_write_key_der(&key, identity.key.data(), identity.key.size());
        ok = certSize > 0 && keySize > 0;
        if (ok)
        {
            identity.certSize = uint16_t(certSize);
            identity.keySize = uint16_t(keySize);
        }
    }
    mbedtls_x509write_crt_free(&cert);
    mbedtls_pk_free(&key);
    mbedtls_ctr_drbg_free(&rng);
    mbedtls_entropy_free(&entropy);
    return ok;
}

void encodeBearer(const Identity &identity, std::array<char, 65> &bearer)
{
    constexpr char hex[] = "0123456789abcdef";
    for (size_t i = 0; i < identity.secret.size(); ++i)
    {
        bearer[2 * i] = hex[identity.secret[i] >> 4];
        bearer[2 * i + 1] = hex[identity.secret[i] & 15];
    }
    bearer.back() = '\0';
}

httpd_handle_t server;
std::array<char, 65> expectedBearer{};
bool advertised = false;
bool attempted = false;
bool routesReady = false; // Network task only.
uint32_t lastAttempt = 0;
uint32_t sessionToken = 0; // HTTP task; cleared after joining it.

esp_err_t reject(httpd_req_t *request, httpd_err_code_t error)
{
    if (error == HTTPD_401_UNAUTHORIZED)
        httpd_resp_set_hdr(request, "WWW-Authenticate", "Bearer");
    httpd_resp_send_err(request, error, nullptr);
    return ESP_FAIL; // Don't reuse a socket that may have an unread body.
}

esp_err_t noRoute(httpd_req_t *request, httpd_err_code_t error)
{
    return reject(request, authorized(request) ? error : HTTPD_401_UNAUTHORIZED);
}

esp_err_t sendBinary(httpd_req_t *request, const uint8_t *bytes, size_t size)
{
    httpd_resp_set_type(request, "application/octet-stream");
    httpd_resp_set_hdr(request, "Cache-Control", "no-store");
    return httpd_resp_send(request, reinterpret_cast<const char *>(bytes), size);
}

esp_err_t unavailable(httpd_req_t *request)
{
    httpd_resp_set_status(request, "503 Service Unavailable");
    httpd_resp_send(request, nullptr, 0);
    return ESP_FAIL;
}

esp_err_t openSession(httpd_req_t *request)
{
    if (!authorized(request))
        return reject(request, HTTPD_401_UNAUTHORIZED);
    if (request->content_len)
        return reject(request, HTTPD_400_BAD_REQUEST);
    static uint32_t next = esp_random();
    if (++next == 0)
        ++next;
    sessionToken = next;
    const auto reply = protocol::hello(sessionToken);
    return sendBinary(request, reply.bytes.data(), reply.size);
}

esp_err_t command(httpd_req_t *request)
{
    if (!authorized(request))
        return reject(request, HTTPD_401_UNAUTHORIZED);
    protocol::Request input;
    input.size = request->content_len;
    if (input.size < protocol::headerSize)
        return reject(request, HTTPD_400_BAD_REQUEST);
    if (input.size > input.bytes.size())
        return reject(request, HTTPD_413_CONTENT_TOO_LARGE);
    const auto reading = xTaskGetTickCount();
    for (size_t offset = 0; offset < input.size;)
    {
        const int count = httpd_req_recv(request, reinterpret_cast<char *>(input.bytes.data() + offset), input.size - offset);
        if (count <= 0 || xTaskGetTickCount() - reading >= pdMS_TO_TICKS(2000))
            return reject(request, HTTPD_408_REQ_TIMEOUT);
        offset += size_t(count);
    }
    if (!submit(sessionToken, input))
        return unavailable(request);
    const auto submitted = xTaskGetTickCount();
    protocol::Reply reply;
    for (;;)
    {
        if (receive(reply))
            return sendBinary(request, reply.bytes.data(), reply.size);
        if (xTaskGetTickCount() - submitted >= pdMS_TO_TICKS(500))
        {
            dropPending();
            return unavailable(request);
        }
        vTaskDelay(1);
    }
}

esp_err_t status(httpd_req_t *request)
{
    if (!authorized(request))
        return reject(request, HTTPD_401_UNAUTHORIZED);
    if (request->content_len)
        return reject(request, HTTPD_400_BAD_REQUEST);
    Published snapshot;
    if (!latestSnapshot(snapshot))
        return unavailable(request);
    const auto bytes = telemetry::encode(snapshot.machine, esp_timer_get_time() / 1000000);
    return sendBinary(request, bytes.data(), bytes.size());
}

esp_err_t firmwareStatus(httpd_req_t *request)
{
    if (!authorized(request))
        return reject(request, HTTPD_401_UNAUTHORIZED);
    if (request->content_len)
        return reject(request, HTTPD_400_BAD_REQUEST);
    const auto json = releaseService::lanStatus();
    httpd_resp_set_type(request, "application/json");
    httpd_resp_set_hdr(request, "Cache-Control", "no-store");
    return httpd_resp_send(request, json.data(), json.size());
}

esp_err_t firmwareInstall(httpd_req_t *request)
{
    if (!authorized(request))
        return reject(request, HTTPD_401_UNAUTHORIZED);
    char ticket[releaseService::ticketSize];
    if (request->content_len != sizeof(ticket))
        return reject(request, HTTPD_400_BAD_REQUEST);
    const auto started = xTaskGetTickCount();
    for (size_t offset = 0; offset < sizeof(ticket);)
    {
        const int count = httpd_req_recv(request, ticket + offset, sizeof(ticket) - offset);
        if (count <= 0 || xTaskGetTickCount() - started >= pdMS_TO_TICKS(2000))
            return reject(request, HTTPD_408_REQ_TIMEOUT);
        offset += size_t(count);
    }
    const std::string_view value(ticket, sizeof(ticket));
    if (value.find_first_not_of("0123456789abcdef") != std::string_view::npos)
        return reject(request, HTTPD_400_BAD_REQUEST);
    httpd_resp_set_status(request, releaseService::lanInstall(value) ? "202 Accepted" : "409 Conflict");
    httpd_resp_set_hdr(request, "Cache-Control", "no-store");
    return httpd_resp_send(request, nullptr, 0);
}

esp_err_t firmwareCheck(httpd_req_t *request)
{
    if (!authorized(request))
        return reject(request, HTTPD_401_UNAUTHORIZED);
    if (request->content_len)
        return reject(request, HTTPD_400_BAD_REQUEST);

    // Receipt does not guarantee a scan.
    releaseService::lanCheck();
    httpd_resp_set_status(request, "202 Accepted");
    httpd_resp_set_hdr(request, "Cache-Control", "no-store");
    return httpd_resp_send(request, nullptr, 0);
}

bool registerRoutes()
{
    httpd_register_err_handler(server, HTTPD_404_NOT_FOUND, noRoute);
    httpd_register_err_handler(server, HTTPD_405_METHOD_NOT_ALLOWED, noRoute);
    httpd_uri_t route{};
    route.uri = "/v3/session";
    route.method = HTTP_POST;
    route.handler = openSession;
    if (httpd_register_uri_handler(server, &route) != ESP_OK)
        return false;
    route.uri = "/v3/command";
    route.handler = command;
    if (httpd_register_uri_handler(server, &route) != ESP_OK)
        return false;
    route.uri = "/v3/status";
    route.method = HTTP_GET;
    route.handler = status;
    if (httpd_register_uri_handler(server, &route) != ESP_OK)
        return false;
    route.uri = "/v3/firmware";
    route.handler = firmwareStatus;
    if (httpd_register_uri_handler(server, &route) != ESP_OK)
        return false;
    route.method = HTTP_POST;
    route.handler = firmwareInstall;
    if (httpd_register_uri_handler(server, &route) != ESP_OK)
        return false;
    route.uri = "/v3/firmware/check";
    route.handler = firmwareCheck;
    return httpd_register_uri_handler(server, &route) == ESP_OK;
}

void advertise(const char *name, const char *factoryId)
{
    if (mdns_init() != ESP_OK)
        return;
    mdns_txt_item_t txt[]{{"id", factoryId}};
    advertised = mdns_hostname_set(name) == ESP_OK &&
                 mdns_service_add(name, service, transport, port, txt, 1) == ESP_OK;
    if (!advertised)
        mdns_free(); // Leave HTTPS available by IP and retry discovery later.
}
} // namespace

bool identityCorrupt() { return corrupt.load(); }

void persistIdentity()
{
    if (identitySave == Save::Pending)
        identitySave = save(candidate) ? Save::Saved : Save::Failed;
}

EnrollmentState enroll(Enrollment &out)
{
    out = {};
    const auto saved = identitySave.load();
    if (saved == Save::Pending)
        return EnrollmentState::Pending;
    if (saved == Save::Failed)
    {
        identitySave = Save::Idle;
        return EnrollmentState::Retry;
    }
    if (saved == Save::Saved)
    {
        identitySave = Save::Idle;
        pendingSave = false;
    }
    const auto status = load();
    if (status == Stored::Corrupt || (status == Stored::Missing && corrupt))
    {
        mbedtls_platform_zeroize(&credentials, sizeof(credentials));
        mbedtls_platform_zeroize(&candidate, sizeof(candidate));
        pendingSave = false;
        return EnrollmentState::Corrupt;
    }
    bool ready = false;
    if (status != Stored::Retry)
    {
        if (status == Stored::Missing)
        {
            if (!pendingSave)
                pendingSave = generate(candidate);
        }
        else if (status == Stored::Unmarked || pendingSave)
        {
            // Prefer any complete record already on flash, including after an ambiguous commit.
            candidate = credentials;
            pendingSave = true;
        }
        if (pendingSave)
        {
            mbedtls_platform_zeroize(&credentials, sizeof(credentials));
            identitySave = Save::Pending;
            return EnrollmentState::Pending;
        }
        else
            ready = status == Stored::Ready;
    }
    bool enrolled = false;
    if (ready)
    {
#if MBEDTLS_VERSION_MAJOR >= 3
        enrolled = mbedtls_sha256(credentials.certificate(), credentials.certSize, out.certificateSha256.data(), 0) == 0;
#else
        enrolled = mbedtls_sha256_ret(credentials.certificate(), credentials.certSize, out.certificateSha256.data(), 0) == 0;
#endif
        if (enrolled)
            encodeBearer(credentials, out.bearer);
        corrupt = false;
    }
    mbedtls_platform_zeroize(&credentials, sizeof(credentials));
    if (!pendingSave)
        mbedtls_platform_zeroize(&candidate, sizeof(candidate));
    return enrolled ? EnrollmentState::Ready : EnrollmentState::Retry;
}

bool authorized(httpd_req_t *request)
{
    std::array<char, bearerPrefix.size() + expectedBearer.size()> header{};
    const bool match = httpd_req_get_hdr_value_len(request, "Authorization") == header.size() - 1 &&
                       httpd_req_get_hdr_value_str(request, "Authorization", header.data(), header.size()) == ESP_OK &&
                       std::string_view(header.data(), bearerPrefix.size()) == bearerPrefix &&
                       mbedtls_ct_memcmp(header.data() + bearerPrefix.size(), expectedBearer.data(), expectedBearer.size() - 1) == 0;
    mbedtls_platform_zeroize(header.data(), header.size());
    return match;
}

void poll(const char *name, const char *factoryId, uint32_t now)
{
    if (advertised || (attempted && now - lastAttempt < 5000))
        return;
    attempted = true;
    lastAttempt = now;
    if (!server)
    {
        const auto loaded = load();
        if (loaded != Stored::Ready || pendingSave)
        {
            mbedtls_platform_zeroize(&credentials, sizeof(credentials));
            return;
        }
        corrupt = false;
        encodeBearer(credentials, expectedBearer);
        httpd_ssl_config_t config = HTTPD_SSL_CONFIG_DEFAULT();
        config.transport_mode = HTTPD_SSL_TRANSPORT_SECURE;
        config.port_secure = port;
        config.httpd.core_id = 0;
        config.httpd.max_open_sockets = 1;
        config.httpd.recv_wait_timeout = 2;
        config.httpd.send_wait_timeout = 2;
        config.tls_handshake_timeout_ms = 2000;
        config.servercert = credentials.certificate();
        config.servercert_len = credentials.certSize;
        config.prvtkey_pem = credentials.privateKey();
        config.prvtkey_len = credentials.keySize;
        const auto started = httpd_ssl_start(&server, &config); // ESP-IDF copies the DER buffers.
        mbedtls_platform_zeroize(&credentials, sizeof(credentials));
        if (started != ESP_OK)
        {
            appLog("LAN", "HTTPS server unavailable");
            mbedtls_platform_zeroize(expectedBearer.data(), expectedBearer.size());
            return;
        }
        routesReady = registerRoutes();
        if (routesReady)
            enableCommands(true);
    }
    if (routesReady)
        advertise(name, factoryId);
    else
    {
        appLog("LAN", "HTTPS routes unavailable");
        stop();
        attempted = true;
    }
}

void stop()
{
    enableCommands(false);
    routesReady = false;
    if (advertised)
    {
        mdns_free();
        advertised = false;
    }
    if (server)
    {
        if (httpd_ssl_stop(server) != ESP_OK)
        {
            appLog("LAN", "Could not stop HTTPS");
            return; // The TLS task may still be checking the bearer.
        }
        server = nullptr;
        sessionToken = 0;
        dropPending(); // The HTTP task may have been posting while shutdown began.
        mbedtls_platform_zeroize(expectedBearer.data(), expectedBearer.size());
    }
    attempted = false;
}
}
