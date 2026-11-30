#pragma once

#include <FreeInkUI.h>
#include <I18n.h>
#include <I18nKeys.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <atomic>
#include <string>
#include <vector>

#include "activities/UiListActivity.h"
#include "tts/OfflineVoiceDownloader.h"
#include "tts/TtsVoices.h"

class TtsVoicePickerActivity final : public UiListActivity {
 public:
  explicit TtsVoicePickerActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
      : UiListActivity("TtsVoicePicker", renderer, mappedInput, {.confirmLong = true}) {}

  void onEnter() override;
  void onExit() override;
  void loop() override;
  bool usesWifi() const override { return state_.load() == State::Downloading || broughtUpWifi_; }
  bool preventAutoSleep() override { return state_.load() == State::Downloading; }
  bool skipLoopDelay() override { return state_.load() == State::Downloading; }

 private:
  enum class State : uint8_t { List, Downloading, Error };

  static constexpr size_t kMaxPickerRows = kTtsVoiceOptionCount + 1;

  int listCount() const override {
    if (state_.load() != State::List) return 0;
    return static_cast<int>(kTtsVoiceOptionCount + (hasDownloadAllRow_ ? 1 : 0));
  }
  const char* headerTitle() const override { return tr(STR_TTS_VOICE_LIST); }
  void buildScreen(UiScreen& screen) override;
  void activateIndex(int index) override;
  bool activatesOnFirstTap(int) const override { return true; }
  void onRowLongPress(int index) override;
  bool rowsTakeLongPress() const override { return true; }
  void activatePosition(int position, bool longPress) override;
  bool handleCustomInput() override;
  void drawChrome() override;
  void drawFooter() override;
  static void onPreview(const freeink::ui::ActionEvent& event, void* user);
  void togglePreview(int index);

  void refreshOfflineState();
  bool isDownloadAllRow(int row) const { return hasDownloadAllRow_ && row == static_cast<int>(kOfflineVttsVoiceCount); }
  int voiceIndexForRow(int row) const;
  int rowForVoiceIndex(int voiceIdx) const;
  void promptDownload(int targetVoiceIdx);
  void ensureWifiAndStartDownload();
  void shutdownWifiIfBroughtUp();
  void startDownloadWorker(int targetVoiceIdx);
  static void downloadTaskEntry(void* arg);
  void runDownloadWorker();

  std::atomic<State> state_{State::List};
  std::atomic<int> previewing_{-1};
  std::atomic<int> failedPreview_{-1};

  bool hasDownloadAllRow_ = false;
  size_t missingOfflineCount_ = 0;
  uint32_t missingOfflineBytes_ = 0;
  bool broughtUpWifi_ = false;
  int pendingTargetVoiceIdx_ = -1;
  int activeTargetVoiceIdx_ = -1;

  std::vector<OfflineVoiceDownloader::Target> dlTargets_;
  TaskHandle_t dlTask_ = nullptr;
  std::atomic<bool> workerRunning_{false};
  std::atomic<bool> cancelRequested_{false};
  std::atomic<bool> dlFinished_{false};
  std::atomic<bool> needsRedraw_{false};
  std::atomic<OfflineVoiceDownloader::Phase> dlPhase_{OfflineVoiceDownloader::Phase::Connecting};
  std::atomic<size_t> dlFileIdx_{0};
  std::atomic<size_t> dlFileTotal_{0};
  std::atomic<size_t> dlBytesDone_{0};
  std::atomic<size_t> dlBytesTotal_{0};
  std::atomic<const char*> dlDisplayName_{nullptr};
  std::atomic<OfflineVoiceDownloader::Result> dlResult_{OfflineVoiceDownloader::Result::Ok};
  std::string dlErrorDetail_;
  unsigned long lastProgressDrawMs_ = 0;
  OfflineVoiceDownloader::Phase lastDrawnPhase_{OfflineVoiceDownloader::Phase::Connecting};
  size_t lastDrawnFileIdx_ = SIZE_MAX;

  std::string rowSubtitles_[kMaxPickerRows];
  freeink::ui::ListItem rowItems_[kMaxPickerRows];
};
