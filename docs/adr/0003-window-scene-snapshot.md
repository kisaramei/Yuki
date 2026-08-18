# ADR 0003：不可变窗口场景快照与平台投影边界

## 状态

已接受，2026-08-19（M4）。

## 背景

M3 的简化窗口矩形无法表达真实 Z 序、局部遮挡、跨屏裁剪、虚拟桌面和 HWND 复用。M5 需要稳定、平台中立且不会沿用幽灵窗口的顶边输入，但核心不能依赖 Win32 原生类型，也不能在每帧或每片雪花上查询窗口系统。

## 决策

1. Windows provider 在 controller 线程完成 `EnumWindows`、DWM、公开虚拟桌面 API 和会话内身份绑定；核心只接收 display-local SceneUnit。
2. 桌面物理像素先按显示器裁剪，再在 Windows adapter 中转换。核心保存 `frameLocal`、`coverageLocal`、真实 top provenance 与 `ownerTopRange01`，不保存 `HWND`、`RECT` 或 DPI。
3. `WindowId` 由平台会话拥有，结合原生 token、PID、进程创建时间与按序 destroy/create hint。权限不足明确 approximate；队列溢出使身份历史整体失效，不猜测复用关系。
4. 每次刷新发布完整值语义 `WindowSceneSnapshot`。失败观察发布 failed/ground-only，不使用旧窗口 Carrier；合法空观察是 healthy empty。
5. WinEvent 只标 dirty 和保存有界身份 hint。controller 线程按 12 ms 合并，另以 1 秒完整枚举校正；捕获失败按 1 秒低频重试。M3 显示拓扑与 taskbar readiness 保持独立原子事务。
6. 核心按前到后 Z 序计算半开、规范化的可见顶边区间及向上 `visibleHeightLimit`。不可积雪窗口仍可遮挡；非矩形/透明/工具窗等采用显式保守分类。
7. 场景模式按显示器独立选择 normal/fullscreen-ground/ground-fallback。fullscreen 与 fallback 只保留 screen ground；没有明确 popup 证据时不把任务栏画到全屏应用之上。
8. active、workspaceHidden、retired 分离。离屏窗口仍保持 active；虚拟桌面窗口保持同一 ID；只有成功快照中的缺席才产生有界 tombstone。
9. M4 只输出平坦可见顶边 Carrier。雪堆高度、质量、滑动和跨屏质量迁移属于 M5/M6，不进入 provider 或本快照构建器。

## 结果

- 核心公共头保持平台中立，Windows 原生几何不会泄漏到模拟。
- Z 序、跨屏和失败行为可由纯函数确定性测试；真实 HWND fixture 单独验证系统调用，不与 synthetic seam 混淆。
- 捕获成本在当前 100-window Release fixture 为 p95 0.631 ms、p99 0.635 ms，未触发 M4.5。
- 公开虚拟桌面 API 和原生分类查询均为 best-effort；无法证明时宁可 approximate/不承载，也不制造错误 Carrier。
