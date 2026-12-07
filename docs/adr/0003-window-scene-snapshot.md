# ADR 0003：不可变窗口场景快照与平台投影边界

## 状态

已接受，2026-08-19（M4）；M4.1 补充普通隐式矩形与 fullscreen auto-hide popup 例外，M4.2 补齐 Region 四态和任务栏完整展开证明，M4.3 补充受信任 Shell implicit Region、任务栏 snow-surface 三态与独立支撑生命周期。M4.3 checkpoint `6171d1e2e6a6b9465627f5dbde2a0b40ba3c84c3` 及其当时的验收证据继续保留；后续审阅发现 owner-global Carrier presence 会错误推断单个 `(WindowId, DisplayId)` 的缺席原因，因此 M4.4 以精确 pair 四态修补该 P1。M4.4 实现、针对性测试、三工具链 clean 验收、probe 与 Release soak 已通过；功能/自动验收 PASS、无技术阻断。M4.4 checkpoint `7fad8a0449165338bcf4d1e0d5033596ff4446a9` 已创建并正式封板。2026-08-29 后续产品方向改为 M4.4 行为收尾和 Windows 产品化，旧 M5/M6 连续雪堆方向取消。

## 背景

M3 的简化窗口矩形无法表达真实 Z 序、局部遮挡、跨屏裁剪、虚拟桌面和 HWND 复用。可靠的窗口承雪需要稳定、平台中立且不会沿用幽灵窗口的顶边输入，但核心不能依赖 Win32 原生类型，也不能在每帧或每片雪花上查询窗口系统。

M4.3 为 landed window snow 保存 owner identity，并依据每屏 broad suppression 与“该 WindowId 是否在任意屏存在 Carrier”推断支撑缺席是否可逆。该推断在单屏简单场景成立，但不是精确事实：同一跨屏窗口可以在 A 屏完全遮挡、在 B 屏仍有 Carrier；B 屏的 Carrier 会让 A 屏旧雪错误释放。相反，已变成 layered/tool/complex、body-only/off-display 或其他 definitive ineligible 的 pair 也可能因全局没有 Carrier 或 broad fullscreen suppression 而被误当成可逆遮挡。Carrier 几何只能说明当前可碰撞表面，不能权威说明某个 owner/display 没有表面的原因。

## 决策

1. Windows provider 在 controller 线程完成 `EnumWindows`、DWM、公开虚拟桌面 API 和会话内身份绑定；核心只接收 display-local SceneUnit。
2. 桌面物理像素先按显示器裁剪，再在 Windows adapter 中转换。核心保存 `frameLocal`、`coverageLocal`、真实 top provenance 与 `ownerTopRange01`，不保存 `HWND`、`RECT` 或 DPI。
3. `WindowId` 由平台会话拥有，结合原生 token、PID、进程创建时间与按序 destroy/create hint。权限不足明确 approximate；队列溢出使身份历史整体失效，不猜测复用关系。
4. 每次刷新发布完整值语义 `WindowSceneSnapshot`。失败观察发布 failed/ground-only，不使用旧窗口 Carrier；合法空观察是 healthy empty。
5. WinEvent 只标 dirty 和保存有界身份 hint。controller 线程按 12 ms 合并，另以 1 秒完整枚举校正；捕获失败按 1 秒低频重试。M3 显示拓扑与 taskbar readiness 保持独立原子事务。
6. 核心按前到后 Z 序计算半开、规范化的可见顶边区间及向上 `visibleHeightLimit`。Windows provider 明确区分 Region：`ERROR` 因 Win32 无法区分未设置/查询失败而按支持策略解释为隐式矩形；`SIMPLEREGION` 使用 tight local box；`COMPLEXREGION` 只作保守 occluder；`NULLREGION` 是 empty exclusion，不遮挡、不承载、不参与 fullscreen。HRGN 分配/删除异常、类名或样式查询失败属于 metadata unknown，只允许保守遮挡。Region 原生事实不泄漏到核心。
7. 场景模式按显示器独立选择 normal/fullscreen-ground/ground-fallback。normal 使用当前可承雪系统栏、窗口顶边和 ground；ground-fallback 仅 ground。原始 `hasCarrier` 只保留采集几何，不表示可承雪；`TaskbarSnowSurfaceState` 将 1–2 px 唤醒条、动画中间态、无效几何以及 AppBar owner 未知/不匹配归为 unavailable。fixed 任务栏和精确注册 owner 的 auto-hide 任务栏都必须达到完整展开厚度才可发布 System Carrier。fullscreen-ground 还要求同一 DisplayId 上同时证明 `auto-hide owner HWND exact + HWND visible + valid carrier + carrier fully exposed + foreground covers display + taskbar above foreground`。fully exposed 使用可信 Region 的 dock-axis 标称厚度与屏内可见厚度，允许最多 2 物理 px 的取整差。M4.3 允许两种可信 Region 来源：native SIMPLE，或只有在 Shell 类/PID/主栏 HWND、前后外框及 HRGN 资源操作全部验证后才成立的完整 implicit rectangle；后者记录为 `source=shell_implicit_rect kind=implicit_rect`。NULL、COMPLEX、身份不稳和资源失败仍拒绝。snow-surface 状态参与原子 epoch、fingerprint、readiness、日志与 180 ms 事件合并链路。
8. active、workspaceHidden、retired 分离。离屏窗口仍保持 active；虚拟桌面窗口保持同一 ID；只有成功快照中的缺席才产生有界 tombstone。
9. M4 只输出平坦可见顶边 Carrier。高度场、质量、滑动和跨屏质量迁移不进入 provider 或本快照构建器，并已由 2026-08-29 产品决策取消。
10. M4.3 为已经落地的平坦粒子记录精确 support CarrierId；screen ground、System/taskbar 与 Window carrier 不共享 continuity group。popup 出现时 ground 粒子继续原地渲染、贴边并正常融化，新雪可独立落在任务栏顶部。popup 隐藏只释放该任务栏 Carrier 的粒子，使其从当前坐标自然下落；life、radius、opacity 与 visual identity 不重置，重落也不重新生长。被否决的 ground↔taskbar floor continuity 和 60-step absence grace 不属于本决策。
11. M4.4 在平台中立快照中加入 `WindowSnowSupportSnapshot`，以 exact `(WindowId, DisplayId)` 为键，每个 pair 最多一条，状态是：
    - `eligibleVisible`：该 pair 有可承雪的真实物理顶边，normal 模式下至少一个结构合法 span 的 `visibleHeightLimit > 0`；只有此态允许发布 Window Carrier 和接受新的 airborne collision。
    - `eligibleOccluded`：该 pair 仍具承雪资格，但 normal 模式下 span 为空，或所有结构合法 span 的 `visibleHeightLimit` 恰为零；不发布 Carrier，旧雪休眠、不可见且不融化，重新 visible 后恢复。
    - `eligibleSuppressed`：该 pair 仍具承雪资格，但 fullscreen-ground、workspace-hidden 或失败批次的 eligible LKG 明确要求暂不发布；不发布 Carrier，旧雪休眠。
    - `ineligible`：该 pair 已不具承雪资格；不发布 Carrier，旧雪释放。layered/tool/complex/non-carrying、没有该屏真实物理顶边的 body-only fragment 和无效几何不能因 broad suppression 获得休眠资格。
12. adapter 在 display mode suppression 之前判断 eligibility，因此 definitive `ineligible` 优先于 broad fullscreen suppression。空 span 与结构合法的全 zero-height span 是可逆 occlusion；negative/NaN height、反向或裁剪后为空的 horizontal range、mixed malformed span 均 fail closed 为 `ineligible`。每个发布的 Window Carrier 必须有匹配的 `eligibleVisible` pair。重复 fragment 以保守、顺序无关规则归一化；offscreen owner 不制造 pair，spanning owner 按实际 DisplayId 独立生成 pair。
13. `windowStates` 与 `windowSnowSupports` 是同一原子 observation。记录必须使用非零 ID、引用当前 active owner 与现有 DisplayId、使用有效枚举、满足 exact-pair 唯一性与容量上限；unknown owner/display、duplicate/conflict 或其他合同错误拒绝整批观察。有效观察完整替换 pair LKG；active owner 在有效观察中缺少某 DisplayId 的 pair 会清除旧 pair，而不是猜成 occluded。workspace-hidden 只为当前仍存在的 DisplayId 继承精确 LKG：历史 eligible 转 `eligibleSuppressed`，历史 `ineligible` 保持不变。失败观察不复用旧 Carrier，但 SceneTracker 保留身份与 exact-pair LKG：历史 eligible 转 suppressed，历史 ineligible 仍为 ineligible；下一次有效观察完整替换，reset 清空 identity/tombstone/support history。
14. 模拟只按 exact pair 消费上述事实。airborne window collision 要求 live owner、同一 DisplayId 的 `eligibleVisible` 和匹配 Carrier。landed 粒子在 occluded/suppressed 时休眠；在 ineligible、missing pair、missing/retired owner 或 DisplayId 失配时释放。visible 时还必须由精确 Carrier 的半开 x 区间继续拥有；稳定同 ID Carrier 移动后若仍覆盖该 x，粒子跟随新顶边，收缩/移动失去旧 x 则释放。另一屏同 owner 的 Carrier 或状态不参与本 pair 判断。无效 direct-core duplicate 以 fail-closed 方式释放。

## 结果

- 核心公共头保持平台中立，Windows 原生几何不会泄漏到模拟；M4.4 新增的是稳定 ID、DisplayId 和枚举状态，不是 Win32 类型。
- Z 序、跨屏、zero-height 与失败/LKG 行为可以由纯函数确定性验证；真实 HWND fixture 继续单独验证系统调用，不与 synthetic seam 混淆。
- M4.4 消除了两类 owner-global 歧义：A 屏 occluded 不再被 B 屏 visible Carrier 误释放；definitive ineligible 也不会被 broad suppression 或“全局无 Carrier”伪装成可逆休眠。
- M4.3 的独立 ground/taskbar/window 支撑语义保持不变；本决策不引入连续雪堆、高度场、质量守恒或滑落。
- M4.3 checkpoint 的三工具链、fixture、Release soak、主屏 popup transition 和项目所有者视觉确认仍是 `docs/evidence/M4_3_ACCEPTANCE.md` 中的真实历史证据。它们不删除、不改写，也不冒充覆盖 M4.4 exact-pair P1 的新证据。
- M4.4 针对 spanning pair 隔离、per-display suppression、zero-height/exact-touch、malformed/ineligible、missing pair/old-x/DisplayId/retire release、failed-capture LKG、workspace-hidden、removed-display/reset、duplicate conflict、unknown DisplayId 拒绝和 Carrier-visible-pair 一致性的回归已在三套工具链通过。每套 direct checks 为 core 234、tracker 26、display 727、retry 143、provider 127、adapter 50。
- MSVC Debug、MSVC Release、ClangCL Debug 均 configure + clean-first build 成功，warnings-as-errors 下 0 warning，最终 CTest 各 8/8；真实 HWND fixture 分别通过 51/53/51 checks，Release hard-gate p95/p99/max 为 1597/1675/1675 us；ContractTest 26 PASS，Release scene probe exit 0/healthy。
- Release 首次 CTest 的 `yuki_windows_tests` 曾被企业 Code Integrity 在进程启动阶段瞬时拒绝；单目标 clean 重建后 direct display 727 PASS，随后整套 Release CTest 最终 8/8。该事件是已解决的环境瞬态，不是测试断言或产品失败，且未从证据中删除。
- Release PID 2120 / session 9105896490926 运行 60031 ms：1276 frames、invalid=0、5000/5000 particles、max gap 141 ms、window captures/failures=67/0、taskbar/window coherent、scene epoch/system/resources/hook 配平，GDI 11→11、USER 15→15、handles 2002→1999，精确 session WARNING/ERROR/uppercase FAIL 为 0。
- 最新 Release EXE 为 `E:\PROJECT\Yuki\out\build\windows-msvc-release\Release\yuki_windows.exe`，402944 bytes，LastWriteTime `2026-08-19 22:40:29.049 +08:00`，SHA-256 `F5BFCA2CEB9D567DFA59F9F4C9A553685B9A71E0CB63FBE4C79ED1B889100FE4`。完整结果见 `docs/evidence/M4_4_ACCEPTANCE.md`。
- M4.4 功能/自动验收 PASS，checkpoint `7fad8a0449165338bcf4d1e0d5033596ff4446a9` 已创建；本文不声称已 push 或创建 tag。M4 正式封板，并成为后续 Windows 产品补全线基线。
- 公开虚拟桌面 API 和原生分类查询均为 best-effort；无法证明时宁可 approximate/不承载，也不制造错误 Carrier。
- 副屏 fullscreen popup、虚拟桌面切换、Explorer restart、3/4 屏和 4K 是既有未执行人工覆盖；除非本轮真实完成，否则继续明确标为未执行。M4.4 不要求重跑 M3 A–F。
