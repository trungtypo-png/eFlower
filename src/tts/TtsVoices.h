#pragma once

#include <cstddef>
#include <cstring>

struct TtsVoiceOption {
  const char* id;
  const char* label;
  bool isMale;
  bool isOpenTier;
};

// 16 non-news Vietnamese voices from QReader (Open tier) + 2 Edge-TTS fallbacks (Free tier).
inline constexpr TtsVoiceOption kTtsVoiceOptions[] = {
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
    {"vi-VN-HoaiMyNeural", "Hoài My (Edge-TTS Nữ)", false, false},
    {"vi-VN-NamMinhNeural", "Nam Minh (Edge-TTS Nam)", true, false},
};

inline constexpr size_t kTtsVoiceOptionCount = sizeof(kTtsVoiceOptions) / sizeof(kTtsVoiceOptions[0]);

inline bool isVoiceOpenTier(const char* voiceId) {
  if (!voiceId || !*voiceId) return false;
  for (size_t i = 0; i < kTtsVoiceOptionCount; ++i) {
    if (strcmp(kTtsVoiceOptions[i].id, voiceId) == 0) return kTtsVoiceOptions[i].isOpenTier;
  }
  return true;
}
