# FBOX 控制协议 v1
实现依据：FZSZ-IMP/ControlPlane.h、桌面 ProtocolClient、Android FboxClient。

UTF-8 JSON 行以 LF 结束，最多 4096 字节；超限丢弃整帧到下一 LF。支持任意分片、多帧粘连。客户端只允许一个未完成请求，12 秒超时，不自动重试变更命令。

USB CDC 115200：请求纯 JSON 行，设备响应/事件前有 @FBOX 空格前缀，其他行是日志。BLE 服务 fbb00001-6a50-4f42-8a21-65b079080001；RX fbb00002-6a50-4f42-8a21-65b079080001（write-with-response）；TX fbb00003-6a50-4f42-8a21-65b079080001（notify/CCCD）。当前每片 20 字节，设备发送间隔至少 10ms。USB 遥测目标 10Hz，BLE 约 1–2Hz，不承诺 BLE 10Hz。

BLE 使用系统安全配对、MITM 认证及加密；设备显示六位 PIN，系统保存绑定。USB 依赖物理接入。hello 返回 productId/deviceId/name/firmware/protocolVersion/capabilities；随后 session.claim 获取 USB/BLE 共用独占控制权，另一端 BUSY，非持有者 NOT_OWNER。客户端每 2 秒空闲心跳，固件 10 秒无请求释放控制、退出调试、恢复未保存灯光。

请求示例：{"v":1,"id":1,"cmd":"hello","args":{}}。
响应：{"v":1,"id":1,"ok":true,"data":{}} 或 {"v":1,"id":1,"ok":false,"error":"BUSY"}。
事件：{"v":1,"event":"telemetry","data":{}}。id 为 1..2147483647，客户端只接受匹配响应。

| 命令 | 行为 |
|---|---|
| hello | 身份和能力，无需控制权 |
| session.claim / ping / session.release | 获取、保活、释放 |
| config.get | 脱敏配置、revision、restartRequired |
| config.save | 完整配置和当前 revision，验证后单条 NVS JSON 提交 |
| led.preview | mode=0/1、r/g/b/brightness=0..255，只改 RAM |
| telemetry.get / telemetry.subscribe | 单次读取 / enabled 布尔订阅 |
| imu.zero | 清零相对积分角，不是硬件校准 |
| debug.enter / debug.exit | 显式调试、保存原计时状态、斜水印、恢复 |
| debug.set | 可选 co2=-1..5000、weather=-1..14、scene=clock/focus/break/timeout；-1 恢复真实 |
| system.reboot | 返回 token，不立即重启 |
| system.reboot.confirm | 回传 token，确认响应后延迟重启 |

配置字段：name、focusMinutes（1..180）、breakMinutes（1..60）、wifi（最多五项 SSID/password）、weatherKey、led、revision。密码省略保留同 SSID 已有值，空串清除/开放网络；天气 Key 同理。读取只返回 hasPassword/hasWeatherKey。保存后等待重启，拒绝再次保存/预览。

保存顺序：config.save 成功 → 提示成功 → system.reboot → system.reboot.confirm → 显示重启断开。响应丢失不盲目重试，重连读取 revision/restartRequired。

遥测：accelG、gyroDps、gyroRelativeDeg 各三轴，gravityDeg 重力俯仰/横滚、fusedDeg、imuValid、co2Ready、温湿度/CO2、WiFi/RSSI、debug。积分角会漂移；调试只覆盖显示/场景，不修改真实遥测。
