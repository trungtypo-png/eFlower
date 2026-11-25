#pragma once

#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <atomic>
#include <mutex>
#include <string>

#include "activities/Activity.h"

class TtsQrLoginActivity final : public Activity {
 public:
  explicit TtsQrLoginActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
      : Activity("TtsQrLogin", renderer, mappedInput) {}

  bool usesWifi() const override { return true; }
  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&&) override;

 private:
  static void workerEntry(void* arg);
  void runWorker();

  TaskHandle_t workerTask_ = nullptr;
  std::mutex mutex_;
  std::atomic<bool> stopRequested_{false};
  std::atomic<bool> workerRunning_{false};
  std::atomic<bool> needsRedraw_{false};
  std::atomic<bool> linked_{false};

  std::string deviceCode_;
  std::string qrUrl_;
  std::string statusText_;
};
