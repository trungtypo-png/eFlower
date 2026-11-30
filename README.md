<p align="center"><img src="docs/images/eflower/eflower-logo.png" width="160" alt="eFlower logo"></p>

# eFlower reader for Metalio 4 Plus

eFlower is custom e-reader firmware for the **Metalio E-Ink4 Plus** with **on-device text-to-speech for EPUBs**. It is based on [Witch(hunt) Reader](https://github.com/jpirnay/witchhunt-reader) and [CrossPoint Reader](https://github.com/crosspoint-reader/crosspoint-reader), and supports EPUB, TXT, Markdown, and XTC with CSS layout, OpenType shaping, RTL, and vertical CJK text.

## Read Aloud (TTS)

- **Offline voices.** eFlower 1.1.0 offers six vtts voices for Vietnamese, English, and mixed Vietnamese–English text. Download a voice over Wi-Fi once to the microSD card, then listen without Wi-Fi or an account.
- **Playback controls.** Use Sonic to change the reading speed while preserving pitch. Listen through the built-in speaker or a paired Bluetooth audio device.
- **Start listening.** In **Settings → Listen → Voice**, choose and download an offline voice. Open an EPUB, tap the center of the page, then select **Listen → Start reading**.

## Screenshots

Device screenshots from eFlower 1.0.0. The voice picker changed in 1.1.0 to add downloadable offline voices.

| Read Aloud | Listen settings |
| :---: | :---: |
| <img src="docs/images/eflower/reader-tts.png" width="240" alt="EPUB reader with the Listen panel and reading speed controls"> | <img src="docs/images/eflower/listen-settings.png" width="240" alt="Listen settings with voice, reading speed, and audio output options"> |

| Flower Home | Library |
| :---: | :---: |
| <img src="docs/images/eflower/home.png" width="240" alt="Flower Home with the current book, reading stats, and recent books"> | <img src="docs/images/eflower/library.png" width="240" alt="eFlower Library in cover grid mode"> |

---

## Supported Device

| Device | MCU | Display | Memory | Hardware Features |
| --- | --- | --- | --- | --- |
| **Metalio E-Ink4 Plus** | ESP32-S31 (320 MHz) | 4.7" 684×1216 parallel E-Ink (EPDiy) | 16 MB Flash, 16 MB PSRAM | FT6336U capacitive touch, SC7A20H accelerometer (auto-rotate), PCF8563 RTC, BQ27220 fuel gauge, dual-tone warm/cold frontlight, haptic vibration motor, 4-bit SDMMC |

---

## What's New for Metalio 4 Plus

- **Flower Home Theme (`Settings → Theme → Flower`)**:
  - High-contrast dark **Reading Hero Card** with book cover, title, author, reading progress bar (`%`), and clean white `Resume` pill.
  - **Reading Stats Strip** (`Today | Streak | WPM`) directly below the hero card.
  - Balanced 3-column **Recent Books** grid with edge-to-edge covers (exact thumbnail aspect ratio, zero bottom gap) and pagination dots.
  - **5 icon-only bottom navigation buttons** (`Library`, `Reading Stats`, `File Transfer`, `Weather`, `Settings`) with enlarged `44×44` crisp icons.
- **Publisher Styling & Drop Cap (`TAG_PageDropCap`)**:
  - Direct glyph-scaled drop caps with smooth greedy text-wrapping around the drop cap.
  - Full CSS sibling combinator support (`+` and `~`, including `h1 + p`, `.firstpara`, `::first-letter`) commonly used in Vietnamese and international EPUBs.
  - Full TrueType/OpenType font support, RTL scripts, and vertical CJK layouts.
- **Single-Pass GC16 Anti-Aliasing (`EpdiyDriver`)**:
  - Composes B/W text and grayscale anti-aliasing planes into **one single GC16 waveform** (supports both Light Mode and Dark Mode), eliminating the two-pass refresh flash when opening books and turning pages.
- **Calibrated Auto-Rotate (`SC7A20H`)**:
  - Hardware-verified 180° accelerometer mount correction (`imuFlipX`, `imuFlipY`) in `BoardConfig.h` and `Imu.cpp` so all 4 orientations rotate accurately.
- **Haptic Feedback & Hardware Controls**:
  - Unified I2C bus locking (`HalI2cBus` ↔ `freeink::I2cBusLock`) for reliable haptic vibration on touch and physical page-turn keys (`Volume Up` / `Volume Down`).
  - Accurate `Button Actions Overview` for Metalio 4 Plus (with tap-to-exit and `Remap Front Buttons` hidden).
- **14-bit Frontlight & Accurate Kelvin Color Temperature**:
  - Upgraded dual-channel YX6016N PWM from `20 kHz / 10-bit` to `2 kHz / 14-bit` (`1,638` active steps within the 10% hardware cap) so every `1%` brightness step (`1%..100%`) and low-brightness color blend is smooth and distinct.
  - Constant-brightness warm/cool mixing keeps total luminance steady across the color range, with color temperature displayed in accurate Mired-interpolated **Kelvin (`6500K` – `2700K`)** across the quick drawer and Settings.
- **Touch-Optimized Reader Bars, Portrait Weather & Accurate WPM**:
  - Doubled height of the swipe-up/down reader menu bars and touch buttons for effortless thumb navigation on the 4.7" panel.
  - Portrait-native **Weather** dashboard with bottom touch controls (`Back / Settings / Refresh`) and one-tap **Auto-detect Location** via Wi-Fi IP in Weather Settings.
  - Live `UI Font Size` preview in Settings and calibrated WPM estimation (`130 words/page`, ignoring `< 4 s` skim flips).
- **Self-Contained Repository**:
  - `freeink-sdk` (including `epdiy` and all Metalio 4 Plus driver/IMU patches) is vendored directly inside this repository — no external submodule setup needed.

---

## Touch Gestures & Controls

All gestures and physical buttons can be customized in **Settings → Controls**.

### Touch Gestures

| Gesture | Default Action |
| --- | --- |
| **Swipe Left / Right** | Next / Previous page |
| **Outward Swipe in Left / Right third** | Jump back / forward **10 pages** |
| **Swipe Up / Down on Left edge** | Frontlight **Brightness + / −** |
| **Swipe Up / Down on Right edge** | Frontlight **Warmth Warmer / Cooler** |
| **Swipe Down from Top edge** | Open **Frontlight Control Panel** |
| **Tap Centre** | Open **Reader Menu** |
| **Tap Left / Right** | Previous / Next page (when Tap mode is enabled) |
| **Long Tap Top-Left Corner** *(any screen)* | **Toggle Frontlight** On / Off |
| **Long Tap Left / Right edge** | Previous / Next chapter |
| **Long Tap Centre** | Dictionary lookup |
| **Long Tap Bottom edge** | Star / Bookmark page |
| **Pinch In / Out** *(two fingers)* | Decrease / Increase font size |
| **Two-Finger Rotate CW / CCW** | Cycle screen orientation |

### Physical Buttons

| Button | Location | Default Action |
| --- | --- | --- |
| **Volume Up / Volume Down** | Right side | Previous / Next page (with haptic pulse) |
| **Left / Right** | Bottom bezel | Page turn / list navigation |
| **Menu** | Bottom-left bezel | `Back` (hold to return to `Home`) |
| **AI Key** | Top-right side | `Confirm` |
| **Power** | Lower-right side | Short press: `Home` · Double press: Toggle frontlight · Hold: `Sleep` |

---

## Download & Flash Firmware

Download the factory image, OTA app image, or ZIP bundle from [eFlower 1.1.0 on GitHub Releases](https://github.com/trungtypo-png/eFlower/releases/tag/eFlower-1.1.0). Use the [eFlower Web Flasher and installation guide](https://trungtypo.com/blog/eflower-metalio-4-plus/) to choose the update mode for your device.

The factory image installs the 7.5 MiB dual-OTA layout. For an app-only update, check that the target OTA slot is large enough for the firmware. Back up the device flash before changing the partition layout.

---

## Building from Source

Requires [PlatformIO](https://platformio.org/):

```bash
git clone https://github.com/trungtypo-png/eFlower.git
cd eFlower
git checkout eFlower-1.1.0
pio run -e metalio_eink4_plus_release
```

The compiled app image is generated at `.pio/build/metalio_eink4_plus_release/firmware.bin`.

## Support eFlower / Ủng hộ eFlower

[![Support on Ko-fi](https://ko-fi.com/img/githubbutton_sm.svg)](https://ko-fi.com/trungtypo)
[![VietQR Donate](https://img.shields.io/badge/VietQR-Donate-005a3c?style=flat)](https://github.com/trungtypo-png/epub1t/blob/main/assets/vietqr.png)

---

## Credits

- Based on [Witch(hunt) Reader](https://github.com/jpirnay/witchhunt-reader) by **jpirnay** and [CrossPoint Reader](https://github.com/crosspoint-reader/crosspoint-reader) by **Dave Allie** and contributors.
- Parallel E-Ink driving powered by [EPDiy](https://github.com/vroland/epdiy) and [Free-Ink SDK](https://github.com/jpirnay/freeink-sdk).
- Offline speech uses [vtts](lib/vtts/NOTICE) and speech speed control uses [Sonic](lib/sonic/README.md). Both libraries are licensed under Apache 2.0.
- Licensed under the MIT License (see [LICENSE](LICENSE)).
