# M4.4 交接记录：按窗口/显示器精确承雪状态

> 当前路线更新（2026-10-02）：用户明确否定连续白色雪面，当前只做 [独立颗粒体积碰撞与堆积验证](../tools/grain-prototype/README.md)，颗粒视觉尚未获得用户认可。高度场 ADR 0004、旧 R0–R4 及下文后续规划均保留为历史；本文 checkpoint、实现和验收数据不改写。有效目标见 [PROJECT_PLAN.md 顶部](PROJECT_PLAN.md)。

> 日期：2026-08-19
> 基线：`6171d1e2e6a6b9465627f5dbde2a0b40ba3c84c3`（M4.3 checkpoint）
> M4.4 checkpoint：`7fad8a0449165338bcf4d1e0d5033596ff4446a9`（`M4.4: track per-display window snow support`）
> 范围：修复 Window carrier 缺席原因的 P1 推断错误，建立精确 `(WindowId, DisplayId)` 四态与原子 LKG 语义；该 checkpoint 正式封板 M4
> 后续决策：2026-08-29 起以 `codex/m4-polish` 为产品补全分支；旧 M5/M6 连续雪堆路线取消，当前活动需求以 `PROJECT_PLAN.md` 为准

## 1. 当前结论

M4.3 已在基线提交完成 checkpoint，其自动化、Release soak、任务栏转换和用户视觉证据继续完整保存在 `docs/evidence/M4_3_ACCEPTANCE.md`。后续代码审阅发现一个新的 P1：M4.3 仍通过“这个 `WindowId` 在整个场景是否存在任意 Carrier”和每屏 broad suppression 反推某一块屏为什么没有 Window carrier。该推断不是 `(WindowId, DisplayId)` 级事实，会在跨屏窗口、真实 eligibility 丧失和捕获失败之间混淆生命周期。

M4.4 已改为显式四态支持事实，并增加相应回归测试。最终三工具链 configure + clean-first build、CTest、直接测试、真实 HWND fixture、ContractTest、Release scene probe 与 60 秒 Release soak 均已通过，且生成了新的可追溯 Release 产物。M4.4 功能/自动验收 PASS，没有技术阻断；checkpoint `7fad8a0449165338bcf4d1e0d5033596ff4446a9` 已创建，M4 正式封板。2026-08-29 的新产品决策不再进入旧 M5/M6，而是从该 checkpoint 开始完成拖窗行为、产品外壳、性能可靠性和发布工程。

## 2. P1 根因

M4.3 的 landed-window-snow 路径在旧 Carrier 缺席时主要询问：

- owner 是否仍 live；
- 本屏是否 broad `windowCarriersSuppressed`；
- 同一 `WindowId` 是否在任意屏仍有 Carrier。

这会产生两个相反方向的错误：

1. 一个跨屏窗口在 A 屏顶边完全遮挡、B 屏仍可见时，B 屏 Carrier 会让全局 `ownerHasCarrier=true`，A 屏已落雪被误判为真实支撑消失并释放。
2. layered/tool/complex、body-only/off-display 或其他已不具承雪资格的窗口若全局没有 Carrier，又可能被误判为可逆遮挡而长期休眠；broad fullscreen suppression 也会掩盖 definitive ineligibility。

Carrier 几何只说明“现在有什么面可以碰撞”，不能权威说明“为什么某一对 owner/display 没有面”。M4.4 因此把 disposition 独立成原子场景事实。

## 3. 精确四态合同

`WindowSnowSupportSnapshot` 以稳定 `(WindowId, DisplayId)` 为键，每个 pair 最多一条，状态为：

- `eligibleVisible`：该 pair 有可承雪的真实物理顶边，normal 模式下至少一个结构合法 span 的 `visibleHeightLimit > 0`；允许发布 Window carrier 和接收新雪。
- `eligibleOccluded`：该 pair 仍具承雪资格，但 normal 模式下顶边完全被遮挡；不发布 Carrier，旧雪休眠、隐藏且不融化，pair 再次 visible 时恢复。
- `eligibleSuppressed`：该 pair 仍具承雪资格，但 fullscreen-ground、workspace-hidden 或失败批次的 eligible LKG 明确要求暂不发布；旧雪同样休眠，不用另一块屏的 Carrier 代理。
- `ineligible`：该 pair 已不能承雪；不发布 Carrier，旧雪立即释放。layered/tool/complex/non-carrying、没有该屏真实物理顶边的 body-only fragment、无效几何等都不能因 broad suppression 获得休眠资格。

active owner 若在有效 observation 中没有该 DisplayId 的精确 pair，不得猜成 occluded：它表示 off-display 或不再受支持，旧雪释放。另一 DisplayId 上同 owner 的状态与 Carrier 不参与本 pair 决策。

## 4. Windows adapter 与 zero-height occlusion

- eligibility 先于 display mode suppression 判定，因此 `ineligible` 优先于 fullscreen broad suppression。
- `eligibleVisible` 的每个发布 Carrier 必须有完全匹配的 visible pair；adapter 归一化后会删除所有缺少该事实的 Window carrier。
- 空 `visibleTopSpans` 表示物理顶边完全遮挡。
- 非空 span 集合若所有结构合法 span 的 `visibleHeightLimit == 0`，同样是 `eligibleOccluded`。这覆盖半开几何中“前窗 bottom 恰好贴住后窗 top”的 exact-touch 场景，不把它误报为 ineligible。
- `visibleHeightLimit < 0`、NaN、反向/裁剪后空 horizontal range 或 mixed malformed span 直接 fail closed 为 `ineligible`，不能伪造 zero-height dormancy。
- 重复 fragment 的同一 pair 以保守优先级归一化，definitive `ineligible` 胜出且与输入顺序无关。
- offscreen owner 不制造 pair；跨屏 owner 为每个实际 display fragment 独立生成 pair。

## 5. SceneTracker 原子状态与 LKG

`windowStates` 与 `windowSnowSupports` 属于同一原子 window observation。支持记录必须满足：非零 WindowId/DisplayId、枚举内有效状态、owner 为当前 active、DisplayId 存在于当前拓扑、pair 唯一且总量有界。unknown owner/display、duplicate/conflict、非法枚举值或容量超限会拒绝整批观察，不按 vector 顺序选择可休眠状态。

有效观察：

- 当前 exact pair 集合整体替换上次 LKG；
- active owner 缺少旧 pair 会清除该 off-display 支撑；
- workspace-hidden owner 只继承仍在当前拓扑内的历史 exact pair：历史 eligible 状态转为 `eligibleSuppressed`，历史 `ineligible` 保持不变；
- DisplayId 从拓扑移除时不保留该 pair；
- tracker reset 同时清空 identity、tombstone 与 support LKG。

失败观察：

- adapter 不发布旧 Window carrier，场景保持 ground-only 的安全几何；
- tracker 保留上一批 window identity 与 exact support LKG；
- 上一批 eligible pair 明确转为 `eligibleSuppressed`，使旧雪在不可信批次休眠；
- 上一批 `ineligible` 继续是 `ineligible`，失败不能把已知不可承雪窗口升级成 dormancy；
- 下一次有效观察正常替换 LKG，不永久粘住旧状态。

## 6. 模拟消费语义

- airborne 粒子只与 owner live 且 exact pair 为 `eligibleVisible` 的 Window carrier 碰撞。
- landed 粒子在 `eligibleOccluded` / `eligibleSuppressed` 下保持 landed、不可见、不融化，直到同一 pair 恢复 visible。
- `eligibleVisible` 仍要求精确 CarrierId 和该粒子的 half-open x 位置有效；稳定 carrier 改变 top 可跟随，宽度收缩或移动后旧 x 不再属于 carrier 则释放。
- `ineligible`、缺少 exact pair、owner missing/retired/destroy 或 DisplayId 改变立即释放并恢复自然下落。
- duplicate/invalid direct-core pair 也 fail closed，不选择 vector 中第一条休眠状态。
- ground 与 System/taskbar 的 M4.3 独立生命周期不变。

## 7. 回归测试结构

当前工作树已加入并在三套工具链通过以下确定性覆盖：

- 同一 spanning WindowId 在主屏 occluded、副屏 visible，主屏休眠恢复且副屏继续正常融化；
- per-display fullscreen suppression 隔离；
- visible -> 空/zero-height occluded -> visible；
- exact-touch zero-height 半开边界；
- negative/NaN/reversed/mixed malformed、body-only、layered/tool/complex/non-carrying 明确 ineligible；
- ineligible 即使处于 fullscreen broad suppression 仍释放；
- missing exact pair、old-x contraction、DisplayId move、retired/destroy 释放；
- failed capture 将 eligible LKG 转 suppressed 并恢复，不释放、不渲染、不融化；
- failed capture 保持历史 ineligible；
- workspace-hidden carry-forward、removed-display pruning、reset；
- duplicate/conflicting pair、unknown DisplayId 拒绝和 reset；
- 每个发布 Window carrier 都有匹配的 `eligibleVisible` pair。

## 8. 最终验收

- 三个 preset 均 configure 成功，并从最终源码完成 clean-first build；warnings-as-errors 保持启用，编译 warning 均为 0。
- CTest：MSVC Debug 8/8、MSVC Release 最终 8/8、ClangCL Debug 8/8。
- 三套 direct checks 一致：core 234、tracker 26、display 727、retry 143、provider 127、adapter 50。
- 真实 HWND fixture：MSVC Debug 51 checks，p95/p99 3520/3706 us；MSVC Release direct 53 checks，p95/p99/max 1597/1675/1675 us，performance gate enabled；ClangCL Debug 51 checks，p95/p99 3804/3959 us。
- `M3LiveProbe.ps1 -ContractTest`：26 checks PASS。
- Release `scene_probe --once` exit 0：healthy、enumeration/hook active、workspace available；2 displays、4 native、5 projected、4 active、0 hidden，display 1 normal、display 2 fullscreen-ground。
- Release PID 2120 / session 9105896490926 实跑 60031 ms：1276 frames、5000/5000 particles、invalid=0、max gap 141 ms、cycles/resets=6/1、status PASS；window captures/failures=67/0、healthy/coherent、queued=0；taskbar ready/coherent，carriers/stale/mismatch=0/0/0；scene epoch、system、resources、hook 全部有效/配平，GDI 11→11、USER 15→15、handles 2002→1999，精确 session WARNING/ERROR/uppercase FAIL 为 0。
- Release 首次 CTest 只有 `yuki_windows_tests` 被企业 Code Integrity 在进程启动阶段瞬时拒绝，并非断言或产品失败；单目标 clean 重建后 direct display 727 PASS，随后整套 Release CTest 最终 8/8，环境瞬态已解决且如实保留。
- Release EXE：`E:\PROJECT\Yuki\out\build\windows-msvc-release\Release\yuki_windows.exe`，402944 bytes，LastWriteTime `2026-08-19 22:40:29.049 +08:00`，SHA-256 `F5BFCA2CEB9D567DFA59F9F4C9A553685B9A71E0CB63FBE4C79ED1B889100FE4`。

完整命令语义、证据字段和边界记录在 `docs/evidence/M4_4_ACCEPTANCE.md`。M4.4 功能/自动验收 PASS，checkpoint `7fad8a0449165338bcf4d1e0d5033596ff4446a9` 已创建，M4 正式封板。

## 9. M4.3 历史证据边界

M4.3 checkpoint `6171d1e` 仍是真实提交；其三工具链、fixture、Release soak、主屏 popup 转换和项目所有者视觉签收仍保存在 `docs/evidence/M4_3_ACCEPTANCE.md`，不删除、不改写、不冒充 M4.4 新证据。它说明 M4.3 当时通过既定验收，但没有覆盖本次 exact-pair P1。

M4.4 不要求重跑 M3 A-F。副屏 fullscreen popup、虚拟桌面、Explorer restart、3/4 屏和 4K 仍是此前未执行的人工覆盖；除非本轮实际完成并记录，否则不得写成已验证。

M4.4 checkpoint `7fad8a0449165338bcf4d1e0d5033596ff4446a9` 已创建；该 checkpoint 创建后工作区为干净状态。M4 正式封板，并成为 `codex/m4-polish` 的代码基线。副屏 fullscreen popup、虚拟桌面、Explorer restart、3/4 屏和 4K 仍为非阻断、未执行的人工覆盖，不得写成已验证。
