# FBOX

[中文](README.md) | **English**

ESP32-C6 desktop device collection: flip clock (**FZSZ**), shake-to-draw lottery (**FBOX-Lot**), and a hardware monitor / diagnostic sketch (**Test**).

Current mainline firmware: `FBOX_程序/FBOX-FZSZ/FZSZ-IMP/FZSZ-IMP.ino`

## Repository layout

```text
FBOX/
├── .gitignore                     # build artifacts & local editor config excluded
├── README.md                      # Chinese README (default on the repo page)
├── README.en.md                   # English README (this file)
├── 交接说明/                      # documentation folder
│   ├── 项目AI交接说明.md          # main handover doc: structure, versioning, pins, known issues
│   └── BMI160测试校准说明.md      # BMI160 axis measurements / calibration procedure
├── 字体/                          # Orbitron .ttf sources (each sketch embeds generated .h)
└── FBOX_程序/
    ├── FBOX-FZSZ/                 # flip clock
    │   ├── FZSZ/                  # initial snapshot (kept untouched)
    │   ├── FZSZ-IMP/               # current mainline
    │   ├── FZSZ-Mirror/           # headless version (mirrors canvas over HTTP)
    │   └── 翻转时钟物料/          # component photos, schematics, web-config preview
    ├── FBOX-Lottery/
    │   └── FBOX-Lot/              # shake-to-draw lottery
    └── Test/                      # hardware monitor / serial diagnostics
```

> Component photos, schematics and design assets live in `翻转时钟物料/` and are versioned with the repository.

## Hardware

ESP32-C6 + ST7789 240×240 + AHT21 + ENS160 + BMI160 + WS2812 + passive buzzer.

I2C: SDA=GPIO2, SCL=GPIO1 (100 kHz); SPI: MOSI=6, SCK=7, CS=14, DC=15, RST=21, BL=22; buzzer=GPIO23; LED strip DIN=GPIO8.

## Flashing

Open the corresponding sketch folder in the Arduino IDE — **the folder name must match the `.ino` file name** (e.g. `FZSZ-IMP/FZSZ-IMP.ino`), then compile and upload. Board: ESP32-C6.

## Documentation

The handover documents are written in Chinese:

- [项目AI交接说明 (handover / project notes)](交接说明/项目AI交接说明.md)
- [BMI160 测试校准说明 (sensor calibration)](交接说明/BMI160测试校准说明.md)
