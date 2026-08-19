# M4.2 交接记录：Windows 窗口场景与稳定身份

> 日期：2026-08-19
> 基线：`6d31a5ab4061343a80491515f6c20eabf3da6bc7`（M4.1 checkpoint）
> 范围：M4.2 修正任务栏展开证明与窗口 Region 四态；M5 高度场、雪堆质量和视觉参数均未开始

## 1. 结论

M4.2 已完成并通过统一验收。自动隐藏任务栏的 1–2 px 唤醒条或动画中间态不再冒充 fullscreen popup；`NULLREGION` 窗口也不会再遮挡、承载或触发 fullscreen。三套工具链的 configure、clean-first 构建和 CTest、直接测试、真实 HWND fixture、`scene_probe` 与 Release 60 秒 soak 全部通过，当前没有阻止 M4 正式封板的已知 P0/P1。

本轮没有重跑 M3 A–F，也没有人工改变任务栏自动隐藏设置。当前实机证据是静态双屏 `scene_probe` 与 60 秒 soak；任务栏四边展开、隐藏→展开→隐藏、Region 四态和 180 ms 合并行为属于纯函数、合成 seam 或受控真实 HWND fixture，均不冒充未执行的人工场景。

## 2. 数据与坐标边界

- 核心公共头只包含 `DisplayId`、`WindowId`、display-local `SceneUnit`、角色、精度、健康度、可见顶边区间和每屏模式，不含 `windows.h`、`HWND`、`RECT` 或桌面物理像素。
- Windows provider 输出桌面物理像素观察；`LegacySceneAdapter` 按每块显示器物理矩形裁剪，再独立换算到该屏 SceneUnit/DIP。`frameLocal`、`coverageLocal`、`hasPhysicalTopEdge` 与 `ownerTopRange01` 防止裁屏边冒充真实顶边。
- 同一窗口跨屏使用同一 `WindowId`；窗口顶边、任务栏和 screen ground 使用互不冲突且包含 `DisplayId` 的 Carrier ID 域。
- `WindowSceneSnapshot` 分离 active、workspace-hidden 与 retired。离屏或其他工作区的窗口不被误报为销毁；只有成功快照中的缺席才产生有界 tombstone，失败观察不污染身份状态。

## 3. Windows provider 与 Region 语义

- `EnumWindows` 提供前到后 Z 序；DWM extended frame bounds 是主路径，`GetWindowRect` 仅作 approximate fallback。
- hidden、minimized、cloaked、无尺寸、Progman/WorkerW、Shell taskbar、本进程和显式忽略 HWND 不进入普通窗口场景。
- `GetWindowRgn()==ERROR` 无法可靠区分“未设置 Region”和查询错误，M4.2 延续 M4.1 的支持策略：该事实单独出现时按隐式矩形处理，不用 `GetLastError` 猜测。
- `SIMPLEREGION` 使用 `GetRgnBox` 的 tight local box，经 PMv2 `GetWindowRect` 原点做溢出检查后映射到桌面，并与 DWM frame 求交；因此 inset 矩形只在真实 Region 顶边形成 Carrier，也不能靠更大的外框误触发 fullscreen。
- `COMPLEXREGION` 是保守 occluder，但禁止承载和 fullscreen participation。`NULLREGION` 是已知空区域：身份仍保活，但在场景分类阶段直接排除，不遮挡、不承载、不参与 fullscreen，也不会挡住后方窗口顶边。
- HRGN 分配/删除异常、类名或样式查询失败属于 metadata unknown：快照降级，对应窗口只保守遮挡，不能成为未经验证的 Carrier 或 fullscreen candidate。
- `WindowId` 使用 HWND token + PID + 可得的进程创建时间；按序 destroy/create hint 防 HWND 复用。hint 队列溢出会整体失效身份历史，不猜测复用关系。
- WinEvent 回调只记录有界 hint 并合并唤醒；所有 HWND/DWM/COM 查询和快照替换在 controller 线程执行。窗口门为 12 ms，完整校准为 1 秒；失败捕获发布 ground-only 并以 1 秒冷却重试。

## 4. 自动隐藏任务栏与场景模式

- taskbar readiness 保持 M3 的独立原子事务。窗口事件触发任务栏 180 ms 合并门；pending gate 会阻止 500 ms periodic 捕获抢跑，controller 33 ms tick 下最坏约 213 ms。失败批次贡献零旧 Carrier。
- 原生几何纯函数按 `TaskbarDockEdge` 取标称厚度：top/bottom 使用 SIMPLE `localRegionRect` 高度，left/right 使用宽度；屏内可见厚度来自 `effectiveCarrierRect` 与所属 monitor 的物理像素交集。
- 证明要求 exact `DisplayId`、SIMPLE Region、有效 Carrier、沿非厚度轴完整跨屏并贴合 dock 边。可见厚度不超过 2 物理 px 是唤醒条；与标称厚度相差不超过 2 px 才是 fully exposed；其他动画中间态或未知几何均为 false。公开 seam 也拒绝大于 2 px 的容差。
- `explicitlyVisibleAboveFullscreen` 只有六项事实同时成立才为 true：auto-hide owner HWND 精确匹配、HWND visible、有效 Carrier、fully exposed、前景窗口覆盖该屏、任务栏原生 Z 序高于前景窗口。Validator 会按同一 `DisplayId` 重算 exposure，不能只手工填最终布尔值绕过。
- 显式状态进入 before/after 原子 epoch、fingerprint、readiness 与 DisplayId 隔离。normal 发布当前已验证任务栏、普通窗口顶边和 ground；fullscreen-ground 禁止普通窗口 Carrier，只接受本屏完整证明的 popup System Carrier与 ground；ground-fallback 永远只有 ground。

## 5. 虚拟桌面与 approximate 边界

Windows 使用公开 `IVirtualDesktopManager` 做 best-effort 判断。API 可用时，其他工作区窗口保持同一 ID 并标记 `workspaceHidden`；单窗查询失败会降级 capability/快照并保守视为当前工作区窗口，API 不可用则 capability 为 unavailable。本轮没有人工切换虚拟桌面。

最终 `scene_probe --once` 为 2 displays、2 native/projected active windows、hook active、workspace capability available、health healthy。两个普通无显式 Region 窗口均为 exact application Carrier；`unknown_noncarriers=0`。独立 probe 的 `taskbar_health=pending` 不是 popup 证明，也不替代集成 taskbar readiness。

## 6. 验收结果

- MSVC Debug、MSVC Release、ClangCL Debug：configure + clean-first build 均成功，warnings-as-errors 下零 warning，CTest 各 8/8。
- 三套直接测试均为 210 core、15 SceneTracker lifecycle、704 display、143 retry、127 provider、33 adapter；真实 HWND fixture 为 Debug/ClangCL 51 checks、Release 53 checks。
- 真实 fixture 创建 100 个跨进程顶层 HWND：97 个 implicit rectangle、1 个 inset SIMPLE、1 个 COMPLEX、1 个 NULL。它验证 SIMPLE tight box/Carrier、COMPLEX 非 Carrier、NULL 不进入发布场景且不遮后窗顶边/不触发 fullscreen，以及 DWM、Z 序、move、hide/show、destroy/recreate 和清理。Release 最终 CTest 采样为 p95 1.756 ms、p99 2.124 ms；随后直接运行采样为 p95 1.643 ms、p99 2.001 ms，均通过 4/8 ms 硬门，不触发 M4.5。
- `M3LiveProbe.ps1 -ContractTest`：18/18；Release `scene_probe --once`：exit 0，2 displays，hook active，workspace capability available，enumeration succeeded，scene health healthy。
- Release soak：PID 20160，session 86587071998016，60031 ms，1270 帧，max gap 141 ms，invalid=0，window captures/failures=61/0，hook start/stop=1/1，scene/taskbar coherent=1，exit 0。
- 资源：GDI 11→11、USER 15→15、process handles 2002→1999；factory 2/2、target 4/4、bitmap 4/4、Overlay 2/2。任务栏 ready、carriers=2、stale=0；本会话大写 `ERROR/WARNING/FAIL` 为 0。

Release 产物：`E:\PROJECT\Yuki\out\build\windows-msvc-release\Release\yuki_windows.exe`，390144 bytes，SHA-256 `383557F1B1BEA96BDDEA09876C135F3B6FB09100E2F543B208326D06D1C12CED`。完整命令与证据边界见 `docs/evidence/M4_ACCEPTANCE.md`。

## 7. 未执行与后续边界

- 未重新执行 M3 A–F；未人工切换自动隐藏任务栏、虚拟桌面、Explorer；未执行 3/4 屏、4K 或长期压力矩阵。
- 60 秒不是 30 分钟/8 小时驻留，也不替代 M8 长期资源与设备恢复验证。
- 真实 Region 证据来自受控 child-process HWND；任务栏四边、曝光厚度、0→1→0 和 debounce 是 pure/synthetic 自动化，不冒充物理切换。
- M4.5 当前不执行，因为 Release 100-window 性能硬门通过；后续 M8 数据仍可触发异步迁移。
- M4 checkpoint 后可以进入 M5，但 M5 只能消费本次稳定边、可见区间、height limit 与生命周期状态，不得反向污染 M4 provider。
