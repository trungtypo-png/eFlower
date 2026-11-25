#pragma once

// Shared by AudioManager and Microphone. Only include in Metalio audio paths.
// Lifecycle calls belong to one hardware/control task. One reader and one
// writer may stream concurrently; end/powerDown must not race their own I/O.
#include <BoardConfig.h>
#include <HardwareSerial.h>
#include <cstring>
#include <detail/MetalioPcm.h>
#include <driver/i2s_std.h>
#include <functional>
#include <mutex>
#include <vector>

namespace freeink {
namespace metalio {
constexpr uint32_t AUDIO_RATE = 16000;

#if FREEINK_DEVICE_METALIO_EINK4_PLUS
constexpr int UART_NUM = 1;
constexpr int UART_RX_PIN = 38;
constexpr int UART_TX_PIN = 39;

enum class BtMode : uint8_t { Unknown = 0, SpeakerMode1 = 1, BtTxMode2 = 2 };

struct BtDevice {
  char address[13] = {};
  char name[64] = {};
};

inline bool setAmplifier(bool on) { return freeink::metalioplus::setAmplifier(on); }
inline bool boardEnsureBooted() { return freeink::metalioplus::ensureBooted(); }
#else
constexpr int UART_NUM = 2;
constexpr int UART_RX_PIN = 47;
constexpr int UART_TX_PIN = 48;

inline bool boardEnsureBooted() { return ensureBooted(); }
#endif

struct AudioBus {
  i2s_chan_handle_t tx = nullptr;
  i2s_chan_handle_t rx = nullptr;
  const void* speaker = nullptr;
  const void* microphone = nullptr;
  bool txEnabled = false;
  bool rxEnabled = false;
  HardwareSerial uart{UART_NUM};
#if FREEINK_DEVICE_METALIO_EINK4_PLUS
  std::mutex uartMutex;
  bool uartStarted = false;
  BtMode btMode = BtMode::Unknown;
  bool btConnected = false;
  char connectedMac[13] = {};
#endif
};

inline AudioBus& audioBus() {
  static AudioBus bus;
  return bus;
}

inline void destroyAudioBus() {
  auto& b = audioBus();
  if (b.txEnabled) i2s_channel_disable(b.tx);
  if (b.rxEnabled) i2s_channel_disable(b.rx);
  b.txEnabled = b.rxEnabled = false;
  if (b.tx) i2s_del_channel(b.tx);
  if (b.rx) i2s_del_channel(b.rx);
  b.tx = b.rx = nullptr;
#if FREEINK_DEVICE_METALIO_EINK4_PLUS
  if (b.uartStarted) {
    b.uart.end();
    b.uartStarted = false;
  }
  b.btMode = BtMode::Unknown;
  b.btConnected = false;
  b.connectedMac[0] = '\0';
#else
  b.uart.end();
#endif
}

namespace detail {
inline bool pollUartLines(HardwareSerial& uart, char* line, size_t cap, size_t& len, bool& overflow,
                          const char* expectToken, bool& matched, bool& cmdError) {
  while (uart.available() > 0) {
    const int raw = uart.read();
    if (raw < 0) break;
    const char c = static_cast<char>(raw);
    if (c == '\r' || c == '\n') {
      line[len] = '\0';
      if (!overflow && len > 0) {
        if (expectToken) {
          const char* tok = strstr(line, expectToken);
          if (tok && (tok[strlen(expectToken)] == '\0' || tok[strlen(expectToken)] == ' ')) {
            matched = true;
          }
        }
        if (strstr(line, "ERROR") || strstr(line, "FAIL")) cmdError = true;
      }
      len = 0;
      overflow = false;
    } else if (c >= 32 && c < 127) {
      if (len + 1 < cap) {
        line[len++] = c;
      } else {
        overflow = true;
      }
    }
  }
  return matched;
}

inline bool readUartLine(HardwareSerial& uart, char* line, size_t cap, size_t& len, bool& overflow) {
  while (uart.available() > 0) {
    const int raw = uart.read();
    if (raw < 0) break;
    const char c = static_cast<char>(raw);
    if (c == '\r' || c == '\n') {
      if (len > 0 && !overflow) {
        line[len] = '\0';
        len = 0;
        overflow = false;
        return true;
      }
      len = 0;
      overflow = false;
    } else if (c >= 32 && c < 127) {
      if (len + 1 < cap) {
        line[len++] = c;
      } else {
        overflow = true;
      }
    }
  }
  return false;
}

inline bool isHexChar(char c) {
  return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

inline bool applyBtModeCmd(HardwareSerial& uart, const char* preCmd, const char* modeCmd, const char* expectAck) {
#if FREEINK_DEVICE_METALIO_EINK4_PLUS
  constexpr int kRetries = 3;
  constexpr unsigned long kSettleMs = 700;
  constexpr unsigned long kAckTimeoutMs = 1200;
  char line[128] = {};
  for (int attempt = 0; attempt < kRetries; ++attempt) {
    while (uart.available() > 0) uart.read();
    if (uart.print(preCmd) == 0) continue;
    uart.flush();
    size_t len = 0;
    bool overflow = false;
    bool matched = false;
    bool cmdError = false;
    const unsigned long settleEnd = millis() + kSettleMs;
    while (static_cast<long>(settleEnd - millis()) > 0) {
      pollUartLines(uart, line, sizeof(line), len, overflow, nullptr, matched, cmdError);
      if (cmdError) break;
      delay(10);
    }
    if (cmdError) {
      delay(250);
      continue;
    }
    len = 0;
    overflow = false;
    matched = false;
    if (uart.print(modeCmd) == 0) continue;
    uart.flush();
    const unsigned long ackEnd = millis() + kAckTimeoutMs;
    while (static_cast<long>(ackEnd - millis()) > 0) {
      pollUartLines(uart, line, sizeof(line), len, overflow, expectAck, matched, cmdError);
      if (matched) return true;
      if (cmdError) break;
      delay(10);
    }
    log_w("BH1098G %s attempt %d/%d failed", expectAck, attempt + 1, kRetries);
    delay(250);
  }
  return false;
#else
  (void)expectAck;
  if (uart.print(preCmd) == 0) return false;
  uart.flush();
  delay(700);
  if (uart.print(modeCmd) == 0) return false;
  uart.flush();
  return true;
#endif
}
}  // namespace detail

#if FREEINK_DEVICE_METALIO_EINK4_PLUS
inline bool ensureUartStarted() {
  auto& b = audioBus();
  if (!boardEnsureBooted()) return false;
  if (!b.uartStarted) {
    b.uart.begin(115200, SERIAL_8N1, UART_RX_PIN, UART_TX_PIN);
    b.uartStarted = true;
  }
  return true;
}

inline BtMode currentBtMode() { return audioBus().btMode; }
inline bool isBtConnected() { return audioBus().btConnected; }
inline const char* connectedBtMac() { return audioBus().connectedMac; }

inline bool setAudioMode(BtMode mode) {
  auto& b = audioBus();
  std::lock_guard<std::mutex> lock(b.uartMutex);
  if (!ensureUartStarted()) return false;
  if (b.btMode == mode) return true;
  if (mode == BtMode::BtTxMode2) {
    setAmplifier(false);
    if (!detail::applyBtModeCmd(b.uart, "AT+TX=1\r\n", "AT+MODE=2\r\n", "SET MODE 2")) return false;
  } else {
    if (!detail::applyBtModeCmd(b.uart, "AT+RX=2\r\n", "AT+MODE=1\r\n", "SET MODE 1")) return false;
  }
  b.btMode = mode;
  b.btConnected = false;
  b.connectedMac[0] = '\0';
  return true;
}

inline bool scanBtDevices(std::vector<BtDevice>& out, uint32_t timeoutMs = 10000,
                          std::function<bool()> shouldAbort = nullptr) {
  out.clear();
  if (!setAudioMode(BtMode::BtTxMode2)) return false;
  auto& b = audioBus();
  std::lock_guard<std::mutex> lock(b.uartMutex);
  while (b.uart.available() > 0) b.uart.read();
  if (b.uart.print("AT+INQUIRING\r\n") == 0) return false;
  b.uart.flush();

  char line[192] = {};
  size_t len = 0;
  bool overflow = false;
  const unsigned long deadline = millis() + timeoutMs;
  while (static_cast<long>(deadline - millis()) > 0) {
    if (shouldAbort && shouldAbort()) break;
    while (detail::readUartLine(b.uart, line, sizeof(line), len, overflow)) {
      if (strncmp(line, "AT+BT:", 6) == 0) {
        const char* payload = line + 6;
        if (strlen(payload) >= 12) {
          bool hexOk = true;
          for (int i = 0; i < 12 && hexOk; ++i) hexOk = detail::isHexChar(payload[i]);
          if (hexOk) {
            bool dup = false;
            for (const auto& d : out) {
              if (strncmp(d.address, payload, 12) == 0) {
                dup = true;
                break;
              }
            }
            if (!dup) {
              BtDevice dev{};
              memcpy(dev.address, payload, 12);
              dev.address[12] = '\0';
              const char* name = payload + 12;
              while (*name == ' ' || *name == ',' || *name == ':') ++name;
              snprintf(dev.name, sizeof(dev.name), "%s", *name ? name : dev.address);
              out.push_back(dev);
            }
          }
        }
      } else if (strstr(line, "INQ COMPLETE") != nullptr) {
        return true;
      }
    }
    delay(20);
  }
  return true;
}

inline bool connectBtDevice(const char* mac12, uint32_t timeoutMs = 12000) {
  if (!mac12 || strlen(mac12) != 12) return false;
  for (int i = 0; i < 12; ++i) {
    if (!detail::isHexChar(mac12[i])) return false;
  }
  if (!setAudioMode(BtMode::BtTxMode2)) return false;
  auto& b = audioBus();
  std::lock_guard<std::mutex> lock(b.uartMutex);
  while (b.uart.available() > 0) b.uart.read();
  char cmd[32] = {};
  snprintf(cmd, sizeof(cmd), "AT+CONNECT=%s\r\n", mac12);
  if (b.uart.print(cmd) == 0) return false;
  b.uart.flush();

  char line[128] = {};
  size_t len = 0;
  bool overflow = false;
  const unsigned long deadline = millis() + timeoutMs;
  while (static_cast<long>(deadline - millis()) > 0) {
    while (detail::readUartLine(b.uart, line, sizeof(line), len, overflow)) {
      if (strstr(line, "CONNECT SUCCESS") != nullptr) {
        b.btConnected = true;
        memcpy(b.connectedMac, mac12, 13);
        return true;
      }
      if (strstr(line, "CONNECT TIMEOUT") != nullptr || strstr(line, "FAIL") != nullptr) {
        b.btConnected = false;
        b.connectedMac[0] = '\0';
        return false;
      }
    }
    delay(20);
  }
  return false;
}
#endif

inline bool acquireAudio(const void* owner, bool input) {
  auto& b = audioBus();
  const void*& slot = input ? b.microphone : b.speaker;
  if (slot) return slot == owner;
  if (!b.tx) {
    if (!boardEnsureBooted() || !setAmplifier(false)) return false;
#if FREEINK_DEVICE_METALIO_EINK4_PLUS
    if (b.btMode == BtMode::Unknown) {
      if (!setAudioMode(BtMode::SpeakerMode1)) return false;
    } else if (!ensureUartStarted()) {
      return false;
    }
#else
    b.uart.begin(115200, SERIAL_8N1, UART_RX_PIN, UART_TX_PIN);
    if (!detail::applyBtModeCmd(b.uart, "AT+RX=2\r\n", "AT+MODE=1\r\n", "SET MODE 1")) {
      b.uart.end();
      return false;
    }
#endif

    i2s_chan_config_t chan = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_SLAVE);
    chan.auto_clear = true;
    if (i2s_new_channel(&chan, &b.tx, &b.rx) != ESP_OK) {
      destroyAudioBus();
      return false;
    }
    i2s_std_config_t cfg = {};
    cfg.clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(AUDIO_RATE);
    cfg.slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_32BIT, I2S_SLOT_MODE_STEREO);
    cfg.gpio_cfg.mclk = I2S_GPIO_UNUSED;
    cfg.gpio_cfg.bclk = static_cast<gpio_num_t>(BoardConfig::ACTIVE.audio.bclk);
    cfg.gpio_cfg.ws = static_cast<gpio_num_t>(BoardConfig::ACTIVE.audio.lrclk);
    cfg.gpio_cfg.dout = static_cast<gpio_num_t>(BoardConfig::ACTIVE.audio.dout);
    cfg.gpio_cfg.din = static_cast<gpio_num_t>(BoardConfig::ACTIVE.mic.data);
    if (i2s_channel_init_std_mode(b.tx, &cfg) != ESP_OK ||
        i2s_channel_init_std_mode(b.rx, &cfg) != ESP_OK) {
      destroyAudioBus();
      return false;
    }
  }
  slot = owner;
  return true;
}

inline bool startAudio(const void* owner, bool input) {
  auto& b = audioBus();
  if ((input ? b.microphone : b.speaker) != owner) return false;
  bool& enabled = input ? b.rxEnabled : b.txEnabled;
  if (enabled) return true;
  if (i2s_channel_enable(input ? b.rx : b.tx) != ESP_OK) return false;
  enabled = true;
  return true;
}

inline void stopAudio(const void* owner, bool input) {
  auto& b = audioBus();
  if ((input ? b.microphone : b.speaker) != owner) return;
  bool& enabled = input ? b.rxEnabled : b.txEnabled;
  if (enabled) i2s_channel_disable(input ? b.rx : b.tx);
  enabled = false;
}

inline void releaseAudio(const void* owner, bool input) {
  auto& b = audioBus();
  const void*& slot = input ? b.microphone : b.speaker;
  if (slot != owner) return;
  stopAudio(owner, input);
  slot = nullptr;
  if (!b.speaker && !b.microphone) destroyAudioBus();
}
}  // namespace metalio
}  // namespace freeink
