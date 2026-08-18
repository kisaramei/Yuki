# M3.2 / M3.2.1 功能验收证据

> 日期：2026-08-19
> 分支：`master`
> 验收基线 HEAD：`395814c0652ef4657aef5baf224284800012c9ae`
> 提交状态：随 M3.2.1 checkpoint 纳入版本控制，未 push

## 1. 范围与结论

M3.2 修复了 `DisplayRefreshRetry` 的 in-flight 成功竞态：第二个真实显示事件若在当前事务取得快照后到达，不再随 `succeeded()` 清空。M3.2.1 继续修复其墙钟预算：follow-up 的 2 秒 deadline 从最早 observed follow-up 的实际到达时刻起算，不再从旧事务成功的 promotion 时刻续期。补丁只修改显示刷新状态机、Windows 应用接线、对应单元测试和 M3 文档/ADR；没有进入 M4/M5，也没有实现雪花视觉参数、控制面板、macOS 或窗口场景架构。

三套要求的工具链、probe ContractTest 与独立 Release 60 秒 soak 均通过。M3.2.1 已随 checkpoint 正式封板，M4 可开始但此时尚未实现。本轮没有重跑 A–F 物理显示矩阵；旧 A–F 仅是 M3.1 历史基线，也没有把任何旧的扩展模式 state 文件描述成 clone After 证据。

## 2. P1 根因与状态转换

旧转换为：

```text
A request -> begin A -> observed B while A in-flight
-> A succeeds -> succeeded() resets all state -> B lost
```

新转换为：

```text
A request -> begin A -> observed B/C while A in-flight
-> merge B/C into one followUpReasons mask
-> followUpStartedAt = min(actual observed arrival times)

A transient failure
-> retain follow-up mask and earliest arrival
-> keep A attempts/backoff/start/deadline unchanged

A success before its deadline
-> promote the mask into one active sequence
-> attempts=0, next retry delay=100 ms
-> start=earliest follow-up arrival, deadline=start+2000 ms
-> immediately queue one WM_REFRESH_DISPLAYS (100 ms is not an initial wait)
-> run the normal DisplayRegistry::refresh path and read a new full snapshot
```

若 A 到达 deadline 或不可恢复，仍按 A 的既有安全退出语义终止；B 不得绕过失败门。若 promotion 时已经达到 B 的到达锚定 deadline，`succeeded()` 保留 B 的 reason/start/deadline/attempts 终态，返回 `terminalExit`、`messageQueued=false`，Main 不 Post 并安全退出。多个 in-flight 请求只产生一个 follow-up；promoted sequence 仍 queued 时的新 reason 只并入当前序列且不续期，只有它进入 in-flight 后到达的真实 D 才形成下一代。

Main 在 `ReconcileCurrentDesktop()` 后只采一次 `commitCompletedAt`，同一时间同时检查 A deadline、调用 `succeeded(commitCompletedAt)`、记录 settled 起点和计算 follow-up remaining。完成动作由纯 router 完整分派：`none` 完成并清 pending；`attemptNow` 失效 scene/pointer 并只 Post 一次；`terminalExit` 不 Post、保留终态日志并调用 `FailDisplayRefreshAt`；`scheduleRetry` 被视为 success-path 契约违例，明确记录 ERROR 后安全终止。

Overlay 事务同步产生的 `WM_DPICHANGED` 只有在 in-flight、DisplayId 唯一匹配且 X/Y DPI 与 candidate 完全一致时才标为 `transactionGenerated`；它不写 follow-up reason 或 timestamp，也不创建序列。无法证明或 DPI 不同的消息仍按 observed 处理。

## 3. 回归测试

`yuki_windows_display_retry_tests` 当前为 143 checks：M3.2 从 M3.1 的 88 增至 127，M3.2.1 再增加 16 项精确断言。关键覆盖：

- A@1000、B@1100、A success@1200 后，follow-up `startedAt=1100`、`deadlineAt=3100`、`attempts=0` 且只产生一次；
- B@1100/C@1150 的 reason 正确 OR 且不延长时间；乱序 synthetic C@1050 会把 earliest 精确改为 1050；
- 无 in-flight 新请求时成功不生成额外刷新；
- B 到达后 A transient failure、retryScheduled、timerFired 和下一次 beginAttempt 全程保留 B reason/time，A 的预算不变；promotion 恢复 100 ms retry delay，但 deadline 仍是 B+2000；
- B 与 A 同为 1000、A 在 2999 成功时只余 1 ms，`beginAttempt(3000)` 必须 terminal；promotion 等于或超过 B deadline 均不 Post；A 自身到 deadline 优先终止且不能被 B 绕过；
- 连续 `transactionGenerated` DPI 不启动、不修改既有 follow-up reason/time，也不递归生成刷新；
- A→B→D 只逐代产生一个 follow-up，D 成功后所有 bool、attempt、reason、start/deadline 字段归零；
- Main-like router 精确断言 `terminalExit=0 post/1 fail`、`attemptNow=1/0`、`none=0/0`，并把真实 expired-promotion action 接入 router；
- HWND-free synthetic seam 精确执行两个 `attemptNow` 回调动作。

最后一项证明状态机产生两次刷新动作；Main 的动作接线会重新进入正常完整枚举路径。它不是一次真实 HWND/硬件事件注入，也不冒充观测到两次原生 `QueryDisplayConfig` 调用。

## 4. P2 fallback-only 支持边界

本次没有删除 `DisplayRegistry::applyEnumerationResult` 的 fallback equivalence gate，也没有把 GDI `\\.\DISPLAYn` alias 当成稳定 logical source identity。

- 正常运行期分辨率、DPI、主屏、热插拔和 clone/extend 演进要求 `QueryDisplayConfig` 成功返回一份可信、完整、原子的 source snapshot。
- `QueryDisplayConfig` 长期不可用时，fallback-only 只保证有效 GDI observation 的首次启动、exact-equivalent refresh 和 last-known-good 安全。
- 与已提交 LKG 不等价的 fallback observation 会返回 `ERROR_RETRY`、清空 diff 并保留 LKG；以最早 observed 到达时刻锚定的 2 秒/最多 6 次仍无法取得可信 source snapshot 时安全退出。

原因是 GDI alias、RECT 或 primary flag 都不能在 hotplug、clone/extend 和名称复用时唯一证明 logical source 身份。小补丁中放宽该 gate 会引入 DisplayId 错绑或跨时刻拼接，因此明确记录限制而不是伪装成已支持动态 fallback-only 演进。既有合成测试已分别覆盖 fallback-first、identical fallback 保 ID、changed fallback 原子拒绝/LKG 保留和 source snapshot 恢复。

## 5. 三套 configure、clean-first build 与 CTest

使用 Visual Studio 2026 随附 CMake/CTest：

```powershell
$CMake = 'C:\Program Files\Microsoft Visual Studio\18\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe'
$CTest = 'C:\Program Files\Microsoft Visual Studio\18\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\ctest.exe'

& $CMake --preset windows-msvc-debug
& $CMake --build --preset windows-msvc-debug --clean-first
& $CTest --preset windows-msvc-debug --output-on-failure

& $CMake --preset windows-msvc-release
& $CMake --build --preset windows-msvc-release --clean-first
& $CTest --preset windows-msvc-release --output-on-failure

& $CMake --preset windows-clangcl-debug
& $CMake --build --preset windows-clangcl-debug --clean-first
& $CTest --preset windows-clangcl-debug --output-on-failure
```

| Preset | Configure | Clean-first build | Warning gate | CTest | 直接检查数 |
|---|---|---|---|---|---|
| `windows-msvc-debug` | PASS | PASS | 0 warning，`/W4 /WX` | 4/4 PASS | core 182；display 667；retry 143 |
| `windows-msvc-release` | PASS | PASS | 0 warning，`/W4 /WX` | 4/4 PASS | core 182；display 667；retry 143 |
| `windows-clangcl-debug` | PASS | PASS | 0 warning，`/W4 /WX` | 4/4 PASS | core 182；display 667；retry 143 |

三套的 `yuki_core_public_headers_are_platform_neutral` 均通过。

## 6. Live probe 合同

实际命令：

```powershell
powershell.exe -NoProfile -ExecutionPolicy Bypass `
  -File .\tests\windows\M3LiveProbe.ps1 -ContractTest
```

结果：`PASS: 18 M3 live-probe contract checks`，exit 0。该合同验证 probe 自身的 session/refresh/taskbar carrier 状态、时序、Region capture 与 DisplayId clone/restore 连续性，不宣称覆盖本次 C++ follow-up 状态机。

## 7. Release 60 秒 soak

实际产物与参数：

```powershell
E:\PROJECT\Yuki\out\build\windows-msvc-release\Release\yuki_windows.exe `
  --m1-soak-seconds 60 --seed 20260818
```

- PID：18764；session：80591251310550；自行退出，exit 0。
- `m1_soak_complete`：60016 ms，1276 frames，max gap 140 ms，cycles 6/6，D2D reset 1/1。
- `status=PASS`，expected/actual 5000/5000，`invalid=0`，`render_healthy=1`，`scene_epoch_valid=1`。
- active GDI 11→11、USER 11→11、process handles 1970→1970，`system_stable=1`，没有持续增长。
- session end：factory 2/2、target 4/4、bitmap 4/4、Overlay 2/2，`resources_balanced=1`。
- topology retry pending/active 0/0；taskbar `ready`，observed/carriers 2/2，`stale=0`、`error_carrier=0`、`taskbar_coherent=1`。
- 当前 session 中 `ERROR:`、`WARNING:`、`status=FAIL` 与 terminal refresh 计数均为 0。
- 最终行：`M1_SOAK_RESULT status=PASS exit_code=0 completed=1 invalid=0 resources_balanced=1 scene_epoch_valid=1`。

原始日志位于被忽略的 LocalAppData 路径；上述关键字段已转录到随 checkpoint 纳入版本控制的 evidence 文件，原始日志不是唯一验收依据。

## 8. Release 产物

- 绝对路径：`E:\PROJECT\Yuki\out\build\windows-msvc-release\Release\yuki_windows.exe`
- 大小：322048 bytes
- 修改时间：2026-08-19 00:13:52.771 +08:00
- SHA-256：`4602504BBF2FB0D1FD5C9A198AAF1C66006C56C5AAFDD173F8058E91E7F05098`

## 9. Git 与交付状态

M3.2.1 验收开始时已经存在并必须保留以下未提交 M3.2 工作树：

```text
 M docs/M3_HANDOFF.md
 M docs/PROJECT_PLAN.md
 M platform/windows/DisplayRefreshRetry.h
 M snow/src/Main.cpp
 M tests/windows/DisplayRefreshRetryTests.cpp
?? docs/evidence/M3_2_ACCEPTANCE.md
```

M3.2.1 验收结束后精确暂存并创建本地 checkpoint，未 push、未打 tag。checkpoint 后状态为：

```text
clean
```

对已跟踪 diff 与本 evidence 文件执行 whitespace check 均无错误；Git 仅提示工作树 LF 将按仓库配置转换为 CRLF。`DisplayRegistry.h/.cpp` 与 `DisplayRegistryTests.cpp` 均未修改，也没有修改 M4/M5、视觉参数、设置 UI、文案、macOS 或其他无关文件。
