/*
 * Test（硬件监控版，2026-10-07 由 BMI160_Test 更名）
 * 硬件测试 / 问题修复专用：仅保留最基础的硬件监控读取，全部经串口监视器输出。
 * BMI160 加速度/陀螺仪原始值+dps、AHT21 温湿度、ENS160 eCO2/TVOC 及诊断寄存器。
 * 2026-10-24 新增蜂鸣器测试：GPIO23 无源蜂鸣器上电自检三音 + 串口指令 b/l/s/0/h 手动测试。
 * 2026-10-25 新增屏幕测试：ST7789 240x240 TFT，上电自检彩色渐变 + 串口指令 f/t/c 手动测试。
 * 2026-10-25 新增黑位软件优化：串口指令 BL 0-100 调背光、GAMMA 0-2 压暗部、VRH 调参考电压、VCOM 调 0xC5。
 * 2026-10-25 默认显示参数固化为 VCOM 0x39 / VRH 0x0C / 背光 35%，上电自动应用。
 * 2026-10-25 新增 LED 测试调节：串口指令 LED r g b / LED OFF / LED AUTO / LBRI 0-255。
 * 2026-10-25 新增陀螺仪姿态测试：串口指令 g 进入/退出，整屏颜色标出倾斜方向（绿正位/红ROLL+/蓝ROLL-/
 *            黄PITCH+/品红PITCH-），串口同时打印原始六轴与 atan2 姿态角，用于确认实际轴向与角度符号。
 * 2026-10-26 新增电池电压诊断：ADC 读 GPIO3（需外接 20k/10k 分压到电池 B+），串口每秒打印 + 指令 v 立即打印。
 */
#include <Wire.h>
#include <math.h>
#include <Adafruit_NeoPixel.h>
#include <Arduino_GFX_Library.h>

#define BMI160_ADDR 0x69   // SA0接3.3V时
#define AHT21_ADDR  0x38
#define ENS160_ADDR 0x53

// I2C 引脚（2026-10-06 物理接线：SCL=GPIO1 / SDA=GPIO2）
#define SDA_PIN 2
#define SCL_PIN 1

#define RGB_PIN 8
Adafruit_NeoPixel rgb(1, RGB_PIN, NEO_GRB + NEO_KHZ800);

#define BUZZER_PIN 23   // 无源蜂鸣器 MLT-8530（正极接 GPIO23、负极接 GND；12/13 是 USB D-/D+ 不可用）

// 电池电压诊断（2026-10-26）：GPIO3 走 ADC1，需外接 20k/10k 分压后再接电池 B+；
// 未接线时引脚悬空，读数无意义（会随干扰漂动）
#define VBAT_PIN 3
#define VBAT_DIV 3.0f   // (20k + 10k) / 10k = 3

// 屏幕引脚（ST7789 240x240 TFT）
#define TFT_MOSI 6
#define TFT_SCLK 7
#define TFT_CS   14
#define TFT_DC   15
#define TFT_RST  21
#define TFT_BL   22

Arduino_DataBus *bus = new Arduino_HWSPI(TFT_DC, TFT_CS, TFT_SCLK, TFT_MOSI, -1);
Arduino_ST7789 *gfx = new Arduino_ST7789(bus, TFT_RST, 0, true, 240, 240, 0, 0);

#define GYRO_LSB_PER_DPS 16.384f   // 陀螺仪默认量程 ±2000dps = 16.384 LSB/(°/s)

// 屏幕颜色常量（Arduino_GFX 不自带，需手动定义）
#define BLACK   0x0000
#define WHITE   0xFFFF
#define RED     0xF800
#define GREEN   0x07E0
#define BLUE    0x001F
#define CYAN    0x07FF
#define YELLOW  0xFFE0

int16_t rawGX, rawGY, rawGZ;     // 陀螺仪原始值（LSB）

// 电池电压：16 次取均值后按分压比还原（analogReadMilliVolts 已带芯片校准）
float readVbat()
{
  uint32_t mv = 0;
  for (int i = 0; i < 16; i++) mv += analogReadMilliVolts(VBAT_PIN);
  return (mv / 16.0f) / 1000.0f * VBAT_DIV;
}

void writeBMI160(byte reg, byte data)
{
  Wire.beginTransmission(BMI160_ADDR);
  Wire.write(reg);
  Wire.write(data);
  Wire.endTransmission();
}

byte readBMI160(byte reg)
{
  Wire.beginTransmission(BMI160_ADDR);
  Wire.write(reg);
  Wire.endTransmission(false);

  Wire.requestFrom(BMI160_ADDR, 1);

  if (Wire.available())
  {
    return Wire.read();
  }

  return 0;
}

bool readGyroRaw()
{
  Wire.beginTransmission(BMI160_ADDR);
  Wire.write(0x0C);   // RATE_X_LSB（陀螺仪数据寄存器 0x0C-0x11，勿用 0x02=ERR_REG）
  Wire.endTransmission(false);

  Wire.requestFrom(BMI160_ADDR, 6);
  if (Wire.available() < 6) return false;

  uint8_t xl = Wire.read();
  uint8_t xh = Wire.read();
  uint8_t yl = Wire.read();
  uint8_t yh = Wire.read();
  uint8_t zl = Wire.read();
  uint8_t zh = Wire.read();

  rawGX = (int16_t)((xh << 8) | xl);
  rawGY = (int16_t)((yh << 8) | yl);
  rawGZ = (int16_t)((zh << 8) | zl);
  return true;
}

// AHT21 温湿度
bool readAccelRaw(int16_t& ax, int16_t& ay, int16_t& az)
{
  Wire.beginTransmission(BMI160_ADDR);
  Wire.write(0x12);   // ACC_X_LSB（加速度数据寄存器 0x12-0x17）
  Wire.endTransmission(false);

  Wire.requestFrom(BMI160_ADDR, 6);

  if (Wire.available() < 6) return false;

  uint8_t xl = Wire.read();
  uint8_t xh = Wire.read();
  uint8_t yl = Wire.read();
  uint8_t yh = Wire.read();
  uint8_t zl = Wire.read();
  uint8_t zh = Wire.read();

  ax = (int16_t)((xh << 8) | xl);
  ay = (int16_t)((yh << 8) | yl);
  az = (int16_t)((zh << 8) | zl);
  return true;
}
bool readAHT21(float& t, float& h)
{
  Wire.beginTransmission(AHT21_ADDR);
  Wire.write(0xAC);   // 触发测量
  Wire.write(0x33);
  Wire.write(0x00);
  if (Wire.endTransmission() != 0) return false;

  delay(80);

  Wire.requestFrom(AHT21_ADDR, 6);
  if (Wire.available() < 6) return false;

  uint8_t b[6];
  for (int i = 0; i < 6; i++) b[i] = Wire.read();

  uint32_t rh = ((uint32_t)b[1] << 12) | ((uint32_t)b[2] << 4) | (b[3] >> 4);
  uint32_t rt = (((uint32_t)b[3] & 0x0F) << 16) | ((uint32_t)b[4] << 8) | b[5];

  h = rh / 1048576.0f * 100.0f;
  t = rt / 1048576.0f * 200.0f - 50.0f;
  return true;
}

// ENS160 eCO2 / TVOC
void writeENS160(byte reg, byte val)
{
  Wire.beginTransmission(ENS160_ADDR);
  Wire.write(reg);
  Wire.write(val);
  Wire.endTransmission();
}

uint8_t readENS160Reg(byte reg)
{
  Wire.beginTransmission(ENS160_ADDR);
  Wire.write(reg);
  Wire.endTransmission(false);

  Wire.requestFrom(ENS160_ADDR, 1);

  if (Wire.available())
  {
    return Wire.read();
  }

  return 0;
}

bool readENS160(int& eco2, int& tvoc)
{
  Wire.beginTransmission(ENS160_ADDR);
  Wire.write(0x24);   // DATA_ECO2（ENS160 寄存器 0x24；0x04 是误用 BMI160 地址）
  Wire.endTransmission(false);

  Wire.requestFrom(ENS160_ADDR, 4);

  if (Wire.available() < 4) return false;

  uint8_t e1 = Wire.read();
  uint8_t e2 = Wire.read();
  uint8_t t1 = Wire.read();
  uint8_t t2 = Wire.read();

  eco2 = e1 | (e2 << 8);  // ENS160 数据寄存器为小端（LSB 在前）
  tvoc = t1 | (t2 << 8);
  return true;
}

void busCheck()
{
  Serial.println("--- Bus check on SDA=GPIO2 SCL=GPIO1 ---");

  Wire.beginTransmission(0x38);
  Serial.print("AHT21 (0x38): ");
  Serial.println(Wire.endTransmission() == 0 ? "OK" : "FAIL");

  Wire.beginTransmission(0x53);
  Serial.print("ENS160(0x53): ");
  Serial.println(Wire.endTransmission() == 0 ? "OK" : "FAIL");

  Wire.beginTransmission(0x69);
  Serial.print("BMI160(0x69): ");
  Serial.println(Wire.endTransmission() == 0 ? "OK" : "FAIL");
}

/* I2C 全地址扫描：打印所有应答地址，确认真实挂载的器件及地址 */
void scanBus()
{
  Serial.println("--- I2C scan 8..119 ---");
  for (byte addr = 8; addr < 120; addr++)
  {
    Wire.beginTransmission(addr);
    if (Wire.endTransmission() == 0)
    {
      byte part = 0xFF;
      Wire.beginTransmission(addr);
      Wire.write(0x00);       // 尝试读各器件的 PART_ID/CHIP 寄存器
      if (Wire.endTransmission(false) == 0)
      {
        Wire.requestFrom(addr, 1);
        if (Wire.available()) part = Wire.read();
      }
      Serial.print("addr 0x");
      Serial.print(addr, HEX);
      Serial.print("  reg0x00=0x");
      Serial.println(part, HEX);
    }
  }
}

uint16_t rgbHue = 0;   // RGB 循环渐变色相（0-359）

// HSV 色相(0-359)→RGB(0-255)，全饱和度全亮度，实现彩虹 RGB 循环渐变
void setRainbowRGB(uint16_t h)
{
  h %= 360;
  byte region = h / 60;
  byte base = h % 60;
  byte comp = base * 255 / 60;   // 0..255
  byte r, g, b;
  switch (region)
  {
    case 0: r = 255;       g = comp;      b = 0;        break;
    case 1: r = 255 - comp; g = 255;      b = 0;        break;
    case 2: r = 0;         g = 255;       b = comp;     break;
    case 3: r = 0;         g = 255 - comp; b = 255;     break;
    case 4: r = comp;      g = 0;         b = 255;      break;
    default: r = 255;      g = 0;         b = 255 - comp; break;
  }
  rgb.setPixelColor(0, r, g, b);
  rgb.show();
}

/* ==================== RGB LED 测试调节（2026-10-25 新增） ====================
 * 硬件：WS2812 单灯，GPIO8。上电默认彩虹循环，可用串口指令固定颜色/改亮度。
 */
bool rgbAuto = true;        // 彩虹循环开关（固定颜色后自动关闭）
uint8_t rgbBright = 32;     // WS2812 亮度（0-255，Adafruit_NeoPixel 原生范围）

/* 设置亮度并立即刷新（0-255）*/
void setRgbBrightness(uint8_t v)
{
  rgbBright = v;
  rgb.setBrightness(v);
  rgb.show();
}

/* 固定颜色：关闭彩虹循环 */
void setRgbColor(uint8_t r, uint8_t g, uint8_t b)
{
  rgbAuto = false;
  rgb.setPixelColor(0, r, g, b);
  rgb.show();
}

/* 恢复彩虹循环（从红色重新开始）*/
void setRgbAuto()
{
  rgbAuto = true;
  rgbHue = 0;
  setRainbowRGB(0);
}

/* LED 指令说明 */
void ledHelp()
{
  Serial.println("[LED] serial commands: LED r g b (0-255, e.g. LED 255 0 0)  LED OFF  LED AUTO  LBRI 0-255");
}

/* ==================== 蜂鸣器测试（2026-10-24 新增，不影响现有监控逻辑） ====================
 * 硬件：无源蜂鸣器 MLT-8530，正极接 GPIO23、负极接 GND（直接驱动），LEDC 输出方波发声。
 * 上电自检低→中→高三个音；运行中通过串口监视器发送单字符指令手动测试。
 */
bool buzzerReady = false;   // ledcAttach 是否成功（失败则跳过所有发声）

/* 停音 */
void buzzerStop()
{
  if (buzzerReady) ledcWriteTone(BUZZER_PIN, 0);
}

/* 阻塞发声：指定频率与时长后自动关闭（自检/串口指令使用，主循环 1s 节拍不受影响） */
void buzzerTone(int freq, int time_ms)
{
  if (!buzzerReady) return;
  ledcWriteTone(BUZZER_PIN, freq);
  delay(time_ms);
  buzzerStop();
}

/* 上电自检：低→中→高三个音，直接听辨蜂鸣器是否正常 */
void buzzerSelfTest()
{
  Serial.println("--- Buzzer self-test (GPIO23, passive MLT-8530) ---");
  if (!buzzerReady)
  {
    Serial.println("[BUZZER] init FAIL, skip self-test");
    return;
  }

  const int freqs[3] = { 1000, 2000, 3000 };
  for (int i = 0; i < 3; i++)
  {
    Serial.print("[BUZZER] tone ");
    Serial.print(freqs[i]);
    Serial.println(" Hz / 150 ms");
    buzzerTone(freqs[i], 150);
    delay(100);
  }
  Serial.println("[BUZZER] self-test done");
}

/* 扫频：500→5000 Hz，测试无源蜂鸣器的谐振点/频响（约 1.4s） */
void buzzerSweep()
{
  Serial.println("[BUZZER] sweep 500 -> 5000 Hz");
  if (!buzzerReady) return;
  for (int f = 500; f <= 5000; f += 100)
  {
    ledcWriteTone(BUZZER_PIN, f);
    delay(30);
  }
  buzzerStop();
  Serial.println("[BUZZER] sweep done");
}

/* 串口指令说明 */
void buzzerHelp()
{
  Serial.println("[BUZZER] serial commands: b=beep 3kHz/100ms  l=long 3kHz/800ms  s=sweep 500-5000Hz  0=stop  h=help");
}

/* ==================== 屏幕测试（2026-10-25 新增，不影响现有监控逻辑） ====================
 * 硬件：ST7789 240x240 TFT，SPI 接口（MOSI=6, SCLK=7, CS=14, DC=15, RST=21, BL=22）。
 * 上电自检：彩色渐变 + 文字；运行中通过串口指令手动测试。
 */
bool screenReady = false;   // gfx->begin() 是否成功

/* 黑位软件优化（2026-10-25 新增）：背光 PWM 调光 + 暗部伽马压暗 + VRH 电压
 * 屏幕黑底发白属于面板漏光/均匀性问题，硬件无法改；软件只能降低整体亮度来让黑色看起来更黑。
 */
bool blReady = false;       // 背光 LEDC 是否初始化成功
uint8_t blPercent = 35;     // 当前背光百分比（默认 35%，实测最佳黑位）

/* 背光占空比设置：GPIO22，5 kHz / 10 位（1023 满亮） */
void setBacklight(uint8_t percent)
{
  if (percent > 100) percent = 100;
  blPercent = percent;
  if (!blReady) return;
  ledcWrite(TFT_BL, (uint32_t)percent * 1023 / 100);
}

/* 伽马暗部预设（0xE0/0xE1 前 5 字节，含 V0P/V1P/V2P/V4P/V6P）
 * 字段数值越低 → 该灰阶电压越低 → 暗部越黑，但会压缩暗部层次。
 * 其余字节沿用库 st7789_type1_init_operations 的出厂值，避免改坏整体色阶。
 */
void setGammaPreset(uint8_t preset)
{
  static const uint8_t tbl[3][2][14] = {
    { // 0：出厂值
      {0xF0, 0x09, 0x13, 0x12, 0x12, 0x2B, 0x3C, 0x44, 0x4B, 0x1B, 0x18, 0x17, 0x1D, 0x21},
      {0xF0, 0x09, 0x13, 0x0C, 0x0D, 0x27, 0x3B, 0x44, 0x4D, 0x0B, 0x17, 0x17, 0x1D, 0x21}
    },
    { // 1：轻压暗部（保留层次）
      {0xF0, 0x04, 0x0C, 0x10, 0x10, 0x2B, 0x3C, 0x44, 0x4B, 0x1B, 0x18, 0x17, 0x1D, 0x21},
      {0xF0, 0x04, 0x0C, 0x0A, 0x0B, 0x27, 0x3B, 0x44, 0x4D, 0x0B, 0x17, 0x17, 0x1D, 0x21}
    },
    { // 2：强压暗部（黑更黑，暗部细节损失）
      {0xF0, 0x00, 0x07, 0x0C, 0x0C, 0x2B, 0x3C, 0x44, 0x4B, 0x1B, 0x18, 0x17, 0x1D, 0x21},
      {0xF0, 0x00, 0x07, 0x07, 0x08, 0x27, 0x3B, 0x44, 0x4D, 0x0B, 0x17, 0x17, 0x1D, 0x21}
    }
  };

  if (preset > 2) preset = 0;

  bus->beginWrite();
  bus->writeCommand(0xE0);
  for (int i = 0; i < 14; i++) bus->write(tbl[preset][0][i]);
  bus->writeCommand(0xE1);
  for (int i = 0; i < 14; i++) bus->write(tbl[preset][1][i]);
  bus->endWrite();
}

/* VRH 电压（0xC3，默认 0x12）：降低可压暗整屏、加深黑位，过低会发灰/闪烁
 * 写 0xC3 前需先写 0xC2=0x01 使能 VRH
 */
void setVRH(uint8_t vrh)
{
  if (vrh > 0x3F) vrh = 0x3F;

  bus->beginWrite();
  bus->writeC8D8(0xC2, 0x01);
  bus->writeC8D8(0xC3, vrh);
  bus->endWrite();
}

/* VCOM 设置（0xC5 寄存器）：数值越低黑位越深，过低会偏红 */
void setVCOM(uint8_t vcomVal)
{
  bus->beginWrite();
  bus->writeC8D8(0xC5, vcomVal);
  bus->endWrite();
  gfx->fillScreen(BLACK);
}

/* 2026-10-25 实测确认的默认显示参数：VCOM 0x39 / VRH 0x0C / 背光 35%
 * 上电后自动应用，串口指令仍可临时覆盖，用于继续微调。
 */
void applyScreenDefaults()
{
  setBacklight(35);
  setVRH(0x0C);
  setVCOM(0x39);
}

/* 上电自检：彩色渐变 + 文字 */
void screenSelfTest()
{
  Serial.println("--- Screen self-test (ST7789 240x240) ---");
  if (!screenReady)
  {
    Serial.println("[SCREEN] init FAIL, skip self-test");
    return;
  }

  // 红→绿→蓝→黄→青→紫 六色渐变
  Serial.println("[SCREEN] drawing color gradient...");
  for (int y = 0; y < 240; y++)
  {
    uint16_t color;
    int band = y / 40;
    int pos = y % 40;
    int val = pos * 255 / 39;
    switch (band)
    {
      case 0: color = gfx->color565(255, val, 0); break;      // 红→黄
      case 1: color = gfx->color565(255 - val, 255, 0); break; // 黄→绿
      case 2: color = gfx->color565(0, 255, val); break;       // 绿→青
      case 3: color = gfx->color565(0, 255 - val, 255); break; // 青→蓝
      case 4: color = gfx->color565(val, 0, 255); break;       // 蓝→紫
      default: color = gfx->color565(255, 0, 255 - val); break; // 紫→红
    }
    gfx->drawFastHLine(0, y, 240, color);
  }
  delay(1000);

  // 显示测试文字
  Serial.println("[SCREEN] drawing text...");
  gfx->fillScreen(BLACK);
  gfx->setTextSize(2);
  gfx->setTextColor(WHITE);
  gfx->setCursor(40, 80);
  gfx->print("SCREEN TEST");
  gfx->setTextSize(1);
  gfx->setTextColor(GREEN);
  gfx->setCursor(60, 120);
  gfx->print("ST7789 240x240 OK");
  gfx->setTextColor(CYAN);
  gfx->setCursor(70, 150);
  gfx->print("2026-10-25");

  Serial.println("[SCREEN] self-test done");
}

/* 填充颜色测试：依次填充红/绿/蓝/白/黑 */
void screenFillTest()
{
  Serial.println("[SCREEN] fill color test...");
  if (!screenReady) return;

  uint16_t colors[] = {RED, GREEN, BLUE, WHITE, BLACK};
  const char* names[] = {"RED", "GREEN", "BLUE", "WHITE", "BLACK"};
  for (int i = 0; i < 5; i++)
  {
    Serial.print("[SCREEN] fill ");
    Serial.println(names[i]);
    gfx->fillScreen(colors[i]);
    delay(800);
  }
  Serial.println("[SCREEN] fill test done");
}

/* 文字测试：不同颜色和大小的文字 */
void screenTextTest()
{
  Serial.println("[SCREEN] text test...");
  if (!screenReady) return;

  gfx->fillScreen(BLACK);

  gfx->setTextSize(3);
  gfx->setTextColor(RED);
  gfx->setCursor(20, 30);
  gfx->print("Size 3");

  gfx->setTextSize(2);
  gfx->setTextColor(GREEN);
  gfx->setCursor(20, 80);
  gfx->print("Size 2");

  gfx->setTextSize(1);
  gfx->setTextColor(BLUE);
  gfx->setCursor(20, 120);
  gfx->print("Size 1");

  gfx->setTextColor(YELLOW);
  gfx->setCursor(20, 150);
  gfx->print("ABCDEFGHIJKLMNOPQRSTUVWXYZ");

  gfx->setTextColor(CYAN);
  gfx->setCursor(20, 170);
  gfx->print("0123456789 !@#$%^&*()");

  Serial.println("[SCREEN] text test done");
}

/* 清屏 */
void screenClear()
{
  if (screenReady)
  {
    gfx->fillScreen(BLACK);
    Serial.println("[SCREEN] cleared");
  }
}

/* 屏幕串口手动测试 */
/* 屏幕指令说明 */
void screenHelp()
{
  Serial.println("[SCREEN] serial commands: f=fill color test  t=text test  c=clear  h=help");
  Serial.println("[VCOM]  VCOM + hex value (default 39, e.g. VCOM 39)");
  Serial.println("[BL]    BL 0-100 (decimal, default 35) backlight brightness, lower = deeper black");
  Serial.println("[GAMMA] GAMMA 0-2 (0=default 1=mild dark 2=strong dark) shadow crush");
  Serial.println("[VRH]   VRH + hex (0x00-0x3F, default 0C) panel reference voltage, lower = dimmer/deeper black");
}

/* ==================== 陀螺仪姿态测试（2026-10-25 新增） ====================
 * 串口发 g 进入/退出。测试期间不做滤波、不扣零偏，直接输出原始六轴与 atan2 姿态角，
 * 并用整屏颜色标出当前倾斜方向，用于确认"往右/往左翻转"时角度符号到底是正是负：
 *   绿=正位（|roll|、|pitch| 均 <15°）  红=ROLL 正  蓝=ROLL 负  黄=PITCH 正  品红=PITCH 负
 * 方向优先比较 |roll| 与 |pitch|，谁大按谁算。
 */
bool imuTestMode = false;
uint8_t imuTestDir = 0xFF;   // 上次方向编号，变化时才整屏重绘

/* 0x0C 起连续 12 字节：GYR X/Y/Z + ACC X/Y/Z（同一帧数据） */
bool readImu12(int16_t v[6])
{
  Wire.beginTransmission(BMI160_ADDR);
  Wire.write(0x0C);
  Wire.endTransmission(false);
  Wire.requestFrom(BMI160_ADDR, 12);
  if (Wire.available() < 12) return false;

  uint8_t b[12];
  for (int i = 0; i < 12; i++) b[i] = Wire.read();

  v[3] = (int16_t)((b[1]  << 8) | b[0]);    // GYR_X
  v[4] = (int16_t)((b[3]  << 8) | b[2]);    // GYR_Y
  v[5] = (int16_t)((b[5]  << 8) | b[4]);    // GYR_Z
  v[0] = (int16_t)((b[7]  << 8) | b[6]);    // ACC_X
  v[1] = (int16_t)((b[9]  << 8) | b[8]);    // ACC_Y
  v[2] = (int16_t)((b[11] << 8) | b[10]);   // ACC_Z
  return true;
}

/* 方向编号：0 正位 / 1 ROLL+ / 2 ROLL- / 3 PITCH+ / 4 PITCH- */
uint8_t imuDirCode(float roll, float pitch)
{
  if (fabsf(roll) < 15.0f && fabsf(pitch) < 15.0f) return 0;
  if (fabsf(roll) >= fabsf(pitch)) return (roll > 0) ? 1 : 2;
  return (pitch > 0) ? 3 : 4;
}

const char* imuDirName(uint8_t d)
{
  static const char* N[5] = {"UPRIGHT", "ROLL +", "ROLL -", "PITCH +", "PITCH -"};
  return N[d > 4 ? 0 : d];
}

uint16_t imuDirColor(uint8_t d)
{
  static const uint16_t C[5] = {0x07E0, 0xF800, 0x001F, 0xFFE0, 0xF81F};   // 绿红蓝黄品红
  return C[d > 4 ? 0 : d];
}

/* 整屏颜色 + 当前角度；颜色变化时才整屏重绘 */
void imuDraw(float roll, float pitch, uint8_t d)
{
  uint16_t bg = imuDirColor(d);
  if (d != imuTestDir)
  {
    imuTestDir = d;
    gfx->fillScreen(bg);
  }

  gfx->setTextColor(BLACK, bg);   // 带背景色写字，旧数字不会残留

  const char* name = imuDirName(d);
  gfx->setTextSize(3);
  gfx->setCursor((240 - (int)strlen(name) * 18) / 2, 30);
  gfx->print(name);

  char buf[24];
  gfx->setTextSize(2);
  sprintf(buf, "ROLL %+05.1f", roll);
  gfx->setCursor((240 - (int)strlen(buf) * 12) / 2, 110);
  gfx->print(buf);

  sprintf(buf, "PIT  %+05.1f", pitch);
  gfx->setCursor((240 - (int)strlen(buf) * 12) / 2, 145);
  gfx->print(buf);

  gfx->setTextSize(1);
  gfx->setCursor(96, 210);
  gfx->print("g = exit");
}

void imuTestEnter()
{
  imuTestMode = true;
  imuTestDir = 0xFF;
  if (screenReady) gfx->fillScreen(BLACK);
  Serial.println("[IMU] === attitude test: raw data, no filter, no bias ===");
  Serial.println("[IMU] screen: GREEN=upright RED=ROLL+ BLUE=ROLL- YELLOW=PITCH+ MAGENTA=PITCH-");
  Serial.println("[IMU] 往右倾/往左倾各做一次，记下屏幕显示的颜色和 ROLL 正负，发 g 退出");
}

void imuTestExit()
{
  imuTestMode = false;
  if (screenReady)
  {
    gfx->setTextColor(WHITE, BLACK);
    gfx->fillScreen(BLACK);
  }
  Serial.println("[IMU] test exit");
}

/* 测试主循环：100ms 一次，打印原始六轴 + 姿态角 */
void imuTestLoop()
{
  static unsigned long lastImu = 0;
  if (millis() - lastImu < 100) return;
  lastImu = millis();

  int16_t v[6];
  if (!readImu12(v)) return;

  float ax = v[0], ay = v[1], az = v[2];
  float gx = v[3] / GYRO_LSB_PER_DPS;
  float gy = v[4] / GYRO_LSB_PER_DPS;
  float gz = v[5] / GYRO_LSB_PER_DPS;

  // 与主线相同的角度公式，便于对照；竖立正位时 ay 最大，roll/pitch 应接近 0
  float roll  = atan2f(ax, ay) * 57.2958f;
  float pitch = atan2f(az, ay) * 57.2958f;

  uint8_t d = imuDirCode(roll, pitch);
  if (screenReady) imuDraw(roll, pitch, d);

  Serial.printf("[IMU] ACC %6d %6d %6d | GYR %6.1f %6.1f %6.1f dps | ROLL %+6.1f PITCH %+6.1f -> %s\n",
                v[0], v[1], v[2], gx, gy, gz, roll, pitch, imuDirName(d));
}

/* 姿态测试指令说明 */
void imuHelp()
{
  Serial.println("[IMU] g = enter/exit attitude test (full-screen color per tilt direction)");
}

/* VCOM 调节（ST7789 寄存器 0xC5）*/
void handleVCOMCommand(String cmd)
{
  // 格式：VCOM XX（XX 为十六进制值）
  if (cmd.startsWith("VCOM") || cmd.startsWith("vcom"))
  {
    String valStr = cmd.substring(4);
    valStr.trim();
    if (valStr.length() == 0)
    {
      Serial.println("[VCOM] Usage: VCOM <hex value> (e.g. VCOM 22)");
      Serial.println("[VCOM] Range: 1A ~ 30, step 02");
      Serial.println("[VCOM] Lower = deeper black, too low = red tint; too high = gray black");
      return;
    }

    char *endptr;
    long vcomVal = strtol(valStr.c_str(), &endptr, 16);

    if (*endptr != '\0' || vcomVal < 0 || vcomVal > 255)
    {
      Serial.print("[VCOM] Invalid value: ");
      Serial.println(valStr);
      return;
    }

    if (!screenReady)
    {
      Serial.println("[VCOM] Screen not initialized");
      return;
    }

    // 写入 VCOM 寄存器（0xC5）
    uint8_t vcomByte = (uint8_t)vcomVal;
    setVCOM(vcomByte);

    Serial.print("[VCOM] Set to 0x");
    Serial.println(vcomByte, HEX);
    Serial.println("[VCOM] Black screen refreshed, please observe");
  }
}

/* 背光调节：BL 0-100（十进制）*/
void handleBLCommand(String cmd)
{
  String valStr = cmd.substring(2);
  valStr.trim();

  if (valStr.length() == 0)
  {
    Serial.print("[BL] current = ");
    Serial.print(blPercent);
    Serial.println("%, usage: BL 0-100");
    return;
  }

  int p = valStr.toInt();
  if (p < 0 || p > 100)
  {
    Serial.println("[BL] Invalid value, usage: BL 0-100");
    return;
  }

  setBacklight((uint8_t)p);
  Serial.print("[BL] backlight = ");
  Serial.print(p);
  Serial.println("%");
}

/* 伽马暗部预设：GAMMA 0-2 */
void handleGammaCommand(String cmd)
{
  String valStr = cmd.substring(5);
  valStr.trim();

  if (valStr.length() == 0)
  {
    Serial.println("[GAMMA] usage: GAMMA 0-2 (0=default 1=mild dark 2=strong dark)");
    return;
  }

  int p = valStr.toInt();
  if (p < 0 || p > 2)
  {
    Serial.println("[GAMMA] Invalid value, usage: GAMMA 0-2");
    return;
  }

  if (!screenReady)
  {
    Serial.println("[GAMMA] Screen not initialized");
    return;
  }

  setGammaPreset((uint8_t)p);
  gfx->fillScreen(BLACK);
  Serial.print("[GAMMA] preset = ");
  Serial.println(p);
}

/* VRH 电压调节：VRH + 十六进制值（0x00-0x3F，出厂 0x12）*/
void handleVRHCommand(String cmd)
{
  String valStr = cmd.substring(3);
  valStr.trim();

  char *endptr;
  long v = strtol(valStr.c_str(), &endptr, 16);

  if (valStr.length() == 0 || *endptr != '\0' || v < 0 || v > 0x3F)
  {
    Serial.println("[VRH] Invalid value, usage: VRH <hex 00-3F>, default 12");
    return;
  }

  if (!screenReady)
  {
    Serial.println("[VRH] Screen not initialized");
    return;
  }

  setVRH((uint8_t)v);
  gfx->fillScreen(BLACK);
  Serial.print("[VRH] Set to 0x");
  Serial.println((uint8_t)v, HEX);
}

/* LED 颜色：LED r g b / LED OFF / LED AUTO */
void handleLEDCommand(String cmd)
{
  String arg = cmd.substring(3);
  arg.trim();

  if (arg.length() == 0)
  {
    ledHelp();
    return;
  }

  if (arg.equalsIgnoreCase("OFF"))
  {
    setRgbColor(0, 0, 0);
    Serial.println("[LED] off");
    return;
  }

  if (arg.equalsIgnoreCase("AUTO"))
  {
    setRgbAuto();
    Serial.println("[LED] rainbow auto on");
    return;
  }

  int r, g, b;
  if (sscanf(arg.c_str(), "%d %d %d", &r, &g, &b) == 3 &&
      r >= 0 && r <= 255 && g >= 0 && g <= 255 && b >= 0 && b <= 255)
  {
    setRgbColor((uint8_t)r, (uint8_t)g, (uint8_t)b);
    Serial.print("[LED] color = ");
    Serial.print(r);
    Serial.print(" ");
    Serial.print(g);
    Serial.print(" ");
    Serial.println(b);
    return;
  }

  Serial.println("[LED] Invalid, usage: LED r g b (0-255) / LED OFF / LED AUTO");
}

/* LED 亮度：LBRI 0-255 */
void handleLEDBrightCommand(String cmd)
{
  String valStr = cmd.substring(4);
  valStr.trim();

  if (valStr.length() == 0)
  {
    Serial.print("[LED] brightness = ");
    Serial.print(rgbBright);
    Serial.println("/255, usage: LBRI 0-255");
    return;
  }

  int v = valStr.toInt();
  if (v < 0 || v > 255)
  {
    Serial.println("[LED] Invalid value, usage: LBRI 0-255");
    return;
  }

  setRgbBrightness((uint8_t)v);
  Serial.print("[LED] brightness = ");
  Serial.print(v);
  Serial.println("/255");
}

void handleScreenCommand()
{
  // 读取整行（支持多字符命令如 VCOM）
  if (Serial.available())
  {
    String line = Serial.readStringUntil('\n');
    line.trim();

    if (line.length() == 0) return;

    // 单字符命令（蜂鸣器/屏幕）
    if (line.length() == 1)
    {
      char c = line.charAt(0);

      // 蜂鸣器指令
      if (c == 'b' || c == 'B') buzzerTone(3000, 100);
      else if (c == 'l' || c == 'L') buzzerTone(3000, 800);
      else if (c == 's' || c == 'S') buzzerSweep();
      else if (c == '0') { buzzerStop(); Serial.println("[BUZZER] stop"); }
      else if (c == 'h' || c == 'H' || c == '?') { buzzerHelp(); screenHelp(); imuHelp(); ledHelp(); }
      else if (c == 'g' || c == 'G') { if (imuTestMode) imuTestExit(); else imuTestEnter(); }
      else if (c == 'f' || c == 'F') screenFillTest();
      else if (c == 't' || c == 'T') screenTextTest();
      else if (c == 'c' || c == 'C') screenClear();
      else if (c == 'v' || c == 'V')
      {
        Serial.print("[VBAT] ");
        Serial.print(readVbat(), 3);
        Serial.println(" V  (GPIO3, x3)");
      }
      else
      {
        Serial.print("[CMD] unknown: ");
        Serial.println(c);
        buzzerHelp();
        screenHelp();
      }
    }
    else
    {
      // 多字符命令（VCOM / BL / GAMMA / VRH / LED / LBRI）
      if (line.startsWith("VCOM") || line.startsWith("vcom")) handleVCOMCommand(line);
      else if (line.startsWith("BL") || line.startsWith("bl")) handleBLCommand(line);
      else if (line.startsWith("GAMMA") || line.startsWith("gamma")) handleGammaCommand(line);
      else if (line.startsWith("VRH") || line.startsWith("vrh")) handleVRHCommand(line);
      else if (line.startsWith("LED") || line.startsWith("led")) handleLEDCommand(line);
      else if (line.startsWith("LBRI") || line.startsWith("lbri")) handleLEDBrightCommand(line);
      else
      {
        Serial.print("[CMD] unknown: ");
        Serial.println(line);
        screenHelp();
        ledHelp();
      }
    }
  }
}

void setup()
{
  Serial.begin(115200);
  delay(1000);

  Wire.begin(SDA_PIN, SCL_PIN);
  Wire.setClock(100000);   // 2026-10-24 由 400kHz 降至 100kHz，排查 ACC 读取异常
  delay(100);

  // 电池电压诊断（2026-10-26）：GPIO3 + 20k/10k 分压，未接线时读数≈0 或乱飘
  analogReadResolution(12);
  analogSetPinAttenuation(VBAT_PIN, ADC_11db);
  Serial.println("[VBAT] pin=GPIO3, divider=20k/10k (x3); 未接分压线时读数无意义。输入 v 立即测一次");

  rgb.begin();
  setRgbBrightness(rgbBright);   // 默认亮度 32/255
  setRainbowRGB(0);              // RGB 从色相 0（红）开始循环渐变
  ledHelp();

  // 蜂鸣器测试（2026-10-24 新增）：初始化 LEDC + 上电自检；现有监控流程不变
  buzzerReady = ledcAttach(BUZZER_PIN, 3000, 10);   // GPIO23，3 kHz / 10 位分辨率
  Serial.print("Buzzer init (GPIO23): ");
  Serial.println(buzzerReady ? "OK" : "FAIL");
  buzzerSelfTest();
  buzzerHelp();

  // 屏幕测试（2026-10-25 新增）：初始化 ST7789 + 上电自检
  Serial.print("Screen init (ST7789 240x240): ");
  screenReady = gfx->begin();
  Serial.println(screenReady ? "OK" : "FAIL");
  if (screenReady)
  {
    gfx->fillScreen(BLACK);

    // 背光改为 LEDC PWM（2026-10-25）：可软件调光，低亮度能明显压住黑底发白
    blReady = ledcAttach(TFT_BL, 5000, 10);   // GPIO22，5 kHz / 10 位
    Serial.print("Backlight PWM (GPIO22): ");
    Serial.println(blReady ? "OK" : "FAIL");
    if (!blReady)
    {
      pinMode(TFT_BL, OUTPUT);
      digitalWrite(TFT_BL, HIGH);
    }

    // 上电应用实测默认参数：VCOM 0x39 / VRH 0x0C / 背光 35%
    applyScreenDefaults();
    Serial.println("[SCREEN] defaults applied: VCOM 0x39, VRH 0x0C, BL 35%");

    screenSelfTest();
    screenHelp();
  }

  busCheck();
  scanBus();   // 诊断：确认真实挂载器件及地址

  // BMI160：CHIP_ID 校验 → 软复位 → 加速度/陀螺仪正常模式（带 PMU 轮询确认）
  byte id = readBMI160(0x00);
  Serial.print("BMI160 ID = 0x");
  Serial.println(id, HEX);

  if (id != 0xD1)
  {
    Serial.println("BMI160 not found!");
    while (1);
  }

  writeBMI160(0x7E, 0xB6);   // 软复位（软件 POR：应清除 fatal 等错误标志）
  delay(300);                // 复位未完成期间发出的命令会被芯片丢弃(ERR bit6 drop_cmd)
  // 判定分水岭：复位后 ERR_REG 应归 0；若仍 0x41(bit0 fatal) 说明硬件致命错误，读取不消除需断电 POR
  Serial.print("ERR_REG after softreset = 0x");
  Serial.println(readBMI160(0x02), HEX);
  delay(100);

  // 最后一次软件尝试：显式重写陀螺仪配置寄存器后再唤醒
  // （个别模块/批次需先写配置寄存器才接受电源命令；均写回出厂默认值，避免乱改参数）
  writeBMI160(0x42, 0x28);   // GYR_CONF：出厂默认 ODR/BW
  writeBMI160(0x43, 0x00);   // GYR_RANGE：出厂默认 2000dps
  delay(100);
  Serial.print("GYR_CONF readback=0x");
  Serial.println(readBMI160(0x42), HEX);
  Serial.print("GYR_RANGE readback=0x");
  Serial.println(readBMI160(0x43), HEX);
  Serial.println("(读回与写入一致 => 配置寄存器写入成功)");

  // 逐条发送唤醒命令，命令之间加长间隔：上一条未处理完就发下一条会被芯片丢弃
  writeBMI160(0x7E, 0x11);   // 加速度计正常模式（0x11=ACC_POWER_NORMAL）
  delay(200);
  writeBMI160(0x7E, 0x14);   // 先 gyro suspend（状态切换触发，部分芯片需先 suspend 再 normal）
  delay(100);
  writeBMI160(0x7E, 0x15);   // 陀螺仪正常模式（0x15=GYRO_POWER_NORMAL）
  delay(200);
  delay(500);                // 给陀螺仪充足启动时间

  // 诊断 1：回读 CMD 寄存器（0x7E）：命令执行后自动清零，读回 0x00 属正常现象，
  //   不代表命令被忽略；此值仅作参考（若持续非 0 才异常）
  Serial.print("CMD reg readback = 0x");
  Serial.println(readBMI160(0x7E), HEX);

  // 诊断 2：轮询 PMU_STATUS（0x03）确认加速度计+陀螺仪均进入正常模式
  //   编码(每2位)：00=suspend 01=normal 10=low power
  //   acc=bit[5:4]，gyr=bit[3:2]；acc normal=0x10，gyr normal=0x04，均 normal=0x14
  byte pmu = 0;
  for (int i = 0; i < 15; i++)   // 最多约 300ms
  {
    pmu = readBMI160(0x03);
    Serial.print("PMU poll ");
    Serial.print(i);
    Serial.print(": 0x");
    Serial.println(pmu, HEX);
    if ((pmu & 0x3C) == 0x14) break;   // acc normal + gyr normal
    delay(20);
  }

  // 诊断 3：若陀螺仪仍未唤醒，尝试 fast-startup 命令（0x17）作为备选
  //   （注意：0x14 是 GYRO POWER SUSPEND，会让陀螺仪休眠，绝不能作唤醒用）
  if ((pmu & 0x0C) != 0x04)
  {
    Serial.println("GYRO still suspended, try CMD 0x17 (fast startup)");
    writeBMI160(0x7E, 0x17);
    delay(150);
    pmu = readBMI160(0x03);
    Serial.print("PMU_STATUS after 0x17 = 0x");
    Serial.println(pmu, HEX);
  }

  // 诊断 4：芯片内部错误码 + 数据就绪状态（区分"配置错误"与"硬件失效"的关键）
  //   ERR_REG(0x02) err_code：0=无错 1=acc配置错 2=gyro配置错 5=内部电源错误；bit3=fatal
  //   STATUS(0x1B)  bit5=acc数据就绪 bit6=gyr数据就绪
  byte err = readBMI160(0x02);
  byte stat = readBMI160(0x1B);
  Serial.print("BMI160 ERR_REG(0x02) = 0x");
  Serial.println(err, HEX);
  Serial.print("BMI160 STATUS(0x1B) = 0x");
  Serial.println(stat, HEX);
  Serial.print("  -> acc_drdy=");
  Serial.print((stat >> 5) & 1);
  Serial.print(" gyr_drdy=");
  Serial.println((stat >> 6) & 1);

  Serial.print("BMI160 PMU_STATUS = 0x");
  Serial.println(pmu, HEX);
  Serial.println((pmu & 0x0C) == 0x04 ? "GYRO: normal mode OK" : "GYRO: NOT normal -> 见下方 ERR_REG 解码");

  // ERR_REG(0x02) 解码（参考 Bosch 官方 bmi160 驱动）：
  //   bit6 = drop_cmd（有命令被丢弃）  bit5:1 = 配置错误码  bit0 = fatal（POR 才清除）
  if (err) {
    Serial.print("  ERR decode:  drop_cmd=");
    Serial.print((err >> 6) & 1);
    Serial.print("  error_code=0x");
    Serial.print((err & 0x1E) >> 1, HEX);
    Serial.print("  fatal=");
    Serial.println(err & 0x01);
    if (err & 0x40) Serial.println("  !! drop_cmd=1: 陀螺仪唤醒命令被芯片丢弃(复位未完/上一命令忙)");
    if (err & 0x01) Serial.println("  !! fatal=1: 硬件致命错误(坏NVM等),读取不清除；若软复位后仍置位 => 基本判定模块硬件故障");
  }

  // 诊断：打印 ENS160 PART_ID（0x00 寄存器 2 字节小端，应为 0x0160，与主线 -28 判断一致）
  Wire.beginTransmission(ENS160_ADDR);
  Wire.write(0x00);
  Wire.endTransmission(false);
  Wire.requestFrom(ENS160_ADDR, 2);
  if (Wire.available() >= 2)
  {
    uint8_t pl = Wire.read();
    uint8_t ph = Wire.read();
    uint16_t pid = pl | (ph << 8);
    Serial.print("ENS160 PART_ID = 0x");
    Serial.println(pid, HEX);
    Serial.println(pid == 0x0160 ? "ENS160 chip OK" : "ENS160 WRONG/ABSENT chip!");
  }
  else
  {
    Serial.println("ENS160 PART_ID read FAIL (no ACK)");
  }

  // AHT21 初始化：软复位 + 校准
  Wire.beginTransmission(AHT21_ADDR);
  Wire.write(0xBA);
  Wire.endTransmission();
  delay(100);
  Wire.beginTransmission(AHT21_ADDR);
  Wire.write(0xE1);
  Wire.write(0x08);
  Wire.write(0x00);
  Wire.endTransmission();
  delay(20);

  // ENS160：标准模式
  writeENS160(0x10, 0x02);   // OP_MODE(0x10) = 标准模式
  delay(50);

  Serial.println("--- GYR_X/Y/Z(dps) | Temp(C)/Hum(%) | eCO2/TVOC ---");
}

void loop()
{
  handleScreenCommand();          // 统一串口指令处理（蜂鸣器 + 屏幕 + VCOM + LED）

  if (rgbAuto)
  {
    rgbHue = (rgbHue + 12) % 360;   // 每轮(约1s)递进 12°，约 30s 一圈完整 RGB 彩虹渐变
    setRainbowRGB(rgbHue);
  }

  // 陀螺仪姿态测试模式：暂停常规监控，只做六轴姿态输出 + 整屏方向颜色
  if (imuTestMode)
  {
    imuTestLoop();
    return;
  }

  readGyroRaw();

  int16_t ax = 0, ay = 0, az = 0;
  readAccelRaw(ax, ay, az);

  // 诊断：ENS160 DATA_STATUS(0x20, bit1=NEWDAT 新数据就绪) + OP_MODE 读回（0x10）
  uint8_t stat = readENS160Reg(0x20);
  uint8_t opmode = readENS160Reg(0x10);

  float t = NAN, h = NAN;
  readAHT21(t, h);

  int eco2 = 0, tvoc = 0;
  readENS160(eco2, tvoc);

  Serial.print("ACC raw: ");
  Serial.print(ax);
  Serial.print(" ");
  Serial.print(ay);
  Serial.print(" ");
  Serial.print(az);
  Serial.print("  GYR raw: ");
  Serial.print(rawGX);
  Serial.print(" ");
  Serial.print(rawGY);
  Serial.print(" ");
  Serial.print(rawGZ);
  Serial.print(" (");
  Serial.print(rawGX / GYRO_LSB_PER_DPS, 2);
  Serial.print(" ");
  Serial.print(rawGY / GYRO_LSB_PER_DPS, 2);
  Serial.print(" ");
  Serial.print(rawGZ / GYRO_LSB_PER_DPS, 2);
  Serial.print(" dps) | Air: ");
  Serial.print(t, 1);
  Serial.print("C ");
  Serial.print(h, 1);
  Serial.print("% | ENS STATUS=");
  Serial.print(stat, HEX);
  Serial.print(" NEWDAT=");
  Serial.print((stat >> 1) & 1);

  // ENS160 状态解码：DATA_STATUS bit[7:6] 00=正常 01=预热(initial) 10=预热(warmup) 11=错误
  // 预热中 eCO2 恒为 0 或 400 属正常；预热完成后 STA 归 00 且 NEWDAT=1 才有效
  byte sta = (stat >> 6) & 0x03;
  if (sta == 0)      Serial.print(" [NORMAL]");
  else if (sta == 1) Serial.print(" [PREHEAT]");
  else if (sta == 2) Serial.print(" [WARMUP]");
  else               Serial.print(" [ERROR!]");

  Serial.print(" OPMODE=");
  Serial.print(opmode, HEX);
  Serial.print(" eCO2/TVOC=");
  Serial.print(eco2);
  Serial.print("/");
  Serial.print(tvoc);
  Serial.print(" | VBAT=");
  Serial.print(readVbat(), 2);
  Serial.println("V");

  delay(1000);
}
