#include "firmware_update.h"

#include <Arduino.h>
#include <Preferences.h>
#include <esp_app_format.h>
#include <esp_image_format.h>
#include <esp_ota_ops.h>
#include <esp_random.h>

#include <algorithm>
#include <atomic>
#include <cstring>

namespace {

constexpr char key_namespace[] = "tailwind";
constexpr char key_name[] = "ota-key";
constexpr size_t key_bytes = 16;
constexpr size_t key_hex_length = key_bytes * 2;

constexpr size_t app_descriptor_offset = sizeof(esp_image_header_t) + sizeof(esp_image_segment_header_t);
constexpr size_t image_prefix_size = app_descriptor_offset + sizeof(uint32_t);

std::atomic<const esp_partition_t*> update_partition{nullptr};
std::atomic<uint32_t> update_in_progress{0};
char update_key[key_hex_length + 1] = {};

bool loadUpdateKey() {
  Preferences preferences;
  if (!preferences.begin(key_namespace)) {
    return false;
  }

  uint8_t key[key_bytes];
  if (!preferences.isKey(key_name) ||
      preferences.getBytesLength(key_name) != sizeof(key) ||
      preferences.getBytes(key_name, key, sizeof(key)) != sizeof(key)) {
    // Wi-Fi is already running, so the ESP32 hardware RNG has RF entropy.
    esp_fill_random(key, sizeof(key));
    if (preferences.putBytes(key_name, key, sizeof(key)) != sizeof(key)) {
      return false;
    }
  }

  constexpr char hex[] = "0123456789abcdef";
  for (size_t i = 0; i < sizeof(key); ++i) {
    update_key[2 * i] = hex[key[i] >> 4];
    update_key[2 * i + 1] = hex[key[i] & 0x0f];
  }
  return true;
}

bool readFirmwareBytes(FirmwareReader read, void* context, uint8_t* buffer, size_t size) {
  while (size > 0) {
    const int received = read(context, buffer, size);
    if (received <= 0 || static_cast<size_t>(received) > size) {
      return false;
    }
    buffer += received;
    size -= static_cast<size_t>(received);
  }
  return true;
}

FirmwareUpdateResult transferFirmware(const esp_partition_t* partition, size_t length,
                                      FirmwareReader read, void* context, bool (*safeToStart)()) {
  if (!safeToStart || !safeToStart()) {
    return FirmwareUpdateResult::Unsafe;
  }
  if (!read) {
    return FirmwareUpdateResult::Interrupted;
  }

  uint8_t buffer[1024];
  // Confirm an application image before opening or erasing the target slot.
  size_t chunk_size = std::min(length, sizeof(buffer));
  if (!readFirmwareBytes(read, context, buffer, chunk_size)) {
    return FirmwareUpdateResult::Interrupted;
  }
  uint32_t app_magic;
  std::memcpy(&app_magic, buffer + app_descriptor_offset, sizeof(app_magic));
  if (buffer[0] != ESP_IMAGE_HEADER_MAGIC || app_magic != ESP_APP_DESC_MAGIC_WORD) {
    return FirmwareUpdateResult::InvalidImage;
  }

  esp_ota_handle_t handle;
  if (esp_ota_begin(partition, OTA_WITH_SEQUENTIAL_WRITES, &handle) != ESP_OK) {
    return FirmwareUpdateResult::WriteFailed;
  }

  const esp_partition_pos_t uploaded{partition->address, static_cast<uint32_t>(length)};
  while (true) {
    if (esp_ota_write(handle, buffer, chunk_size) != ESP_OK) {
      esp_ota_abort(handle);
      return FirmwareUpdateResult::WriteFailed;
    }
    length -= chunk_size;
    if (length == 0) {
      break;
    }

    chunk_size = std::min(length, sizeof(buffer));
    if (!readFirmwareBytes(read, context, buffer, chunk_size)) {
      esp_ota_abort(handle);
      return FirmwareUpdateResult::Interrupted;
    }
  }

  // esp_ota_end validates the complete image and releases the write handle.
  const esp_err_t validation = esp_ota_end(handle);
  if (validation == ESP_ERR_OTA_VALIDATE_FAILED) {
    return FirmwareUpdateResult::InvalidImage;
  }
  if (validation != ESP_OK) {
    return FirmwareUpdateResult::WriteFailed;
  }
  // Verification of the full slot can read old flash beyond the upload.
  esp_image_metadata_t metadata{};
  const esp_err_t metadata_result = esp_image_get_metadata(&uploaded, &metadata);
  if (metadata_result != ESP_OK) {
    return metadata_result == ESP_ERR_IMAGE_INVALID ? FirmwareUpdateResult::InvalidImage
                                                     : FirmwareUpdateResult::WriteFailed;
  }
  if (esp_ota_set_boot_partition(partition) != ESP_OK) {
    return FirmwareUpdateResult::WriteFailed;
  }
  return FirmwareUpdateResult::Accepted;
}

}  // namespace

bool initializeFirmwareUpdates() {
  if (firmwareUpdatesAvailable()) {
    return true;
  }
  const esp_partition_t* running = esp_ota_get_running_partition();
  const esp_partition_t* next = esp_ota_get_next_update_partition(nullptr);
  const esp_partition_t* ota_data = esp_partition_find_first(
      ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_OTA, nullptr);
  if (!running || !next || next->address == running->address || !ota_data || !loadUpdateKey()) {
    return false;
  }

  update_partition.store(next);
#ifndef TAILWIND_USB_LOGGING
  Serial.printf("Firmware update key: %s\n", update_key);
#endif
  return true;
}

bool firmwareUpdatesAvailable() {
  return update_partition.load() != nullptr;
}

bool firmwareUpdateKeyMatches(const char* supplied) {
  if (!firmwareUpdatesAvailable() || !supplied || std::strlen(supplied) != key_hex_length) {
    return false;
  }
  // Compare all bytes without exiting early on a mismatch.
  volatile unsigned int difference = 0;
  for (size_t i = 0; i < key_hex_length; ++i) {
    difference = difference | (static_cast<unsigned char>(supplied[i]) ^ update_key[i]);
  }
  return difference == 0;
}

bool firmwareUpdateInProgress() {
  return update_in_progress.load() != 0;
}

FirmwareUpdateResult writeFirmwareUpdate(size_t length, FirmwareReader read, void* context,
                                         bool (*safeToStart)()) {
  const esp_partition_t* partition = update_partition.load();
  if (!partition) {
    return FirmwareUpdateResult::Unavailable;
  }
  if (length < image_prefix_size || length > partition->size) {
    return FirmwareUpdateResult::InvalidSize;
  }
  if (update_in_progress.exchange(1) != 0) {
    return FirmwareUpdateResult::Busy;
  }

  const FirmwareUpdateResult result = transferFirmware(partition, length, read, context, safeToStart);
  if (result != FirmwareUpdateResult::Accepted) {
    update_in_progress.store(0);
  }
  return result;
}
