#pragma once
#include <stdint.h>
namespace fbox {
/** Advertising policy, independent of rendering and the pomodoro timer.
 * update receives fresh samples only. A gap over 100 ms breaks stability.
 * Timeout latches until a stable upright pose is observed.
 */
struct BleGesture {
  bool advertising = false, latched = false, wasConnected = false;
  bool upTracking = false, uprightTracking = false;
  uint32_t upAt = 0, uprightAt = 0, sampleAt = 0, windowAt = 0;
  void update(uint32_t now, bool valid, bool faceUp, bool upright, bool connected) {
    if (!valid || uint32_t(now - sampleAt) > 100) upTracking = uprightTracking = false;
    sampleAt = now;
    if (wasConnected && !connected) { advertising = true; windowAt = now; }
    wasConnected = connected;
    if (valid && upright) {
      if (!uprightTracking) { uprightTracking = true; uprightAt = now; }
      if (uint32_t(now - uprightAt) >= 500) {
        latched = false;
        if (!connected) advertising = false;
      }
    } else uprightTracking = false;
    if (valid && faceUp) {
      if (!upTracking) { upTracking = true; upAt = now; }
      if (!connected && !advertising && !latched && uint32_t(now - upAt) >= 3000) {
        advertising = true; windowAt = now;
      }
    } else upTracking = false;
    if (!connected && advertising && uint32_t(now - windowAt) >= 90000) {
      advertising = false; latched = true;
    }
  }
};
}
