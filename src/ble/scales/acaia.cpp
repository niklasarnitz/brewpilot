#include "acaia.h"
#include <limits>
#include <cstring>
#include <utility>

/**
* Structure inside each packet.
* Checksums are calculated over Payload.
* ---------------------------------------------------------------
* |  0xEF  |  0xDD  |  0x00 |  0x00   | ....... | 0x00   | 0x00
* ---------------------------------------------------------------
* |     Header      |  Mesg |      Payload      |    Checksum
* |  byte1 |  byte2 |  Type | Length  |   Data  | byte1   | byte2
* ---------------------------------------------------------------
*/

enum class AcaiaHeader : uint8_t {
  HEADER1 = 0xEF,
  HEADER2 = 0xDD,
};

const uint8_t WEIGHT_EVENT = 0x05;

const size_t HEADER_LENGTH = 3;
const size_t CHECKSUM_LENGTH = 2;
const size_t MIN_MESSAGE_LENGTH = HEADER_LENGTH + CHECKSUM_LENGTH + 1;

const NimBLEUUID serviceUUID("49535343-fe7d-4ae5-8fa9-9fafd205e455");
const NimBLEUUID weightCharacteristicUUID("49535343-1e4d-4bd9-ba61-23c647249616");
const NimBLEUUID commandCharacteristicUUID("49535343-8841-43f4-a8d4-ecbe34729bb3");

const NimBLEUUID oldServiceUUID("00001820-0000-1000-8000-00805f9b34fb");
const NimBLEUUID oldCharacteristicUUID("00002a80-0000-1000-8000-00805f9b34fb");

//-----------------------------------------------------------------------------------/
//---------------------------        PUBLIC       -----------------------------------/
//-----------------------------------------------------------------------------------/
AcaiaScales::AcaiaScales(const DiscoveredDevice& device) : RemoteScales(device) {}

bool AcaiaScales::connect() {
  if (RemoteScales::clientIsConnected()) {
    return true;
  }

  bool result = RemoteScales::clientConnect();
  if (!result) {
    RemoteScales::clientCleanup();
    return false;
  }

  return performConnectionHandshake();
}

void AcaiaScales::disconnect() {
  RemoteScales::clientCleanup();
}

bool AcaiaScales::isConnected() {
  return RemoteScales::clientIsConnected();
}

void AcaiaScales::update() {
  sendHeartbeat();
}

bool AcaiaScales::tare() {
  if (!isConnected()) return false;
  uint8_t payload[] = { 0x00 };
  if (!sendMessage(AcaiaMessageType::TARE, payload, sizeof(payload))) return false;
  ++tareGeneration;
  return true;
};

//-----------------------------------------------------------------------------------/
//---------------------------       PRIVATE       -----------------------------------/
//-----------------------------------------------------------------------------------/
static void cleanupJunkData(std::vector<uint8_t>& dataBuffer);
static std::pair<uint8_t, uint8_t> calculateChecksum(const uint8_t* message, size_t length);

void AcaiaScales::notifyCallback(
  NimBLERemoteCharacteristic*,
  uint8_t* pData,
  size_t length,
  bool
) {
  if (!length) return;
  // Keep a partial frame in its original tare generation, including split unit reports.
  const auto incoming = tareGeneration.load();
  if (dataBuffer.empty()) frameGeneration = incoming;
  // Some 1820 scales deliver just the event payload and checksums.
  if (weightCharacteristic == commandCharacteristic && dataBuffer.empty() &&
      (length == 10 || length == 14) && pData[0] == length - 2 && pData[1] == 5)
    dataBuffer = {0xef, 0xdd, 0x0c};
  dataBuffer.insert(dataBuffer.end(), pData, pData + length);
  bool result = true;
  while (result) {
    const auto before = dataBuffer.size();
    result = decodeAndHandleNotification();
    if (dataBuffer.size() < before && dataBuffer.size() <= length) frameGeneration = incoming;
  }
}

bool AcaiaScales::decodeAndHandleNotification() {
  cleanupJunkData(dataBuffer);

  if (dataBuffer.size() < MIN_MESSAGE_LENGTH) {
    return false;
  }

  size_t messageLength = HEADER_LENGTH + dataBuffer[3] + CHECKSUM_LENGTH;
  if (messageLength > dataBuffer.size()) {
    return false;
  }

  uint8_t* payload = dataBuffer.data() + HEADER_LENGTH;
  size_t payloadLength = messageLength - (HEADER_LENGTH + CHECKSUM_LENGTH);

  auto checksumBytes = calculateChecksum(payload, payloadLength);
  if (checksumBytes.first != dataBuffer[messageLength - 2] || checksumBytes.second != dataBuffer[messageLength - 1]) {
    // The length byte may be the corrupt one. Drop only the header and resync.
    dataBuffer.erase(dataBuffer.begin(), dataBuffer.begin() + 2);
    return dataBuffer.size() >= MIN_MESSAGE_LENGTH;
  }

  AcaiaMessageType messageType = static_cast<AcaiaMessageType>(dataBuffer[2]);

  if (messageType == AcaiaMessageType::EVENT) {
    if (frameGeneration == tareGeneration.load()) handleScaleEventPayload(payload, payloadLength);
  }
  else if (messageType == AcaiaMessageType::STATUS) {
    handleScaleStatusPayload(payload, payloadLength);
  }

  //Remove processed data packet from the buffer.
  dataBuffer.erase(dataBuffer.begin(), dataBuffer.begin() + messageLength);
  return dataBuffer.size() >= MIN_MESSAGE_LENGTH;
}

void AcaiaScales::handleScaleEventPayload(const uint8_t* payload, size_t length) {
  if (length < 2 || payload[1] != WEIGHT_EVENT) return;
  if (!gramsConfirmed || (length != 8 && length != 12) || payload[6] > 4) return;
  RemoteScales::setWeight(decodeWeight(payload + 2));
}

void AcaiaScales::handleScaleStatusPayload(const uint8_t* payload, size_t length) {
  if (length < 3) return;
  gramsConfirmed = payload[2] == 2;
  if (!gramsConfirmed) setWeight(std::numeric_limits<float>::quiet_NaN());
}

// Bytes 0-2 are the little-endian value (de1app bluetooth.tcl acaia_decode_weight).
// pyacaia, aioacaia and Beanconqueror read only bytes 0-1. No source uses byte 3.
// Byte 4 is the number of decimals and bit 1 of byte 5 the sign.
float AcaiaScales::decodeWeight(const uint8_t* weightPayload) {
  float value = (weightPayload[2] << 16) | (weightPayload[1] << 8) | weightPayload[0];

  switch (weightPayload[4]) {
  case 1:
    value /= 10.0f;
    break;
  case 2:
    value /= 100.0f;
    break;
  case 3:
    value /= 1000.0f;
    break;
  case 4:
    value /= 10000.0f;
    break;
  }

  if (weightPayload[5] & 0x02) {
    value *= -1.0f;
  }

  return value;
}

bool AcaiaScales::performConnectionHandshake() {
  service = RemoteScales::clientGetService(oldServiceUUID);
  if (!service) service = RemoteScales::clientGetService(serviceUUID);
  if (!service) {
    clientCleanup();
    return false;
  }

  weightCharacteristic = service->getCharacteristic(oldCharacteristicUUID);
  if (weightCharacteristic) {
    commandCharacteristic = weightCharacteristic;
  }
  else {
    weightCharacteristic = service->getCharacteristic(weightCharacteristicUUID);
    commandCharacteristic = service->getCharacteristic(commandCharacteristicUUID);
  }

  if (weightCharacteristic == nullptr || commandCharacteristic == nullptr) {
    clientCleanup();
    return false;
  }

  if (!subscribeToNotifications()) return false;

  // Identify
  sendId();
  sendNotificationRequest();
  lastHeartbeat = millis();
  return true;
}

void AcaiaScales::sendId() {
  const uint8_t payload[] = { 0x2d,0x2d,0x2d,0x2d,0x2d,0x2d,0x2d,0x2d,0x2d,0x2d,0x2d,0x2d,0x2d,0x2d,0x2d };
  sendMessage(AcaiaMessageType::IDENTIFY, payload, 15, false);
}

void AcaiaScales::sendNotificationRequest() {
  uint8_t payload[] = { 0, 1, 1, 2, 2, 5, 3, 4 };
  sendEvent(payload, 8);
}

void AcaiaScales::sendEvent(const uint8_t* payload, size_t length) {
  auto bytes = std::make_unique<uint8_t[]>(length + 1);
  bytes[0] = static_cast<uint8_t>(length + 1);

  for (size_t i = 0; i < length; ++i) {
    bytes[i + 1] = payload[i] & 0xFF;
  }

  sendMessage(AcaiaMessageType::EVENT, bytes.get(), length + 1);
}

void AcaiaScales::sendHeartbeat() {
  if (!isConnected()) {
    return;
  }

  uint32_t now = millis();
  if (now - lastHeartbeat < 2000) {
    return;
  }

  uint8_t payload1[] = { 0x02,0x00 };
  sendMessage(AcaiaMessageType::SYSTEM, payload1, 2);
  sendNotificationRequest();
  uint8_t payload2[] = { 0x00 };
  sendMessage(AcaiaMessageType::HANDSHAKE, payload2, 1);
  lastHeartbeat = now;
}

bool AcaiaScales::subscribeToNotifications() {

  auto callback = [this](NimBLERemoteCharacteristic* characteristic, uint8_t* data, size_t length, bool isNotify) {
    notifyCallback(characteristic, data, length, isNotify);
    };

  if (!weightCharacteristic->canNotify() || !weightCharacteristic->subscribe(true, callback)) return false;

  if (commandCharacteristic != weightCharacteristic && commandCharacteristic->canNotify()) {
    commandCharacteristic->subscribe(true, callback);
  }
  return true;
}

bool AcaiaScales::sendMessage(AcaiaMessageType msgType, const uint8_t* payload, size_t length, bool waitResponse) {
  size_t messageSize = HEADER_LENGTH + length + CHECKSUM_LENGTH;
  auto bytes = std::make_unique<uint8_t[]>(messageSize);

  // Header
  bytes[0] = static_cast<uint8_t>(AcaiaHeader::HEADER1);
  bytes[1] = static_cast<uint8_t>(AcaiaHeader::HEADER2);
  bytes[2] = static_cast<uint8_t>(msgType);

  // Payload
  memcpy(bytes.get() + HEADER_LENGTH, payload, length);

  // Checksum
  auto checksums = calculateChecksum(payload, length);
  bytes[length + 3] = (checksums.first & 0xFF);
  bytes[length + 4] = (checksums.second & 0xFF);

  return commandCharacteristic->writeValue(bytes.get(), messageSize, waitResponse);
};

// Calculate the checksum for the payload of the message
static std::pair<uint8_t, uint8_t> calculateChecksum(const uint8_t* payload, size_t length) {
  uint8_t cksum1 = 0;
  uint8_t cksum2 = 0;

  for (size_t i = 0; i < length; i++) {
    if (i % 2 == 0) {
      cksum1 += payload[i];
    }
    else {
      cksum2 += payload[i];
    }
  }

  return { cksum1 & 0xFF, cksum2 & 0xFF };
}

// Discard junk data so that the first element of the buffer is the start of a message
static void cleanupJunkData(std::vector<uint8_t>& dataBuffer) {
  size_t start = 0;
  while (start < dataBuffer.size() &&
         (dataBuffer[start] != 0xef || (start + 1 < dataBuffer.size() && dataBuffer[start + 1] != 0xdd)))
    ++start;
  dataBuffer.erase(dataBuffer.begin(), dataBuffer.begin() + start);
}
