package cn.fbox.console.protocol
import org.junit.Assert.assertEquals
import org.junit.Test

class FrameDecoderTest {
    @Test fun fragmentedUtf8AndCoalescedFrames() {
        val frames = mutableListOf<String>()
        val decoder = FrameDecoder(frames::add)
        "{\"ssid\":\"家\"}\n{}\n".toByteArray().forEach { decoder.accept(byteArrayOf(it)) }
        assertEquals(listOf("{\"ssid\":\"家\"}", "{}"), frames)
    }
    @Test fun oversizedSuffixIsDiscardedAndNextFrameRecovers() {
        val frames = mutableListOf<String>()
        val decoder = FrameDecoder(frames::add)
        decoder.accept(("x".repeat(4097) + "{}\n{\"ok\":true}\n").toByteArray())
        assertEquals(listOf("{\"ok\":true}"), frames)
    }
}
