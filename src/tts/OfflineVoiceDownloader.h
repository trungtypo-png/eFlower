#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "tts/TtsVoices.h"

class OfflineVoiceDownloader {
 public:
  enum class Phase : uint8_t {
    Connecting,
    Downloading,
    Extracting,
  };

  enum class Result : uint8_t {
    Ok,
    Cancelled,
    NetworkError,
    HttpError,
    ZipError,
    ExtractError,
    StorageError,
  };

  struct Target {
    const char* destPath;
    const char* displayName;
  };

  struct Progress {
    Phase phase;
    size_t fileIndex;
    size_t fileTotal;
    const char* displayName;
    size_t bytesDone;
    size_t bytesTotal;
  };

  using ProgressCallback = std::function<void(const Progress&)>;

  static bool isVoiceInstalled(const OfflineVttsVoiceInfo& voice);
  static uint32_t missingDownloadBytesFor(const OfflineVttsVoiceInfo& voice);
  static std::vector<Target> collectTargetsForVoice(const OfflineVttsVoiceInfo& voice, const char* displayName);
  static std::vector<Target> collectAllMissingTargets(size_t* missingVoiceCountOut = nullptr,
                                                      uint32_t* approxBytesOut = nullptr);

  static Result downloadFiles(const std::vector<Target>& targets, const ProgressCallback& onProgress,
                              const std::atomic<bool>& cancelFlag, std::string& errorDetail);
};
