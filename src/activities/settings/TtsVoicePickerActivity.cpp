#include "TtsVoicePickerActivity.h"

#include <GfxRenderer.h>
#include <HalClock.h>
#include <HalStorage.h>
#include <I18n.h>
#include <I18nKeys.h>
#include <Logging.h>
#include <WiFi.h>

#include <algorithm>
#include <cstdio>

#include "MappedInputManager.h"
#include "activities/network/WifiSelectionActivity.h"
#include "activities/util/ConfirmationActivity.h"
#include "components/UITheme.h"
#include "components/icons/metalioNav.h"
#include "components/themes/BaseTheme.h"
#include "components/themes/MetalioSettingsStyle.h"
#include "fontIds.h"
#include "tts/TtsEngine.h"
#include "tts/TtsSettingsStore.h"

namespace {

// 24x24 BW1 download arrow into tray (lucide/download).
constexpr uint8_t kDownloadSmBits[] = {
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x18, 0x00, 0x00, 0x18, 0x00, 0x00, 0x18, 0x00, 0x00, 0x18, 0x00,
    0x00, 0x18, 0x00, 0x00, 0x18, 0x00, 0x00, 0x18, 0x00, 0x00, 0x18, 0x00, 0x06, 0x18, 0x60, 0x07, 0x18, 0xE0,
    0x03, 0xBD, 0xC0, 0x01, 0xFF, 0x80, 0x00, 0xFF, 0x00, 0x00, 0x7E, 0x00, 0x00, 0x3C, 0x00, 0x30, 0x00, 0x0C,
    0x30, 0x00, 0x0C, 0x3F, 0xFF, 0xFC, 0x1F, 0xFF, 0xF8, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
};
constexpr freeink::ui::BitmapRef kDownloadSmIcon{kDownloadSmBits, 24, 24, freeink::ui::BitmapFormat::BW1};

double bytesToMbDisplay(uint32_t bytes) {
  const double mb = static_cast<double>(bytes) / (1024.0 * 1024.0);
  return mb < 0.1 ? 0.1 : mb;
}

const char* errorMessageFor(OfflineVoiceDownloader::Result res) {
  switch (res) {
    case OfflineVoiceDownloader::Result::StorageError:
      return tr(STR_TTS_VOICE_DL_ERR_SD);
    case OfflineVoiceDownloader::Result::ZipError:
    case OfflineVoiceDownloader::Result::ExtractError:
      return tr(STR_TTS_VOICE_DL_ERR_ZIP);
    case OfflineVoiceDownloader::Result::NetworkError:
    case OfflineVoiceDownloader::Result::HttpError:
    default:
      return tr(STR_TTS_VOICE_DL_ERR_NET);
  }
}

}  // namespace

void TtsVoicePickerActivity::onEnter() {
  TTS_SETTINGS.ensureLoaded();
  refreshOfflineState();
  UiListActivity::onEnter();
  for (size_t i = 0; i < kTtsVoiceOptionCount; ++i) {
    if (TTS_SETTINGS.getVoice() == kTtsVoiceOptions[i].id) {
      nav.requestSelection(rowForVoiceIndex(static_cast<int>(i)));
      break;
    }
  }
  app.on(ACTION_USER, &TtsVoicePickerActivity::onPreview, this);
  requestUpdate();
}

void TtsVoicePickerActivity::onExit() {
  cancelRequested_ = true;
  for (int i = 0; i < 500 && workerRunning_.load(); ++i) {
    vTaskDelay(pdMS_TO_TICKS(10));
  }
  if (previewing_.load() >= 0) TtsEngine::getInstance().stop();
  shutdownWifiIfBroughtUp();
  UiListActivity::onExit();
}

void TtsVoicePickerActivity::loop() {
  UiListActivity::loop();

  if (dlFinished_.exchange(false)) {
    for (int i = 0; i < 200 && workerRunning_.load(); ++i) {
      vTaskDelay(pdMS_TO_TICKS(5));
    }
    shutdownWifiIfBroughtUp();
    refreshOfflineState();
    const auto res = dlResult_.load();
    if (res == OfflineVoiceDownloader::Result::Ok) {
      if (activeTargetVoiceIdx_ >= 0 && activeTargetVoiceIdx_ < static_cast<int>(kTtsVoiceOptionCount)) {
        TTS_SETTINGS.setVoice(kTtsVoiceOptions[activeTargetVoiceIdx_].id);
        TTS_SETTINGS.saveToFile();
        nav.requestSelection(rowForVoiceIndex(activeTargetVoiceIdx_));
      }
      state_ = State::List;
    } else if (res == OfflineVoiceDownloader::Result::Cancelled) {
      state_ = State::List;
    } else {
      state_ = State::Error;
    }
    buttonEvents.drain();
    renderer.setNextDisplayRefreshMode(HalDisplay::HALF_REFRESH);
    requestUpdate();
    return;
  }

  if (state_.load() == State::Downloading && needsRedraw_.exchange(false)) {
    const auto phase = dlPhase_.load();
    const size_t fileIdx = dlFileIdx_.load();
    const unsigned long now = millis();
    if (phase != lastDrawnPhase_ || fileIdx != lastDrawnFileIdx_ || now - lastProgressDrawMs_ >= 500) {
      lastDrawnPhase_ = phase;
      lastDrawnFileIdx_ = fileIdx;
      lastProgressDrawMs_ = now;
      requestUpdate();
    }
  }

  if (previewing_.load() >= 0 && !TtsEngine::getInstance().isPlaying()) {
    previewing_ = -1;
    requestUpdate();
  }
}

void TtsVoicePickerActivity::refreshOfflineState() {
  size_t missing = 0;
  uint32_t bytes = 0;
  OfflineVoiceDownloader::collectAllMissingTargets(&missing, &bytes);
  missingOfflineCount_ = missing;
  missingOfflineBytes_ = bytes;
  hasDownloadAllRow_ = (missing > 0);
}

int TtsVoicePickerActivity::voiceIndexForRow(const int row) const {
  if (row < 0) return -1;
  if (hasDownloadAllRow_) {
    if (row == static_cast<int>(kOfflineVttsVoiceCount)) return -1;
    if (row > static_cast<int>(kOfflineVttsVoiceCount)) return row - 1;
  }
  return row < static_cast<int>(kTtsVoiceOptionCount) ? row : -1;
}

int TtsVoicePickerActivity::rowForVoiceIndex(const int voiceIdx) const {
  if (voiceIdx < 0) return 0;
  if (hasDownloadAllRow_ && voiceIdx >= static_cast<int>(kOfflineVttsVoiceCount)) {
    return voiceIdx + 1;
  }
  return voiceIdx;
}

void TtsVoicePickerActivity::buildScreen(UiScreen& screen) {
  layoutListArea(screen);
  if (state_.load() != State::List) return;

  const std::string& activeVoice = TTS_SETTINGS.getVoice();
  const bool openTier = TTS_SETTINGS.isOpenTier();
  const uint8_t used = TTS_SETTINGS.getOpenQuotaUsed();
  const uint8_t limit = TTS_SETTINGS.getOpenQuotaLimit();
  const int playing = previewing_.load();
  const int failed = failedPreview_.load();
  const int totalRows = listCount();
  char sub[96];

  for (int row = 0; row < totalRows; ++row) {
    auto& item = rowItems_[row];
    item = {};
    item.actionValue = static_cast<int16_t>(row);

    if (isDownloadAllRow(row)) {
      snprintf(sub, sizeof(sub), tr(STR_TTS_VOICE_DOWNLOAD_ALL_SUB), static_cast<unsigned>(missingOfflineCount_),
               bytesToMbDisplay(missingOfflineBytes_));
      rowSubtitles_[row] = sub;
      item.label = tr(STR_TTS_VOICE_DOWNLOAD_ALL);
      item.subtitle = rowSubtitles_[row].c_str();
      item.valueIcon = &kDownloadSmIcon;
    } else {
      const int vi = voiceIndexForRow(row);
      const bool isActive = (activeVoice == kTtsVoiceOptions[vi].id);
      const auto* off = findOfflineVoice(kTtsVoiceOptions[vi].id);
      const bool offInstalled = off ? OfflineVoiceDownloader::isVoiceInstalled(*off) : true;

      if (vi == failed) {
        rowSubtitles_[row] = TtsEngine::getInstance().statusText();
      } else if (off) {
        if (offInstalled) {
          const char* baseSub = tr(STR_TTS_VOICE_OFFLINE_SUB);
          rowSubtitles_[row] = isActive ? (std::string(tr(STR_TTS_SELECTED_PREFIX)) + baseSub) : std::string(baseSub);
        } else {
          snprintf(sub, sizeof(sub), tr(STR_TTS_VOICE_TAP_TO_DOWNLOAD),
                   bytesToMbDisplay(OfflineVoiceDownloader::missingDownloadBytesFor(*off)));
          rowSubtitles_[row] = sub;
        }
      } else if (!kTtsVoiceOptions[vi].isOpenTier) {
        rowSubtitles_[row] = isActive ? (std::string(tr(STR_TTS_SELECTED_PREFIX)) + tr(STR_TTS_VOICE_FREE_SUB))
                                      : tr(STR_TTS_VOICE_FREE_SUB);
      } else if (openTier) {
        rowSubtitles_[row] = isActive ? (std::string(tr(STR_TTS_SELECTED_PREFIX)) + tr(STR_TTS_VOICE_OPEN_SUB))
                                      : tr(STR_TTS_VOICE_OPEN_SUB);
      } else if (used >= limit) {
        snprintf(sub, sizeof(sub), tr(STR_TTS_VOICE_QUOTA_USED), static_cast<unsigned>(used),
                 static_cast<unsigned>(limit));
        rowSubtitles_[row] = isActive ? (std::string(tr(STR_TTS_SELECTED_PREFIX)) + sub) : std::string(sub);
      } else {
        snprintf(sub, sizeof(sub), tr(STR_TTS_VOICE_QUOTA_LEFT), static_cast<unsigned>(used),
                 static_cast<unsigned>(limit));
        rowSubtitles_[row] = isActive ? (std::string(tr(STR_TTS_SELECTED_PREFIX)) + sub) : std::string(sub);
      }

      item.label = kTtsVoiceOptions[vi].label;
      item.subtitle = rowSubtitles_[row].c_str();
      if (off && !offInstalled) {
        item.valueIcon = &kDownloadSmIcon;
      } else {
        item.valueIcon = (vi == playing) ? &MetalioNavIcons::stopSm : &MetalioNavIcons::playSm;
      }
    }

#if FREEINK_DEVICE_METALIO_EINK4_PLUS
    const int offlineEndRow = hasDownloadAllRow_ ? static_cast<int>(kOfflineVttsVoiceCount)
                                                 : static_cast<int>(kOfflineVttsVoiceCount) - 1;
    const int openStartRow = offlineEndRow + 1;
    if (row == 0) item.sectionHeading = tr(STR_TTS_OFFLINE_LABEL);
    if (row == openStartRow) item.sectionHeading = tr(STR_TTS_VOICE_OPEN_SUB);
    item.boxCorners = (row == 0 || item.sectionHeading) ? freeink::ui::CornersTop : 0;
    if (row == offlineEndRow || row + 1 == totalRows) {
      item.boxCorners |= freeink::ui::CornersBottom;
    }
#endif
  }

  auto props = listProps(screen);
#if FREEINK_DEVICE_METALIO_EINK4_PLUS
  const auto header = listHeaderRect();
  const int16_t top = header.y + header.height;
  MetalioSettingsStyle::drawCanvas(screen.target(), screen.frame().screen(), top);
  const auto body = UITheme::getBodyRect(renderer, true, true);
  const int16_t bottomPad =
      static_cast<int16_t>(std::max<int>(16, renderer.getScreenHeight() - (body.y + body.height)));
  screen.setContentMarginFromScreen({static_cast<int16_t>(top + 10), 0, bottomPad, 0});
  MetalioSettingsStyle::apply(props, screen.theme().bodyText);
  props.rowInset = MetalioStyle::sideInset;
#endif
  props.valueIconAction = ACTION_USER;
  props.partialTrailingRow = false;
  props.items = rowItems_;
  props.count = static_cast<uint16_t>(totalRows);
  addList(screen, props, /*hasSubtitle=*/true);
}

void TtsVoicePickerActivity::onPreview(const freeink::ui::ActionEvent& event, void* user) {
  static_cast<TtsVoicePickerActivity*>(user)->togglePreview(event.value);
}

void TtsVoicePickerActivity::onRowLongPress(const int index) { togglePreview(index); }

void TtsVoicePickerActivity::activatePosition(const int position, const bool longPress) {
  if (longPress) {
    togglePreview(position);
  } else {
    UiListActivity::activatePosition(position, false);
  }
}

void TtsVoicePickerActivity::togglePreview(const int index) {
  if (state_.load() != State::List) return;
  if (index < 0 || index >= listCount()) return;
  if (isDownloadAllRow(index)) {
    promptDownload(-1);
    return;
  }
  const int vi = voiceIndexForRow(index);
  if (vi < 0) return;
  if (const auto* off = findOfflineVoice(kTtsVoiceOptions[vi].id)) {
    if (!OfflineVoiceDownloader::isVoiceInstalled(*off)) {
      promptDownload(vi);
      return;
    }
  }

  auto& tts = TtsEngine::getInstance();
  failedPreview_ = -1;
  const int previous = previewing_.exchange(-1);
  if (previous >= 0) tts.stop();
  if (previous != vi) {
    if (tts.playVoiceSample(kTtsVoiceOptions[vi].id)) {
      previewing_ = vi;
    } else {
      failedPreview_ = vi;
    }
  }
  requestUpdate();
}

void TtsVoicePickerActivity::activateIndex(const int index) {
  if (state_.load() != State::List) return;
  if (index < 0 || index >= listCount()) return;
  nav.selected = index;
  app.clearTapFlash();

  if (isDownloadAllRow(index)) {
    promptDownload(-1);
    return;
  }
  const int vi = voiceIndexForRow(index);
  if (vi < 0) return;
  if (const auto* off = findOfflineVoice(kTtsVoiceOptions[vi].id)) {
    if (!OfflineVoiceDownloader::isVoiceInstalled(*off)) {
      promptDownload(vi);
      return;
    }
  }

  TTS_SETTINGS.setVoice(kTtsVoiceOptions[vi].id);
  TTS_SETTINGS.saveToFile();
  finish();
}

void TtsVoicePickerActivity::promptDownload(const int targetVoiceIdx) {
  if (previewing_.exchange(-1) >= 0) {
    TtsEngine::getInstance().stop();
  }

  ConfirmationActivity::Question q;
  q.cancelLabel = StrId::STR_CANCEL;
  q.acceptLabel = StrId::STR_DOWNLOAD;

  char msg[128];
  if (targetVoiceIdx < 0) {
    q.headline = tr(STR_TTS_VOICE_DOWNLOAD_ALL);
    snprintf(msg, sizeof(msg), tr(STR_TTS_VOICE_DL_ALL_CONFIRM), static_cast<unsigned>(missingOfflineCount_),
             bytesToMbDisplay(missingOfflineBytes_));
  } else {
    const auto* off = findOfflineVoice(kTtsVoiceOptions[targetVoiceIdx].id);
    if (!off) return;
    q.headline = kTtsVoiceOptions[targetVoiceIdx].label;
    snprintf(msg, sizeof(msg), tr(STR_TTS_VOICE_DL_CONFIRM),
             bytesToMbDisplay(OfflineVoiceDownloader::missingDownloadBytesFor(*off)));
  }
  q.message = msg;

  startActivityForResult(std::make_unique<ConfirmationActivity>(renderer, mappedInput, std::move(q)),
                         [this, targetVoiceIdx](const ActivityResult& r) {
                           if (!r.isCancelled) {
                             pendingTargetVoiceIdx_ = targetVoiceIdx;
                             ensureWifiAndStartDownload();
                           } else {
                             requestUpdate();
                           }
                         });
}

void TtsVoicePickerActivity::shutdownWifiIfBroughtUp() {
  if (!broughtUpWifi_) return;
  HalClock::wifiOff(/*skipNtpSync=*/true);
  WiFi.disconnect(false);
  WiFi.mode(WIFI_OFF);
  broughtUpWifi_ = false;
}

void TtsVoicePickerActivity::ensureWifiAndStartDownload() {
  if (WiFi.status() == WL_CONNECTED) {
    startDownloadWorker(pendingTargetVoiceIdx_);
    return;
  }
  broughtUpWifi_ = true;
  startActivityForResult(std::make_unique<WifiSelectionActivity>(renderer, mappedInput, /*autoConnect=*/true),
                         [this](const ActivityResult& r) {
                           if (!r.isCancelled && WiFi.status() == WL_CONNECTED) {
                             startDownloadWorker(pendingTargetVoiceIdx_);
                           } else {
                             shutdownWifiIfBroughtUp();
                             state_ = State::List;
                             requestUpdate();
                           }
                         });
}

void TtsVoicePickerActivity::startDownloadWorker(const int targetVoiceIdx) {
  if (workerRunning_.load()) return;

  activeTargetVoiceIdx_ = targetVoiceIdx;
  if (targetVoiceIdx < 0) {
    dlTargets_ = OfflineVoiceDownloader::collectAllMissingTargets();
  } else {
    const auto* off = findOfflineVoice(kTtsVoiceOptions[targetVoiceIdx].id);
    if (!off) return;
    dlTargets_ = OfflineVoiceDownloader::collectTargetsForVoice(*off, kTtsVoiceOptions[targetVoiceIdx].label);
  }

  if (dlTargets_.empty()) {
    refreshOfflineState();
    state_ = State::List;
    requestUpdate();
    return;
  }

  dlPhase_ = OfflineVoiceDownloader::Phase::Connecting;
  dlFileIdx_ = 0;
  dlFileTotal_ = dlTargets_.size();
  dlBytesDone_ = 0;
  dlBytesTotal_ = 0;
  dlDisplayName_ = dlTargets_[0].displayName;
  dlResult_ = OfflineVoiceDownloader::Result::Ok;
  dlErrorDetail_.clear();
  cancelRequested_ = false;
  dlFinished_ = false;
  needsRedraw_ = false;
  lastProgressDrawMs_ = millis();
  lastDrawnPhase_ = OfflineVoiceDownloader::Phase::Connecting;
  lastDrawnFileIdx_ = SIZE_MAX;

  state_ = State::Downloading;
  workerRunning_ = true;
  if (xTaskCreatePinnedToCore(downloadTaskEntry, "vtts_dl", 12288, this, 1, &dlTask_, 0) != pdPASS) {
    workerRunning_ = false;
    dlTask_ = nullptr;
    dlErrorDetail_ = "Task creation failed";
    dlResult_ = OfflineVoiceDownloader::Result::NetworkError;
    state_ = State::Error;
  }
  requestUpdate();
}

void TtsVoicePickerActivity::downloadTaskEntry(void* arg) {
  auto* self = static_cast<TtsVoicePickerActivity*>(arg);
  self->runDownloadWorker();
  self->dlTask_ = nullptr;
  self->workerRunning_ = false;
  self->dlFinished_ = true;
  vTaskDelete(nullptr);
}

void TtsVoicePickerActivity::runDownloadWorker() {
  std::string errDetail;
  const auto res = OfflineVoiceDownloader::downloadFiles(
      dlTargets_,
      [this](const OfflineVoiceDownloader::Progress& p) {
        dlPhase_ = p.phase;
        dlFileIdx_ = p.fileIndex;
        dlFileTotal_ = p.fileTotal;
        dlDisplayName_ = p.displayName;
        dlBytesDone_ = p.bytesDone;
        dlBytesTotal_ = p.bytesTotal;
        needsRedraw_ = true;
      },
      cancelRequested_, errDetail);

  dlErrorDetail_ = errDetail;
  dlResult_ = res;
  if (res != OfflineVoiceDownloader::Result::Ok && res != OfflineVoiceDownloader::Result::Cancelled) {
    LOG_ERR("VTTS_DL", "Voice download failed (%d): %s", static_cast<int>(res), errDetail.c_str());
  }
}

bool TtsVoicePickerActivity::handleCustomInput() {
  const State st = state_.load();
  if (st == State::List) return false;

  if (st == State::Downloading) {
    if (mappedInput.wasHomeGesture()) {
      cancelRequested_ = true;
    }
    ButtonEventManager::ButtonEvent event;
    while (buttonEvents.consumeEvent(event)) {
      if (event.button == MappedInputManager::Button::Back) {
        cancelRequested_ = true;
      }
    }
    return true;
  }

  // State::Error
  ButtonEventManager::ButtonEvent event;
  while (buttonEvents.consumeEvent(event)) {
    if (event.button == MappedInputManager::Button::Back) {
      state_ = State::List;
      requestUpdate();
      return true;
    }
    if (event.button == MappedInputManager::Button::Confirm) {
      ensureWifiAndStartDownload();
      return true;
    }
  }
  return true;
}

void TtsVoicePickerActivity::drawChrome() {
  UiListActivity::drawChrome();
  const State st = state_.load();
  if (st == State::List) return;

  const auto& metrics = UITheme::getInstance().getMetrics();
  const int pageWidth = renderer.getScreenWidth();
  const int pageHeight = renderer.getScreenHeight();
  const int lineHeight = renderer.getLineHeight(UI_10_FONT_ID);
  const int centerY = (pageHeight - lineHeight) / 2;
  const int maxTextWidth = pageWidth - metrics.contentSidePadding * 2;

  if (st == State::Downloading) {
    const auto phase = dlPhase_.load();
    const size_t fileIdx = dlFileIdx_.load();
    const size_t fileTotal = dlFileTotal_.load();
    const size_t done = dlBytesDone_.load();
    const size_t total = dlBytesTotal_.load();
    const char* name = dlDisplayName_.load();
    if (!name) name = "";

    if (phase == OfflineVoiceDownloader::Phase::Connecting) {
      renderer.drawCenteredText(UI_10_FONT_ID, centerY, tr(STR_TTS_VOICE_CONNECTING));
    } else {
      const char* verb =
          (phase == OfflineVoiceDownloader::Phase::Extracting) ? tr(STR_TTS_VOICE_EXTRACTING) : tr(STR_TTS_VOICE_DOWNLOADING);
      std::string status = std::string(verb) + " " + name + " (" + std::to_string(fileIdx + 1) + "/" +
                           std::to_string(fileTotal) + ")";
      int y = centerY - lineHeight * 2;
      for (const auto& line : renderer.wrappedText(UI_10_FONT_ID, status.c_str(), maxTextWidth, 2)) {
        renderer.drawCenteredText(UI_10_FONT_ID, y, line.c_str());
        y += lineHeight;
      }

      const int pct = (total > 0) ? static_cast<int>((static_cast<uint64_t>(done) * 100ULL) / total) : 0;
      const int barY = centerY + metrics.verticalSpacing;
      GUI.drawProgressBar(
          renderer,
          Rect{metrics.contentSidePadding, barY, pageWidth - metrics.contentSidePadding * 2, metrics.progressBarHeight},
          std::min(100, std::max(0, pct)), 100);

      if (total > 0) {
        char prog[48];
        snprintf(prog, sizeof(prog), "%.1f / %.1f MB (%d%%)", static_cast<double>(done) / (1024.0 * 1024.0),
                 static_cast<double>(total) / (1024.0 * 1024.0), pct);
        renderer.drawCenteredText(UI_10_FONT_ID, barY + metrics.progressBarHeight + metrics.verticalSpacing, prog);
      }
    }
    return;
  }

  // State::Error
  renderer.drawCenteredText(UI_10_FONT_ID, centerY - lineHeight, tr(STR_TTS_VOICE_DL_FAILED), true, EpdFontFamily::BOLD);
  const char* msg = errorMessageFor(dlResult_.load());
  int y = centerY + metrics.verticalSpacing;
  for (const auto& line : renderer.wrappedText(UI_10_FONT_ID, msg, maxTextWidth, 3)) {
    renderer.drawCenteredText(UI_10_FONT_ID, y, line.c_str());
    y += lineHeight;
  }
}

void TtsVoicePickerActivity::drawFooter() {
  const State st = state_.load();
  if (st == State::List) {
    UiListActivity::drawFooter();
    return;
  }
  if (st == State::Downloading) {
    const auto labels = mappedInput.mapLabels(tr(STR_CANCEL), "", "", "");
    GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
    return;
  }
  const auto labels = mappedInput.mapLabels(tr(STR_BACK), tr(STR_RETRY), "", "");
  GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
}
