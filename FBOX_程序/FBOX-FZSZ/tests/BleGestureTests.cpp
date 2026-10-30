#include "../FZSZ-IMP/BleGesture.h"
#include <assert.h>
#include <stdio.h>

static void sample(fbox::BleGesture& state, uint32_t start, uint32_t duration,
                   bool up, bool upright, bool connected = false) {
    for (uint32_t elapsed = 0; elapsed <= duration; elapsed += 10)
        state.update(start + elapsed, true, up, upright, connected);
}
int main() {
    fbox::BleGesture state;
    sample(state, 0, 2990, true, false); assert(!state.advertising);
    state.update(3000, true, true, false, false); assert(state.advertising);
    sample(state, 3010, 90000, true, false); assert(!state.advertising && state.latched);
    sample(state, 93020, 10000, true, false); assert(!state.advertising);
    sample(state, 103030, 500, false, true); assert(!state.latched);
    sample(state, 103540, 3000, true, false); assert(state.advertising);
    sample(state, 106550, 500, false, true, true); assert(state.advertising);
    state.update(107060, true, false, true, false); assert(!state.advertising);

    fbox::BleGesture invalid;
    sample(invalid, 0, 2500, true, false);
    invalid.update(2510, false, true, false, false);
    sample(invalid, 2520, 2990, true, false); assert(!invalid.advertising);
    invalid.update(5520, true, true, false, false); assert(invalid.advertising);

    fbox::BleGesture gap;
    sample(gap, 0, 2500, true, false);
    sample(gap, 2700, 2990, true, false); assert(!gap.advertising);
    gap.update(5700, true, true, false, false); assert(gap.advertising);

    fbox::BleGesture wrap;
    sample(wrap, UINT32_MAX-1500U, 3000, true, false); assert(wrap.advertising);
    sample(wrap, 1510, 100, true, false, true);
    wrap.update(1620, true, true, false, false); assert(wrap.advertising);
    assert(wrap.windowAt == 1620); // Disconnect face-up starts a fresh reconnect window.
    puts("BLE gesture tests passed");
}
