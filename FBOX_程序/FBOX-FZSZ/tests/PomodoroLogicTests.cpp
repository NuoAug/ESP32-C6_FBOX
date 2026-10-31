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
  for (uint32_t t=0;t<200;t+=10) assert(!stable.update(t,true));
  assert(stable.update(200,true));
  assert(!stable.update(210,false));
  for (uint32_t t=220;t<420;t+=10) assert(!stable.update(t,true));
  assert(stable.update(420,true));
  stable.reset();
  assert(!stable.update(430,true));
  assert(!stable.update(1000,true));
  for (uint32_t t=1010;t<1200;t+=10) assert(!stable.update(t,true));
  assert(stable.update(1200,true));
  stable.reset();
  const uint32_t wrap=UINT32_MAX-100U;
  for(uint32_t dt=0;dt<200;dt+=10) assert(!stable.update(wrap+dt,true));
  assert(stable.update(wrap+200,true));
  puts("PASS: timer boundaries, 180 minutes, rollover, stable return, invalid samples and gaps");
}
