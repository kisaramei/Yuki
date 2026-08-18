# M3 交接记录：每屏 Overlay、多屏与 DPI

> 日期：2026-08-13；M3.1 正式封板：2026-08-18
> 起始基线：`eb00b74`（M1/M2 已封板）；M3 基线：`1b2b3d8`；M3.1 加固提交：`9c1ff68`
> 范围：仅 M3；未进入 M4/M5

## 1. 状态结论

M3 与 M3.1 已于 2026-08-18 **正式封板**。每个唯一逻辑显示目标拥有独立 Overlay 与 Direct2D renderer，核心统一使用 display-local SceneUnit（Windows 为 DIP），显示器 DPI、负坐标、接缝、镜像去重、热插拔 diff、DisplayConfig 原子快照和任务栏 Region 均有自动测试。三套工具链、Release 60 秒 soak 和 A–F 实际显示操作全部完成。

旧版 F 曾真实复现 2 秒后安全退出；M3.1 将可信显示/Overlay 拓扑与 Explorer 任务栏 readiness 解耦后，修复版已实际完成“扩展→复制→扩展”且全程存活。项目所有者于 2026-08-18 批准最终验收口径：2 秒硬门限约束 DisplayRegistry/Overlay 拓扑收敛；Shell 任务栏 readiness 单独记录，要求安全 `pending`、`stale=0`、程序持续存活并最终恢复，不承诺 2 秒。本次 clone 的任务栏实测为 4518 ms，已作为明示已知限制接受。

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
- M3 起始实机基线的副屏原点 `(2560,-185)` 会转换为该屏 `(0,0)` DIP，旧单巨窗导致的约 185 px 偏移不再进入核心。
- 每屏 Overlay 是 owned popup，包含 `WS_EX_LAYERED | TRANSPARENT | TOPMOST | TOOLWINDOW | NOACTIVATE`，只消费本屏 `RenderFrame`。隐藏 controller 继续承载 timer、托盘和设置窗口。
- Per-Monitor V2 由 manifest 主路径启用；仅在实际 context 尚未生效时调用进程 setter fallback，最后以真实 DPI context 断言。
- 显示拓扑刷新是事务式的：新窗口创建/旧窗口移动逐个验证 `GetWindowRect == rcMonitor` 后才提交；失败保留 last-known-good，并以 100 ms 起、单次最多 500 ms、总 deadline 2 秒的退避重试。无法恢复的 partial 状态会终止，不继续运行错误拓扑。
- DPI 枚举失败、空枚举或全无效数据不会清空已知拓扑。显示记录硬上限为 256，stable-key 历史绑定硬上限为 512；保护 active binding，仅淘汰最久未使用的 inactive binding。
- M3.1 每次刷新只读取一份 DisplayConfig snapshot，按唯一桌面 RECT 归一化 hardware/virtual clone；source key、fallback alias、mixed-validity 与失败恢复都采用整批原子语义。不同 source 共享一个 clone RECT 时只产生一个逻辑目标，扩展→复制→扩展的稳定绑定由测试覆盖。
- `WM_DISPLAYCHANGE`、显示相关 `WM_SETTINGCHANGE` 与 Overlay `WM_DPICHANGED` 合并到一条刷新状态机。尝试节拍约为 0/100/300/700/1200/1700 ms，最多 6 次，最初请求起算的 2 秒 deadline 不被重复消息延长；显示枚举或 Overlay 事务持续失败仍安全退出。
- 显示拓扑 readiness 与 Shell 任务栏 Carrier readiness 已解耦。可信 DisplayRegistry + exact Overlay 是显示提交门；任务栏批次若暂态失败，整批丢弃并发布当前非任务栏障碍物加 0 个旧任务栏 Carrier，绝不继承上一拓扑的承载面。500 ms 周期采样可原子恢复当前批次。
- `Shell_TrayWnd` / `Shell_SecondaryTrayWnd` 只使用结构化 `GetWindowRgn` 解析有效承载 RECT；例如副任务栏 outer 高 72 px、region `(0,12)-(1080,72)` 时，Carrier 使用下方 60 px，而不是错误使用透明的上方 12 px。该专用修正不推广到普通窗口，不进入 M4 可见区模型。
- 任务栏状态单独记录为 `ready/pending/recovered`，并由 session、topology sequence、generation 与 capture 绑定；`stale=0` 是硬约束。显示 Overlay 可以在安全 `pending` 下收敛，正式任务栏验收另用 probe 的 `-RequireTaskbarReady` 和 `TaskbarReadyMilliseconds`。

## 3. 核心模拟与接缝

- `DisplaySnapshot` 携带逻辑尺寸、像素尺寸和每轴像素/逻辑单位；`RenderFrame` 携带同样元数据且只包含一个 `DisplayId` 的粒子。
- 全局 `flakeCount` 按各显示器逻辑面积使用最大余数法分配，总数始终精确为 0/1000/5000。
- 新增或尺寸改变时，配额使用 30 个 fixed step 的整数累计节拍迁移，在约 0.5 模拟秒时精确收敛；显示器移除时立即回收到存活屏。
- 有向 `DisplayTransition` 只为真实接触且存在重叠区间的边生成；L 形局部接缝可以迁移，物理缺口与外边缘重生。迁移只改变粒子所属 `DisplayId`，不会复制粒子。
- 固定 seed 组合回放覆盖拓扑变化、跨接缝和 gap respawn，并逐步比较所有显示器的 `RenderFrame` 与统计。
- 圆形粒子以 `center.y + radius` 与矩形 Carrier 顶边相切；落地后融化会按当前半径重新锚定。仅在生成 `RenderFrame` 时对 landed 粒子应用 `0.20 × radius` 的视觉接触 inset，物理位置、TOI、支撑判定和 Direct2D 边界不变。
- M3 adapter 仍只投影 M2 的简化矩形 Carrier。没有实现 M4 的稳定 WindowId、真实可见顶边/遮挡片段，也没有实现 M5 高度场、雪堆或质量沉积。

## 4. 构建与自动测试

普通 PowerShell 的 PATH 不含 CMake/CTest，实际使用 VS 内置绝对路径：

```powershell
$CMake = 'C:\Program Files\Microsoft Visual Studio\18\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe'
$CTest = 'C:\Program Files\Microsoft Visual Studio\18\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\ctest.exe'

& $CMake --preset windows-msvc-debug
& $CMake --build --preset windows-msvc-debug --clean-first
& $CTest --preset windows-msvc-debug

& $CMake --preset windows-msvc-release
& $CMake --build --preset windows-msvc-release --clean-first
& $CTest --preset windows-msvc-release

& $CMake --preset windows-clangcl-debug
& $CMake --build --preset windows-clangcl-debug --clean-first
& $CTest --preset windows-clangcl-debug
```

最终结果：

- MSVC x64 Debug：clean 构建成功，0 warning，CTest 4/4。
- MSVC x64 Release：clean 构建成功，0 warning，CTest 4/4。
- ClangCL x64 Debug：`yuki_core_tests`、`yuki_windows`、`yuki_windows_tests`、`yuki_windows_display_retry_tests` clean 构建成功，0 warning，CTest 4/4。
- 三套直接运行均为 `PASS: 182 core checks`、`PASS: 667 Windows display checks`、`PASS: 88 display retry checks`。
- `M3LiveProbe.ps1 -ContractTest` 在 Windows PowerShell 5.1 下为 `PASS: 18 M3 live-probe contract checks`；AST parser 通过。
- 核心公共头平台隔离检查继续通过。

测试覆盖负 X/Y、125%/150% 混合 DPI、横竖屏、半开边界、坐标往返、partial seam/L 形/物理 gap、hardware/virtual clone 去重、扩展↔复制稳定 ID、mixed-validity 原子拒绝、DisplayId 移除再加入、原子失败保留、100 次到离场循环、320 个唯一虚拟 source 的有界历史、2 秒/6 次刷新、陈旧 timer、任务栏 Region 与零 stale Carrier、全局配额、0.5 秒重配、无复制、无 NaN/Inf 和确定性组合回放。

## 5. 当前实机与最终 60 秒 soak

最新版当前双屏探针运行在线程 PMv2 context 下，结果：

```text
controller: 1（隐藏）
monitor rects: 0,0,2560,1440; 2560,-335,3640,1585
overlay rects: 0,0,2560,1440; 2560,-335,3640,1585
overlay / monitor: 2 / 2
owner、popup/ex-style、可见性、no-activate、PMv2: PASS
矩形误差: 0 px
taskbar state: ready；observed/carriers: 2/2；stale: 0
```

物理项目最终结果：A/B 使用各自当时的现场 probe/视觉基线签收；C–F 使用同一最终 Release 长会话 PID 13296 和新版严格 probe。

| 项目 | Overlay 收敛 | 任务栏 ready | 实测结果 |
|---|---:|---:|---|
| A 当前错位双屏 | 基线 | 基线 | PASS，2 monitor / 2 Overlay，0 px |
| B 真实负 X | 现场基线 | 现场基线 | PASS，项目所有者确认雪花、鼠标与任务栏接触正常 |
| C 拔出副屏 | 47 ms | 459 ms | PASS，1/1，0 px |
| C 重新接回 | 141 ms | 815 ms | PASS，2/2，0 px |
| D 副屏竖→横 | 78 ms | 596 ms | PASS，横屏 RECT `(2560,-335)-(4480,745)` |
| D 副屏横→竖 | 47 ms | 293 ms | PASS，恢复 `(2560,-335)-(3640,1585)` |
| E 副屏设为主屏 | 63 ms | 391 ms | PASS，原主屏进入负 X，2/2，0 px |
| E 恢复原主屏 | 62 ms | 572 ms | PASS，2/2，0 px |
| F 扩展→复制 | 47 ms | 4518 ms | PASS，1 个唯一逻辑目标/Overlay，程序存活、`stale=0`、视觉正常；任务栏延迟为已批准限制 |
| F 复制→扩展 | 109 ms | 1972 ms | PASS，2/2，0 px，视觉正常 |

B 负 X 现场 RECT 为主屏 `(0,0)-(2560,1440)`、副屏 `(-1080,-324)-(0,1596)`；副任务栏 outer `(-1080,1524)-(0,1596)`，window region 的有效 Carrier 为 `(-1080,1536)-(0,1596)`。最终长会话 PID 13296 在所有操作后通过 `WM_CLOSE` 正常退出：`result=0`、`failure_seen=0`，factory/target/bitmap/Overlay 均为 4/4，`resources_balanced=1`、`taskbar_state=ready`、`stale=0`。

最终 Release：

```powershell
.\out\build\windows-msvc-release\Release\yuki_windows.exe `
    --m1-soak-seconds 60 --seed 20260815
```

结果：

- 实际运行 60.032 秒，进程退出码 0。
- `M1_SOAK_RESULT status=PASS`；1271 帧，最大 timer gap 156 ms。
- 0→1000→5000 循环 6/6；最终 5000；invalid=0。
- 强制 D2D reset 1/1，全部 Overlay 恢复。
- active 阶段资源：GDI 11→11、USER 11→11、process handles 1970→1970。
- factory 2/2、render target 4/4、bitmap 4/4、Overlay HWND 2/2；`resources_balanced=1`。
- `topology_retry_pending=0`、`system_stable=1`、`log_write_failed=0`。
- taskbar 为 `ready`，observed/carriers 2/2，`stale=0`、`error_carrier=0`、`taskbar_coherent=1`。

60 秒是项目所有者此前批准的短时门槛，不代表 30 分钟或长期驻留验证。soak 自身没有改变物理显示拓扑；它不等同于、也未被用来替代上述另行完成的 A–F 硬件操作验收。

最新 Release 产物：

- 路径：`E:\PROJECT\Yuki\out\build\windows-msvc-release\Release\yuki_windows.exe`
- 大小：320000 bytes
- 时间：2026-08-18 20:26:27 +08:00
- SHA-256：`C30C2EEE0907982D6D5B850674AE2C6B12A9AE95F10918DCBFA57241E86FC099`

## 6. 修改范围

主要新增：

- `platform/windows/DisplayRegistry.h/.cpp`
- `platform/windows/DisplayRefreshRetry.h`
- `platform/windows/TaskbarSceneReadiness.h`
- `platform/windows/Yuki.manifest`
- `tests/windows/DisplayRegistryTests.cpp`
- `tests/windows/DisplayRefreshRetryTests.cpp`
- `tests/windows/M3LiveProbe.ps1`
- `docs/adr/0002-per-display-overlay-and-scene-units.md`
- `docs/M3_HANDOFF.md`

主要修改：

- 核心 geometry/scene/simulation/render 类型与测试；M3.1 仅收紧既有矩形 Carrier 的圆形粒子接触与 landed RenderFrame 锚点，没有新增雪堆模型。
- `LegacySceneAdapter`、`D2DParticleRenderer`、`Main.cpp`、`WindowUtils.h`。
- `CMakeLists.txt`、`CMakePresets.json`、`PROJECT_PLAN.md`。
- `snow.h` 仅修正 `Resource.h` 的大小写，使 ClangCL `/WX` 可复现构建。

## 7. 已知限制与后续需求

1. 复制模式中 Explorer 任务栏实测耗时 4518 ms 才从安全 `pending` 恢复为 `ready`；显示/Overlay 在 47 ms 已收敛，期间无陈旧 Carrier、无退出且视觉正常。该 Shell 异步延迟由项目所有者批准接受，但必须继续在诊断中显式记录。
2. 复制→扩展的任务栏恢复为 1972 ms，距 2 秒仅 28 ms；该数值不再是封板硬门，但是值得保留的现场性能基线。
3. 睡眠/唤醒、锁屏、显示器电源恢复和 8 小时驻留尚未做专项验证，属于 M8 长期可靠性范围，不回滚 M3 封板。
4. 项目所有者新增“雪花尺寸倍率、独立密度配置、可选每屏视觉修正”需求，已写入 `PROJECT_PLAN.md` 第 8.2.1 节和 M7 checklist；尚未实施，不属于 M3 封板内容。

## 8. 下一会话提示词

```text
接手 E:\PROJECT\Yuki。先完整阅读 docs/PROJECT_PLAN.md、docs/M1_HANDOFF.md、docs/M2_HANDOFF.md、docs/M3_HANDOFF.md 和 docs/adr/0002-per-display-overlay-and-scene-units.md，核对 M3.1 封板提交与干净工作区。M1–M3 已封板，不要重做显示拓扑或提前实施 M5 高度场。下一主里程碑是 M4 窗口场景、可见顶边与稳定身份；在开始前先按 PROJECT_PLAN 的 M4 退出标准建立最小夹具。新增雪花尺寸/密度/每屏修正需求已排入 M7，未经明确调整里程碑不得夹带实施。
```
