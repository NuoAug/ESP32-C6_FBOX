# 主线逻辑回归测试

`PomodoroLogicTests.cpp` 直接包含主线 `PomodoroLogic.h`，不复制计时实现。测试不依赖 ESP32 或 Arduino，只需支持 C++17 的本机编译器。

## Windows / MSVC

在 Visual Studio x64 开发者命令提示符中，切换至项目根目录。将指定缓存目录映射为未占用的临时 Z 盘后执行：

```bat
cl /nologo /utf-8 /EHsc /std:c++17 /W4 /WX /FoZ:\FBOX-v48-tests.obj /FeZ:\FBOX-v48-tests.exe "FBOX_程序\FBOX-FZSZ\tests\PomodoroLogicTests.cpp"
Z:\FBOX-v48-tests.exe
```

Z 盘实际指向 `D:\Desktop\Project\Log-Cache`。日志、临时文件和编译输出均放在该目录；测试结束后移除自己创建的映射。不得用已有盘符覆盖用户磁盘。

测试覆盖：
- 180 分钟合法时长、到期前一毫秒、恰好到期和到期后。
- 毫秒计数器跨 UINT32_MAX 回绕。
- 连续有效回正 500ms；短暂离开正位需重新累计。
- IMU 读取失败显式 reset；超过 100ms 的无样本间隙不能冒充稳定姿态。

这些测试不验证实际 IMU 轴向、显示 SPI 时序或 BLE 配对，需要分别进行固件编译和实机验收。

## 显示渲染回归（IMP49）

`DisplayRasterTests.cpp` 直接使用主线 `DisplayRaster.h` 和全部实际 Orbitron 字模，覆盖数字0–9完整笔画、固定时间格、湿度0/66/72/100%、CO2 400/632/1000/5000与ppm的完整绘制、温度边界、三位分钟、环带隔离，以及增量脏块输出与整图重画的逐像素一致性。测试还生成实际渲染器输出的 PPM 预览。

在 Visual Studio x64 开发者命令提示符中：

```bat
cl /nologo /utf-8 /EHsc /std:c++17 /W4 /WX /I"D:\Documents\Arduino\libraries\GFX_Library_for_Arduino\src" /FoZ:\FBOX-v49-render-tests.obj /FeZ:\FBOX-v49-render-tests.exe "FBOX_程序\FBOX-FZSZ\tests\DisplayRasterTests.cpp"
Z:\FBOX-v49-render-tests.exe Z:\FBOX-v49-preview.ppm
```

本机包含路径只用来读取 `gfxfont.h` 数据结构，不会在PC上调用 Arduino 驱动。输出预览不证明实际SPI传输没有撕裂；最终仍需在设备上验证刷新和可见区域。
