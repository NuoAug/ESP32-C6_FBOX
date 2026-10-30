package cn.fbox.console.protocol

import java.io.ByteArrayOutputStream

/** Bounded newline decoder. UTF-8 is decoded only after the complete frame arrives.
 * An oversized frame is discarded through its delimiter, including any JSON suffix.
 */
class FrameDecoder(private val onFrame: (String) -> Unit) {
    private val bytes = ByteArrayOutputStream()
    private var overflow = false

    @Synchronized
    fun accept(fragment: ByteArray) {
        fragment.forEach { byte ->
            if (byte.toInt() == 10) {
                if (!overflow && bytes.size() > 0) onFrame(bytes.toString(Charsets.UTF_8.name()))
                bytes.reset()
                overflow = false
            } else if (!overflow) {
                if (bytes.size() >= 4096) { bytes.reset(); overflow = true }
                else bytes.write(byte.toInt())
            }
        }
    }
}
