# ADR 0003：不可变窗口场景快照与平台投影边界

## 状态

已接受，2026-08-19（M4）；M4.1 补充普通隐式矩形与 fullscreen auto-hide popup 例外，M4.2 补齐 Region 四态和任务栏完整展开证明，M4.3 补充受信任 Shell implicit Region、任务栏 snow-surface 三态与独立支撑生命周期。M4.3 纠正源码的三工具链 clean 验收、真实 HWND fixture、probe、Release GUI soak、匹配 popup transition session 与项目所有者视觉确认均已通过；项目所有者已授权由本提交创建 checkpoint，M4 正式封板，M5 尚未开始。

## 背景

M3 的简化窗口矩形无法表达真实 Z 序、局部遮挡、跨屏裁剪、虚拟桌面和 HWND 复用。M5 需要稳定、平台中立且不会沿用幽灵窗口的顶边输入，但核心不能依赖 Win32 原生类型，也不能在每帧或每片雪花上查询窗口系统。

## 决策

1. Windows provider 在 controller 线程完成 `EnumWindows`、DWM、公开虚拟桌面 API 和会话内身份绑定；核心只接收 display-local SceneUnit。
2. 桌面物理像素先按显示器裁剪，再在 Windows adapter 中转换。核心保存 `frameLocal`、`coverageLocal`、真实 top provenance 与 `ownerTopRange01`，不保存 `HWND`、`RECT` 或 DPI。
3. `WindowId` 由平台会话拥有，结合原生 token、PID、进程创建时间与按序 destroy/create hint。权限不足明确 approximate；队列溢出使身份历史整体失效，不猜测复用关系。
4. 每次刷新发布完整值语义 `WindowSceneSnapshot`。失败观察发布 failed/ground-only，不使用旧窗口 Carrier；合法空观察是 healthy empty。
5. WinEvent 只标 dirty 和保存有界身份 hint。controller 线程按 12 ms 合并，另以 1 秒完整枚举校正；捕获失败按 1 秒低频重试。M3 显示拓扑与 taskbar readiness 保持独立原子事务。
6. 核心按前到后 Z 序计算半开、规范化的可见顶边区间及向上 `visibleHeightLimit`。Windows provider 明确区分 Region：`ERROR` 因 Win32 无法区分未设置/查询失败而按支持策略解释为隐式矩形；`SIMPLEREGION` 使用 tight local box；`COMPLEXREGION` 只作保守 occluder；`NULLREGION` 是 empty exclusion，不遮挡、不承载、不参与 fullscreen。HRGN 分配/删除异常、类名或样式查询失败属于 metadata unknown，只允许保守遮挡。Region 原生事实不泄漏到核心。
7. 场景模式按显示器独立选择 normal/fullscreen-ground/ground-fallback。normal 使用当前可承雪系统栏、窗口顶边和 ground；ground-fallback 仅 ground。原始 `hasCarrier` 只保留采集几何，不表示可承雪；`TaskbarSnowSurfaceState` 将 1–2 px 唤醒条、动画中间态、无效几何以及 AppBar owner 未知/不匹配归为 unavailable。fixed 任务栏和精确注册 owner 的 auto-hide 任务栏都必须达到完整展开厚度才可发布 System Carrier。fullscreen-ground 还要求同一 DisplayId 上同时证明 `auto-hide owner HWND exact + HWND visible + valid carrier + carrier fully exposed + foreground covers display + taskbar above foreground`。fully exposed 使用可信 Region 的 dock-axis 标称厚度与屏内可见厚度，允许最多 2 物理 px 的取整差。M4.3 允许两种可信 Region 来源：native SIMPLE，或只有在 Shell 类/PID/主栏 HWND、前后外框及 HRGN 资源操作全部验证后才成立的完整 implicit rectangle；后者记录为 `source=shell_implicit_rect kind=implicit_rect`。NULL、COMPLEX、身份不稳和资源失败仍拒绝。snow-surface 状态参与原子 epoch、fingerprint、readiness、日志与 180 ms 事件合并链路。
8. active、workspaceHidden、retired 分离。离屏窗口仍保持 active；虚拟桌面窗口保持同一 ID；只有成功快照中的缺席才产生有界 tombstone。
9. M4 只输出平坦可见顶边 Carrier。雪堆高度、质量、滑动和跨屏质量迁移属于 M5/M6，不进入 provider 或本快照构建器。
10. M4.3 为已经落地的平坦粒子记录精确 support CarrierId；screen ground、System/taskbar 与 Window carrier 不共享 continuity group。popup 出现时 ground 粒子继续原地渲染、贴边并正常融化，新雪可独立落在任务栏顶部。popup 隐藏只释放该任务栏 Carrier 的粒子，使其从当前坐标自然下落；life、radius、opacity 与 visual identity 不重置，重落也不重新生长。被否决的 ground↔taskbar floor continuity 和 60-step absence grace 不属于本决策。
11. Window carrier 携带平台中立的 owner `WindowId`，每屏快照携带 `windowCarriersSuppressed`。owner 仍 live，且该屏因 fullscreen-ground/ground-fallback 明确省略 Window carrier，或 normal 场景已没有该 owner 的任何顶边 Carrier（完全顶边遮挡）时，已落粒子进入不可见休眠并等待同一兼容支撑恢复。同 ID Carrier 移动后若仍覆盖粒子的半开 x 位置，粒子跟随新顶边；若同 owner 仍有 Carrier 但旧 x 不兼容，或跨 DisplayId、失配、missing/retired/destroy，则释放。显式模式抑制仍逐 DisplayId 隔离，核心不接触 HWND 或 Win32 场景枚举。

## 结果

- 核心公共头保持平台中立，Windows 原生几何不会泄漏到模拟。
- Z 序、跨屏和失败行为可由纯函数确定性测试；真实 HWND fixture 单独验证系统调用，不与 synthetic seam 混淆。
- M4.2 的 100-HWND Release fixture 在最终 CTest 为 p95 1.756 ms、p99 2.124 ms，随后 direct run 为 p95 1.643 ms、p99 2.001 ms，均未触发 M4.5；其构成为 97 个 implicit、1 个 inset SIMPLE、1 个 COMPLEX、1 个 NULL。NULL 不进入发布场景。
- 完整展开厚度和 trusted implicit 解析都是平台层的物理像素/原生身份事实；核心只接收 `explicitlyVisibleAboveFullscreen`，不会依赖 Win32 taskbar、AppBar 或 Z 序类型。
- M4.3 的独立支撑语义禁止 ground、任务栏和窗口之间的粒子瞬移：ground 始终保留，任务栏隐藏时其粒子自然下落；窗口在明确的逐屏抑制，或 live owner 已无任何顶边 Carrier 的完全遮挡中可逆休眠。它仍只是平坦粒子生命周期，不构成连续雪堆、高度场或质量守恒实现。
- 纠正源码在 MSVC Debug、MSVC Release、ClangCL Debug 均以零 warning clean build 通过 CTest 8/8；直接测试为 229 core、15 tracker、727 display、143 retry、127 provider、40 adapter，probe contract 为 26。真实 HWND fixture 三套均通过，Release 硬门 p95/p99 为 1455/1851 us；Release scene probe 为 healthy。Release PID 4264 / session 18314294493034 静态 60.000 秒运行通过且资源配平、精确区间 WARNING/ERROR/uppercase FAIL 为 0，但隐藏任务栏的静态运行不代替 popup 视觉证明。
- 匹配 Release PID 19332 / session 83030861989803 最终 result/failure_seen=0/0、资源/系统/scene epoch/hook 配平、taskbar 与 window scene healthy/coherent。旋转日志保留 1771 条 tagged 记录、23 条 implicit、23 条 exposed、1361 条 unavailable、一次主屏 fullscreen popup、0 tagged WARNING/ERROR，并显示 carrier `1→0→1→0→1` 循环。项目所有者在同一 session 确认 ground 独立、任务栏雪生命周期符合预期且窗口顶边无明显回归。该结论是日志状态与现场观察组合，不是像素/视频捕获；副屏 explicit popup 等未执行场景仍是非阻断覆盖边界。
- 公开虚拟桌面 API 和原生分类查询均为 best-effort；无法证明时宁可 approximate/不承载，也不制造错误 Carrier。
