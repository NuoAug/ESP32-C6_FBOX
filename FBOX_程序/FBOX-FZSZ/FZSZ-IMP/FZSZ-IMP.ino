/***************************************************************************
 * 翻转时钟（FZSZ）· FBox 主线
 * ---------------------------------------------------------------
 * 功能
 *   仪表盘：NTP 时钟 + 星期、AHT21 温湿度、ENS160 CO₂、天气（IP 定位 + 天气 API）
 *   番茄钟：专注 30 分钟 / 休息 5 分钟，结束后 "Timed out" + 橙色超时计时
 *   灯效：  WS2812 自动/固定颜色 + 亮度；无源蜂鸣器提醒
 *   Web：   配置页可改 WiFi、番茄钟时长、灯效、设备名（存 NVS，重启生效）
 *
 * 使用
 *   竖立正放        → 仪表盘
 *   左翻（>30°）    → 专注 30 分钟，画面自动转正
 *   右翻（<-30°）   → 休息 5 分钟，画面自动转正
 *   稳定回正 0.5 秒 → 返回仪表盘
 *   屏幕朝上/下平放 → 暂停翻转判定，不会误切换
 *   网页：浏览器打开 http://Clock.local/ 或设备 IP（Basic 认证 admin/配置密钥）；
 *         连不上 WiFi 时开热点 FlipClock-Setup，连上后访问 http://192.168.4.1/ 重新配网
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
#include <WebServer.h>
#include <ESPmDNS.h>
#include <math.h>
#include <mbedtls/base64.h>
#include "time.h"
#include "esp_task_wdt.h"
#include "esp_system.h"

#include "Orbitron_Bold_40.h"
#include "Orbitron_Bold_20.h"
#include "Orbitron_Bold_16.h"
#include "Orbitron_Bold_10.h"
#include "PomodoroLogic.h"

/* ============================ 固件版本水印 ============================ */
// 番茄钟页右下角显示的版本标记：用于确认设备上实际跑的是哪一版固件。
// 调试期保留，稳定后可直接注释掉下面这一行（或删除绘制处）即可隐藏。
#define FW_TAG "IMP48"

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

/* 默认 WiFi 凭据：首次烧录时写入 NVS，之后掉电不丢；可在此增删组 */
const char* DEFAULT_SSIDS[] = { "諾", "D207", "WDF😨" };
const char* DEFAULT_PASSWORDS[] = { "Nuo_Aug0814", "Qwe123456", "KSKBLZDJD" };
const int   DEFAULT_WIFI_COUNT  = 3;

/* 高德 Web 服务 API Key：首次烧录写入 NVS，之后掉电不丢；可在 Web 配置页修改 */
const char* DEFAULT_AMAP_KEY = "dda6715e5283a1be0534b2a66ca703a8";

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

/* 实时倾斜角度（度）：checkTilt() 中更新，供 Web 配置页右上角加速度/倾斜角度显示 */
float    gPitch = 0;   // 俯仰角（前倾/后倾）
float    gRoll  = 0;   // 横滚角（左右倾斜）

/* ============================ 配置热点兜底 ============================ */
const char* AP_SSID = "FlipClock-Setup";  // 连不上 WiFi 时的临时配置热点名
bool apMode = false;                       // 是否处于配置热点模式
unsigned long lastWifiReconnect = 0;       // 断线重连节流时间戳（距上次重连至少 10s）
bool wifiEverConnected = false;            // 本次上电是否成功连上过（掉线重连失败时不再永久切热点）
bool mdnsStarted = false;                  // mDNS 只注册一次（重复 MDNS.begin 会失败）

// WiFi 阻塞式连接 + 扫描前置（可见组优先，信号降序）
String cfgSSID[5], cfgPass[5];             // NVS 中已配置的凭据（connectWiFi 启动时读入）
int    cfgCnt = 0;                         // 配置条数
int    visibleIdx[5];                      // 扫描前置：当前可见的配置组下标（按信号降序）
int    visibleRssi[5];                     // 与 visibleIdx 对应的信号强度

static int textWidth(const char* s);       // 前向声明：供 drawWifiCard 提前使用（定义在下方）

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
fbox::StableUpright uprightReturn; // 连续有效回正样本满 500ms 才结束本轮
bool bootTiltGuard = true;       // 开机倾斜保护：先放平一次再启用倾斜切换
int  rotOffsetX = 0;             // 绘制 X 偏移：旋转 3 需 +80，其余为 0（见 setRotationFix）

/* ============================ 通用定时 ============================ */
unsigned long lastSensor = 0;

/* ============================ 启动状态 ============================ */
bool sensorReady  = false;        // 传感器预热完成
bool ens160Available = false;     // ENS160 是否在线（未接硬件时为 false）
bool timeSynced   = false;        // 首次 NTP 同步成功
volatile bool weatherTried = false;  // 首次天气获取已尝试（天气任务写入，loop 读取）
bool readyBeeped  = false;        // 就绪蜂鸣已响
unsigned long preheatStart = 0;   // 预热计时起点
const unsigned long PREHEAT_MS = 60000UL;   // ENS160 预热时长

/* ============================ 可配置项（NVS） ============================ */
int focusMinutes = 30;            // 左倾专注时长（分钟）
int breakMinutes = 5;             // 右倾休息时长（分钟）
bool pomoIsFocus = true;          // 当前番茄钟类型

char hostname[32] = "Clock";  // mDNS 主机名（浏览器访问地址）
char accessKey[24] = "123456"; // Web 配置页访问口令（Basic Auth，用户名 admin）
char amapKey[48] = "";         // 高德 Web 服务 API Key（定位 + 天气）

/* 指示灯配置（NVS "led"）：mode 0=自动（空气质量/番茄钟）1=固定颜色 */
uint8_t ledMode = 0;
uint8_t ledR = 0, ledG = 0, ledB = 0;
uint8_t ledBri = 120;            // 亮度 0-255（与原来 rgb.setBrightness(120) 一致）

WebServer server(80);             // 内置 Web 配置服务

/* ============================ 工具函数 ============================ */

/* eCO2(ppm) → 空气质量等级 0~3 */
int co2Level()
{
  if (eco2 < 800)  return 0;
  if (eco2 < 1200) return 1;
  if (eco2 < 1800) return 2;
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

/* 蜂鸣器：非阻塞发声。beep() 设置音调与截止时刻，beepUpdate() 在 loop 中到点关断。 */
unsigned long buzzEnd = 0;   // 蜂鸣截止时刻（0=静音）

void beep(int freq, int time_ms)
{
  ledcWriteTone(BUZZER_PIN, freq);
  buzzEnd = millis() + time_ms;
}

void beepUpdate()
{
  if (buzzEnd && (long)(millis() - buzzEnd) >= 0)
  {
    buzzEnd = 0;
    ledcWriteTone(BUZZER_PIN, 0);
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
  // Web 配置访问口令（无记录则写入默认值）
  if (!ph.isKey("akey"))
    ph.putString("akey", "123456");
  String ak = ph.getString("akey", "123456");
  ak.toCharArray(accessKey, sizeof(accessKey));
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

/* 全屏 WiFi 连接进度卡片：标题 + 尝试进度 + 状态（逐步刷新，让用户看到配对到哪一步） */
void drawWifiCard(int i, int total, const char* state) {
  gfx->fillScreen(BLACK);

  gfx->setFont(&Orbitron_Bold_16);
  gfx->setTextColor(ORANGE);
  int tw = textWidth("WiFi Connecting");
  gfx->setCursor(120 - tw / 2, 90);
  gfx->print("WiFi Connecting");

  if (i >= 0) {
    char buf[48];
    snprintf(buf, sizeof(buf), "[%d/%d] %s", i + 1, total, cfgSSID[i].c_str());
    gfx->setFont(&Orbitron_Bold_10);
    gfx->setTextColor(WHITE);
    tw = textWidth(buf);
    gfx->setCursor(120 - tw / 2, 125);
    gfx->print(buf);
  }

  const char* msg;
  uint16_t col;
  if (!strcmp(state, "connected")) { msg = "Connected";    col = GREEN; }
  else if (!strcmp(state, "failed"))  { msg = "Failed";     col = RED; }
  else if (!strcmp(state, "timeout")) { msg = "Timeout";    col = ORANGE; }
  else { msg = "Connecting..."; col = YELLOW; }
  gfx->setFont(&Orbitron_Bold_10);
  gfx->setTextColor(col);
  tw = textWidth(msg);
  gfx->setCursor(120 - tw / 2, 155);
  gfx->print(msg);
}

/* 尝试第 i 组配置，最多等 waitMs；期间每 200ms 刷新屏幕进度；成功返回 true */
bool wifiTryGroup(int i, int total, int waitMs) {
  WiFi.disconnect();  // 重置驱动状态，确保连续 begin 时每组都能干净重连
                      // 注意：勿用 disconnect(true,true)——wifioff 会关闭射频，重新开启需约 1s 校准，
                      // 会把连接窗口吃光，导致"只有第一组能连上"
  delay(120);
  WiFi.begin(cfgSSID[i].c_str(), cfgPass[i].c_str());
  drawWifiCard(i, total, "connecting");
  unsigned long t = millis();
  while (millis() - t < (unsigned long)waitMs) {
    wl_status_t st = WiFi.status();
    if (st == WL_CONNECTED) {
      Serial.printf("WiFi 已连接第 %d/%d 组: %s\n", i + 1, total, cfgSSID[i].c_str());
      drawWifiCard(i, total, "connected");
      return true;
    }
    if (st == WL_CONNECT_FAILED || st == WL_NO_SSID_AVAIL) {
      // 明确失败（密码错 / SSID 不存在）立即返回，不等满超时
      Serial.printf("第 %d/%d 组失败（%s）: %s\n", i + 1, total, wifiStatusName(st), cfgSSID[i].c_str());
      drawWifiCard(i, total, "failed");
      return false;
    }
    // WL_IDLE_STATUS / WL_DISCONNECTED 是 WPA2 认证与 DHCP 期间的正常中间态，不能误判失败，交给超时兜底
    delay(200);
    drawWifiCard(i, total, "connecting");  // 逐步刷新屏幕，显示配对进行中
  }
  Serial.printf("第 %d/%d 组超时: %s\n", i + 1, total, cfgSSID[i].c_str());
  drawWifiCard(i, total, "timeout");
  return false;
}

/* 扫描前置：同步扫描一次（show_hidden=true 可发现隐藏网络），把当前可见的已配置热点
   按信号降序写入 visibleIdx。返回可见组数量；扫描失败返回 -1（调用方改走盲试兜底） */
int buildVisibleList() {
  WiFi.scanDelete();  // 清理可能残留的旧扫描结果
  int n = WiFi.scanNetworks(false, true, false, 150);  // 同步扫描，含隐藏网络，每信道 150ms
  if (n < 0) {
    Serial.println("扫描失败，改为按配置顺序盲试");
    return -1;
  }
  Serial.printf("扫描完成：发现 %d 个热点\n", n);

  int cnt = 0;
  for (int i = 0; i < cfgCnt && cnt < 5; i++) {
    if (cfgSSID[i].length() == 0) continue;
    for (int j = 0; j < n; j++) {
      if (WiFi.SSID(j) != cfgSSID[i]) continue;
      if (WiFi.RSSI(j) < -85) continue;  // 信号过弱直接跳过，避免无谓连接尝试
      int rssi = WiFi.RSSI(j);
      int pos = cnt;  // 插入排序：按 RSSI 降序
      while (pos > 0 && visibleRssi[pos - 1] < rssi) {
        visibleIdx[pos] = visibleIdx[pos - 1];
        visibleRssi[pos] = visibleRssi[pos - 1];
        pos--;
      }
      visibleIdx[pos] = i;
      visibleRssi[pos] = rssi;
      cnt++;
      break;
    }
  }
  WiFi.scanDelete();  // 释放扫描结果

  if (cnt > 0) {
    Serial.printf("可见已配置热点 %d 个（按信号降序）：\n", cnt);
    for (int k = 0; k < cnt; k++)
      Serial.printf("  [%d] %s  %d dBm\n", k + 1, cfgSSID[visibleIdx[k]].c_str(), visibleRssi[k]);
  } else {
    Serial.println("无可见的已配置 WiFi");
  }
  return cnt;
}

/* 连接 WiFi（阻塞式 + 扫描前置 + 屏幕逐步刷新）：载入凭据，只连当前可见组，连上即停；
   全部失败 → 开启配置热点（常开），进入时钟界面 + 后台持续重连 */
void connectWiFi()
{
  WiFi.setHostname(hostname);    // 主机名（影响 DHCP 名与 mDNS）

  Preferences prefs;
  prefs.begin("wifi", false);

  // 首次启动：把默认凭据写入 NVS
  if (!prefs.isKey("cnt"))
  {
    prefs.putInt("cnt", DEFAULT_WIFI_COUNT);
    for (int i = 0; i < DEFAULT_WIFI_COUNT; i++)
    {
      char k1[16], k2[16];
      sprintf(k1, "ssid%d", i);
      sprintf(k2, "pass%d", i);
      prefs.putString(k1, DEFAULT_SSIDS[i]);
      prefs.putString(k2, DEFAULT_PASSWORDS[i]);
    }
  }

  cfgCnt = prefs.getInt("cnt", 0);
  if (cfgCnt > 5) cfgCnt = 5;
  for (int i = 0; i < cfgCnt; i++)
  {
    char k1[16], k2[16];
    sprintf(k1, "ssid%d", i);
    sprintf(k2, "pass%d", i);
    cfgSSID[i] = prefs.getString(k1, "");
    cfgPass[i] = prefs.getString(k2, "");
  }
  prefs.end();

  drawWifiCard(-1, cfgCnt, "start");  // 屏幕显示 "WiFi Connecting"

  // 扫描前置：只连当前可见的组，不可见组零等待跳过
  int nVis = buildVisibleList();

  unsigned long t0 = millis();  // 连接预算从扫描完成后起算

  if (nVis > 0) {
    // 扫描成功且有可见组：按信号降序逐个连接，每组最多 2 秒，总预算 5 秒
    for (int k = 0; k < nVis; k++) {
      long remain = 5000 - (long)(millis() - t0);
      if (remain <= 0) break;
      int gi = visibleIdx[k];
      if (wifiTryGroup(gi, cfgCnt, (int)min(2000L, remain))) {
        onWifiConnected();  // 连接成功：注册 mDNS + NTP，恢复时钟界面
        return;
      }
    }
  } else {
    // 扫描失败/无可见组兜底：按配置顺序盲试，每组 2 秒保证 WPA2 认证+DCHP 有足够时间
    for (int i = 0; i < cfgCnt; i++) {
      if (cfgSSID[i].length() == 0) continue;
      long remain = 5000 - (long)(millis() - t0);
      if (remain <= 0) break;
      if (wifiTryGroup(i, cfgCnt, (int)min(2000L, remain))) {
        onWifiConnected();
        return;
      }
    }
  }

  // 未连上：分两种情况
  // ① 本次上电后曾连上过 → 只是暂时掉线，保持 STA 模式等下一轮重连
  //    （原实现直接切 WiFi.mode(WIFI_AP) 且 apMode 永不恢复，一次瞬时掉线就让设备永久脱离家里 WiFi）
  // ② 从未连上（开机就没网）→ 开配置热点，并在后台每 30s 用已存凭据重连
  if (wifiEverConnected)
  {
    Serial.printf("[WiFi] 重连失败（%s），保持 STA 模式，10s 后再试\n", wifiStatusName(WiFi.status()));
    return;
  }

  apMode = true;
  openAp();
  Serial.println("WiFi 连接失败：开启配置热点，后台每 30s 尝试重连");
  Serial.println("请连接该热点后访问 http://192.168.4.1/ 配置 WiFi");
}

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
    MDNS.addService("http", "tcp", 80);
    mdnsStarted = true;
  }

  Serial.print("WiFi 已连接  IP: ");
  Serial.println(WiFi.localIP());
  Serial.println("Web 配置页: http://" + WiFi.localIP().toString() + "/  或 http://" + String(hostname) + ".local/");

  // 中国时区东八区，偏移 8 小时
  configTime(8 * 3600, 0, ntpServer);
}

/* 运行中重连：不扫描、不绘屏、不等待；每轮只推进一个连接步骤。
 * 开机仍使用 connectWiFi，运行中轮询已经载入的凭据，不改变当前显示模式。 */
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
    if (offline) onWifiConnected();
    offline = false;
    roundEnded = false;
    phase = 0;
    nextGroup = 0;
    return;
  }
  if (!offline)
  {
    offline = true;
    offlineSince = now;
    return;
  }
  if (now - offlineSince < 10000UL) return;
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
    phaseAt = now;
    phase = 2;
    return;
  }
  const wl_status_t status = WiFi.status();
  if (status == WL_CONNECT_FAILED || status == WL_NO_SSID_AVAIL ||
      now - phaseAt >= 2000UL)
  {
    ++nextGroup;
    phase = 0;
  }
}

/* 全部失败：开启配置热点，连上后访问 http://192.168.4.1 重新配置 WiFi */
void openAp()
{
  WiFi.mode(WIFI_AP);
  WiFi.softAP(AP_SSID);
  apMode = true;
  rgb.setPixelColor(0, 0, 0, 255);   // 蓝色常亮：提示进入配置热点模式
  rgb.show();
  Serial.print("配置热点 SSID: ");
  Serial.println(AP_SSID);
  Serial.println("请连接该热点后访问 http://192.168.4.1/");
}

/* 配置热点模式：屏幕显示热点名与访问地址（字体仅 ASCII，故用英文提示） */
void drawApHint()
{
  gfx->fillScreen(BLACK);

  gfx->setFont(&Orbitron_Bold_20);
  gfx->setTextColor(ORANGE);
  int tw = textWidth("SETUP");
  gfx->setCursor(120 - tw / 2, 80);
  gfx->print("SETUP");

  gfx->setFont(&Orbitron_Bold_10);
  gfx->setTextColor(WHITE);
  const char* apLine = "WiFi: FlipClock-Setup";
  tw = textWidth(apLine);
  gfx->setCursor(120 - tw / 2, 125);
  gfx->print(apLine);

  gfx->setFont(&Orbitron_Bold_10);
  gfx->setTextColor(GRAY);
  const char* ipLine = "http://192.168.4.1";
  tw = textWidth(ipLine);
  gfx->setCursor(120 - tw / 2, 150);
  gfx->print(ipLine);
}

/* -------- 天气：JSON 解析与代码映射 -------- */

/* 从 JSON 文本中提取字符串值（如 "weather":"阴"、"adcode":"110000"） */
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
 * 从而保证开机后 Web 配置页立即可用；重试退避与月配额保护仍保留在 amapGet 内。
 * 与 loop 共享少量显示数据（脏读无害），NVS 写入与 Web 保存偶发并发概率极低，可接受。 */
void weatherTask(void* pv)
{
  // 等 WiFi 连上再开始（最多等 20 秒；超时则进入固定间隔循环，稍后自动重试）
  unsigned long t0 = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - t0 < 20000)
    vTaskDelay(pdMS_TO_TICKS(500));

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
          weatherTried = true;
          weatherDirty = true;   // 通知 loop 重绘天气框
        }
      }
    }

    vTaskDelay(pdMS_TO_TICKS(WEATHER_INTERVAL));   // 每 30 分钟刷新一次
  }
}

/* ============================ Web 配置 ============================ */

/* 计算 base64（用于 Basic Auth 凭据校验） */
String base64Encode(const String& s)
{
  unsigned char out[96];
  size_t olen = 0;
  if (mbedtls_base64_encode(out, sizeof(out), &olen,
                            (const unsigned char*)s.c_str(), s.length()) != 0)
    return "";
  return String((char*)out, olen);
}

/* 校验请求的 Basic Auth 头；空口令视为关闭鉴权 */
bool webAuthOK()
{
  if (accessKey[0] == '\0') return true;
  String expected = "Basic " + base64Encode("admin:" + String(accessKey));
  return server.header("Authorization") == expected;
}

/* HTML 特殊字符转义，防止注入 */
String htmlEscape(String s)
{
  s.replace("&", "&amp;");
  s.replace("<", "&lt;");
  s.replace(">", "&gt;");
  s.replace("\"", "&quot;");
  s.replace("'", "&#39;");
  return s;
}

/* 清理 mDNS 主机名：仅保留 a-z 0-9 -，转小写；空则用默认 */
String sanitizeHostname(String s)
{
  String r = "";
  for (unsigned i = 0; i < s.length() && r.length() < 31; i++)
  {
    char c = s.charAt(i);
    if (c >= 'A' && c <= 'Z') c += 32;
    if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-')
      r += c;
  }
  if (r.length() == 0) r = "Clock";
  return r;
}

/* 生成中文配置页 */
void handleRoot()
{
  if (!webAuthOK())
  {
    server.sendHeader("WWW-Authenticate", "Basic realm=\"FlipClock Config\"");
    server.send(401, "text/plain", "401 Unauthorized");
    return;
  }

  Preferences p;
  p.begin("wifi", false);
  int cnt = p.getInt("cnt", 0);

  char ledHex[8];                       // 指示灯颜色选择器的初始值
  sprintf(ledHex, "#%02X%02X%02X", ledR, ledG, ledB);

  String html = "<!DOCTYPE html><html lang='zh-CN'><head><meta charset='utf-8'>"
    "<meta name='viewport' content='width=device-width,initial-scale=1'>"
    "<title>翻转时钟 · 配置</title><style>"
    ":root{--bg:#faf7f1;--bg-2:#f3ede2;--fg:#3b3025;--muted:#8a7d6b;--line:#ece4d3;--line-soft:#e3d9c4;--card:#fffdf9;--green:#d97706;--green-2:#b45309;--green-soft:rgba(217,119,6,.15);--glow:#f6e9d4}"
    "*{box-sizing:border-box}html,body{margin:0;padding:0}"
    "body{font-family:system-ui,-apple-system,'Segoe UI',Roboto,sans-serif;background:radial-gradient(900px 460px at 15% -10%,var(--glow) 0%,transparent 60%),radial-gradient(800px 460px at 105% 108%,var(--glow) 0%,transparent 55%),var(--bg);color:var(--fg);min-height:100vh;display:flex;flex-direction:column;align-items:center;padding:18px 20px;line-height:1.5}"
    ".wrap{width:100%;max-width:1912px;margin:auto 0;flex:none;display:flex;flex-direction:column}"
    ".top{display:flex;align-items:flex-start;justify-content:space-between;gap:12px;flex-wrap:wrap;margin-bottom:16px;flex:none}"
    "h1{font-size:20px;margin:0 0 4px}"
    ".sub{color:var(--muted);font-size:12.5px;margin:0}"
    ".gyro{display:flex;align-items:center;gap:9px;background:var(--card);border:1px solid var(--line);border-radius:11px;padding:8px 14px;font-size:12.5px;color:var(--fg);box-shadow:0 10px 24px -22px rgba(59,48,37,.55)}"
    ".gyro .gyro-label{color:var(--muted);font-weight:600}"
    ".gyro .gyro-vals{display:flex;align-items:center;gap:7px;color:var(--muted)}"
    ".gyro b{color:var(--green-2);font-weight:700;font-variant-numeric:tabular-nums;min-width:38px;display:inline-block;text-align:right}"
    ".gyro .sep{color:var(--line-soft)}"
    ".right{display:flex;align-items:center;gap:10px;flex-wrap:wrap}"
    ".flash-btn{display:inline-flex;align-items:center;gap:6px;font-size:12.5px;font-weight:600;color:#ef4444;background:var(--card);border:1px solid var(--line);border-radius:11px;padding:8px 14px;cursor:pointer;box-shadow:0 10px 24px -22px rgba(59,48,37,.55)}"
    ".flash-btn:hover{color:#fff;background:#ef4444;border-color:#ef4444}"
    "form{flex:1 1 auto;min-height:0;display:grid;grid-template-columns:minmax(360px,5fr) minmax(400px,7fr);gap:18px;align-items:stretch}"
    ".col{display:flex;flex-direction:column;gap:14px;min-width:0;min-height:0}"
    ".col-left .card{flex:1 1 0}"
    ".card{background:var(--card);border:1px solid var(--line);border-radius:14px;padding:18px 20px;display:flex;flex-direction:column;box-shadow:0 12px 30px -26px rgba(59,48,37,.6)}"
    ".card h2{font-size:15px;margin:0 0 4px;font-weight:700;display:flex;align-items:center;gap:9px;flex:none}"
    ".card h2 .bar{width:7px;height:16px;border-radius:4px;background:var(--green);flex:none}"
    ".card .lead{font-size:12px;color:var(--muted);margin:0 0 14px;line-height:1.5;flex:none}"
    ".cb{flex:1 1 auto;display:flex;flex-direction:column;justify-content:center;gap:10px;min-height:0}"
    "label{display:block;font-size:12.5px;color:var(--muted);margin:0 0 6px}"
    "input{width:100%;padding:11px 12px;box-sizing:border-box;border:1px solid var(--line-soft);border-radius:9px;background:var(--card);color:var(--fg);font-size:15px}"
    "input:focus{outline:none;border-color:var(--green-2);box-shadow:0 0 0 3px var(--green-soft)}"
    ".grid{display:flex;gap:12px}.grid>div{flex:1;min-width:0}"
    ".urlrow{display:flex;align-items:center;gap:8px;font-size:12.5px;color:var(--muted);background:var(--bg-2);border:1px dashed var(--line);border-radius:9px;padding:8px 12px;word-break:break-all}"
    ".urlrow b{color:var(--green-2);font-weight:600}"
    ".copy-btn{margin-left:auto;flex:none;display:inline-flex;align-items:center;font-size:12px;font-weight:600;color:var(--green-2);background:transparent;border:1px solid var(--green-2);padding:4px 10px;border-radius:7px;cursor:pointer;white-space:nowrap}"
    ".keywrap{position:relative}.keywrap input{padding-right:46px}"
    ".eye{position:absolute;top:50%;right:8px;transform:translateY(-50%);width:32px;height:32px;border:0;border-radius:8px;background:transparent;color:var(--muted);cursor:pointer;display:grid;place-items:center}.eye svg{width:18px;height:18px}"
    ".card-wifi{flex:1 1 0}"
    ".wlist{display:flex;flex-direction:column;gap:11px;flex:1 1 auto;min-height:0}"
    ".wrow{border:1px solid var(--line);border-radius:12px;padding:13px 15px;background:var(--bg-2);flex:1 1 0;min-height:0;display:flex;flex-direction:column;justify-content:center}"
    ".whead{display:flex;justify-content:space-between;align-items:center;margin-bottom:10px;flex:none}"
    ".whead .ttl{font-weight:650;font-size:13px}"
    ".db{background:transparent;border:1px solid var(--line);color:var(--muted);border-radius:8px;padding:5px 13px;cursor:pointer;font-size:12.5px;font-weight:600}"
    ".db:hover{color:#ef4444;border-color:#ef4444;background:rgba(239,68,68,.08)}"
    ".wgrid{display:grid;grid-template-columns:1fr 1fr;gap:12px;flex:none}.wgrid>div{min-width:0}"
    ".save{background:linear-gradient(135deg,#d97706,#f59e0b);color:#fff;border:0;border-radius:12px;padding:14px;font-size:16px;font-weight:700;cursor:pointer;letter-spacing:.3px;flex:none}"
    "@media (max-width:760px){.top{flex-direction:column}form{grid-template-columns:1fr;align-items:start}.col-left .card{flex:none}.wrow{flex:none}}"
    ".mv{position:fixed;inset:0;background:rgba(59,48,37,.35);display:none;align-items:center;justify-content:center;padding:20px;z-index:10}"
    ".mv.on{display:flex}"
    ".mb{background:var(--card);border:1px solid var(--line);border-radius:14px;padding:22px;max-width:340px;width:100%;text-align:center}"
    ".mb h3{margin:0 0 8px;font-size:16px}"
    ".mb p{color:var(--muted);margin:0 0 18px;font-size:13.5px}"
    ".act{display:flex;gap:10px}.act button{flex:1;border:0;border-radius:10px;padding:11px;font-weight:600;cursor:pointer;font-size:14px}"
    ".ok{background:#ef4444;color:#fff}.cc{background:var(--bg);color:var(--fg);border:1px solid var(--line)}"
    "</style></head><body><div class='wrap'>"
    "<div class='top'><div><h1>翻转时钟 · 配置</h1></div>"
    "<div class='right'><div class='gyro' title='陀螺仪+加速度计互补滤波实时姿态'><span class='gyro-label'>姿态</span>"
    "<span class='gyro-vals'><b id='gPitch'>--</b>° 俯仰<span class='sep'>·</span><b id='gRoll'>--</b>° 横滚</span></div>"
    "<button type='button' class='flash-btn' onclick='doReboot()'>重启</button></div></div>"
    "<form method='post' action='/save'><div class='col col-left'>"
    "<section class='card'><h2><span class='bar'></span>设备网址（mDNS）</h2><p class='lead'>浏览器访问 http://&lt;设备名&gt;.local/ 打开本页，保存后重启生效。</p><div class='cb'>"
    "<div class='urlrow'>当前：<b id='urlNow'>http://" + String(hostname) + ".local/</b><button type='button' class='copy-btn' id='copyLink' onclick='copyLink()'>复制</button></div>"
    "<div><label>设备名称（仅字母 / 数字 / 连字符）</label><input name='host' value='" + String(hostname) + "'></div>"
    "</div></section>"
    "<section class='card'><h2><span class='bar'></span>访问口令</h2><p class='lead'>用户名固定 admin（默认 123456），留空不修改。</p><div class='cb'>"
    "<div><label>新口令</label><div class='keywrap'><input name='newkey' id='nk' type='password' placeholder='留空不修改'>"
    "<button type='button' class='eye' aria-label='显示口令' onclick='toggleKey()'><svg viewBox='0 0 24 24' fill='none'><path d='M2 12s3.5-6.5 10-6.5S22 12 22 12s-3.5 6.5-10 6.5S2 12 2 12z' stroke='currentColor' stroke-width='2'/><circle cx='12' cy='12' r='2.8' fill='currentColor'/></svg></button></div></div>"
    "<label style='display:flex;align-items:center;gap:8px;font-size:12.5px;color:var(--muted);margin-top:10px'><input type='checkbox' name='clearkey' value='1' style='width:auto'> 清除口令（改为免密访问）</label>"
    "</div></section>"
    "<section class='card'><h2><span class='bar'></span>番茄钟时长（分钟）</h2><p class='lead'>左倾启动「专注」，右倾启动「休息」。</p><div class='cb'>"
    "<div class='grid'><div><label>专注 FOCUS</label><input name='focus' type='number' min='1' max='180' value='" + String(focusMinutes) + "'></div>"
    "<div><label>休息 BREAK</label><input name='break' type='number' min='1' max='60' value='" + String(breakMinutes) + "'></div></div>"
    "</div></section>"
    "<section class='card'><h2><span class='bar'></span>指示灯</h2><p class='lead'>自动：随空气质量呼吸/闪烁、番茄钟彩虹；固定：常亮指定颜色。修改立即生效，与「保存并重启」无关。</p><div class='cb'>"
    "<div class='grid'><div><label>模式</label><select id='ledmode' style='width:100%;padding:11px 12px;border:1px solid var(--line-soft);border-radius:9px;background:var(--card);color:var(--fg);font-size:15px;box-sizing:border-box'>"
    "<option value='0'" + String(ledMode == 0 ? " selected" : "") + ">自动（状态指示）</option>"
    "<option value='1'" + String(ledMode == 1 ? " selected" : "") + ">固定颜色</option></select></div>"
    "<div><label>颜色</label><input type='color' id='ledcolor' value='" + String(ledHex) + "' style='padding:3px;height:44px'></div></div>"
    "<div><label>亮度：<b id='ledbriVal'>" + String(ledBri) + "</b>/255</label>"
    "<input type='range' id='ledbri' min='0' max='255' value='" + String(ledBri) + "' style='padding:0;border:0;background:transparent;box-shadow:none' oninput=\"document.getElementById('ledbriVal').textContent=this.value\"></div>"
    "<button type='button' class='db' id='ledApply' style='align-self:flex-start;padding:8px 18px' onclick='applyLed()'>应用</button>"
    "</div></section>"
    "<section class='card'><h2><span class='bar'></span>天气 API Key</h2><p class='lead'>用于 IP 定位与天气查询，留空则不请求天气。</p><div class='cb'>"
    "<div><label>天气 API Key</label><input name='amap' value='" + htmlEscape(String(amapKey)) + "' placeholder='您的KEY'></div>"
    "</div></section>"
    "</div><div class='col'>"
    "<section class='card card-wifi'><h2><span class='bar'></span>WiFi 凭据</h2><div class='cb'><div class='wlist'>";

  for (int i = 0; i < 5; i++)
  {
    char k1[16], k2[16];
    sprintf(k1, "ssid%d", i);
    sprintf(k2, "pass%d", i);
    String ssid = (i < cnt) ? htmlEscape(p.getString(k1, "")) : "";
    String pass = (i < cnt) ? htmlEscape(p.getString(k2, "")) : "";
    html += "<div class='wrow' id='row" + String(i) + "'>"
          "<div class='whead'><span class='ttl'>第 " + String(i + 1) + " 组</span>"
          "<button type='button' class='db' onclick='askDel(" + String(i) + ")'>删除</button></div>"
          "<div class='wgrid'><div><label>SSID</label>"
          "<input name='ssid" + String(i) + "' value='" + ssid + "'></div>"
          "<div><label>密码</label>"
          "<div class='keywrap'><input name='pass" + String(i) + "' id='pw" + String(i) + "' type='password' value='" + pass + "'><button type='button' class='eye' aria-label='显示密码' onclick='togglePw(" + String(i) + ")'><svg viewBox='0 0 24 24' fill='none'><path d='M2 12s3.5-6.5 10-6.5S22 12 22 12s-3.5 6.5-10 6.5S2 12 2 12z' stroke='currentColor' stroke-width='2'/><circle cx='12' cy='12' r='2.8' fill='currentColor'/></svg></button></div></div></div>"
          "</div>";
  }
  p.end();

  html += "</div></div></section></div><button type='submit' class='save'>保存并重启</button></form></div>"
    "<div class='mv' id='mv'><div class='mb'><h3>确认删除</h3>"
    "<p id='mt'>确定要删除该组吗？</p><div class='act'>"
    "<button type='button' class='cc' onclick='cancelDel()'>取消</button>"
    "<button type='button' class='ok' onclick='okDel()'>确认删除</button>"
    "</div></div></div>"
    "<script>"
    "var _d=-1;"
    "function toggleKey(){var p=document.getElementById('nk');p.type=(p.type==='password')?'text':'password';}"
    "function togglePw(i){var p=document.getElementById('pw'+i);p.type=(p.type==='password')?'text':'password';}"
    "function copyLink(){var u=document.getElementById('urlNow').innerText;function d(){var b=document.getElementById('copyLink');b.textContent='已复制';setTimeout(function(){b.textContent='复制';},1600);}if(navigator.clipboard&&navigator.clipboard.writeText){navigator.clipboard.writeText(u).then(d,d);}else{var t=document.createElement('textarea');t.value=u;t.style.position='fixed';t.style.opacity='0';document.body.appendChild(t);t.select();try{document.execCommand('copy');}catch(e){}document.body.removeChild(t);d();}}"
    "function askDel(i){_d=i;document.getElementById('mt').innerText='确定要清空第 '+(i+1)+' 组吗？';document.getElementById('mv').classList.add('on');}"
    "function okDel(){if(_d>=0){document.getElementById('ssid'+_d).value='';document.getElementById('pass'+_d).value='';}document.getElementById('mv').classList.remove('on');}"
    "function cancelDel(){document.getElementById('mv').classList.remove('on');}"
    "function updateGyro(){fetch('/gyro',{cache:'no-store'}).then(function(r){return r.json();}).then(function(d){document.getElementById('gPitch').textContent=d.pitch.toFixed(1);document.getElementById('gRoll').textContent=d.roll.toFixed(1);});}"
    "function applyLed(){"
    "var m=document.getElementById('ledmode').value;"
    "var c=document.getElementById('ledcolor').value;"
    "var br=document.getElementById('ledbri').value;"
    "var r=parseInt(c.substr(1,2),16),g=parseInt(c.substr(3,2),16),b=parseInt(c.substr(5,2),16);"
    "fetch('/led?mode='+m+'&r='+r+'&g='+g+'&b='+b+'&bri='+br,{cache:'no-store'})"
    ".then(function(x){return x.json();})"
    ".then(function(d){var t=document.getElementById('ledApply');t.textContent='已应用';setTimeout(function(){t.textContent='应用';},1500);})"
    ".catch(function(){alert('下发失败，请检查网络');});}"
    "setInterval(updateGyro,500);updateGyro();"
    "function doReboot(){if(!confirm('确定要重启设备吗？'))return;fetch('/reboot',{cache:'no-store'});}"
    "</script></body></html>";

  server.send(200, "text/html", html);
}

/* 处理配置提交：写回 NVS 后重启设备 */
void handleSave()
{
  if (!webAuthOK())
  {
    server.sendHeader("WWW-Authenticate", "Basic realm=\"FlipClock Config\"");
    server.send(401, "text/plain", "401 Unauthorized");
    return;
  }

  // 校验番茄时长（非法则保留原值）
  int f = server.arg("focus").toInt();
  int b = server.arg("break").toInt();
  if (f < 1 || f > 180) f = focusMinutes;
  if (b < 1 || b > 60)  b = breakMinutes;
  focusMinutes = f;
  breakMinutes = b;

  Preferences pp;
  pp.begin("pomo", false);
  pp.putInt("focus", focusMinutes);
  pp.putInt("break", breakMinutes);
  pp.end();

  // mDNS 主机名（清理后写入 NVS）
  String h = sanitizeHostname(server.arg("host"));
  h.toCharArray(hostname, sizeof(hostname));
  Preferences ps;
  ps.begin("sys", false);
  ps.putString("host", hostname);
  // 访问口令：勾选清除 → 设空（关闭鉴权）；否则非空则更新（留空保持原口令）
  if (server.hasArg("clearkey"))
  {
    accessKey[0] = '\0';
    ps.putString("akey", accessKey);
  }
  else
  {
    String nk = server.arg("newkey");
    if (nk.length() > 0 && nk.length() < (int)sizeof(accessKey))
    {
      nk.toCharArray(accessKey, sizeof(accessKey));
      ps.putString("akey", accessKey);
    }
  }
  // 高德 API Key：非空则更新（留空保持原 Key）
  String am = server.arg("amap");
  am.trim();
  if (am.length() > 0 && am.length() < (int)sizeof(amapKey))
  {
    am.toCharArray(amapKey, sizeof(amapKey));
    ps.putString("amap", amapKey);
  }
  ps.end();

  // 重建 WiFi 凭据列表
  Preferences pw;
  pw.begin("wifi", false);

  String ssids[5], passes[5];
  int newCnt = 0;
  for (int i = 0; i < 5; i++)
  {
    String ssid = server.arg("ssid" + String(i));
    String pass = server.arg("pass" + String(i));
    ssid.trim();
    if (ssid.length() > 0 && newCnt < 5)
    {
      ssids[newCnt] = ssid;
      passes[newCnt] = pass;
      newCnt++;
    }
  }

  pw.putInt("cnt", newCnt);
  for (int i = 0; i < 5; i++)
  {
    char k1[16], k2[16];
    sprintf(k1, "ssid%d", i);
    sprintf(k2, "pass%d", i);
    if (i < newCnt)
    {
      pw.putString(k1, ssids[i]);
      pw.putString(k2, passes[i]);
    }
    else
    {
      pw.remove(k1);
      pw.remove(k2);
    }
  }
  pw.end();

  String html = "<!DOCTYPE html><html><head><meta charset='utf-8'></head>"
    "<body style='font-family:system-ui;color:#3b3025;background:#faf7f1;padding:20px'>"
    "<p>设置已保存，重启中…请稍后重新登录。</p></body></html>";
  server.send(200, "text/html", html);

  delay(1500);
  ESP.restart();
}

/* 返回实时倾斜角度（JSON）：供 Web 配置页右上角加速度/倾斜角度显示 */
void handleGyro()
{
  if (!webAuthOK())
  {
    server.sendHeader("WWW-Authenticate", "Basic realm=\"FlipClock Config\"");
    server.send(401, "text/plain", "401 Unauthorized");
    return;
  }
  String json = "{\"pitch\":" + String(gPitch, 1) + ",\"roll\":" + String(gRoll, 1) + "}";
  server.send(200, "application/json", json);
}

/* 重启设备（Web 配置页「重启」按钮调用） */
void handleReboot()
{
  if (!webAuthOK())
  {
    server.sendHeader("WWW-Authenticate", "Basic realm=\"FlipClock Config\"");
    server.send(401, "text/plain", "401 Unauthorized");
    return;
  }
  server.send(200, "text/plain", "Rebooting...");
  delay(200);
  ESP.restart();
}

/* 指示灯控制：GET /led?mode=0|1&r=&g=&b=&bri= 立即生效并写入 NVS（不重启） */
void handleLedSet()
{
  if (!webAuthOK())
  {
    server.sendHeader("WWW-Authenticate", "Basic realm=\"FlipClock Config\"");
    server.send(401, "text/plain", "401 Unauthorized");
    return;
  }

  if (server.hasArg("mode"))
  {
    ledMode = (server.arg("mode").toInt() == 1) ? 1 : 0;
    if (server.hasArg("r")) ledR = (uint8_t)constrain(server.arg("r").toInt(), 0, 255);
    if (server.hasArg("g")) ledG = (uint8_t)constrain(server.arg("g").toInt(), 0, 255);
    if (server.hasArg("b")) ledB = (uint8_t)constrain(server.arg("b").toInt(), 0, 255);
    if (server.hasArg("bri")) ledBri = (uint8_t)constrain(server.arg("bri").toInt(), 0, 255);

    Preferences pl;
    pl.begin("led", false);
    pl.putInt("mode", ledMode);
    pl.putInt("r", ledR);
    pl.putInt("g", ledG);
    pl.putInt("b", ledB);
    pl.putInt("bri", ledBri);
    pl.end();

    applyLedConfig();
    if (ledMode == 0) updateRGBDashboard();   // 切回自动：立即恢复状态灯效
  }

  String json = "{\"mode\":" + String(ledMode) +
                ",\"r\":" + String(ledR) +
                ",\"g\":" + String(ledG) +
                ",\"b\":" + String(ledB) +
                ",\"bri\":" + String(ledBri) + "}";
  server.send(200, "application/json", json);
}

/* 注册路由并启动服务 */
void initWebServer()
{
  server.on("/", HTTP_GET, handleRoot);
  server.on("/save", HTTP_POST, handleSave);
  server.on("/gyro", HTTP_GET, handleGyro);
  server.on("/led", HTTP_GET, handleLedSet);
  server.on("/reboot", HTTP_GET, handleReboot);
  server.begin();
}

/* ============================ 传感器读取 ============================ */

/* 检测 ENS160 是否在线：读取 PART_ID 寄存器（地址 0x00，值 0x0160） */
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

/* 读取温湿度和空气质量 */
void readAir()
{
  sensors_event_t humidity, tempEvent;

  if (aht.getEvent(&humidity, &tempEvent))
  {
    temp = tempEvent.temperature;
    hum  = humidity.relative_humidity;
  }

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
  if (ledMode == 1) return;   // 固定颜色模式：不覆盖网页设定的颜色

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
  if (ledMode == 1) return;   // 固定颜色模式：不覆盖网页设定的颜色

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
void updateWifiStatus(bool force = false)
{
  static uint32_t lastSample = 0;
  static bool wasConnected = false;
  static float filteredRssi = -100;
  static int level = 0;
  static int drawnLevel = -1;
  static bool drawnConnected = false;
  if (!dashboardMode || apMode) return;
  const uint32_t now = millis();
  if (!force && now - lastSample < 1000UL) return;
  lastSample = now;
  const bool connected = WiFi.status() == WL_CONNECTED;
  if (connected)
  {
    const int rssi = WiFi.RSSI();
    filteredRssi = wasConnected ? filteredRssi * 0.75f + rssi * 0.25f : rssi;
    const int thresholds[3] = {-80, -70, -60};
    if (!wasConnected) level = 1;
    while (level < 4 && filteredRssi >= thresholds[level - 1]) ++level;
    while (level > 1 && filteredRssi < thresholds[level - 2] - 3) --level;
  }
  else level = 0;
  wasConnected = connected;
  if (!force && level == drawnLevel && connected == drawnConnected) return;
  drawnLevel = level;
  drawnConnected = connected;
  gfx->fillRect(8, 64, 30, 20, BLACK);
  for (int i = 0; i < 4; ++i)
  {
    const int height = 4 + i * 3;
    gfx->fillRect(10 + i * 5, 80 - height, 3, height,
                  connected && i < level ? WHITE : GRAY);
  }
  if (!connected)
  {
    gfx->drawLine(30, 74, 35, 79, GRAY);
    gfx->drawLine(30, 79, 35, 74, GRAY);
  }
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

/* 更新时钟显示（未同步显示 Connecting；同步后 HH:MM:SS 水平居中） */
void updateClock()
{
  struct tm timeinfo;
  if (!getLocalTime(&timeinfo)) return;   // 尚未同步，屏上已显示 Connecting

  // 首次同步成功：清除 Connecting，强制整点重绘
  if (!timeSynced)
  {
    timeSynced = true;
    gfx->fillRect(0, 0, 240, 50, BLACK);
    prevHour = prevMin = prevSec = -1;
  }

  // 星期几变化时重绘（通常每天一次）
  static int prevWday = -1;
  if (timeinfo.tm_wday != prevWday)
  {
    drawWeekday(timeinfo.tm_wday);
    prevWday = timeinfo.tm_wday;
  }

  int h = timeinfo.tm_hour;
  int m = timeinfo.tm_min;
  int s = timeinfo.tm_sec;

  gfx->setFont(&Orbitron_Bold_40);
  gfx->setTextColor(CYAN);

  // 以 240 宽整体水平居中：HH:MM:SS
  int w2 = textWidth("00");   // 数字 xAdvance(34) > 位图宽(30)，清屏需留字间距余量
  int wc = textWidth(":");
  int x0 = (240 - (3 * w2 + 2 * wc)) / 2;
  int xCol1 = x0 + w2;
  int xMM   = xCol1 + wc;
  int xCol2 = xMM + w2;
  int xSS   = xCol2 + wc;

  char buf[3];

  if (h != prevHour)
  {
    gfx->fillRect(x0, 0, w2 + 6, 50, BLACK);
    sprintf(buf, "%02d", h);
    gfx->setCursor(x0, 42);
    gfx->print(buf);
    prevHour = h;
  }

  if (m != prevMin)
  {
    gfx->fillRect(xMM, 0, w2 + 6, 50, BLACK);
    sprintf(buf, "%02d", m);
    gfx->setCursor(xMM, 42);
    gfx->print(buf);
    prevMin = m;
  }

  if (s != prevSec)
  {
    gfx->fillRect(xSS, 0, w2 + 6, 50, BLACK);
    sprintf(buf, "%02d", s);
    gfx->setCursor(xSS, 42);
    gfx->print(buf);
    prevSec = s;
  }

  gfx->setCursor(xCol1, 44);
  gfx->print(":");

  gfx->setCursor(xCol2, 44);
  gfx->print(":");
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

  switch (wIcon)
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
  if (!weatherTried) { weatherStatus("Connecting"); return; }
  if (wIcon < 0)     { weatherStatus("No Service"); return; }

  // 天气名由天气任务写入、本函数读取，先拷贝到局部缓冲，避免跨任务显示窗读被写撕裂
  char name[16];
  strncpy(name, wName, sizeof(name) - 1);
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
  if (weatherStale)
  {
    char tbuf[12];
    if (lastWeatherOK > 0)
    {
      time_t local = lastWeatherOK + 8 * 3600;   // 东八区
      struct tm lt;
      gmtime_r(&local, &lt);
      sprintf(tbuf, "%02d:%02d", lt.tm_hour, lt.tm_min);
    }
    else
    {
      strcpy(tbuf, "--:--");
    }

    gfx->setFont(&Orbitron_Bold_10);
    gfx->setTextColor(GRAY);
    int w = textWidth(tbuf);
    gfx->setCursor(WBOX_W - w - 4, WBOX_Y + WBOX_H - 12);
    gfx->print(tbuf);
  }
}

/* ============================ 仪表盘绘制 ============================ */

/* 绘制 CO2 等级色条：当前等级段高亮，其余段变暗 */
void drawCo2Bar()
{
  const uint16_t bars[4] = { GREEN, YELLOW, ORANGE, RED };
  int level = co2Level();
  for (int i = 0; i < 4; i++)
    gfx->fillRect(i * 60, 220, 60, 12, (ens160Available && i == level) ? bars[i] : dimColor(bars[i]));
}

/* 绘制仪表盘静态 UI（边框、标签等） */
void drawStaticUI()
{
  gfx->fillScreen(BLACK);

  // 右上角星期几（英文，右对齐；未联网时留空，联网后由 updateClock 补画）
  struct tm t;
  if (getLocalTime(&t)) drawWeekday(t.tm_wday);

  // 时间区：未同步显示 Connecting（水平居中）
  if (!timeSynced)
  {
    gfx->setFont(&Orbitron_Bold_20);
    gfx->setTextColor(GRAY);
    int tw = textWidth("Connecting");
    gfx->setCursor(120 - tw / 2, 42);
    gfx->print("Connecting");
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

  drawCo2Bar();   // 空气质量等级色条（当前段高亮）
  updateWifiStatus(true);
}

/* 更新仪表盘数据数值 */
void drawValues()
{
  char buf[16];
  int tw;

  gfx->setFont(&Orbitron_Bold_20);
  gfx->setTextColor(WHITE, BLACK);

  // 清除旧的数值区域
  gfx->fillRect(10, 182, 105, 30, BLACK);   // 湿度（左下）
  gfx->fillRect(130, 120, 100, 30, BLACK);  // 温度（右上）
  gfx->fillRect(128, 182, 108, 30, BLACK);  // 二氧化碳（右下）

  // 湿度（湿度框中心 60，水平居中）
  sprintf(buf, "%.0f%%", hum);
  tw = textWidth(buf);
  gfx->setCursor(60 - tw / 2, 200);
  gfx->print(buf);

  // 温度（温度框中心 180，水平居中）：数值 + 度数符号 ° + C
  {
    char tmp[10];
    sprintf(tmp, "%.1f", temp);              // 数值部分，如 "25.5"
    int wNum = textWidth(tmp);
    const int degW = 8;                       // 度数圆圈占位宽（含两侧间距）
    int wC = textWidth("C");
    int x0 = 180 - (wNum + degW + wC) / 2;

    gfx->setCursor(x0, 140);
    gfx->print(tmp);

    // 字体不含 ° 字形，手绘小圆圈作为度数符号（位于数值右上、C 之前）
    gfx->fillCircle(x0 + wNum + degW / 2, 128, 2, WHITE);

    gfx->setCursor(x0 + wNum + degW, 140);
    gfx->print("C");
  }

  // eCO2（CO2 框中心 180，水平居中）：预热期间显示 Preheating（灰色）
  if (!sensorReady)
  {
    gfx->setFont(&Orbitron_Bold_10);
    gfx->setTextColor(GRAY, BLACK);
    const char* s = "Preheating";
    tw = textWidth(s);
    gfx->setCursor(180 - tw / 2, 200);
    gfx->print(s);
    gfx->setTextColor(WHITE, BLACK);
    gfx->setFont(&Orbitron_Bold_20);
  }
  else if (!ens160Available)
  {
    gfx->setFont(&Orbitron_Bold_10);
    gfx->setTextColor(GRAY, BLACK);
    const char* s = "No Sensor";
    tw = textWidth(s);
    gfx->setCursor(180 - tw / 2, 200);
    gfx->print(s);
    gfx->setTextColor(WHITE, BLACK);
    gfx->setFont(&Orbitron_Bold_20);
  }
  else
  {
    // 数值与单位分开排版（-38）：原整串 "%dppm" 里数字与单位只隔 1px，看起来像单位压住数字。
    // 改为 16pt 数字 + 10pt 小字单位，中间固定留 4px，整组在 CO2 格内水平居中。
    gfx->setFont(&Orbitron_Bold_16);   // 16pt：最长 "5000" 约 56px，20pt 会顶到格子边
    sprintf(buf, "%d", eco2);
    int wNum  = textWidth(buf);

    gfx->setFont(&Orbitron_Bold_10);
    int wUnit = textWidth("ppm");
    const int CO2_GAP = 4;
    int x0 = 180 - (wNum + CO2_GAP + wUnit) / 2;

    gfx->setFont(&Orbitron_Bold_16);
    gfx->setCursor(x0, 200);
    gfx->print(buf);

    gfx->setFont(&Orbitron_Bold_10);
    gfx->setCursor(x0 + wNum + CO2_GAP, 200);   // 两个字体光标 y 都是基线，单位自然与数字底对齐
    gfx->print("ppm");

    drawCo2Bar();   // 等级变化时刷新色条高亮
  }
}

/* ============================ 番茄钟 ============================ */

/* 绘制番茄钟 UI（圆盘、刻度、标签） */
void drawTopLabel(const char* s, uint16_t color);   // 前向声明（定义在本函数之后）

void drawPomodoroUI()
{
  gfx->fillScreen(BLACK);

  int cx = 120 + rotOffsetX;
  int cy = 120;
  int r  = 110;  // 圈到屏边留白 10px（≈1.0mm，0.097mm/px）；再大就会压到屏幕边缘

  gfx->drawCircle(cx, cy, r, WHITE);

  // 60 个分钟刻度线
  for (int i = 0; i < 60; i++)
  {
    float a = i * 6.28318 / 60;

    gfx->drawLine(
      cx + cos(a) * (r - 4),
      cy + sin(a) * (r - 4),
      cx + cos(a) * (r - 12),
      cy + sin(a) * (r - 12),
      GRAY
    );
  }

  // 顶部标签：30 分钟为 FOCUS，5 分钟为 BREAK（按实测宽度居中，见 drawTopLabel）
  drawTopLabel(pomoIsFocus ? "FOCUS" : "BREAK", WHITE);

  // 版本水印（调试期用，稳定后可删除本段）：右下角 10pt 灰字
  gfx->setFont(&Orbitron_Bold_10);
  gfx->setTextColor(GRAY);
  int vw = textWidth(FW_TAG);
  gfx->setCursor(rotOffsetX + 240 - vw - 14, 232);
  gfx->print(FW_TAG);
}

/* 顶部居中标签：按 getTextBounds 实测宽度居中；超宽则降到 10pt，
 * 再把结果夹在可见窗口内（左右各留 20px），作为异常宽度的兜底。 */
void drawTopLabel(const char* s, uint16_t color)
{
  const int CX   = 120 + rotOffsetX;    // 屏中心（旋转 3 已由 rotOffsetX 补偿到可见区中心）
  const int SAFE = 170;                 // 16pt 允许的最大宽度，超出降 10pt

  int16_t  x1 = 0, y1 = 0;
  uint16_t w = 0, h = 0;

  gfx->setFont(&Orbitron_Bold_16);
  gfx->getTextBounds(s, 0, 0, &x1, &y1, &w, &h);
  if ((int)w > SAFE)                    // 16pt 放不下，降到 10pt 再测
  {
    gfx->setFont(&Orbitron_Bold_10);
    gfx->getTextBounds(s, 0, 0, &x1, &y1, &w, &h);
  }

  int x = CX - (int)w / 2 - x1;         // 减 x1：扣除字模左边界偏移，才是真正居中
  const int LEFT  = 20 + rotOffsetX;    // 可见窗口左缘 + 20px
  const int RIGHT = 220 + rotOffsetX;   // 可见窗口右缘 - 20px
  if (x < LEFT)              x = LEFT;
  if (x + (int)w > RIGHT)    x = RIGHT - (int)w;

  gfx->setTextColor(color);
  gfx->setCursor(x, 60);
  gfx->print(s);
}

/* 启动番茄钟：设置旋转/偏移、时长、类型并绘制 UI */
void startPomodoro(int minutes, uint8_t rot, bool isFocus)
{
  setRotationFix(rot);
  gfx->fillScreen(BLACK);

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

/* 绘制进度弧（双线，从 start 到 end） */
void drawArc(float start, float end)
{
  int cx = 120 + rotOffsetX;
  int cy = 120;
  int r  = 110;  // 圈到屏边留白 10px（≈1.0mm，0.097mm/px）；再大就会压到屏幕边缘

  for (float a = start; a < end; a += 0.02)
  {
    gfx->drawLine(
      cx + cos(a) * r, cy + sin(a) * r,
      cx + cos(a + 0.02) * r, cy + sin(a + 0.02) * r,
      ORANGE
    );

    gfx->drawLine(
      cx + cos(a) * (r - 3), cy + sin(a) * (r - 3),
      cx + cos(a + 0.02) * (r - 3), cy + sin(a + 0.02) * (r - 3),
      ORANGE
    );
  }
}

/* 计算中间时间的居中 X 坐标（MM:SS 关于圆心对称，冒号居中） */
void pomoTimePos(int minutes, int& minX, int& colX, int& secX)
{
  int cx = 120 + rotOffsetX;
  gfx->setFont(&Orbitron_Bold_40);
  int wMM = textWidth("00");
  int wCol = textWidth(":");
  const int GAP = 6;
  const int minuteWidth = textWidth(minutes >= 100 ? "000" : "00");
  colX = cx - wCol / 2 + (minuteWidth - wMM) / 2;
  minX = colX - GAP - minuteWidth;
  secX = colX + wCol + GAP;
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

  int cx = 120 + rotOffsetX;
  gfx->setFont(&Orbitron_Bold_16);
  int tw = textWidth(buf);

  gfx->fillRect(cx - 50, 170, 100, 25, BLACK);
  gfx->setTextColor(ORANGE);
  gfx->setCursor(cx - tw / 2, 185);
  gfx->print(buf);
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
    gfx->fillRect(70 + rotOffsetX, 170, 100, 25, BLACK);   // 清除 Running 文字与点
    gfx->fillRect(60 + rotOffsetX, 45, 120, 18, BLACK);    // 清除顶部 FOCUS/BREAK 标签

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
      ledcWriteTone(BUZZER_PIN, 3000);
      rgb.setPixelColor(0, 255, 120, 0);
      rgb.show();
      alertNext = millis() + BEEP_ON;
      alertState = 1;
      break;

    case 1:  // 滴1 关
      ledcWriteTone(BUZZER_PIN, 0);
      rgb.setPixelColor(0, 0, 0, 0);
      rgb.show();
      alertNext = millis() + GAP;
      alertState = 2;
      break;

    case 2:  // 滴2 开
      ledcWriteTone(BUZZER_PIN, 3000);
      rgb.setPixelColor(0, 255, 120, 0);
      rgb.show();
      alertNext = millis() + BEEP_ON;
      alertState = 3;
      break;

    default:  // 滴2 关（"等"）
      ledcWriteTone(BUZZER_PIN, 0);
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
    drawArc(prevAngle - 1.5708f, angle - 1.5708f);
    prevAngle = angle;
  }

  if (minutes != pMin || seconds != pSec)
  {
    int minX, colX, secX;
    pomoTimePos(minutes, minX, colX, secX);
    // 清除完整时间区，覆盖 100:00 -> 99:59 时位置变化，不碰圆盘边界。
    gfx->fillRect(28 + rotOffsetX, 104, 186, 40, BLACK);
    gfx->setFont(&Orbitron_Bold_40);
    gfx->setTextColor(WHITE);
    char buf[4]; // 最大分钟数 180，加上终止符共四字节。
    snprintf(buf, sizeof(buf), "%02d", minutes);
    gfx->setCursor(minX, 140);
    gfx->print(buf);
    gfx->setCursor(colX, 140);
    gfx->print(":");
    snprintf(buf, sizeof(buf), "%02d", seconds);
    gfx->setCursor(secX, 140);
    gfx->print(buf);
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

    int cx = 120 + rotOffsetX;
    gfx->setFont(&Orbitron_Bold_10);
    int tw = textWidth(runBuf);

    gfx->fillRect(cx - 50, 170, 100, 25, BLACK);
    gfx->setCursor(cx - tw / 2, 185);
    gfx->print(runBuf);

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
    uprightReturn.reset(); // 不能把读取失败期间累计为“稳定回正”。
    return;
  }

  // 原始轴向，不做整体取反：正位 ay≈-1g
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

  gRoll  = rollF;      // Web 显示：融合后的横滚角（左右翻）
  gPitch = pitchAccF;  // Web 显示：滤波后的俯仰角（前后翻）

  // 真正平放（屏幕朝上/下）→ 静音 CO2 报警蜂鸣（红灯仍闪烁）
  // 左右翻时 ax、ay 都接近 0，pitch 是无意义值，必须配合 lyingFlat 判断，否则左翻会误静音
  if (!buzzerMuted && lyingFlat && fabsf(pitchAccF) > 75.0f)
  {
    buzzerMuted = true;
    ledcWriteTone(BUZZER_PIN, 0);
    buzzEnd = 0;   // 同步清除待停止的非阻塞蜂鸣
  }

  // 单独计算有效回正：平放或甩动不结束倒计时，朝上配置时计时继续。
  const bool upright = !lyingFlat && fabsf(rollF) < TILT_OFF &&
                       fabsf(pitchAccF) < TILT_OFF && fabsf(aNorm - 1.0f) < 0.25f;
  const bool returnReady = uprightReturn.update(now, !dashboardMode && upright);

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

  // 连续稳定回正 500ms 才返回仪表盘；中途平放、晃动或采样中断会重新计时。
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
    ledcWriteTone(BUZZER_PIN, 0);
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
    drawValues();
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

  ledcAttach(BUZZER_PIN, 3000, 10);   // 蜂鸣器通道统一初始化一次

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
  applyLedConfig();            // 应用指示灯模式/颜色/亮度

  connectWiFi();               // 联网 + NTP

  initWebServer();             // 启动内置 Web 配置服务（配置热点模式下同样可用）

  if (apMode)
  {
    drawApHint();              // 热点模式：屏幕显示热点名与访问地址
  }
  else
  {
    xTaskCreate(weatherTask, "weather", 16384, NULL, 1, NULL);  // 天气放独立任务，避免阻塞 Web 响应；栈加大以容纳 TLS 握手

    drawStaticUI();            // 边框标签 + Connecting/Preheating 占位
    readAir();
    drawValues();              // 温度/湿度值 + CO2 区 Preheating

    drawWeather();             // 天气框显示 Connecting（首次获取在独立天气任务中完成）
  }

  // 看门狗：网络请求阻塞等导致 loop 卡死时自动复位恢复（60s 无喂狗触发）
  // 长退避(5s+10s)下单次天气/定位最多约 30s，60s 超时留足余量
  esp_task_wdt_config_t wdtCfg = {
    .timeout_ms = 60000,
    .idle_core_mask = 0,
    .trigger_panic = true,
  };
  esp_task_wdt_init(&wdtCfg);
  esp_task_wdt_add(NULL);      // 监控当前 loop 任务
}

/* ============================ 主循环 ============================ */

void loop()
{
  esp_task_wdt_reset();   // 喂狗

  beepUpdate();           // 到点关断非阻塞蜂鸣

  server.handleClient();   // 处理 Web 配置请求（配置热点模式下同样响应）

  // 运行中重连不清屏、不阻塞翻转检测和当前页面刷新。
  if (!apMode) pollWifiReconnect();

  if (apMode)
  {
    // 配置热点后台重连：每 30s 用已存凭据直连一次（不扫描，避免干扰 AP），成功即重启回正常流程
    if (cfgCnt > 0 && millis() - lastWifiReconnect > 30000)
    {
      lastWifiReconnect = millis();
      for (int i = 0; i < cfgCnt; i++)
      {
        if (cfgSSID[i].length() == 0) continue;
        WiFi.begin(cfgSSID[i].c_str(), cfgPass[i].c_str());   // AP 模式下 begin 会自动开 STA（AP_STA）
        unsigned long t = millis();
        while (millis() - t < 4000)
        {
          if (WiFi.status() == WL_CONNECTED)
          {
            Serial.println("[WiFi] 热点模式后台重连成功，重启进入正常流程");
            delay(300);
            ESP.restart();
          }
          server.handleClient();   // 等待期间继续响应配置页
          delay(100);
        }
      }
      Serial.println("[WiFi] 热点模式后台重连失败，30s 后再试");
    }
    delay(10);            // 配置热点模式：仅响应 Web 配置，不进入时钟/传感器流程
    return;
  }

  checkTilt();

  // 番茄钟模式
  if (pomoRunning)
  {
    updatePomodoro();
    return;
  }

  // 仪表盘模式
  updateClock();
  updateWifiStatus();

  // 检测就绪状态（预热完成 → 显示值；全部就绪 → 蜂鸣）
  checkReady();

  // 每 5 秒刷新一次传感器数据（温湿度立即读取，CO2 预热完成后读取）
  if (millis() - lastSensor > 5000)
  {
    lastSensor = millis();
    readAir();
    drawValues();
  }

  // 天气在独立任务中更新；数据就绪时重绘天气框（不阻塞 Web 响应）
  if (weatherDirty)
  {
    weatherDirty = false;
    drawWeather();
  }

  updateRGBDashboard();

  delay(10);   // 仪表盘模式轻量节流：降低 CPU 空转/功耗，不影响秒级刷新与 Web 响应
}