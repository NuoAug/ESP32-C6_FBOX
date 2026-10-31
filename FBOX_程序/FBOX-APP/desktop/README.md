# Windows 原生控制台
本机 C++20 / Qt 6.12.0 MSVC x64，依赖 Widgets、Bluetooth、SerialPort，无 Python/浏览器运行依赖。

| 文件 | 职责 |
|---|---|
| src/main.cpp | 入口、暖色主题、离屏启动截图参数 |
| src/ConsoleWindow.* | 抽屉、配置/传感器/调试页、动画和输入校验 |
| src/DeviceTransport.* | 串口、BLE 扫描/系统配对/GATT、分片写入、断开清理 |
| src/ProtocolClient.* | 限长分帧、ID 匹配、超时和遥测分发 |
| src/DeviceSession.* | 独占会话、顺序队列、心跳、保存确认重启事务 |
| tests/ProtocolTests.cpp | 实际协议实现回归 |
| packaging/Launcher.cpp | 原生 /MT 启动器、哈希校验、缓存解包 |
| packaging/Pack.ps1 | Qt/CRT/许可/SBOM 部署、单 EXE 打包 |

Qt 事件循环异步执行，GATT 每片写确认后再继续，不阻塞 UI，不自动重放变更命令。密码草稿不写磁盘，断开清空。

PowerShell 7 执行 Build.ps1，再执行 packaging/Pack.ps1；参数可覆盖本机工具路径。输出 Log-Cache/FBOX-qt-build/FboxConsole.exe，最终单文件 Log-Cache/FBOX-desktop-package/FBOX.exe。

首次运行解包到 Log-Cache/FBOX-APP-runtime/<内容哈希>，其他电脑没有该目录时使用 LocalAppData/FBOX/runtime。内含动态 Qt 与 app-local CRT，无需预装 Qt。替换 Qt DLL 后应直接启动解包目录 FboxConsole.exe；外层启动器再次运行会恢复嵌入版本。EXE 尚未代码签名。

离屏验证：QT_QPA_PLATFORM=offscreen，运行 FBOX.exe --smoke-test --screenshot <缓存内绝对路径.png>；只验证部署和绘制，不表示 USB/BLE 实机通过。
