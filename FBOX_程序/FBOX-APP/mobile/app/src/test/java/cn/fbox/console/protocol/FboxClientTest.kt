package cn.fbox.console.protocol

import kotlinx.coroutines.runBlocking
import org.json.JSONObject
import org.junit.Assert.*
import org.junit.Test

class FboxClientTest {
    @Test fun matchesResponseIdAndPreservesUtf8() = runBlocking {
        lateinit var client: FboxClient
        client = FboxClient({ wire ->
            val id = JSONObject(String(wire)).getInt("id")
            client.decoder.accept("{\"v\":1,\"id\":999,\"ok\":true}\n".toByteArray())
            val response = JSONObject().put("v", 1).put("id", id).put("ok", true)
                .put("data", JSONObject().put("name", "测试设备")).toString() + "\n"
            response.toByteArray().forEach { client.decoder.accept(byteArrayOf(it)) }
        }, {})
        assertEquals("测试设备", client.request("hello").getString("name"))
    }

    @Test fun deviceRejectionDoesNotPoisonNextRequest() = runBlocking {
        lateinit var client: FboxClient
        var writes = 0
        client = FboxClient({ wire ->
            val request = JSONObject(String(wire)); writes++
            val response = JSONObject().put("v", 1).put("id", request.getInt("id"))
                .put("ok", writes > 1).put("error", "STALE_REVISION")
            client.decoder.accept((response.toString() + "\n").toByteArray())
        }, {})
        val failure = runCatching { client.request("config.save") }.exceptionOrNull()
        assertEquals("STALE_REVISION", failure?.message)
        client.request("config.get")
        assertEquals(2, writes)
    }
}
