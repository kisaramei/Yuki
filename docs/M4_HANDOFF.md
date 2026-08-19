# M4.1 交接记录：Windows 窗口场景与稳定身份

> 日期：2026-08-19
> 基线：`88ab1cd0`（M4 checkpoint）
> 范围：M4.1 原生窗口 Carrier 与 fullscreen taskbar popup 修补已完成；M5 高度场、雪堆质量与视觉参数均未开始

## 1. 结论

M4.1 修复了普通无自定义 Region 窗口被错误降级的问题，并为 fullscreen-ground 增加了严格的自动隐藏任务栏 popup 证据。三套工具链的 clean-first 构建与 CTest、真实 HWND fixture、`scene_probe` 和 Release 60 秒 soak 全部通过；当前没有阻止后续 M5 的已知 P0/P1。

本次没有重跑 M3 的 A–F 物理显示矩阵，也没有把旧的扩展模式基线描述成 clone After。当前实机证据仅是最终 `scene_probe` 和双屏静态 60 秒 soak。

## 2. 数据与坐标边界

- 核心公共头只包含 `DisplayId`、`WindowId`、display-local `SceneUnit`、角色、精度、健康度、可见顶边区间和每屏模式，不含 `windows.h`、`HWND`、`RECT` 或桌面物理像素。
- Windows provider 输出桌面物理像素观察；`LegacySceneAdapter` 先按每块显示器物理矩形裁剪，再独立换算到该屏 SceneUnit/DIP。`frameLocal` 保留原窗口框投影，`coverageLocal` 保留裁屏结果，`hasPhysicalTopEdge` 与 `ownerTopRange01` 防止裁屏边冒充真实顶边。
- 同一窗口跨屏时使用同一 `WindowId`，每个 `DisplayId` 有独立的 top Carrier ID；一个窗口的多个可见区间共享同一 top Carrier ID。任务栏、窗口顶边和 screen ground 使用互不冲突的 ID 域。
- `WindowSceneSnapshot` 同时保存 active 与 workspace-hidden ID。完全移到屏幕外的窗口仍是 active，不会被 `SceneTracker` 误报为销毁；成功缺席才产生有界 retired tombstone，失败观察保留上一份身份状态。

## 3. Windows provider 与刷新模型

- `EnumWindows` 提供真实前到后 Z 序，DWM extended frame bounds 是主路径，`GetWindowRect` 仅作为 approximate fallback。
- hidden、minimized、cloaked、无尺寸、Progman/WorkerW、Shell taskbar、本进程和显式忽略 HWND 不进入普通场景。
- layered、transparent、tool/menu/notification、非矩形或元数据未知窗口携带明确 reason。`GetWindowRgn()==ERROR` 本身没有可靠错误/无自定义 Region 区分，因此 M4.1 将其视为普通隐式矩形；COMPLEXREGION 仍非矩形。类名、样式或 HRGN 创建等真实元数据失败仍可保守遮挡，但不能承载雪或触发 fullscreen。
- `WindowId` 使用 HWND token + PID + 可得的进程创建时间；权限不足时标记 `identityUnverified`。按序 destroy/create hint 防 HWND 复用；hint 队列溢出会使整个身份历史失效并重建，不会错误继承。
- WinEvent 回调只记录轻量事件并合并唤醒；所有 HWND/DWM/COM 查询、几何构建和快照替换都回到 controller 线程。窗口事件合并门为 12 ms，低频完整校准为 1 秒；失败捕获发布 ground-only，并以 1 秒冷却重试，不每帧枚举。
- taskbar readiness 保持 M3 独立事务。窗口事件另触发 180 ms 的任务栏合并门，controller 33 ms tick 下最坏约 213 ms；失败批次贡献零 taskbar Carrier，绝不继承旧位置。M4.1 的 popup fact 在 Shell 原生采集层要求同一 DisplayId 上的 auto-hide AppBar 注册、实际可见 Carrier、前景窗口覆盖该屏以及任务栏在其原生 Z 序之上；任一事实不可信即为 false，并参与 before/after 原子比较与 fingerprint。
- 身份表、发布窗口和原生观察上限均为 4096，事件身份 hint 上限为 256，hook owner 槽位上限为 64。容量压力或原子枚举失败都返回 failed + empty，不发布部分场景。

## 4. 场景算法与模拟接入

- 核心按 `zOrder` 前到后排序，使用半开区间分割和规范化；不可积雪窗口仍可参与遮挡，完全遮挡的低层窗口不生成顶边，一个窗口可生成多个排序后的可见水平区间。
- 每段 `VisibleTopSpan` 携带向上的 `visibleHeightLimit`，为 M5 防穿透提供输入；M4 只把可见顶边转换成一层平坦 `CarrierSurface`，没有建立雪堆高度场。
- 每屏独立选择 `normal`、`fullscreenGround` 或 `groundFallback`。真实覆盖本屏的最前 eligible 窗口触发 fullscreen-ground；跨屏/超屏窗口按每屏 coverage 判断，一块屏全屏不污染另一块屏。
- fullscreen-ground 禁止所有普通窗口 Carrier，并只额外接受 `explicitlyVisibleAboveFullscreen` 的本屏自动隐藏任务栏 System Carrier；ground-fallback 无条件只发布 screen ground。normal 仍发布已验证任务栏、窗口顶边和 ground。
- 场景捕获失败会原子替换成 ground-only，不沿用已不存在窗口的 Carrier。合法空窗口场景保持 `healthy + normal`，不会被误判为失败。

## 5. 虚拟桌面与 approximate 边界

Windows 使用公开 `IVirtualDesktopManager` 做 best-effort 判断。API 可用时，其他工作区的窗口保留相同 `WindowId` 并标为 `workspaceHidden`；即使 Windows 同时把它标成 cloaked，也不会被误判为销毁。单窗查询失败会把 capability/快照降级，并保守视为当前工作区窗口；API 不可用则 capability 为 unavailable。

最终 M4.1 `scene_probe` 中 capability 为 available、hook active。当前普通无自定义 Region 窗口被报告为 `role=application`、`accuracy=exact`、`canCarry=true`，快照 health=healthy；真正不可验证的 class/style/HRGN 元数据仍走保守策略。本轮没有人工切换虚拟桌面；对应状态转换由合成测试覆盖。

## 6. 验收结果

- MSVC Debug、MSVC Release、ClangCL Debug：configure + clean-first build 均成功，`/W4 /WX`，零 warning，CTest 各 8/8。
- Release 直接测试：210 core、15 SceneTracker window lifecycle、675 display、143 display retry、122 provider、32 adapter、36 real HWND fixture checks。
- 真实 HWND fixture 使用 child process 创建 100 个顶层窗口：99 个完全不调用 `SetWindowRgn`，验证普通 application Carrier；1 个设置真实 COMPLEXREGION，验证仍不承载。其余继续覆盖 DWM bounds、Z reorder、move、hide/show、显式忽略、destroy/recreate 新 ID 和清理。同步 capture + build：p95 1.425 ms、p99 1.683 ms，低于 4/8 ms 门，不触发 M4.5。
- Release `scene_probe --once`：2 displays、hook active、workspace capability available、enumeration succeeded；当前普通窗口为 exact application、`carrier_windows=1`，场景 health=healthy。
- 60 秒 soak：PID 18808，session 80780263991480，60016 ms，1270 帧，max gap 141 ms，invalid=0，window capture/failure=60/0，hook start/stop=1/1，scene coherent=1，resources balanced=1，exit 0。
- active 资源：GDI 11→11、USER 15→15、process handles 2002→1999；factory 2/2、target 4/4、bitmap 4/4、Overlay 2/2。任务栏 `ready`、carriers=2、stale=0；日志 `ERROR/WARNING/FAIL` 为 0。

完整命令、产物哈希和工作树状态见 `docs/evidence/M4_ACCEPTANCE.md`。

## 7. 未执行与后续边界

- 没有重新执行 M3 A–F、人工虚拟桌面切换、人工自动隐藏任务栏开关/弹出、Explorer 重启、3/4 屏或 4K 高压矩阵。自动隐藏 popup 的 AppBar/Z 序门、隐藏→弹出→隐藏、180 ms debounce 与主副屏隔离属于自动化证据，不冒充人工实测。
- 60 秒不是 30 分钟/8 小时驻留，也不替代 M8 长期资源与设备恢复验证。
- 真实 fixture 验证的是受控 child-process HWND；纯函数和 synthetic seam 不冒充外部应用实机矩阵。
- M4.5 当前不执行，因为 Release 100-window 预算显著达标；后续 M8 数据仍可触发异步迁移。
- 下一阶段如获授权可进入 M5，但只能消费本次稳定边、可见区间、height limit 与生命周期状态；不得反向把 M5 高度/质量写回 M4 provider。
