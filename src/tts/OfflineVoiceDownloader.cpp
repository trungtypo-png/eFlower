#include "OfflineVoiceDownloader.h"

// clang-format off
// HalStorage.h / FileReplace.h pull SdFat/Arduino macros that collide with lwip's
// ip4_addr.h if included after esp_wifi.h. Keep this include order.
#include <Arduino.h>
#include <CrossPointRoots.h>
#include <FileReplace.h>
#include <HalClock.h>
#include <HalPowerManager.h>
#include <HalStorage.h>
#include <InflateReader.h>
#include <Logging.h>
#include <SecureHttpClient.h>
#include <esp_rom_crc.h>
#include <esp_wifi.h>

#include "CrossPointSettings.h"
// clang-format on

#include <algorithm>
#include <cstring>
#include <memory>

namespace {

constexpr char kLogTag[] = "VTTS_DL";
constexpr const char* kVoicesZipUrls[] = {
    "https://trungtypo.com/releases/echopoint-voices-2.1.0-echo.1.zip",
    "https://github.com/hva-org/echopoint/releases/download/2.1.0-echo.1/echopoint-voices-2.1.0-echo.1.zip",
};
constexpr char kVoicesDir[] = "/voices";
constexpr char kTempZipPath[] = "/voices/.dl.z";
constexpr uint32_t kHttpTimeoutMs = 30000;
constexpr size_t kZipTailReadBytes = 4096;
constexpr size_t kIoBufferBytes = 4096;
constexpr int kMaxStreamRetries = 3;

uint16_t readLe16(const uint8_t* p) {
  return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
}

uint32_t readLe32(const uint8_t* p) {
  return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) | (static_cast<uint32_t>(p[2]) << 16) |
         (static_cast<uint32_t>(p[3]) << 24);
}

const char* baseNameOf(const char* path) {
  if (!path) return "";
  const char* slash = strrchr(path, '/');
  return slash ? (slash + 1) : path;
}

struct WifiPowerSaveGuard {
  WifiPowerSaveGuard() {
    const esp_err_t err = esp_wifi_set_ps(WIFI_PS_NONE);
    if (err != ESP_OK) LOG_ERR(kLogTag, "Failed to disable WiFi power-save: %d", err);
  }
  ~WifiPowerSaveGuard() {
    const esp_err_t err = esp_wifi_set_ps(WIFI_PS_MIN_MODEM);
    if (err != ESP_OK) LOG_ERR(kLogTag, "Failed to restore WiFi power-save: %d", err);
  }
};

struct ZipEntryMeta {
  uint16_t method = 0;
  uint32_t crc32 = 0;
  uint32_t compressedSize = 0;
  uint32_t uncompressedSize = 0;
  uint32_t localHeaderOffset = 0;
  bool found = false;
};

struct DlInflateCtx {
  InflateReader reader;  // Must be first: uzlib callback casts uzlib_uncomp* to DlInflateCtx*.
  FsFile* file = nullptr;
  size_t remaining = 0;
  uint8_t* readBuf = nullptr;
  size_t readBufSize = 0;
};

int dlInflateReadCallback(uzlib_uncomp* uncomp) {
  auto* ctx = reinterpret_cast<DlInflateCtx*>(uncomp);
  if (ctx->remaining == 0) return -1;
  const size_t toRead = std::min(ctx->remaining, ctx->readBufSize);
  const int n = ctx->file->read(ctx->readBuf, toRead);
  if (n <= 0) return -1;
  const size_t got = static_cast<size_t>(n);
  ctx->remaining -= got;
  uncomp->source = ctx->readBuf + 1;
  uncomp->source_limit = ctx->readBuf + got;
  return ctx->readBuf[0];
}

void configureClient(crosspoint::SecureHttpClient& http, const std::string& urlForDateCheck) {
  http.setCACert(CROSSPOINT_ROOTS_PEM);
  http.setAllowInsecureFallback(true);
  http.setAllowCertificateDateErrors(HalClock::waiveCertificateDates(crosspoint::urlPeer(urlForDateCheck).c_str()));
  http.setTimeout(kHttpTimeoutMs);
  http.setUserAgent("WitchReader-ESP32-" CROSSPOINT_VERSION);
}

bool fetchRangeBuffer(crosspoint::SecureHttpClient& http, const std::string& url, size_t first, size_t last,
                      std::vector<uint8_t>& out, const std::atomic<bool>& cancelFlag, int& httpStatusOut) {
  out.clear();
  if (last >= first) out.reserve(last - first + 1);
  http.setRange(first, last);
  const int rc = http.get(url, [&out, &cancelFlag](const uint8_t* data, size_t len) -> bool {
    if (cancelFlag.load()) return false;
    out.insert(out.end(), data, data + len);
    return true;
  });
  http.clearRange();
  httpStatusOut = rc;
  return rc == 206 || rc == 200;
}

bool resolveArchive(crosspoint::SecureHttpClient& http, std::string& resolvedUrl, size_t& totalSize,
                    const std::atomic<bool>& cancelFlag, int& httpStatusOut) {
  for (const char* candidate : kVoicesZipUrls) {
    if (cancelFlag.load()) return false;
    http.close();
    configureClient(http, candidate);
    http.setRange(0, 0);
    const int rc = http.get(candidate, [&cancelFlag](const uint8_t*, size_t) -> bool {
      return !cancelFlag.load();
    });
    http.clearRange();
    httpStatusOut = rc;
    if (rc == 206 && http.lastHasContentRange() && http.lastContentRange().totalKnown &&
        http.lastContentRange().total > 64) {
      resolvedUrl = http.lastUrl();
      totalSize = http.lastContentRange().total;
      return true;
    }
    LOG_ERR(kLogTag, "Voice mirror probe failed (%s): rc=%d", candidate, rc);
  }
  return false;
}

OfflineVoiceDownloader::Result fetchCentralDirectory(crosspoint::SecureHttpClient& http, const std::string& url,
                                                     size_t totalSize, const std::vector<OfflineVoiceDownloader::Target>& targets,
                                                     std::vector<ZipEntryMeta>& entriesOut,
                                                     const std::atomic<bool>& cancelFlag, std::string& errorDetail) {
  const size_t tailRead = std::min(kZipTailReadBytes, totalSize);
  const size_t tailStart = totalSize - tailRead;
  std::vector<uint8_t> buf;
  int rc = 0;
  if (!fetchRangeBuffer(http, url, tailStart, totalSize - 1, buf, cancelFlag, rc)) {
    if (cancelFlag.load()) return OfflineVoiceDownloader::Result::Cancelled;
    errorDetail = "EOCD HTTP " + std::to_string(rc);
    return (rc < 0) ? OfflineVoiceDownloader::Result::NetworkError : OfflineVoiceDownloader::Result::HttpError;
  }
  if (buf.size() < 22) {
    errorDetail = "ZIP tail too short";
    return OfflineVoiceDownloader::Result::ZipError;
  }

  size_t eocdPos = SIZE_MAX;
  for (size_t i = buf.size() - 22 + 1; i > 0; --i) {
    const size_t idx = i - 1;
    if (buf[idx] == 0x50 && buf[idx + 1] == 0x4B && buf[idx + 2] == 0x05 && buf[idx + 3] == 0x06) {
      eocdPos = idx;
      break;
    }
  }
  if (eocdPos == SIZE_MAX) {
    errorDetail = "Missing ZIP EOCD";
    return OfflineVoiceDownloader::Result::ZipError;
  }

  const uint32_t cdSize = readLe32(&buf[eocdPos + 12]);
  const uint32_t cdOffset = readLe32(&buf[eocdPos + 16]);
  if (cdSize == 0 || cdOffset + cdSize > totalSize) {
    errorDetail = "Invalid ZIP CD bounds";
    return OfflineVoiceDownloader::Result::ZipError;
  }

  const uint8_t* cdPtr = nullptr;
  std::vector<uint8_t> cdBuf;
  if (cdOffset >= tailStart && (cdOffset - tailStart) + cdSize <= buf.size()) {
    cdPtr = &buf[cdOffset - tailStart];
  } else {
    if (!fetchRangeBuffer(http, url, cdOffset, cdOffset + cdSize - 1, cdBuf, cancelFlag, rc)) {
      if (cancelFlag.load()) return OfflineVoiceDownloader::Result::Cancelled;
      errorDetail = "CD HTTP " + std::to_string(rc);
      return (rc < 0) ? OfflineVoiceDownloader::Result::NetworkError : OfflineVoiceDownloader::Result::HttpError;
    }
    if (cdBuf.size() < cdSize) {
      errorDetail = "Short ZIP CD read";
      return OfflineVoiceDownloader::Result::ZipError;
    }
    cdPtr = cdBuf.data();
  }

  entriesOut.assign(targets.size(), ZipEntryMeta{});
  size_t pos = 0;
  while (pos + 46 <= cdSize) {
    if (cdPtr[pos] != 0x50 || cdPtr[pos + 1] != 0x4B || cdPtr[pos + 2] != 0x01 || cdPtr[pos + 3] != 0x02) break;
    const uint16_t method = readLe16(&cdPtr[pos + 10]);
    const uint32_t crc32 = readLe32(&cdPtr[pos + 16]);
    const uint32_t compSize = readLe32(&cdPtr[pos + 20]);
    const uint32_t uncompSize = readLe32(&cdPtr[pos + 24]);
    const uint16_t nameLen = readLe16(&cdPtr[pos + 28]);
    const uint16_t extraLen = readLe16(&cdPtr[pos + 30]);
    const uint16_t commentLen = readLe16(&cdPtr[pos + 32]);
    const uint32_t lhOffset = readLe32(&cdPtr[pos + 42]);
    if (pos + 46 + nameLen > cdSize) break;

    const char* nameStart = reinterpret_cast<const char*>(&cdPtr[pos + 46]);
    std::string entryName(nameStart, nameLen);
    const char* entryBase = baseNameOf(entryName.c_str());
    for (size_t i = 0; i < targets.size(); ++i) {
      if (!entriesOut[i].found && strcmp(entryBase, baseNameOf(targets[i].destPath)) == 0) {
        entriesOut[i] = {method, crc32, compSize, uncompSize, lhOffset, true};
      }
    }
    pos += 46 + nameLen + extraLen + commentLen;
  }

  for (size_t i = 0; i < targets.size(); ++i) {
    if (!entriesOut[i].found) {
      errorDetail = std::string("Missing in archive: ") + baseNameOf(targets[i].destPath);
      return OfflineVoiceDownloader::Result::ZipError;
    }
    if (entriesOut[i].method != 0 && entriesOut[i].method != 8) {
      errorDetail = "Unsupported ZIP method";
      return OfflineVoiceDownloader::Result::ZipError;
    }
  }
  return OfflineVoiceDownloader::Result::Ok;
}

OfflineVoiceDownloader::Result extractEntryFile(const char* srcZipChunkPath, const char* tmpOutPath,
                                                const ZipEntryMeta& meta, size_t fileIndex, size_t fileTotal,
                                                const char* displayName,
                                                const OfflineVoiceDownloader::ProgressCallback& onProgress,
                                                const std::atomic<bool>& cancelFlag, std::string& errorDetail) {
  FsFile inFile;
  if (!Storage.openFileForRead(kLogTag, srcZipChunkPath, inFile)) {
    errorDetail = "Cannot open downloaded temp file";
    return OfflineVoiceDownloader::Result::StorageError;
  }

  FsFile outFile;
  if (!Storage.openFileForWrite(kLogTag, tmpOutPath, outFile)) {
    inFile.close();
    errorDetail = "Cannot create output temp file";
    return OfflineVoiceDownloader::Result::StorageError;
  }

  std::unique_ptr<uint8_t[]> inBuf(new (std::nothrow) uint8_t[kIoBufferBytes]);
  std::unique_ptr<uint8_t[]> outBuf(new (std::nothrow) uint8_t[kIoBufferBytes]);
  if (!inBuf || !outBuf) {
    inFile.close();
    outFile.close();
    errorDetail = "Out of memory during extract";
    return OfflineVoiceDownloader::Result::ExtractError;
  }

  if (onProgress) {
    onProgress({OfflineVoiceDownloader::Phase::Extracting, fileIndex, fileTotal, displayName, 0,
                meta.uncompressedSize});
  }

  uint32_t crc = 0;
  size_t bytesOut = 0;
  bool cancelled = false;
  bool extractFailed = false;
  bool storageFailed = false;

  if (meta.method == 0) {
    size_t remaining = meta.compressedSize;
    while (remaining > 0) {
      if (cancelFlag.load()) {
        cancelled = true;
        break;
      }
      const size_t want = std::min(remaining, kIoBufferBytes);
      const int n = inFile.read(outBuf.get(), want);
      if (n <= 0) {
        extractFailed = true;
        break;
      }
      const size_t got = static_cast<size_t>(n);
      if (outFile.write(outBuf.get(), got) != got) {
        storageFailed = true;
        break;
      }
      crc = esp_rom_crc32_le(crc, outBuf.get(), static_cast<uint32_t>(got));
      bytesOut += got;
      remaining -= got;
      if (onProgress) {
        onProgress({OfflineVoiceDownloader::Phase::Extracting, fileIndex, fileTotal, displayName, bytesOut,
                    meta.uncompressedSize});
      }
    }
  } else {
    DlInflateCtx ctx;
    ctx.file = &inFile;
    ctx.remaining = meta.compressedSize;
    ctx.readBuf = inBuf.get();
    ctx.readBufSize = kIoBufferBytes;
    if (!ctx.reader.init(true, meta.uncompressedSize)) {
      inFile.close();
      outFile.close();
      errorDetail = "Inflate ring alloc failed";
      return OfflineVoiceDownloader::Result::ExtractError;
    }
    ctx.reader.setReadCallback(dlInflateReadCallback);

    for (;;) {
      if (cancelFlag.load()) {
        cancelled = true;
        break;
      }
      size_t produced = 0;
      const InflateStatus st = ctx.reader.readAtMost(outBuf.get(), kIoBufferBytes, &produced);
      if (produced > 0) {
        if (outFile.write(outBuf.get(), produced) != produced) {
          storageFailed = true;
          break;
        }
        crc = esp_rom_crc32_le(crc, outBuf.get(), static_cast<uint32_t>(produced));
        bytesOut += produced;
        if (onProgress) {
          onProgress({OfflineVoiceDownloader::Phase::Extracting, fileIndex, fileTotal, displayName, bytesOut,
                      meta.uncompressedSize});
        }
      }
      if (st == InflateStatus::Done) break;
      if (st == InflateStatus::Error) {
        extractFailed = true;
        break;
      }
    }
    ctx.reader.deinit();
  }

  inFile.close();
  outFile.close();

  if (cancelled) return OfflineVoiceDownloader::Result::Cancelled;
  if (storageFailed) {
    errorDetail = "SD write error while extracting";
    return OfflineVoiceDownloader::Result::StorageError;
  }
  if (extractFailed || bytesOut != meta.uncompressedSize || crc != meta.crc32) {
    LOG_ERR(kLogTag, "Verify failed: out=%u/%u crc=0x%08lx/0x%08lx", static_cast<unsigned>(bytesOut),
            static_cast<unsigned>(meta.uncompressedSize), static_cast<unsigned long>(crc),
            static_cast<unsigned long>(meta.crc32));
    errorDetail = "Checksum or size mismatch";
    return OfflineVoiceDownloader::Result::ExtractError;
  }
  return OfflineVoiceDownloader::Result::Ok;
}

}  // namespace

bool OfflineVoiceDownloader::isVoiceInstalled(const OfflineVttsVoiceInfo& voice) {
  if (!Storage.exists(voice.filePath)) return false;
  if (voice.needsLex && !Storage.exists(kOfflineLexPath)) return false;
  return true;
}

uint32_t OfflineVoiceDownloader::missingDownloadBytesFor(const OfflineVttsVoiceInfo& voice) {
  uint32_t total = 0;
  if (!Storage.exists(voice.filePath)) total += voice.approxZipBytes;
  if (voice.needsLex && !Storage.exists(kOfflineLexPath)) total += kOfflineLexApproxZipBytes;
  return total;
}

std::vector<OfflineVoiceDownloader::Target> OfflineVoiceDownloader::collectTargetsForVoice(
    const OfflineVttsVoiceInfo& voice, const char* displayName) {
  std::vector<Target> targets;
  if (voice.needsLex && !Storage.exists(kOfflineLexPath)) {
    targets.push_back({kOfflineLexPath, "lex_en.bin"});
  }
  if (!Storage.exists(voice.filePath)) {
    targets.push_back({voice.filePath, displayName ? displayName : baseNameOf(voice.filePath)});
  }
  return targets;
}

std::vector<OfflineVoiceDownloader::Target> OfflineVoiceDownloader::collectAllMissingTargets(
    size_t* missingVoiceCountOut, uint32_t* approxBytesOut) {
  std::vector<Target> targets;
  size_t missingVoices = 0;
  uint32_t approxBytes = 0;
  bool needLex = false;

  for (size_t i = 0; i < kOfflineVttsVoiceCount; ++i) {
    const auto& v = kOfflineVttsVoices[i];
    const bool fileMissing = !Storage.exists(v.filePath);
    const bool lexMissing = v.needsLex && !Storage.exists(kOfflineLexPath);
    if (fileMissing || lexMissing) ++missingVoices;
    if (lexMissing) needLex = true;
    if (fileMissing) {
      targets.push_back({v.filePath, kTtsVoiceOptions[i].label});
      approxBytes += v.approxZipBytes;
    }
  }

  if (needLex) {
    targets.insert(targets.begin(), {kOfflineLexPath, "lex_en.bin"});
    approxBytes += kOfflineLexApproxZipBytes;
  }

  if (missingVoiceCountOut) *missingVoiceCountOut = missingVoices;
  if (approxBytesOut) *approxBytesOut = approxBytes;
  return targets;
}

OfflineVoiceDownloader::Result OfflineVoiceDownloader::downloadFiles(const std::vector<Target>& targets,
                                                                     const ProgressCallback& onProgress,
                                                                     const std::atomic<bool>& cancelFlag,
                                                                     std::string& errorDetail) {
  errorDetail.clear();
  if (targets.empty()) return Result::Ok;

  HalPowerManager::Lock powerLock;
  WifiPowerSaveGuard psGuard;
  HalClock::ensureUsableForTls(SETTINGS.ntpServer);

  if (onProgress) {
    onProgress({Phase::Connecting, 0, targets.size(), targets[0].displayName, 0, 0});
  }

  crosspoint::SecureHttpClient http;

  std::string resolvedUrl;
  size_t totalSize = 0;
  int rc = 0;
  if (!resolveArchive(http, resolvedUrl, totalSize, cancelFlag, rc)) {
    if (cancelFlag.load()) return Result::Cancelled;
    errorDetail = "Archive probe HTTP " + std::to_string(rc);
    return (rc < 0) ? Result::NetworkError : Result::HttpError;
  }

  configureClient(http, resolvedUrl);
  std::vector<ZipEntryMeta> entries;
  const Result cdRes = fetchCentralDirectory(http, resolvedUrl, totalSize, targets, entries, cancelFlag, errorDetail);
  if (cdRes != Result::Ok) return cdRes;

  Storage.mkdir(kVoicesDir);
  if (Storage.exists(kTempZipPath)) Storage.remove(kTempZipPath);

  for (size_t i = 0; i < targets.size(); ++i) {
    if (cancelFlag.load()) return Result::Cancelled;

    const Target& target = targets[i];
    const ZipEntryMeta& meta = entries[i];

    std::vector<uint8_t> lh;
    if (!fetchRangeBuffer(http, resolvedUrl, meta.localHeaderOffset, meta.localHeaderOffset + 29, lh, cancelFlag, rc)) {
      if (cancelFlag.load()) return Result::Cancelled;
      errorDetail = "LH HTTP " + std::to_string(rc);
      return (rc < 0) ? Result::NetworkError : Result::HttpError;
    }
    if (lh.size() < 30 || readLe32(lh.data()) != 0x04034B50u) {
      errorDetail = "Invalid ZIP local header";
      return Result::ZipError;
    }
    const uint16_t localFnLen = readLe16(&lh[26]);
    const uint16_t localExtraLen = readLe16(&lh[28]);
    const size_t dataStart = static_cast<size_t>(meta.localHeaderOffset) + 30 + localFnLen + localExtraLen;
    const size_t dataEnd = dataStart + meta.compressedSize - 1;

    FsFile zipChunkFile;
    if (!Storage.openFileForWrite(kLogTag, kTempZipPath, zipChunkFile)) {
      errorDetail = "Cannot open temp download file";
      return Result::StorageError;
    }

    size_t written = 0;
    bool sdWriteFailed = false;
    bool aborted = false;

    if (onProgress) {
      onProgress({Phase::Downloading, i, targets.size(), target.displayName, 0, meta.compressedSize});
    }

    for (int attempt = 0; attempt <= kMaxStreamRetries && written < meta.compressedSize; ++attempt) {
      if (cancelFlag.load()) {
        aborted = true;
        break;
      }
      if (attempt > 0) {
        LOG_INF(kLogTag, "Retrying %s from byte %u/%u (attempt %d)", baseNameOf(target.destPath),
                static_cast<unsigned>(written), static_cast<unsigned>(meta.compressedSize), attempt);
        http.close();
        delay(250);
        size_t ignoredTotal = 0;
        if (resolveArchive(http, resolvedUrl, ignoredTotal, cancelFlag, rc)) {
          configureClient(http, resolvedUrl);
        }
      }

      http.setRange(dataStart + written, dataEnd);
      rc = http.get(resolvedUrl, [&](const uint8_t* data, size_t len) -> bool {
        if (cancelFlag.load()) {
          aborted = true;
          return false;
        }
        if (zipChunkFile.write(data, len) != len) {
          sdWriteFailed = true;
          return false;
        }
        written += len;
        if (onProgress) {
          onProgress({Phase::Downloading, i, targets.size(), target.displayName, written, meta.compressedSize});
        }
        return true;
      });
      http.clearRange();

      if (aborted || sdWriteFailed) break;
      if ((rc == 206 || rc == 200) && written == meta.compressedSize) break;
    }

    zipChunkFile.close();

    if (aborted || cancelFlag.load()) {
      Storage.remove(kTempZipPath);
      return Result::Cancelled;
    }
    if (sdWriteFailed) {
      Storage.remove(kTempZipPath);
      errorDetail = "SD write error while downloading";
      return Result::StorageError;
    }
    if (written != meta.compressedSize) {
      Storage.remove(kTempZipPath);
      errorDetail = "Download incomplete (" + std::to_string(written) + "/" + std::to_string(meta.compressedSize) + ")";
      return (rc < 0) ? Result::NetworkError : Result::HttpError;
    }

    const std::string tmpOutPath = std::string(target.destPath) + ".tmp";
    if (Storage.exists(tmpOutPath.c_str())) Storage.remove(tmpOutPath.c_str());

    const Result exRes = extractEntryFile(kTempZipPath, tmpOutPath.c_str(), meta, i, targets.size(), target.displayName,
                                          onProgress, cancelFlag, errorDetail);
    Storage.remove(kTempZipPath);
    if (exRes != Result::Ok) {
      Storage.remove(tmpOutPath.c_str());
      return exRes;
    }

    if (!FileReplace::replace(tmpOutPath.c_str(), target.destPath)) {
      Storage.remove(tmpOutPath.c_str());
      errorDetail = "Failed to install voice file";
      return Result::StorageError;
    }
  }

  return Result::Ok;
}
