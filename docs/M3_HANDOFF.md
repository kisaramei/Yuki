# M3 交接记录：每屏 Overlay、多屏与 DPI

> 日期：2026-08-13
> 起始基线：`eb00b74`（M1/M2 已封板）
> 范围：仅 M3；未进入 M4/M5

## 1. 状态结论

M3 的代码实现和可自动化验收已经完成：每个唯一逻辑显示目标拥有独立 Overlay 与 Direct2D renderer，核心统一使用 display-local SceneUnit（Windows 为 DIP），显示器 DPI、负坐标、接缝、镜像去重和热插拔 diff 均有测试。当前实机的负 Y 混合 DPI 拓扑已通过 0 px 窗口矩形探针和 Release 60 秒 soak。

仍有三项必须由项目所有者改变物理显示配置才能完成的现场验收：把副屏移到主屏左侧验证负 X、实际拔插/接回显示器、实际旋转或切换主屏。自动化中已覆盖对应合成拓扑与 320 次唯一虚拟显示源 churn，但本轮没有擅自修改用户的显示设置。因此，本提交可作为 **M3 实现基线**；严格按 `PROJECT_PLAN.md` 的全部物理硬件退出标准，最终现场签收仍待项目所有者执行。

## 2. 架构与坐标边界

Windows 数据流为：

```text
EnumDisplayMonitors / DisplayConfig / GetDpiForMonitor
  -> DisplayRegistry
  -> LegacySceneAdapter (desktop px -> display-local DIP)
  -> DesktopSnapshot / DisplayTransition
  -> SceneTracker / SnowSimulation
  -> per-display RenderFrame
  -> per-display D2DParticleRenderer / Overlay HWND
```

- `DisplayRegistry` 使用 `rcMonitor`、effective DPI 和 DisplayConfig source key，生成会话内稳定 `DisplayId`。相同桌面矩形的 clone/mirror 输出只保留一个逻辑目标。
- Windows 平台边界保留桌面物理像素；进入核心时统一执行 `local = (desktopPx - monitorOriginPx) / (dpi / 96)`。矩形与接缝采用半开区间。
- 当前实机副屏原点 `(2560,-185)` 会转换为该屏 `(0,0)` DIP，旧单巨窗导致的约 185 px 偏移不再进入核心。
- 每屏 Overlay 是 owned popup，包含 `WS_EX_LAYERED | TRANSPARENT | TOPMOST | TOOLWINDOW | NOACTIVATE`，只消费本屏 `RenderFrame`。隐藏 controller 继续承载 timer、托盘和设置窗口。
- Per-Monitor V2 由 manifest 主路径启用；仅在实际 context 尚未生效时调用进程 setter fallback，最后以真实 DPI context 断言。
- 显示拓扑刷新是事务式的：新窗口创建/旧窗口移动逐个验证 `GetWindowRect == rcMonitor` 后才提交；失败保留 last-known-good，并以 250 ms 起、最大 2 秒的退避重试。无法恢复的 partial 状态会终止，不继续运行错误拓扑。
- DPI 枚举失败、空枚举或全无效数据不会清空已知拓扑。稳定 ID 历史硬限制为 256，保护 active binding，仅淘汰最久未使用的 inactive binding。

## 3. 核心模拟与接缝

- `DisplaySnapshot` 携带逻辑尺寸、像素尺寸和每轴像素/逻辑单位；`RenderFrame` 携带同样元数据且只包含一个 `DisplayId` 的粒子。
- 全局 `flakeCount` 按各显示器逻辑面积使用最大余数法分配，总数始终精确为 0/1000/5000。
- 新增或尺寸改变时，配额使用 30 个 fixed step 的整数累计节拍迁移，在约 0.5 模拟秒时精确收敛；显示器移除时立即回收到存活屏。
- 有向 `DisplayTransition` 只为真实接触且存在重叠区间的边生成；L 形局部接缝可以迁移，物理缺口与外边缘重生。迁移只改变粒子所属 `DisplayId`，不会复制粒子。
- 固定 seed 组合回放覆盖拓扑变化、跨接缝和 gap respawn，并逐步比较所有显示器的 `RenderFrame` 与统计。
- M3 adapter 仍只投影 M2 的简化矩形 Carrier。没有实现 M4 的稳定 WindowId、真实可见顶边/遮挡片段，也没有实现 M5 高度场、雪堆或质量沉积。

## 4. 构建与自动测试

普通 PowerShell 的 PATH 不含 CMake/CTest，实际使用 VS 内置绝对路径：

```powershell
$CMake = 'C:\Program Files\Microsoft Visual Studio\18\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe'
$CTest = 'C:\Program Files\Microsoft Visual Studio\18\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\ctest.exe'

& $CMake --preset windows-msvc-debug
& $CMake --build --preset windows-msvc-debug
& $CTest --preset windows-msvc-debug

& $CMake --preset windows-msvc-release
& $CMake --build --preset windows-msvc-release
& $CTest --preset windows-msvc-release

& $CMake --preset windows-clangcl-debug
& $CMake --build --preset windows-clangcl-debug
& $CTest --preset windows-clangcl-debug
```

最终结果：

- MSVC x64 Debug：构建成功，0 warning，CTest 3/3。
- MSVC x64 Release：构建成功，0 warning，CTest 3/3。
- ClangCL x64 Debug：`yuki_core_tests`、`yuki_windows`、`yuki_windows_tests` 均构建成功，0 warning，CTest 3/3。
- 三套直接运行均为 `PASS: 168 core checks`、`PASS: 567 Windows display checks`。
- 核心公共头平台隔离检查继续通过。

测试覆盖负 X/Y、125%/150% 混合 DPI、横竖屏、半开边界、坐标往返、partial seam/L 形/物理 gap、clone 去重、DisplayId 移除再加入、原子失败保留、100 次到离场循环、320 个唯一虚拟 source 的有界历史、全局配额、0.5 秒重配、无复制、无 NaN/Inf 和确定性组合回放。

## 5. 当前实机与最终 60 秒 soak

现场探针运行在线程 PMv2 context 下，结果：

```text
controller: 1（隐藏）
monitor rects: 0,0,2560,1440; 2560,-185,3640,1735
overlay rects: 0,0,2560,1440; 2560,-185,3640,1735
overlay / monitor: 2 / 2
owner、popup/ex-style、可见性、no-activate、PMv2: PASS
矩形误差: 0 px
```

最终 Release：

```powershell
.\out\build\windows-msvc-release\Release\yuki_windows.exe `
    --m1-soak-seconds 60 --seed 20260813
```

结果：

- 实际运行 60.031 秒，进程退出码 0。
- `M1_SOAK_RESULT status=PASS`；1272 帧，最大 timer gap 125 ms。
- 0→1000→5000 循环 6/6；最终 5000；invalid=0。
- 强制 D2D reset 1/1，全部 Overlay 恢复。
- active 阶段资源：GDI 10→10、USER 11→11、process handles 1980→1980。
- factory 2/2、render target 4/4、bitmap 4/4、Overlay HWND 2/2；`resources_balanced=1`。
- `topology_retry_pending=0`、`system_stable=1`、`log_write_failed=0`。

60 秒是项目所有者此前批准的短时门槛，不代表 30 分钟或长期驻留验证。soak 自身没有改变物理显示拓扑；它不能替代下面的硬件操作验收。

## 6. 修改范围

主要新增：

- `platform/windows/DisplayRegistry.h/.cpp`
- `platform/windows/Yuki.manifest`
- `tests/windows/DisplayRegistryTests.cpp`
- `tests/windows/M3LiveProbe.ps1`
- `docs/adr/0002-per-display-overlay-and-scene-units.md`
- `docs/M3_HANDOFF.md`

主要修改：

- 核心 geometry/scene/simulation/render 类型与测试。
- `LegacySceneAdapter`、`D2DParticleRenderer`、`Main.cpp`、`WindowUtils.h`。
- `CMakeLists.txt`、`CMakePresets.json`、`PROJECT_PLAN.md`。
- `snow.h` 仅修正 `Resource.h` 的大小写，使 ClangCL `/WX` 可复现构建。

## 7. 未完成现场项与已知风险

以下未伪装为通过：

1. 未把副屏实际移动到主屏左侧；负 X 仅由合成坐标/接缝测试覆盖。
2. 未实际拔插显示器、旋转方向或切换主屏；registry、diff、回滚和资源代码有自动测试，但真实驱动/硬件时序仍需现场签收。
3. clone/mirror 由合成记录验证唯一逻辑目标；本轮未实际切换 Windows 复制模式。
4. 睡眠/唤醒、锁屏和显示器电源恢复尚未做专项 soak；若在硬件验收中暴露，可在 M3 补丁中处理，不应借机进入 M4/M5。

## 8. 下一会话现场签收提示词

```text
接手 E:\PROJECT\Yuki。先阅读 docs/PROJECT_PLAN.md、M1_HANDOFF.md、M2_HANDOFF.md、M3_HANDOFF.md，并确认 M3 实现基线后的工作区状态。只做 M3 物理显示验收，不进入 M4/M5：运行 Release 与 tests/windows/M3LiveProbe.ps1，依次验证副屏移到主屏左侧（负 X）、拔出/接回、横竖旋转、主屏切换和 clone 模式；每次给 2 秒收敛窗口，要求 Overlay 与唯一 monitor rect 集合 0 px 一致、进程不崩溃、粒子不复制。记录实际结果，若全部通过再把 PROJECT_PLAN 的硬件退出标准签收并封板 M3；若失败只修 M3。
```
