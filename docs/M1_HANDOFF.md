# M1 交接记录：稳定当前 Windows MVP

> 日期：2026-08-12
> 分支：`master`
> 范围：仅 M1；未进入 M2 及后续里程碑

> M2 后注：M1 原貌已固定在提交 `0198d1f`。M2 将根 CMake 设为唯一构建真源并删除旧 `.sln/.vcxproj` 与 `SnowEngine.*`；本文件中的 MSBuild 命令是 M1 历史复现记录，不是当前分支的构建入口。

## 1. 当前结论

M1 的代码实现、x64 Debug/Release 构建和短时运行验证已经完成。

项目所有者在 2026-08-12 明确同意把原计划的 30 分钟基线测试缩短为 1 分钟。因此：

- 按本次会话约定，M1 已完成。
- 严格对照 `PROJECT_PLAN.md` 的原始退出标准，30 分钟长稳测没有执行，不能据此宣称长期驻留已经验证。
- 当前没有开始 CMake 迁移、多屏重写、窗口场景重写或积雪高度场。

## 2. 实现内容

### 2.1 构建基线

- 删除 Debug/Release 的 Win32/x86 配置，只保留 x64。
- 平台工具集由未安装的 `v143` 改为本机 `v145`。
- Windows SDK 固定为本机 `10.0.26100.0`。
- Debug/Release 共用 `src`、`res` include 配置。
- 启用 `/W4`、`/utf-8`、`/permissive-`。
- 将原 CP936 编码的 `SnowEngine.*`、`WindowUtils.h` 规范为 UTF-8。

### 2.2 粒子状态与随机数

- 为 `Snowflake` 全部字段提供明确初值。
- 启动的 1000 片雪仍保持原有尺寸、速度和开场分布，避免 M1 改变基本视觉。
- 动态增加粒子时使用完整重生路径，不再读取未初始化的 `speed`、`size`、`angle`、`life` 或 `maxSize`。
- 引擎保存最近有效屏幕尺寸，保证动态新增粒子可以立即正确初始化。
- 鼠标首个样本只建立基线；每次更新都会推进历史，包括交互关闭和粒子数为 0 时。
- 均匀分布和正态分布共用一个成员 `std::mt19937`。
- 新增固定种子入口：`--seed <uint32>` 或 `--seed=<uint32>`。
- 无效粒子统计检查有限数、寿命、尺寸与最大尺寸等状态不变量。

### 2.3 Direct2D 资源

- 删除 Main 中未参与实际绘制的全局 radial brush/gradient stops 路径和无用 Render 参数。
- factory 作为进程级资源，只创建一次。
- render target 和雪花 bitmap 作为设备级资源集中创建、释放。
- 使用 `ComPtr` 管理 COM 对象。
- 释放顺序固定为：引擎 bitmap → render target → factory。
- 创建兼容 target、gradient stops、brush、内部 `EndDraw` 和 `GetBitmap` 的 HRESULT 均会检查；只有完整成功才提交 bitmap。
- Engine 或外层 `EndDraw` 任一返回 `D2DERR_RECREATE_TARGET` 都会触发设备资源重建。
- 内部记录 target/bitmap 创建、释放和存活数量。

### 2.4 日志与 M1 测试入口

- 本地日志：`%LOCALAPPDATA%\Yuki\yuki-m1.log`。
- 日志大小上限为 1 MiB，超过后截断重写。
- 记录帧工作时间、timer 间隔、粒子数、着陆数、无效粒子数和 D2D 资源计数。
- 新增自动测试入口：`--m1-soak-seconds <seconds>`。
- soak 模式不会自动弹出设置窗口；普通启动行为不变。
- soak 模式使用固定种子、自动循环 `0 → 1000 → 5000`、主动回收并重建设备资源、到期后优雅退出。
- 测试只有在跑满时长、完成预期切换/重建、最终渲染健康、粒子数匹配且资源配平时才能输出 PASS；提前退出或 UI 长时间卡住会失败。
- 日志 `WriteFile` 失败或部分写入会形成粘性失败；soak 必须以非零退出并输出 debug-only FAIL 兜底，不能保留 PASS。
- 机器可读摘要格式以 `M1_SOAK_RESULT` 开头。

### 2.5 Win32 失败路径

- 正确处理 `GetMessage == -1`，不再读取未初始化 `MSG`；错误路径显式销毁主窗口并复用 timer、设置窗口和托盘的统一清理。
- `GetCursorPos` 失败时使用上一有效样本。
- 矩形和类名缓冲区先清零，并检查 `GetClientRect`、`GetWindowRect`、`GetClassNameW` 和 DWM fallback 结果。
- `WindowUtils` 按 HWND 排除自身 Overlay，不再只依赖类名。
- 检查虚拟屏尺寸、timer 创建、窗口注册和关键初始化结果。
- 设置窗口销毁后清空保存的 HWND，允许再次打开。

## 3. 修改文件

- `snow.sln`
- `snow/snow.vcxproj`
- `snow/src/Main.cpp`
- `snow/src/SnowEngine.cpp`
- `snow/src/SnowEngine.h`
- `snow/src/WindowUtils.h`
- `docs/M1_HANDOFF.md`（本文件）
- `docs/PROJECT_PLAN.md`（记录 M1 的 60 秒封板决议并更新里程碑状态）

`docs/PROJECT_PLAN.md` 是本轮开始时已有的未跟踪规划文档；其原有规划内容被完整保留，本轮只更新 M1 封板状态与经批准的测试时长例外。

## 4. 本机工具链

- Visual Studio Community 2026：18.8.2
- MSBuild：18.8.2.30814
- MSVC：14.51.36231 / `v145`
- Windows SDK：10.0.26100.0
- 目标：Windows x64 GUI

当前 Codex 桌面进程环境同时包含大小写不同的 `Path` 与 `PATH`，会触发 MSBuild 18 的环境字典冲突。仅在本会话的 PowerShell 子进程中先执行 `$env:PATH=$null` 即可；这不会修改系统环境变量。

构建命令：

```powershell
$env:PATH = $null

& 'C:\Program Files\Microsoft Visual Studio\18\Community\MSBuild\Current\Bin\amd64\MSBuild.exe' `
    .\snow.sln /t:Rebuild /m /p:Configuration=Debug /p:Platform=x64

& 'C:\Program Files\Microsoft Visual Studio\18\Community\MSBuild\Current\Bin\amd64\MSBuild.exe' `
    .\snow.sln /t:Rebuild /m /p:Configuration=Release /p:Platform=x64
```

最终结果：

- Debug x64：成功，0 警告，0 错误。
- Release x64：成功，0 警告，0 错误。
- 产物：`x64/Debug/snow.exe`、`x64/Release/snow.exe`。

## 5. 最终 60 秒运行结果

最终验收使用最新 Release x64：

```powershell
.\x64\Release\snow.exe --m1-soak-seconds=60 --seed=20260812
```

结果：

- 实际运行：60.031 秒。
- 进程退出码：0。
- `M1_SOAK_RESULT status=PASS`。
- 总帧数：1280；要求至少 600。
- 最大 timer 间隔：78 ms；失败阈值为 2000 ms。
- 粒子切换：6/6 次完成。
- 最终粒子：期望 5000，实际 5000。
- 无效粒子：0。
- 主动设备资源重建：1/1 次完成并确认恢复。
- 最终渲染：健康。
- render target：创建 2，释放 2。
- bitmap：创建 2，释放 2。
- 退出时设备资源配平。
- 日志写入健康：`log_write_failed=0`。

本次运行期间的外部抽样：

- Working Set：约 40.71 MiB → 41.00 MiB。
- Private Bytes：约 67.52 MiB → 67.47 MiB。
- 总句柄：1111 → 1112。

紧邻本次封板前的同一 Release 基线还记录到 GDI 始终 13、USER 始终 17；本次最终 60 秒运行没有重新采集这两个系统计数，因此不把旧样本冒充为最新样本。

这些数据只说明 1 分钟内没有持续单向增长，不能替代原计划的 30 分钟或后续 8 小时长稳测试。

此前还执行过 Debug 和 Release 各 75 秒预检，均以退出码 0 和资源配平结束；最终验收数据以上述 2026-08-12 01:52:48 开始的最新 Release 60 秒测试为准。

## 6. 已知问题与保留风险

### 6.1 M3：多屏坐标偏移

当前仍是横跨虚拟桌面的单个 Overlay，粒子使用 Overlay 局部坐标，而窗口和鼠标使用全局桌面坐标。本机虚拟桌面原点为 `(0, -185)`，因此主屏窗口上的积雪会明显高出实际顶边，典型偏差约为 185 px。

这是 `PROJECT_PLAN.md` 已记录的既有缺陷，应在 M3 的每屏 Overlay、display-local 坐标和 DPI 工作中修复。本轮按“只执行 M1”的要求没有改写该模型。

### 6.2 尚未完成的长期验证

- 原定 30 分钟 M1 基线由项目所有者批准缩短为 1 分钟；60 秒已执行，原定 30 分钟未执行。
- 1 分钟采样不能证明长时间内存、Private Bytes 或句柄无泄漏。
- 真实 GPU reset、睡眠/唤醒、RDP 和显示器热插拔恢复仍属于后续可靠性验证。

### 6.3 后续工程边界

- 当前项目仍是手写 `.vcxproj`，尚无根目录 CMake；这是 M2 的工作。
- `LanguageStandard` 仍使用 MSVC 默认值，没有在 M1 强行迁移到 C++20。
- 当前没有单元测试目标；共享核心、CMake 和测试应从 M2 开始。
- 不要在开始 M2 时顺手实现 M3 多屏重写或 M5 高度场。

## 7. Git/工作区状态

封板后：

- 分支为 `master`，跟踪 `origin/master`。
- M1 代码与文档由一个独立基线提交保存；没有推送。
- `x64/` 和中间构建产物未作为源码变更列出。
- 后续 M2 必须作为区别于 M1 的独立提交，不得把 M3/M4/M5 内容混入。
