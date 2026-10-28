# FBOX

**中文** | [English](README.en.md)

ESP32-C6 桌面设备工程合集：翻转时钟（FZSZ）、摇一摇抽奖机（FBOX-Lot）、硬件监控测试（Test）。

当前主线固件：`FBOX_程序/FBOX-FZSZ/FZSZ-IMP/FZSZ-IMP.ino`

## 目录结构

```text
FBOX/
├── .gitignore                     # 排除构建产物与编辑器本地配置
├── README.md                      # 本文件（中文，仓库首页默认显示）
├── README.en.md                   # 英文版
├── 交接说明/                      # 文档目录
│   ├── 项目AI交接说明.md          # 交接主文档：目录结构、版本规则、硬件引脚、故障记录
│   └── BMI160测试校准说明.md      # BMI160 轴向实测 / 初始化确认 / 零偏与姿态标定
├── 字体/                          # Orbitron .ttf 原始素材（各 sketch 内的 .h 由它生成）
└── FBOX_程序/
    ├── FBOX-FZSZ/                 # 翻转时钟
    │   ├── FZSZ/                  # 初始版（保留不动）
    │   ├── FZSZ-IMP/               # 当前主线
    │   ├── FZSZ-Mirror/           # 无屏镜像版（Web 镜像调试）
    │   └── 翻转时钟物料/          # 元件实物照片、电路图、HTML 样例
    ├── FBOX-Lottery/
    │   └── FBOX-Lot/              # 摇一摇抽奖机
    └── Test/                      # 硬件监控测试（串口诊断）
```

> 实物照片、电路图等设计资料保存在 `翻转时钟物料/`，随仓库一起版本管理。

## 硬件

ESP32-C6 + ST7789 240×240 + AHT21 + ENS160 + BMI160 + WS2812 + 无源蜂鸣器。

I2C：SDA=GPIO2、SCL=GPIO1（100 kHz）；SPI：MOSI=6、SCK=7、CS=14、DC=15、RST=21、BL=22；蜂鸣器=GPIO23；灯带 DIN=GPIO8。

## 烧录

用 Arduino IDE 打开对应 sketch 目录（**文件夹名必须与 `.ino` 同名**），编译后烧录。

**工具菜单固定设置**（2026-10-28 定，之后一律按此烧录）：

| 选项 | 取值 |
|---|---|
| 开发板 | ESP32C6 Dev Module |
| **USB CDC On Boot** | **Enabled** |
| **Partition Scheme** | **Huge APP (3MB No OTA/1MB SPIFFS)** |
| CPU Frequency | 160MHz (WiFi) |
| Flash Frequency / Mode / Size | 80MHz / QIO / 4MB (32Mb) |
| Core Debug Level / JTAG Adapter | None / Disabled |
| Erase All Flash Before Sketch Upload | Disabled |

前两项为定制项；其余保持默认即可。这些是 IDE 的板级选项（保存在本机），换板或重装 IDE 后需重新确认。

## 文档

- [项目AI交接说明](交接说明/项目AI交接说明.md)
- [BMI160 测试校准说明](交接说明/BMI160测试校准说明.md)
