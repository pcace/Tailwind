#pragma once

#include <cstddef>
#include <cstdint>

enum class FirmwareUpdateResult {
  Accepted,
  Unavailable,
  InvalidSize,
  Busy,
  Unsafe,
  Interrupted,
  InvalidImage,
  WriteFailed
};

bool initializeFirmwareUpdates();
bool firmwareUpdatesAvailable();
bool firmwareUpdateKeyMatches(const char* supplied);

#if defined(TAILWIND_USB_LOGGING) && !defined(TAILWIND_USB_LOGGING_WIFI)
inline bool firmwareUpdateInProgress() { return false; }
#else
bool firmwareUpdateInProgress();
#endif

// Read at most capacity bytes. A return value <= 0 ends the transfer.
using FirmwareReader = int (*)(void* context, std::uint8_t* data, std::size_t capacity);
FirmwareUpdateResult writeFirmwareUpdate(std::size_t length, FirmwareReader read, void* context,
                                         bool (*safeToStart)());
