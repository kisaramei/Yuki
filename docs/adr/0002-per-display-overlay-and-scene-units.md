# ADR 0002：每显示目标 Overlay 与局部 SceneUnit

- 状态：Accepted
- 日期：2026-08-13
- 修订：2026-08-19（M3.1 拓扑/任务栏 readiness；M3.2/M3.2.1 in-flight follow-up deadline）
- 适用里程碑：M3

## 背景

M2 的 Windows 壳使用一个覆盖虚拟桌面的 Overlay，粒子空间从 `(0,0)` 开始，窗口与鼠标却来自桌面物理像素。只要虚拟桌面原点不是 `(0,0)`，或显示器 DPI 不同，这两套坐标就会分离。当前 125% 横屏与 150% 竖屏的拓扑中，副屏原点为 `(2560,-185)` px，因此旧模型会产生约 185 px 的垂直偏移。

## 决策

1. Windows 平台边界使用桌面物理像素；核心和 `RenderFrame` 只使用显示器局部 `SceneUnit`。Windows 上 1 SceneUnit 等于 1 DIP。
2. 对显示器 `D`，统一使用：

   ```text
   scale = dpi / 96
   localDip = (desktopPx - D.monitorOriginPx) / scale
   ```

   矩形与接缝区间均为半开区间。
3. `DisplayRegistry` 将系统枚举结果整理为唯一逻辑显示目标。桌面物理矩形相同的镜像输出只保留一个目标；`DisplayId` 在本次进程会话内稳定，不承诺跨进程稳定。
4. 每个活动逻辑显示目标拥有一个独立、不可激活、鼠标穿透的顶层 Overlay，以及一个独立 Direct2D renderer。Overlay 的物理矩形必须与显示器 `rcMonitor` 完全一致；renderer 只读取该屏 `RenderFrame`，并按该屏 DPI 把 DIP 映射到设备像素。
5. 显示拓扑变化采用“重新枚举 → diff → 创建、更新或销毁 Overlay”的事务式流程。枚举失败时保留最后一份有效拓扑，不用空结果摧毁现有窗口。
6. Windows adapter 在进入核心前完成鼠标与障碍矩形的 display-local 转换，并显式排除全部 Overlay HWND。M3 只投影 M2 已有的简化 `CarrierSurface` 合约；窗口可见顶边、持久 `WindowId` 和遮挡片段属于 M4。
7. 平台层根据物理相邻边生成有向 `DisplayTransition`。只有真实接触且区间重叠的边能够迁移粒子；物理空隙与外边缘回收粒子，不做环绕，也不复制粒子。
8. `flakeCount` 是所有活动逻辑目标的全局总数。核心按逻辑面积使用最大余数法得到每屏精确配额；镜像目标不重复分配。
9. 每次原生刷新只消费一份一致的 DisplayConfig snapshot；原生 observation 采用整批原子成功语义。source/fallback 暂态失败保留 last-known-good，不把跨两个拓扑时刻的数据拼成一次提交。显示刷新合并重复消息，单个事件序列最多执行 6 次尝试，并由该序列最早 observed 事件实际到达时刻起算的 2 秒 deadline 封闭。
10. 显示拓扑 readiness 与 Shell 任务栏 Carrier readiness 分离。只要 DisplayRegistry observation 可信且每个 Overlay 精确匹配当前逻辑显示目标，就提交显示场景；任务栏批次若暂态失败，必须整批丢弃并安装 0 个旧任务栏 Carrier，绝不回滚可信显示拓扑或继承上一拓扑的 Carrier。后续周期采样只可原子安装当前已验证批次。Shell taskbar 的承载矩形仅由其结构化 window region 解析；该规则不推广到普通窗口可见区。
11. 2 秒显示刷新硬门限只约束可信 DisplayRegistry/Overlay 拓扑收敛。Shell 任务栏 readiness 是独立异步指标：运行时必须保证 `stale=0`、安全 `pending` 和程序持续存活；若/当 Shell 再次提供可信批次时进入 `ready/recovered`，但不承诺 2 秒，Explorer 长期未运行时可保持安全零 Carrier。M3.1 物理验收历史基线要求最终恢复：2026-08-18 修复版 clone 实测中 Overlay 在 47 ms 收敛，任务栏在 4518 ms 恢复；项目所有者审阅安全性与视觉结果后批准该口径并接受此已知限制。M3.2/M3.2.1 未重跑 A–F。
12. 刷新事务 in-flight 时到达的 observed B/C 不属于当前已取得的 snapshot：它们的 reason 合并为一代 follow-up，墙钟起点保存为最早实际到达时刻。A 失败、退避和重试不得清空或延长该时间；A 成功后 follow-up 获得新的 attempt count 与 backoff 状态，但 `startedAt/deadlineAt` 仍为 earliest arrival / earliest arrival + 2000 ms。首次 follow-up 枚举立即投递，100 ms 只表示首次失败后的 retry delay。promotion 时已经达到 follow-up deadline 必须终止且不得 Post；A 自身超时也不能由 B 绕过。promoted follow-up queued 期间的请求并入当前序列且不续期，只有其 in-flight 后到达的真实事件才创建下一代。
13. `CreateWindow` / `SetWindowPos` / `UpdateWindow` 同步产生的 Overlay `WM_DPICHANGED`，只有在刷新 in-flight、DisplayId 唯一对应当前 candidate 且 X/Y DPI 完全相等时才可标为 `transactionGenerated`；它不得写 follow-up reason/time。不能严格证明时必须按 observed 处理。正常动态拓扑演进要求 `QueryDisplayConfig` 提供可信、完整、原子的 source identity snapshot；fallback-only 只保证有效 GDI observation 的首次建立、exact-equivalent refresh 和 last-known-good 安全，非等价 observation 持续存在时按事件到达锚定的有界门限安全退出，不将 `\\.\DISPLAYn` alias 冒充稳定动态身份。

## 结果

- 负 X/Y、混合 DPI、横竖屏和显示器原点变化不再进入核心坐标。
- 显示器接缝所有权、绘制和输入归属均可用纯函数测试验证。
- 每屏资源可独立 resize、丢弃和恢复，热插拔不要求重启进程。
- 复制/扩展切换期间 Explorer 暂时隐藏或迁移任务栏时，可信 Overlay 拓扑可以继续运行；任务栏状态通过 `ready/pending/recovered` 独立诊断，`pending` 只允许当前已验证 Carrier 或安全的零 Carrier。
- 现场验收分别报告 `OverlayConvergenceMilliseconds` 与 `TaskbarReadyMilliseconds`；前者必须在 2 秒内，后者作为 Shell 异步恢复基线和已知限制记录。
- M3 不引入 M4 的完整窗口场景，也不引入 M5 的高度场、雪堆或质量迁移。
