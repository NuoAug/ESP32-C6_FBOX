package cn.fbox.console

import android.Manifest
import android.content.Intent
import android.os.Build
import android.os.Bundle
import android.provider.Settings
import androidx.activity.ComponentActivity
import androidx.activity.compose.setContent
import androidx.activity.result.contract.ActivityResultContracts
import androidx.activity.viewModels
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.unit.dp
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import cn.fbox.console.ui.ConfigurationScreen
import cn.fbox.console.ui.SensorScreen
import cn.fbox.console.ui.ConfigurationDraft
import cn.fbox.console.ui.FboxTheme
import androidx.compose.animation.Crossfade
import androidx.compose.animation.core.LinearEasing
import androidx.compose.animation.core.tween

/** Android entry point: permission requests and OS settings navigation only. */
class MainActivity : ComponentActivity() {
    private val model: ConsoleViewModel by viewModels()
    private val permissions = registerForActivityResult(ActivityResultContracts.RequestMultiplePermissions()) { grants ->
        if (grants.values.all { it }) model.scan() else model.permissionsDenied()
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        // 调试入口：--ez simulate true 时跳过搜索与蓝牙，直接进入模拟设备。
        if (intent.getBooleanExtra("simulate", false)) model.simulate()
        setContent {
            val state by model.state.collectAsStateWithLifecycle()
            val draft = remember(state.config) { state.config.takeIf { it.isNotEmpty() }?.let(::ConfigurationDraft) }
            FboxTheme {
                Surface(Modifier.fillMaxSize()) {
                    Column(Modifier.safeDrawingPadding().padding(20.dp).verticalScroll(rememberScrollState()), verticalArrangement = Arrangement.spacedBy(12.dp)) {
                        Text("FBOX", style = MaterialTheme.typography.headlineLarge, color = MaterialTheme.colorScheme.primary)
                        Text(state.identity, style = MaterialTheme.typography.titleMedium)
                        Text(state.message, style = MaterialTheme.typography.bodyMedium)
                        if (state.busy) LinearProgressIndicator(Modifier.fillMaxWidth())
                        if (!state.connected) {
                            Button(onClick = ::requestScan, enabled = !state.busy) { Text("搜索附近设备") }
                            state.devices.forEach { device ->
                                @Suppress("MissingPermission")
                                OutlinedButton(onClick = { model.connect(device) }, enabled = !state.busy, modifier = Modifier.fillMaxWidth()) {
                                    Text("${device.name ?: "FBOX"} · ${device.address}")
                                }
                            }
                            Text("首次配对使用系统输入框。设备屏幕显示临时 PIN，绑定后重连无需重复输入。")
                        } else {
                            Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                                FilterChip(selected = state.page == 0, onClick = { model.selectPage(0) }, label = { Text("配置") })
                                if ("imu" in state.capabilities) FilterChip(selected = state.page == 1, onClick = { model.selectPage(1) }, label = { Text("传感器") })
                                TextButton(onClick = { model.disconnect() }) { Text("断开") }
                            }
                            Crossfade(targetState = state.page, animationSpec = tween(180, easing = LinearEasing), label = "consolePage") { page ->
                                Column(verticalArrangement = Arrangement.spacedBy(12.dp)) {
                                    if (page == 0 && draft != null) ConfigurationScreen(draft, state.capabilities, state.busy,
                                        model::previewLed, model::saveConfig, { model.readConfig() }, { model.reboot() })
                                    else SensorScreen(state.telemetry) { model.zeroGyro() }
                                }
                            }
                        }
                        HorizontalDivider()
                        TextButton(onClick = { startActivity(Intent(Settings.ACTION_BLUETOOTH_SETTINGS)) }) { Text("系统蓝牙设置 / 解除绑定") }
                        Text("解除绑定请在系统设置中选择 FBOX → 取消配对。App 不保存 PIN 或蓝牙密钥。", style = MaterialTheme.typography.bodySmall)
                    }
                }
            }
        }
    }

    private fun requestScan() {
        permissions.launch(if (Build.VERSION.SDK_INT >= 31) arrayOf(Manifest.permission.BLUETOOTH_SCAN, Manifest.permission.BLUETOOTH_CONNECT)
            else arrayOf(Manifest.permission.ACCESS_FINE_LOCATION))
    }

    override fun onStop() { super.onStop(); if (!isChangingConfigurations) model.background() }
}
