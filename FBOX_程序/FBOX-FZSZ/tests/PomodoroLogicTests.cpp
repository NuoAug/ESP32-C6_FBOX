// 主线计时与姿态稳定窗口的主机回归测试，不依赖 Arduino 或硬件。
#include "../FZSZ-IMP/PomodoroLogic.h"
#include <assert.h>
#include <stdio.h>

int main()
{
  using fbox::remainingSeconds;
  assert(remainingSeconds(0, 0, 180) == 10800);
  assert(remainingSeconds(59999, 0, 1) == 1);
  assert(remainingSeconds(60000, 0, 1) == 0); // 恰好到点即结束
  assert(remainingSeconds(61000, 0, 1) == 0);
  assert(remainingSeconds(6000000, 0, 180) == 4800);
  const uint32_t start = UINT32_MAX - 30000U;
  assert(remainingSeconds(start + 59999U, start, 1) == 1);
  assert(remainingSeconds(start + 60000U, start, 1) == 0);

  fbox::StableUpright stable;
  for (uint32_t t = 0; t < 500; t += 10) assert(!stable.update(t, true));
  assert(stable.update(500, true));
  assert(!stable.update(510, false)); // 朝上/晃动应立即取消回正窗口
  for (uint32_t t = 520; t < 1020; t += 10) assert(!stable.update(t, true));
  assert(stable.update(1020, true));
  stable.reset(); // 模拟 IMU 读取失败，旧窗口不延续
  assert(!stable.update(1030, true));
  assert(!stable.update(1600, true)); // 长时间无样本不能被当作稳定
  for (uint32_t t = 1610; t < 2100; t += 10) assert(!stable.update(t, true));
  assert(stable.update(2100, true));
  stable.reset();
  const uint32_t wrap = UINT32_MAX - 200U;
  for (uint32_t dt = 0; dt < 500; dt += 10) assert(!stable.update(wrap + dt, true));
  assert(stable.update(wrap + 500, true));
  puts("PASS: timer boundaries, 180 minutes, rollover, stable return, invalid samples and gaps");
}
