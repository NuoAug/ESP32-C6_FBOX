/***************************************************************************
 * 翻转时钟（FZSZ）· FBox 主线
 * ---------------------------------------------------------------
 * 功能
 *   仪表盘：NTP 时钟 + 星期、AHT21 温湿度、ENS160 CO₂、天气（IP 定位 + 天气 API）
 *   番茄钟：专注 30 分钟 / 休息 5 分钟，结束后 "Timed out" + 橙色超时计时
 *   灯效：  WS2812 自动/固定颜色 + 亮度；无源蜂鸣器提醒
 *   控制： BLE 系统配对 / USB CDC 共用 JSON 协议配置 WiFi、番茄钟和灯效
 *
 * 使用
 *   竖立正放        → 仪表盘
 *   左翻（>30°）    → 专注 30 分钟，画面自动转正
 *   右翻（<-30°）   → 休息 5 分钟，画面自动转正
 *   稳定回正 0.2 秒 → 返回仪表盘
 *   屏幕朝上/下平放 → 暂停翻转判定，不会误切换
 *   屏幕稳定朝上 3 秒开放蓝牙，未连接 90 秒关闭；USB 可随时配置。
 *
 * 硬件：ESP32-C6 + ST7789(240x240) + AHT21 + ENS160 + BMI160 + WS2812
 *   I2C SDA=GPIO2 SCL=GPIO1 | SPI MOSI=6 SCK=7 CS=14 DC=15 RST=21 BL=22
 *   蜂鸣器=GPIO23（无源；GPIO12/13 是 USB D±，不可接负载）| 灯 DIN=GPIO8
 *
 * 版本变更记录见 项目AI交接说明.md
 ***************************************************************************/

/* ============================ 库包含 ============================ */
#include <WiFi.h>
#include <Wire.h>
#include <Arduino_GFX_Library.h>
#include <Adafruit_AHTX0.h>
#include <ScioSense_ENS160.h>
#include <Adafruit_NeoPixel.h>
#include <HTTPClient.h>
#include <WiFiClientSecure.h>
#include <Preferences.h>
#include "ControlHooks.h"
#include <ESPmDNS.h>
#include <math.h>

#include "time.h"
#include "esp_task_wdt.h"
#include "esp_system.h"

#include "Orbitron_Bold_40.h"
#include "Orbitron_Bold_20.h"
#include "Orbitron_Bold_16.h"
#include "Orbitron_Bold_10.h"
#include "PomodoroLogic.h"
#include "DisplayRaster.h"

/* ============================ 固件版本水印 ============================ */
// 番茄钟页右下角显示的版本标记：用于确认设备上实际跑的是哪一版固件。
// 调试期保留，稳定后可直接注释掉下面这一行（或删除绘制处）即可隐藏。
#define FW_TAG "IMP52"

/* ============================ 颜色定义 ============================ */
#define BLACK  0x0000
#define WHITE  0xFFFF
#define CYAN   0x07FF
#define GREEN  0x07E0
#define YELLOW 0xFFE0
#define ORANGE 0xFD20
#define RED    0xF800
#define GRAY   0x8410

/* ============================ 天气图标配色（参考集 6 类，RGB565） ============================ */
#define W_SUN    0xE507   // 晴 · 琥珀金  #e0a13c
#define W_CLOUD  0x8CD5   // 云 · 灰蓝    #8a9bae
#define W_RAIN   0x4C39   // 雨 · 蓝      #4a86c8
#define W_STORM  0x8BDB   // 雷 · 紫      #8b7bd8
#define W_SNOW   0x4537   // 雪 · 青蓝    #46a6bd
#define W_NIGHT  0x6B7B   // 夜 · 靛蓝紫  #6a6fd8

/* ============================ 引脚定义 ============================ */
#define TFT_MOSI 6
#define TFT_SCLK 7
#define TFT_CS   14
#define TFT_DC   15
#define TFT_RST  21
#define TFT_BL   22

#define RGB_PIN    8
#define BUZZER_PIN 23   // 2026-10-25 由 12 改为 23（12 是 USB D-，导致枚举失败）
#define SDA_PIN    2   // 2026-10-06 物理接线改为 SCL=GPIO1 / SDA=GPIO2，三传感器（BMI160+一体板）共线
#define SCL_PIN    1

/* ============================ WiFi / NTP ============================ */
const char* ntpServer = "pool.ntp.org";

// New devices are provisioned over authenticated BLE or physical USB; no embedded secrets.
const char* DEFAULT_AMAP_KEY = "";

/* 兜底城市编码：IP 定位全部失败时使用（厦门 350200），保证天气功能仍可用 */
const char* FALLBACK_ADCODE = "350200";

/* 天气更新间隔：30 分钟（省电 + 保护月配额 5000 次/月，约留 4 成余量） */
const unsigned long WEATHER_INTERVAL = 1800000UL;

/* ============================ 驱动 / 传感器对象 ============================ */
Arduino_DataBus *bus = new Arduino_HWSPI(TFT_DC, TFT_CS, TFT_SCLK, TFT_MOSI, -1);
/* h 写 320（不是 240）：控制器 GRAM 是 240×320，240×240 玻璃挂在 GRAM 行 0..239。
 * 旋转 1/3 会把绘制 x 方向映射到 GRAM 行上，画布宽度必须取 320 才够用；写成 240 时
 * 旋转 3 够不到右半边，整页左移 80px（BREAK 贴左边、圆盘左侧被裁）。
 * 旋转 0/2 仍是 240 宽 × 320 高，只用到 y=0..239，画面与原来完全一致。 */
Arduino_ST7789 *gfx = new Arduino_ST7789(bus, TFT_RST, 0, true, 240, 320, 0, 0);
Adafruit_NeoPixel rgb(1, RGB_PIN, NEO_GRB + NEO_KHZ800);

Adafruit_AHTX0 aht;              // 温湿度传感器
ScioSense_ENS160 ens160(0x53);   // 空气质量传感器
int16_t imu[6];                  // [0..2]=加速度(±2g,16384 LSB/g) [3..5]=陀螺仪(±2000dps,16.384 LSB/dps)
float   gyroBias[3] = {0, 0, 0}; // 陀螺仪零偏(dps)：上电静止采样后扣除，滤掉零漂

/* ============================ BMI160 手动 I2C 驱动 ============================
 * 2026-10-05 弃用 DFRobot_BMI160 库：
 *   其全局对象构造函数在 setup() 之前调用 Wire.begin()（无参），会把总线锁定在
 *   ESP32-C6 默认引脚 GPIO23/22；随后 setup() 的 Wire.begin(2,1) 因"总线已初始化"
 *   被核心直接跳过（esp32 core 3.3.x 行为），导致此前所有 I2C 传感器实际失效。
 * 手动驱动仅读写寄存器，不再劫持总线；初始化失败返回 false，由调用方处理。
 */
#define BMI160_ADDR 0x69
#define GYRO_LSB_PER_DPS 16.384f   // ±2000 dps 量程
#define ACC_LSB_PER_G    16384.0f  // ±2g 量程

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
  return Wire.available() ? Wire.read() : 0;
}

/* 一次突发读取陀螺仪(0x0C-0x11) + 加速度(0x12-0x17)：12 字节连续读，
 * 保证同一采样时刻的六轴数据；失败返回 false（保留旧值） */
bool readImuRaw()
{
  Wire.beginTransmission(BMI160_ADDR);
  Wire.write(0x0C);   // GYR_X_LSB，BMI160 突发读地址自增
  Wire.endTransmission(false);
  Wire.requestFrom(BMI160_ADDR, 12);
  if (Wire.available() < 12) return false;

  uint8_t b[12];
  for (int i = 0; i < 12; i++) b[i] = Wire.read();

  imu[3] = (int16_t)((b[1]  << 8) | b[0]);    // GYR_X
  imu[4] = (int16_t)((b[3]  << 8) | b[2]);    // GYR_Y
  imu[5] = (int16_t)((b[5]  << 8) | b[4]);    // GYR_Z
  imu[0] = (int16_t)((b[7]  << 8) | b[6]);    // ACC_X
  imu[1] = (int16_t)((b[9]  << 8) | b[8]);    // ACC_Y
  imu[2] = (int16_t)((b[11] << 8) | b[10]);   // ACC_Z
  return true;
}

/* 初始化 BMI160：CHIP_ID → 软复位 → 写量程/带宽 → 依次唤醒加速度计与陀螺仪 → PMU 轮询确认
 * 流程取自已实机验证的 Test 版：复位后先写配置寄存器，陀螺仪用 suspend→normal 切换唤醒，
 * 若仍停在 suspend 再用 fast startup(0x17) 兜底。 */
bool bmi160Init()
{
  byte id = readBMI160(0x00);
  if (id != 0xD1)
  {
    Serial.printf("[BMI160] CHIP_ID=0x%02X, init FAILED\n", id);
    return false;
  }

  writeBMI160(0x7E, 0xB6);   // 软复位
  delay(300);                // 复位未完成时下发的命令会被芯片丢弃

  writeBMI160(0x40, 0x28);   // ACC_CONF：100 Hz normal
  writeBMI160(0x41, 0x03);   // ACC_RANGE：±2g
  writeBMI160(0x42, 0x28);   // GYR_CONF：100 Hz normal
  writeBMI160(0x43, 0x00);   // GYR_RANGE：±2000 dps
  delay(50);

  writeBMI160(0x7E, 0x11);   // 加速度计 normal
  delay(150);
  writeBMI160(0x7E, 0x14);   // 陀螺仪先 suspend（部分批次需状态切换才接受唤醒）
  delay(80);
  writeBMI160(0x7E, 0x15);   // 陀螺仪 normal
  delay(300);

  // PMU_STATUS(0x03)：bit[5:4]=acc、bit[3:2]=gyr，01=normal；两者 normal 即 0x14
  byte pmu = 0;
  for (int i = 0; i < 15; i++)
  {
    pmu = readBMI160(0x03);
    if ((pmu & 0x3C) == 0x14) break;
    delay(20);
  }
  if ((pmu & 0x0C) != 0x04)   // 陀螺仪仍 suspend：fast startup 兜底
  {
    writeBMI160(0x7E, 0x17);
    delay(150);
    pmu = readBMI160(0x03);
  }

  byte err = readBMI160(0x02);   // ERR_REG：0=无错
  Serial.printf("[BMI160] init PMU=0x%02X ERR=0x%02X -> %s\n",
                pmu, err, ((pmu & 0x3C) == 0x14 && err == 0) ? "OK" : "CHECK");
  return (pmu & 0x3C) == 0x14;
}

/* 陀螺仪零偏校准：上电静止采样 100 次取平均（单位 dps），之后每次读数扣除，
 * 静止时读数≈0，长时间放置也不会因零漂缓慢偏转。
 * 加速度计不做偏移扣除：姿态角必须保留完整重力矢量，扣掉重力会让角度严重失真
 * （旧版按平放采样把 1g 也当成零点扣掉，正是倾斜乱跳/误触发的根因）。 */
void calibrateGyro()
{
  long sx = 0, sy = 0, sz = 0;
  const int N = 100;
  for (int k = 0; k < N; k++)
  {
    if (readImuRaw())
    {
      sx += imu[3];
      sy += imu[4];
      sz += imu[5];
    }
    delay(5);
  }
  gyroBias[0] = (float)sx / N / GYRO_LSB_PER_DPS;
  gyroBias[1] = (float)sy / N / GYRO_LSB_PER_DPS;
  gyroBias[2] = (float)sz / N / GYRO_LSB_PER_DPS;

  // 限幅：明显超过 ±10 dps 说明采样时设备在动，宁可不补偿，也别把真实转动当成零偏
  for (int i = 0; i < 3; i++)
    if (fabsf(gyroBias[i]) > 10.0f) gyroBias[i] = 0;

  Serial.printf("[BMI160] gyro bias: %.2f %.2f %.2f dps (静止采样 %d 次)\n",
                gyroBias[0], gyroBias[1], gyroBias[2], N);
}

/* ============================ 传感器数据 ============================ */
float    temp = 0;
float    hum  = 0;
uint16_t eco2 = 400;

/* 实时倾斜角度（度）：checkTilt() 中更新，供 App 遥测显示 */
float    gPitch = 0;   // 俯仰角（前倾/后倾）
float    gRoll  = 0;   // 横滚角（左右倾斜）

/* ============================ 后台 WiFi 连接 ============================ */
bool wifiEverConnected = false;            // 本次上电是否成功连上过（掉线重连失败时不再永久切热点）
bool mdnsStarted = false;                  // mDNS 只注册一次（重复 MDNS.begin 会失败）

// App 配置的 WiFi 凭据，由后台连接状态机逐组尝试。
String cfgSSID[5], cfgPass[5];             // NVS 中已配置的凭据（connectWiFi 启动时读入）
int    cfgCnt = 0;                         // 配置条数

static int textWidth(const char* s);       // 前向声明：供后续绘制函数使用（定义在下方）

/* ============================ 天气 ============================ */
char wName[16] = "--";
volatile int  wIcon     = -1;
char adcode[8] = "";              // 高德城市编码（adcode）
bool  locOK = false;
volatile time_t lastWeatherOK = 0;   // 上次成功获取天气的时间（epoch，UTC）
volatile bool  weatherStale  = false;   // 最近一次拉取失败（显示旧数据并标注时间）
volatile bool weatherDirty = false;   // 天气任务已更新数据，待 loop 重绘

/* ============================ 时钟缓存（避免重复绘制相同数字） ============================ */
int prevHour = -1;
int prevMin  = -1;
int prevSec  = -1;
// 一块固定 24KB 局部缓冲，时钟/传感器/圆盘共用；只在 loop 所在线程操作。
static uint16_t displayTile[240 * 50];
static char lastHumidityText[16] = "";
static char lastTemperatureText[16] = "";
static char lastCo2Text[24] = "";

/** 将完整局部图像一次传输，屏幕不经历“先清黑再逐字绘制”的空白阶段。 */
void presentTile(fbox::Surface& tile, int x, int y)
{
  controlTile(tile.pixels, tile.width, tile.height, x, y);
  gfx->draw16bitRGBBitmap(x, y, tile.pixels, tile.width, tile.height);
}

/* ============================ 模式与番茄钟状态 ============================ */
bool dashboardMode = true;       // true=仪表盘，false=番茄钟
bool pomoRunning   = false;

int  pomoMinutes = 0;            // 本次番茄钟总时长（分钟）
unsigned long pomoStart = 0;     // 计时起点
unsigned long pomoEndAt = 0;     // 耗尽时刻（用于超时计时）
int  prevOverSec = -1;           // 上次显示的超时秒数
float prevAngle  = 0;            // 上次绘制的进度弧角度
int  pMin = -1;                  // 上次绘制的番茄钟分钟（缓存，避免重复绘制）
int  pSec = -1;                  // 上次绘制的番茄钟秒数

int  alertState = -1;            // 结束提醒状态机：-1 未激活；0~3 相位
unsigned long alertNext = 0;     // 下次相位切换时刻

int  runningDots = 0;            // "Running" 后的动态点
unsigned long lastAnim = 0;

/* ============================ RGB 灯效 ============================ */
unsigned long lastRGB = 0;
int  breathe = 0;
bool breatheDir = true;

/* ============================ 倾斜检测 ============================ */
unsigned long lastTilt = 0;
unsigned long lastTiltRead = 0;  // 上次读取 BMI160 的时刻（节流 I2C，避免 loop 全速轮询）
bool buzzerMuted = false;        // CO2 报警静音（前倾约 90° 静音）
fbox::StableUpright uprightReturn; // 连续有效回正样本满 200ms 才结束本轮
bool bootTiltGuard = true;       // 开机倾斜保护：先放平一次再启用倾斜切换
int  rotOffsetX = 0;             // 绘制 X 偏移：旋转 3 需 +80，其余为 0（见 setRotationFix）

/* ============================ 通用定时 ============================ */
unsigned long lastSensor = 0;

/* ============================ 启动状态 ============================ */
bool sensorReady  = false;        // 传感器预热完成
bool ens160Available = false;     // ENS160 是否在线（未接硬件时为 false）
bool timeSynced   = false;        // 首次 NTP 同步成功
volatile bool weatherFetching = false;
volatile bool weatherTried = false;  // 首次天气获取已尝试（天气任务写入，loop 读取）
bool readyBeeped  = false;        // 就绪蜂鸣已响
unsigned long preheatStart = 0;   // 预热计时起点
const unsigned long PREHEAT_MS = 60000UL;   // ENS160 预热时长

/* ============================ 可配置项（NVS） ============================ */
int focusMinutes = 30;            // 左倾专注时长（分钟）
int breakMinutes = 5;             // 右倾休息时长（分钟）
bool pomoIsFocus = true;          // 当前番茄钟类型

char hostname[32] = "Clock";  // mDNS 主机名（浏览器访问地址）

char amapKey[48] = "";         // 高德 Web 服务 API Key（定位 + 天气）

/* 指示灯配置（NVS "led"）：mode 0=自动（空气质量/番茄钟）1=固定颜色 */
uint8_t ledMode = 0;
uint8_t ledR = 0, ledG = 0, ledB = 0;
uint8_t ledBri = 120;            // 亮度 0-255（与原来 rgb.setBrightness(120) 一致）


/* ============================ 工具函数 ============================ */

/* eCO2(ppm) → 空气质量等级 0~3 */
int co2Level()
{
  if (controlCo2() < 800)  return 0;
  if (controlCo2() < 1200) return 1;
  if (controlCo2() < 1800) return 2;
  return 3;
}

/* RGB565 颜色变暗（各通道降到约 1/4，用于未激活色块） */
uint16_t dimColor(uint16_t c)
{
  uint8_t r = (c >> 11) & 0x1F;
  uint8_t g = (c >> 5)  & 0x3F;
  uint8_t b =  c        & 0x1F;
  return ((uint16_t)(r >> 2) << 11) | ((uint16_t)(g >> 2) << 5) | (uint16_t)(b >> 2);
}

/* 切换屏幕旋转：复用同一个 gfx 对象，只改 MADCTL。
 * 旧实现在这里 delete/new 重建 Arduino_ST7789 并重新 begin()，等于每次翻转都重跑一遍
 * 面板初始化（上百毫秒，表现为翻转延迟高），且重初始化后清屏不彻底，旧界面像素
 * 会跟着旋转留下来形成重影。现在只在需要时切换旋转并清屏。 */
void setRotationFix(uint8_t r)
{
  static uint8_t curRotation = 0xFF;   // 首次调用必定执行
  if (r == curRotation) return;
  gfx->fillScreen(BLACK);              // 先在旧旋转下清屏
  curRotation = r;
  gfx->setRotation(r);
  /* 旋转 3（MY|MV）把绘制 x 方向反向后映射到 GRAM 行：玻璃在 GRAM 行 0..239，
   * 对应的可绘制区间是 x=80..319，所以整页必须右移 80 才落在可见区中心；
   * 旋转 0/1 的 x 映射方向不反向，可见区就是 x=0..239，偏移保持 0。 */
  rotOffsetX = (r == 3) ? 80 : 0;
}

/* 蜂鸣器由独立任务独占 LEDC；屏幕绘制不能延长声音截止时间。
 * 单槽队列只保留最新命令，静音可覆盖旧提示音；任务创建失败时保持静音。
 */
struct BuzzerCommand { int frequency; uint32_t durationMs; };
QueueHandle_t buzzerQueue = nullptr;
void buzzerTask(void*) {
  BuzzerCommand command{};
  TickType_t wait = portMAX_DELAY;
  for (;;) {
    if (xQueueReceive(buzzerQueue, &command, wait) == pdTRUE) {
      ledcWriteTone(BUZZER_PIN, command.frequency);
      wait = command.frequency > 0 ? max(TickType_t(1), pdMS_TO_TICKS(command.durationMs)) : portMAX_DELAY;
    } else {
      ledcWriteTone(BUZZER_PIN, 0);
      wait = portMAX_DELAY;
    }
  }
}
void beep(int freq, int time_ms) {
  if (!buzzerQueue) return;
  BuzzerCommand command{freq, uint32_t(max(1, time_ms))};
  xQueueOverwrite(buzzerQueue, &command);
}
void stopBuzzer() { beep(0, 0); }
void initBuzzer() {
  ledcAttach(BUZZER_PIN, 3000, 10);
  ledcWriteTone(BUZZER_PIN, 0);
  buzzerQueue = xQueueCreate(1, sizeof(BuzzerCommand));
  if (buzzerQueue && xTaskCreate(buzzerTask, "buzzer", 2048, nullptr, 3, nullptr) != pdPASS) {
    vQueueDelete(buzzerQueue); buzzerQueue = nullptr;
  }
}


/* ============================ WiFi / 网络 ============================ */

/* 从 NVS 读取番茄钟左右时长（无记录则用默认值） */
void loadConfig()
{
  Preferences p;
  p.begin("pomo", false);
  focusMinutes = p.getInt("focus", 30);
  breakMinutes = p.getInt("break", 5);
  p.end();

  // mDNS 主机名（无记录则写入默认值）
  Preferences ph;
  ph.begin("sys", false);
  if (!ph.isKey("host"))
    ph.putString("host", "Clock");
  String h = ph.getString("host", "Clock");
  h.toCharArray(hostname, sizeof(hostname));
  // 高德 Web 服务 API Key（无记录则写入默认占位值）
  if (!ph.isKey("amap"))
    ph.putString("amap", DEFAULT_AMAP_KEY);
  String am = ph.getString("amap", DEFAULT_AMAP_KEY);
  am.toCharArray(amapKey, sizeof(amapKey));
  ph.end();

  // 指示灯配置（模式 / 固定颜色 / 亮度）
  Preferences pl;
  pl.begin("led", false);
  ledMode = (uint8_t)pl.getInt("mode", 0);
  ledR = (uint8_t)pl.getInt("r", 0);
  ledG = (uint8_t)pl.getInt("g", 0);
  ledB = (uint8_t)pl.getInt("b", 0);
  ledBri = (uint8_t)pl.getInt("bri", 120);
  pl.end();

  // 载入上次成功的天气缓存：拉取失败时继续显示旧数据并标注更新时间
  Preferences pw;
  pw.begin("weather", false);
  if (pw.isKey("icon"))
  {
    int ic = pw.getInt("icon", -1);
    if (ic >= 0)
    {
      wIcon = ic;
      String n = pw.getString("name", "");
      n.toCharArray(wName, sizeof(wName));
      lastWeatherOK = (time_t)pw.getULong64("time", 0);
    }
  }
  String a = pw.getString("adcode", "");
  a.toCharArray(adcode, sizeof(adcode));
  if (adcode[0] != '\0') locOK = true;   // 已有城市编码，跳过 IP 定位
  pw.end();
}

/* 应用指示灯配置：设置亮度；固定模式则直接刷成指定颜色 */
void applyLedConfig()
{
  rgb.setBrightness(ledBri);
  if (ledMode == 1)
  {
    rgb.setPixelColor(0, ledR, ledG, ledB);
    rgb.show();
  }
}

/** Start networking without a blocking setup screen. */
void connectWiFi() { WiFi.mode(WIFI_STA); WiFi.setHostname(hostname); }

/* WiFi 状态码转可读名称（用于串口日志） */
const char* wifiStatusName(wl_status_t st) {
  switch (st) {
    case WL_IDLE_STATUS: return "IDLE";
    case WL_NO_SSID_AVAIL: return "NO_SSID_AVAIL";
    case WL_SCAN_COMPLETED: return "SCAN_COMPLETED";
    case WL_CONNECTED: return "CONNECTED";
    case WL_CONNECT_FAILED: return "CONNECT_FAILED";
    case WL_DISCONNECTED: return "DISCONNECTED";
    default: return "UNKNOWN";
  }
}

/* 连接成功：注册 mDNS + NTP 校时 */
void onWifiConnected()
{
  wifiEverConnected = true;   // 标记：本次上电已成功入网，后续掉线只重试、不切热点

  if (!mdnsStarted)           // mDNS 重复 begin 会失败，整机只注册一次
  {
    MDNS.begin(hostname);

    mdnsStarted = true;
  }

  Serial.print("WiFi 已连接  IP: ");
  Serial.println(WiFi.localIP());

  // 中国时区东八区，偏移 8 小时
  configTime(8 * 3600, 0, ntpServer);
}

/* 运行中重连：不扫描、不绘屏、不等待；每轮只推进一个连接步骤。
 * 开机仍使用 connectWiFi，运行中轮询已经载入的凭据，不改变当前显示模式。 */
bool wifiConnecting = false;
void pollWifiReconnect()
{
  static bool offline = false;
  static uint32_t offlineSince = 0;
  static uint32_t phaseAt = 0;
  static uint32_t roundEndedAt = 0;
  static bool roundEnded = false;
  static uint8_t phase = 0;  // 0=等待重试，1=断开后的冷却，2=连接中
  static int nextGroup = 0;
  const uint32_t now = millis();

  if (WiFi.status() == WL_CONNECTED)
  {
    wifiConnecting = false;
    if (offline) { onWifiConnected(); weatherDirty = true; }
    offline = false;
    roundEnded = false;
    phase = 0;
    nextGroup = 0;
    return;
  }
  if (!offline)
  {
    offline = true;
    offlineSince = now - (wifiEverConnected ? 0 : 10000UL);
    weatherDirty = true;
    return;
  }
  if (!cfgCnt || now - offlineSince < 10000UL) return;
  if (roundEnded && now - roundEndedAt < 10000UL) return;

  if (phase == 0)
  {
    roundEnded = false;
    while (nextGroup < cfgCnt && cfgSSID[nextGroup].length() == 0) ++nextGroup;
    if (nextGroup >= cfgCnt)
    {
      nextGroup = 0;
      roundEnded = true;
      roundEndedAt = now;
      return;
    }
    WiFi.disconnect();
    phaseAt = now;
    phase = 1;
    return;
  }
  if (phase == 1)
  {
    if (now - phaseAt < 120UL) return;
    Serial.printf("[WiFi] 后台重连第 %d/%d 组\n", nextGroup + 1, cfgCnt);
    WiFi.begin(cfgSSID[nextGroup].c_str(), cfgPass[nextGroup].c_str());
    wifiConnecting = true; weatherDirty = true;
    phaseAt = now;
    phase = 2;
    return;
  }
  const wl_status_t status = WiFi.status();
  if (status == WL_CONNECT_FAILED || status == WL_NO_SSID_AVAIL ||
      now - phaseAt >= 2000UL)
  {
    wifiConnecting = false; weatherDirty = true;
    WiFi.disconnect();
    ++nextGroup;
    phase = 0;
  }
}

static String jsonStr(const String& s, const char* key)
{
  String pat = "\"" + String(key) + "\":\"";
  int i = s.indexOf(pat);
  if (i < 0) return "";
  int j = i + pat.length();
  int k = s.indexOf('"', j);
  if (k < 0) return "";
  return s.substring(j, k);
}

/* 超时 + 有限重试 + 指数退避的 HTTPS GET；成功返回 true 并写入 body。
 * 高德按调用次数计费，失败重试同样扣月配额：重试上限 2 次、退避拉长到 5s/10s，避免网络异常时快速烧光配额。 */
static bool amapGet(const String& url, String& body)
{
  const int MAX_ATTEMPTS = 3;          // 首次 + 最多 2 次重试
  for (int attempt = 0; attempt < MAX_ATTEMPTS; attempt++)
  {
    if (attempt > 0) delay(5000UL << (attempt - 1));   // 5s、10s 退避

    WiFiClientSecure sec;
    sec.setInsecure();          // 跳过证书校验，避免根证书过期/NTP 未同步导致失败
    HTTPClient http;
    http.begin(sec, url);
    http.setTimeout(5000);
    if (http.GET() == 200)
    {
      body = http.getString();
      http.end();
      if (body.length() > 0) return true;
    }
    else
    {
      http.end();
    }
  }
  return false;
}

/* 天气图标类型 */
enum {
  WI_SUN, WI_SUNCLOUD, WI_CLOUD,                   // 晴 / 少云(晴间多云) / 多云
  WI_FOG,                                          // 雾
  WI_DRIZZLE, WI_RAIN_LIGHT, WI_RAIN, WI_RAIN_HEAVY, WI_SHOWER,  // 毛毛雨/小雨/中雨/大雨/阵雨
  WI_FREEZE,                                       // 冻雨（含冻毛毛雨）
  WI_SNOW_LIGHT, WI_SNOW, WI_SNOW_HEAVY,           // 小雪/中雪/大雪
  WI_THUNDER, WI_HAIL                              // 雷暴 / 雷暴冰雹
};

/* 高德天气现象（中文，UTF-8）→ 英文天气名和图标类型（按“最长/最具体优先”匹配） */
void weatherFromText(const String& txt)
{
  if      (txt.indexOf("雷阵雨并伴有冰雹") >= 0) { strcpy(wName, "Hail");    wIcon = WI_HAIL; }
  else if (txt.indexOf("晴间多云") >= 0 || txt.indexOf("少云") >= 0) { strcpy(wName, "Partly"); wIcon = WI_SUNCLOUD; }
  else if (txt.indexOf("雷阵雨") >= 0)   { strcpy(wName, "Storm");   wIcon = WI_THUNDER; }
  else if (txt.indexOf("雨夹雪") >= 0)   { strcpy(wName, "Sleet");   wIcon = WI_FREEZE; }
  else if (txt.indexOf("冻雨") >= 0)     { strcpy(wName, "FzRain");  wIcon = WI_FREEZE; }
  else if (txt.indexOf("特大暴雨") >= 0 || txt.indexOf("大暴雨") >= 0 || txt.indexOf("暴雨") >= 0) { strcpy(wName, "HvRain"); wIcon = WI_RAIN_HEAVY; }
  else if (txt.indexOf("大雨") >= 0)     { strcpy(wName, "HvRain");  wIcon = WI_RAIN_HEAVY; }
  else if (txt.indexOf("中雨") >= 0)     { strcpy(wName, "Rain");    wIcon = WI_RAIN; }
  else if (txt.indexOf("小雨") >= 0)     { strcpy(wName, "LtRain");  wIcon = WI_RAIN_LIGHT; }
  else if (txt.indexOf("阵雨") >= 0)     { strcpy(wName, "Showers"); wIcon = WI_SHOWER; }
  else if (txt.indexOf("暴雪") >= 0 || txt.indexOf("大雪") >= 0) { strcpy(wName, "HvSnow"); wIcon = WI_SNOW_HEAVY; }
  else if (txt.indexOf("中雪") >= 0)     { strcpy(wName, "Snow");    wIcon = WI_SNOW; }
  else if (txt.indexOf("小雪") >= 0)     { strcpy(wName, "LtSnow");  wIcon = WI_SNOW_LIGHT; }
  else if (txt.indexOf("阵雪") >= 0)     { strcpy(wName, "Snow");    wIcon = WI_SNOW; }
  else if (txt.indexOf("沙尘暴") >= 0 || txt.indexOf("扬沙") >= 0 || txt.indexOf("浮尘") >= 0 || txt.indexOf("霾") >= 0) { strcpy(wName, "Haze"); wIcon = WI_FOG; }
  else if (txt.indexOf("雾") >= 0)       { strcpy(wName, "Fog");     wIcon = WI_FOG; }
  else if (txt.indexOf("多云") >= 0)     { strcpy(wName, "Cloudy");  wIcon = WI_CLOUD; }
  else if (txt.indexOf("阴") >= 0)       { strcpy(wName, "Overcast"); wIcon = WI_CLOUD; }
  else if (txt.indexOf("晴") >= 0)       { strcpy(wName, "Sunny");   wIcon = WI_SUN; }
  else                                   { strcpy(wName, "--");      wIcon = -1; }
}

/* 高德 IP 定位：获取城市编码 adcode；成功写入 NVS，失败返回 false */
bool amapLocate()
{
  String url = "https://restapi.amap.com/v3/ip?key=";
  url += amapKey;
  url += "&output=JSON";

  String body;
  if (!amapGet(url, body)) return false;

  if (jsonStr(body, "status") != "1") return false;
  String ad = jsonStr(body, "adcode");
  if (ad.length() == 0) return false;

  ad.toCharArray(adcode, sizeof(adcode));
  locOK = true;   // 定位成功：跳过后续 IP 定位并允许拉取天气

  // 持久化 adcode：下次启动跳过 IP 定位
  Preferences pw;
  pw.begin("weather", false);
  pw.putString("adcode", adcode);
  pw.end();

  return true;
}

/* 联网获取天气：高德 weather(base)；成功写入 NVS 缓存并刷新，失败标注 stale 保留旧数据 */
void fetchWeather()
{
  if (adcode[0] == '\0') { weatherStale = true; return; }

  String url = "https://restapi.amap.com/v3/weather/weatherInfo?key=";
  url += amapKey;
  url += "&city=" + String(adcode);
  url += "&extensions=base&output=JSON";

  String body;
  if (amapGet(url, body) && jsonStr(body, "status") == "1")
  {
    String txt = jsonStr(body, "weather");
    if (txt.length() > 0)
    {
      weatherFromText(txt);
      if (wIcon >= 0)
      {
        // NTP 未完成时 time(NULL) 仍停留在 1970 附近，置 0 避免 stale 标注显示错误时间
        time_t now = time(NULL);
        lastWeatherOK = (now > 1000000000) ? now : 0;

        // 缓存到 NVS：图标、天气名、成功时间（供离线/失败时继续显示）
        Preferences pw;
        pw.begin("weather", false);
        pw.putInt("icon", wIcon);
        pw.putString("name", wName);
        pw.putULong64("time", (uint64_t)lastWeatherOK);
        pw.end();

        weatherStale = false;
        return;
      }
    }
  }

  weatherStale = true;   // 拉取失败：保留上次缓存数据并标注更新时间
}

/* 独立天气任务：联网后拉取定位+天气并每 30 分钟刷新。
 * 放到独立 FreeRTOS 任务里运行，同步 HTTPS 阻塞只发生在本任务，不再冻结 loop，
 * 网络请求不阻塞控制协议；重试退避与月配额保护保留在 amapGet 内。
 * App 保存配置后通过确认重启应用，天气任务期间不修改 API Key。 */
void weatherTask(void* pv)
{
  // 等 WiFi 连上再开始（最多等 20 秒；超时则进入固定间隔循环，稍后自动重试）
  while (WiFi.status() != WL_CONNECTED) vTaskDelay(pdMS_TO_TICKS(500));

  for (;;)
  {
    if (WiFi.status() == WL_CONNECTED)
    {
      // 未配置 API Key：跳过定位/天气请求，天气框直接显示 No Service，避免无效 HTTPS 占用
      if (amapKey[0] == '\0')
      {
        weatherTried = true;
        weatherDirty = true;
      }
      else
      {
        weatherFetching = true; weatherDirty = true;
        // 阶段①：高德 IP 定位；失败用兜底城市编码，保证天气功能仍可用
        if (!locOK)
        {
          if (!amapLocate())
          {
            strcpy(adcode, FALLBACK_ADCODE);
            locOK = true;
          }
        }

        // 阶段②：拉取天气并更新缓存（内部处理成功/失败与 stale 标注）
        if (locOK)
        {
          fetchWeather();
          weatherFetching = false;
          weatherTried = true;
          weatherDirty = true;   // 通知 loop 重绘天气框
        }
      }
    }

    uint32_t waitMs = weatherStale || wIcon < 0 ? 60000UL : WEATHER_INTERVAL;
    for (uint32_t elapsed = 0; elapsed < waitMs; elapsed += 500) {
      vTaskDelay(pdMS_TO_TICKS(500));
      if (WiFi.status() != WL_CONNECTED) {
        while (WiFi.status() != WL_CONNECTED) vTaskDelay(pdMS_TO_TICKS(500));
        break;
      }
    }
  }
}

bool ens160Detected()
{
  Wire.beginTransmission(0x53);
  Wire.write(0x00);
  if (Wire.endTransmission(false) != 0) return false;   // 无 ACK：器件未接
  if (Wire.requestFrom((uint8_t)0x53, (uint8_t)2) != 2) return false;
  uint16_t lo = (uint16_t)Wire.read();
  uint16_t hi = (uint16_t)Wire.read();
  return ((lo | (hi << 8)) == 0x0160);
}

/* 一次读取状态与预测数据；检查 ACK/长度，避免库 measure() 无限等新数据。
 * DEVICE_STATUS(0x20): bit7=运行，bit6=错误，bit3:2=有效性，bit1=新数据。 */
bool readValidEco2(uint16_t& raw)
{
  Wire.beginTransmission(0x53);
  Wire.write(0x20);
  if (Wire.endTransmission(false) != 0) return false;
  if (Wire.requestFrom((uint8_t)0x53, (uint8_t)6) != 6) return false;
  uint8_t data[6];
  for (int i = 0; i < 6; ++i) data[i] = Wire.read();
  const uint8_t status = data[0];
  if (!(status & 0x80) || (status & 0x40) || (status & 0x0C) || !(status & 0x02))
    return false;
  const uint16_t sample = data[4] | ((uint16_t)data[5] << 8);
  if (sample < 400 || sample > 65000) return false;
  raw = sample;
  return true;
}

/* 读取 AHT21：触发测量后状态忙最多等 150ms，读失败或超时返回 false 并保留上次值。
 * 库内 getEvent 的 while(getStatus() & BUSY) 没有超时，状态读失败（0xFF）会永久卡住
 * 主循环——串口日志表现为 loopTask 5s 未喂狗直接 TASK_WDT 复位。 */
bool readAht()
{
  const uint8_t addr = 0x38;
  uint8_t cmd[3] = {0xAC, 0x33, 0x00};
  Wire.beginTransmission(addr);
  Wire.write(cmd, sizeof(cmd));
  if (Wire.endTransmission() != 0) return false;

  bool ready = false;
  for (int i = 0; i < 15; ++i)
  {
    // 与库一致：触发后直接读 1 字节状态，不再写寄存器指针
    if (Wire.requestFrom(addr, (uint8_t)1) != 1) return false;
    if (!(Wire.read() & 0x80)) { ready = true; break; }
    delay(10);
  }
  if (!ready) { Serial.println("[AHT] status busy timeout"); return false; }

  if (Wire.requestFrom(addr, (uint8_t)6) != 6) return false;
  uint8_t d[6];
  for (int i = 0; i < 6; ++i) d[i] = Wire.read();
  uint32_t h = ((uint32_t)d[1] << 12) | ((uint32_t)d[2] << 4) | (d[3] >> 4);
  int32_t t = ((int32_t)(d[3] & 0x0F) << 16) | ((int32_t)d[4] << 8) | d[5];
  hum  = (float)h * 100.0f / 1048576.0f;
  temp = (float)t * 200.0f / 1048576.0f - 50.0f;
  return true;
}

/* 读取温湿度和空气质量 */
void readAir()
{
  readAht();   // 失败/超时保留上次温湿度，不阻塞主循环

  if (sensorReady && ens160Available)  // 预热完成且 ENS160 在线才读取
  {
    ens160.set_envdata(temp, hum);  // 设置补偿温湿度
    uint16_t raw;
    if (readValidEco2(raw))
    {
      // 先验证状态，再做显示范围钳制；有效的高读数不能按魔数误丢弃。
      const int displayed = raw > 5000 ? 5000 : raw;
      eco2 = (eco2 * 2 + displayed) / 3;
    }
  }
}

/* ============================ RGB 灯效 ============================ */

/* 仪表盘模式：根据空气质量等级呼吸/闪烁 */
void updateRGBDashboard()
{
  if (ledMode == 1) return;   // 固定颜色模式：不覆盖 App 设定或预览的颜色

  int level = co2Level();

  // 降到黄色/绿色呼吸：重新启用蜂鸣器
  if (buzzerMuted && level <= 1) buzzerMuted = false;

  // 等级 0/1：绿色/黄色呼吸
  if (level <= 1)
  {
    if (millis() - lastRGB > 20)
    {
      lastRGB = millis();

      if (breatheDir) breathe++;
      else breathe--;

      if (breathe > 120) breatheDir = false;
      if (breathe < 10)  breatheDir = true;

      uint8_t r = 0, g = 0, b = 0;

      if (level == 0) { r = 0; g = breathe; b = 0; }       // 绿色呼吸
      if (level == 1) { r = breathe; g = breathe; b = 0; } // 黄色呼吸

      rgb.setPixelColor(0, r, g, b);
      rgb.show();
    }
  }

  // 等级 2：橙色闪烁
  if (level == 2)
  {
    if (millis() - lastRGB > 150)
    {
      lastRGB = millis();

      static bool s = false;
      s = !s;

      if (s) rgb.setPixelColor(0, 255, 120, 0);
      else rgb.setPixelColor(0, 0, 0, 0);

      rgb.show();
    }
  }

  // 等级 3：红色闪烁 + 蜂鸣（静音时跳过）
  if (level == 3)
  {
    if (millis() - lastRGB > 120)
    {
      lastRGB = millis();

      static bool s = false;
      s = !s;

      if (s) rgb.setPixelColor(0, 255, 0, 0);
      else rgb.setPixelColor(0, 0, 0, 0);

      rgb.show();

      if (!buzzerMuted) beep(3000, 40);
    }
  }
}

/* 番茄钟模式：彩虹旋转 */
void updateRGBPomodoro()
{
  if (ledMode == 1) return;   // 固定颜色模式：不覆盖 App 设定或预览的颜色

  static int hue = 0;

  if (millis() - lastRGB > 40)
  {
    lastRGB = millis();

    uint32_t c = rgb.ColorHSV(hue * 256);
    rgb.setPixelColor(0, c);
    rgb.show();

    hue += 3;
    if (hue > 65535) hue = 0;
  }
}

/* ============================ 时钟 ============================ */

/* 文本像素宽度：Arduino_GFX 无 textWidth()，用 getTextBounds() 求宽度 */
static int textWidth(const char* s)
{
  int16_t x1, y1;
  uint16_t w, h;
  gfx->getTextBounds(s, 0, 0, &x1, &y1, &w, &h);
  return (int)w;
}

/* 时钟主页左侧状态区：4 根阶梯柱表示 WiFi 信号，断线显示叉号。
 * 每秒采样、低通平滑，阈值回落保留 3dB 滞回；番茄钟页不绘制。 */
/** The status strip alone animates while WiFi association is in progress. */
void updateWifiStatus(bool force = false)
{
  static uint32_t last = 0; static float filtered = -100; static int level = 0;
  static bool previousWifi = false;
  if (!dashboardMode || (!force && millis()-last < 150)) return;
  last = millis();
  bool online = WiFi.status() == WL_CONNECTED;
  if (online) {
    filtered = previousWifi ? filtered*.9f + WiFi.RSSI()*.1f : WiFi.RSSI();
    const int thresholds[] = {-80,-70,-60}; if (!previousWifi) level=1;
    while (level<4 && filtered>=thresholds[level-1]) ++level;
    while (level>1 && filtered<thresholds[level-2]-3) --level;
  } else level=0;
  previousWifi=online;
  fbox::Surface tile{displayTile,56,20}; tile.clear();
  if (wifiConnecting && !online) {
    int phase=(millis()/150)%8;
    for(int i=0;i<8;++i) {
      float a=i*0.785398f; int x=14+int(cosf(a)*6), y=9+int(sinf(a)*6);
      for(int dy=0;dy<2;++dy) for(int dx=0;dx<2;++dx) tile.put(x+dx,y+dy,i==phase?WHITE:GRAY);
    }
  } else {
    for(int i=0;i<4;++i) for(int y=16-(4+i*3);y<16;++y)
      for(int x=2+i*5;x<5+i*5;++x) tile.put(x,y,online&&i<level?WHITE:GRAY);
    if(!online) for(int i=0;i<5;++i) {tile.put(24+i,10+i,GRAY);tile.put(28-i,10+i,GRAY);}
  }
  if(controlConnected()) {
    for(int y=2;y<17;++y) tile.put(40,y,WHITE);
    for(int i=0;i<7;++i) {tile.put(36+i,5+i,WHITE);tile.put(36+i,13-i,WHITE);}
    for(int i=0;i<5;++i) {tile.put(40+i,2+i,WHITE);tile.put(40+i,16-i,WHITE);}
  }
  presentTile(tile,8,74); // 10 px lower than IMP49, approximately 1 mm on this panel.
}

/* 在右上角显示英文星期几（右对齐，右边距 10px） */
void drawWeekday(int wday)
{
  static const char* WD[7] = {"Sunday", "Monday", "Tuesday", "Wednesday",
                              "Thursday", "Friday", "Saturday"};
  gfx->setFont(&Orbitron_Bold_16);
  gfx->setTextColor(WHITE);
  int tw = textWidth(WD[wday]);
  gfx->fillRect(104, 62, 136, 30, BLACK);
  gfx->setCursor(230 - tw, 80);
  gfx->print(WD[wday]);
}

/* 时间数字格与冒号位置固定，整块离屏绘制；仅秒值变化时提交一次。 */
void updateClock()
{
  struct tm t;
  if (!getLocalTime(&t, 0)) return; // 未同步不在显示函数内等待 NTP。
  if (!timeSynced) { timeSynced = true; prevHour = prevMin = prevSec = -1; }
  static int prevWday = -1;
  if (t.tm_wday != prevWday) { drawWeekday(t.tm_wday); prevWday = t.tm_wday; }
  if (prevHour == t.tm_hour && prevMin == t.tm_min && prevSec == t.tm_sec) return;
  char text[9];
  snprintf(text, sizeof(text), "%02d:%02d:%02d", t.tm_hour, t.tm_min, t.tm_sec);
  fbox::Surface tile{displayTile, 240, 50};
  tile.clear();
  fbox::timeText(tile, Orbitron_Bold_40, text, 42, CYAN);
  presentTile(tile, 0, 0);
  prevHour = t.tm_hour; prevMin = t.tm_min; prevSec = t.tm_sec;
}

/* ============================ 天气图标与展示 ============================ */

#define WBOX_W 120
#define WBOX_H 65
#define WBOX_Y 95

void wiSun(int cx, int cy, int r)
{
  gfx->fillCircle(cx, cy, r, W_SUN);
  for (int i = 0; i < 8; i++)
  {
    float a = i * 0.7854;
    gfx->drawLine(cx + cos(a) * (r + 2), cy + sin(a) * (r + 2),
                  cx + cos(a) * (r + 6), cy + sin(a) * (r + 6), W_SUN);
  }
}

/* 月牙：用背景黑圆在满月上抠出缺口（夜间晴/少云用，靛蓝紫） */
void wiMoon(int cx, int cy, int r)
{
  gfx->fillCircle(cx, cy, r, W_NIGHT);
  gfx->fillCircle(cx - r / 2, cy - r / 3, r, BLACK);
}

void wiCloud(int x, int y)
{
  gfx->fillCircle(x + 7,  y + 7, 5, W_CLOUD);
  gfx->fillCircle(x + 15, y + 4, 7, W_CLOUD);
  gfx->fillCircle(x + 22, y + 8, 4, W_CLOUD);
  gfx->fillRect(x + 7, y + 6, 16, 6, W_CLOUD);
}

/* 雨滴：n 条斜短线（蓝） */
void wiDrops(int x, int y, int n, int len)
{
  for (int i = 0; i < n; i++)
    gfx->drawLine(x + i * 5, y, x + i * 5 - 2, y + len, W_RAIN);
}

/* 大雨：云下 6 滴交错摆放（蓝） */
void wiHeavyRain(int x, int y)
{
  for (int i = 0; i < 6; i++)
  {
    int dx = 3 + i * 4;
    int oy = (i & 1) ? y + 6 : y;
    gfx->drawLine(x + dx, oy, x + dx - 2, oy + 5, W_RAIN);
  }
}

/* 冻雨：雨滴 + 冻点（青蓝小圆点） */
void wiFreeze(int x, int y)
{
  for (int i = 0; i < 3; i++)
    gfx->drawLine(x + 4 + i * 7, y, x + 2 + i * 7, y + 5, W_RAIN);
  gfx->fillCircle(x + 8,  y + 9, 1, W_SNOW);
  gfx->fillCircle(x + 15, y + 8, 1, W_SNOW);
}

/* 雪点：n 个圆点交错（青蓝） */
void wiSnow(int x, int y, int n)
{
  for (int i = 0; i < n; i++)
    gfx->fillCircle(x + 5 + i * 6, y + (i % 2) * 5, 1, W_SNOW);
}

/* 大雪：5 点两行交错（青蓝） */
void wiSnowHeavy(int x, int y)
{
  int px[5] = {0, 6, 12, 3, 9};
  int py[5] = {0, 5, 0, 10, 10};
  for (int i = 0; i < 5; i++)
    gfx->fillCircle(x + px[i], y + py[i], 1, W_SNOW);
}

void wiBolt(int x, int y)
{
  gfx->fillTriangle(x, y, x - 6, y + 10, x - 2, y + 10, W_STORM);
  gfx->fillTriangle(x - 2, y + 7, x + 4, y + 7, x - 5, y + 17, W_STORM);
}

void drawWeatherIcon(int x, int y)
{
  bool night = false;
  {
    struct tm t;
    if (getLocalTime(&t)) night = (t.tm_hour < 6 || t.tm_hour >= 18);
  }

  switch (controlWeatherIcon())
  {
    case WI_SUN:
      if (night) wiMoon(x + 17, y + 15, 8);
      else       wiSun(x + 17, y + 15, 8);
      break;

    case WI_SUNCLOUD:
      if (night) wiMoon(x + 23, y + 8, 5);
      else       wiSun(x + 23, y + 8, 5);
      wiCloud(x, y + 12);
      break;

    case WI_CLOUD:
      wiCloud(x + 4, y);
      wiCloud(x, y + 9);
      break;

    case WI_FOG:
      wiCloud(x + 2, y);
      gfx->fillRect(x + 3, y + 15, 24, 2, W_CLOUD);
      gfx->fillRect(x + 7, y + 20, 22, 2, W_CLOUD);
      gfx->fillRect(x + 5, y + 25, 20, 2, W_CLOUD);
      break;

    case WI_DRIZZLE:
      wiCloud(x + 2, y);
      wiDrops(x + 6, y + 16, 3, 5);
      break;

    case WI_RAIN_LIGHT:
      wiCloud(x + 2, y);
      wiDrops(x + 8, y + 16, 3, 5);
      break;

    case WI_RAIN:
      wiCloud(x + 2, y);
      wiDrops(x + 5, y + 16, 4, 5);
      break;

    case WI_RAIN_HEAVY:
      wiCloud(x + 2, y);
      wiHeavyRain(x, y + 16);
      break;

    case WI_SHOWER:
      wiCloud(x + 2, y);
      wiDrops(x + 6, y + 16, 3, 5);
      gfx->drawLine(x + 9,  y + 23, x + 7,  y + 27, W_RAIN);
      gfx->drawLine(x + 17, y + 23, x + 15, y + 27, W_RAIN);
      break;

    case WI_FREEZE:
      wiCloud(x + 2, y);
      wiFreeze(x, y + 16);
      break;

    case WI_SNOW_LIGHT:
      wiCloud(x + 2, y);
      wiSnow(x + 8, y + 18, 2);
      break;

    case WI_SNOW:
      wiCloud(x + 2, y);
      wiSnow(x + 5, y + 18, 3);
      break;

    case WI_SNOW_HEAVY:
      wiCloud(x + 2, y);
      wiSnowHeavy(x + 5, y + 18);
      break;

    case WI_THUNDER:
      wiCloud(x + 2, y);
      wiBolt(x + 18, y + 15);
      break;

    case WI_HAIL:
      wiCloud(x + 2, y);
      wiBolt(x + 18, y + 15);
      gfx->fillCircle(x + 6,  y + 23, 2, W_SNOW);
      gfx->fillCircle(x + 10, y + 28, 2, W_SNOW);
      break;
  }
}

/* 在天气框内以 10 号字居中显示状态文字 */
void weatherStatus(const char* s)
{
  gfx->setFont(&Orbitron_Bold_10);
  gfx->setTextColor(GRAY);
  int tw = textWidth(s);
  gfx->setCursor((WBOX_W - tw) / 2, WBOX_Y + (WBOX_H + 8) / 2);
  gfx->print(s);
}

/* 绘制天气区（左上功能框内居中显示图标 + 天气名；拉取失败时标注更新时间） */
void drawWeather()
{
  gfx->fillRect(0, WBOX_Y + 1, WBOX_W, WBOX_H - 1, BLACK);  // 避开 y=WBOX_Y 顶部分隔线

  // 联网未完成 → 联网中；已尝试但无任何有效数据 → 无服务
  if (controlWeatherIcon() < 0) { weatherStatus(cfgCnt && amapKey[0] && (wifiConnecting || weatherFetching || (!weatherTried && WiFi.status() == WL_CONNECTED)) ? "Waiting" : "No data"); return; }

  // 天气名由天气任务写入、本函数读取，先拷贝到局部缓冲，避免跨任务显示窗读被写撕裂
  char name[16];
  strncpy(name, controlWeatherName(), sizeof(name) - 1);
  name[sizeof(name) - 1] = 0;

  gfx->setFont(&Orbitron_Bold_16);

  // 图标与文字作为一组，在功能框内水平/垂直居中
  const int ICON_W = 32;
  const int ICON_H = 32;
  const int GAP    = 6;

  int tw = textWidth(name);
  int x0 = (WBOX_W - (ICON_W + GAP + tw)) / 2;

  drawWeatherIcon(x0, WBOX_Y + (WBOX_H - ICON_H) / 2);

  gfx->setTextColor(WHITE);
  gfx->setCursor(x0 + ICON_W + GAP, WBOX_Y + (WBOX_H + 12) / 2);
  gfx->print(name);

  // 最近一次拉取失败：继续显示旧数据，右下角标注最后更新时间（灰色小字）
  if (weatherStale || WiFi.status() != WL_CONNECTED)
  {
    char tbuf[20];
    if (lastWeatherOK > 0)
    {
      time_t local = lastWeatherOK + 8 * 3600;   // 东八区
      struct tm lt;
      gmtime_r(&local, &lt);
      time_t now = time(nullptr) + 8 * 3600;
      struct tm today; gmtime_r(&now, &today);
      if (today.tm_year == lt.tm_year && today.tm_yday == lt.tm_yday)
        snprintf(tbuf, sizeof(tbuf), "%02d:%02d", lt.tm_hour, lt.tm_min);
      else
        snprintf(tbuf, sizeof(tbuf), "%02d/%02d %02d:%02d", lt.tm_mon+1, lt.tm_mday, lt.tm_hour, lt.tm_min);
    }
    else
    {
      strcpy(tbuf, "--:--");
    }

    gfx->setFont(&Orbitron_Bold_10);
    gfx->setTextColor(GRAY);
    int w = textWidth(tbuf);
    gfx->setCursor(WBOX_W - w - 4, WBOX_Y + WBOX_H - 3);
    gfx->print(tbuf);
  }
}

/* ============================ 仪表盘绘制 ============================ */

/* 绘制 CO2 等级色条：当前等级段高亮，其余段变暗 */
void drawCo2Bar(bool force = false)
{
  static int previousLevel = -1;
  static bool previousAvailable = false;
  const int currentLevel = co2Level();
  if (!force && currentLevel == previousLevel && previousAvailable == ens160Available) return;
  previousLevel = currentLevel;
  previousAvailable = ens160Available;
  const uint16_t bars[4] = { GREEN, YELLOW, ORANGE, RED };
  int level = co2Level();
  for (int i = 0; i < 4; i++)
    gfx->fillRect(i * 60, 220, 60, 12, ((ens160Available || controlDebugActive()) && i == level) ? bars[i] : dimColor(bars[i]));
}

/* 绘制仪表盘静态 UI（边框、标签等） */
void drawStaticUI()
{
  prevHour = prevMin = prevSec = -1;
  lastHumidityText[0] = lastTemperatureText[0] = lastCo2Text[0] = '\0';
  gfx->fillScreen(BLACK);

  // 右上角星期几（英文，右对齐；未联网时留空，联网后由 updateClock 补画）
  struct tm t;
  if (getLocalTime(&t, 0)) drawWeekday(t.tm_wday);
  else { gfx->setFont(&Orbitron_Bold_16); gfx->setTextColor(GRAY); gfx->setCursor(207, 80); gfx->print("--"); }

  // 时间区：未同步显示 Connecting（水平居中）
  if (!timeSynced)
  {
    gfx->setFont(&Orbitron_Bold_20);
    gfx->setTextColor(GRAY);
    int tw = textWidth("--:--:--");
    gfx->setCursor(120 - tw / 2, 42);
    gfx->print("--:--:--");
  }

  gfx->drawLine(0, 95, 240, 95, WHITE);
  gfx->drawLine(0, 160, 240, 160, WHITE);
  gfx->drawLine(120, 95, 120, 210, WHITE);

  gfx->setFont(&Orbitron_Bold_10);
  gfx->setTextColor(WHITE);

  // 各功能框标签水平居中（温度框中心 180，湿度框中心 60，CO2 框中心 180）
  int tw = textWidth("TEMP");
  gfx->setCursor(180 - tw / 2, 115);
  gfx->print("TEMP");

  tw = textWidth("HUMI");
  gfx->setCursor(60 - tw / 2, 175);
  gfx->print("HUMI");

  tw = textWidth("CO2");
  gfx->setCursor(180 - tw / 2, 175);
  gfx->print("CO2");

  drawCo2Bar(true);   // 换页后强制重建色条
  updateWifiStatus(true);
}

/* 各数值有独立布局与缓存，变化时提交完整小块；禁止逐字带背景覆盖。 */
void drawValues()
{
  char value[16];
  if (isfinite(hum)) snprintf(value, sizeof(value), "%.0f%%", hum);
  else snprintf(value, sizeof(value), "--%%");
  if (strcmp(value, lastHumidityText) != 0)
  {
    fbox::Surface tile{displayTile, 118, 38}; tile.clear();
    const GFXfont& font = fbox::bounds(Orbitron_Bold_20, value).width() <= 114
                         ? Orbitron_Bold_20 : Orbitron_Bold_16;
    fbox::centered(tile, font, value, 23, WHITE);
    presentTile(tile, 1, 178);
    snprintf(lastHumidityText, sizeof(lastHumidityText), "%s", value);
  }

  if (isfinite(temp)) snprintf(value, sizeof(value), "%.1f", temp);
  else snprintf(value, sizeof(value), "--.-");
  if (strcmp(value, lastTemperatureText) != 0)
  {
    fbox::Surface tile{displayTile, 118, 38}; tile.clear();
    const GFXfont& font = fbox::bounds(Orbitron_Bold_20, value).width() + 8 +
                         fbox::bounds(Orbitron_Bold_20, "C").width() <= 114
                         ? Orbitron_Bold_20 : Orbitron_Bold_16;
    fbox::temperature(tile, font, value, 21);
    presentTile(tile, 121, 119);
    snprintf(lastTemperatureText, sizeof(lastTemperatureText), "%s", value);
  }

  char co2Text[24];
  if (!sensorReady && !controlDebugActive()) snprintf(co2Text, sizeof(co2Text), "Preheating");
  else if (!ens160Available && !controlDebugActive()) snprintf(co2Text, sizeof(co2Text), "No Sensor");
  else snprintf(co2Text, sizeof(co2Text), "%u ppm", (unsigned)controlCo2());
  if (strcmp(co2Text, lastCo2Text) != 0)
  {
    fbox::Surface tile{displayTile, 118, 38}; tile.clear();
    if ((!sensorReady || !ens160Available) && !controlDebugActive())
      fbox::centered(tile, Orbitron_Bold_10, co2Text, 23, GRAY);
    else
    {
      snprintf(value, sizeof(value), "%u", (unsigned)controlCo2());
      fbox::valueUnit(tile, Orbitron_Bold_16, value, Orbitron_Bold_10, "ppm", 5, 23, WHITE);
    }
    presentTile(tile, 121, 178);
    snprintf(lastCo2Text, sizeof(lastCo2Text), "%s", co2Text);
  }
  drawCo2Bar();
}

/* ============================ 番茄钟 ============================ */

/* 重建独立的环形区域；后续只提交新进度附近 8x8 脏块，保留中心文字。 */
void drawDial(float progress, float previous = -1.0f)
{
  // Initial page: five contiguous transfers instead of hundreds of tiny SPI windows.
  if (previous < 0) {
    const uint32_t started = micros();
    for (int y=0; y<240; y+=48) {
      fbox::Surface strip{displayTile,240,48};
      fbox::dialRegion(strip,0,y,progress);
      presentTile(strip,rotOffsetX,y);
    }
    Serial.printf("[display] dial full %lu us\n", (unsigned long)(micros()-started));
    return;
  }
  fbox::Surface tile{displayTile, 8, 8};
  for (int y = 8; y < 232; y += 8)
    for (int x = 8; x < 232; x += 8)
      if (fbox::dialTileDirty(x, y, previous, progress))
      {
        fbox::dialRegion(tile, x, y, progress);
        presentTile(tile, x + rotOffsetX, y);
      }
}

/* 绘制番茄钟 UI（圆盘、刻度、标签） */
void drawTopLabel(const char* s, uint16_t color);   // 前向声明（定义在本函数之后）

void drawPomodoroUI()
{
  // The five strips cover the visible window, so a separate black frame is unnecessary.
  drawDial(0.0f);

  // 顶部标签：30 分钟为 FOCUS，5 分钟为 BREAK（按实测宽度居中，见 drawTopLabel）
  drawTopLabel(pomoIsFocus ? "FOCUS" : "BREAK", WHITE);

  // 版本水印（调试期用，稳定后可删除本段）：右下角 10pt 灰字
  gfx->setFont(&Orbitron_Bold_10);
  gfx->setTextColor(GRAY);
  int vw = textWidth(FW_TAG);
  gfx->setCursor(rotOffsetX + 240 - vw - 14, 232);
  gfx->print(FW_TAG);
}

/* 标签块先恢复该区域的圆盘背景，再覆盖文字，避免擦掉附近刻度。 */
void drawTopLabel(const char* value, uint16_t color)
{
  fbox::Surface tile{displayTile, 180, 30};
  fbox::dialRegion(tile, 30, 40, prevAngle / fbox::kTau);
  const GFXfont& font = fbox::bounds(Orbitron_Bold_16, value).width() <= 170
                       ? Orbitron_Bold_16 : Orbitron_Bold_10;
  fbox::centered(tile, font, value, 20, color);
  presentTile(tile, 30 + rotOffsetX, 40);
}

/* 启动番茄钟：设置旋转/偏移、时长、类型并绘制 UI */
void startPomodoro(int minutes, uint8_t rot, bool isFocus)
{
  setRotationFix(rot);

  pomoMinutes    = minutes;
  pomoIsFocus    = isFocus;
  dashboardMode  = false;
  pomoRunning    = true;

  pomoStart    = millis();
  uprightReturn.reset();
  prevAngle    = 0;
  pomoEndAt    = 0;            // 复位超时计时
  prevOverSec  = -1;
  pMin = pSec  = -1;           // 复位 MM:SS 缓存，避免沿用上一次番茄钟的残影
  runningDots  = 0;            // 复位 "Running" 动画点

  beep(3000, 50);              // 开始计时：短滴一声

  drawPomodoroUI();
  lastTilt = millis();
}

/* 动态状态行同样离屏绘制。整个小块包含背景，清理旧点数不闪黑。 */
void drawPomoStatus(const char* value, const GFXfont& font, uint16_t color)
{
  fbox::Surface tile{displayTile, 120, 26};
  fbox::dialRegion(tile, 60, 166, prevAngle / fbox::kTau);
  fbox::centered(tile, font, value, 19, color);
  presentTile(tile, 60 + rotOffsetX, 166);
}

/* 结束后的超时计时：在 Running 位置显示橙色 MM:SS */
void drawOvertime()
{
  unsigned long ot = (millis() - pomoEndAt) / 1000UL;
  if ((int)ot == prevOverSec) return;
  prevOverSec = (int)ot;

  int m = ot / 60;
  int s = ot % 60;
  char buf[12];
  sprintf(buf, "%02d:%02d", m, s);

  const GFXfont& font = fbox::bounds(Orbitron_Bold_16, buf).width() <= 116
                       ? Orbitron_Bold_16 : Orbitron_Bold_10;
  drawPomoStatus(buf, font, ORANGE);
}

/* 结束提醒：滴-滴 等 滴-滴 循环 + 橙色同节奏闪烁（非阻塞） */
void pomoEndAlert()
{
  const unsigned long BEEP_ON = 80;    // 单次"滴"时长
  const unsigned long GAP     = 120;   // 滴-滴 两声间隔
  const unsigned long BEAT    = 600;   // "等"的停顿

  if (alertState < 0)  // 首次进入：初始化
  {
    alertState = 0;
    alertNext  = millis();

    // 顶部显示 "Timed out"（橙色，超宽自动降字号并按安全区居中）
    drawTopLabel("Timed out", ORANGE);

    // 记录耗尽时刻，用于超时计时
    pomoEndAt = pomoStart + (unsigned long)pomoMinutes * 60000UL;
  }

  drawOvertime();                    // 刷新超时计时

  if ((int32_t)(millis() - alertNext) < 0) return;  // 未到切换时刻，维持现状

  switch (alertState)
  {
    case 0:  // 滴1 开（蜂鸣 + 橙灯亮）
      beep(3000, BEEP_ON);
      rgb.setPixelColor(0, 255, 120, 0);
      rgb.show();
      alertNext = millis() + BEEP_ON;
      alertState = 1;
      break;

    case 1:  // 滴1 关
      stopBuzzer();
      rgb.setPixelColor(0, 0, 0, 0);
      rgb.show();
      alertNext = millis() + GAP;
      alertState = 2;
      break;

    case 2:  // 滴2 开
      beep(3000, BEEP_ON);
      rgb.setPixelColor(0, 255, 120, 0);
      rgb.show();
      alertNext = millis() + BEEP_ON;
      alertState = 3;
      break;

    default:  // 滴2 关（"等"）
      stopBuzzer();
      rgb.setPixelColor(0, 0, 0, 0);
      rgb.show();
      alertNext = millis() + BEAT;
      alertState = 0;
      break;
  }
}

/* 更新番茄钟显示（进度、剩余时间、动画） */
void updatePomodoro()
{
  const uint32_t now = millis();
  const int remain = fbox::remainingSeconds(now, pomoStart, pomoMinutes);
  const int minutes = remain / 60;
  const int seconds = remain % 60;

  // 计时到零的这一轮先补齐进度和 00:00，再启动提醒；不等待下一秒。
  const float progress = 1.0f - (float)remain / (pomoMinutes * 60);
  const float angle = progress * 6.28318f;
  if (angle > prevAngle)
  {
    drawDial(progress, prevAngle / fbox::kTau);
    prevAngle = angle;
  }

  if (minutes != pMin || seconds != pSec)
  {
    char value[12];
    snprintf(value, sizeof(value), "%02d:%02d", minutes, seconds);
    fbox::Surface tile{displayTile, 192, 48};
    // 恢复整个局部背景，不能用黑矩形抹去旁边的刻度或进度环。
    fbox::dialRegion(tile, 24, 100, progress);
    fbox::timeText(tile, Orbitron_Bold_40, value, 40, WHITE);
    presentTile(tile, 24 + rotOffsetX, 100);
    pMin = minutes;
    pSec = seconds;
  }

  if (remain == 0)
  {
    pomoEndAlert();
    return;
  }
  updateRGBPomodoro();

  // 每 500ms 更新一次 "Running" 后的点数动画（整体水平居中）
  if (millis() - lastAnim > 500)
  {
    lastAnim = millis();

    char runBuf[12];
    strcpy(runBuf, "Running");
    for (int i = 0; i < runningDots; i++) runBuf[7 + i] = '.';
    runBuf[7 + runningDots] = 0;

    drawPomoStatus(runBuf, Orbitron_Bold_10, WHITE);

    runningDots++;
    if (runningDots > 3) runningDots = 0;
  }
}

/* ============================ 倾斜检测（陀螺仪 + 加速度计互补滤波） ============================ */

/* 安装轴向（2026-10-26 Test 版 g 键实测，误差 ±1°）：
 *   BMI160 +X = 屏幕法线（指向屏内），+Y = 设备上，+Z = 设备右。
 *   正放 ACC(0.09,-1.01,0.04)g；左翻 ACC(-0.06,0.04,+1.01)g；右翻 ACC(-0.03,-0.10,-0.98)g；
 *   屏幕朝上 ACC(+0.96,-0.05,+0.08)g；屏幕朝下 ACC(-1.0,+0.05,+0.12)g。
 * 所以左右翻转是重力在 Y-Z 平面内转动：roll = atan2(az, -ay)，正位 0°、左翻 +90°、右翻 -90°；
 * 前后翻转（屏幕朝上/下）是 atan2(ax, -ay)；左右翻转的角速度对应陀螺仪 X 轴(gx)。
 * 产品约定：左翻=专注（屏幕转 1）、右翻=休息（屏幕转 3）。
 * 旧版 roll=atan2(ax,ay) 测的其实是前后翻转轴，这是"右翻不识别、左翻方向错"的根因。 */
#define TILT_ON   30.0   // 触发番茄钟的倾角阈值（度）
#define TILT_OFF  15.0   // 回正判定（度）

/* 检测倾斜以切换模式 */
void checkTilt()
{
  unsigned long now = millis();
  if (now - lastTiltRead < 10) return;   // 100 Hz 采样：缩短反应延迟
  float dt = (now - lastTiltRead) / 1000.0f;
  lastTiltRead = now;
  if (dt > 0.05f) dt = 0.01f;            // 绘制/网络阻塞造成长间隔时钳位，避免单帧跳变

  if (!readImuRaw())
  {
    controlImu(false, 0);
    uprightReturn.reset(); // 不能把读取失败期间累计为“稳定回正”。
    return;
  }

  // 原始轴向，不做整体取反：正位 ay≈-1g
  controlImu(true, dt);
  float ax = imu[0];
  float ay = imu[1];
  float az = imu[2];

  // 绕屏幕法线的角速度（BMI160 X 轴，dps）：扣零偏 + 静止死区，滤掉底噪
  float gx = imu[3] / GYRO_LSB_PER_DPS - gyroBias[0];
  if (fabsf(gx) < 0.6f) gx = 0;

  // 姿态角（不扣零点：姿态角依赖重力矢量本身）
  float rollAcc  = atan2f(az, -ay) * 57.2958f;   // 左右：正位 0°，左翻 +90°，右翻 -90°
  float pitchAcc = atan2f(ax, -ay) * 57.2958f;   // 前后：正位 0°，屏幕朝上 +90°，朝下 -90°

  // 屏幕朝上/下平放时 ay、az 都接近 0，左右角无意义：暂停翻转判定与陀螺仪积分
  bool lyingFlat = fabsf(ax) > 0.70f * ACC_LSB_PER_G;

  // 加速度一阶低通，压掉高频抖动
  static float rollAccF = 0, pitchAccF = 0;
  rollAccF  = rollAccF  * 0.5f + rollAcc  * 0.5f;
  pitchAccF = pitchAccF * 0.5f + pitchAcc * 0.5f;

  // 机体加速时（|a| 明显偏离 1g）暂停加速度修正，只信陀螺仪，防止甩动误判
  float aNorm = sqrtf(ax * ax + ay * ay + az * az) / ACC_LSB_PER_G;

  // 互补滤波：陀螺仪 gx 积分跟快速翻转，加速度计每帧 10% 拉回绝对角度（约 0.1s 时间常数）
  static float rollF = 0;
  static bool  rollInited = false;
  if (!rollInited) { rollF = rollAccF; rollInited = true; }   // 首帧直接取加速度角，避免从上电 0° 缓慢爬升
  if (!lyingFlat)
  {
    rollF += gx * dt;
    if (fabsf(aNorm - 1.0f) < 0.25f)
    {
      float err = rollAccF - rollF;
      while (err >  180.0f) err -= 360.0f;   // 角度回绕，避免 ±180 处暴跳
      while (err < -180.0f) err += 360.0f;
      rollF += err * 0.10f;
    }
  }
  if (rollF >  180.0f) rollF -= 360.0f;
  if (rollF < -180.0f) rollF += 360.0f;

  gRoll  = rollF;      // App 遥测：融合后的横滚角（左右翻）
  gPitch = pitchAccF;  // App 遥测：滤波后的俯仰角（前后翻）

  // 真正平放（屏幕朝上/下）→ 静音 CO2 报警蜂鸣（红灯仍闪烁）
  // 左右翻时 ax、ay 都接近 0，pitch 是无意义值，必须配合 lyingFlat 判断，否则左翻会误静音
  if (!buzzerMuted && lyingFlat && fabsf(pitchAccF) > 75.0f)
  {
    buzzerMuted = true;
    stopBuzzer();
  }

  // 单独计算有效回正：平放或甩动不结束倒计时，朝上配置时计时继续。
  const bool upright = !lyingFlat && fabsf(rollF) < TILT_OFF &&
                       fabsf(pitchAccF) < TILT_OFF && fabsf(aNorm - 1.0f) < 0.25f;
  const bool returnReady = uprightReturn.update(now, !dashboardMode && upright);

  if (controlDebugActive()) return;

  // 开机保护：先回到竖立正位（非平放且接近 0°）再启用倾斜切换，避免开机手持/斜放误入倒计时
  if (bootTiltGuard)
  {
    if (!lyingFlat && fabsf(rollF) < TILT_OFF) bootTiltGuard = false;
    return;
  }

  if (millis() - lastTilt < 400) return;  // 防抖：800ms→400ms，翻转后更快响应

  // 仪表盘模式：左翻（roll 正）启动专注（FOCUS，屏幕转 1）、右翻（roll 负）启动休息（BREAK，屏幕转 3）
  // 旋转值按 -33 实机验证结果配；平放（屏幕朝上/下）期间不做翻转判定
  if (dashboardMode && !lyingFlat)
  {
    if (rollF >  TILT_ON) startPomodoro(focusMinutes, 1, true);
    if (rollF < -TILT_ON) startPomodoro(breakMinutes, 3, false);
  }

  // 连续稳定回正 200ms 才返回仪表盘；中途平放、晃动或采样中断会重新计时。
  if (!dashboardMode && returnReady)
  {
    setRotationFix(0);
    gfx->fillScreen(BLACK);

    dashboardMode = true;
    pomoRunning   = false;
    uprightReturn.reset();

    drawStaticUI();
    drawWeather();
    readAir();
    drawValues();

    // 复位结束提醒（停蜂鸣、灭灯；固定颜色模式则恢复设定色）
    alertState = -1;
    stopBuzzer();
    if (ledMode == 0)
    {
      rgb.setPixelColor(0, 0, 0, 0);
      rgb.show();
    }
    else
    {
      applyLedConfig();
    }

    // 重置时钟缓存，确保时间立即刷新
    prevHour = -1;
    prevMin  = -1;
    prevSec  = -1;

    lastTilt = millis();
  }
}

/* 检测启动就绪：传感器预热完成、时间同步、天气已尝试，全部就绪蜂鸣一次 */
void checkReady()
{
  if (!sensorReady && millis() - preheatStart >= PREHEAT_MS)
  {
    sensorReady = true;
    readAir();
    if (dashboardMode) drawValues();
  }

  if (sensorReady && timeSynced && weatherTried && !readyBeeped)
  {
    readyBeeped = true;
    beep(3000, 50);
  }
}

/* ============================ 初始化 ============================ */

/* 屏幕黑位参数（同步 Test 版 2026-10-25 实测值）：
 * 背光 PWM 5 kHz/10 位 降到 35%、VRH 0x0C、VCOM 0x39。
 * 面板本身的漏光无法消除，软件只能整体压暗来让黑色看起来更黑。 */
bool blReady = false;

void setBacklight(uint8_t percent)
{
  if (percent > 100) percent = 100;
  if (!blReady) return;
  ledcWrite(TFT_BL, (uint32_t)percent * 1023 / 100);
}

void applyScreenDefaults()
{
  setBacklight(35);
  bus->beginWrite();
  bus->writeC8D8(0xC2, 0x01);   // 使能 VRH 调节
  bus->writeC8D8(0xC3, 0x0C);   // VRH：低于默认 0x12，压暗整屏加深黑位
  bus->writeC8D8(0xC5, 0x39);   // VCOM：已到寄存器可用上限，黑位最深
  bus->endWrite();
  gfx->fillScreen(BLACK);
  Serial.println("[SCREEN] defaults: VCOM 0x39, VRH 0x0C, BL 35%");
}

// All implementation above is available to the control dispatcher.
#include "ControlPlane.h"

void setup()
{
  Serial.begin(115200);

  // 开机打印复位原因：区分「WiFi 真掉线」与「设备复位」——WDT/欠压/brownout 都表现为"莫名断网"
  {
    const char* rrName = "UNKNOWN";
    switch (esp_reset_reason())
    {
      case ESP_RST_POWERON:   rrName = "POWERON";                     break;
      case ESP_RST_SW:        rrName = "SOFTWARE(ESP.restart)";       break;
      case ESP_RST_PANIC:     rrName = "PANIC(崩溃)";                  break;
      case ESP_RST_INT_WDT:   rrName = "INT_WDT";                     break;
      case ESP_RST_TASK_WDT:  rrName = "TASK_WDT(看门狗)";             break;
      case ESP_RST_WDT:       rrName = "WDT";                         break;
      case ESP_RST_BROWNOUT:  rrName = "BROWNOUT(欠压，电池供电不足)";  break;
      case ESP_RST_DEEPSLEEP: rrName = "DEEPSLEEP";                   break;
      default: break;
    }
    Serial.printf("[BOOT] reset reason: %s\n", rrName);
  }

  blReady = ledcAttach(TFT_BL, 5000, 10);   // 背光 PWM：5 kHz / 10 位
  Serial.print("[SCREEN] backlight PWM: ");
  Serial.println(blReady ? "OK" : "FAIL");
  if (!blReady)                             // 兜底：LEDC 不可用时全亮
  {
    pinMode(TFT_BL, OUTPUT);
    digitalWrite(TFT_BL, HIGH);
  }

  Wire.begin(SDA_PIN, SCL_PIN);

  gfx->begin();
  setRotationFix(0);
  gfx->fillScreen(BLACK);          // 初始化后立即清屏，避免开机花屏
  applyScreenDefaults();           // 同步 Test 版黑位参数（背光 35% / VRH / VCOM）

  rgb.begin();
  rgb.show();

  initBuzzer();   // 独立任务处理提示音截止，不依赖 loop 刷新

  aht.begin();

  ens160Available = ens160Detected();
  if (ens160Available)
  {
    ens160.begin();
    ens160.setMode(ENS160_OPMODE_STD);
  }
  preheatStart = millis();     // 记录预热起点

  bmi160Init();                 // 完整初始化加速度计 + 陀螺仪（含 PMU 确认）
  calibrateGyro();              // 陀螺仪零偏校准（设备须静止，约 0.5s）

  loadConfig();                // 读取番茄钟时长等配置
  controlInit();
  applyLedConfig();            // 应用指示灯模式/颜色/亮度

  connectWiFi();               // 联网 + NTP

  xTaskCreate(weatherTask, "weather", 16384, NULL, 1, NULL);
  drawStaticUI(); readAir(); drawValues(); drawWeather();

  // 看门狗：loop 卡死时自动复位恢复（60s 无喂狗触发）。
  // Arduino 核心启动时已按 sdkconfig 默认 5s 初始化 TWDT，再次 init 只会返回
  // "TWDT already initialized" 并保持 5s；必须用 reconfigure 覆盖超时。
  esp_task_wdt_config_t wdtCfg = {
    .timeout_ms = 60000,
    .idle_core_mask = 0,
    .trigger_panic = true,
  };
  esp_err_t wdtErr = esp_task_wdt_reconfigure(&wdtCfg);
  esp_err_t addErr = esp_task_wdt_add(NULL);      // 监控当前 loop 任务
  Serial.printf("[WDT] reconfigure=%s add=%s\n", esp_err_to_name(wdtErr), esp_err_to_name(addErr));
}

/* ============================ 主循环 ============================ */

void loop()
{
  esp_task_wdt_reset();   // 喂狗


  pollWifiReconnect();
  controlPoll();

  checkTilt();

  // 检测就绪状态（预热完成 → 显示值；全部就绪 → 蜂鸣）
  checkReady();

  // 每 5 秒刷新一次传感器数据（温湿度立即读取，CO2 预热完成后读取）
  if (millis() - lastSensor > 5000)
  {
    lastSensor = millis();
    readAir();
    if (dashboardMode) drawValues();
  }


  // 番茄钟模式
  if (pomoRunning)
  {
    updatePomodoro();
    controlOverlay();
    delay(2);
    return;
  }

  // 仪表盘模式
  updateClock();
  updateWifiStatus();

  // 天气在独立任务中更新；数据就绪时重绘天气框（不阻塞控制协议）
  if (weatherDirty)
  {
    weatherDirty = false;
    drawWeather();
  }

  updateRGBDashboard();
  controlOverlay();

  delay(10);   // 仪表盘模式轻量节流：降低 CPU 空转/功耗，不影响秒级刷新与控制协议
}
