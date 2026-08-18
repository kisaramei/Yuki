# M3 交接记录：每屏 Overlay、多屏与 DPI

> 日期：2026-08-13；M3.1 物理验收基线：2026-08-18；M3.2.1 正式封板：2026-08-19
> 起始基线：`eb00b74`（M1/M2 已封板）；M3 基线：`1b2b3d8`；M3.1 加固提交：`9c1ff68`；M3.2 验收基线 HEAD：`395814c`
> 范围：仅 M3；未进入 M4/M5

> 后续状态：M4 已于 2026-08-19 完成；本文件保留为 M3 历史交接，当前边界与验收见 `M4_HANDOFF.md`。

## 1. 状态结论

M3.1 的 A–F 物理验收基线已经完成；M3.2/M3.2.1 已通过三套工具链、独立 Release 60 秒 soak 与专项状态机验收，并随 checkpoint 纳入版本控制，**M3.2.1 已正式封板**。每个唯一逻辑显示目标拥有独立 Overlay 与 Direct2D renderer，核心统一使用 display-local SceneUnit（Windows 为 DIP），显示器 DPI、负坐标、接缝、镜像去重、热插拔 diff、DisplayConfig 原子快照、任务栏 Region 和 in-flight follow-up 均有自动测试。本轮没有伪造或重跑 A–F 物理记录。M4 的后续实现与验收不反写本节历史，见 `M4_HANDOFF.md`。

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
- `WM_DISPLAYCHANGE`、显示相关 `WM_SETTINGCHANGE` 与 Overlay `WM_DPICHANGED` 合并到一条刷新状态机。尝试节拍约为 0/100/300/700/1200/1700 ms，最多 6 次，当前序列最早 observed 请求起算的 2 秒 deadline 不被重复消息延长；显示枚举或 Overlay 事务持续失败仍安全退出。
- M3.2 修复了成功事务吞掉 in-flight 新事件的竞态；M3.2.1 修正了 follow-up 错从 promotion 时刻重起 2 秒 deadline 的问题。in-flight observed B/C 的 reason 做 OR，时间取最早实际到达值；A 失败、退避、timer 与重试均保留这组状态，但继续使用 A 原有 attempts/backoff/start/deadline。A 成功后 follow-up 的 attempts 重置为 0、backoff 恢复为 100 ms，`startedAt=earliest follow-up arrival`、`deadlineAt=startedAt+2000 ms`，首次完整刷新立即 Post；100 ms 只用于该次刷新失败后的首次 retry。promotion 时已经到 deadline 则不 Post 并安全终止。promoted follow-up queued 期间的新 reason 只并入当前序列且不续期；只有它进入 in-flight 后到达的真实 D 才形成下一代 follow-up。
- Overlay 事务自身同步触发的 `WM_DPICHANGED` 只有在 in-flight、DisplayId 唯一匹配且 X/Y DPI 与当前 candidate 完全一致时才标为 `transactionGenerated` 并忽略；不同或无法证明的 DPI 仍作为 observed 请求。这样阻断自产消息循环，同时不以相同 reason bit 误判第二次真实变化。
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
- 三套直接运行均为 `PASS: 182 core checks`、`PASS: 667 Windows display checks`、`PASS: 143 display retry checks`。M3.2.1 的精确断言覆盖 A@1000/B@1100 的到达锚定、B/C OR、乱序输入取最早、A 失败/退避全过程保留 follow-up、仅余 1 ms、promotion 等于/超过 deadline、A 自身 deadline 优先、generated DPI 不污染状态、A→B→D 链式归零，以及 Main-like action router 的 post/fail 计数。
- `M3LiveProbe.ps1 -ContractTest` 在 Windows PowerShell 5.1 下为 `PASS: 18 M3 live-probe contract checks`；AST parser 通过。
- 核心公共头平台隔离检查继续通过。

测试覆盖负 X/Y、125%/150% 混合 DPI、横竖屏、半开边界、坐标往返、partial seam/L 形/物理 gap、hardware/virtual clone 去重、扩展↔复制稳定 ID、mixed-validity 原子拒绝、DisplayId 移除再加入、原子失败保留、100 次到离场循环、320 个唯一虚拟 source 的有界历史、2 秒/6 次刷新、arrival-anchored in-flight follow-up、陈旧 timer、任务栏 Region 与零 stale Carrier、全局配额、0.5 秒重配、无复制、无 NaN/Inf 和确定性组合回放。HWND-free synthetic seam 证明状态机精确发出两次刷新动作，Main 把第二次动作接回完整枚举入口；它不冒充真实 HWND/硬件竞态或两次原生 `QueryDisplayConfig` 观测，ContractTest 18 项也不冒充覆盖该状态机。

## 5. M3.1 物理验收历史基线与 M3.2.1 最终 60 秒 soak

M3.1 当时的双屏探针基线运行在线程 PMv2 context 下，结果：

```text
controller: 1（隐藏）
monitor rects: 0,0,2560,1440; 2560,-335,3640,1585
overlay rects: 0,0,2560,1440; 2560,-335,3640,1585
overlay / monitor: 2 / 2
owner、popup/ex-style、可见性、no-activate、PMv2: PASS
矩形误差: 0 px
taskbar state: ready；observed/carriers: 2/2；stale: 0
```

物理项目为 M3.1 历史结果：A/B 使用各自当时的现场 probe/视觉基线签收；C–F 使用同一最终 Release 长会话 PID 13296 和新版严格 probe。M3.2/M3.2.1 没有重跑这些操作。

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
    --m1-soak-seconds 60 --seed 20260818
```

结果：

- 独立最终验收实际运行 60.016 秒，进程 PID 18764、session 80591251310550 自行退出，退出码 0。
- `M1_SOAK_RESULT status=PASS`；1276 帧，最大 timer gap 140 ms。
- 0→1000→5000 循环 6/6；最终 5000；invalid=0。
- 强制 D2D reset 1/1，全部 Overlay 恢复。
- active 阶段资源：GDI 11→11、USER 11→11、process handles 1970→1970。
- factory 2/2、render target 4/4、bitmap 4/4、Overlay HWND 2/2；`resources_balanced=1`。
- `topology_retry_pending=0`、`system_stable=1`、`log_write_failed=0`。
- taskbar 为 `ready`，observed/carriers 2/2，`stale=0`、`error_carrier=0`、`taskbar_coherent=1`。

60 秒是项目所有者此前批准的短时门槛，不代表 30 分钟或长期驻留验证。soak 自身没有改变物理显示拓扑；它不等同于、也未被用来替代上述另行完成的 A–F 硬件操作验收。

最新 Release 产物：

- 路径：`E:\PROJECT\Yuki\out\build\windows-msvc-release\Release\yuki_windows.exe`
- 大小：322048 bytes
- 时间：2026-08-19 00:13:52.771 +08:00
- SHA-256：`4602504BBF2FB0D1FD5C9A198AAF1C66006C56C5AAFDD173F8058E91E7F05098`

## 6. 修改范围

以下是 M3–M3.2.1 的累计范围；M3.2.1 的精确工作树 diff 见 `docs/evidence/M3_2_ACCEPTANCE.md`。

主要新增：

- `platform/windows/DisplayRegistry.h/.cpp`
- `platform/windows/DisplayRefreshRetry.h`
- `platform/windows/TaskbarSceneReadiness.h`
- `platform/windows/Yuki.manifest`
- `tests/windows/DisplayRegistryTests.cpp`
- `tests/windows/DisplayRefreshRetryTests.cpp`
- `tests/windows/M3LiveProbe.ps1`
- `docs/evidence/M3_2_ACCEPTANCE.md`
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
3. 睡眠/唤醒、锁屏、显示器电源恢复和 8 小时驻留尚未做专项验证，属于 M8 长期可靠性范围，不阻止本次 checkpoint，但不应被写成已验证。
4. 项目所有者新增“雪花尺寸倍率、独立密度配置、可选每屏视觉修正”需求，已写入 `PROJECT_PLAN.md` 第 8.2.1 节和 M7 checklist；尚未实施，不属于 M3.2.1 范围。
5. 正常的运行期分辨率、DPI、主屏、热插拔和 clone/extend 演进要求 `QueryDisplayConfig` 成功返回完整 source identity snapshot。若它长期不可用，GDI fallback-only 只保证以有效、非空且 alias 可归一化的 observation 首次启动、exact-equivalent 刷新与 last-known-good 安全；非等价 observation 持续存在时会原子拒绝，并在以最早 observed 事件到达时刻锚定的 2 秒/最多 6 次重试后安全退出。没有在 M3.2.1 中冒险把不稳定 `\\.\DISPLAYn` alias 扩展成动态身份系统。

## 8. 下一会话提示词

```text
接手 E:\PROJECT\Yuki。M3.2.1 已正式封板；本提示是历史交接，当前状态先阅读 M4_HANDOFF。不要重做 M3 显示拓扑、提前实施 M5 高度场，或夹带已排入 M7 的雪花尺寸/密度/每屏修正需求。
```
