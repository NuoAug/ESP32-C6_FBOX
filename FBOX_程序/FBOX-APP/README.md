# FBOX APP
FBOX 系列共用控制台，当前产品 FZSZ / IMP50。两端使用原 Web 的米白、琥珀橙色系，设备屏幕配色不变。

- desktop：C++20 + Qt Widgets 独立窗口，USB CDC/BLE，左侧可收起抽屉、圆角胶囊控件、180ms 线性动画。
- mobile：Kotlin + Compose / ViewModel / StateFlow，Android 8+、BLE 系统配对。
- protocol/README.md：共享协议、身份与能力发现。
- docs/开发进度-2026-10-30.md：滚动更新的实际进度；docs/实机验收清单.md：待硬件验证项目。

屏幕朝上稳定 3 秒开启 BLE；无连接 90 秒关闭，回正再朝上重新触发；已连接时回正不关闭。首次在系统配对框输入设备 PIN。USB 需要数据线和未被监视器占用的 CDC 串口。

主线已移除 AP/Web 配置，保留 WiFi/NTP/天气请求；原版与 Mirror 未改。保存成功后确认重启，灯光拖动只预览；调试显示斜水印，退出恢复真实状态。

传输、分帧、RPC、会话与页面分离。productId/capabilities 为扩展入口，当前配置表单仍对应 FZSZ；新增产品需要配置适配器/页面，不能套用未知设备。全部缓存/产物在 D:/Desktop/Project/Log-Cache。单 EXE 为单文件分发、运行时解包动态 Qt；APK 当前为开发签名。
