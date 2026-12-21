#include "bookoo.h"
#include <cstring>

/*
Handle protocol according to the spec found at
https://github.com/BooKooCode/OpenSource/blob/main/bookoo_mini_scale/protocols.md
*/
const size_t RECEIVE_PROTOCOL_LENGTH = 20;
const uint8_t PRODUCT_NUMBER = 0x03;
const uint8_t WEIGHT_MESSAGE = 0x0B;

const NimBLEUUID serviceUUID("0FFE");
const NimBLEUUID weightCharacteristicUUID("FF11");
const NimBLEUUID commandCharacteristicUUID("FF12");

//-----------------------------------------------------------------------------------/
//---------------------------        PUBLIC       -----------------------------------/
//-----------------------------------------------------------------------------------/
BookooScales::BookooScales(const DiscoveredDevice& device) : RemoteScales(device) {}

bool BookooScales::connect() {
  if (RemoteScales::clientIsConnected()) {
    return true;
  }

  bool result = RemoteScales::clientConnect(false);
  if (!result) {
    RemoteScales::clientCleanup();
    return false;
  }

  if (!performConnectionHandshake()) {
    return false;
  }
  return subscribeToNotifications();
}

void BookooScales::disconnect() {
  RemoteScales::clientCleanup();
}

bool BookooScales::isConnected() {
  return RemoteScales::clientIsConnected();
}

void BookooScales::update() {
  // FF11 streams continuously. No commands are needed to keep it alive.
}

bool BookooScales::tare() {
  if (!isConnected()) return false;
  uint8_t payload[6] = { 0x03, 0x0a, 0x01, 0x00, 0x00, 0x08 };
  return sendMessage(payload, sizeof(payload));
}

//-----------------------------------------------------------------------------------/
//---------------------------       PRIVATE       -----------------------------------/
//-----------------------------------------------------------------------------------/
void BookooScales::notifyCallback(
  NimBLERemoteCharacteristic*,
  uint8_t* dataBuffer,
  size_t messageLength,
  bool
) {
  if (messageLength != RECEIVE_PROTOCOL_LENGTH) return;

  if (dataBuffer[0] == PRODUCT_NUMBER && dataBuffer[1] == WEIGHT_MESSAGE) {
    // Checksum validation: XOR of Header1 ^ Header2 ^ Data0 ^ Data1 ^ ... ^ DataN should equal DataSUM
    uint8_t checksum = dataBuffer[0];
    for (size_t i = 1; i < messageLength - 1; i++) {
      checksum ^= dataBuffer[i];
    }

    // The last byte in the message is DataSUM
    if (checksum != dataBuffer[messageLength - 1]) {
      return;
    }

    // Bytes 7-9 are always grams * 100. Byte 5 only mirrors the display unit
    // (Ultra: 01 gram, 02 ounce; Mini: grams only, value not published), so it
    // must not gate the reading. See bookoo_mini_scale/protocols.md and
    // bookoo_ultra_scale/protocols.md in BooKooCode/OpenSource.
    float weight = (dataBuffer[7] << 16) | (dataBuffer[8] << 8) | dataBuffer[9];

    if (dataBuffer[6] == 45) { // Check if the value is negative
      weight = -weight;
    }

    RemoteScales::setWeight(weight / 100.0f);
  }
}

bool BookooScales::performConnectionHandshake() {
  service = RemoteScales::clientGetService(serviceUUID);
  if (service == nullptr) {
    clientCleanup();
    return false;
  }

  weightCharacteristic = service->getCharacteristic(weightCharacteristicUUID);
  commandCharacteristic = service->getCharacteristic(commandCharacteristicUUID);
  if (weightCharacteristic == nullptr || commandCharacteristic == nullptr) {
    clientCleanup();
    return false;
  }

  return true;
}

bool BookooScales::subscribeToNotifications() {
  auto callback = [this](NimBLERemoteCharacteristic* characteristic, uint8_t* data, size_t length, bool isNotify) {
    notifyCallback(characteristic, data, length, isNotify);
    };

  return weightCharacteristic->canNotify() && weightCharacteristic->subscribe(true, callback);
}

bool BookooScales::sendMessage(const uint8_t* payload, size_t length, bool waitResponse) {

  auto bytes = std::make_unique<uint8_t[]>(length);

  memcpy(bytes.get(), payload, length);

  // Checksum Calculation (XOR of all bytes except checksum byte)
  uint8_t checksum = bytes[0];
  for (size_t i = 1; i < length - 1; i++) {
    checksum ^= bytes[i];
  }
  bytes[length - 1] = checksum;

  return commandCharacteristic->writeValue(bytes.get(), length, waitResponse);
}
