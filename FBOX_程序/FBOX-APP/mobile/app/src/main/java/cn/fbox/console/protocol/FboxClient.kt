package cn.fbox.console.protocol

import kotlinx.coroutines.CompletableDeferred
import kotlinx.coroutines.sync.Mutex
import kotlinx.coroutines.sync.withLock
import kotlinx.coroutines.withTimeout
import org.json.JSONObject
import java.util.concurrent.ConcurrentHashMap
import java.util.concurrent.atomic.AtomicInteger

/** Transport-independent protocol client. A single request is in flight at a time.
 * Mutations are not retried automatically: timeout does not imply the save failed.
 */
class FboxClient(private val write: suspend (ByteArray) -> Unit, private val event: (JSONObject) -> Unit) {
    private val sequence = AtomicInteger()
    private val pending = ConcurrentHashMap<Int, CompletableDeferred<JSONObject>>()
    private val requests = Mutex()
    val decoder = FrameDecoder { frame ->
        runCatching { JSONObject(frame) }.getOrNull()?.let { message ->
            if (message.optInt("v") == 1) {
                if (message.has("event")) event(message)
                else pending[message.optInt("id")]?.complete(message)
            }
        }
    }

    /** Executes an RPC with a 12-second deadline; error text never contains secrets. */
    suspend fun request(command: String, args: JSONObject = JSONObject()): JSONObject = requests.withLock {
        val id = sequence.incrementAndGet()
        val result = CompletableDeferred<JSONObject>()
        pending[id] = result
        try {
            val bytes = (JSONObject().put("v", 1).put("id", id).put("cmd", command).put("args", args).toString() + "\n").toByteArray()
            require(bytes.size <= 4096) { "配置超过协议长度限制" }
            val response = withTimeout(12_000) { write(bytes); result.await() }
            check(response.optBoolean("ok")) { response.optString("error", "设备拒绝请求") }
            response.optJSONObject("data") ?: JSONObject()
        } finally { pending.remove(id) }
    }

    /** Complete callers immediately on physical disconnect instead of waiting for timeout. */
    fun disconnected() {
        pending.values.forEach { it.completeExceptionally(IllegalStateException("蓝牙已断开")) }
        pending.clear()
    }
}
