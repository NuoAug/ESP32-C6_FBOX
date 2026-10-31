# FBOX 控制台架构与开发说明

更新：2026-10-31。当前主线 IMP50，App 0.1.0。代码已实现、构建与主机测试状态见 FBOX_程序/FBOX-APP/docs/开发进度-2026-10-30.md；实机尚未验收。

## 分层与扩展
桌面 C++20 + Qt Widgets，移动 Kotlin + Compose。两端各自原生 UI，共享协议规范和设备身份/能力语义，不把 BLE/USB 细节放进页面。桌面 DeviceTransport → ProtocolClient → DeviceSession → ConsoleWindow；移动 BleTransport → FboxClient → ConsoleViewModel → Compose 页面。新增产品扩展 productId 和 capabilities，并添加产品配置/显示适配器；当前表单是 FZSZ 产品，尚非任意产品的自动表单生成器。

文件职责、构建命令分别见 FBOX-APP/desktop/README.md、mobile/README.md；完整协议见 protocol/README.md。实现注释说明生命周期、单请求约束、超时、保存语义和回调线程边界。

## 已实现行为
- 桌面 USB CDC/BLE，系统配对，配置/灯光预览/传感器/调试；原生单 EXE 分发，运行时将 Qt/CRT 解包至外部缓存。
- Android BLE，系统 PIN 配对/保留绑定，配置和传感器，附近设备权限和旧系统权限分支；开发签名 APK。
- 两端采用原 Web 米白/琥珀橙暖色，桌面左侧抽屉、圆角胶囊，线性 180ms 切换。固件屏幕原色保持。
- 加速度 g、重力角、陀螺仪速度、相对积分角、融合角分别显示；积分角会漂移，清零不是硬件校准。
- 配置统一固件校验、revision 防覆盖、NVS 单 JSON 保存。密码不回传，空白保留/显式清除分开；灯光预览不写 Flash。
- App 收到保存成功后再确认重启；USB/BLE 会话独占、心跳 10 秒超时释放。调试/预览断开恢复。
- 固件 ControlPlane.h 在 loop 中调度，BLE 回调仅接收/队列；USB 115200，JSON 行上限 4096，默认 MTU 分片。
- BLE 朝上 3 秒开启、无人连接 90 秒超时锁止、回正再触发；连接时不因回正关闭；空闲关闭 host/controller，保留系统绑定。真实功耗待测。
- 主线去掉 AP/Web 配置，WiFi/NTP/天气工作保留；缺时间显示占位，校时后断网继续走时，旧天气显示更新时间。原版/Mirror 未迁移。
- 调试可模拟 CO2 档位/天气/专注休息与到点场景，忽略物理翻转，设备有斜水印；退出恢复真实数据与原单调计时起点。
- v48/v49 的 180 分钟、到零提醒、稳定回正、固定数字格、局部缓冲和分离抗锯齿进度环保留；实机显示效果仍需验证。

## 构建、缓存和发布边界
全部临时文件、日志、构建、运行时解包在 D:/Desktop/Project/Log-Cache。Z: 仅是该目录的临时 subst 映射，移除映射不删除实际文件。桌面 Build.ps1 和 packaging/Pack.ps1、移动 Build.ps1 可复建；Android 用 JDK 21，不使用当前 JBR 25。

单 EXE 是包含动态 Qt 的自解包启动器，不宣称静态 Qt。打包附带 Qt 许可和 SBOM；替换 DLL 后直接启动解包目录内程序，启动器会恢复嵌入版本。当前无 Windows 代码签名、无 Android 正式签名。

## 尚待验证
未检测到开发板，因此未烧录。USB/BLE 首次配对/重连/并发控制、屏幕显示、蓝牙功耗与反复启停内存、Android 真机前后台和系统弹窗、全新 Windows 部署都需实机验收。逐项清单见 docs/实机验收清单.md。不能把编译通过描述为实机完成。
