# Android 控制台
Kotlin 2.1.20 + Compose + ViewModel/StateFlow；minSdk 26、compile/target 36。系统 BLE 配对，Android 12+ 附近设备权限，旧版定位扫描权限。系统保存绑定密钥，App 不保存 PIN。

- MainActivity.kt：权限、系统设置、生命周期和页面组合。
- ConsoleViewModel.kt：状态快照、握手、心跳、预览合并、保存确认重启、退后台断开。
- transport/BleTransport.kt：扫描、配对、串行 GATT、20 字节分片、超时清理。
- protocol/FrameDecoder.kt / FboxClient.kt：字节分帧、协程互斥 RPC、ID、超时、遥测。
- ui/FboxTheme.kt：暖色主题与圆角。
- ui/Screens.kt：内存配置草稿、表单和传感器；切页保留草稿，断开清空。
- src/test：分帧与 RPC 回归。

主线程协程协调页面，Bluetooth 回调交付异步结果。密码草稿只在内存。重力角和陀螺仪相对积分角分开展示，积分角会漂移。调试入口：桌面端 `--simulate`，本机 `adb shell am start -n cn.fbox.console/.MainActivity --ez simulate true` 进入模拟连接，不扫描且不占用蓝牙。

PowerShell 7 执行 Build.ps1。默认外部缓存内 JDK 21 / Gradle 8.13、本机 F:/AndroidStudio/SDK。Android Studio Gradle JDK 请选 JDK 21，自带 JBR 25 与此 Gradle 组合不兼容。

输出 Log-Cache/FBOX-android-build/app/outputs/apk/debug/app-debug.apk。脚本运行 assembleDebug/testDebugUnitTest，开发签名密钥放外部缓存。正式发布签名、上架和真机兼容性未完成。
