#include "BtAudioActivity.h"

#include <BoardConfig.h>

#include <algorithm>
#include <cstdio>

#include "tts/TtsEngine.h"
#include "tts/TtsSettingsStore.h"

namespace fui = freeink::ui;

void BtAudioActivity::onEnter() {
  TTS_SETTINGS.loadFromFile();
  UiListActivity::onEnter();
  requestUpdate();
}

void BtAudioActivity::rebuildRows() {
  int n = 0;
  auto setRow = [&](const std::string& lbl, const std::string& sub) {
    rowLabels_[n] = lbl;
    rowSubtitles_[n] = sub;
    auto& item = rowItems_[n];
    item = {};
    item.label = rowLabels_[n].c_str();
    item.subtitle = rowSubtitles_[n].c_str();
    item.actionValue = static_cast<int16_t>(n);
    ++n;
  };

  const bool btMode = TTS_SETTINGS.getOutputMode() == TtsSettingsStore::OUTPUT_BLUETOOTH;
  setRow("Audio Output Mode", btMode ? "Bluetooth Headphones (Mode 2)" : "Internal Speaker (Mode 1)");

#if FREEINK_DEVICE_METALIO_EINK4_PLUS
  std::string connSub;
  if (freeink::metalio::isBtConnected()) {
    connSub = std::string("Connected: ") + freeink::metalio::connectedBtMac();
  } else if (freeink::metalio::currentBtMode() == freeink::metalio::BtMode::BtTxMode2) {
    connSub = statusMsg_.empty() ? "BT TX Mode active (not connected)" : statusMsg_;
  } else {
    connSub = statusMsg_.empty() ? "Speaker mode active" : statusMsg_;
  }
#else
  std::string connSub = "Unsupported on this board";
#endif
  setRow("Connection Status", connSub);

  setRow("Reconnect Saved Headphones", TTS_SETTINGS.getBtDeviceMac().empty() ? "None saved yet"
                                                                             : (TTS_SETTINGS.getBtDeviceName() + " [" +
                                                                                TTS_SETTINGS.getBtDeviceMac() + "]"));
  setRow("Scan Bluetooth Headphones", "Put headphones in pairing mode, then tap");
  setRow("Test Audio Beep", btMode ? "Play 880 Hz tone to Bluetooth" : "Play 880 Hz tone to Speaker");

#if FREEINK_DEVICE_METALIO_EINK4_PLUS
  for (size_t i = 0; i < devices_.size() && n < kMaxRows; ++i) {
    setRow(devices_[i].name[0] ? devices_[i].name : devices_[i].address,
           std::string("Tap to pair/connect [") + devices_[i].address + "]");
  }
#endif
  rowCount_ = n;
}

void BtAudioActivity::buildScreen(UiScreen& screen) {
  layoutListArea(screen);
  rebuildRows();
  auto props = listProps(screen);
  props.labelText = {};
  props.items = rowItems_;
  props.count = static_cast<uint16_t>(rowCount_);
  addList(screen, props, /*hasSubtitle=*/true);
}

void BtAudioActivity::runScan() {
#if FREEINK_DEVICE_METALIO_EINK4_PLUS
  if (!freeink::metalio::scanBtDevices(devices_, 10000)) {
    statusMsg_ = "BH1098G BT scan failed";
  } else {
    char buf[48];
    snprintf(buf, sizeof(buf), "Found %u device(s)", static_cast<unsigned>(devices_.size()));
    statusMsg_ = buf;
  }
#endif
}

void BtAudioActivity::activateIndex(const int index) {
  nav.selected = index;
  app.clearTapFlash();

  if (index == 0) {
    const uint8_t next = TTS_SETTINGS.getOutputMode() == TtsSettingsStore::OUTPUT_BLUETOOTH
                             ? TtsSettingsStore::OUTPUT_SPEAKER
                             : TtsSettingsStore::OUTPUT_BLUETOOTH;
    TTS_SETTINGS.setOutputMode(next);
    TTS_SETTINGS.saveToFile();
#if FREEINK_DEVICE_METALIO_EINK4_PLUS
    freeink::metalio::setAudioMode(next == TtsSettingsStore::OUTPUT_BLUETOOTH ? freeink::metalio::BtMode::BtTxMode2
                                                                              : freeink::metalio::BtMode::SpeakerMode1);
#endif
  } else if (index == 2) {
#if FREEINK_DEVICE_METALIO_EINK4_PLUS
    const std::string& mac = TTS_SETTINGS.getBtDeviceMac();
    if (!mac.empty()) {
      if (freeink::metalio::connectBtDevice(mac.c_str(), 12000)) {
        TTS_SETTINGS.setOutputMode(TtsSettingsStore::OUTPUT_BLUETOOTH);
        TTS_SETTINGS.saveToFile();
        statusMsg_ = "Connected!";
      } else {
        statusMsg_ = "Connect timeout";
      }
    }
#endif
  } else if (index == 3) {
    runScan();
  } else if (index == 4) {
    statusMsg_ = TtsEngine::getInstance().playTestBeep(880, 400) ? "Beep OK" : "Beep failed";
  } else if (index >= kFixedRows) {
#if FREEINK_DEVICE_METALIO_EINK4_PLUS
    const size_t devIdx = static_cast<size_t>(index - kFixedRows);
    if (devIdx < devices_.size()) {
      const auto dev = devices_[devIdx];
      if (freeink::metalio::connectBtDevice(dev.address, 12000)) {
        TTS_SETTINGS.setBtDevice(dev.address, dev.name);
        TTS_SETTINGS.setOutputMode(TtsSettingsStore::OUTPUT_BLUETOOTH);
        TTS_SETTINGS.saveToFile();
        statusMsg_ = std::string("Paired: ") + dev.name;
      } else {
        statusMsg_ = "Connect failed";
      }
    }
#endif
  }

  requestUpdate();
}
