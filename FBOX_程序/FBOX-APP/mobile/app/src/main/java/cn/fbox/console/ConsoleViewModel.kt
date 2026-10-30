package cn.fbox.console

import android.app.Application
import android.bluetooth.BluetoothDevice
import androidx.lifecycle.AndroidViewModel
import androidx.lifecycle.viewModelScope
import cn.fbox.console.protocol.FboxClient
import cn.fbox.console.transport.BleTransport
import kotlinx.coroutines.*
import kotlinx.coroutines.flow.*
import org.json.JSONObject

/** Immutable UI snapshot. Configuration JSON is in-memory only and redacted by firmware. */
data class ConsoleState(
    val message: String = "屏幕朝上保持 3 秒开启蓝牙",
    val busy: Boolean = false,
    val devices: List<BluetoothDevice> = emptyList(),
    val connected: Boolean = false,
    val identity: String = "未连接设备",
    val capabilities: Set<String> = emptySet(),
    val config: String = "",
    val telemetry: String = "",
    val page: Int = 0,
)

/** Coordinates connection ownership, request errors, preview debounce, and foreground lifecycle.
 * No GATT calls or JSON framing logic lives in the activity/composable screens.
 */
class ConsoleViewModel(app: Application) : AndroidViewModel(app) {
    private val mutable = MutableStateFlow(ConsoleState())
    val state: StateFlow<ConsoleState> = mutable.asStateFlow()
    private var client: FboxClient? = null
    private var transport: BleTransport? = null
    private var heartbeat: Job? = null
    private var preview: Job? = null
    private var pendingPreview: JSONObject? = null
    private var connectionGeneration = 0

    private fun launchOperation(block: suspend () -> Unit) = viewModelScope.launch {
        mutable.update { it.copy(busy = true) }
        try { block() }
        catch (cancelled: CancellationException) { throw cancelled }
        catch (error: Exception) { mutable.update { it.copy(message = error.message ?: "操作失败，请重连后确认设备状态") } }
        finally { mutable.update { it.copy(busy = false) } }
    }

    fun permissionsDenied() { mutable.update { it.copy(message = "需要附近设备权限才能搜索和连接；拒绝后可再次点击搜索授权") } }

    fun scan() = launchOperation {
        mutable.update { it.copy(message = "搜索中…") }
        val scanner = BleTransport(getApplication(), {}, {})
        val devices = scanner.scan()
        mutable.update { it.copy(devices = devices, message = "找到 ${devices.size} 台设备，点击设备连接") }
    }

    fun connect(device: BluetoothDevice) = launchOperation {
        disconnectInternal()
        val generation = ++connectionGeneration
        mutable.update { it.copy(message = "连接中；首次请在系统配对框输入设备屏幕上的 PIN") }
        lateinit var rpc: FboxClient
        val link = BleTransport(getApplication(), { rpc.decoder.accept(it) }, {
            viewModelScope.launch {
                if (generation == connectionGeneration) {
                    rpc.disconnected(); disconnectInternal()
                    mutable.update { it.copy(message = "蓝牙已断开") }
                }
            }
        })
        rpc = FboxClient(link::write) { event ->
            if (event.optString("event") == "telemetry") mutable.update { it.copy(telemetry = event.optJSONObject("data").toString()) }
        }
        try {
            link.connect(device)
            val identity = rpc.request("hello")
            check(identity.optInt("protocolVersion") == 1) { "设备协议版本不兼容" }
            rpc.request("session.claim")
            val config = rpc.request("config.get")
            transport = link; client = rpc
            val array = identity.optJSONArray("capabilities")
            val caps = (0 until (array?.length() ?: 0)).map { array!!.getString(it) }.toSet()
            mutable.update { it.copy(connected = true, identity = "${identity.optString("name")} · ${identity.optString("firmware")}", capabilities = caps,
                config = config.toString(), message = "设备已连接，配置已读取", page = 0) }
            heartbeat = viewModelScope.launch {
                try { while (isActive) { delay(2_000); rpc.request("ping") } }
                catch (cancelled: CancellationException) { throw cancelled }
                catch (_: Exception) { disconnectInternal(); mutable.update { it.copy(message = "心跳中断，请重新连接") } }
            }
        } catch (error: Throwable) { link.close(); rpc.disconnected(); throw error }
    }

    fun disconnect() = launchOperation { disconnectInternal() }

    private suspend fun disconnectInternal() {
        connectionGeneration++
        pendingPreview = null
        heartbeat?.cancel(); heartbeat = null; preview?.cancel(); preview = null
        val rpc = client; client = null
        if (rpc != null) runCatching { withTimeout(1_500) { rpc.request("session.release") } }
        transport?.close(); transport = null; rpc?.disconnected()
        mutable.update { it.copy(connected = false, identity = "未连接设备", page = 0, telemetry = "", config = "") }
    }

    fun selectPage(page: Int) = launchOperation {
        mutable.update { it.copy(page = page) }
        client?.request("telemetry.subscribe", JSONObject().put("enabled", page == 1))
    }

    fun readConfig() = launchOperation {
        val config = client?.request("config.get") ?: error("请先连接设备")
        mutable.update { it.copy(config = config.toString(), message = "已读取设备配置") }
    }

    /** Slider preview is debounced; only saveConfig performs a persistent write. */
    fun previewLed(led: JSONObject) {
        pendingPreview = led
        if (preview?.isActive == true) return
        preview = viewModelScope.launch {
            while (pendingPreview != null) {
                delay(180)
                val next = pendingPreview ?: break
                pendingPreview = null
                try { client?.request("led.preview", next) }
                catch (cancelled: CancellationException) { throw cancelled }
                catch (_: Exception) { mutable.update { it.copy(message = "灯光预览失败，请检查连接") }; break }
            }
        }
    }

    fun saveConfig(config: JSONObject) = launchOperation {
        pendingPreview = null
        preview?.join()
        val rpc = client ?: error("请先连接设备")
        rpc.request("config.save", config)
        mutable.update { it.copy(message = "保存成功，设备即将重启") }
        rebootInternal(rpc)
    }

    private suspend fun rebootInternal(rpc: FboxClient) {
        val token = rpc.request("system.reboot")
        rpc.request("system.reboot.confirm", token)
        disconnectInternal()
        mutable.update { it.copy(message = "设备正在重启；朝上保持 3 秒后可重新连接") }
    }

    fun reboot() = launchOperation { rebootInternal(client ?: error("请先连接设备")) }
    fun zeroGyro() = launchOperation { client?.request("imu.zero") }

    /** Backgrounding stops subscriptions and releases the owner lease; rotation does not. */
    fun background() { if (state.value.connected) disconnect() }
    override fun onCleared() { transport?.close(); client?.disconnected(); super.onCleared() }
}
