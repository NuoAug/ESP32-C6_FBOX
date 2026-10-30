package cn.fbox.console.ui

import androidx.compose.foundation.layout.*
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.ui.Modifier
import androidx.compose.ui.text.input.KeyboardType
import androidx.compose.ui.text.input.PasswordVisualTransformation
import androidx.compose.ui.unit.dp
import org.json.JSONArray
import org.json.JSONObject
import kotlin.math.roundToInt

/** In-memory draft survives page transitions. It is never written to saved-state bundles. */
class ConfigurationDraft(raw: String) {
    val config = JSONObject(raw)
    var name by mutableStateOf(config.optString("name"))
    var focus by mutableStateOf(config.optInt("focusMinutes", 30).toString())
    var rest by mutableStateOf(config.optInt("breakMinutes", 5).toString())
    var key by mutableStateOf("")
    var clearKey by mutableStateOf(false)
    private val networks = config.optJSONArray("wifi") ?: JSONArray()
    val ssids = mutableStateListOf<String>().apply { repeat(5) { add(networks.optJSONObject(it)?.optString("ssid") ?: "") } }
    val passwords = mutableStateListOf("", "", "", "", "")
    val clearPasswords = mutableStateListOf(false, false, false, false, false)
    private val led = config.optJSONObject("led") ?: JSONObject()
    var fixed by mutableStateOf(led.optInt("mode") == 1)
    val lights = mutableStateListOf(led.optInt("r").toFloat(), led.optInt("g").toFloat(), led.optInt("b").toFloat(), led.optInt("brightness", 120).toFloat())
    var error by mutableStateOf("")
    fun ledValue() = JSONObject().put("mode", if (fixed) 1 else 0).put("r", lights[0].roundToInt()).put("g", lights[1].roundToInt())
        .put("b", lights[2].roundToInt()).put("brightness", lights[3].roundToInt())
}

@Composable
fun ConfigurationScreen(draft: ConfigurationDraft, capabilities: Set<String>, busy: Boolean, preview: (JSONObject) -> Unit,
                        save: (JSONObject) -> Unit, read: () -> Unit, reboot: () -> Unit) {
    with(draft) {
    Text("设备配置", style = MaterialTheme.typography.titleLarge)
    OutlinedTextField(name, { name = it }, label = { Text("设备名称 / 英文字母、数字、连字符") }, modifier = Modifier.fillMaxWidth())
    if ("pomodoro" in capabilities) {
        Row(horizontalArrangement = Arrangement.spacedBy(12.dp)) {
            OutlinedTextField(focus, { focus = it }, label = { Text("专注 1–180 分钟") }, keyboardOptions = KeyboardOptions(keyboardType = KeyboardType.Number), modifier = Modifier.weight(1f))
            OutlinedTextField(rest, { rest = it }, label = { Text("休息 1–60 分钟") }, keyboardOptions = KeyboardOptions(keyboardType = KeyboardType.Number), modifier = Modifier.weight(1f))
        }
    }
    if ("wifi" in capabilities) {
        Text("WiFi 网络", style = MaterialTheme.typography.titleMedium)
        Text("密码留空保留原值；空白名称行会移除。开放网络请勾选清空密码。", style = MaterialTheme.typography.bodySmall)
        repeat(5) { index ->
            Card {
                Column(Modifier.padding(12.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
                    OutlinedTextField(ssids[index], { ssids[index] = it }, label = { Text("网络 ${index + 1} / SSID") }, modifier = Modifier.fillMaxWidth())
                    OutlinedTextField(passwords[index], { passwords[index] = it }, label = { Text("新密码（可留空）") }, visualTransformation = PasswordVisualTransformation(), modifier = Modifier.fillMaxWidth())
                    Row { Checkbox(clearPasswords[index], { clearPasswords[index] = it }); Text("清空密码 / 开放网络", modifier = Modifier.padding(top = 12.dp)) }
                }
            }
        }
    }
    if ("weather" in capabilities) {
        OutlinedTextField(key, { key = it }, label = { Text("天气 Key（留空保留）") }, visualTransformation = PasswordVisualTransformation(), modifier = Modifier.fillMaxWidth())
        Row { Checkbox(clearKey, { clearKey = it }); Text("清除天气 Key", modifier = Modifier.padding(top = 12.dp)) }
    }
    if ("led" in capabilities) {
        Text("灯光预览", style = MaterialTheme.typography.titleMedium)
        Row { Switch(fixed, { fixed = it; preview(ledValue()) }); Text("固定颜色（关闭为自动）", modifier = Modifier.padding(12.dp)) }
        listOf("红", "绿", "蓝", "亮度").forEachIndexed { i, label ->
            Text("$label  ${lights[i].roundToInt()}")
            Slider(lights[i], { lights[i] = it; preview(ledValue()) }, valueRange = 0f..255f)
        }
        Text("滑动仅预览；保存才写入设备。断开会恢复未保存的灯光。", style = MaterialTheme.typography.bodySmall)
    }
    if (error.isNotEmpty()) Text(error, color = MaterialTheme.colorScheme.error)
    Button(onClick = {
        runCatching {
            require(name.matches(Regex("[A-Za-z0-9](?:[A-Za-z0-9-]{0,29}[A-Za-z0-9])?"))) { "设备名称格式不正确" }
            val fm = focus.toIntOrNull() ?: 0; val bm = rest.toIntOrNull() ?: 0
            require(fm in 1..180 && bm in 1..60) { "请检查专注和休息时长" }
            val wifi = JSONArray(); val used = mutableSetOf<String>()
            repeat(5) { i ->
                if (ssids[i].isNotEmpty()) {
                    require(ssids[i].toByteArray().size <= 32 && used.add(ssids[i])) { "WiFi 名称过长或重复" }
                    val network = JSONObject().put("ssid", ssids[i])
                    if (clearPasswords[i]) network.put("password", "")
                    else if (passwords[i].isNotEmpty()) {
                        require(passwords[i].toByteArray().size in 8..63) { "WiFi 密码须为 8–63 字节" }
                        network.put("password", passwords[i])
                    }
                    wifi.put(network)
                }
            }
            require(key.toByteArray().size <= 47) { "天气 Key 过长" }
            val result = JSONObject().put("revision", config.getInt("revision")).put("name", name).put("focusMinutes", fm).put("breakMinutes", bm).put("wifi", wifi).put("led", ledValue())
            if (clearKey) result.put("weatherKey", "") else if (key.isNotEmpty()) result.put("weatherKey", key.trim())
            error = ""; save(result)
        }.onFailure { error = it.message ?: "配置无效" }
    }, enabled = !busy, modifier = Modifier.fillMaxWidth()) { Text("保存并重启设备") }
    Row(horizontalArrangement = Arrangement.spacedBy(12.dp)) {
        OutlinedButton(onClick = read, enabled = !busy) { Text("重新读取") }
        OutlinedButton(onClick = reboot, enabled = !busy) { Text("仅重启") }
    }
}

}

/** Acceleration, gyro rate, relative gyro integration and fusion remain distinct. */
@Composable
fun SensorScreen(raw: String, zero: () -> Unit) {
    val data = remember(raw) { runCatching { JSONObject(raw) }.getOrElse { JSONObject() } }
    Text("实时传感器", style = MaterialTheme.typography.titleLarge)
    Text("此页可见时订阅。BLE 受分包吞吐影响约 1–2 Hz；相对积分角会随时间漂移。", style = MaterialTheme.typography.bodySmall)
    listOf("accelG" to "加速度 XYZ / g", "gravityDeg" to "加速度姿态：俯仰、横滚 / °", "gyroDps" to "陀螺仪 XYZ 角速度 / °/s",
        "gyroRelativeDeg" to "陀螺仪相对积分角 XYZ / °", "fusedDeg" to "融合姿态：俯仰、横滚 / °").forEach { (key, label) ->
        Card(Modifier.fillMaxWidth()) {
            Column(Modifier.padding(16.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
                Text(label)
                val array = data.optJSONArray(key)
                Text(if (!data.optBoolean("imuValid")) "等待有效 IMU 数据" else (0 until (array?.length() ?: 0)).joinToString(" / ") { "%.2f".format(array!!.optDouble(it)) }, style = MaterialTheme.typography.titleLarge)
            }
        }
    }
    Text("真实传感器：%.1f °C · %.0f %% · %d ppm".format(data.optDouble("temperature", 0.0), data.optDouble("humidity", 0.0), data.optInt("co2")))
    OutlinedButton(onClick = zero) { Text("相对积分角归零") }
}
