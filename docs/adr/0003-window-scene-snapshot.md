# ADR 0003：不可变窗口场景快照与平台投影边界

## 状态

已接受，2026-08-19（M4）；M4.1 补充普通隐式矩形与 fullscreen auto-hide popup 例外，M4.2 补齐 Region 四态和任务栏完整展开证明。

## 背景

M3 的简化窗口矩形无法表达真实 Z 序、局部遮挡、跨屏裁剪、虚拟桌面和 HWND 复用。M5 需要稳定、平台中立且不会沿用幽灵窗口的顶边输入，但核心不能依赖 Win32 原生类型，也不能在每帧或每片雪花上查询窗口系统。

## 决策

1. Windows provider 在 controller 线程完成 `EnumWindows`、DWM、公开虚拟桌面 API 和会话内身份绑定；核心只接收 display-local SceneUnit。
2. 桌面物理像素先按显示器裁剪，再在 Windows adapter 中转换。核心保存 `frameLocal`、`coverageLocal`、真实 top provenance 与 `ownerTopRange01`，不保存 `HWND`、`RECT` 或 DPI。
3. `WindowId` 由平台会话拥有，结合原生 token、PID、进程创建时间与按序 destroy/create hint。权限不足明确 approximate；队列溢出使身份历史整体失效，不猜测复用关系。
4. 每次刷新发布完整值语义 `WindowSceneSnapshot`。失败观察发布 failed/ground-only，不使用旧窗口 Carrier；合法空观察是 healthy empty。
5. WinEvent 只标 dirty 和保存有界身份 hint。controller 线程按 12 ms 合并，另以 1 秒完整枚举校正；捕获失败按 1 秒低频重试。M3 显示拓扑与 taskbar readiness 保持独立原子事务。
6. 核心按前到后 Z 序计算半开、规范化的可见顶边区间及向上 `visibleHeightLimit`。Windows provider 明确区分 Region：`ERROR` 因 Win32 无法区分未设置/查询失败而按支持策略解释为隐式矩形；`SIMPLEREGION` 使用 tight local box；`COMPLEXREGION` 只作保守 occluder；`NULLREGION` 是 empty exclusion，不遮挡、不承载、不参与 fullscreen。HRGN 分配/删除异常、类名或样式查询失败属于 metadata unknown，只允许保守遮挡。Region 原生事实不泄漏到核心。
7. 场景模式按显示器独立选择 normal/fullscreen-ground/ground-fallback。normal 使用当前已验证系统栏、窗口顶边和 ground；ground-fallback 仅 ground。fullscreen-ground 禁止普通窗口 Carrier，只有 Shell/AppBar 层在同一 DisplayId 上同时证明 `auto-hide owner HWND exact + HWND visible + valid carrier + carrier fully exposed + foreground covers display + taskbar above foreground` 时才允许临时 System Carrier。fully exposed 使用 SIMPLE Region 的 dock-axis 标称厚度与屏内可见厚度；1–2 物理 px 唤醒条、超过 2 px 的缺口、动画中间态和未知几何均为 false。该事实参与原子 epoch、fingerprint、readiness 与 180 ms 事件合并链路。
8. active、workspaceHidden、retired 分离。离屏窗口仍保持 active；虚拟桌面窗口保持同一 ID；只有成功快照中的缺席才产生有界 tombstone。
9. M4 只输出平坦可见顶边 Carrier。雪堆高度、质量、滑动和跨屏质量迁移属于 M5/M6，不进入 provider 或本快照构建器。

## 结果

- 核心公共头保持平台中立，Windows 原生几何不会泄漏到模拟。
- Z 序、跨屏和失败行为可由纯函数确定性测试；真实 HWND fixture 单独验证系统调用，不与 synthetic seam 混淆。
- M4.2 的 100-HWND Release fixture 在最终 CTest 为 p95 1.756 ms、p99 2.124 ms，随后 direct run 为 p95 1.643 ms、p99 2.001 ms，均未触发 M4.5；其构成为 97 个 implicit、1 个 inset SIMPLE、1 个 COMPLEX、1 个 NULL。NULL 不进入发布场景。
- 完整展开厚度是平台层的物理像素事实；核心只接收 `explicitlyVisibleAboveFullscreen`，不会依赖 Win32 taskbar、AppBar 或 Z 序类型。
- 公开虚拟桌面 API 和原生分类查询均为 best-effort；无法证明时宁可 approximate/不承载，也不制造错误 Carrier。
