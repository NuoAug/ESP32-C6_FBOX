/***************************************************************************
 * 摇一摇抽奖机（Fanzhuanshizhong-Lottery）· 独立特殊版本
 * ---------------------------------------------------------------
 * 用现有 BMI160 加速度功能实现"摇一摇抽奖机"：
 *   - 摇动设备 触发抽奖，屏幕（/mirror 镜像）快速滚动随机数字 / 奖项并减速定格
 *   - 两种模式：随机数（支持 min/max）或 奖项列表（每行一项，Web 页编辑）
 *   - Web 配置页（Basic Auth）设置模式/范围/奖项 + WiFi 凭据 + 重启
 *   - RGB 灯态：待机青色呼吸 / 抽奖彩虹旋转 / 出奖金色慢闪 + 蜂鸣器提示
 *
 * 屏幕：物理屏损坏，改用 240×240 RGB565 内存画布（Arduino_Canvas），
 *       通过 HTTP /mirror 镜像到浏览器查看（/screen 返回帧缓冲）。
 *
 * 硬件：ESP32-C6 + BMI160(加速度) + WS2812 + 无源蜂鸣器。
 * GPIO：SDA=GPIO2 / SCL=GPIO1（BMI160 共用 I2C 总线）。
 ***************************************************************************/

/* ============================ 库包含 ============================ */
#include <WiFi.h>
#include <Wire.h>
#include <Arduino_GFX_Library.h>
#include <Adafruit_NeoPixel.h>
#include <Preferences.h>
#include <WebServer.h>
#include <ESPmDNS.h>
#include <math.h>
#include <mbedtls/base64.h>
#include "esp_task_wdt.h"

#include "Orbitron_Bold_40.h"
#include "Orbitron_Bold_20.h"
#include "Orbitron_Bold_16.h"
#include "Orbitron_Bold_10.h"

/* ============================ 颜色定义（RGB565） ============================ */
#define BLACK  0x0000
#define WHITE  0xFFFF
#define CYAN   0x07FF
#define GREEN  0x07E0
#define YELLOW 0xFFE0
#define ORANGE 0xFD20
#define RED    0xF800
#define GRAY   0x8410
#define GOLD   0xFEA0

/* ============================ 引脚定义 ============================ */
#define RGB_PIN    8
#define BUZZER_PIN 12
#define SDA_PIN    2      /* 2026-10-06 接线：SCL=GPIO1 / SDA=GPIO2 */
#define SCL_PIN    1

/* ============================ 默认 WiFi 凭据 ============================ */
const char* DEFAULT_SSIDS[] = { "諾", "D207", "WDF😨" };
const char* DEFAULT_PASSWORDS[] = { "Nuo_Aug0814", "Qwe123456", "KSKBLZDJD" };
const int   DEFAULT_WIFI_COUNT  = 3;

/* ============================ 驱动 / 传感器对象 ============================ */
/* 屏幕已损坏：240×240 RGB565 内存画布，经 /mirror 镜像到浏览器。 */
Arduino_Canvas* gfx = new Arduino_Canvas(240, 240, nullptr, 0, 0, 0);
Adafruit_NeoPixel rgb(1, RGB_PIN, NEO_GRB + NEO_KHZ800);

int16_t imu[3];                  // 加速度原始数据（imu[0..2]=LSB，±2g → 16384 LSB/g）
long    accOff[3] = {0, 0, 0};   // 加速度零点校准偏移（上电静置采样）

/* ============================ BMI160 手动 I2C 驱动 ============================
 * 弃用 DFRobot_BMI160 库：其全局对象构造会在 setup 前 Wire.begin()，把总线
 * 锁定在 ESP32-C6 默认引脚 GPIO23/22，随后 Wire.begin(2,1) 被核心跳过。
 * 手动驱动仅读写寄存器，不再劫持总线。
 */
#define BMI160_ADDR 0x69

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

/* 读取加速度原始值（±2g → 16384 LSB/g）；失败返回 false（保留旧值） */
bool readAccelRaw()
{
  Wire.beginTransmission(BMI160_ADDR);
  Wire.write(0x12);   // ACC_DATA_X_LSB
  Wire.endTransmission(false);
  Wire.requestFrom(BMI160_ADDR, 6);
  if (Wire.available() < 6) return false;

  uint8_t xl = Wire.read(), xh = Wire.read();
  uint8_t yl = Wire.read(), yh = Wire.read();
  uint8_t zl = Wire.read(), zh = Wire.read();

  imu[0] = (int16_t)((xh << 8) | xl);
  imu[1] = (int16_t)((yh << 8) | yl);
  imu[2] = (int16_t)((zh << 8) | zl);
  return true;
}

/* 初始化 BMI160：读 CHIP_ID(0xD1) → 软复位(0xB6) → 加速度正常模式 */
bool bmi160Init()
{
  byte id = readBMI160(0x00);
  if (id != 0xD1)
  {
    Serial.printf("[BMI160] CHIP_ID=0x%02X, init FAILED\n", id);
    return false;
  }
  writeBMI160(0x7E, 0xB6);   // 软复位
  delay(100);
  writeBMI160(0x7E, 0x11);   // 加速度计正常模式
  delay(100);
  Serial.println("[BMI160] init OK (CHIP_ID=0xD1)");
  return true;
}

/* 加速度零点校准：设备静置时采样 50 次取平均作为 offset */
void calibrateAccel()
{
  long sx = 0, sy = 0, sz = 0;
  const int N = 50;
  for (int k = 0; k < N; k++)
  {
    if (readAccelRaw()) { sx += imu[0]; sy += imu[1]; sz += imu[2]; }
    delay(10);
  }
  accOff[0] = sx / N;
  accOff[1] = sy / N;
  accOff[2] = sz / N;
  Serial.printf("[BMI160] accel offset: %ld %ld %ld (静置采样 %d 次)\n", accOff[0], accOff[1], accOff[2], N);
}

/* ============================ 配置热点（连不上 WiFi 时） ============================ */
const char* AP_SSID = "FlipClock-Setup";
bool apMode = false;
unsigned long lastWifiReconnect = 0;

String cfgSSID[5], cfgPass[5];
int    cfgCnt = 0;
int    visibleIdx[5];
int    visibleRssi[5];

static int textWidth(const char* s);   // 前向声明

/* ============================ 抽奖状态 ============================ */
enum LotState { S_IDLE, S_SPINNING, S_RESULT };
LotState lotState = S_IDLE;

int  lotMode = 0;          // 0=随机数 1=奖项列表
int  randMin = 1;          // 随机数模式下限
int  randMax = 100;        // 随机数模式上限
String awards[16];         // 奖项列表（最多 16 项）
int  awardCnt = 0;         // 奖项条数

long curVal = 0;           // 当前滚动显示的候选：数值模式=数值；奖项模式=awardIndex
long resultVal = 0;        // 定格结果（同上）

unsigned long spinStart = 0;   // 开始滚动时刻
unsigned long nextSwitch = 0;  // 下次切换候选时刻
uint16_t spinInterval = 60;    // 候选切换间隔（ms），随时间增大实现减速
unsigned long resultStart = 0; // 结果展示开始时刻（用于自动回待机）

const unsigned long T_SPIN = 2600UL;   // 滚动总时长
const unsigned long T_RESULT = 10000UL; // 结果展示时长，之后自动回待机

/* ============================ 可配置项（NVS） ============================ */
char hostname[32]  = "Clock";
char accessKey[24] = "123456";

WebServer server(80);

/* ============================ 定时态 ============================ */
unsigned long lastTiltRead = 0;   // 摇动检测节流
unsigned long lastRGB = 0;
unsigned long rebootAt = 0;       // 延迟重启时刻（0=无），保存后先跳过渡页再重启
int  breathe = 0;
bool breatheDir = true;
unsigned long buzzEnd = 0;

/* ============================ 工具函数 ============================ */

/* 文本像素宽度：Arduino_Canvas 继承 Arduino_GFX，无 textWidth()，用 getTextBounds() */
static int textWidth(const char* s)
{
  int16_t x1, y1;
  uint16_t w, h;
  gfx->getTextBounds(s, 0, 0, &x1, &y1, &w, &h);
  return (int)w;
}

/* 蜂鸣器：非阻塞发声。beep 设置音调与截止时刻，beepUpdate 在 loop 中到点关断。 */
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

/* ============================ 配置读取（NVS） ============================ */
void loadConfig()
{
  // 抽奖配置
  Preferences pl;
  pl.begin("lot", false);
  lotMode = pl.getInt("mode", 0);
  randMin = pl.getInt("rmin", 1);
  randMax = pl.getInt("rmax", 100);
  String aw = pl.getString("awards", "");
  pl.end();

  awardCnt = 0;
  int st = 0;
  for (int i = 0; i <= aw.length() && awardCnt < 16; i++)
  {
    if (i == aw.length() || aw.charAt(i) == '\n')
    {
      String item = aw.substring(st, i);
      item.trim();
      if (item.length() > 0) awards[awardCnt++] = item;
      st = i + 1;
    }
  }
  if (awardCnt == 0) { awards[0] = "First"; awards[1] = "Second"; awards[2] = "Lucky"; awardCnt = 3; }
  if (randMin < 1) randMin = 1;
  if (randMax < randMin) randMax = randMin;

  // 系统配置
  Preferences ph;
  ph.begin("sys", false);
  if (!ph.isKey("host")) ph.putString("host", "Clock");
  ph.getString("host", "Clock").toCharArray(hostname, sizeof(hostname));
  if (!ph.isKey("akey")) ph.putString("akey", "123456");
  ph.getString("akey", "123456").toCharArray(accessKey, sizeof(accessKey));
  ph.end();
}

/* ============================ WiFi ============================ */
void drawWifiCard(int i, int total, const char* state)
{
  gfx->fillScreen(BLACK);
  gfx->setFont(&Orbitron_Bold_16);
  gfx->setTextColor(ORANGE);
  int tw = textWidth("WiFi Connecting");
  gfx->setCursor(120 - tw / 2, 60);
  gfx->print("WiFi Connecting");
  gfx->setFont(&Orbitron_Bold_10);
  gfx->setTextColor(WHITE);
  char buf[64];
  snprintf(buf, sizeof(buf), "[%d/%d]  %s", i, total, state);
  tw = textWidth(buf);
  gfx->setCursor(120 - tw / 2, 110);
  gfx->print(buf);
  gfx->fillRect(40, 150, 160, 4, BLACK);
  gfx->fillRect(40, 150, (int)((long)160 * i / total), 4, CYAN);
  gfx->flush();
}

bool wifiTryGroup(int i, int total, int waitMs)
{
  drawWifiCard(i, total, "Connecting...");
  WiFi.disconnect();
  delay(120);
  WiFi.begin(cfgSSID[i].c_str(), cfgPass[i].c_str());
  unsigned long st = millis();
  while (millis() - st < (unsigned long)waitMs)
  {
    esp_task_wdt_reset();
    wl_status_t s = WiFi.status();
    if (s == WL_CONNECTED)
    {
      drawWifiCard(i, total, "Connected");
      return true;
    }
    if (s == WL_CONNECT_FAILED || s == WL_NO_SSID_AVAIL) { delay(50); return false; }
    delay(50);
  }
  return false;
}

int buildVisibleList()
{
  int n = WiFi.scanNetworks(false, true);
  int vcnt = 0;
  for (int i = 0; i < cfgCnt; i++)
  {
    for (int j = 0; j < n; j++)
    {
      if (WiFi.SSID(j) == cfgSSID[i]) { visibleIdx[vcnt] = i; visibleRssi[vcnt] = WiFi.RSSI(j); vcnt++; break; }
    }
  }
  for (int a = 0; a < vcnt - 1; a++)   // 按信号强度降序（冒泡）
    for (int b = 0; b < vcnt - 1 - a; b++)
      if (visibleRssi[b] < visibleRssi[b + 1]) { int t = visibleIdx[b]; visibleIdx[b] = visibleIdx[b + 1]; visibleIdx[b + 1] = t; t = visibleRssi[b]; visibleRssi[b] = visibleRssi[b + 1]; visibleRssi[b + 1] = t; }
  return vcnt;
}

String connectWiFi()
{
  Preferences pw;
  pw.begin("wifi", false);
  cfgCnt = pw.getInt("cnt", 0);
  for (int i = 0; i < cfgCnt && i < 5; i++)
  {
    char k[16];
    sprintf(k, "ssid%d", i); cfgSSID[i] = pw.getString(k, "");
    sprintf(k, "pass%d", i); cfgPass[i] = pw.getString(k, "");
  }
  pw.end();

  if (cfgCnt == 0)   // 首次无配置：回退默认
    for (int i = 0; i < DEFAULT_WIFI_COUNT; i++) { cfgSSID[i] = DEFAULT_SSIDS[i]; cfgPass[i] = DEFAULT_PASSWORDS[i]; cfgCnt = DEFAULT_WIFI_COUNT; }

  int vcnt = buildVisibleList();
  const unsigned long totalBudget = 5000UL;
  unsigned long start = millis();

  for (int k = 0; k < vcnt && (long)(millis() - start) < totalBudget; k++)
  {
    int jr = visibleIdx[k];
    if (wifiTryGroup(jr, cfgCnt, 2000)) return cfgSSID[jr];
  }
  for (int k = 0; k < cfgCnt; k++)
  {
    bool already = false;
    for (int v = 0; v < vcnt; v++) if (visibleIdx[v] == k) { already = true; break; }
    if (already) continue;
    if ((long)(millis() - start) >= totalBudget) break;
    if (wifiTryGroup(k, cfgCnt, 2000)) return cfgSSID[k];
  }

  openAp();
  return "";
}

void openAp()
{
  apMode = true;
  WiFi.softAP(AP_SSID, NULL);
  drawApHint();
}

void drawApHint()
{
  gfx->fillScreen(BLACK);
  gfx->setFont(&Orbitron_Bold_16);
  gfx->setTextColor(CYAN);
  int tw = textWidth("SETUP");
  gfx->setCursor(120 - tw / 2, 60);
  gfx->print("SETUP");
  gfx->setFont(&Orbitron_Bold_10);
  gfx->setTextColor(WHITE);
  char buf[48];
  snprintf(buf, sizeof(buf), "WiFi: %s", AP_SSID);
  tw = textWidth(buf); gfx->setCursor(120 - tw / 2, 100); gfx->print(buf);
  snprintf(buf, sizeof(buf), "Open: http://192.168.4.1");
  tw = textWidth(buf); gfx->setCursor(120 - tw / 2, 125); gfx->print(buf);
  gfx->flush();
}

/* ============================ 摇一摇检测 ============================ */
bool detectShake()
{
  static long prevMag = 0;
  static int hits = 0;
  static unsigned long winStart = 0;
  bool first = (prevMag == 0);

  if (readAccelRaw())
  {
    long x = imu[0] - accOff[0], y = imu[1] - accOff[1], z = imu[2] - accOff[2];
    long mag = (long)sqrt((double)x * x + (double)y * y + (double)z * z);
    long d = prevMag - mag; if (d < 0) d = -d;
    prevMag = mag;

    if (!first)
    {
      if (d > 5000) hits++;              // 相邻两次幅值变化 > ~0.3g 记为一次冲击
      if (millis() - winStart >= 500)    // 500ms 窗口
      {
        bool trig = (hits >= 3);         // 窗口内 ≥3 次冲击 → 判定摇动
        hits = 0;
        winStart = millis();
        if (trig) { prevMag = 0; return true; }
      }
    }
    else { winStart = millis(); }
  }
  return false;
}

/* ============================ 抽奖逻辑 ============================ */
long rollOne()
{
  if (lotMode == 0)   // 随机数
  {
    if (randMax <= randMin) return randMin;
    return randMin + random(randMax - randMin + 1);
  }
  // 奖项列表
  if (awardCnt <= 0) return 0;
  return random(awardCnt);
}

void triggerLottery()
{
  lotState = S_SPINNING;
  resultVal = rollOne();       // 预先定好最终结果，滚动用随机候选
  curVal = resultVal;
  spinStart = millis();
  nextSwitch = millis() + 60;
  spinInterval = 60;
  beep(1800, 60);
  Serial.printf("[Lot] drawing... result=%ld\n", resultVal);
}

/* 绘制一行大字（数字或奖项文本），水平居中 */
void drawBigText(const char* s, const GFXfont* font, uint16_t color, uint16_t bg, int y)
{
  gfx->setFont(font);
  gfx->setTextColor(color, bg);
  int tw = textWidth(s);
  gfx->setCursor(120 - tw / 2, y);
  gfx->print(s);
}

/* 绘制当前候选 */
void drawCandidate()
{
  gfx->fillScreen(BLACK);   // 滚动前清屏，避免旧数字/文字叠加成花屏
  char buf[40];
  if (lotMode == 0)
  {
    snprintf(buf, sizeof(buf), "%ld", curVal);
    drawBigText(buf, &Orbitron_Bold_40, CYAN, BLACK, 88);
  }
  else
  {
    const char* a = (curVal >= 0 && curVal < awardCnt) ? awards[curVal].c_str() : "";
    // 40pt 字体仅含数字字形，奖项文本须用 20pt（超长退 10pt）
    const GFXfont* F = textWidth(a) > 200 ? &Orbitron_Bold_10 : &Orbitron_Bold_20;
    drawBigText(a, F, CYAN, BLACK, 88);
  }
  gfx->flush();
}

void drawIdle()
{
  gfx->fillScreen(BLACK);
  gfx->setFont(&Orbitron_Bold_20);
  gfx->setTextColor(WHITE);
  int tw = textWidth("SHAKE");
  gfx->setCursor(120 - tw / 2, 74);
  gfx->print("SHAKE");
  gfx->setFont(&Orbitron_Bold_16);
  gfx->setTextColor(CYAN);
  tw = textWidth("TO DRAW");
  gfx->setCursor(120 - tw / 2, 108);
  gfx->print("TO DRAW");
  gfx->setFont(&Orbitron_Bold_10);
  gfx->setTextColor(GRAY);
  const char* hint = (lotMode == 0) ? "Random: %d ~ %d" : "Awards: %d items";
  char buf[40];
  if (lotMode == 0) snprintf(buf, sizeof(buf), hint, randMin, randMax);
  else snprintf(buf, sizeof(buf), hint, awardCnt);
  tw = textWidth(buf);
  gfx->setCursor(120 - tw / 2, 150);
  gfx->print(buf);
  gfx->flush();
}

void drawResult()
{
  gfx->fillScreen(BLACK);
  gfx->setFont(&Orbitron_Bold_16);
  gfx->setTextColor(GOLD);
  int tw = textWidth("RESULT");
  gfx->setCursor(120 - tw / 2, 56);
  gfx->print("RESULT");

  char buf[40];
  if (lotMode == 0)
  {
    snprintf(buf, sizeof(buf), "%ld", resultVal);
    drawBigText(buf, &Orbitron_Bold_40, GOLD, BLACK, 104);
  }
  else
  {
    const char* a = (resultVal >= 0 && resultVal < awardCnt) ? awards[resultVal].c_str() : "";
    const GFXfont* F = textWidth(a) > 200 ? &Orbitron_Bold_10 : &Orbitron_Bold_20;
    drawBigText(a, F, GOLD, BLACK, 104);
  }
  gfx->setFont(&Orbitron_Bold_10);
  gfx->setTextColor(GRAY);
  const char* again = "SHAKE AGAIN";
  tw = textWidth(again);
  gfx->setCursor(120 - tw / 2, 178);
  gfx->print(again);
  gfx->flush();
}

void updateLottery()
{
  if (lotState == S_SPINNING)
  {
    unsigned long now = millis();
    if (now >= nextSwitch)
    {
      unsigned long prog = now - spinStart;
      float t = (float)prog / (float)T_SPIN;
      if (t > 1.0f) t = 1.0f;
      spinInterval = (uint16_t)(60 + (int)(t * 340));   // 60 → 400ms 减速
      nextSwitch = now + spinInterval;

      if (t >= 1.0f)
      {
        curVal = resultVal;
        drawResult();
        lotState = S_RESULT;
        resultStart = millis();
        beep(2400, 90);
        Serial.printf("[Lot] finished=%ld\n", resultVal);
      }
      else
      {
        curVal = rollOne();   // 滚动用随机候选（不改变 resultVal）
        drawCandidate();
      }
    }
  }
  // S_RESULT：结果展示 T_RESULT 毫秒后自动回到待机（摇动可随时触发新一轮）
  if (lotState == S_RESULT && millis() - resultStart >= T_RESULT)
  {
    lotState = S_IDLE;
    drawIdle();
    Serial.printf("[Lot] back to idle\n");
  }
}

/* ============================ 抽奖待机/滚动/出奖 RGB ============================ */
void updateRGB()
{
  if (lotState == S_RESULT)
  {
    if (millis() - lastRGB >= 250)   // 出奖金色慢闪（250ms 切换）
    {
      lastRGB = millis();
      static bool s = false;
      s = !s;
      if (s) rgb.setPixelColor(0, 255, 210, 0);
      else  rgb.setPixelColor(0, 0, 0, 0);
      rgb.show();
    }
    return;
  }

  if (millis() - lastRGB < 20) return;
  lastRGB = millis();

  if (lotState == S_IDLE)
  {
    if (breatheDir) breathe++; else breathe--;
    if (breathe > 120) breatheDir = false;
    if (breathe < 10)  breatheDir = true;
    rgb.setPixelColor(0, 0, breathe, breathe);   // 待机青色呼吸
  }
  else
  {
    static int hue = 0;
    rgb.setPixelColor(0, rgb.ColorHSV(hue * 256));  // 抽奖彩虹旋转
    hue += 5; if (hue > 65535) hue = 0;
  }
  rgb.show();
}

/* ============================ Web ============================ */
String base64Encode(const String& s)
{
  size_t olen = 0;
  mbedtls_base64_encode(NULL, 0, &olen, (const unsigned char*)s.c_str(), s.length());
  char* buf = (char*)malloc(olen);
  if (!buf) return String();
  mbedtls_base64_encode((unsigned char*)buf, olen, &olen, (const unsigned char*)s.c_str(), s.length());
  String out(buf, olen);
  free(buf);
  return out;
}

bool webAuthOK()
{
  if (accessKey[0] == '\0') return true;   // 空口令 = 免密
  if (!server.authenticate("admin", accessKey))
  {
    server.requestAuthentication(BASIC_AUTH, "Lottery Config");
    return false;
  }
  return true;
}

String htmlEscape(String s)
{
  s.replace("&", "&amp;");
  s.replace("<", "&lt;");
  s.replace(">", "&gt;");
  s.replace("\"", "&quot;");
  return s;
}

String sanitizeHostname(String s)
{
  String out;
  for (int i = 0; i < (int)s.length() && out.length() < 30; i++)
  {
    char c = s.charAt(i);
    if (isalnum(c) || c == '-') out += c;
  }
  if (out.length() == 0) out = "Clock";
  return out;
}

void handleRoot()
{
  if (!webAuthOK()) return;

  Preferences pw; pw.begin("wifi", false);
  int cnt = pw.getInt("cnt", 0);

  String html = "<!DOCTYPE html><html lang='zh-CN'><head><meta charset='utf-8'>"
    "<meta name='viewport' content='width=device-width,initial-scale=1'>"
    "<title>摇一摇抽奖机 · 配置</title><style>"
    ":root{--bg:#faf7f1;--bg-2:#f3ede2;--fg:#3b3025;--muted:#8a7d6b;--line:#ece4d3;--line-soft:#e3d9c4;--card:#fffdf9;--ac:#d97706;--ac2:#b45309;--acsoft:rgba(217,119,6,.15);--glow:#f6e9d4}"
    "*{box-sizing:border-box}html,body{margin:0;padding:0}"
    "body{font-family:system-ui,-apple-system,'Segoe UI',Roboto,sans-serif;background:radial-gradient(900px 460px at 15% -10%,var(--glow) 0%,transparent 60%),radial-gradient(800px 460px at 105% 108%,var(--glow) 0%,transparent 55%),var(--bg);color:var(--fg);min-height:100vh;line-height:1.5;padding:20px;display:flex;flex-direction:column;align-items:center}"
    ".wrap{width:100%;max-width:880px}"
    ".top{display:flex;align-items:center;justify-content:space-between;gap:12px;flex-wrap:wrap;margin-bottom:16px}"
    "h1{font-size:20px;margin:0}"
    ".sub{color:var(--muted);font-size:12.5px;margin:2px 0 0}"
    ".right{display:flex;align-items:center;gap:10px;flex-wrap:wrap}"
    ".link{display:inline-flex;align-items:center;font-size:12.5px;font-weight:600;color:var(--ac2);background:var(--card);border:1px solid var(--line);border-radius:11px;padding:8px 14px;text-decoration:none}"
    ".flash-btn{font-size:12.5px;font-weight:600;color:#ef4444;background:var(--card);border:1px solid var(--line);border-radius:11px;padding:8px 14px;cursor:pointer}"
    ".flash-btn:hover{color:#fff;background:#ef4444;border-color:#ef4444}"
    ".card{background:var(--card);border:1px solid var(--line);border-radius:14px;padding:18px 20px;margin-bottom:14px;box-shadow:0 12px 30px -26px rgba(59,48,37,.6)}"
    ".card h2{font-size:15px;margin:0 0 4px;font-weight:700;display:flex;align-items:center;gap:9px}"
    ".card h2 .bar{width:7px;height:16px;border-radius:4px;background:var(--ac);flex:none}"
    ".card .lead{font-size:12px;color:var(--muted);margin:0 0 14px}"
    "label{display:block;font-size:12.5px;color:var(--muted);margin:0 0 6px}"
    "input,textarea{width:100%;padding:11px 12px;box-sizing:border-box;border:1px solid var(--line-soft);border-radius:9px;background:var(--card);color:var(--fg);font-size:15px;font-family:inherit}"
    "input:focus,textarea:focus{outline:none;border-color:var(--ac2);box-shadow:0 0 0 3px var(--acsoft)}"
    "textarea{height:120px;resize:vertical}"
    ".grid{display:flex;gap:12px}.grid>div{flex:1;min-width:0}"
    ".mode{display:flex;gap:12px;margin-bottom:8px}"
    ".mode label{flex:1;display:flex;align-items:center;gap:8px;color:var(--fg);font-size:13.5px;font-weight:600;margin:0;border:1px solid var(--line);border-radius:10px;padding:12px;cursor:pointer;background:var(--bg-2)}"
    ".mode input{width:auto;margin:0}"
    ".mode label:has(input:checked){border-color:var(--ac2);background:var(--acsoft);box-shadow:0 0 0 1px var(--ac2) inset}"
    ".wrow{border:1px solid var(--line);border-radius:12px;padding:11px 14px;background:var(--bg-2);margin-bottom:10px}"
    ".wgrid{display:grid;grid-template-columns:1fr 1fr;gap:12px}"
    ".save{background:linear-gradient(135deg,#d97706,#f59e0b);color:#fff;border:0;border-radius:12px;padding:14px;font-size:16px;font-weight:700;cursor:pointer;width:100%}"
    "@media (max-width:560px){.grid{flex-direction:column}}"
    "@media (max-width:760px){.top{flex-direction:column}.wgrid{grid-template-columns:1fr}}"
    "</style></head><body><div class='wrap'>"
    "<div class='top'><div><h1>摇一摇抽奖机 · 配置</h1><p class='sub'>摇动设备触发抽奖 · 屏幕经浏览器镜像查看</p></div>"
    "<div class='right'><a class='link' href='/mirror'>打开抽奖画面</a>"
    "<button type='button' class='flash-btn' onclick='doReboot()'>重启</button></div></div>"
    "<form method='post' action='/save'>"

    "<div class='card'><h2><span class='bar'></span>抽奖方式</h2><p class='lead'>选择抽奖内容类型。</p>"
    "<div class='mode'>"
    "<label class='mode-lab' data-m='0'><input type='radio' name='mode' value='0'" + String(lotMode == 0 ? " checked" : "") + "> 随机数字</label>"
    "<label class='mode-lab' data-m='1'><input type='radio' name='mode' value='1'" + String(lotMode == 1 ? " checked" : "") + "> 奖项列表</label>"
    "</div>"
    "<div class='grid' id='numgrid' style='" + String(lotMode == 1 ? "display:none" : "") + "'><div><label>最小值</label><input name='rmin' type='number' value='" + String(randMin) + "'></div><div><label>最大值</label><input name='rmax' type='number' value='" + String(randMax) + "'></div></div>"
    "<div id='awgrid' style='" + String(lotMode == 0 ? "display:none" : "") + "'><label>奖项列表（每行一项，建议用英文）</label>";

  String awStr;
  for (int i = 0; i < awardCnt; i++) { if (i) awStr += "\n"; awStr += awards[i]; }
  html += "<textarea name='awards'>" + htmlEscape(awStr) + "</textarea></div>"
    "</div>"

    "<div class='card'><h2><span class='bar'></span>设备名称（mDNS）</h2><p class='lead'>浏览器访问 http://&lt;设备名&gt;.local/ 打开本页。</p>"
    "<div><label>设备名称（仅字母 / 数字 / 连字符）</label><input name='host' value='" + htmlEscape(String(hostname)) + "'></div></div>"

    "<div class='card'><h2><span class='bar'></span>WiFi 凭据</h2><div>";

  for (int i = 0; i < 5; i++)
  {
    char k[16];
    String ssid, pass;
    if (i < cnt)
    {
      sprintf(k, "ssid%d", i); ssid = htmlEscape(pw.getString(k, ""));
      sprintf(k, "pass%d", i); pass = htmlEscape(pw.getString(k, ""));
    }
    html += "<div class='wrow'><div class='wgrid'>"
          "<div><label>SSID #" + String(i + 1) + "</label><input name='ssid" + String(i) + "' value='" + ssid + "'></div>"
          "<div><label>密码</label><input name='pass" + String(i) + "' type='password' value='" + pass + "'></div>"
          "</div></div>";
  }
  pw.end();

  html += "</div></div>"
    "<button type='submit' class='save'>保存并重启</button></form></div>"
    "<script>"
    "var radios=document.querySelectorAll('input[name=mode]');"
    "function sync(){var n=document.querySelector('input[name=mode]:checked').value;"
    "document.getElementById('numgrid').style.display=(n=='0'?'':'none');"
    "document.getElementById('awgrid').style.display=(n=='1'?'':'none');}"
    "for(var i=0;i<radios.length;i++){radios[i].onchange=sync;}"
    "sync();"
    "function doReboot(){if(!confirm('确定要重启设备吗？'))return;location.href='/reboot';}"
    "</script></body></html>";

  server.send(200, "text/html", html);
}

void handleSave()
{
  if (!webAuthOK()) return;

  Preferences pl;
  pl.begin("lot", false);
  int m = server.arg("mode").toInt();
  if (m != 0 && m != 1) m = lotMode;
  lotMode = m;
  pl.putInt("mode", lotMode);

  int r1 = server.arg("rmin").toInt();
  int r2 = server.arg("rmax").toInt();
  if (r1 < 1) r1 = 1;
  if (r2 < r1) r2 = r1;
  randMin = r1; randMax = r2;
  pl.putInt("rmin", randMin);
  pl.putInt("rmax", randMax);

  String aw = server.arg("awards");
  pl.putString("awards", aw);
  pl.end();

  // 立即更新内存奖项列表（无需重启即可生效的配置）
  awardCnt = 0;
  int st = 0;
  for (int i = 0; i <= aw.length() && awardCnt < 16; i++)
  {
    if (i == aw.length() || aw.charAt(i) == '\n')
    {
      String it = aw.substring(st, i);
      it.trim();
      if (it.length() > 0) awards[awardCnt++] = it;
      st = i + 1;
    }
  }
  if (awardCnt == 0) { awards[0] = "First"; awards[1] = "Second"; awards[2] = "Lucky"; awardCnt = 3; }

  // 设备名称
  String h = sanitizeHostname(server.arg("host"));
  h.toCharArray(hostname, sizeof(hostname));
  Preferences ph;
  ph.begin("sys", false);
  ph.putString("host", hostname);
  ph.end();

  // WiFi 凭据
  Preferences pw;
  pw.begin("wifi", false);
  String ssids[5], passes[5];
  int newCnt = 0;
  for (int i = 0; i < 5; i++)
  {
    String s = server.arg("ssid" + String(i));
    s.trim();
    if (s.length() > 0 && newCnt < 5) { ssids[newCnt] = s; passes[newCnt] = server.arg("pass" + String(i)); newCnt++; }
  }
  pw.putInt("cnt", newCnt);
  for (int i = 0; i < 5; i++)
  {
    char k[16];
    sprintf(k, "ssid%d", i); if (i < newCnt) pw.putString(k, ssids[i]); else pw.remove(k);
    sprintf(k, "pass%d", i); if (i < newCnt) pw.putString(k, passes[i]); else pw.remove(k);
  }
  pw.end();

  server.sendHeader("Location", "/saved?from=save", true);
  server.send(303, "text/html", "");
  rebootAt = millis() + 3000;   // 延迟重启，先让浏览器跳转到 /saved 过渡页
}

/* 保存/重启成功后的过渡页：轮询检测设备恢复，自动跳回配置页 */
void handleSaved()
{
  String html = R"RAW(<!DOCTYPE html><html lang="zh-CN"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>__T__ · 摇一摇抽奖机</title>
<style>
*{box-sizing:border-box}html,body{margin:0;padding:0}
body{font-family:system-ui,-apple-system,'Segoe UI',Roboto,sans-serif;background:#faf7f1;color:#3b3025;min-height:100vh;display:flex;align-items:center;justify-content:center;padding:20px}
.card{background:#fffdf9;border:1px solid #ece4d3;border-radius:16px;padding:44px;text-align:center;box-shadow:0 20px 50px -30px rgba(59,48,37,.5);max-width:420px;width:100%}
.ico{font-size:46px;line-height:1;margin-bottom:16px}
h1{font-size:20px;margin:0 0 8px;font-weight:700}
p{font-size:14px;color:#8a7d6b;margin:0 0 24px;line-height:1.6}
.dots{display:inline-flex;gap:7px}
.dots i{width:8px;height:8px;border-radius:50%;background:#d97706;animation:b 1.1s infinite ease-in-out}
.dots i:nth-child(2){animation-delay:.15s}.dots i:nth-child(3){animation-delay:.3s}
@keyframes b{0%,80%,100%{opacity:.2;transform:translateY(0)}40%{opacity:1;transform:translateY(-3px)}}
</style></head><body>
<div class="card"><div class="ico">&#10003;</div><h1>__H__</h1><p>__P__</p><div class="dots"><i></i><i></i><i></i></div></div>
<script>
setTimeout(function(){(function poll(){fetch('/',{cache:'no-store'}).then(function(r){if(r.ok){location.href='/';}else{setTimeout(poll,1500);}}).catch(function(){setTimeout(poll,1500);});})();},1500);
</script>
</body></html>)RAW";
  bool isReboot = (server.arg("from") == "reboot");
  html.replace("__T__", isReboot ? "设备重启中" : "保存成功");
  html.replace("__H__", isReboot ? "设备正在重启" : "设置已保存");
  html.replace("__P__", isReboot ? "已收到重启指令，恢复后将自动返回配置页…" : "设备正在重启，恢复后将自动返回配置页…");
  server.send(200, "text/html", html);
}

void handleReboot()
{
  if (!webAuthOK()) return;
  server.sendHeader("Location", "/saved?from=reboot", true);
  server.send(303, "text/html", "");
  rebootAt = millis() + 3000;
}

/* 原始 RGB565 帧（供 /mirror 页轮询） */
void handleScreen()
{
  uint16_t* fb = gfx->getFramebuffer();
  if (!fb) { server.send(500, "text/plain", "framebuffer unavailable"); return; }
  const size_t len = 240 * 240 * 2;
  server.setContentLength(len);
  server.send(200, "application/octet-stream", "");
  server.sendContent((const char*)fb, len);
}

/* 屏幕镜像页：浏览器轮询 /screen，转为 canvas 实时渲染 */
void handleMirror()
{
  String html = R"RAW(<!DOCTYPE html><html lang="zh-CN"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>摇摇抽奖 · 屏幕镜像</title>
<style>
*{box-sizing:border-box}html,body{margin:0;padding:0}
body{font-family:system-ui,-apple-system,'Segoe UI',Roboto,sans-serif;background:#0e0f13;color:#e8e6e1;min-height:100vh;display:flex;flex-direction:column;align-items:center;justify-content:center;gap:16px;padding:24px}
h1{font-size:17px;margin:0;font-weight:600;color:#c9c5bd}
.hint{font-size:12.5px;color:#7b7880;margin:0}
.stage{background:#000;border-radius:18px;padding:14px;box-shadow:0 24px 60px -30px rgba(0,0,0,.9),0 0 0 1px #23252b}
canvas{display:block;width:min(68vh,68vw,520px);height:min(68vh,68vw,520px);image-rendering:pixelated;image-rendering:crisp-edges;border-radius:8px}
.st{font-size:12px;color:#55525c}.st.on{color:#3fae6a}
.back{position:fixed;top:18px;left:18px;font-size:12.5px;color:#7b7880;text-decoration:none}
</style></head><body>
<a class="back" href="/">&larr; 配置</a>
<h1>摇摇抽奖 · 屏幕镜像</h1>
<p class="hint">摇动设备触发抽奖</p>
<div class="stage"><canvas id="c" width="240" height="240"></canvas></div>
<span class="st" id="st">连接中…</span>
<script>
var W=240,H=240,c=document.getElementById('c'),ctx=c.getContext('2d');
var img=ctx.createImageData(W,H),d=img.data,st=document.getElementById('st');
function tick(){
  fetch('/screen',{cache:'no-store'}).then(function(r){if(!r.ok)throw 0;return r.arrayBuffer();})
  .then(function(b){
    var v=new Uint16Array(b),j=0;
    for(var i=0;i<W*H;i++){var p=v[i];
      d[j++]=(p>>11&31)<<3|(p>>11&31)>>2; d[j++]=(p>>5&63)<<2|(p>>5&63)>>4;
      d[j++]=(p&31)<<3|(p&31)>>2; d[j++]=255;}
    ctx.putImageData(img,0,0); st.textContent='已连接';st.className='st on';
  }).catch(function(){st.textContent='连接中断，重试中…';st.className='st';});
  setTimeout(tick,250);
}
tick();
</script></body></html>)RAW";
  server.send(200, "text/html", html);
}

void initWebServer()
{
  server.on("/", HTTP_GET, handleRoot);
  server.on("/save", HTTP_POST, handleSave);
  server.on("/saved", HTTP_GET, handleSaved);
  server.on("/reboot", HTTP_GET, handleReboot);
  server.on("/screen", HTTP_GET, handleScreen);
  server.on("/mirror", HTTP_GET, handleMirror);
  server.begin();
}

/* ============================ 初始化 ============================ */
void setup()
{
  Serial.begin(115200);

  Wire.begin(SDA_PIN, SCL_PIN);
  Wire.setClock(100000);   // 2026-10-24 由 400kHz 降至 100kHz：400kHz 下 BMI160 读取不可靠（ACC/GYR 异常）

  gfx->begin();
  memset(gfx->getFramebuffer(), 0, 240 * 240 * 2);   // 强制清零帧缓冲，避免未初始化内存噪点
  gfx->fillScreen(BLACK);

  rgb.begin();
  rgb.setBrightness(120);
  rgb.show();

  ledcAttach(BUZZER_PIN, 3000, 10);

  bmi160Init();
  calibrateAccel();

  loadConfig();

  connectWiFi();
  initWebServer();

  if (!apMode)
  {
    MDNS.begin(hostname);
    MDNS.addService("http", "tcp", 80);
    Serial.printf("[Net] WiFi connected, mDNS: %s.local\n", hostname);
  }

  esp_task_wdt_config_t wdtCfg = {
    .timeout_ms = 60000,
    .idle_core_mask = 0,
    .trigger_panic = true,
  };
  esp_task_wdt_init(&wdtCfg);
  esp_task_wdt_add(NULL);

  lotState = S_IDLE;
  if (!apMode) drawIdle();   // 热点模式已由 drawApHint() 显示
  Serial.println("[Lot] shake to draw");
}

/* ============================ 主循环 ============================ */
void loop()
{
  esp_task_wdt_reset();
  if (rebootAt && millis() >= rebootAt) ESP.restart();
  beepUpdate();
  server.handleClient();

  // 断线重连
  if (!apMode && WiFi.status() != WL_CONNECTED && millis() - lastWifiReconnect > 30000)
  {
    lastWifiReconnect = millis();
    connectWiFi();
  }

  if (apMode) { delay(10); return; }

  // 摇动摇动检测（50ms 节流）
  if (millis() - lastTiltRead >= 50)
  {
    lastTiltRead = millis();
    if (lotState != S_SPINNING && detectShake())
      triggerLottery();
  }

  updateLottery();
  updateRGB();
  delay(10);
}
