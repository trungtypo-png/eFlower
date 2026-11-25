#pragma once

#include <cstddef>

struct TtsVoiceOption {
  const char* id;
  const char* label;
  bool isMale;
};

// 16 non-news Vietnamese voices from QReader + 2 Edge-TTS fallbacks.
inline constexpr TtsVoiceOption kTtsVoiceOptions[] = {
    {"Phạm Tuyên", "Phạm Tuyên (Nam · Bắc · Tự nhiên)", true},
    {"Thái Sơn", "Thái Sơn (Nam · Nam · Kể chuyện)", true},
    {"Xuân Vĩnh", "Xuân Vĩnh (Nam · Nam · Tự nhiên)", true},
    {"Thanh Bình", "Thanh Bình (Nam · Bắc · Kể chuyện)", true},
    {"Trúc Ly", "Trúc Ly (Nữ · Bắc · Tự nhiên)", false},
    {"Ngọc Linh", "Ngọc Linh (Nữ · Bắc · Kể chuyện)", false},
    {"Đoan Trang", "Đoan Trang (Nữ · Bắc · Tự nhiên)", false},
    {"Thục Đoan", "Thục Đoan (Nữ · Nam · Kể chuyện)", false},
    {"Quang Sơn", "Quang Sơn (Nam · Trung · Tự nhiên)", true},
    {"Ngọc Trân", "Ngọc Trân (Nữ · Trung · Tự nhiên)", false},
    {"Mỹ Duyên", "Mỹ Duyên (Nữ · Nam · Đọc truyện)", false},
    {"Quỳnh Anh", "Quỳnh Anh (Nữ · Bắc · Đọc truyện)", false},
    {"Đức Trí", "Đức Trí (Nam · Nam · Đọc truyện)", true},
    {"Kim Thanh", "Kim Thanh (Nữ · Nam · Đọc truyện)", false},
    {"Ngọc Huyền", "Ngọc Huyền (Nữ · Bắc · Tự nhiên)", false},
    {"Adam", "Adam (Nam · Nam · Tự nhiên)", true},
    {"vi-VN-HoaiMyNeural", "Hoài My (Edge-TTS Nữ)", false},
    {"vi-VN-NamMinhNeural", "Nam Minh (Edge-TTS Nam)", true},
};

inline constexpr size_t kTtsVoiceOptionCount = sizeof(kTtsVoiceOptions) / sizeof(kTtsVoiceOptions[0]);
