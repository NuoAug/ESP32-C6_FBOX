#pragma once
#include <stdint.h>

namespace fbox {
/** 使用单调毫秒计时；到期返回零，允许计数器在一轮计时中回绕。 */
inline int remainingSeconds(uint32_t now, uint32_t startedAt, int minutes)
{
  const uint32_t elapsed = (uint32_t)(now - startedAt) / 1000U;
  const uint32_t duration = (uint32_t)minutes * 60U;
  return elapsed >= duration ? 0 : (int)(duration - elapsed);
}

/** 连续有效回正检测。调用方只传入本次采样结果，失败须 reset。
 * 超过 100ms 没有样本时重新累计，避免主循环阻塞被误认为稳定放置。
 * 本类不访问硬件，也不改变计时器或屏幕，由主循环应用检测结果。
 */
class StableUpright {
 public:
  void reset() { tracking_ = false; }
  bool update(uint32_t now, bool upright)
  {
    if (!upright) { reset(); return false; }
    if (!tracking_ || (uint32_t)(now - lastSample_) > 100U)
    {
      tracking_ = true;
      since_ = now;
    }
    lastSample_ = now;
    return (uint32_t)(now - since_) >= 500U;
  }
 private:
  bool tracking_ = false;
  uint32_t since_ = 0;
  uint32_t lastSample_ = 0;
};
} // namespace fbox
