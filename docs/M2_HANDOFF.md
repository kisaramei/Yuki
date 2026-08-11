# M2 交接记录：抽取共享核心与可复现构建

> 日期：2026-08-12
> M1 基线：`0198d1f`（未推送）
> 范围：M2；没有进入 M3/M4/M5

## 1. 状态结论

M2 的代码实现、MSVC x64 Debug/Release 构建、核心测试、Windows GUI 验证和 Release 60 秒 soak 已完成并通过。

严格的 M2 完成门槛仍有一个环境阻塞：本机没有安装可用的 `clang-cl`/ClangCL 平台工具集，因此无法执行计划要求的 LLVM 核心构建和测试。不能宣称 clang-cl 已通过，也不应在补齐该验证前把 M2 标为完全关闭。

本轮其余结论：

- 根目录 CMake 已成为唯一构建真源。
- M1 的手写 solution/project 和无引用 `SnowEngine.*` 已在 M2 删除；M1 原貌可由提交 `0198d1f` 完整复现。
- M2 代码与文档将由区别于 M1 的独立本地提交保存；不推送。
- 当前负坐标双屏偏移继续保留给 M3，没有在 adapter 中偷偷修正。

## 2. 架构边界

实际数据流：

```text
WindowUtils / Win32 pointer sample
  -> LegacySceneAdapter
  -> DesktopSnapshot
  -> SceneTracker / CarrierSurface
  -> SnowSimulation
  -> RenderFrame
  -> D2DParticleRenderer
```

### 2.1 `yuki_core`

`yuki_core` 是纯 C++20 静态库，公共头位于 `core/include/yuki/`：

- `geometry/Types.h`：`SceneUnit`、`Vec2`、`Size`、半开 `Range`、半开 `Rect`。
- `scene/SceneTypes.h`：`DisplayId`、`CarrierId`、`DisplaySnapshot`、`DesktopSnapshot`、`CarrierSurface`、`PointerSample`、`PointerState`、`TrackedScene`。
- `scene/SceneTracker.h`：不可变 snapshot 对账和鼠标历史推进。
- `config/SnowConfig.h`：0–5000 粒子、0.1–3.0 速度倍率、-2.0–2.0 风力及鼠标交互开关。
- `simulation/DeterministicRng.h`：固定整数映射和固定 12 样本正态近似，不使用标准 distribution。
- `simulation/FixedStepScheduler.h`：精确 60 Hz、最多补 4 步、超额丢弃并计数。
- `simulation/SnowSimulation.h`：粒子状态、每秒物理参数、风、摆动、鼠标斥力、简单 Carrier 碰撞、融化和重生。
- `render/RenderFrame.h`：只包含显示 ID、逻辑尺寸、模拟 tick 和 `ParticleInstance`。

核心公共头没有 Windows SDK、原生句柄、COM、Direct2D、AppKit/Metal、locale、`wchar_t` 或平台路径格式。CTest 中的文本扫描会阻止这些依赖重新渗入。

### 2.2 Windows 层

- `LegacySceneAdapter` 把当前 `Obstacle/RECT` 和 `POINT` 转成核心数据。
- adapter 暂时只产生一个 synthetic display；不做显示器枚举、DPI、热插拔或坐标平移。
- `D2DParticleRenderer` 独占 factory、render target、雪花 bitmap 和设备资源计数。
- renderer 的帧输入只有 `const RenderFrame&`，不包含也不访问 `SnowSimulation`。
- `Main.cpp` 继续负责 UI、托盘、Overlay、窗口枚举、鼠标读取、单调时钟、日志、seed 和 soak。

M2 的 `CarrierSurface` 只承载当前粒子碰撞所需的矩形、顺序和 `canCarrySnow`。没有实现 M4 的稳定窗口身份、可见顶边区间、任务栏/全屏重写，也没有实现 M5 的雪堆、高度场或质量沉积。

## 3. 固定调度与视觉换算

- 平台层使用 `std::chrono::steady_clock` 提供经过时间。
- 核心调度器固定步长为 1/60 秒；单帧最多执行 4 步，剩余完整步丢弃，不在暂停后巨量补帧。
- 旧版约 30 FPS 的逐帧量先换算成每秒量，再按 1/60 推进：
  - 下落速度：旧 `speed` × 30 SceneUnit/s。
  - 风：`0.5 × wind × fallSpeedPerSecond`。
  - 摆动速度幅度：15 SceneUnit/s。
  - 相位速度：`2.1 - 0.15 × radius` rad/s。
  - 融化：0.15 life/s。
  - 鼠标最大推力：600 SceneUnit/s；保留旧版额外 10% 横向推力。
- 同一个 `TrackedScene.pointer.moving` 会覆盖当前帧全部子步，不会在第一步后被消费。

## 4. 确定性与核心测试

`tests/core/CoreTests.cpp` 是无窗口、无联网依赖的轻量测试程序。当前直接运行结果为：

```text
PASS: 120 core checks
```

覆盖内容：

- 几何半开区间和配置范围。
- MT19937 原始序列、整数到 float 的固定映射、固定 12 样本 normal golden。
- 极端但有限 uniform 区间不产生 NaN/Inf。
- 0/1000/5000 动态数量；0→5000 使用顶部重生带。
- 5000 粒子每一个固定步均保持字段有效。
- 速度倍率、风、鼠标斥力及同一鼠标样本覆盖 4 个子步。
- 首次鼠标采样、移动速度、静止历史推进和失效后重建基线。
- Carrier 碰撞、融化、失去支撑、底边重生、前后顺序遮挡和不可承载前景。
- 固定 1/60 步、最多 4 步、超额丢弃和 reset。
- 相同 seed/输入产生逐字段完全相同的 `RenderFrame`；不同 seed 改变回放。
- 无窗口系统也能独立推进完整模拟并生成 `RenderFrame`。
- 8 个核心公共头的平台依赖扫描。

粒子 vector 在构造时 reserve 5000，配置硬限制为 5000；`RenderFrame` 同样不会超过粒子上限。

## 5. 构建入口和结果

普通 PowerShell 的 PATH 没有 CMake/CTest。实际使用：

```powershell
$env:PATH = $null
$YukiCMake = 'C:\Program Files\Microsoft Visual Studio\18\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe'
$YukiCTest = 'C:\Program Files\Microsoft Visual Studio\18\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\ctest.exe'

& $YukiCMake --preset windows-msvc-debug
& $YukiCMake --build --preset windows-msvc-debug
& $YukiCTest --preset windows-msvc-debug

& $YukiCMake --preset windows-msvc-release
& $YukiCMake --build --preset windows-msvc-release
& $YukiCTest --preset windows-msvc-release
```

两个 preset 使用 `Visual Studio 18 2026` x64 generator，但没有在 CMake 中硬编码 `v145`。实际选择 MSVC 19.51.36252、工具集 14.51.36231 和 Windows SDK 10.0.26100.0。

结果：

- Debug clean configure/build：成功，0 警告、0 错误。
- Release clean configure/build：成功，0 警告、0 错误。
- 两配置均实际启用 C++20、`/W4 /WX /permissive- /utf-8`。
- Debug CTest：2/2 通过。
- Release CTest：2/2 通过。
- 目标：`yuki_core`、`yuki_windows`、`yuki_core_tests` 均成功生成。

首次在文件系统沙箱内直接 clean configure 时，VS generator 找到 SDK 但无法访问 C++ compiler。清理不完整 cache 后，使用上述 `$env:PATH=$null` 并在获准的本机构建进程中重跑成功；这不是源码编译失败。

## 6. Windows GUI 与 60 秒 soak

普通 Release 启动验证：

- 找到 class=`SnowWindowClass`、title=`snow` 的 Overlay。
- 找到设置窗口 `女仆酱的雪花控制台`。
- 向主窗口发送托盘“退出”使用的同一 `WM_COMMAND/IDM_TRAY_EXIT` 路径。
- 进程优雅退出，exit code 0。

最终 Release soak：

```powershell
.\out\build\windows-msvc-release\Release\yuki_windows.exe `
    --m1-soak-seconds=60 --seed=20260812
```

结果：

- 实际运行：60.016 秒。
- 真实进程退出码：0。
- `M1_SOAK_RESULT status=PASS`。
- 总帧数：1276。
- 最大 timer 间隔：78 ms。
- 粒子切换：6/6；最终 5000。
- 无效粒子：0。
- 主动设备资源重建：1/1，恢复成功。
- render target：创建 2、释放 2。
- bitmap：创建 2、释放 2。
- `resources_balanced=1`，`log_write_failed=0`。
- fixed-step 丢弃累计为 1，来自启动期一次约 82 ms 的瞬态；调度器按设计限幅，没有积累补帧债务。

运行期外部抽样（忽略进程退出后的终止样本）：

- Working Set：约 43.15 MiB → 48.89 MiB。
- Private Bytes：约 62.24 MiB；资源重建时短暂到 94.91 MiB，之后稳定约 67.55 MiB。
- 总句柄：1111 → 1112，并保持稳定。

该 60 秒是本轮获准的短时验收，不等价于 30 分钟或长期可靠性测试。

## 7. clang-cl 阻塞

实际检查结果：

- PATH 中 `clang-cl.exe`、`clang.exe`、`lld-link.exe` 均不存在。
- `C:\Program Files\LLVM`、`C:\Program Files (x86)\LLVM` 和 VS 的两条 LLVM compiler 路径均无 `clang-cl.exe`。
- `vswhere -requires Microsoft.VisualStudio.Component.VC.Llvm.Clang` 返回空。
- VS LLVM 目录只有 `clang-format.exe`、`clang-tidy.exe`，不能代替编译器。
- 实际执行 `-T ClangCL` configure 返回 `MSB8020`：找不到 ClangCL 生成工具，0 警告、1 错误。

解除阻塞后应执行：

```powershell
& $YukiCMake -S . -B .\out\build\windows-clang-debug `
    -G 'Visual Studio 18 2026' -A x64 -T ClangCL
& $YukiCMake --build .\out\build\windows-clang-debug --config Debug
& $YukiCTest --test-dir .\out\build\windows-clang-debug `
    -C Debug --output-on-failure --no-tests=error
```

只有该组测试实际通过后，才能把 M2 的 clang-cl 条目和严格完成状态关闭。

## 8. 修改范围

新增：

- `CMakeLists.txt`
- `CMakePresets.json`
- `cmake/CheckCoreHeaders.cmake`
- `core/include/yuki/**`
- `core/src/**`
- `platform/windows/LegacySceneAdapter.*`
- `platform/windows/D2DParticleRenderer.*`
- `tests/core/CoreTests.cpp`
- `docs/M2_HANDOFF.md`

修改：

- `snow/src/Main.cpp`
- `docs/PROJECT_PLAN.md`
- `docs/M1_HANDOFF.md`（补充 M2 后的历史构建说明）

删除：

- `snow.sln`
- `snow/snow.vcxproj`
- `snow/snow.vcxproj.filters`
- `snow/src/SnowEngine.h`
- `snow/src/SnowEngine.cpp`

明确没有实施：

- M3 每屏 Overlay、多屏坐标、DPI、热插拔。
- M4 窗口可见顶边、稳定 ID、全屏/任务栏场景重写。
- M5 高度场、连续雪堆、沉积质量。

## 9. 已知风险和下一步

- clang-cl 验收被本机缺失工具链阻塞，是当前唯一严格 M2 完成缺口。
- 当前 single-overlay/global-local 混用仍会在负坐标双屏上产生约 185 px 偏移；这是 M3 的首要已知问题。
- `LegacySceneAdapter` 的 Carrier ID 每次 snapshot 重建，M2 不承诺跨帧窗口身份；稳定身份属于 M4。
- 60 秒 soak 不能证明长时间内存、句柄、睡眠/RDP/GPU reset 可靠性。
- 开始 M3 前先安装/启用 VS ClangCL 组件并补跑上述核心测试；通过后再建立每屏 Overlay、display-local 坐标和 DPI 契约。
