#include <WiFi.h>
#include <Wire.h>
#include <Arduino_GFX_Library.h>
#include <Adafruit_AHTX0.h>
#include <ScioSense_ENS160.h>
#include <DFRobot_BMI160.h>
#include <Adafruit_NeoPixel.h>
#include "time.h"
#include <math.h>

#include "Orbitron_Bold_40.h"
#include "Orbitron_Bold_20.h"
#include "Orbitron_Bold_16.h"
#include "Orbitron_Bold_10.h"

/* WiFi 配置 */
/* WIFI */

const char* ssid = "替换为你的WIFI名称";      // WiFi名称
const char* password = "替换为你的WIFI密码";  // WiFi密码
const char* ntpServer = "pool.ntp.org";       // NTP服务器地址

/* 液晶屏引脚定义 */
/* LCD */

#define TFT_MOSI 6
#define TFT_SCLK 7
#define TFT_CS 14
#define TFT_DC 15
#define TFT_RST 21
#define TFT_BL 22

// 创建SPI总线对象
Arduino_DataBus* bus = new Arduino_HWSPI(TFT_DC, TFT_CS, TFT_SCLK, TFT_MOSI, -1);
// 创建ST7789驱动对象（初始旋转0，偏移(0,80)适配240x240屏幕）
Arduino_ST7789* gfx = new Arduino_ST7789(bus, TFT_RST, 0, true, 240, 240, 0, 80);

/* RGB LED 引脚 */
/* RGB */

#define RGB_PIN 8
Adafruit_NeoPixel rgb(1, RGB_PIN, NEO_GRB + NEO_KHZ800);

/* 蜂鸣器引脚 */
/* BUZZER */

#define BUZZER_PIN 12

/* I2C 引脚 */
/* I2C */

#define SDA_PIN 2
#define SCL_PIN 1

/* 传感器对象 */
/* SENSOR */

Adafruit_AHTX0 aht;             // 温湿度传感器
ScioSense_ENS160 ens160(0x53);  // 空气质量传感器
DFRobot_BMI160 bmi160;          // 6轴惯性测量单元
int16_t imu[6];                 // 存放加速度和陀螺仪原始数据

/* 传感器数据变量 */
/* DATA */

float temp = 0;       // 温度
float hum = 0;        // 湿度
uint16_t eco2 = 400;  // 等效CO2浓度
uint16_t tvoc = 0;    // 总挥发性有机物

/* 定时器 */
/* TIMER */

unsigned long lastSensor = 0;  // 上次读取传感器的时间

/* 时钟缓存（避免重复绘制相同数字） */
/* CLOCK CACHE */

int prevHour = -1;
int prevMin = -1;
int prevSec = -1;

/* 模式切换：true=仪表盘，false=番茄钟 */
/* MODE */

bool dashboardMode = true;

/* 番茄钟变量 */
/* POMODORO */

bool pomoRunning = false;     // 番茄钟是否运行中
unsigned long pomoStart = 0;  // 本次番茄钟开始时间
int pomoMinutes = 0;          // 本次番茄钟总时长（分钟）

int prevRemain = -1;  // 上次剩余时间（未使用）
float prevAngle = 0;  // 上次绘制的弧角度

/* 动态文本（“Running”后面的点） */
/* RUNNING TEXT */

int runningDots = 0;
unsigned long lastAnim = 0;

/* 倾斜检测时间限制 */
/* TILT */

unsigned long lastTilt = 0;

/* RGB动画 */
/* RGB */

unsigned long lastRGB = 0;
int breathe = 0;         // 呼吸效果亮度值
bool breatheDir = true;  // 呼吸方向（增加/减少）

/* 颜色定义 */
/* COLORS */

#define BLACK 0x0000
#define WHITE 0xFFFF
#define CYAN 0x07FF
#define GREEN 0x07E0
#define YELLOW 0xFFE0
#define ORANGE 0xFD20
#define RED 0xF800
#define GRAY 0x8410

int rotOffsetX = 0;  // 旋转时的X偏移补偿

/* 旋转修正函数：根据旋转参数重新创建gfx对象，调整显示偏移 */
/* ROTATION FIX */

void setRotationFix(uint8_t r) {
  if (r == 0) {
    delete gfx;
    gfx = new Arduino_ST7789(bus, TFT_RST, 0, true, 240, 240, 0, 0);
  } else if (r == 1) {
    delete gfx;
    gfx = new Arduino_ST7789(bus, TFT_RST, 0, true, 240, 240, 80, 0);
  } else if (r == 2) {
    delete gfx;
    gfx = new Arduino_ST7789(bus, TFT_RST, 0, true, 240, 240, 0, 80);
  } else if (r == 3) {
    delete gfx;
    gfx = new Arduino_ST7789(bus, TFT_RST, 3, true, 240, 320, 0, 80);
  }

  gfx->begin();
  gfx->setRotation(r);
}

/* 蜂鸣器发声函数 */
/* BUZZER */

void beep(int freq, int time_ms) {
  ledcAttach(BUZZER_PIN, freq, 10);  // 将引脚附加到PWM通道
  ledcWriteTone(BUZZER_PIN, freq);   // 发出指定频率的声音
  delay(time_ms);                    // 持续指定毫秒
  ledcWriteTone(BUZZER_PIN, 0);      // 停止发声
}

/* 连接WiFi和NTP */
/* WIFI */

void connectWiFi() {
  WiFi.begin(ssid, password);
  while (WiFi.status() != WL_CONNECTED) delay(500);
  // 中国时区为东八区，偏移8小时（8*3600秒）
  configTime(8 * 3600, 0, ntpServer);
}

/* 仪表盘模式下的RGB LED更新（根据空气质量） */
/* RGB DASHBOARD */

void updateRGBDashboard() {

  int level;  // 空气质量等级

  // 根据eCO2划分等级
  if (eco2 < 800) level = 0;
  else if (eco2 < 1200) level = 1;
  else if (eco2 < 1800) level = 2;
  else level = 3;

  if (level <= 1) {
    if (millis() - lastRGB > 20) {
      lastRGB = millis();

      // 呼吸效果
      if (breatheDir) breathe++;
      else breathe--;

      if (breathe > 120) breatheDir = false;
      if (breathe < 10) breatheDir = true;

      uint8_t r = 0, g = 0, b = 0;

      if (level == 0) {
        r = 0;
        g = breathe;
        b = 0;
      }  // 绿色呼吸
      if (level == 1) {
        r = breathe;
        g = breathe;
        b = 0;
      }  // 黄色呼吸

      rgb.setPixelColor(0, r, g, b);
      rgb.show();
    }
  }

  if (level == 2) {
    if (millis() - lastRGB > 150) {
      lastRGB = millis();

      static bool s = false;
      s = !s;

      if (s) rgb.setPixelColor(0, 255, 120, 0);  // 橙色闪烁
      else rgb.setPixelColor(0, 0, 0, 0);

      rgb.show();
    }
  }

  if (level == 3) {
    if (millis() - lastRGB > 120) {
      lastRGB = millis();

      static bool s = false;
      s = !s;

      if (s) rgb.setPixelColor(0, 255, 0, 0);  // 红色闪烁
      else rgb.setPixelColor(0, 0, 0, 0);

      rgb.show();

      beep(3000, 40);  // 伴随蜂鸣
    }
  }
}

/* 番茄钟模式下的RGB LED（彩虹旋转） */
/* RGB POMODORO */

void updateRGBPomodoro() {
  static int hue = 0;

  if (millis() - lastRGB > 40) {
    lastRGB = millis();

    uint32_t c = rgb.ColorHSV(hue * 256);
    rgb.setPixelColor(0, c);
    rgb.show();

    hue += 3;
    if (hue > 65535) hue = 0;
  }
}

/* 更新时钟显示 */
/* CLOCK */

void updateClock() {
  struct tm timeinfo;
  if (!getLocalTime(&timeinfo)) return;

  int h = timeinfo.tm_hour;
  int m = timeinfo.tm_min;
  int s = timeinfo.tm_sec;

  gfx->setFont(&Orbitron_Bold_40);
  gfx->setTextColor(CYAN);

  char buf[3];

  // 小时变化时才重绘
  if (h != prevHour) {
    gfx->fillRect(10, 0, 70, 50, BLACK);
    sprintf(buf, "%02d", h);
    gfx->setCursor(10, 42);
    gfx->print(buf);
    prevHour = h;
  }

  // 分钟变化时才重绘
  if (m != prevMin) {
    gfx->fillRect(90, 0, 70, 50, BLACK);
    sprintf(buf, "%02d", m);
    gfx->setCursor(90, 42);
    gfx->print(buf);
    prevMin = m;
  }

  // 秒钟变化时才重绘
  if (s != prevSec) {
    gfx->fillRect(170, 0, 70, 50, BLACK);
    sprintf(buf, "%02d", s);
    gfx->setCursor(170, 42);
    gfx->print(buf);
    prevSec = s;
  }

  // 绘制冒号
  gfx->setCursor(76, 44);
  gfx->print(":");

  gfx->setCursor(156, 44);
  gfx->print(":");
}

/* 读取温湿度和空气质量 */
/* AIR SENSOR */

void readAir() {
  sensors_event_t humidity, tempEvent;

  if (aht.getEvent(&humidity, &tempEvent)) {
    temp = tempEvent.temperature;
    hum = humidity.relative_humidity;
  }

  ens160.set_envdata(temp, hum);  // 设置补偿温湿度
  ens160.measure();               // 触发测量

  eco2 = ens160.geteCO2();
  tvoc = ens160.getTVOC();
}

/* 绘制仪表盘的静态UI（边框、标签等） */
/* STATIC UI */

void drawStaticUI() {
  gfx->fillScreen(BLACK);

  gfx->setFont(&Orbitron_Bold_16);
  gfx->setTextColor(WHITE);

  gfx->setCursor(10, 80);
  gfx->print("Air Quality");

  gfx->drawLine(0, 95, 240, 95, WHITE);
  gfx->drawLine(0, 160, 240, 160, WHITE);
  gfx->drawLine(120, 95, 120, 210, WHITE);

  gfx->setFont(&Orbitron_Bold_10);

  gfx->setCursor(40, 115);
  gfx->print("HUMI");

  gfx->setCursor(160, 115);
  gfx->print("TEMP");

  gfx->setCursor(40, 175);
  gfx->print("TVOC");

  gfx->setCursor(165, 175);
  gfx->print("CO2");

  int y = 220;

  // 空气质量等级色条
  gfx->fillRect(0, y, 60, 12, GREEN);
  gfx->fillRect(60, y, 60, 12, YELLOW);
  gfx->fillRect(120, y, 60, 12, ORANGE);
  gfx->fillRect(180, y, 60, 12, RED);
}

/* 更新仪表盘的数据数值 */
/* VALUES */

void drawValues() {
  gfx->setFont(&Orbitron_Bold_20);
  gfx->setTextColor(WHITE, BLACK);

  // 清除旧的数值区域
  gfx->fillRect(10, 120, 100, 30, BLACK);
  gfx->fillRect(130, 120, 100, 30, BLACK);
  gfx->fillRect(10, 185, 100, 30, BLACK);
  gfx->fillRect(130, 185, 105, 30, BLACK);

  // 显示湿度
  gfx->setCursor(40, 140);
  gfx->print(hum, 0);
  gfx->print("%");

  // 显示温度
  gfx->setCursor(140, 140);
  gfx->print(temp, 1);
  gfx->print("C");

  // 显示TVOC（转换为ppb？原始数据可能是ppb，除以1000显示为ppm）
  gfx->setCursor(25, 200);

  if (tvoc > 0)
    gfx->print(tvoc / 1000.0, 3);
  else
    gfx->print("--");

  // 显示eCO2
  gfx->setCursor(135, 200);

  if (eco2 > 0) {
    gfx->print(eco2);
    gfx->print("ppm");
  } else
    gfx->print("--");

  // 根据eCO2确定等级，并在色条上方绘制指示三角
  int level;

  if (eco2 < 800) level = 0;
  else if (eco2 < 1200) level = 1;
  else if (eco2 < 1800) level = 2;
  else level = 3;

  int px = 30 + level * 60;  // 三角的底部中心X坐标

  gfx->fillRect(0, 205, 240, 10, BLACK);  // 清除之前的三角

  gfx->fillTriangle(px, 215, px - 8, 205, px + 8, 205, WHITE);
}

/* 绘制番茄钟UI（圆盘、标签） */
/* POMODORO UI */

void drawPomodoroUI() {
  gfx->fillScreen(BLACK);

  int cx = 120 + rotOffsetX;  // 圆心X（根据旋转补偿）
  int cy = 120;               // 圆心Y
  int r = 100;                // 半径

  gfx->drawCircle(cx, cy, r, WHITE);

  // 绘制60个刻度线（分钟刻度）
  for (int i = 0; i < 60; i++) {
    float a = i * 6.28318 / 60;  // 弧度

    gfx->drawLine(
      cx + cos(a) * (r - 4),
      cy + sin(a) * (r - 4),
      cx + cos(a) * (r - 12),
      cy + sin(a) * (r - 12),
      GRAY);
  }

  gfx->setFont(&Orbitron_Bold_16);
  gfx->setTextColor(WHITE);

  gfx->setCursor(85 + rotOffsetX, 60);

  // 显示当前模式：30分钟为“FOCUS”，5分钟为“BREAK”
  if (pomoMinutes == 30)
    gfx->print("FOCUS");
  else
    gfx->print("BREAK");
}

/* 绘制圆弧（用于番茄钟进度） */
/* ARC */

void drawArc(float start, float end) {
  int cx = 120 + rotOffsetX;
  int cy = 120;
  int r = 100;

  // 从start到end绘制连续线段（双线：外圈和内圈）
  for (float a = start; a < end; a += 0.02) {
    gfx->drawLine(
      cx + cos(a) * r,
      cy + sin(a) * r,
      cx + cos(a + 0.02) * r,
      cy + sin(a + 0.02) * r,
      ORANGE);

    gfx->drawLine(
      cx + cos(a) * (r - 3),
      cy + sin(a) * (r - 3),
      cx + cos(a + 0.02) * (r - 3),
      cy + sin(a + 0.02) * (r - 3),
      ORANGE);
  }
}

/* 更新番茄钟显示（进度、剩余时间、动画） */
/* UPDATE POMODORO */

void updatePomodoro() {
  int elapsed = (millis() - pomoStart) / 1000;  // 已过去秒数
  int remain = pomoMinutes * 60 - elapsed;      // 剩余秒数

  if (remain < 0)  // 番茄钟结束
  {
    // 闪烁三次绿色并蜂鸣提示
    for (int i = 0; i < 3; i++) {
      rgb.setPixelColor(0, 0, 255, 0);
      rgb.show();
      beep(3000, 120);
      delay(120);

      rgb.clear();
      rgb.show();
      delay(120);
    }

    dashboardMode = true;  // 返回仪表盘模式
    pomoRunning = false;

    drawStaticUI();  // 重新绘制仪表盘
    return;
  }

  updateRGBPomodoro();  // 彩虹灯效

  int min = remain / 60;
  int sec = remain % 60;

  static int prevMin = -1;  // 上次显示的分钟（静态变量，跨函数调用保持）
  static int prevSec = -1;  // 上次显示的秒钟

  float progress = 1.0 - (float)remain / (pomoMinutes * 60);  // 进度0~1
  float angle = progress * 6.28318;                           // 弧度（完整圆为2π）

  // 绘制进度弧（从-90°开始）
  drawArc(prevAngle - 1.5708, angle - 1.5708);
  prevAngle = angle;

  gfx->setFont(&Orbitron_Bold_40);
  gfx->setTextColor(WHITE);

  char buf[3];

  // 分钟变化时才重绘
  if (min != prevMin) {
    gfx->fillRect(50 + rotOffsetX, 100, 70, 45, BLACK);

    sprintf(buf, "%02d", min);

    gfx->setCursor(55 + rotOffsetX, 140);
    gfx->print(buf);

    prevMin = min;
  }

  // 绘制冒号
  gfx->setCursor(120 + rotOffsetX, 140);
  gfx->print(":");

  // 秒钟变化时才重绘
  if (sec != prevSec) {
    gfx->fillRect(130 + rotOffsetX, 100, 65, 45, BLACK);

    sprintf(buf, "%02d", sec);

    gfx->setCursor(130 + rotOffsetX, 140);
    gfx->print(buf);

    prevSec = sec;
  }

  // 每500ms更新一次“Running”后面的点数动画
  if (millis() - lastAnim > 500) {
    lastAnim = millis();

    gfx->fillRect(70 + rotOffsetX, 170, 100, 25, BLACK);

    gfx->setFont(&Orbitron_Bold_10);
    gfx->setCursor(90 + rotOffsetX, 185);
    gfx->print("Running");

    for (int i = 0; i < runningDots; i++)
      gfx->print(".");

    runningDots++;
    if (runningDots > 3) runningDots = 0;
  }
}

/* 检测倾斜以切换模式 */
/* TILT */

void checkTilt() {
  bmi160.getAccelGyroData(imu);  // 读取IMU数据
  int gz = imu[5];               // 陀螺仪Z轴

  if (millis() - lastTilt < 800) return;  // 防抖

  if (dashboardMode)  // 当前在仪表盘模式，检测倾斜启动番茄钟
  {
    if (gz > 10000)  // 正向旋转（右倾？）启动5分钟休息
    {
      setRotationFix(1);
      rotOffsetX = 0;
      gfx->fillScreen(BLACK);

      pomoMinutes = 5;
      dashboardMode = false;
      pomoRunning = true;

      pomoStart = millis();
      prevAngle = 0;

      drawPomodoroUI();
      lastTilt = millis();
    }

    if (gz < -10000)  // 反向旋转（左倾？）启动30分钟专注
    {
      setRotationFix(3);
      rotOffsetX = 80;
      gfx->fillScreen(BLACK);

      pomoMinutes = 30;
      dashboardMode = false;
      pomoRunning = true;

      pomoStart = millis();
      prevAngle = 0;

      drawPomodoroUI();
      lastTilt = millis();
    }
  }

  // 如果在番茄钟模式且倾斜小于阈值（回正），返回仪表盘
  if (!dashboardMode && abs(gz) < 4000) {
    setRotationFix(0);
    rotOffsetX = 0;
    gfx->fillScreen(BLACK);

    dashboardMode = true;
    pomoRunning = false;

    drawStaticUI();

    // 重置时钟缓存，确保时间立即刷新
    prevHour = -1;
    prevMin = -1;
    prevSec = -1;

    lastTilt = millis();
  }
}

/* 初始化 */
/* SETUP */

void setup() {
  Serial.begin(115200);

  pinMode(TFT_BL, OUTPUT);
  digitalWrite(TFT_BL, HIGH);  // 打开背光

  Wire.begin(SDA_PIN, SCL_PIN);  // 初始化I2C

  gfx->begin();
  setRotationFix(0);  // 默认旋转0

  rgb.begin();
  rgb.setBrightness(120);
  rgb.show();

  connectWiFi();  // 连接WiFi并获取时间

  aht.begin();  // 初始化AHT20

  ens160.begin();                     // 初始化ENS160
  ens160.setMode(ENS160_OPMODE_STD);  // 设置为标准模式

  bmi160.softReset();    // 软复位BMI160
  bmi160.I2cInit(0x69);  // I2C地址0x69

  drawStaticUI();  // 绘制仪表盘静态界面
}

/* 主循环 */
/* LOOP */

void loop() {
  checkTilt();  // 检测倾斜

  if (pomoRunning)  // 如果番茄钟运行中
  {
    updatePomodoro();
    return;
  }

  // 仪表盘模式：更新时钟
  updateClock();

  // 每5秒读取一次传感器数据并更新显示
  if (millis() - lastSensor > 5000) {
    lastSensor = millis();
    readAir();
    drawValues();
  }

  // 更新RGB呼吸/闪烁
  updateRGBDashboard();
}