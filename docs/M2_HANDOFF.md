# M2 交接记录：抽取共享核心与可复现构建

> 日期：2026-08-12
> M1 基线：`0198d1f`（未推送）
> 范围：M2；没有进入 M3/M4/M5

## 1. 状态结论

M2 已正式封板。代码实现、MSVC x64 Debug/Release、ClangCL x64 Debug 核心构建、核心测试、Windows GUI 构建/启动验证和 Release 60 秒 soak 均已完成并通过。

本轮其余结论：

- 根目录 CMake 已成为唯一构建真源。
- M1 的手写 solution/project 和无引用 `SnowEngine.*` 已在 M2 删除；M1 原貌可由提交 `0198d1f` 完整复现。
- M2 主体提交为 `94d9d0d`；ClangCL 与输入契约收尾由后续独立本地提交保存；均不推送。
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
- `scene/SceneTypes.h`：`DisplayId`、`CarrierId`、`DisplaySnapshot`、`DesktopSnapshot`、`CarrierSurface`、携带 `DisplayId` 的 `PointerSample`/`PointerState`、`TrackedScene`。
- `scene/SceneTracker.h`：不可变 snapshot 对账、按显示目标隔离的鼠标历史和零 fixed-step 帧输入锁存。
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
- 移动输入会锁存到至少一个 fixed step 真正观察到它；零步帧不会吞掉移动。一个补帧批次的 2–4 步共享同一移动状态，批次结束后由主循环显式确认消费。
- 指针失效或切换 `DisplayId` 会清除旧锁存；跨显示目标的首个样本只建立局部历史基线，不计算跨屏速度。
- `SnowSimulation` 只对 `pointer.displayId == particle.displayId` 的粒子施加鼠标力。

## 4. 确定性与核心测试

`tests/core/CoreTests.cpp` 是无窗口、无联网依赖的轻量测试程序。当前直接运行结果为：

```text
PASS: 144 core checks
```

覆盖内容：

- 几何半开区间和配置范围。
- MT19937 原始序列、整数到 float 的固定映射、固定 12 样本 normal golden。
- 极端但有限 uniform 区间不产生 NaN/Inf。
- 0/1000/5000 动态数量；0→5000 使用顶部重生带。
- 5000 粒子每一个固定步均保持字段有效。
- 速度倍率、风、鼠标斥力及同一鼠标样本覆盖 4 个子步。
- 首次鼠标采样、移动速度、静止历史推进、DisplayId 切换、未知 DisplayId 拒绝和失效后重建基线。
- 零步帧锁存移动、下一 fixed step 实际消费斥力、消费后不永久重放。
- 鼠标交互关闭或粒子数为 0 时仍推进历史，重新启用后不重放旧移动。
- 同屏指针产生斥力；其他 DisplayId 的指针不影响当前显示目标粒子。
- Carrier 碰撞、融化、失去支撑、底边重生、前后顺序遮挡和不可承载前景。
- 固定 1/60 步、最多 4 步、超额丢弃和 reset。
- 相同 seed/输入在 tick 0 和推进 240 步后均产生逐字段完全相同的 `RenderFrame`。
- 不同 seed 接收相同输入并同样推进 240 步；在相同 `simulationTick` 下保持元数据一致且粒子状态不同，消除旧测试只因 `tick 240 != 0` 而通过的假阳性。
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

& $YukiCMake --preset windows-clangcl-debug
& $YukiCMake --build --preset windows-clangcl-debug
& $YukiCTest --preset windows-clangcl-debug
```

三个 preset 都使用 `Visual Studio 18 2026` x64 generator，且没有在 CMake 中硬编码 `v145`。MSVC 两套实际选择 MSVC 19.51.36256、工具集 14.51.36231 和 Windows SDK 10.0.26100.0；ClangCL 套件实际选择 Clang 22.1.3、target `x86_64-pc-windows-msvc`。

告警策略按编译前端分三路：

- MSVC：`/W4 /WX /permissive- /utf-8`。
- `CMAKE_CXX_COMPILER_ID=Clang` 且 `CMAKE_CXX_COMPILER_FRONTEND_VARIANT=MSVC` 的 clang-cl：使用 MSVC 风格 `/W4 /WX /utf-8`，并由生成工程设置 `ConformanceMode=true`；不使用 `-Wall` 或 `/Wall`。clang-cl 22.1.3 的命令行没有重复打印 `/permissive-`，其默认即 non-permissive。
- GNU Clang、Apple Clang、GCC：`-Wall -Wextra -Wpedantic -Wconversion -Wshadow -Werror`。

`windows-clangcl-debug` 的 build preset 只构建 `yuki_core_tests` 及其 `yuki_core` 依赖；test preset 按 `core` label 运行核心程序和公共头平台隔离检查，不把 Windows GUI 的额外 Clang 警告范围混入 M2 资格门。

结果：

- Debug clean configure/build：成功，0 警告、0 错误。
- Release clean configure/build：成功，0 警告、0 错误。
- 两配置均实际启用 C++20、`/W4 /WX /permissive- /utf-8`。
- Debug CTest：2/2 通过。
- Release CTest：2/2 通过。
- ClangCL Debug clean configure/build：成功，0 警告、0 错误。
- ClangCL 配置识别为 `Clang 22.1.3 with MSVC-like command-line`；verbose 命令确认 `clang-cl.exe /std:c++20 /W4 /WX /utf-8`，生成工程以 `ConformanceMode=true` 表示 `/permissive-`，且没有 `-Wall` 或 `/Wall`。
- ClangCL Debug CTest：2/2 通过。
- MSVC Debug、MSVC Release、ClangCL Debug 直接运行核心程序均为 `PASS: 144 core checks`；固定 seed golden/replay 在两种编译器下均通过。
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

## 7. ClangCL 资格验证

- VS Clang 与 ClangCL Toolset 已安装，编译器路径为 `C:\Program Files\Microsoft Visual Studio\18\Community\VC\Tools\Llvm\x64\bin\clang-cl.exe`。
- 版本为 Clang 22.1.3，target 为 `x86_64-pc-windows-msvc`。
- 普通 PowerShell 没有把 clang-cl、CMake 或 CTest 加入 PATH；这是环境入口差异，不影响 VS Toolset 与绝对路径 preset 使用。
- 旧失败的根因不是编译器缺失，而是 CMake 把 clang-cl 误归入 GNU 风格 Clang，传入 `-Wall -Werror`；Visual Studio 将其映射成 clang-cl `/Wall`，把兼容性诊断升为错误。
- 修正前端分支后，正式 `windows-clangcl-debug` configure、build、CTest 全部通过，M2 的 LLVM 资格门已关闭。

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

- 当前 single-overlay/global-local 混用仍会在负坐标双屏上产生约 185 px 偏移；这是 M3 的首要已知问题。
- `LegacySceneAdapter` 的 Carrier ID 每次 snapshot 重建，M2 不承诺跨帧窗口身份；稳定身份属于 M4。
- 60 秒 soak 不能证明长时间内存、句柄、睡眠/RDP/GPU reset 可靠性。
- M3 从每屏 Overlay、display-local 坐标、DPI 与热插拔开始；M4 的稳定窗口身份/可见顶边和 M5 的高度场仍不得提前混入。
