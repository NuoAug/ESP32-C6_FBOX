# 主线逻辑回归测试

`PomodoroLogicTests.cpp` 直接包含主线 `PomodoroLogic.h`，不复制计时实现。测试不依赖 ESP32 或 Arduino，只需支持 C++17 的本机编译器。

## Windows / MSVC

在 Visual Studio x64 开发者命令提示符中，切换至项目根目录。将指定缓存目录映射为未占用的临时 Z 盘后执行：

```bat
cl /nologo /utf-8 /EHsc /std:c++17 /W4 /WX /FoZ:\FBOX-v48-tests.obj /FeZ:\FBOX-v48-tests.exe "FBOX_程序\FBOX-FZSZ\tests\PomodoroLogicTests.cpp"
Z:\FBOX-v48-tests.exe
```

Z 盘实际指向 `D:\Desktop\项目\日志-缓存`。日志、临时文件和编译输出均放在该目录；测试结束后移除自己创建的映射。不得用已有盘符覆盖用户磁盘。

测试覆盖：
- 180 分钟合法时长、到期前一毫秒、恰好到期和到期后。
- 毫秒计数器跨 UINT32_MAX 回绕。
- 连续有效回正 500ms；短暂离开正位需重新累计。
- IMU 读取失败显式 reset；超过 100ms 的无样本间隙不能冒充稳定姿态。

这些测试不验证实际 IMU 轴向、显示 SPI 时序或 BLE 配对，需要分别进行固件编译和实机验收。
