# Yuki 项目总规划（Windows 优先）

> 状态：M4.3 checkpoint `6171d1e` 之后发现的跨屏 Window carrier P1 已由 M4.4 exact-pair 四态修复；最终三工具链 clean 验收、direct tests、fixture、probe 与 Release 60 秒 soak 全部通过。M4.4 checkpoint `7fad8a0449165338bcf4d1e0d5033596ff4446a9` 已创建，M4 正式封板，M5 可以开始｜最后更新：2026-08-19｜当前工作名：Yuki / Desktop Snow｜当前主平台：Windows｜后续平台：macOS（Windows 版本稳定后启动正式移植）

本文档是项目的产品与工程实施总纲。后续实现会话应先阅读本文，再按里程碑顺序工作。若代码实现与本文的目标行为冲突，应先确认是实现缺陷还是产品决策发生了变化；确认变更后，要同步更新本文、测试和必要的 ADR（架构决策记录）。

---

## 1. 已确认的产品方向

### 1.1 一句话定义

Yuki 是一个轻量、低打扰的桌面飘雪程序。它的差异化不只是“在屏幕最上层播放雪花动画”，而是让雪真正存在于桌面空间中：雪会受风和鼠标影响，会落在屏幕、任务栏以及多个可见窗口的顶边上，并逐渐形成能够滑落、滚动和融化的雪堆。

### 1.2 核心体验

用户启动程序后应该感受到：

1. 雪花像柔软的小绒毛球，而不是细致、锐利的雪花贴图。
2. 雪花的大小、速度、摆动和透明度有自然差异。
3. 风会推动雪花，移动中的鼠标会在附近产生斥力。
4. 普通窗口不是背景图片的一部分，而是真正能够承接积雪的物体。
5. 多个互相遮挡的窗口，都能在各自仍然可见的顶边片段上积雪。
6. 雪堆不是一排停止不动的粒子，而是连续的、会找平、滑落并从边缘掉下的物质。
7. 程序常驻托盘，设置清楚、随时可暂停或退出，不抢焦点、不妨碍正常操作。
8. 用户可见文案保持“毒舌傲娇女仆”的角色感，但不能妨碍理解错误、权限和恢复方法。

### 1.3 已由项目所有者确认的关键决策

- 开发顺序是 Windows 优先，Windows 达到可发布质量后再正式移植 macOS。
- 架构从现在起要保留共享核心与平台壳的边界，但不提前编写 macOS 平台代码。
- 每个唯一逻辑显示目标使用独立 Overlay 和局部坐标，不能继续依赖一个横跨虚拟桌面的巨型窗口；镜像输出共享同一逻辑目标。
- 当某块屏幕最上层是全屏窗口时，忽略普通窗口顶边；雪继续飘落，并把该屏幕底边当作地面进行堆积。
- 普通窗口模式下，只在实际可见的窗口顶边片段上积雪。
- 任务栏、自动隐藏任务栏弹出状态和屏幕底边属于系统承载面。
- 积雪采用“一维高度场 + 少量动态雪团”的近似，不做完整二维颗粒刚体模拟。
- Windows 与 macOS 使用各自原生 Overlay、渲染器、托盘/状态栏和设置 UI；不采用 Electron，也不为了统一 UI 强行引入 Qt。

### 1.4 Windows 首发范围

首发主目标：

- Windows 11 x64。
- Windows 10 22H2 x64 作为兼容目标；正式支持承诺在 M0/M9 发布检查时确认。
- Windows 透明覆盖层、Direct2D、托盘、设置、窗口场景和任务栏检测。
- 单屏、多屏、混合 DPI、负虚拟桌面坐标、横竖屏、热插拔。
- 普通窗口、重叠窗口、最大化窗口、无边框全屏、任务栏与自动隐藏任务栏。
- 版本化设置、本地日志、暂停/继续、单实例和可靠退出。

首发不承诺：

- Windows XP/7/8 兼容。
- 32 位 x86 构建。
- ARM64 原生包；在 x64 版稳定后另行评估。
- 读取窗口像素并识别圆角、透明洞或不规则轮廓。
- 在 UAC 安全桌面、登录界面、锁屏界面上显示。
- 注入其他进程、使用内核驱动或绕过游戏反作弊。
- 完整二维颗粒物理、GPU Compute 雪堆或逐粒子互相碰撞。
- 云同步、账号、联网遥测、插件系统、脚本系统和主题商店。

---

## 2. 行为规格

这一节定义目标行为。实现时不能再用“看起来差不多”替代明确语义。

### 2.1 场景优先级

每块显示器独立判断，优先级从高到低如下：

场景选择与承载面组合分成两步，不能把这份列表直接实现成“前一项存在就屏蔽后一项”：

1. 先确定生命周期：运行、用户暂停、锁屏/睡眠、单屏休眠或显示器关闭。非运行状态停止对应模拟和高频渲染。
2. 再为每屏选择模式：`normal` 或 `fullscreen-ground`；场景采集失败则进入 `ground-fallback`。
3. `normal` 组合普通窗口 Carrier、当前可见的系统栏 Carrier 与 screen ground。
4. `fullscreen-ground` 禁用普通窗口 Carrier，保留 screen ground；只有原生几何证明自动隐藏任务栏已基本完整展开（标称厚度与屏内可见厚度相差不超过 2 物理 px）时，它才作为临时系统 Carrier 接住新雪。
5. `ground-fallback` 只保留核心根据显示器尺寸生成的 screen ground，不允许崩溃或让雪无限坠落。

### 2.2 目标行为表

| 场景 | 目标行为 | 备注 |
|---|---|---|
| 空中雪花 | 按固定时间步更新，受重力、低频摆动、风和鼠标斥力影响 | 运动不能依赖实际帧数 |
| 普通窗口 | 雪落在窗口可见顶边，并转化为雪堆质量 | 只处理向上的水平支撑边 |
| 多窗口叠加 | 每个窗口仍可见的顶边片段都可积雪 | 高层窗口遮住的片段不接收也不渲染积雪 |
| 完全被遮挡窗口 | 暂停接收和渲染；保留有上限的雪堆状态并缓慢融化 | 再次显露时可以恢复，不能无界占用内存 |
| 最大化但未全屏 | 将其视作普通窗口/工作区窗口；是否能看到顶边由几何结果决定 | 禁止继续用 `top < 10` 判断 |
| 无边框全屏 | 抑制该屏普通窗口顶边，雪主要落到屏幕底边 | 已确认的 3a 语义；只有经完整展开厚度证明的自动隐藏任务栏才可临时承雪 |
| 固定任务栏 | 在任务栏朝上的可见顶边积雪 | 多屏任务栏分别处理 |
| 自动隐藏任务栏处于隐藏状态 | 任务栏不作为可见承载面，使用屏幕底边 | 可保留细触发边，但不在其上画厚雪 |
| 自动隐藏任务栏弹出 | 在完整展开证据成立后 250 ms 内识别，并把其顶部作为独立承载面；1–2 px 唤醒条和动画中间态不算弹出 | M4.3 平坦粒子阶段不迁移已有 ground 雪：底边粒子继续原地渲染并融化，popup 顶部接收另一批雪；任务栏隐藏后只让其自身粒子自然下落且不重置 life/radius，连续高度场和质量行为仍属 M5 |
| 屏幕底边 | 永久兜底地面；全屏时是主要积雪面 | 雪不能越过后永久丢失资源 |
| 缓慢移动窗口 | 雪堆跟随窗口移动 | 位置停止后 100 ms 内收敛 |
| 快速拖动窗口 | 雪堆跟随主体，但按速度甩落一部分边缘/松散质量 | 甩落量必须有上限 |
| 调整窗口宽度 | 重叠范围内的雪保留并重采样；被裁掉的质量掉落或回收 | 质量变化要可统计 |
| 最小化/关闭窗口 | 释放一批有上限的动态雪团，其余质量回收 | 不创建成千上万个新粒子 |
| Z 序改变 | 只重新计算可见区；雪堆不凭空瞬移到另一个窗口 | 新遮挡区隐藏，重新显露区恢复 |
| 窗口跨显示器 | 按显示器切片、重采样并尽量守恒质量 | 不复制粒子，不在接缝重复绘制 |
| 显示器拔出 | 立即停止该屏渲染，在 2 秒内释放其资源 | 其他屏继续运行 |
| 显示器接入 | 在 1 秒内创建 Overlay 并开始下雪 | 不重启应用 |
| DPI/方向变化 | 重建坐标变换和目标资源，视觉尺寸保持一致 | 允许短暂淡入，不允许永久错位 |
| 鼠标静止 | 不产生持续斥力 | 必须更新上一采样位置和速度 |
| 鼠标移动 | 半径内产生平滑、随距离衰减的斥力 | 以 DIP 计算，跨 DPI 屏视觉一致 |
| 暂停 | 冻结模拟并停止绝大多数 GPU/CPU 工作 | 托盘仍响应 |
| 恢复 | 从当前场景继续；长时间暂停不进行巨量补帧 | `dt` 必须限幅 |
| 场景采集失败 | 退化为屏幕底边承雪 | 提供一次性日志，不反复弹窗 |
| 切换虚拟桌面 | 其他桌面的窗口进入 `workspaceHidden`，不是“关闭” | 不触发关窗雪团；有界保留状态，当前桌面 Overlay 做 best-effort 校正 |

### 2.3 全屏判定

禁止通过窗口顶坐标接近 0 来判断最大化或全屏。每块显示器应独立执行：

1. 排除自身 Overlay、桌面背景、不可见、最小化和 cloaked 窗口。
2. 找到该显示器上 Z 序最前的有效应用窗口。
3. 将它的 DWM 可见边界与整块显示器物理矩形比较，而不是与工作区比较。
4. 在边缘容差和覆盖率阈值内覆盖整屏时，标记为 borderless/fullscreen。
5. 临时系统 UI、通知和任务栏不应把一个全屏应用误判成普通窗口模式。

初始建议阈值为边缘误差不超过 2 DIP、覆盖率至少 99%，最终以测试夹具和实机结果校准。

### 2.4 矩形近似与隐私边界

- 其他应用窗口一律使用公开窗口元数据和矩形边界近似。
- 不截图、不读取窗口内容、不进行逐像素透明度分析。
- 圆角、阴影、透明洞、异形窗口和复杂分层窗口允许存在少量视觉误差。
- 不记录窗口标题；进程名仅在本地“应用排除列表”需要时使用，默认日志不写入。
- 不注入其他进程，不申请管理员权限，不使用全局低级输入钩子。

---

## 3. 当前代码基线

### 3.1 当前结构

```text
snow.sln
snow/
  snow.vcxproj
  src/
    Main.cpp
    SnowEngine.cpp
    SnowEngine.h
    WindowUtils.h
  res/
    snow.rc
    Resource.h
    *.ico
```

当前程序是纯 Win32 + Direct2D：

- 一个横跨虚拟桌面的透明、置顶、鼠标穿透窗口。
- `WM_TIMER` 每 33 ms 更新并绘制，约 30 FPS。
- 每 500 ms 用 `EnumWindows` 重新扫描窗口障碍物。
- 1000 个空中粒子，带大小、速度、摆动、风和鼠标斥力。
- 粒子撞到窗口顶边后停住并在约数秒内缩小消失。
- Direct2D 使用缓存的 32×32 径向渐变位图绘制绒球雪花。
- 托盘右键菜单和非模态设置窗口可调雪量、速度、风力和鼠标交互。

### 3.2 已知缺陷与技术债

这些问题必须在继续堆叠功能前解决：

1. `Snowflake` 在初始化路径中未完整初始化 `life`、`maxSize` 等字段，存在未定义行为。
2. 动态增加雪量时，新粒子的 `speed`、`size`、`angle`、`maxSize` 未初始化。
3. `g_ptLastMouse` 只读取不更新，鼠标一旦离开 `(0,0)` 就会一直被当作移动。
4. Overlay 使用虚拟桌面原点，但粒子使用 `0..width/height`，窗口与鼠标又使用全局坐标；负 X/Y 多屏必然错位。
5. 只更新虚拟屏宽高，没有在显示拓扑变化时重建/调整 Overlay。
6. `rect.top < 10` 会把上方副屏窗口误判为最大化/光滑窗口。
7. 只识别主任务栏 `Shell_TrayWnd`，没有可靠支持副屏任务栏和自动隐藏状态。
8. 设备资源所有权混乱：旧径向画刷已经不参与实际雪花渲染，仍被创建和持有；设备丢失路径有泄漏风险。
9. `pBrush` 参数已无用途，渲染接口仍保留重构残留。
10. 运动和融化以“每帧增量”计算，帧率变化会改变物理速度。
11. 设置只在“应用”时提交，实时预览注释未启用；确定/取消/重置语义不完整。
12. 设置不持久化，程序每次启动都会自动打开设置窗口。
13. 加载了 Accelerator 资源，但消息循环不调用 `TranslateAccelerator`。
14. `GetObstacles(HWND)` 不使用传入句柄，只靠类名排除自身。
15. 没有单元测试、场景夹具、性能统计、日志、配置迁移和发布流程。

### 3.3 当前构建状态

- 2026-08-12 开始规划前，Git `master` 与 `origin/master` 同步且工作区干净；写入本文后预期出现未跟踪的 `docs/`，因此这是一条历史基线而不是实时状态声明。
- 工程四个配置均固定为 `v143`，本机仅安装 `v145 / MSVC 14.51`。
- `src;res` 附加包含目录只配置在 `Debug|x64`，其余配置不完整。
- 当前没有 CMake，也没有可复现的命令行构建入口。
- 首发不计划维护 x86，建议删除 Win32 配置，只保留 x64 Debug/Release。
- M1 要先恢复可构建状态；M2 再让根目录 CMake 成为构建真源。

### 3.4 当前实机多屏基线

查询进程按 Per-Monitor V2 获得的物理像素拓扑如下：

| 屏幕 | 角色 | 物理矩形 | 分辨率/方向 | DPI/缩放 | 工作区 |
|---|---|---|---|---|---|
| `DISPLAY1` | 主屏 | `[0,0)–[2560,1440)` | 2560×1440 横屏 | 120 DPI / 125% | `[0,0)–[2560,1380)` |
| `DISPLAY2` | 副屏 | `[2560,-185)–[3640,1735)` | 1080×1920 竖屏 | 144 DPI / 150% | `[2560,-185)–[3640,1663)` |

虚拟桌面包围盒为 `[0,-185)–[3640,1735)`，尺寸 3640×1920。副屏顶端比主屏高 185 px、底端低 295 px。两块屏幕都在底部保留 48 DIP 的任务栏空间。

这台机器现已能直接验证：

- 双屏。
- 125% + 150% 混合 DPI。
- 竖屏。
- 负 Y 坐标。
- 屏幕上下边缘不对齐。
- 两块屏幕的工作区底部都预留了 48 DIP 的任务栏区域；任务栏窗口数量仍需人工目视或 M4 工具确认。

仍需手动改变布局或借助其他设备覆盖：负 X、上下排列、三屏、不同刷新率、自动隐藏任务栏和 4K/200% 缩放。

---

## 4. 需求清单与优先级

### 4.1 P0：Windows 1.0 必须完成

| ID | 需求 | 验收摘要 |
|---|---|---|
| `F-SNOW-01` | 自然的绒球雪花、风、摆动、鼠标斥力 | 不依赖帧率，参数可调，资源循环复用 |
| `F-PILE-01` | 普通窗口顶边连续积雪 | 不是停住的一排粒子 |
| `F-PILE-02` | 多个重叠窗口的可见顶边同时积雪 | 遮挡几何夹具 100% 通过 |
| `F-PILE-03` | 全屏时在屏幕底边积雪 | 普通窗口边在该屏被抑制 |
| `F-PILE-04` | 固定/自动隐藏任务栏积雪 | 多屏任务栏分别识别 |
| `F-PILE-05` | 雪堆找平、滑落、边缘掉落 | 稳定坡面不抖动，质量有统计 |
| `F-DISP-01` | 多屏、混合 DPI、负坐标、横竖屏 | 每个非镜像逻辑目标的 Overlay 与其桌面矩形 0 px 误差 |
| `F-DISP-02` | 热插拔、旋转、主屏切换、分辨率变化 | 不重启、无黑层、无资源泄漏 |
| `F-UI-01` | 托盘、设置、暂停、继续、退出 | 不抢焦点，Explorer 重启后恢复 |
| `F-UI-02` | 设置持久化与迁移 | 损坏配置安全回退 |
| `F-CHAR-01` | 女仆人格文案 | 清楚、可关闭、可本地化 |
| `F-LIFE-01` | 锁屏、睡眠、显示器关闭、恢复 | 暂停工作，不巨量补帧 |
| `N-PERF-01` | 轻量常驻 | 满足第 11 节性能预算 |
| `N-STAB-01` | 稳定与可恢复 | 8 小时无崩溃、资源增长受控 |
| `N-PRIV-01` | 隐私友好 | 不截图、不联网、不注入、不需管理员 |
| `N-PORT-01` | 可移植核心 | 核心公共头文件不含 Windows SDK |

### 4.2 P1：Beta 后或时间允许时

- 按显示器单独启用、单独设置雪量。
- 低功耗/自动/流畅三档帧率策略。
- 全屏行为可选：屏幕底边积雪、仅飘雪、暂停；默认仍是屏幕底边积雪。
- 按应用排除列表，解决游戏、录屏或演示兼容问题。
- 可配置全局暂停热键；注册失败要明确提示并安全降级。
- 开机启动，默认关闭，由用户主动开启。
- 调试可视化：显示显示器边界、DPI、窗口矩形、Z 序、可见顶边和 Carrier ID。
- 设置导入/导出。
- Windows ARM64 构建评估。

### 4.3 明确不做

- 把 Win32 与 AppKit/SwiftUI 包装成统一 UI 框架。
- 把 Direct2D 每个调用逐一包装成“通用跨平台图形 API”。
- 使用屏幕捕获追求逐像素窗口轮廓。
- 为 Windows XP 复刻旧 API 路径。
- 私有 Windows Shell API、macOS 私有 CGS API或其他无法长期维护的方案。
- 在核心中堆叠 `_WIN32` / `__APPLE__` 条件分支。
- 在性能数据证明有必要前重写为 D3D11、GPU Compute 或多线程物理引擎。

---

## 5. 目标架构

### 5.1 总体原则

采用“纯 C++20 共享核心 + 原生平台壳”。共享的是物理、几何、配置和渲染数据，不共享操作系统窗口与绘图 API。

```mermaid
flowchart LR
    OS["Windows 系统事件与窗口元数据"] --> Scene["Windows Scene Provider"]
    Scene --> Snap["不可变 DesktopSnapshot"]
    Snap --> Carrier["Carrier Builder / 可见顶边与掩码"]
    Carrier --> Sim["SnowSimulation"]
    Config["版本化 Config"] --> Sim
    Sim --> Frame["每屏 RenderFrame"]
    Frame --> D2D["Windows Direct2D Renderer"]
    D2D --> Overlay["每显示器一个透明 Overlay"]
    Tray["托盘与设置 UI"] --> Config
```

### 5.2 目标目录

迁移应渐进完成。M1 可继续使用当前 `snow/`，M2 起逐步形成：

```text
CMakeLists.txt
CMakePresets.json
cmake/
core/
  include/yuki/
    geometry/
    scene/
    simulation/
    config/
    render/
  src/
platform/
  windows/
    display/
    overlay/
    scene/
    renderer/
    system/
apps/
  windows/
    tray/
    settings/
    resources/
tests/
  core/
  fixtures/
  windows/
tools/
  scene_probe/
  perf_harness/
docs/
  PROJECT_PLAN.md
  adr/                 # 按需建立
```

`snow/` 在新 Windows 应用达到功能等价后再删除或迁入 `legacy/`，不能在同一个提交中一边大搬家一边改物理行为。

### 5.3 模块职责

#### `yuki_core`

- 平台无关数学与几何类型。
- 固定时间步、确定性随机数。
- 空中粒子、风、鼠标作用和生命周期。
- 从窗口快照生成可见顶边区间。
- 雪堆高度场、滑坡、融化和动态雪团。
- 配置数据模型、默认值、范围和版本迁移逻辑。
- 生成与 GPU/API 无关的 `RenderFrame`。

禁止依赖：`windows.h`、`RECT`、`HWND`、COM、Direct2D、AppKit、Metal、Swift 类型。

#### Windows 平台层

- 枚举显示器、获取物理矩形、DPI、方向和工作区。
- 创建、销毁和调整每屏 Overlay。
- 枚举窗口、Z 序、DWM 边界、虚拟桌面状态和系统栏。
- 将桌面物理像素转换成显示器局部 DIP。
- Direct2D 资源、设备丢失与绘制。
- 电源、会话、Explorer、显示器和 DPI 生命周期事件。

#### Windows 应用层

- 应用启动与单实例。
- 帧调度与快照协调。
- 托盘、设置窗口、角色文案、本地化。
- 配置文件、日志、安装、升级与发布。

### 5.4 数据流，而不是过度接口化

跨平台边界优先使用纯数据结构：

```text
IPlatformSceneSource -> immutable DesktopSnapshot
SceneTracker::reconcile(previous, snapshot) -> TrackedScene / Carrier masks
SnowSimulation::update(trackedScene, config, dt)
SnowSimulation::buildRenderFrame(displayId)
IPlatformRenderer::render(RenderFrame)
```

建议的核心数据模型：

```cpp
struct DisplaySnapshot {
    DisplayId id;
    Vec2 logicalSize;              // display-local SceneUnit
    Vec2 pixelSize;
    Vec2 devicePixelsPerLogicalUnit;
    DisplayActivityState activity;
};

struct DisplayTransition {
    DisplayId source;
    DisplayId target;
    Edge sourceEdge;
    Range sourceEdgeRange;
    Edge targetEdge;
    Range targetEdgeRange;
    Transform2D sourceLocalToTargetLocal;
};

struct WindowFragmentSnapshot {
    WindowId ownerWindowId;        // 会话内稳定，含 generation
    FragmentId fragmentId;         // owner + display 的稳定片段 ID
    DisplayId displayId;
    Rect frameLocal;               // 原始窗口框架投影，可超出本屏
    Rect coverageLocal;            // 与本屏相交后的覆盖矩形
    EdgeMask originalEdgeMask;     // 哪些边是真实窗口边，不是裁屏边
    Range ownerTopRange01;         // 本片段映射到完整窗口顶边的稳定参数区间
    int zOrder;                    // 前到后
    WindowFacts facts;             // 规范化事实，不出现 cloaked 等平台术语
    OptionalHint fullscreenHint;   // 可缺失，带 confidence
};

struct SystemCarrierSnapshot {
    CarrierId id;
    DisplayId displayId;
    SystemCarrierKind kind;        // 通用 systemBar 等，不写死 Dock 实现
    Rect coverageLocal;
    vector<SupportSpan> upwardSpans;
    bool observedVisible;
    MonotonicTime observedAt;
    ObservationQuality quality;
};

struct DesktopSnapshot {
    uint64_t revision;
    MonotonicTime timestamp;
    vector<DisplaySnapshot> displays;
    vector<DisplayTransition> displayTransitions;
    vector<WindowFragmentSnapshot> windows;
    vector<SystemCarrierSnapshot> systemCarriers;
    PointerState pointer;
    ApplicationLifecycleState applicationLifecycle;
    SnapshotHealth health;
    CapabilitySet capabilities;
};

struct RenderFrame {
    DisplayId displayId;
    vector<ParticleInstance> particles;
    vector<PileRibbon> piles;
    vector<ChunkInstance> chunks;
};
```

这些是方向性契约，不要求照抄字段名；重要的是平台原生句柄和原生桌面坐标变换不越过边界，快照不可变，渲染帧不携带 D2D brush/bitmap。

补充约束：

- 核心的 `SceneUnit` 是通用逻辑单位：Windows adapter 将 DIP 映射为 SceneUnit，未来 macOS adapter 将 point 映射为 SceneUnit。核心字段名不能带 `Dip`、`dpi` 或 Windows 物理桌面含义。
- `WindowFacts` 至少独立表达 `onCurrentWorkspace`、`eligible`、`occludesSnow`、`canCarrySnow`、`participatesInFullscreenDetection` 和 `visibilityQuality`。Windows 的 `cloaked` 只用于 provider 生成这些事实，不进入核心。
- `originalEdgeMask` 与 `ownerTopRange01` 防止裁屏边界冒充真实窗口顶边，也为跨屏质量迁移提供对应关系。
- `DisplayTransition` 是平台归一化后提供给核心的有向接缝图，只描述两个逻辑显示目标真正相邻的边界区间和 local-to-local 映射；L 形错位屏可有多个局部区间，物理空隙没有 transition，镜像输出在归一化前已经合并。
- `SystemCarrierSnapshot` 只表达平台观察事实；任务栏/Dock 是否当前显露、观察时间和质量可以上报，但 motion、创建/隐藏/销毁与掉雪转换仍由 `SceneTracker` 从连续快照派生。
- `PointerState` 包含有效性、所在 `DisplayId`、局部位置和速度；无有效指针时不能沿用旧坐标。
- screen ground 由核心根据 `DisplaySnapshot.logicalSize` 生成，不由每个平台重复上报。
- `SnapshotHealth` 按 displays、windows、system carriers、workspace 等子系统区分 `healthy/stale/failed`，并带最后成功 revision 和降级原因；“确实没有窗口”不能与“采集失败”混为一谈。
- `CapabilitySet` 的每项不是简单布尔值，而要表达 `unsupported/approximate/exact`、`permissionDenied/unavailable/temporarilyStale`、最后更新时间/最大预期延迟和当前 fallback。
- `DisplayActivityState` 属于每块屏幕；全局只保留应用暂停、锁屏、睡眠等 application lifecycle。

Windows 平台层另行维护不进入核心的 `NativeDisplayRecord`，其中可包含桌面物理矩形、原生 DPI、HMONITOR 和 `desktopPxToLocalScene` 变换。

### 5.5 线程和所有权

M2–M5 明确采用单 UI/frame 线程，不引入含糊的“固定线程”：

- Win32 UI 线程拥有 HWND、托盘、设置 UI 和 Direct2D 设备资源。
- OS/WinEvent 回调把对应子系统标记为 dirty，并可在 Windows provider 内按顺序更新原生窗口 identity epoch；事件本身不直接创建/移动/销毁核心 Carrier。
- frame 线程在安全点重新采集并发布完整、不可变 `DesktopSnapshot`。
- 共享 `SceneTracker` 只根据连续快照的稳定 ID、revision 和 timestamp 计算 diff、墓碑、workspaceHidden、几何速度与 Carrier 生命周期。
- `SnowSimulation` 在同一 frame 线程按固定时间步推进，随后生成只在本帧有效的不可变 `RenderFrame`。
- 渲染器同步消费当前 `RenderFrame`，不回写模拟，因此这一阶段不需要跨线程双缓冲。
- 如果 M4 的 provisional 预算未达标，则必须在进入 M5 前执行 M4.5，把采集/构建移到工作线程；若 M4 已达标，仍可由 M8 的数据决定是否迁移。工作线程采用“最新完整快照获胜”的发布协议和双缓冲/不可变所有权，数据契约无需变化。

所有 COM 和图形资源使用 RAII（例如 `Microsoft::WRL::ComPtr`），不再手写分散的 `Release()` 所有权路径。

---

## 6. 坐标、多屏与 DPI 设计

### 6.1 坐标契约

- Windows 平台采集层使用桌面物理像素坐标，并在进入核心前完成全部变换。
- 共享核心和 `RenderFrame` 使用显示器局部 `SceneUnit`；在 Windows 上 1 SceneUnit = 1 DIP。原点在该屏左上角，X 向右、Y 向下。
- `scale = dpi / 96`。
- `localDip = (desktopPx - displayOriginPx) / scale`。
- 所有矩形使用半开区间 `[left, right) × [top, bottom)`，防止接缝处重复归属。
- 任意逻辑桌面像素在同一时刻最多属于一个 Overlay。
- 平台 API 返回的全局 `RECT`、鼠标点和任务栏矩形，必须先与显示器求交，再转换；禁止直接送进核心。

这里的“Display”是系统公开 API 返回的唯一可渲染逻辑桌面目标，不等同于一块物理面板。复制/镜像模式中共享同一逻辑桌面区域的输出只建立一个场景和一个 Overlay，不能按物理面板重复创建。

### 6.2 当前机器换算示例

- 主屏：2560×1440 px，125%，核心尺寸 2048×1152 DIP。
- 副屏：1080×1920 px，150%，核心尺寸 720×1280 DIP。
- 副屏桌面原点是 `(2560,-185)` px；其左上角进入核心后必须是 `(0,0)` DIP，而不是 `(2560,-185)`。
- 两屏任务栏分别为 60 px 和 72 px，但都应显示为 48 DIP 高。

### 6.3 每屏 Overlay

每个活动逻辑显示目标创建一个 Overlay：

- `WS_POPUP`。
- `WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE`。
- 置顶但不激活，显示时使用 no-activate 路径。
- 防御性处理命中测试，保证点击落到下方真实窗口。
- Overlay 句柄由注册表显式排除，不能再只按类名猜测。
- 每个 Overlay 只绘制本显示器的 `RenderFrame`。

需要响应：

- `WM_DISPLAYCHANGE`。
- `WM_DPICHANGED`。
- `WM_SETTINGCHANGE`。
- 主屏切换、分辨率变化、旋转、复制/扩展模式变化。
- 显示器接入/拔出。
- 睡眠、唤醒、锁屏、解锁、显示器电源变化。

拓扑变化采用“重新枚举 -> diff -> 创建/更新/销毁”的方式，不假设显示器 ID、序号或原点永久不变。

### 6.4 跨屏窗口

1. 在桌面物理像素中取得完整 DWM 边界。
2. 分别与每块显示器物理矩形求交。
3. 对每个非空交集建立 display-local `WindowFragmentSnapshot`，同时保留原始框架投影、裁剪后的覆盖矩形、真实边 mask 和完整窗口顶边参数区间 `[u0,u1]`。
4. 每个 `ownerWindow + display + topEdge` 只建立一个持久 `CarrierSurface` 和一份高度场；多个可见片段只是它每帧变化的 collision/render mask。
5. 窗口移动跨屏时，利用稳定顶边参数区间把旧、新 Carrier 的质量按区间积分重采样，避免复制质量。

混合 DPI 下不追求跨屏一条雪脊在 DIP 数值上连续，而追求物理位置无缝、视觉大小一致和质量不重复。

不能把裁剪矩形的上边误当成窗口真实顶边。例如窗口从某块屏幕上方越界时，`coverageLocal.top == 0` 只是屏幕裁剪边，不是可积雪 Carrier；候选顶边必须来自 `frameLocal.top`，且 `originalEdgeMask` 明确包含 top。

Windows adapter 根据原生桌面拓扑生成平台无关的 `DisplayTransition` 接缝图。空中粒子到达接缝时，核心只有在命中 transition 的 source range 时才映射到相邻屏；命中物理空隙或外边缘则按屏幕外粒子回收。迁移与回收都不得复制粒子。

---

## 7. Windows 窗口场景与承载面

### 7.1 场景采集

Windows 基线组合：

- `EnumWindows` 获得顶层窗口及其 Z 序。
- `DwmGetWindowAttribute(DWMWA_EXTENDED_FRAME_BOUNDS)` 获得可见框架边界。
- `DWMWA_CLOAKED`、`IsWindowVisible`、`IsIconic` 等过滤无效窗口。
- `SetWinEventHook(..., WINEVENT_OUTOFCONTEXT, ...)` 监听创建、销毁、显示、隐藏、位置、最小化和前台变化。
- 事件驱动更新之外，保留约 1 秒一次的低频全量校正，修复丢事件和 Explorer 重启。
- `IVirtualDesktopManager` 只用于公开能力范围内的当前虚拟桌面过滤，失败时 best-effort 降级。

WinEvent 主要标记 dirty 和触发提前重采集，不能直接成为创建/销毁 Carrier 的第二套权威。唯一例外是 Windows provider 必须按顺序消费原生 `destroy/create` 身份提示来递增 identity epoch：即使同一 PID 的同一 HWND 在两次完整采样之间被复用，下一份快照也必须携带新的 opaque WindowId/generation。该提示只影响 provider 的 ID 分配；完整快照和 `SceneTracker` diff 仍是核心唯一状态来源。

过滤策略必须基于句柄、样式、可见性和类别，不依赖窗口标题文本。自己的 Overlay 必须精确排除；正常设置窗口是否承雪可作为产品设置，不能误排除整个进程。每个窗口片段需要独立判断三个角色：

- `canCarrySnow`：自身真实顶边能否承雪。
- `occludesSnow`：是否遮挡更后层窗口的雪堆。
- `participatesInFullscreenDetection`：是否可把该屏带入全屏模式。

菜单、通知、tooltip、工具窗和透明 layered window 不能默认同时承担三种角色。初始策略：常规不透明应用窗通常三者均为 true；短生命周期系统弹层通常只 `occludesSnow`；明确 alpha=0 的窗口三者均 false；无法获知逐像素透明度的 layered window 标为 approximate，并采用版本测试过的保守策略。调试工具必须输出最终分类理由。

### 7.2 会话内稳定 ID

系统可能复用 HWND，因此核心不能直接用裸 HWND 作为永久身份：

```text
platformWindowKey = nativeHandle + processId
WindowId          = 平台层分配的会话内 opaqueId + generation
CarrierId         = ownerId + displayId + edgeRole
```

- 首次发现窗口时分配单调递增 generation。
- `platformWindowKey` 只存在于 Windows provider 的映射表，核心只看到不透明 `WindowId`。
- 销毁后让 ID 进入短暂墓碑状态，再回收关联雪堆。
- 同一个 HWND 被新窗口复用时必须得到新 generation。
- 系统栏 Carrier 按显示器使用稳定系统 ID；screen ground 由核心按 DisplayId 生成。

`CarrierId` 不包含可见区间序号。一个窗口顶边即使被切成三个可见片段，也仍共享一个持久 Carrier 和一份完整高度场；否则遮挡稍有变化就会让雪堆身份重建或产生键冲突。

### 7.3 可见顶边算法

对每块显示器分别执行：

1. 将有效窗口按 Z 序从前到后排列，并保留 carry/occlude/fullscreen 三种独立角色。
2. 只有 `originalEdgeMask` 含 top 且真实顶边落在本屏时，才为当前 Carrier 生成完整候选区间 `[left, right)`。
3. 对所有更高层窗口，判断其矩形是否覆盖当前顶边所在的 Y。
4. 从候选区间中减去这些高层窗口的 X 覆盖区间。
5. 对剩余区间计算上方净空：记录同一 X 上最近的高层窗口底边，得到雪堆可见高度上限。
6. 合并极小间隙，丢弃小于最小长度的碎片。
7. 将剩余多个区间连同可见高度/遮挡信息写入该持久 Carrier 的本帧 visibility mask；它们不是新的 Surface 实体。
8. 加入当前可见的系统栏 Carrier；核心生成 screen ground，并按第 2.1 节选定的模式组合。

区间算法必须是 `yuki_core` 的纯数据代码，并有单元测试；Windows 层只提供可信矩形和 Z 序。

仅判断“承载面基线是否可见”还不够。低层窗口的顶边可能露在高层窗口下方，但增长后的雪堆会向上伸入高层窗口矩形。由于 Yuki 的 Overlay 永远在最前方，如果不额外裁剪，就会把后层雪堆错误地画到前层窗口上。Carrier 的 visibility mask / `PileRibbon` 因此必须携带分段的 `visibleHeightLimit`（或等价二维前景矩形 clip 数据）；超出净空的雪堆质量可以继续存在，但对应部分不得渲染。

### 7.4 场景抖动控制

窗口 Snap、任务视图、快速拖动和桌面切换可能在短时间产生大量几何事件：

- 事件合并窗口建议 8–16 ms。
- 位置连续变化时提高场景更新频率，停止后立即做一次最终校正。
- Mission/Task View 类动画期间可短暂冻结积雪碰撞 100–300 ms，但空中雪仍可绘制。
- 快照带 revision；旧 revision 的异步结果不得覆盖新状态。
- 窗口离开当前虚拟桌面时进入 `workspaceHidden`，不等同于关闭，不能触发雪团释放；按桌面/窗口数量上限保留并低频融化。
- Overlay 在桌面切换后使用公开 `IVirtualDesktopManager` 能力和当前前台窗口桌面 ID 做 best-effort 迁移/重建；精度和失败降级写入 `CapabilitySet`。公开 API 无法保证的场景允许短暂 ground-only，不使用私有 Virtual Desktop API。

### 7.5 任务栏

受支持的主路径是 `SHAppBarMessage`、每屏 `rcMonitor/rcWork` 和公开窗口几何；Shell 窗口类名只作为经过版本测试的启发式补充，不能成为唯一依据。需要同时考虑：

- 主任务栏候选类名 `Shell_TrayWnd`。
- 副屏任务栏候选类名 `Shell_SecondaryTrayWnd`。
- `SHAppBarMessage` 可获得的 AppBar/自动隐藏信息。
- 每屏 `rcMonitor` 与 `rcWork` 差异。
- 任务栏窗口实际可见矩形与位置事件。
- `TaskbarCreated` 广播，用于 Explorer 重启后恢复托盘和场景。

自动隐藏判定不能只看系统设置或 `WS_VISIBLE`。Windows 层按 dock edge 从 SIMPLE `localRegionRect` 取得标称厚度，从 `effectiveCarrierRect` 与所属 monitor 的交集取得屏内可见厚度；仅 exact DisplayId、全跨度贴边且可见厚度与标称厚度相差不超过 2 物理 px 时才算 exposed。1–2 px 唤醒条、部分动画、未知 Region/Z 序或无法精确匹配 AppBar owner 时均为 false。证据成立/撤销后 250 ms 内发布新 Carrier，稳定后接触线误差 ≤ 1 px；失败时退化到 screen ground。

---

## 8. 雪花与雪堆模拟

### 8.1 帧调度

- 使用单调高精度时钟。
- 模拟固定步长初始为 1/60 秒。
- 单帧最多补 4 个模拟步，超过部分丢弃，避免唤醒后“追赶几小时”。
- 默认渲染模式为 Auto：普通常驻阶段 30 FPS，鼠标/窗口活跃时可短暂升到 60 FPS。
- 可选固定 30 FPS 和固定 60 FPS；性能门槛用强制 60 FPS 测试，确保足够余量。
- 暂停、锁屏或屏幕关闭时停止帧循环，只保留必要消息响应。

### 8.2 空中粒子

每个粒子至少包含：

- 显示器 ID 与局部位置。
- 速度向量，而不是只有纵向标量。
- 半径、透明度、视觉变体。
- 摆动相位与随机种子。
- 生命周期/池状态。

`flakeCount` 明确表示所有活动逻辑显示目标的**全局总数**，不是每屏数量。默认 1000、硬上限 5000。各屏目标数按 `logicalWidth × logicalHeight` 的面积权重用最大余数法分配，总和必须精确等于全局配置；拓扑变化时在约 0.5 秒内平滑迁移/回收到新配额，不能先给每屏补满再回收。复制/镜像输出共享同一逻辑目标，不重复分配。

#### 8.2.1 雪花视觉尺寸与密度配置（新增产品需求）

该需求由项目所有者于 2026-08-18 在混合分辨率/DPI 实机验收中提出，计划随 M7 设置系统实施，**不属于 M3.2.1 范围，也不阻止当前 checkpoint**：

- 增加全局 `flakeSizeScale`，建议用户范围 `0.50–2.00`，默认 `1.00`。基础半径继续使用 SceneUnit（Windows 为 DIP），设备像素半径仍由 `radiusScene × devicePixelsPerLogicalUnit` 得到，不直接按原始分辨率放大或缩小。
- 将“雪花大小”与“雪花密度”拆成两个配置。`flakeCount` 继续是核心接收的全局总数；可选的“按逻辑面积保持密度”模式由共享配置/应用协调层换算并 clamp 成该全局总数，不改变 M3 的精确全局配额契约。
- 可在高级设置中提供可选的每屏视觉修正，建议范围 `0.75–1.25`、默认 `1.00`。持久化键必须留在平台配置边界，不把 Windows 设备标识泄漏进共享核心。
- 若一个粒子跨屏后目标屏修正倍率不同，尺寸变化必须有界且确定，不能复制粒子、改变全局数量或产生明显单帧跳变。
- 实施时必须分别测试固定总数/面积密度、`100%/125%/150%/200%` DPI、复制/扩展、跨屏和固定 seed 回放；尺寸调整不能破坏 Carrier 接触、无 NaN/Inf 和资源预算。

更新规则：

- 重力、风和鼠标力都乘以 `dt`。
- 风表现为目标横向速度叠加低频阵风，不是每帧硬加固定像素。
- 鼠标力使用当前位置、速度、半径和衰减；鼠标静止时快速降为 0。
- 大雪花略快、摆动略慢，保持景深感。
- 使用上一位置到新位置的线段做连续碰撞，避免高速雪花穿过细承载面。
- 粒子命中运动段上最早的有效雪面后，把质量存入高度场并立刻回收到空中粒子池。
- 粒子穿过显示器接缝时按第 6.4 节迁移；不能在两屏各生成一份，也不能把相邻屏接缝当作普通环绕边界。
- 碰撞候选必须应用与渲染相同的 Carrier visibility span 和 `visibleHeightLimit`；原始 pile 顶部隐藏在前层窗口后时，不得截获粒子。
- 对上一位置到新位置计算单向、向下穿越的 time-of-impact（TOI），选择运动段上最早的有效碰撞，而不是只按容器顺序或未经裁剪的“最高 pile”判断。

### 8.3 一维雪堆高度场

每个持久 Carrier 维护一维格点：

- 默认格宽 4 SceneUnit（Windows 中为 4 DIP）。
- 高质量 2 SceneUnit，低质量 8 SceneUnit。
- 唯一守恒量是格点中的抽象质量 `mass`，不能把高度本身当作质量存储。
- 显示高度由 `height = mass / (cellWidth × density)` 推导；`density` 是统一调参常量。
- 粒子沉积质量初始与其视觉面积（例如半径平方）成比例，而不是每片固定增加同一高度。
- 格点另存最近沉积时间和必要的稳定状态。
- 落点用小范围核分布到邻近格，避免形成针状尖峰。
- 雪堆碰撞高度是 `surfaceY - pileHeight[x]`，后续雪应落在已有雪堆顶部。
- 对不可见区应用可见掩码：不接收、不绘制；状态在有界缓存中保留并缓慢融化。
- 对“基线可见但雪堆上部被前层窗口挡住”的位置应用可见高度上限；隐藏质量不穿透绘制。
- 2/4/8 SceneUnit 质量档切换、窗口 resize 和跨屏迁移均按区间积分重采样，先守恒总 mass，再重新推导 height；允许误差见第 12 节。

### 8.4 滑坡与找平

每个固定步执行有限轮松弛：

1. 比较相邻格高度差。
2. 高度差超过休止角阈值时，从高格向低格转移有限质量。
3. 左右扫描方向交替，避免总向一侧偏置。
4. 小于黏结阈值的差异保留，让雪堆比沙子更柔软、更成团。
5. 每帧限制迭代次数，宁可下一帧继续，也不能出现长帧。
6. 达到窗口边缘的溢出质量转为少量动态雪团。

目标不是科学级雪物理，而是低成本地表现“堆高、变圆、局部塌落、边缘掉下”。

### 8.5 动态雪团

- 使用独立固定容量池，建议上限 256。
- 一次大规模窗口关闭最多生成可配置数量的雪团，其余质量直接回收并记账。
- 雪团受重力、风和简单旋转影响，能再次落到承载面并沉积。
- 不做雪团之间碰撞。
- 超出屏幕或寿命结束后回收。

### 8.6 融化与资源回收

- 空中粒子、动态雪团全部对象池化，稳定运行期间不做逐帧堆分配。
- 雪堆在停止沉积一段时间后缓慢融化；默认观感应以分钟而不是 6 秒为尺度。
- 可将初始调参设为：30 秒后开始融化，孤立的中等厚度雪堆约 90–180 秒消失；最终以视觉测试调整。
- 每 Carrier 有最大厚度，每显示器和全局都有总质量上限。
- 达到资源上限时依次采用：合并雪团、降低远后层 Carrier 分辨率、加速隐藏雪堆融化、回收最旧不可见 Carrier。
- 所有显式损耗必须分类统计为 melt、spill-recycle、surface-destroy 或 budget-eviction，便于质量守恒测试。

### 8.7 Carrier 生命周期

| 事件 | 雪堆处理 |
|---|---|
| Carrier 小幅移动 | 整体跟随 |
| Carrier 快速移动 | 跟随稳定质量，甩落松散/边缘质量 |
| Carrier 变宽 | 保留原区间，新区间为空 |
| Carrier 变窄 | 保留重叠区，被裁质量掉落/回收 |
| Carrier 部分被遮挡 | 遮挡区隐藏且不沉积，状态短期保留 |
| Carrier 完全被遮挡 | 进入有界休眠状态，低频融化 |
| Carrier 再次显露 | 恢复仍存在的雪堆，不瞬移到其他窗口 |
| 窗口移到其他虚拟桌面 | 标为 `workspaceHidden` 并有界保留，不当作关闭 |
| 窗口最小化/关闭 | 生成有上限的掉落雪团，剩余回收 |
| 跨屏 | 旧、新显示器片段间重采样，记录误差 |
| 显示器移除 | 立即停止绘制，2 秒内释放全部关联状态 |
| 任务栏隐藏 | 任务栏雪堆掉落/融化，screen ground 接管 |

---

## 9. 渲染策略

### 9.1 首选路线

先继续使用 Direct2D，重构资源所有权并测量性能。只有 M8 证明 D2D 无法满足预算时，才升级为 D3D11 实例化或 DirectComposition；不能在没有数据时提前重写。

渲染器职责：

- 每屏拥有独立目标和设备相关缓存。
- 正确处理 premultiplied alpha、DPI、resize 和设备丢失。
- 批量绘制雪花实例，避免逐粒创建 brush/geometry。
- 根据 `PileRibbon` 构建连续柔软的雪脊轮廓。
- 裁剪到当前 Carrier visibility mask、分段高度上限和显示器边界。
- 只消费 `RenderFrame`，不负责碰撞或修改模拟。

### 9.2 视觉设计

空中雪花：

- 使用 3–5 个程序化生成的柔边绒球母版，缓存为小位图图集。
- 中心较实、边缘柔软，允许轻微不规则，不使用清晰六角雪花纹理。
- 大小、透明度和轻微色温有随机变化，但整体保持白色/冷白色。
- 禁止大面积昂贵实时模糊；柔边在母版中预生成。

雪堆：

- 高度场上边缘经过有限平滑，保留小幅自然起伏。
- 使用主体白色、轻微顶部高光和底部冷灰阴影体现厚度。
- 不让雪脊轮廓超出可见窗口片段。
- DPI 改变后视觉厚度以 DIP 保持一致。

### 9.3 设备恢复

- 设备相关资源集中在 renderer，由 RAII 管理。
- `D2DERR_RECREATE_TARGET` 时完整丢弃目标相关资源，下一帧重建。
- 显示器 resize/DPI 变化只重建受影响屏幕资源。
- 恢复失败采用指数退避，并显示一次清晰错误；不能每帧弹窗。
- 模拟状态不依赖 D2D 资源，重建设备不应清空积雪。

---

## 10. 设置、托盘与角色文案

### 10.1 配置模型

配置保存在 `%LOCALAPPDATA%\Yuki\settings.json`，至少包含：

```json
{
  "schemaVersion": 1,
  "snow": {
    "flakeCount": 1000,
    "fallSpeed": 1.0,
    "wind": 0.0,
    "mouseInteraction": false
  },
  "accumulation": {
    "enabled": true,
    "quality": "auto",
    "maxHeight": 36,
    "meltRate": 1.0
  },
  "display": {
    "frameRate": "auto",
    "fullscreenBehavior": "screen-ground"
  },
  "persona": {
    "enabled": true,
    "tone": "standard"
  }
}
```

字段和值是初始建议，正式实现时可拆分，但必须满足：

- 有 `schemaVersion`。
- 每个值有默认值、合法范围和迁移逻辑。
- 写入使用临时文件 + 原子替换，防止断电损坏。
- 损坏配置备份后回到默认值，并只提示一次。
- 未知的新字段尽量保留或安全忽略，避免降级版本破坏配置。
- 设置修改先进入预览副本；“确定”保存并关闭，“应用”保存、不关闭并把当前值更新为新的 committed baseline；“取消”只撤销最后一次“应用”之后尚未提交的预览；“恢复默认”先预览，确认/应用后才持久化。
- 配置模型使用通用逻辑单位字段；Windows UI 可以把它标注为 DIP，未来 macOS UI 标注为 point/逻辑单位。

建议初始 UI 范围：

| 参数 | 默认 | 范围/选项 |
|---|---:|---|
| 雪花数量（全局） | 1000 | 0–5000，按活动屏逻辑面积分配 |
| 下落速度 | 1.0× | 0.1×–3.0× |
| 风力 | 0.0 | -2.0–2.0 |
| 鼠标交互 | 关闭 | 开/关 |
| 积雪 | 开启 | 开/关 |
| 最大厚度 | 36 DIP | 8–96 DIP |
| 融化速度 | 1.0× | 0（不融化）–3.0× |
| 质量 | 自动 | 低/自动/高 |
| 帧率 | 自动 | 30/自动/60 |
| 全屏行为 | 屏幕底边积雪 | 屏幕底边/仅飘雪/暂停 |
| 人设 | 标准 | 关闭/轻度/标准 |

### 10.2 托盘

最低菜单：

- 暂停/继续。
- 打开设置。
- 恢复默认。
- 关于/版本信息。
- 退出。

要求：

- 单击或双击行为固定且文档化。
- Explorer 重启后通过 `TaskbarCreated` 恢复图标。
- 退出必须销毁所有 Overlay、事件 hook、计时器和设备资源。
- 设置窗口是普通可访问窗口，不因 Overlay 置顶而无法点击。
- 程序启动不再每次自动弹设置；首次运行可显示一次欢迎页/提示。

### 10.3 单实例与暂停

- 使用有作用域的命名互斥量保证单实例。
- 第二次启动向现有实例发送“打开设置”请求后退出。
- 暂停时停止模拟、渲染和高频窗口扫描，只保留托盘、显示器和恢复所需事件。
- 可选全局热键必须允许关闭，不能用低级键盘 hook。

### 10.4 “毒舌傲娇女仆”文案规范

角色感通过独立字符串表实现，业务代码只引用消息键，例如：

```text
tray.pause
settings.applied
config.recovered
renderer.recovery_failed
display.reconfigured
```

写作规则：

1. 先给事实和可执行动作，再加一句角色化吐槽。
2. 严重错误、数据损坏、权限和安全问题必须清楚直白，不能只说梗。
3. 毒舌针对操作情境，不攻击用户身份、能力、外貌或现实处境。
4. 不使用辱骂、歧视、性暗示、威胁或让用户羞耻的表达。
5. 同类提示做频率限制，不能持续打扰。
6. 提供“关闭人设/安静模式”，关闭后使用中性文本。
7. 所有文案可本地化，不在物理、渲染或平台代码里硬编码。

示例：

- 应用成功：`参数已经替你调好了。哼，可别再说本女仆什么都没做。`
- 配置恢复：`配置文件已损坏，已恢复默认设置。幸好我有检查，不然还得看你发愁。`
- 设备恢复失败：`渲染设备恢复失败，请重启 Yuki。错误码：{code}。这次真不是我偷懒。`
- 暂停：`先歇一会儿。才不是担心你的电脑累着了。`

---

## 11. 性能、资源与可靠性预算

### 11.1 固定资源上限

初始建议：

- 空中粒子：默认 1000，上限 5000。
- 动态雪团：上限 256。
- 跟踪窗口：上限 512；超过时按可见性和 Z 序优先。
- 高度场总格点：默认全局上限 262,144；超过时降低后层/隐藏 Carrier 分辨率。
- 每帧滑坡松弛次数：固定上限，不允许按“直到稳定”为止无限循环。
- 每次窗口销毁生成的动态雪团：固定上限，剩余质量直接回收。
- 日志滚动：总量有上限，默认不记录窗口标题和用户内容。

这些上限可在性能测试后调整，但任何容器都必须有明确的增长边界。

### 11.2 当前机器强制 60 FPS 验收

参考机器：Ryzen 5 5600、32 GB、RX 9070 XT；主屏 2560×1440@125%，副屏 1080×1920@150%。Release x64：

统一测量协议：

- 使用 `perf_harness` 固定场景；1000 表示全局粒子总数，按两屏逻辑面积分配。
- 默认基准至少包含 20 个窗口 Carrier、65,536 个已分配高度格、持续沉积，以及每 30 秒执行一次 10 秒的脚本化鼠标移动和窗口移动。
- 预热 60 秒，连续采样 10 分钟，独立运行 3 次；报告每次数据、中位数和最差值，三次都要通过硬门槛。
- “更新 + 渲染”指一个 frame coordinator tick 中推进所有活动显示器、构建所有 RenderFrame 并完成各 Overlay `EndDraw` 的 wall-clock；present/vsync 等待单独记录。另报 simulation tick、scene build、每屏 render submit 和最慢屏。
- CPU 使用率采用进程 `% Processor Time / 逻辑处理器数` 的整机归一化口径。
- GPU 同时记录本进程 GPU engine（至少 3D/Copy）和同场景下 DWM 相对干净桌面的增量；报告工具与 engine，不能混用整卡总占用冒充进程占用。
- 工作集与 Private Bytes 用 `GetProcessMemoryInfo`/等价 ETW 口径；显存用可复现的 DXGI/ETW 工具。测试报告必须写明工具版本和采样频率。

- 默认 1000 片雪，更新 + 渲染 p95 ≤ 8 ms，p99 ≤ 16.7 ms。
- frame-coordinator work tick 超过 33.3 ms 的比例 < 0.1%；ETW/呈现时间线中实际 present 间隔超过 33.3 ms 的比例另报，目标 < 0.5%。
- 平均 CPU ≤ 3%，CPU p95 ≤ 6%。
- 本进程 3D engine 平均占用 ≤ 5%，其他由 Yuki 引起的进程 GPU engine 也分别报告；同采样协议下 DWM 3D engine 相对干净桌面的平均增量 ≤ 3 个百分点。
- 工作集 ≤ 150 MB，额外显存预算 ≤ 128 MB。
- 5000 片压力场景至少维持 50 FPS，平均 CPU ≤ 8%。
- 暂停、锁屏或显示器关闭时平均 CPU ≤ 0.2%，不得继续高频绘制。

当前机器很强，这些数据不能代替低端机测试。

### 11.3 低端参考机目标

另备一台约 4 核 CPU、8–16 GB、集成显卡的机器，至少一块 1080p 屏：

- 默认设置和 Auto 帧率下稳定达到 30 FPS。
- 平均 CPU 目标 ≤ 5%。
- 工作集目标 ≤ 150 MB。
- 设置和托盘操作响应时间 < 200 ms。
- 不因积雪存在的窗口数量增长而持续恶化。

若 Direct2D 未达到目标，先用性能采样证明瓶颈，再决定是批处理优化、降低高度场更新频率，还是迁移 D3D11。

### 11.4 长时间运行

- 8 小时 soak test：0 崩溃、0 卡死。
- 预热 10 分钟后记录基线；到第 8 小时工作集增长 ≤ 10 MB，增长斜率 < 1 MB/小时。
- USER/GDI 使用 `GetGuiResources`，进程总句柄使用 `GetProcessHandleCount`；COM/D2D/bitmap/target 由应用内部创建-销毁计数器记录，因为系统没有统一“COM 句柄数”。
- 20 次真实热插拔 + 100 次软件拓扑切换：0 黑层、0 永久丢失 Overlay。
- 全部 120 次变化完成并稳定 60 秒后，相对预热基线的 USER/GDI 句柄净增长不超过 5 个；总句柄和内部资源计数不得持续单向增长。
- 设备丢失后无需重启应用即可恢复。

---

## 12. 测试策略与验收矩阵

### 12.1 核心单元测试

必须覆盖：

- 坐标变换：物理像素、DIP、负坐标、不同 scale。
- DisplayTransition 接缝图：L 形错位、局部相邻区间、物理空隙、负坐标、镜像合并与拓扑变更。
- 半开矩形的交集、裁剪、合并和边界归属。
- 区间减法、多遮挡、完全遮挡、极小间隙。
- 全屏判定与最大化窗口区别。
- 固定种子下粒子回放确定性。
- 鼠标静止/移动的力和 `dt` 无关性。
- 连续碰撞，防止高速穿透。
- 后层 pile 高于前景净空时，隐藏顶部不参与碰撞；TOI 选择运动段最早的有效单向碰撞。
- Carrier 创建、移动、缩放、遮挡、workspaceHidden、销毁和 ID generation。
- 高度场沉积、最大厚度、融化、滑坡和边缘溢出。
- 2/4/8 SceneUnit 格宽及跨屏重采样按区间积分守恒质量。
- 无显式损耗时质量守恒误差 < 0.1%。
- SnapshotHealth 能区分合法空场景、局部 stale 和采集失败，并选择正确 fallback。
- 配置范围、损坏回退和跨 schema 迁移。

### 12.2 性质测试/模糊测试

- 可见区间始终有序、互不重叠、位于父边界内。
- 高度、质量、透明度和粒子半径永不为 NaN、Inf 或负数。
- 任意窗口事件序列后不存在指向已销毁 Carrier 的活动引用。
- 同一显示器接缝点不会被两个 Overlay 同时拥有。
- 任何输入规模达到上限后都退化而不是崩溃或继续分配。

### 12.3 场景夹具

使用 JSON/代码夹具描述显示器和窗口快照，保存预期可见顶边：

- 单窗口。
- 两窗口部分重叠。
- 三窗口交错重叠。
- 完全覆盖。
- 窗口越过屏幕边缘。
- 窗口真实顶边在屏外、只有裁剪矩形上边位于屏幕边缘的场景，不能生成假 Carrier。
- 一个窗口跨 125% 与 150% 两块屏幕。
- 低层窗口顶边可见、但其高雪堆上部会伸入高层窗口的遮挡裁剪场景。
- 后层雪堆实际高度超过 `visibleHeightLimit` 时，隐藏 pile 既不绘制也不截获粒子。
- 最大化窗口与真正全屏窗口。
- 固定任务栏、隐藏任务栏、弹出任务栏。
- 负 X、负 Y、上下排列和竖屏。

几何夹具预期结果要求 100% 通过；静态接触线容差不超过 1 物理 px。

### 12.4 Windows 集成测试工具

建立 `scene_probe` 或测试宿主：

- 创建多个可控位置、大小、样式和 Z 序的测试窗口。
- 输出显示器快照、窗口片段、Carrier、visibility mask、分类理由和 SnapshotHealth。
- 可选调试 Overlay 显示原始矩形、可见区间、DPI 和 ID。
- 支持脚本化移动、缩放、最小化、关闭和全屏。
- 不依赖肉眼判断所有几何结果。

### 12.5 实机矩阵

| 维度 | 必测场景 | 执行环境/证据 |
|---|---|---|
| OS | 当前 Windows 11；若 M0 确认正式支持则加入 Windows 10 22H2 | 实机/干净 VM；不能只用几何夹具 |
| 拓扑 | 单屏；当前右上错位双屏；副屏移到左侧形成负 X；上下排列；主屏切换；复制/扩展；三屏 | 当前机器覆盖前六项；三屏需额外硬件；全部另有合成夹具 |
| 分辨率 | 1080p、1440p、4K | 当前机器覆盖前两项；4K/200% 需额外硬件 |
| 方向 | 横屏、竖屏、运行中旋转 | 当前机器实测 + 合成夹具 |
| DPI | 100%、125%、150%、175%、200%；至少两组混合 DPI | 当前机器覆盖 125%+150%；其他用额外硬件/系统重配 + 夹具 |
| 刷新率 | 同刷新率、混合刷新率 | 当前两屏均为 60 Hz；混合刷新率需额外硬件 |
| 窗口 | 单窗、重叠、跨屏、部分越界、最大化、无边框全屏、最小化/恢复、快速拖动/缩放 | 当前机器 + scene_probe + 几何夹具 |
| 特殊窗口 | UWP/WinUI、工具窗、透明/分层窗、弹出菜单、通知、任务视图 | 当前机器人工/集成测试，保留分类日志 |
| 任务栏 | 每屏显示、仅主屏、自动隐藏的隐藏/弹出、尺寸变化、Explorer 重启 | 当前机器人工确认 + scene_probe；自动隐藏需逐项录证 |
| 虚拟桌面 | 切换桌面、窗口移入/移出当前桌面、任务视图动画 | 当前机器人工/集成测试；能力不足记入 CapabilitySet |
| 生命周期 | 锁屏、解锁、睡眠、唤醒、显示器关闭、RDP 连接/断开 | 当前机器；RDP 可另用测试客户端 |
| 热插拔 | 接入、拔出、切换主屏、改变分辨率/方向；20 次真实 + 100 次软件切换 | 当前机器实测并保留资源计数日志 |
| 压力 | 5000 全局雪花、100 个可见窗口、262,144 格、持续拖窗、8 小时驻留 | 当前机器；另需 4 核/核显低端参考机 |

### 12.6 可量化几何验收

- 每个非镜像逻辑显示目标的 Overlay 与其桌面物理矩形误差 0 px；镜像输出不重复创建 Overlay。
- 静止窗口和任务栏接触线误差 ≤ 1 物理 px。
- 拖动期间误差 ≤ 8 px，停止后 100 ms 内收敛到 1 px。
- `desktopPx -> local SceneUnit -> desktopPx` 往返误差 ≤ 1 物理 px。
- 跨屏可见顶边不重复，断裂不超过 1 px。
- 自动隐藏任务栏完整展开证据成立/撤销后 250 ms 内更新 Carrier，稳定后接触线误差 ≤ 1 px；唤醒条和动画中间态不得发布 fullscreen System Carrier。
- 收到显示变化后 500 ms 内完成拓扑重建。
- 新屏 1 秒内开始绘制；拔屏资源 2 秒内释放。
- Overlay 永不抢焦点，点击全部传给下方窗口。

### 12.7 发布测试

- 干净 Windows 机器安装、启动、暂停、设置、升级、卸载闭环。
- 无 Visual Studio、Windows SDK 或手工 DLL 安装要求。
- Debug/Release 核心行为一致。
- Release 产物签名，版本可追溯到 Git 提交。
- 配置从上一个 Beta schema 升级成功。
- 用户拒绝开机启动/热键等可选能力时功能正常。
- P0/P1 缺陷分级明确，Windows 1.0 前关闭全部 P0/P1 发布阻断问题。

---

## 13. 构建、质量门与发布

### 13.1 构建目标

M2 后根目录 CMake 是真源：

```text
yuki_core          # 纯 C++20 静态库
yuki_windows       # WIN32 GUI 可执行程序
yuki_core_tests    # 平台无关测试
yuki_windows_tests # Windows 集成测试（可选分组）
scene_probe        # 开发工具，不进入正式安装包
perf_harness       # 固定负载与性能采样工具，不进入正式安装包
```

建议：

- C++20。
- x64 Debug/Release。
- MSVC `/W4 /permissive- /utf-8`；核心新代码逐步做到 warning-as-error。
- CMake Presets 提供 configure/build/test 的固定入口。
- 不在 CMake 中硬编码 `v145`，让当前 Visual Studio 选择可用工具集。
- 保留 Visual Studio 作为 Windows IDE；不需要维护手写 `.vcxproj` 与 CMake 两套真源。
- `yuki_core` 除 MSVC 外至少增加一组 clang-cl/LLVM 构建；禁止依赖 `wchar_t` 文件格式、Windows 路径分隔、当前区域设置和非标准 MSVC 扩展。
- Windows 应用默认使用 `/MD`；MSIX 声明/捆绑对应 VCLibs 依赖，传统安装器静默安装匹配的 VC Redistributable。用户不得手工复制 Runtime DLL。若后续改 `/MT`，需单独 ADR 说明更新与体积取舍。

当前本机工具事实：VS Community 2026 18.8、MSVC 14.51/`v145`、Windows SDK 10.0.26100、VS 内置 CMake 4.3.1 和 Ninja 1.13.2；普通 PowerShell 的 PATH 没有 `msbuild/cmake/ninja`。因此固定两阶段入口：

M1 在 VS IDE、x64 Native Tools 命令行或以下完整路径构建：

```powershell
& 'C:\Program Files\Microsoft Visual Studio\18\Community\MSBuild\Current\Bin\amd64\MSBuild.exe' .\snow.sln /m /p:Configuration=Debug /p:Platform=x64
& 'C:\Program Files\Microsoft Visual Studio\18\Community\MSBuild\Current\Bin\amd64\MSBuild.exe' .\snow.sln /m /p:Configuration=Release /p:Platform=x64
```

M2 创建同名 configure/build/test presets：`windows-msvc-debug`、`windows-msvc-release`。完成后的公共入口必须是：

```powershell
cmake --preset windows-msvc-debug
cmake --build --preset windows-msvc-debug
ctest --preset windows-msvc-debug

cmake --preset windows-msvc-release
cmake --build --preset windows-msvc-release
ctest --preset windows-msvc-release
```

普通 PowerShell 中 `cmake` 和 `ctest` 都不在 PATH，可使用任务专用变量执行同一组命令：

```powershell
$YukiCMake = 'C:\Program Files\Microsoft Visual Studio\18\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe'
$YukiCTest = 'C:\Program Files\Microsoft Visual Studio\18\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\ctest.exe'

& $YukiCMake --preset windows-msvc-debug
& $YukiCMake --build --preset windows-msvc-debug
& $YukiCTest --preset windows-msvc-debug
```

preset 应选择已安装的 Visual Studio generator，不要求 Ninja 出现在全局 PATH；Release 使用相同命令并把 preset 替换为 `windows-msvc-release`。

最低绿色门槛：干净检出后，无需手工修改 VS 属性即可配置；x64 Debug/Release 均构建成功；核心测试全部通过。

### 13.2 每个里程碑的完成定义

一个里程碑只有同时满足以下条件才算完成：

- 目标代码已实现，不留下会破坏主路径的 TODO 占位。
- 新行为有自动测试或明确的手工验收记录。
- Debug/Release 构建通过。
- 没有新增编译警告、句柄泄漏和无界容器。
- 失败和降级路径已验证。
- 文档/ADR 与实际实现一致。
- 性能敏感改动附前后数据，而不是主观判断。
- 变更范围没有偷偷跨入后续里程碑的大重写。

### 13.3 发布方式

M7/M8 期间完成 MSIX 与传统安装器评估，并在**首个外部 Beta 前**准备代码签名身份与证书：

- 必须支持干净安装、覆盖升级、卸载和残留检查。
- 所有外部 Beta 和正式产物都需要代码签名，避免在 Beta 阶段积累错误的 SmartScreen/升级身份。
- 开机启动默认关闭。
- 版本号写入二进制和关于页，并关联 Git 提交。
- 发布包包含 README、系统要求、隐私说明、已知限制和反馈模板。
- 1.0 默认无联网遥测；崩溃日志保存在本地，由用户主动提交。

---

## 14. 实施里程碑

### 依赖关系

```text
M0 规划与行为基线（本文）
 └─ M1 当前 MVP 稳定化
     └─ M2 抽取 yuki_core + CMake + 测试
         └─ M3 每屏 Overlay + 多屏/DPI
             └─ M4 窗口场景 + 可见顶边 + 任务栏
                 └─ M4.5（仅当 M4 同步预算未达标）
                     └─ M5 连续积雪 MVP
                     ├─ M6 滑落/滚动/动态雪团 ─┐
                     └─ M7 Windows 产品外壳 ───┤
                                                └─ M8 性能与可靠性
                                                     └─ M9 Windows Beta / 1.0

M2 后、具备 Mac 时可做非阻塞 Mac-0 技术验证
Windows 1.0 + Mac-0 通过后启动 M10 macOS 正式移植
```

### M0：规划与行为基线

状态：本文已完成主体；实施会话可开始 M1。

剩余任务：

- [ ] 确认 Windows 10 22H2 是正式支持还是 best-effort。
- [ ] 确认首发是否仅 x64。
- [ ] 录制当前版本的视觉基线和已知错误。
- [ ] 创建首批 ADR：坐标、每屏 Overlay、高度场、快照边界、隐私边界。

退出标准：本文中的目标行为足以让 M1–M6 不因产品歧义停工；未确认项不得影响 x64 Windows 11 主线。

### M1：稳定当前 Windows MVP

目标：先获得可信、可构建、无未定义行为的基线，不增加新积雪系统。

状态：已于 2026-08-12 封板；实现和验证细节见 `M1_HANDOFF.md`。

- [x] 将临时 `.vcxproj` 重定向到本机 `v145`，统一 x64 Debug/Release 的 include/lib 配置，并用第 13.1 节两条 MSBuild 命令验证。
- [x] 删除不准备维护的 Win32/x86 配置。
- [x] 完整初始化所有 Snowflake 字段。
- [x] 修复动态调整雪量的新粒子初始化。
- [x] 修复上一帧鼠标状态更新。
- [x] 集中整理 Direct2D 资源创建、释放和设备丢失；删除未使用 brush 参数与资源。
- [x] 增加固定随机种子的调试入口。
- [x] 增加最小日志、帧时间和粒子数量统计。
- [x] 保持当前视觉和 UI 基本不变，不在这一阶段大搬目录。

退出标准：

- x64 Debug/Release 可重复构建。
- 连续运行 30 分钟无崩溃、异常尺寸、NaN 或粒子突然成片消失。
- 雪量在 0/1000/5000 间反复切换无未初始化状态。
- 设备资源能完整释放，Debug Layer/句柄观察无持续增长。

封板决议：项目所有者于 2026-08-12 批准把本次 M1 的 30 分钟基线缩短为 Release 60 秒。最终 60 秒运行通过，`invalid=0`，资源创建/释放配平。原定 30 分钟长稳测试没有执行，不得据此宣称已完成 30 分钟或长期驻留验证；该例外只适用于 M1 封板，不降低后续里程碑的可靠性门槛。

### M2：抽取共享核心与可复现构建

目标：把现有粒子逻辑从 Win32/D2D 中解耦，为后续多屏、积雪和 macOS 留下真正可用的边界。

状态：已于 2026-08-12 正式封板；MSVC Debug/Release、ClangCL Debug 核心资格、核心测试、Windows GUI 和 Release 60 秒 soak 均已通过。详见 `M2_HANDOFF.md`。

- [x] 增加根 CMake、Presets 和核心测试目标。
- [x] 建立平台无关 geometry、scene、simulation、config、render 类型。
- [x] 把粒子状态、风、鼠标力、重生和生命周期迁入 `yuki_core`。
- [x] 引入单调时钟、固定时间步、限幅补帧和确定性 RNG。
- [x] 定义 `DesktopSnapshot -> SceneTracker/CarrierSurface -> RenderFrame` 流程。
- [x] Windows 旧壳通过适配器接入新核心，视觉基本不变。
- [x] 为粒子、力、边界、确定性回放和配置加入单元测试。
- [x] 核心公共头文件 CI 检查不得包含 Windows SDK。
- [x] 用 clang-cl/LLVM 构建并运行 `yuki_core` 测试，消除 MSVC/Windows 路径与 locale 假设。

封板记录（2026-08-12）：ClangCL 22.1.3 与 VS Toolset 已安装；普通 PowerShell 未加入 PATH，但 `windows-clangcl-debug` preset 可复现使用。MSVC 使用 C++20、`/W4 /WX /permissive- /utf-8`；clang-cl 使用 C++20、`/W4 /WX /utf-8` 且生成工程为 `ConformanceMode=true`（22.1.3 默认 non-permissive，命令行不重复打印 `/permissive-`）；GNU/Apple Clang/GCC 保留 `-Wall -Wextra -Wpedantic -Wconversion -Wshadow -Werror`。MSVC Debug/Release 和 ClangCL Debug 均 0 警告构建，CTest 各 2/2，通过 144 项核心断言；固定 seed golden/replay 在 MSVC 与 ClangCL 下均通过。Windows Release GUI 仍可构建，既有 60 秒 soak 为 `invalid=0` 且资源配平。

退出标准：

- 无窗口系统也能在测试进程推进完整模拟并生成 RenderFrame。
- 干净检出可用固定命令配置、构建和测试。
- Windows 应用不再让 SnowSimulation 直接调用 D2D。
- 核心测试在固定种子下可重复。

### M3：每屏 Overlay、多屏与 DPI

目标：彻底修复当前单巨窗/混合坐标模型。

状态：M3.2.1 已于 2026-08-19 正式封板；其后的 M4.1、M4.2 与 M4.3 checkpoint 均真实存在，M4.3 基线为 `6171d1e`。随后代码审阅发现 M4.3 仍用全局 WindowId Carrier presence 推断单屏 dormancy，跨屏窗口会串用另一 DisplayId 的状态；M4.4 已改为 exact `(WindowId, DisplayId)` 四态并完成三工具链、probe、fixture 与 Release soak 验收。M4.4 功能/自动验收 PASS，并已创建 checkpoint `7fad8a0449165338bcf4d1e0d5033596ff4446a9`；M4 正式封板，M5 可以开始。M4.3 的历史验收仍有效但不覆盖该 P1。M3.1 物理验收基线与 M3.2/M3.2.1 自动化、soak、deadline checkpoint 均已纳入版本控制。项目所有者批准：2 秒硬门限约束可信 DisplayRegistry/Overlay 拓扑收敛；Shell 任务栏 readiness 是独立异步指标，要求 `stale=0`、程序持续存活且最终恢复，不承诺 2 秒。详见 `M3_HANDOFF.md`、`evidence/M3_2_ACCEPTANCE.md` 与 ADR 0002。

- [x] 实现 `DisplayRegistry`，枚举显示器与稳定会话 ID；显示记录上限 256，stable-key 历史绑定上限 512，只淘汰 inactive LRU。
- [x] 在创建任何 HWND 前启用 Per-Monitor V2：manifest 是主路径；仅在 manifest 未生效时调用进程级 setter 作为 fallback。setter 在 manifest 已设置时可能返回 access denied，最终只以实际有效 DPI context 断言为判断依据。
- [x] 每个唯一逻辑显示目标创建一个 Overlay 和 renderer target。
- [x] 完成物理像素到 display-local DIP 转换。
- [x] 正确映射全局鼠标到所在显示器。
- [x] 处理 `WM_DISPLAYCHANGE`、`WM_DPICHANGED`、方向/分辨率和主屏变化；失败保留 last-known-good 并有界退避重试。
- [x] M3.2/M3.2.1：刷新事务 in-flight 时到达的 observed 显示事件合并为一次 follow-up；当前事务成功后重新执行完整枚举。follow-up 获得新的 attempt/backoff 状态，但墙钟 deadline 锚定最早 observed follow-up 的实际到达时刻，重复事件与旧事务完成时间均不能续期；首次刷新立即投递，100 ms 只是首次失败后的 retry delay。事务自产的 exact-DPI 消息不创建 follow-up。
- [x] 实现拓扑 diff、热插拔资源创建/释放和事务回滚。
- [x] 生成 DisplayTransition 有向接缝图，覆盖错位边、局部相邻区间、空隙和镜像合并。
- [x] 增加显示器/坐标调试 Overlay（`--m3-debug-overlay`）。
- [x] 用当前 125% 主屏 + 150% 竖副屏作为持续实机基线；2026-08-13 现场 probe 为两个 Overlay、0 px 误差。
- [x] 验证 DWM 扩展边界与 fallback `GetWindowRect` 在 PMv2 下的坐标口径；复制/镜像模式只生成唯一逻辑显示目标，合成测试与 M3.1 真实复制模式均已验证。

2026-08-13 自动化封板记录：MSVC Debug/Release 与 ClangCL Debug 均 0 warning、CTest 3/3；直接测试为 168 个 core checks、567 个 Windows display checks。Release 60 秒 soak 退出码 0，invalid=0，D2D/HWND 配平，active 阶段 GDI 10→10、USER 11→11、handles 1980→1980。详情见 `M3_HANDOFF.md`。

2026-08-18 M3.1 封板记录：MSVC Debug、MSVC Release、ClangCL Debug 均执行 clean configure/build，严格警告与 warning-as-error 下 CTest 各 4/4；每套直接测试为 182 个 core checks、667 个 Windows display checks、88 个 display retry checks，PowerShell 5.1 实机探针合同为 18 checks。修复后 Release 60 秒 soak 退出码 0，`invalid=0`，1271 帧，0/1000/5000 循环 6/6、D2D reset 1/1；factory 2/2、target 4/4、bitmap 4/4、Overlay 2/2，GDI 11→11、USER 11→11、handles 1970→1970，任务栏 `ready`、`stale=0`、`taskbar_coherent=1`。A/B 由各自当时的现场 probe/视觉基线签收；C–F 使用最终 Release 长会话 PID 13296 和新版严格 probe 验证。

2026-08-19 M3.2/M3.2.1 封板记录：M3.2 先修复成功事务清空状态时吞掉 in-flight 新事件的竞态；M3.2.1 再把 follow-up 的 2 秒墙钟 deadline 从错误的 promotion 时刻改为最早 observed follow-up 的实际到达时刻。旧事务失败仍使用原 attempts/backoff/deadline 并保留 follow-up；旧事务成功后 follow-up 的 attempts 重置为 0、backoff 恢复为 100 ms，但 `startedAt/deadlineAt` 不续期。promotion 时已过期则不 Post，直接安全终止。匹配当前 candidate DisplayId 与 X/Y DPI 的事务自产 Overlay `WM_DPICHANGED` 标为 generated，不写 follow-up reason 或时间。三套工具链均实际执行 configure + clean-first build，0 warning，CTest 各 4/4；直接测试均为 182 core / 667 display / 143 retry checks，probe ContractTest 18/18。seed `20260818` 的独立最终 Release soak 实跑 60.016 秒、1276 帧、exit 0、`invalid=0`、`resources_balanced=1`、`scene_epoch_valid=1`，GDI 11→11、USER 11→11、handles 1970→1970，ERROR/WARNING/FAIL 均为 0。M3.2/M3.2.1 没有重跑也没有补写 A–F；下列 A–F 均为 M3.1 物理验收历史基线。

M3.2/M3.2.1 明确支持边界：正常运行期的分辨率、DPI、主屏、热插拔及 clone/extend 拓扑演进要求 `QueryDisplayConfig` 返回可信的整批 source identity snapshot。若该 API 长期不可用，GDI fallback-only 只保证以有效、非空且 alias 可归一化的 observation 首次建立 registry、exact-equivalent 刷新和 last-known-good 安全；与已提交 LKG 不等价的 fallback observation 会被原子拒绝，并在以最早 observed 事件到达时刻锚定的 2 秒/最多 6 次重试仍不可信时安全退出。该限制避免把会话 GDI alias 错当稳定逻辑 source；本次没有伪装成已支持 fallback-only 动态演进。

退出标准（A–F 为 M3.1 已完成的物理验收历史基线；M3.2/M3.2.1 未重跑）：

- 当前负 Y 双屏上雪花位置、鼠标斥力和边界完全正确。
- 每个非镜像逻辑显示目标的 Overlay 与其桌面矩形误差 0 px，无接缝双绘或空洞。
- [x] A：当前错位双屏基线通过；两个 Overlay 与 monitor RECT 集合 0 px 一致。
- [x] B：副屏实际移到主屏左侧形成负 X 后通过；用户确认雪花、鼠标交互与任务栏接触正常。
- [x] C：程序运行期间实际拔出副屏并重新接回；Overlay 分别在 47 ms / 141 ms 收敛，任务栏在 459 ms / 815 ms 恢复。
- [x] D：副屏竖→横与横→竖实际旋转；Overlay 分别在 78 ms / 47 ms 收敛，任务栏在 596 ms / 293 ms 恢复。
- [x] E：副屏设为主显示器并切回；Overlay 分别在 63 ms / 62 ms 收敛，任务栏在 391 ms / 572 ms 恢复。
- [x] F：修复版实际扩展→复制→扩展；复制时仅 1 个逻辑目标/Overlay，Overlay 分别在 47 ms / 109 ms 收敛，任务栏在 4518 ms / 1972 ms 恢复。程序全程存活，`stale=0`，项目所有者确认视觉正常并批准独立任务栏 readiness 可超过 2 秒的验收口径。

### M4：窗口场景、可见顶边与任务栏

目标：产出可信的 CarrierSurface 与每帧 visibility mask；暂时仍可用简单落点可视化验证。

- [x] 重写 Windows scene provider，精确排除 controller、Overlay、设置窗口及本进程窗口。
- [x] 采集 DWM 扩展边界、cloaked、可见、最小化与真实前到后 Z 序；查询不可信时显式降级。
- [x] 建立 WindowId/CarrierId generation 与有界墓碑机制；按序消费 destroy/create identity epoch 提示，多个可见片段共享同一 Carrier。
- [x] 除 Windows provider 内按序更新 identity epoch 的失效提示外，WinEvent 只标 dirty；完整快照 + SceneTracker diff 是核心唯一状态源，1 秒全扫校正。
- [x] 为窗口分别生成 canCarry/occludes/fullscreen 三种角色和分类理由；未知分类只保守遮挡。M4.2 明确 Region 四态：`ERROR` 按隐式矩形支持策略处理，SIMPLE 使用 tight box，COMPLEX 只遮挡而不承载/触发全屏，NULL 是 empty exclusion 且不遮挡；HRGN 分配/异常及类名/样式失败仍保守降级。
- [x] 在核心实现半开区间减法、规范化与可见顶边算法。
- [x] 计算向上增长的分段可见高度上限；M4 只发布平坦顶边，未实现 M5 高度场。
- [x] 实现每屏独立 normal / fullscreen-ground / ground-fallback 几何判定。
- [x] 保留 M3 主/副任务栏 Region/readiness；WinEvent 触发 180 ms 合并门，pending 时 500 ms periodic 不抢跑，失败批次发布零旧 Carrier。M4.2 将 per-display auto-hide owner、HWND visible、有效 Carrier、完整展开厚度、前景覆盖与原生 Z 序组合成六事实 popup 证据；fullscreen-ground 只接受该屏完整证明的 System Carrier。M4.3 又为真实 Shell 任务栏补充受信任的 implicit-rectangle 路径：只有类名、Shell PID/主栏 HWND、前后外框和 Region 资源操作全部稳定可信时，`GetWindowRgn()==ERROR` 才可解释为完整本地外框；日志明确标为 `source=shell_implicit_rect kind=implicit_rect`，不与普通 native SIMPLE 混写。
- [x] M4.3 将原始任务栏几何与实际承雪状态分离。`hasCarrier` 不再代表已展开：1–2 px wake strip、部分动画、无效几何和 AppBar owner 未知/不匹配都标为 unavailable；fixed 和精确注册 owner 的 auto-hide 任务栏都必须达到完整展开厚度才发布 System Carrier。状态参与原子 epoch、fingerprint、readiness、日志、probe contract 与 DisplayId 隔离。
- [x] M4.3 为平坦落地粒子绑定精确 CarrierId，ground、taskbar 与 Window carrier 彼此独立。popup 不搬动、隐藏或冻结原有 ground 粒子；popup 可接收另一批新雪，隐藏后只释放自身粒子自然下落，且不重置 life/radius/opacity。被否决的 floor continuity 与 60-step grace 已移除，没有引入 M5 高度场、质量或雪堆。
- [x] M4.3 为 Window carrier 增加稳定 owner identity 与可逆休眠；M4.4 不再用全局 `WindowId` 的任意 Carrier 或 broad display suppression 推断单屏缺席原因，而是为每个 exact `(WindowId, DisplayId)` 发布一条权威承雪 disposition。
- [x] M4.4 定义 `eligibleVisible / eligibleOccluded / eligibleSuppressed / ineligible` 四态：visible 才允许 Carrier/新碰撞；occluded/suppressed 只让该 pair 的旧雪休眠；ineligible、missing pair、retired/destroy、DisplayId 改变或 visible carrier 丢失旧 x 都释放。另一屏的同 owner Carrier 不参与判断。
- [x] M4.4 将空 span 和结构合法的全 zero-height span 明确归为 occluded；negative/NaN/reversed/mixed malformed、body-only、layered/tool/complex/non-carrying fail closed 为 ineligible。每个发布 Window carrier 必须有 matching `eligibleVisible` pair，conflicting duplicate 保守归一化/原子拒绝。
- [x] M4.4 将 pair 状态与 window identity 作为同一原子观察：失败批次不发布旧 Carrier，保留 exact LKG；历史 eligible 转 suppressed，历史 ineligible 保持不变。workspace-hidden 只继承当前拓扑仍存在的历史 pair；有效 active observation 缺 pair 会清除 off-display LKG；reset 同时清空 support history。
- [x] 使用公开 `IVirtualDesktopManager` 做 best-effort workspace 过滤；能力不可用/查询失败显式降级，`workspaceHidden` 保持 WindowId。
- [x] 建立纯函数 fixtures、真实 child-process HWND fixture 与 `scene_probe` 调试工具。

状态（2026-08-19，M4.4）：M4.3 checkpoint `6171d1e2e6a6b9465627f5dbde2a0b40ba3c84c3` 是已提交并通过当时验收的历史基线。M4.4 因新 P1 重新打开 M4：M4.3 的 owner-global Carrier inference 无法区分“此屏 occluded、另一屏 visible”和“此 pair 真实 ineligible/off-display”。M4.4 已实现 exact-pair 四态、zero-height occlusion、失败/LKG 与 definitive ineligible release，并通过最终三工具链 clean build/CTest、直接测试、fixture、probe 和 Release soak。M4.4 功能/自动验收 PASS、无技术阻断；checkpoint `7fad8a0449165338bcf4d1e0d5033596ff4446a9` 已创建，M4 正式封板，M5 可以开始。

以下为 M4.3 checkpoint 的历史验收，不是 M4.4 新证据：MSVC Debug/Release、ClangCL Debug 当时均 configure + clean-first、零编译 warning、CTest 8/8；每套直接测试为 229 core、15 tracker、727 display/taskbar registry、143 retry、127 provider、40 adapter。真实 HWND fixture、probe、Release PID 4264 静态 soak、Release PID 19332 popup session、用户视觉签收和产物 SHA-256 均完整保留在 `docs/evidence/M4_3_ACCEPTANCE.md`，不得抄写成 M4.4 已通过结果。

M4.4 最终验收：三 preset configure + clean-first build 均成功，warnings-as-errors 下 0 warning，CTest 分别为 8/8；三套 direct checks 均为 core 234、tracker 26、display 727、retry 143、provider 127、adapter 50。真实 HWND fixture 为 Debug 51 checks（p95/p99 3520/3706 us）、Release 53 checks（1597/1675/1675 us，hard gate）、ClangCL 51 checks（3804/3959 us）；ContractTest 26 PASS。Release `scene_probe --once` exit 0/healthy。Release PID 2120 / session 9105896490926 实跑 60031 ms：1276 frames、invalid=0、5000/5000 particles、max gap 141 ms、window capture failure=0、taskbar/window coherent、scene epoch/system/resources/hook 配平，GDI 11→11、USER 15→15、handles 2002→1999，WARNING/ERROR/uppercase FAIL 均为 0。Release 首次 CTest 的 `yuki_windows_tests` 曾被企业 Code Integrity 瞬时拒绝启动；单目标 clean 重建后 direct display 727 PASS，最终整套 Release CTest 8/8，属于已解决环境瞬态而非产品失败。完整证据见 `docs/evidence/M4_4_ACCEPTANCE.md`。

M4.4 Release 产物：`E:\PROJECT\Yuki\out\build\windows-msvc-release\Release\yuki_windows.exe`，402944 bytes，LastWriteTime `2026-08-19 22:40:29.049 +08:00`，SHA-256 `F5BFCA2CEB9D567DFA59F9F4C9A553685B9A71E0CB63FBE4C79ED1B889100FE4`。

退出标准：

- 2–3 个重叠窗口的所有可见顶边片段与夹具一致。
- 移动、缩放、最大化、最小化、关闭后没有幽灵 Carrier。
- 自动隐藏任务栏事件的纯状态机最坏约 213 ms（180 ms 门 + 33 ms controller tick）；自动化覆盖四边、1/2 px 唤醒条、部分/完整展开、≤2 px 取整误差、fixed/auto-hide/unknown 分类、隐藏→展开→隐藏、fullscreen-ground 发布门与主副屏 DisplayId 隔离。M4.3 的 Release popup session 曾实际记录主屏隐藏/展开 carrier 循环，项目所有者也在 M4.3 完成组合视觉确认；这两项保留为历史证据，不冒充本轮 M4.4 新实测。
- [x] M4.4 自动化证明同一 WindowId 在两屏可分别 occluded/visible，zero-height exact-touch 可休眠恢复，而 ineligible、missing exact pair、old-x contraction、DisplayId move、retired/destroy 必须释放；失败批次 eligible LKG 可休眠但 ineligible 不得升级。
- M4.4 功能/自动验收已通过且无技术阻断，checkpoint `7fad8a0449165338bcf4d1e0d5033596ff4446a9` 已创建，M4 正式封板，M5 可以开始。副屏 fullscreen popup、虚拟桌面/Explorer restart、3/4 屏和 4K 仍是未执行人工覆盖，不得写成已完成；它们不是 M4 封板或开始 M5 的阻断项。
- 当前单 frame 线程的同步 full scene rebuild（100 个窗口夹具）暂定 p95 ≤ 4 ms、p99 ≤ 8 ms，并单独计入帧统计；不得使用无超时的跨进程 `SendMessage`/同步查询。若实测无法达到，M4 本身可以按功能完成，但必须触发下面的 M4.5，M4.5 完成前不得进入 M5。

### M4.5：条件性异步场景构建

仅在 M4 同步 full scene rebuild 超出 provisional 预算时执行：

- [ ] 把原生窗口采集与场景构建移到工作线程，Win32 UI/D2D 所有权仍留在 UI 线程。
- [ ] 用不可变快照和双缓冲发布；只允许完整、revision 最新的结果替换当前场景。
- [ ] 拓扑/窗口新事件到达时取消或丢弃过期构建结果，不阻塞 UI 等待 worker。
- [ ] 100 窗口夹具下 frame-coordinator work p99 保持 ≤ 8 ms，场景从 dirty 到发布 p95 ≤ 100 ms、p99 ≤ 250 ms。

退出标准：压力采集期间 UI、托盘和渲染不发生可感知卡死；关闭应用时 worker 可有界退出；若当前 Windows 工具链不提供 ThreadSanitizer，则至少执行并发压力测试、Application Verifier/可用诊断器、线程所有权断言与专门代码审查。

### M5：连续积雪 MVP

目标：跨过项目最重要的产品门——看起来确实是“积雪”，而不是粒子停住。

- [ ] 为每个持久 Carrier 建立有上限、以 mass 为守恒量的一维高度场。
- [ ] 粒子碰撞后沉积质量并回收粒子。
- [ ] 让新雪碰撞已有雪堆顶部。
- [ ] 渲染连续、柔软、带轻微厚度的雪脊。
- [ ] 实现基线可见区与雪堆高度裁剪，前方窗口不能被后方雪堆穿透显示。
- [ ] 实现遮挡休眠、再显露、移动、缩放、关闭和跨屏基础生命周期。
- [ ] 实现最大高度、融化延迟、融化率和总质量预算。
- [ ] 增加质量统计和确定性测试。

退出标准：

- 多个普通窗口、任务栏和屏幕底边可同时形成连续雪堆。
- 全屏模式禁用普通窗口 Carrier，以屏幕底边为主要积雪面；只有经原生几何证明已基本完整展开（厚度差 ≤ 2 物理 px）的自动隐藏任务栏仍可临时承雪。
- 窗口移动时雪堆无明显漂移，停止后达到几何误差标准。
- 内存不随开关窗口次数无界增长。
- 肉眼能明确区分于“停住的一排雪花”。

### M6：雪堆滑落、滚动和窗口惯性

目标：让雪堆具有沙子/松雪般的动态，而不引入完整颗粒物理。

- [ ] 相邻格休止角松弛与交替扫描。
- [ ] 黏结、小幅自然噪声和缓慢找平。
- [ ] 边缘溢出转动态雪团并能再次沉积。
- [ ] 快速拖窗甩落，慢速拖窗稳定跟随。
- [ ] 窗口缩窄/关闭时有界掉落与质量回收。
- [ ] 低/自动/高三档格点分辨率。
- [ ] 极端雪量和极窄 Carrier 数值稳定测试。

退出标准：

- 尖峰自然塌落，稳定坡面不持续振荡。
- 窗口边缘会掉雪而不是硬截断。
- 无显式损耗场景质量误差 < 0.1%。
- 5000 雪花和大量窗口下没有单帧无限松弛或数值爆炸。

### M7：Windows 产品外壳

目标：从技术演示变成可长期使用的桌面程序。

- [ ] 版本化 JSON 配置、原子保存、迁移和损坏恢复。
- [ ] 设置实时预览、确定/应用/取消/恢复默认完整语义。
- [ ] 实现雪花全局尺寸倍率、固定总数/逻辑面积密度模式，以及可选的每屏视觉修正；默认保持 DPI-aware DIP 语义。
- [ ] 托盘暂停、继续、设置、关于、退出。
- [ ] Explorer 重启恢复托盘。
- [ ] 单实例与第二次启动唤起设置。
- [ ] 首次运行体验；之后不自动弹设置。
- [ ] 角色文案字符串表、中性模式与频率限制。
- [ ] 默认 Auto 帧率与已确认的全屏 screen-ground 行为。
- [ ] 在首个外部 Beta 前确定安装器、签名身份、证书和 VC Runtime 分发路径。

非阻断 P1 扩展（不影响 M7 完成）：

- [ ] 全屏行为下拉选项与按显示器开关。
- [ ] 可选全局暂停热键和应用排除列表。

退出标准：

- 重启后设置正确恢复，损坏/旧配置安全迁移。
- 雪花尺寸、固定总数/面积密度模式与每屏修正能持久化和恢复；固定总数仍精确，DPI/跨屏/clone 回放无明显尺寸跳变、粒子复制或 NaN/Inf。
- 设置和托盘不抢全屏应用焦点。
- 暂停后资源占用降到预算。
- 所有用户可见文本可本地化，人设不遮蔽错误信息。

### M8：性能、设备恢复与可靠性

目标：跨过第二个核心产品门——可以真正长期常驻。

- [ ] Release 性能采样，建立 CPU/GPU/帧时/内存面板或日志。
- [ ] 建立不进入安装包的 `perf_harness` 目标，固化第 11.2 节负载、预热、采样和输出格式。
- [ ] 粒子与雪脊批处理、脏区和低频融化更新。
- [ ] 静止时降低窗口场景重建频率，事件活跃时临时升频。
- [ ] D2D 设备丢失、显卡重置和显示器资源重建。
- [ ] 睡眠/唤醒、锁屏、屏幕关闭、RDP、Explorer 重启。
- [ ] 8 小时 soak、100 窗口、5000 粒子和热插拔压力测试。
- [ ] 只有 D2D 未达预算时，基于数据决定是否升级 D3D11。

退出标准：满足第 11、12 节全部发布阻断预算；测试报告记录机器、拓扑、版本、配置和测量方法。

### M9：Windows Beta / 1.0

- [ ] CI 构建、测试、版本和发布产物。
- [ ] 签名 MSIX 或安装器。
- [ ] 干净安装、覆盖升级、卸载。
- [ ] README、系统要求、隐私说明、已知限制、反馈模板。
- [ ] Beta 反馈闭环与崩溃复现信息。
- [ ] 发布检查表与回滚方案。

退出标准：普通用户无需开发工具即可安装并长期运行；全部发布阻断缺陷关闭；版本可追溯，签名有效，已知限制诚实可见。

### Mac-0：非阻塞 macOS 技术验证

在 M2 后且具备 Apple Silicon Mac 时，用 3–5 个工程日做**第一轮能力 spike**，不并入 Windows 主线。允许结论为 unknown 并列出后续实验；进入 M10 的门槛是关键阻断项已有结论，不要求第一轮穷尽全部矩阵：

- 使用 Apple Clang 构建并运行全部 `yuki_core` 测试。
- 每屏透明、置顶、鼠标穿透 AppKit Overlay。
- 普通桌面、全屏 Space、多个 Spaces、Mission Control、Stage Manager，以及“Displays have separate Spaces”开/关。
- `CGWindowListCopyWindowInfo` 的边界、顺序和延迟。
- Retina/非 Retina 混合屏、负坐标、热插拔。
- Dock 固定、自动隐藏、弹出和跨屏。
- Screen Recording 始终拒绝时核心体验是否成立；Accessibility 拒绝、授予、撤销后的能力差异。
- 基线采用公开元数据轮询；AX observer 只有证明确有收益且用户同意时才启用。如果必须申请 Screen Recording 才能成立，视为产品决策阻断，不能自动扩大权限。
- Metal 透明合成性能和功耗。

交付 `CapabilitySet` 对照表和 Go/No-Go 报告。公开 API 不可靠的功能必须定义降级，不能改用私有 API 或屏幕捕获来硬凑。

### M10：macOS 正式移植

仅在 Windows 1.0 与 Mac-0 通过后启动：

- Clang 构建共享核心。
- AppKit 每屏 Overlay。
- 由 Mac-0 选定的公开 window scene provider；`CGWindowListCopyWindowInfo` 是候选，可组合经用户授权的 AX 事件，但不预先承诺单一来源或 Windows 同级实时性。
- Metal renderer。
- NSStatusItem 与原生设置 UI。
- Dock/Spaces 按 Mac-0 的能力和降级规则实现。
- Apple Developer Program 会员、当时稳定 Xcode 与 Apple Silicon 构建机。
- 决定最低 macOS 版本以及 arm64-only 或 Universal 2；若承诺 Intel，增加真实 Intel Mac 验证。
- Developer ID、Hardened Runtime、安全时间戳、全部嵌套代码签名、公证和票据 stapling。
- 签名私钥/公证凭据只存于受控 Mac 或 CI 密钥库；在无 Xcode 的干净 Mac 上验证 Gatekeeper、权限拒绝/撤销、离线启动、升级和卸载。
- 首版默认 Developer ID 直发；Mac App Store 另立评估，不形成隐含承诺。

macOS 的验收目标是共享模拟一致、平台行为符合公开 API 能力，不要求 Dock/Spaces 的所有细节与 Windows 完全相同。

---

## 15. macOS 预留边界

### Windows 阶段现在必须固定

- 每屏 Overlay 和显示器局部 SceneUnit（Windows DIP / macOS point）。
- `DisplaySnapshot`、`DisplayTransition`、`WindowFragmentSnapshot`、`SystemCarrierSnapshot`、`DesktopSnapshot`。
- 会话内稳定的 `WindowId`/`CarrierId` 与 generation，以及片段的真实边 mask/顶边参数区间。
- 除平台 provider 内用于防止原生 ID 复用的 identity epoch 提示外，事件只标 dirty；完整快照是核心唯一输入，SceneTracker 派生 Carrier 创建、移动、缩放、隐藏、销毁和跨屏语义。
- `RenderFrame` 只包含粒子/雪脊/雪团数据。
- 固定时间步、确定性 RNG、资源上限。
- `schemaVersion` 配置和字符串消息键。
- `SnapshotHealth` 区分空数据、stale 和失败；`CapabilitySet` 用精度/状态/延迟/fallback 表达 Z 序、事件跟踪、系统栏和权限能力。
- OS 回调不直接修改核心；用不可变快照传递。

### Windows 阶段不要提前做

- NSWindow level、Spaces、Stage Manager、CGWindowList 和 Accessibility 实现。
- Dock、菜单栏和 macOS 自动隐藏判断。
- Metal/CAMetalLayer、Objective-C++/Swift 桥接。
- SwiftUI 设置窗口、NSStatusItem、SMAppService。
- Developer ID、entitlements、公证、DMG 和 macOS 更新器。
- Windows 上的非官方 macOS 交叉编译链。
- 通用 D2D/Metal 命令封装或跨平台 UI。

---

## 16. 风险登记

| 风险 | 影响 | 缓解 |
|---|---|---|
| 混合 DPI/负坐标继续混用坐标 | 碰撞和绘制严重错位 | M3 前冻结坐标契约，纯函数测试 + 当前双屏实测 |
| Windows 窗口种类复杂 | 幽灵 Carrier、错误积雪 | 公开 DWM 元数据、三角色过滤、scene probe、明确矩形近似 |
| 自动隐藏任务栏行为随版本变化 | 积雪位置跳动 | 多来源判断、WinEvent、低频校正、screen ground 降级 |
| 每窗口高度场无界增长 | 常驻内存泄漏 | Carrier/格点/质量硬上限、墓碑和隐藏状态回收 |
| 窗口快速移动导致模拟抖动 | 雪堆漂移或爆散 | 事件合并、速度阈值、最终校正、有界甩落 |
| 顶层透明绘制消耗 GPU/电量 | 无法长期常驻 | 默认 Auto 30 FPS、批处理、暂停真正停绘、先测 D2D |
| 过早抽象 macOS | Windows 进度被拖慢 | 只固定数据契约，Mac-0 前不写平台实现 |
| macOS Dock/Spaces 公开 API 有限 | 无法逐项复刻 Windows | 技术验证、CapabilitySet、公开降级，不用私有 API |
| 人设文案遮蔽信息 | 用户无法排障或感到冒犯 | 事实优先、严重错误中性、安静模式、字符串审查 |
| 未签名 Windows 包 | SmartScreen 信任差 | 首个外部 Beta 前建立代码签名与可追溯发布流程 |
| 当前高配机掩盖性能问题 | 低端设备卡顿 | 另设 4 核核显参考机，强制 60 与 Auto 两套指标 |

---

## 17. 待创建的 ADR

建议在 `docs/adr/` 中按实施进度创建：

1. `0001-shared-core-native-shells.md`：共享 C++ 核心 + 原生平台壳。
2. `0002-per-display-overlay-and-scene-units.md`：每屏 Overlay、平台坐标与局部 SceneUnit。
3. `0003-scene-snapshot-boundary.md`：不可变场景快照和平台句柄边界。
4. `0004-visible-top-edge-model.md`：矩形窗口与区间减法。
5. `0005-height-field-accumulation.md`：一维高度场 + 有界动态雪团。
6. `0006-direct2d-until-profiled.md`：测量前不迁移 D3D11。
7. `0007-no-screen-capture-no-injection.md`：隐私与权限边界。

ADR 记录“为什么”，本文记录“做什么”和“按什么顺序验收”。

---

## 18. 给下一个实现会话的起始任务

第一轮只执行 M1，不要同时开始 CMake 大迁移、多屏重写和高度场：

1. 阅读本文与当前 `Main.cpp`、`SnowEngine.*`、`WindowUtils.h`、`.vcxproj`。
2. 确认 Git 工作区和本机 MSVC/SDK 状态。
3. 恢复 x64 Debug/Release 可构建，统一配置。
4. 修复全部未初始化粒子字段、动态增量雪花和鼠标历史。
5. 收拢 Direct2D 资源所有权，删除未使用的渐变 brush 路径。
6. 增加最小日志/固定随机种子/帧统计。
7. 构建并运行基线测试；M1 封板时按项目所有者批准执行 Release 60 秒，原定 30 分钟未执行且不得宣称已执行。
8. 汇报修改文件、构建命令、测试结果、剩余风险，再进入 M2。

严格避免：

- 在 M1 顺手实现雪堆高度场。
- 在 M1 把整个目录一次性搬家。
- 为未来 macOS 写未经验证的 Objective-C++、Swift 或抽象渲染 API。
- 在没有性能数据时把 Direct2D 改成 D3D11。
- 用窗口标题、截图或私有 API 修补窗口识别。

---

## 19. 官方实现参考

Windows：

- [DPI Awareness Context](https://learn.microsoft.com/en-us/windows/win32/hidpi/dpi-awareness-context)
- [WM_DPICHANGED](https://learn.microsoft.com/en-us/windows/win32/hidpi/wm-dpichanged)
- [EnumDisplayMonitors](https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-enumdisplaymonitors)
- [EnumWindows](https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-enumwindows)
- [DwmGetWindowAttribute](https://learn.microsoft.com/en-us/windows/win32/api/dwmapi/nf-dwmapi-dwmgetwindowattribute)
- [SetWinEventHook](https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-setwineventhook)
- [SHAppBarMessage](https://learn.microsoft.com/en-us/windows/win32/api/shellapi/nf-shellapi-shappbarmessage)
- [IVirtualDesktopManager](https://learn.microsoft.com/en-us/windows/win32/api/shobjidl_core/nn-shobjidl_core-ivirtualdesktopmanager)
- [Layered Windows](https://learn.microsoft.com/en-us/windows/win32/winmsg/window-features)
- [Extended Window Styles](https://learn.microsoft.com/en-us/windows/win32/winmsg/extended-window-styles)
- [DirectComposition](https://learn.microsoft.com/en-us/windows/win32/directcomp/directcomposition-portal)

macOS（未来技术验证）：

- [NSWindow.ignoresMouseEvents](https://developer.apple.com/documentation/appkit/nswindow/ignoresmouseevents)
- [NSWindow.CollectionBehavior](https://developer.apple.com/documentation/appkit/nswindow/collectionbehavior-swift.struct)
- [CGWindowListCopyWindowInfo](https://developer.apple.com/documentation/coregraphics/cgwindowlistcopywindowinfo%28_%3A_%3A%29)
- [NSScreen.visibleFrame](https://developer.apple.com/documentation/appkit/nsscreen/visibleframe)
- [AXIsProcessTrustedWithOptions](https://developer.apple.com/documentation/applicationservices/1459186-axisprocesstrustedwithoptions)
- [Notarizing macOS software](https://developer.apple.com/documentation/security/notarizing-macos-software-before-distribution)

---

## 20. 项目成功的判断

Windows 1.0 不是“屏幕上能看到很多雪花”就算完成。它至少要同时跨过两道门：

1. **创意门（M5/M6）**：多个真实窗口和任务栏上能形成连续、有遮挡关系、会缓慢滑落的雪堆；全屏时按确认语义落到屏幕底边。
2. **工程门（M8）**：多屏/DPI/热插拔正确，长期常驻稳定，暂停时真正安静，资源占用有明确上限并通过实测。

只有同时满足这两点，Yuki 才真正接近那个童年记忆里的“桌面世界开始下雪”，而不是又一个铺在最顶层的雪花动画。
