#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

struct TtsVoiceOption {
  const char* id;
  const char* label;
  bool isMale;
  bool isOpenTier;
};

struct OfflineVttsVoiceInfo {
  const char* id;
  const char* filePath;
  float calibration;
  float gainDb;
  const char* mode;
  bool needsLex;
  bool isEnglishSample;
  uint32_t approxZipBytes;
};

inline constexpr const char* kOfflineLexPath = "/voices/lex_en.bin";
inline constexpr uint32_t kOfflineLexApproxZipBytes = 954819u;

inline constexpr OfflineVttsVoiceInfo kOfflineVttsVoices[] = {
    {"vtts:vi-s", "/voices/vtts-vien-nu10-s-v0.11.q8.vtts", 1.00f, 4.8f, "vi", false, false, 1104356u},
    {"vtts:vi-m", "/voices/vtts-vien-nu10-m-v0.11.q8.vtts", 1.00f, 4.0f, "vi", false, false, 2368118u},
    {"vtts:vien-s", "/voices/vtts-vien-nuen-s-v0.13.q8.vtts", 1.00f, -4.0f, "auto", true, false, 1104810u},
    {"vtts:vien-m", "/voices/vtts-vien-nuen-m-v0.13.q8.vtts", 1.00f, -4.0f, "auto", true, false, 2368820u},
    {"vtts:en-s", "/voices/vtts-en-nuen-s-v0.11.q8.vtts", 1.49f, 12.5f, "en", true, true, 1103743u},
    {"vtts:en-m", "/voices/vtts-en-nuen-m-v0.11.q8.vtts", 1.47f, 11.0f, "en", true, true, 2365660u},
};

inline constexpr size_t kOfflineVttsVoiceCount = sizeof(kOfflineVttsVoices) / sizeof(kOfflineVttsVoices[0]);

inline bool isOfflineVoice(const char* voiceId) {
  return voiceId && strncmp(voiceId, "vtts:", 5) == 0;
}

inline const OfflineVttsVoiceInfo* findOfflineVoice(const char* voiceId) {
  if (!voiceId || !*voiceId) return nullptr;
  for (size_t i = 0; i < kOfflineVttsVoiceCount; ++i) {
    if (strcmp(kOfflineVttsVoices[i].id, voiceId) == 0) return &kOfflineVttsVoices[i];
  }
  return nullptr;
}

// 6 Offline on-device voices (vtts v0.13.0, replaces Free tier) + 16 QReader Cloud voices (Open tier).
inline constexpr TtsVoiceOption kTtsVoiceOptions[] = {
    {"vtts:vi-s", "Offline · Tiếng Việt (Nhẹ)", false, false},
    {"vtts:vi-m", "Offline · Tiếng Việt (Chuẩn)", false, false},
    {"vtts:vien-s", "Offline · Việt-Anh (Nhẹ)", false, false},
    {"vtts:vien-m", "Offline · Việt-Anh (Chuẩn)", false, false},
    {"vtts:en-s", "Offline · English (Light)", false, false},
    {"vtts:en-m", "Offline · English (Medium)", false, false},
    {"Phạm Tuyên", "Phạm Tuyên (Nam · Bắc · Tự nhiên)", true, true},
    {"Thái Sơn", "Thái Sơn (Nam · Nam · Kể chuyện)", true, true},
    {"Xuân Vĩnh", "Xuân Vĩnh (Nam · Nam · Tự nhiên)", true, true},
    {"Thanh Bình", "Thanh Bình (Nam · Bắc · Kể chuyện)", true, true},
    {"Trúc Ly", "Trúc Ly (Nữ · Bắc · Tự nhiên)", false, true},
    {"Ngọc Linh", "Ngọc Linh (Nữ · Bắc · Kể chuyện)", false, true},
    {"Đoan Trang", "Đoan Trang (Nữ · Bắc · Tự nhiên)", false, true},
    {"Thục Đoan", "Thục Đoan (Nữ · Nam · Kể chuyện)", false, true},
    {"Quang Sơn", "Quang Sơn (Nam · Trung · Tự nhiên)", true, true},
    {"Ngọc Trân", "Ngọc Trân (Nữ · Trung · Tự nhiên)", false, true},
    {"Mỹ Duyên", "Mỹ Duyên (Nữ · Nam · Đọc truyện)", false, true},
    {"Quỳnh Anh", "Quỳnh Anh (Nữ · Bắc · Đọc truyện)", false, true},
    {"Đức Trí", "Đức Trí (Nam · Nam · Đọc truyện)", true, true},
    {"Kim Thanh", "Kim Thanh (Nữ · Nam · Đọc truyện)", false, true},
    {"Ngọc Huyền", "Ngọc Huyền (Nữ · Bắc · Tự nhiên)", false, true},
    {"Adam", "Adam (Nam · Nam · Tự nhiên)", true, true},
};

inline constexpr size_t kTtsVoiceOptionCount = sizeof(kTtsVoiceOptions) / sizeof(kTtsVoiceOptions[0]);

inline bool isVoiceOpenTier(const char* voiceId) {
  if (!voiceId || !*voiceId) return false;
  if (isOfflineVoice(voiceId)) return false;
  return true;
}
