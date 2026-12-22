#include "network/Lan.h"
#include "network/LanCommands.h"
#include "protocol/Published.h"
#include <esp_https_server.h>
#include "ota/ReleaseService.h"
#include <esp_timer.h>
#include <mdns.h>
#include <mbedtls/entropy.h>
#include <nvs.h>
#include <algorithm>
#include <cassert>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

using namespace std::string_view_literals;

namespace
{
enum class Failure { None, ReadOpen, WriteOpen, Read, BlobType, MarkerRead, MarkerType, Write, Mark,
                     Commit, CommitPublished, TlsStart, TlsStop,
                     MdnsInit, MdnsHostname, MdnsService, HeaderRead, BodyRead, SlowBody };
Failure fail;
std::vector<uint8_t> stored, pending, tlsCert, tlsKey;
uint8_t issued, pendingIssued;
bool namespaceCreated;
unsigned writes, starts, discoveries;
bool serving, mdnsRunning, published;
httpd_ssl_config_t tls;
std::array<httpd_err_handler_func_t, 3> handlers;
std::vector<httpd_uri_t> routes;
int failRoute = -1;
Published snapshot{};
bool snapshotReady;
unsigned snapshotReads;
bool commandEnabled;
bool commandBusy;
bool commandPending;
bool timeout;
unsigned submitted;
uint32_t lastNonce;
uint32_t replyAt;
protocol::Request lastRequest;
const char *name = "BrewPilot-S27-0001ABCDEF23";
}

void appLog(const char *, const char *, ...) {}
static constexpr std::string_view installTicket = "0123456789abcdef0123456789abcdef";
static unsigned releaseInstalls;
static unsigned releaseChecks;
std::string releaseService::lanStatus() { return R"({"installed_version":"v1.0.0","ready":false})"; }
void releaseService::lanCheck() { ++releaseChecks; }
bool releaseService::lanInstall(std::string_view ticket)
{
    if (ticket != installTicket || releaseInstalls)
        return false;
    ++releaseInstalls;
    return true;
}
bool latestSnapshot(Published &out)
{
    ++snapshotReads;
    out = snapshot;
    return snapshotReady;
}

void lan::enableCommands(bool available) { commandEnabled = available; }
bool lan::submit(uint32_t token, const protocol::Request &request)
{
    assert(commandEnabled && !commandPending);
    if (commandBusy)
        return false;
    ++submitted;
    lastNonce = token;
    lastRequest = request;
    replyAt = millis() + 3;
    commandPending = true;
    return true;
}
bool lan::receive(protocol::Reply &reply)
{
    assert(commandPending);
    if (timeout || millis() < replyAt)
        return false;
    commandPending = false;
    reply = protocol::replyTo(lastRequest, protocol::token(lastRequest) == lastNonce ? protocol::Result::Ok : protocol::Result::Stale);
    return true;
}
void lan::dropPending() { commandPending = false; }

esp_err_t nvs_open(const char *name, nvs_open_mode_t mode, nvs_handle_t *out)
{
    assert(name == "lan"sv);
    if (mode == NVS_READONLY && !namespaceCreated && fail != Failure::ReadOpen)
        return ESP_ERR_NVS_NOT_FOUND;
    if (fail == (mode == NVS_READONLY ? Failure::ReadOpen : Failure::WriteOpen))
        return ESP_FAIL;
    if (mode == NVS_READWRITE)
        namespaceCreated = true;
    *out = 1;
    return ESP_OK;
}

esp_err_t nvs_get_blob(nvs_handle_t, const char *key, void *out, size_t *size)
{
    assert(key == "identity"sv);
    if (fail == Failure::Read)
        return ESP_FAIL;
    if (fail == Failure::BlobType)
        return ESP_ERR_NVS_TYPE_MISMATCH;
    if (stored.empty())
        return ESP_ERR_NVS_NOT_FOUND;
    if (*size < stored.size())
        return ESP_ERR_NVS_INVALID_LENGTH;
    *size = stored.size();
    std::memcpy(out, stored.data(), stored.size());
    return ESP_OK;
}

esp_err_t nvs_get_u8(nvs_handle_t, const char *key, uint8_t *out)
{
    assert(key == "issued"sv);
    if (fail == Failure::MarkerRead)
        return ESP_FAIL;
    if (fail == Failure::MarkerType)
        return ESP_ERR_NVS_TYPE_MISMATCH;
    if (!issued)
        return ESP_ERR_NVS_NOT_FOUND;
    *out = issued;
    return ESP_OK;
}

esp_err_t nvs_set_blob(nvs_handle_t, const char *key, const void *data, size_t size)
{
    assert(key == "identity"sv && size == 680);
    if (fail == Failure::Write)
        return ESP_FAIL;
    const auto bytes = static_cast<const uint8_t *>(data);
    pending.assign(bytes, bytes + size);
    return ESP_OK;
}

esp_err_t nvs_set_u8(nvs_handle_t, const char *key, uint8_t value)
{
    assert(key == "issued"sv && value == 1);
    if (fail == Failure::Mark)
        return ESP_FAIL;
    pendingIssued = value;
    return ESP_OK;
}

esp_err_t nvs_commit(nvs_handle_t)
{
    if (fail == Failure::Commit)
        return ESP_FAIL;
    stored = pending;
    issued = pendingIssued;
    if (fail == Failure::CommitPublished)
        return ESP_FAIL;
    ++writes;
    return ESP_OK;
}

void nvs_close(nvs_handle_t) { pending.clear(); pendingIssued = 0; }

esp_err_t httpd_ssl_start(httpd_handle_t *handle, httpd_ssl_config_t *config)
{
    assert(!serving && !published);
    assert(config->transport_mode == HTTPD_SSL_TRANSPORT_SECURE && config->port_secure == 443);
    assert(config->httpd.max_open_sockets == 1 && config->tls_handshake_timeout_ms == 2000);
    ++starts;
    if (fail == Failure::TlsStart)
        return ESP_FAIL;
    *handle = &tls;
    tls = *config;
    tlsCert.assign(tls.servercert, tls.servercert + tls.servercert_len);
    tlsKey.assign(tls.prvtkey_pem, tls.prvtkey_pem + tls.prvtkey_len);
    tls.servercert = tlsCert.data();
    tls.prvtkey_pem = tlsKey.data();
    serving = true;
    return ESP_OK;
}

esp_err_t httpd_ssl_stop(httpd_handle_t handle)
{
    assert(handle == &tls && serving && !published);
    if (fail == Failure::TlsStop)
        return ESP_FAIL;
    serving = false;
    handlers = {};
    routes.clear();
    return ESP_OK;
}

esp_err_t httpd_register_err_handler(httpd_handle_t handle, httpd_err_code_t error, httpd_err_handler_func_t handler)
{
    assert(handle == &tls && serving && !published);
    handlers[error] = handler;
    return ESP_OK;
}

esp_err_t httpd_register_uri_handler(httpd_handle_t handle, const httpd_uri_t *route)
{
    assert(handle == &tls && serving && !published && !commandEnabled);
    if (int(routes.size()) == failRoute)
        return ESP_FAIL;
    routes.push_back(*route);
    return ESP_OK;
}

esp_err_t mdns_init()
{
    assert(serving && !mdnsRunning && handlers[HTTPD_404_NOT_FOUND] && handlers[HTTPD_405_METHOD_NOT_ALLOWED] &&
           routes.size() == 6 && commandEnabled);
    mdnsRunning = fail != Failure::MdnsInit;
    return mdnsRunning ? ESP_OK : ESP_FAIL;
}

void mdns_free()
{
    assert(mdnsRunning && serving);
    mdnsRunning = published = false;
}

esp_err_t mdns_hostname_set(const char *host)
{
    assert(mdnsRunning && host == std::string_view(name));
    return fail == Failure::MdnsHostname ? ESP_FAIL : ESP_OK;
}

esp_err_t mdns_service_add(const char *instance, const char *type, const char *transport, uint16_t port,
                           mdns_txt_item_t *txt, size_t size)
{
    assert(mdnsRunning && !published);
    assert(instance == std::string_view(name) && type == "_brewpilot"sv && transport == "_tcp"sv && port == 443);
    assert(size == 1 && txt->key == "id"sv && txt->value == "0001ABCDEF23"sv);
    if (fail == Failure::MdnsService)
        return ESP_FAIL;
    published = true;
    ++discoveries;
    return ESP_OK;
}

size_t httpd_req_get_hdr_value_len(httpd_req_t *request, const char *field)
{
    assert(field == "Authorization"sv);
    return request->auth.size();
}

esp_err_t httpd_req_get_hdr_value_str(httpd_req_t *request, const char *field, char *out, size_t size)
{
    assert(field == "Authorization"sv);
    const auto &value = request->auth;
    if (fail == Failure::HeaderRead || value.empty() || size <= value.size())
        return ESP_FAIL;
    std::memcpy(out, value.c_str(), value.size() + 1);
    return ESP_OK;
}

esp_err_t httpd_resp_set_hdr(httpd_req_t *request, const char *field, const char *value)
{
    if (field == "WWW-Authenticate"sv)
    {
        assert(value == "Bearer"sv);
        request->challenge = true;
    }
    else
    {
        assert(field == "Cache-Control"sv && value == "no-store"sv);
        request->noStore = true;
    }
    return ESP_OK;
}

esp_err_t httpd_resp_send_err(httpd_req_t *request, httpd_err_code_t error, const char *message)
{
    assert(!message);
    request->result = error;
    return ESP_OK;
}

int httpd_req_recv(httpd_req_t *request, char *out, size_t length)
{
    if (fail == Failure::BodyRead)
        return -1;
    if (fail == Failure::SlowBody)
        testMillis += 500; // Each fragment arrives in time, but the body as a whole does not.
    const auto count = std::min(size_t(3), length);
    assert(request->offset + count <= request->body.size());
    std::memcpy(out, request->body.data() + request->offset, count);
    request->offset += count;
    return int(count);
}

esp_err_t httpd_resp_set_type(httpd_req_t *request, const char *type)
{
    assert(type == "application/octet-stream"sv || type == "application/json"sv);
    request->binary = true;
    return ESP_OK;
}

esp_err_t httpd_resp_set_status(httpd_req_t *request, const char *code)
{
    assert(code == "503 Service Unavailable"sv || code == "202 Accepted"sv || code == "409 Conflict"sv);
    request->statusCode = std::atoi(code);
    return ESP_OK;
}

esp_err_t httpd_resp_send(httpd_req_t *request, const char *data, size_t size)
{
    if (size)
    {
        assert(request->binary && request->noStore);
        request->reply.assign(data, data + size);
    }
    return ESP_OK;
}

namespace
{
void expectResponse(std::string auth, httpd_err_code_t expected)
{
    httpd_req_t request{std::move(auth)};
    assert(handlers[HTTPD_404_NOT_FOUND](&request, HTTPD_404_NOT_FOUND) == ESP_FAIL);
    assert(request.result == expected && request.challenge == (expected == HTTPD_401_UNAUTHORIZED));
}

void testRoutes(const std::string &auth, const std::string &wrong)
{
    assert(routes[0].uri == "/v3/session"sv && routes[0].method == HTTP_POST);
    assert(routes[1].uri == "/v3/command"sv && routes[1].method == HTTP_POST);
    assert(routes[2].uri == "/v3/status"sv && routes[2].method == HTTP_GET);
    assert(routes[3].uri == "/v3/firmware"sv && routes[3].method == HTTP_GET);
    assert(routes[4].uri == "/v3/firmware"sv && routes[4].method == HTTP_POST);
    assert(routes[5].uri == "/v3/firmware/check"sv && routes[5].method == HTTP_POST);
    for (const auto &route : routes)
    {
        httpd_req_t denied{wrong, {42}};
        assert(route.handler(&denied) == ESP_FAIL && denied.result == HTTPD_401_UNAUTHORIZED && denied.challenge);
        assert(!denied.offset && denied.reply.empty());
    }
    assert(!snapshotReads && !submitted);
    for (int i : {0, 2, 3, 5})
    {
        httpd_req_t withBody{auth, {42}};
        assert(routes[i].handler(&withBody) == ESP_FAIL && withBody.result == HTTPD_400_BAD_REQUEST);
    }

    httpd_req_t firmware{auth};
    assert(routes[3].handler(&firmware) == ESP_OK && firmware.noStore &&
           std::string(firmware.reply.begin(), firmware.reply.end()) == releaseService::lanStatus());
    httpd_req_t unauthorizedCheck{wrong};
    assert(routes[5].handler(&unauthorizedCheck) == ESP_FAIL && unauthorizedCheck.result == HTTPD_401_UNAUTHORIZED);
    assert(!releaseChecks && !releaseInstalls);
    httpd_req_t check{auth};
    assert(routes[5].handler(&check) == ESP_OK && check.statusCode == 202 && check.noStore && check.reply.empty());
    assert(releaseChecks == 1 && !releaseInstalls);
    httpd_req_t shortTicket{auth, {'a'}};
    assert(routes[4].handler(&shortTicket) == ESP_FAIL && shortTicket.result == HTTPD_400_BAD_REQUEST);
    httpd_req_t malformedTicket{auth, std::vector<uint8_t>(32, 'G')};
    assert(routes[4].handler(&malformedTicket) == ESP_FAIL && malformedTicket.result == HTTPD_400_BAD_REQUEST);
    const std::vector<uint8_t> ticket(installTicket.begin(), installTicket.end());
    for (auto fault : {Failure::BodyRead, Failure::SlowBody})
    {
        httpd_req_t interrupted{auth, ticket};
        fail = fault;
        assert(routes[4].handler(&interrupted) == ESP_FAIL && interrupted.result == HTTPD_408_REQ_TIMEOUT && !releaseInstalls);
        assert(interrupted.offset == (fault == Failure::SlowBody ? 12 : 0));
    }
    fail = Failure::None;
    httpd_req_t install{auth, ticket};
    assert(routes[4].handler(&install) == ESP_OK && install.statusCode == 202 && install.noStore && install.reply.empty());
    httpd_req_t replay{auth, ticket};
    assert(routes[4].handler(&replay) == ESP_OK && replay.statusCode == 409 && replay.reply.empty() && releaseInstalls == 1);

    httpd_req_t status{auth};
    assert(routes[2].handler(&status) == ESP_FAIL && status.statusCode == 503);
    testMillis = 0x12435U;
    snapshotReady = true;
    snapshot.machine = {0b00011101, 4, {6, 11, 300, 455, true}, {6, 255, 65537, 1599}, false, true};
    const auto bleBytes = telemetry::encode(snapshot.machine, esp_timer_get_time() / 1000000);
    httpd_req_t dashboard{auth};
    assert(routes[2].handler(&dashboard) == ESP_OK && dashboard.reply.size() == 20);
    assert(std::equal(bleBytes.begin(), bleBytes.end(), dashboard.reply.begin()));
    assert(dashboard.reply[0] == 2 && dashboard.reply[1] == 0x1d && dashboard.reply[4] == 0xa4 &&
           dashboard.reply[5] == 11 && dashboard.reply[6] == 255);

    httpd_req_t empty{auth};
    httpd_req_t big{auth, std::vector<uint8_t>(173)};
    assert(routes[1].handler(&empty) == ESP_FAIL && empty.result == HTTPD_400_BAD_REQUEST);
    assert(routes[1].handler(&big) == ESP_FAIL && big.result == HTTPD_413_CONTENT_TOO_LARGE);
    assert(!empty.offset && !big.offset && !submitted);

    httpd_req_t session{auth};
    assert(routes[0].handler(&session) == ESP_OK);
    assert((session.reply == std::vector<uint8_t>{2, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0}));
    httpd_req_t observingPhone{auth};
    assert(routes[2].handler(&observingPhone) == ESP_OK && !submitted);
    const std::vector<uint8_t> payload{2, 15, 1, 0, 0, 0, 7, 0, 0, 0, 0x11, 0x22, 0x33, 0x44};
    for (auto fault : {Failure::BodyRead, Failure::SlowBody})
    {
        httpd_req_t failure{auth, payload};
        fail = fault;
        assert(routes[1].handler(&failure) == ESP_FAIL && failure.result == HTTPD_408_REQ_TIMEOUT && !submitted);
        assert(failure.offset == (fault == Failure::SlowBody ? 12 : 0));
    }
    fail = Failure::None;
    httpd_req_t command{auth, payload};
    assert(routes[1].handler(&command) == ESP_OK && submitted == 1 && lastNonce == 1);
    assert(lastRequest.size == payload.size() && std::equal(payload.begin(), payload.end(), lastRequest.bytes.begin()));
    assert((command.reply == std::vector<uint8_t>{2, 15, 1, 0, 0, 0, 7, 0, 0, 0, 0}));

    commandBusy = true;
    httpd_req_t busy{auth, payload};
    assert(routes[1].handler(&busy) == ESP_FAIL && busy.statusCode == 503 && submitted == 1);
    commandBusy = false;
    timeout = true;
    httpd_req_t delayed{auth, payload};
    assert(routes[1].handler(&delayed) == ESP_FAIL && delayed.statusCode == 503 && !commandPending && submitted == 2);
    timeout = false;

    httpd_req_t renewed{auth};
    httpd_req_t stale{auth, payload};
    assert(routes[0].handler(&renewed) == ESP_OK && renewed.reply.at(2) == 2);
    assert(routes[1].handler(&stale) == ESP_OK && stale.reply.at(10) == uint8_t(protocol::Result::Stale));
}

void verifyTlsMaterial(const lan::Enrollment &enrollment)
{
    mbedtls_x509_crt certificate;
    mbedtls_pk_context key;
    mbedtls_x509_crt_init(&certificate);
    mbedtls_pk_init(&key);
    assert(mbedtls_x509_crt_parse_der(&certificate, tls.servercert, tls.servercert_len) == 0);
    assert(mbedtls_pk_can_do(&certificate.pk, MBEDTLS_PK_ECKEY));
    std::array<uint8_t, 32> presented{};
#if MBEDTLS_VERSION_MAJOR >= 3
    mbedtls_entropy_context entropy;
    mbedtls_entropy_init(&entropy);
    assert(mbedtls_pk_parse_key(&key, tls.prvtkey_pem, tls.prvtkey_len, nullptr, 0, mbedtls_entropy_func, &entropy) == 0);
    assert(mbedtls_pk_check_pair(&certificate.pk, &key, mbedtls_entropy_func, &entropy) == 0);
    mbedtls_entropy_free(&entropy);
    assert(mbedtls_sha256(tls.servercert, tls.servercert_len, presented.data(), 0) == 0);
#else
    assert(mbedtls_pk_parse_key(&key, tls.prvtkey_pem, tls.prvtkey_len, nullptr, 0) == 0);
    assert(mbedtls_pk_check_pair(&certificate.pk, &key) == 0);
    assert(mbedtls_sha256_ret(tls.servercert, tls.servercert_len, presented.data(), 0) == 0);
#endif
    assert(presented == enrollment.certificateSha256);
    mbedtls_pk_free(&key);
    mbedtls_x509_crt_free(&certificate);
}
}

int main()
{
    using namespace lan;
    const auto enroll = [](Enrollment &out) {
        const auto before = writes;
        const auto status = lan::enroll(out);
        if (status != EnrollmentState::Pending)
            return status;
        assert(lan::enroll(out) == EnrollmentState::Pending && writes == before && !out.bearer[0]);
        persistIdentity(); // Only the simulated safe machine pass performs the write.
        return lan::enroll(out);
    };
    const uint8_t mac[]{0x00, 0x01, 0xAB, 0xCD, 0xEF, 0x23};
    const auto id = telemetry::factoryId(mac);
    const auto poll = [&](uint32_t now) { lan::poll(name, id.data(), now); };
    uint32_t now = UINT32_MAX - 1000;
    poll(now);
    persistIdentity(); // An idle machine pass without an enrollment must leave NVS alone.
    assert(!writes && !starts && !published);
    stop(); // Wi-Fi can go away before enrollment or a TLS listener exists.
    poll(now);
    assert(!starts && !published);

    Enrollment first{};
    for (auto call : {cryptoFaults::Seed, cryptoFaults::Random, cryptoFaults::Setup, cryptoFaults::Key,
                      cryptoFaults::Serial, cryptoFaults::Subject, cryptoFaults::Issuer, cryptoFaults::Validity,
                      cryptoFaults::KeyUsage, cryptoFaults::CertDer, cryptoFaults::KeyDer})
    {
        cryptoFaults::next = call;
        cryptoFaults::skip = 0;
        assert(enroll(first) == EnrollmentState::Retry && !writes && first.bearer[0] == '\0');
    }
    for (auto call : {cryptoFaults::Random, cryptoFaults::Serial})
    {
        if (MBEDTLS_VERSION_MAJOR >= 3 && call == cryptoFaults::Serial)
            continue;
        cryptoFaults::next = call;
        cryptoFaults::skip = 1;
        assert(enroll(first) == EnrollmentState::Retry && !writes);
    }
    // A read outage after a failed write must also retain the unsaved candidate.
    for (auto fault : {Failure::WriteOpen, Failure::ReadOpen, Failure::Write, Failure::Mark, Failure::Commit, Failure::CommitPublished})
    {
        fail = fault;
        assert(enroll(first) == EnrollmentState::Retry && !writes && first.bearer[0] == '\0' && !identityCorrupt());
        if (fault == Failure::WriteOpen)
        {
            cryptoFaults::next = cryptoFaults::Seed; // Further saves must not attempt another seed.
            cryptoFaults::skip = 0;
        }
    }
    const auto unacknowledged = stored;
    assert(!unacknowledged.empty());
    stop(); // Reset the poll timer before checking the published but unconfirmed candidate.
    poll(now);
    assert(!starts && !published);
    fail = Failure::None;
    assert(enroll(first) == EnrollmentState::Ready && writes == 1 && stored == unacknowledged &&
           std::strlen(first.bearer.data()) == 64 && cryptoFaults::next == cryptoFaults::Seed);
    Enrollment again{};
    cryptoFaults::next = cryptoFaults::Hash;
    cryptoFaults::skip = 0;
    assert(enroll(again) == EnrollmentState::Retry && again.bearer[0] == '\0');
    assert(enroll(again) == EnrollmentState::Ready && writes == 1 && again.bearer == first.bearer && again.certificateSha256 == first.certificateSha256);

    poll(now + 4999);
    assert(!starts);
    fail = Failure::TlsStart;
    poll(now += 5000);
    assert(starts == 1 && !serving && !published);
    poll(now + 1);
    assert(starts == 1);
    for (failRoute = 0; failRoute != 6; ++failRoute)
    {
        fail = Failure::None;
        poll(now += 5000);
        assert(!serving && !published && !commandEnabled);
    }
    failRoute = -1;
    for (auto fault : {Failure::MdnsInit, Failure::MdnsHostname, Failure::MdnsService, Failure::None})
    {
        fail = fault;
        now += 5000;
        poll(now);
        assert(serving && starts == 8 && published == (fault == Failure::None));
    }
    poll(now + 5000);
    assert(discoveries == 1);
    verifyTlsMaterial(first);

    const std::string auth = std::string("Bearer ") + first.bearer.data();
    auto wrong = auth;
    wrong.back() = wrong.back() == '0' ? '1' : '0';
    expectResponse({}, HTTPD_401_UNAUTHORIZED);
    expectResponse(wrong, HTTPD_401_UNAUTHORIZED);
    expectResponse(auth + "0", HTTPD_401_UNAUTHORIZED);
    expectResponse("Digest " + auth.substr(7), HTTPD_401_UNAUTHORIZED);
    fail = Failure::HeaderRead;
    expectResponse(auth, HTTPD_401_UNAUTHORIZED);
    fail = Failure::None;
    expectResponse(auth, HTTPD_404_NOT_FOUND);
    testRoutes(auth, wrong);

    fail = Failure::TlsStop;
    stop();
    assert(serving && !mdnsRunning);
    fail = Failure::None;
    stop();
    assert(!serving && !mdnsRunning);
    name = "Front-counter";
    poll(now); // The service name changed; the TXT id and TLS identity did not.
    assert(serving && published && discoveries == 2);
    verifyTlsMaterial(first);
    expectResponse(auth, HTTPD_404_NOT_FOUND);
    httpd_req_t oldSession{auth, {2, 1, 2, 0, 0, 0, 1, 0, 0, 0}};
    assert(routes[1].handler(&oldSession) == ESP_OK && lastNonce == 0 && oldSession.reply.at(10) == uint8_t(protocol::Result::Stale));
    stop();

    const auto valid = stored;
    // A corrupt record should neither start a server nor silently replace a machine's credentials.
    const auto refusesRecord = [&] {
        const auto before = stored;
        assert(enroll(again) == EnrollmentState::Corrupt && identityCorrupt() && writes == 1 && stored == before);
        poll(now += 5000);
        assert(!serving && !published);
    };
    stored.clear(); // The surviving issued marker prevents rotation when NVS loses the blob.
    refusesRecord();
    issued = 0; // The current boot still remembers the fault even if both keys disappear.
    refusesRecord();
    issued = 1;
    stored = valid;
    stored.push_back(0);
    refusesRecord();
    stored = valid;
    stored.pop_back();
    refusesRecord();
    stored = valid;
    stored[0] = 2; // Unsupported version.
    refusesRecord();
    for (auto lengthOffset : {4, 6}) // DER certificate and key lengths.
    {
        stored = valid;
        std::fill_n(stored.begin() + lengthOffset, 2, 0);
        refusesRecord();
        stored[lengthOffset + 1] = 0xff;
        refusesRecord();
    }
    stored = valid;
    for (auto fault : {Failure::BlobType, Failure::MarkerType})
    {
        fail = fault;
        refusesRecord();
    }
    fail = Failure::None;
    issued = 2;
    refusesRecord();
    issued = 0;
    poll(now += 5000);
    assert(!serving && writes == 1);
    assert(enroll(again) == EnrollmentState::Ready && stored == valid && writes == 2 && issued == 1 && !identityCorrupt());
    for (auto fault : {Failure::Read, Failure::MarkerRead})
    {
        fail = fault;
        assert(enroll(again) == EnrollmentState::Retry && !identityCorrupt() && writes == 2);
    }
    fail = Failure::None;
    stored.clear(); // Another machine's empty NVS.
    issued = 0;
    assert(enroll(again) == EnrollmentState::Ready && writes == 3 && again.bearer != first.bearer && again.certificateSha256 != first.certificateSha256);
    poll(now + 5000);
    verifyTlsMaterial(again);
    expectResponse(auth, HTTPD_401_UNAUTHORIZED);
    stop();
}
