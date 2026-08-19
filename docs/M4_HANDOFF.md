# M4.3 交接记录：Shell 任务栏承载面与平坦粒子生命周期

> 日期：2026-08-19
> 基线：`635d1df6cb6a88737a53b1e52fb3e423ec43ef2d`（M4.2 checkpoint）
> 范围：修正可信 Shell implicit Region、任务栏实际承雪状态、任务栏/ground 独立支撑，以及全屏期间窗口顶边粒子的可逆抑制；M5 高度场、雪堆质量和视觉参数均未开始

## 1. 当前结论

M4.2 已在上述提交完成统一验收，历史证据保存在 `docs/evidence/M4_ACCEPTANCE.md`。后续实机观察暴露出三处缺口：真实展开的 Shell 任务栏可能没有显式 Region；隐藏态的 1–2 px wake strip 会被原始 `hasCarrier` 误当成可承雪面；普通 Window carrier 在 fullscreen-ground 中按设计被省略时，已落在窗口顶部的粒子会被当成真实支撑消失而释放。

中间版本曾把底部任务栏与 screen ground 合并为 floor continuity group，并给任务栏缺席 60 个固定步的 grace。该方案会在 popup 时把整个底边粒子群直接顶到任务栏顶部，和项目所有者确认的视觉语义相反，已被完整移除，不是 M4.3 的最终设计。

最终语义是三个独立生命周期：底部原有粒子始终留在 screen ground；完整证明的 popup 使用独立 Carrier 接收新雪；popup 隐藏后，仅其自身粒子从当前位置恢复自然下落。普通窗口粒子在该屏明确抑制 Window carrier，或 live owner 的全部顶边片段因正常遮挡暂时消失时进入不可见休眠，正常模式/可见片段恢复后复原。同一稳定 Carrier 移动后若仍覆盖粒子的 x，粒子跟随新顶边；若同 owner 仍存在其他 Carrier 但旧 x 已不兼容，或发生跨屏、失配、退役，则释放而不休眠。

纠正后的三工具链 clean 验收、直接测试、真实 HWND fixture、probe、Release GUI 60 秒 soak、匹配 Release popup 转换 session 和项目所有者视觉复测均已通过。项目所有者已授权由本提交创建 M4.3 checkpoint，M4 正式封板；M5 尚未开始。

## 2. 数据与坐标边界

- 核心公共头只包含 `DisplayId`、`WindowId`、display-local `SceneUnit`、角色、精度、健康度、可见顶边区间和每屏状态，不含 `windows.h`、`HWND`、`RECT` 或桌面物理像素。
- Windows provider 输出桌面物理像素观察；`LegacySceneAdapter` 按每块显示器物理矩形裁剪，再独立换算到该屏 SceneUnit/DIP。
- 同一窗口跨屏使用同一 `WindowId`；Window carrier 另携 owner identity。任务栏、窗口顶边和 screen ground 使用包含 `DisplayId` 且互不冲突的 Carrier ID 域，不存在 ground↔taskbar continuity ID。
- 每个 `DisplaySnapshot` 只发布平台中立的 `windowCarriersSuppressed`，表达该屏因 fullscreen-ground/ground-fallback 有意省略 Window carrier；Win32 模式细节不进入模拟核心。
- `WindowSceneSnapshot` 分离 active、workspace-hidden 与 retired。只有 owner 仍 live，且该屏有意抑制 Window carrier 或该 owner 的全部顶边片段因遮挡暂时消失时，才允许可逆休眠；销毁/退役不能伪装成遮挡。

## 3. Windows provider 与 Region 语义

- `EnumWindows` 提供前到后 Z 序；DWM extended frame bounds 是主路径，`GetWindowRect` 仅作 approximate fallback。
- hidden、minimized、cloaked、无尺寸、Progman/WorkerW、Shell taskbar、本进程和显式忽略 HWND 不进入普通窗口场景。
- 普通应用的 `GetWindowRgn()==ERROR` 单独出现时按没有显式 Region 的隐式矩形处理，不用 `GetLastError` 猜测；SIMPLE 使用 tight local box；COMPLEX 只作保守 occluder，禁止承载和 fullscreen；NULL 是 empty exclusion，不遮挡、不承载、不参与 fullscreen。
- HRGN 分配/删除异常、类名或样式查询失败属于 metadata unknown：只允许保守遮挡，不能成为未经验证的 Carrier 或 fullscreen candidate。
- Shell taskbar 的 ERROR 采用更严格的独立策略：只有已知 Shell 类、任务栏 HWND/PID 绑定、主栏精确匹配 `Shell_TrayWnd`、Shell PID 与外框前后稳定，且 HRGN 创建/必要查询/释放都成功时，才解析为完整本地外框的 `implicitRectangle`。日志为 `source=shell_implicit_rect kind=implicit_rect`；原生 SIMPLE 仍为 `source=window_region kind=simple`。
- `WindowId` 使用 HWND token、PID、可得的进程创建时间与按序 destroy/create hint；hint 队列溢出会整体失效身份历史，不猜测复用关系。

## 4. 任务栏 snow-surface 状态

原始 `hasCarrier` 只说明采集到了可参与原子快照的裁剪几何，不再等价于“可以承雪”。`TaskbarGeometryRecord::snowSurfaceState` 明确区分：

- `unavailable`：不发布 System carrier。包括 1–2 px wake strip、部分动画、无效或缺失几何、AppBar 查询未知、owner 不匹配。
- `fixedVisible`：只有已证明 fixed 且几何完整展开的任务栏。
- `autoHideFullyExposed`：只有 `ABM_GETAUTOHIDEBAREX` 返回当前任务栏精确 HWND，且几何完整展开的 auto-hide 任务栏。

top/bottom 用物理高度判断展开厚度，left/right 用宽度；允许最多 2 个物理像素的 DPI/取整损失。该状态进入 before/after 原子 epoch、fingerprint、readiness、日志、probe 合同与 DisplayId 隔离。

`normal` 发布已验证的 fixed 或 fully-exposed auto-hide System carrier、普通 Window carrier 和 screen ground。`fullscreen-ground` 禁止普通 Window carrier，只在同一屏同时证明 exact auto-hide owner、可见 Shell HWND、有效且完整展开 Carrier、全屏前景覆盖和任务栏位于其上方时发布临时 System carrier；screen ground 始终保留。`ground-fallback` 只有 ground。

## 5. 平坦粒子支撑语义

- 粒子落地后锁定精确 `CarrierId`；任务栏、ground 和窗口顶边之间不迁移支撑。
- screen ground 在 popup 的每一 tick 都保持原位置、参与渲染、贴合底边并按现有速率正常融化。popup 不移动、不隐藏、不冻结也不重置这批粒子；原生任务栏位于其上方时可能从视觉上遮住它们。
- fully verified popup 提供独立 System carrier，新落雪可以在其顶部形成另一批平坦粒子，和 ground 粒子同时存在。
- popup 隐藏使任务栏 Carrier 消失，仅任务栏绑定粒子在当前位置解除 landed 状态并自然下落。其 life、radius、opacity 和 visual identity 延续，后续再次碰撞不会回春或重新长大。
- Window carrier 保存 `ownerWindowId`。owner 仍 active/workspaceHidden，且该屏 `windowCarriersSuppressed=true` 或整个场景已没有该 owner 的任何顶边 Carrier 时，窗口顶边粒子休眠、不可见且等待同一兼容支撑恢复；后一分支对应 normal 模式中的完全顶边遮挡，不把任意缺席都当休眠。同 ID Carrier 移动后若仍拥有该粒子的半开 x 位置，粒子跟随新顶边；若同 owner 仍有任何 Carrier 但旧 x 已不再拥有，则立即释放。跨到其他 DisplayId、几何失配、owner missing/retired 或 destroy 也走释放路径。
- 抑制状态逐 DisplayId 处理；跨屏窗口不能因为另一屏仍有同 owner Carrier 而串用生命周期。

这仍是 M4 的平坦粒子行为，不是 M5 的连续高度场、质量守恒或雪堆滑落。

## 6. 当前自动化证据

三套 preset 均完成 configure、clean-first build，并在 warnings-as-errors 下零编译 warning、CTest 8/8：MSVC Debug、MSVC Release、ClangCL Debug。每套直接测试均为：

- core simulation：229；
- SceneTracker lifecycle：15；
- Windows display/taskbar registry：727；
- display retry：143；
- WindowSceneProvider：127；
- Windows LegacySceneAdapter：40；

真实跨进程 HWND fixture：MSVC Debug 51 checks、p95/p99/max 3259/3429/3429 us；MSVC Release 53 checks、1455/1851/1851 us，hard gate enabled；ClangCL Debug 51 checks、3138/3252/3252 us。PowerShell `M3LiveProbe.ps1 -ContractTest` PASS 26。

新增覆盖包括：wake/partial/unknown 不发布 System carrier；fixed/auto-hide 只有完整展开才发布；四边、1/2 px、≤2 px 取整容差；atomic/fingerprint/readiness 和 DisplayId 隔离；normal/fullscreen-ground/ground-fallback；ground 与 popup 独立共存；隐藏只释放 taskbar 粒子且重落不重置 life/radius；窗口 fullscreen 休眠/恢复；稳定 Carrier 移动跟随；旧 x 不兼容、跨屏和退役释放；跨屏抑制隔离。

纠正源码的 Release `scene_probe.exe --once` exit 0、scene health healthy：2 displays、3 native/4 projected windows、主屏 2 个 exact application Carrier、WinEvent active、workspace capability available。该 one-shot 结果不是 popup 转换或粒子视觉证据。

Release PID 4264 / session 18314294493034 在精确墙钟区间 19:24:38.359–19:25:38.448 静态运行 60.000 秒 PASS：1275 frames、max gap 141 ms、invalid=0、cycles=6、resets=1、topology retry=0/0、system stable=1；window captures/failures=70/0、wakes=22、health healthy/coherent=1、windows/fragments/spans=3/4/4、queued=0；taskbar observed=2、mismatch=0、ready/coherent=1、carriers/stale/error=0/0/0；scene epoch valid=1、hook 1/1、resources balanced=1，GDI 11→11、USER 15→15、handles 2002→1999，result=0 / `M1_SOAK_RESULT PASS`。该精确 session 区间 WARNING/ERROR/uppercase FAIL 均为 0。

两个 auto-hide 任务栏在整轮中保持隐藏 2 px wake strip，`snow_surface=unavailable`，所以 carriers=0 是正确结果。该 Release 运行是静态 soak，不证明最终 popup 视觉语义。

## 7. 最终视觉证据与覆盖边界

- 任务栏 auto-hide 设置未被测试代码修改。
- 最终视觉运行是 Release PID 19332 / session 83030861989803；结束字段为 result=0、failure_seen=0、resources_balanced=1、system_stable=1、scene_epoch_valid=1，taskbar ready/coherent/mismatch=0，window scene healthy/coherent、captures/failures=8001/0，hook start/stop=1/1 且 balanced。
- 当前旋转日志保留该 session-tagged 记录 1771 条，其中 `shell_implicit_rect` 23、`autohide_exposed` 23、`unavailable` 1361、主屏 `fullscreen_popup=1` 1，tagged WARNING/ERROR 均为 0。尾部在 captures 15629、15634、15636、15642、15664、15670、15672 附近反复出现 System carrier `1→0→1→0→1`，证明隐藏/展开发布链实际切换并收敛。
- 项目所有者在同一 Release session 中完成观察并确认“好的，我看视觉效果好像没什么问题了”：底边雪保持独立，没有随 popup 整体上移；任务栏顶部独立承雪并在隐藏后自然释放；窗口顶部没有再观察到明显回归。这是 session 状态/日志与用户现场观察的组合证据，不是像素或视频捕获。
- 本次只明确证明主屏 explicit fullscreen popup；副屏 fullscreen popup 未执行，但作为非阻断人工覆盖保留。
- 旧现场观察捕获过主屏 `2 px -> 60 px -> 2 px` 与副屏 `2 px -> 72 px -> 2 px`，并证明 trusted implicit Region 和主屏 fullscreen popup 的原生链路能执行。
- Debug PID 17220 / session 73959887505620 的 60 秒 PASS、32 条 `shell_implicit_rect`、93/0 window-scene capture/failure 和资源/hook 配平都发生在纠正模拟语义之前。该受控 helper 创建的全屏窗口使日志出现 `normal=1 fullscreen_ground=1`，所以对应屏普通 Window carrier 缺席本身是 M4 模式策略，而不是 HWND 分类退化；旧模拟错误在于没有休眠/恢复这些仍存活窗口的已落粒子。该 session 只能作为原生几何诊断，不能证明纠正后的 ground 保留、popup 雪自然下落或窗口雪恢复。
- M4.2 Release soak、100-HWND fixture、scene_probe 和旧 Explorer restart 继续属于 checkpoint `635d1df...` 的历史证据，不是纠正后 M4.3 acceptance。
- 未执行纠正后副屏 fullscreen popup、虚拟桌面切换、Explorer restart、3/4 屏或 4K 压力矩阵；这些是非阻断人工覆盖，不冒充已完成。未重跑 M3 A–F。

当前 Release 产物：`E:\PROJECT\Yuki\out\build\windows-msvc-release\Release\yuki_windows.exe`，392704 bytes，LastWriteTime `2026-08-19 19:15:17.062 +08:00`，SHA-256 `1590C75088762EF2D92D405EF37B655C31F66077DC6187DA38556951F218C703`。它已通过 Release console tests、probe 和上述 GUI soak。

完整证据状态见 `docs/evidence/M4_3_ACCEPTANCE.md`。M4.3 功能验收已 PASS，并由本提交创建 checkpoint；M4 正式封板，M5 尚未开始。
