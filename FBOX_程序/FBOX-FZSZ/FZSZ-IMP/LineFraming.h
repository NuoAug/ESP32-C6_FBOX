#pragma once
#include <stddef.h>
#include <stdint.h>
namespace fbox {
/** Bounded byte framing shared by the USB/BLE ingress and host tests.
 * capacity excludes the trailing zero slot. UTF-8 is never decoded per fragment.
 * Overflow discards the entire line, so a valid JSON suffix cannot execute.
 */
inline bool feedLine(uint8_t byte, char* bytes, size_t capacity, size_t& length, bool& overflow) {
    if (byte == '\n') {
        const bool ready = !overflow && length != 0;
        if (ready) bytes[length] = 0;
        length = 0; overflow = false;
        return ready;
    }
    if (!overflow) {
        if (length == capacity) { length = 0; overflow = true; }
        else bytes[length++] = static_cast<char>(byte);
    }
    return false;
}
}
