#pragma once
#include <stdint.h>
#include <stddef.h>
#include <math.h>
#include <string.h>
#include <gfxfont.h>
#ifndef FBOX_GENERATE_DIAL_CACHE
#include "DialCache.h"
#endif

namespace fbox {
/** 主线程复用的 RGB565 局部画布。无动态分配；坐标按本地缓冲计算。
 * 所有写入裁剪到画布范围，clipped 用于主机测试检测布局越界。
 * 字模由现有 GFXfont 提供；ESP32 的 PROGMEM 可直接按地址读取。
 */
struct Surface {
  uint16_t* pixels;
  int width;
  int height;
  bool clipped = false;
  void clear() { memset(pixels, 0, size_t(width) * height * sizeof(uint16_t)); clipped = false; }
  void put(int x, int y, uint16_t color) {
    if (x < 0 || x >= width || y < 0 || y >= height) { clipped = true; return; }
    pixels[y * width + x] = color;
  }
};
struct TextBounds { int left = 0; int right = 0; int width() const { return right - left; } };
inline TextBounds bounds(const GFXfont& font, const char* text) {
  int pen = 0; bool first = true; TextBounds b;
  for (; *text; ++text) {
    const unsigned char c = (unsigned char)*text;
    if (c < font.first || c > font.last) continue;
    const GFXglyph& g = font.glyph[c - font.first];
    if (g.width) {
      const int lo = pen + g.xOffset, hi = lo + g.width;
      if (first || lo < b.left) b.left = lo;
      if (first || hi > b.right) b.right = hi;
      first = false;
    }
    pen += g.xAdvance;
  }
  return b;
}
/** 仅画字形的前景像素，不调用 Arduino_GFX 的逐字背景擦除。 */
inline void glyph(Surface& s, const GFXfont& font, char c, int x, int baseline, uint16_t color) {
  const unsigned char code = (unsigned char)c;
  if (code < font.first || code > font.last) return;
  const GFXglyph& g = font.glyph[code - font.first];
  for (int i = 0; i < g.width * g.height; ++i)
    if (font.bitmap[g.bitmapOffset + i / 8] & (0x80U >> (i % 8)))
      s.put(x + g.xOffset + i % g.width, baseline + g.yOffset + i / g.width, color);
}
/** left 表示实际可见字形的左边缘，而不是字体光标原点。 */
inline void text(Surface& s, const GFXfont& font, const char* value, int left, int baseline, uint16_t color) {
  int pen = left - bounds(font, value).left;
  for (; *value; ++value) {
    const unsigned char c = (unsigned char)*value;
    if (c < font.first || c > font.last) continue;
    glyph(s, font, *value, pen, baseline, color);
    pen += font.glyph[c - font.first].xAdvance;
  }
}
inline void centered(Surface& s, const GFXfont& font, const char* value, int baseline, uint16_t color) {
  text(s, font, value, (s.width - bounds(font, value).width()) / 2, baseline, color);
}
inline int timeWidth(const char* value) {
  int width = 0;
  for (; *value; ++value) width += (*value == ':') ? 14 : 32;
  return width;
}
/** 40pt 时间采用固定 32px 数字格、14px 冒号格；窄字形 1 在格内居中。
 * 可用于 HH:MM:SS、MM:SS、MMM:SS；格宽不随数值变化。
 */
inline void timeText(Surface& s, const GFXfont& font, const char* value, int baseline, uint16_t color) {
  int left = (s.width - timeWidth(value)) / 2;
  for (; *value; ++value) {
    const GFXglyph& g = font.glyph[(unsigned char)*value - font.first];
    const int cell = (*value == ':') ? 14 : 32;
    glyph(s, font, *value, left + (cell - g.width) / 2 - g.xOffset, baseline, color);
    left += cell;
  }
}
inline void valueUnit(Surface& s, const GFXfont& numberFont, const char* value,
                      const GFXfont& unitFont, const char* unit, int gap, int baseline, uint16_t color) {
  const int numberWidth = bounds(numberFont, value).width();
  const int unitWidth = bounds(unitFont, unit).width();
  const int left = (s.width - numberWidth - gap - unitWidth) / 2;
  text(s, numberFont, value, left, baseline, color);
  text(s, unitFont, unit, left + numberWidth + gap, baseline, color);
}
inline void temperature(Surface& s, const GFXfont& font, const char* value, int baseline) {
  const int numberWidth = bounds(font, value).width();
  const int unitWidth = bounds(font, "C").width();
  const int left = (s.width - numberWidth - 8 - unitWidth) / 2;
  text(s, font, value, left, baseline, 0xFFFF);
  text(s, font, "C", left + numberWidth + 8, baseline, 0xFFFF);
  const int cx = left + numberWidth + 4, cy = baseline - 12;
  for (int y = -2; y <= 2; ++y)
    for (int x = -2; x <= 2; ++x)
      if (x*x + y*y <= 4) s.put(cx+x, cy+y, 0xFFFF);
}

constexpr float kPi = 3.14159265358979323846f;
constexpr float kTau = 2.0f * kPi;
inline float clamp01(float v) { return v < 0 ? 0 : (v > 1 ? 1 : v); }
inline uint16_t shade565(uint16_t color, float coverage) {
  const float a = clamp01(coverage);
  const int r = (int)(((color >> 11) & 31) * a + 0.5f);
  const int g = (int)(((color >> 5) & 63) * a + 0.5f);
  const int b = (int)((color & 31) * a + 0.5f);
  return (uint16_t)((r << 11) | (g << 5) | b);
}
inline float clockwiseAngle(float dx, float dy) {
  float angle = atan2f(dx, -dy);
  return angle < 0 ? angle + kTau : angle;
}
/** 分层圆盘，坐标位于 240x240 可见区：
 * 外圈 R110 / 2px，进度环 R103.5 / 4px，刻度 R91..98。
 * 使用像素覆盖率给边缘混色；三个区域之间保留空隙，不叠画线段。
 */
inline uint16_t dialPixelReference(int x, int y, float progress) {
  const float dx = (float)x - 120, dy = (float)y - 120;
  const float r = sqrtf(dx*dx + dy*dy);
  if (r < 90 || r > 112) return 0;
  const float outer = clamp01(1.5f - fabsf(r - 110.0f));
  if (outer > 0) return shade565(0xFFFF, outer);
  const float angle = clockwiseAngle(dx, dy);
  if (r > 100.5f && r < 106.5f) {
    const float radial = clamp01(2.5f - fabsf(r - 103.5f));
    float active = 0;
    if (progress >= 1) active = 1;
    else if (progress > 0) active = clamp01((progress*kTau - angle)*103.5f + 0.5f);
    // 轨道使用极暗灰，不与白色外框混淆；活动部分同一像素内混色。
    const uint16_t track = shade565(0x2104, radial);
    const uint16_t orange = shade565(0xFD20, radial);
    const int rr = (int)(((track >> 11) & 31)*(1-active) + ((orange >> 11) & 31)*active + 0.5f);
    const int gg = (int)(((track >> 5) & 63)*(1-active) + ((orange >> 5) & 63)*active + 0.5f);
    const int bb = (int)((track & 31)*(1-active) + (orange & 31)*active + 0.5f);
    return (uint16_t)((rr << 11) | (gg << 5) | bb);
  }
  const int tick = (int)floorf(angle / (kTau / 60.0f) + 0.5f);
  const float delta = angle - tick * (kTau / 60.0f);
  const float along = r*cosf(delta), across = fabsf(r*sinf(delta));
  const bool major = tick % 5 == 0;
  float a = clamp01(1.5f - across);
  const float inner = major ? 91.0f : 94.0f;
  const float ends = fminf(clamp01(along - inner + 0.5f), clamp01(98.0f - along + 0.5f));
  return shade565(0xFFFF, a*ends);
}
inline uint16_t dialPixel(int x, int y, float progress) {
#ifndef FBOX_GENERATE_DIAL_CACHE
  if (x < 0 || y < 0 || x >= 240 || y >= 240) return 0;
  const int distance2 = (x-120)*(x-120)+(y-120)*(y-120);
  // Static dial is flash-resident; only active progress-ring pixels need floating point.
  if (progress <= 0 || distance2 <= 10100 || distance2 >= 11343)
    return dialBase[y*240+x];
#endif
  return dialPixelReference(x,y,progress);
}
inline void dialRegion(Surface& s, int originX, int originY, float progress) {
  for (int y = 0; y < s.height; ++y)
    for (int x = 0; x < s.width; ++x)
      s.pixels[y*s.width+x] = dialPixel(originX+x, originY+y, progress);
}
/** 保守选择 8x8 脏块。首次绘制整个圆盘，后续只更新新进度附近环带。
 * 边缘扩展覆盖抗锯齿像素；跨过 12 点的邻块也要重绘。
 */
inline bool dialTileDirty(int x, int y, float previous, float progress) {
  const float dx = x + 3.5f - 120, dy = y + 3.5f - 120;
  const float r = sqrtf(dx*dx + dy*dy);
  if (previous < 0) return r >= 85 && r <= 116;
  if (r < 95 || r > 112 || previous == progress) return false;
  const float a = clockwiseAngle(dx, dy);
  const float lo = fminf(previous, progress)*kTau - 0.10f;
  const float hi = fmaxf(previous, progress)*kTau + 0.10f;
  return (a >= lo && a <= hi) || (a+kTau >= lo && a+kTau <= hi) || (a-kTau >= lo && a-kTau <= hi);
}
} // namespace fbox
