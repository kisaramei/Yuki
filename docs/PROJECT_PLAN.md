# Yuki 产品与架构规划（v2.2 Windows 完结基线）

> 更新：2026-12-07
> 历史备份快照：`5d58e83`（封存旧版 Box2D/PBD/一维高度场试验备查）
> 当前主线：`yuki_windows.exe`（发布包 `dist/Yuki/Yuki.exe`），全显示器 DirectComposition 发光合成 + 丝绒雪丘落沙 + Direct2D 主题控制台 + 多屏全屏避让

## 1. 产品核心定位

1. **视觉方向（冬日纵深梦幻雪景）**
   - 四层空间层次：**远景星尘微粒** + **中景有机雪花团与十字星闪** + **近景发光六角冰晶（带三维翻飞透视）** + **镜头前柔焦大雪团**；
   - 内置四套实时切换雪景风格：**暮色漫雪（默认）**、**千禧粉紫**、**清透纯冰**、**暖金街灯**；
   - 密度调大采用顶部渐进自然加密，调小采用平滑淡出退场，配合 `34–58s` 同向长周期呼吸风场。

2. **堆积与物理手感（丝绒雪丘 + 屋顶重力倾泻）**
   - **屋檐挡雪与丝绒雪丘**：`2-DIP` 颗粒网格承载细密雪沙，结合高斯平滑高度包络绘制无锯齿丝绒雪丘，可见应用窗口承雪并遮挡正下方直落雪（自动过滤 Windows 11 拖窗 Snap Bar 等透明系统浮层）；
   - **移窗重力倾泻**：窗口移动/缩放/关闭时，屋顶积雪整片转化为高重力倾泻粒子群与碎雪雾，自然砸落至下层窗口或地面雪堆；
   - **鼠标气流推雪与扫雪**：支持轨迹胶囊体气流分流推雪与划过雪堆表层扬雪。

3. **系统常驻智能层与 Direct2D 主题控制台**
   - **多屏独立全屏避让（`pauseOnFullscreen`）**：仅对进入全屏独占/无边框全屏的显示器清空并暂停渲染，其余副屏照常飘雪；全部屏幕全屏、锁屏（`WM_WTSSESSION_CHANGE`）或显示器息屏（`GUID_CONSOLE_DISPLAY_STATE`）时切入 `500ms` 零功耗休眠；
   - **零注册表静默开机自启**：基于 `FOLDERID_Startup` 启动目录 `Yuki.lnk`（`IShellLinkW`）并附带 `--silent` 参数（开机静默进托盘不弹窗；手动双击 `Yuki.exe` 则默认弹出控制台），默认关闭、取消即删、目录迁移自动修复路径；
   - **Direct2D 无边框「女仆酱的雪花控制台」与双源更新检查**：无父窗口顶级任务栏驻留（支持 `—` 最小化到任务栏与 `×` 关闭回托盘），支持「深暮 / 奶咖」双主题切换、色卡预览、胶囊开关、左下角角色探头对话气泡与六芒冰晶头饰 `.ico` 图标；内置 `WinHTTP` 双源异步检查更新（优先 Gitee `kisarakira/Yuki`，自动回退 GitHub `kisaramei/Yuki`），拖拽面板与弹窗期间雪景 60 FPS 持续运行不暂停。

## 2. 模块职责

- `yuki_core`（纯 C++20，零平台头文件依赖）：
  - `DreamySnowEngine` / `DreamySnowConfig`：四层飘雪、渐进配额、呼吸风场、落沙网格、屋檐挡雪与屋顶倾泻引擎；
  - `SceneTracker` / `WindowScene`：稳定 `(WindowId, DisplayId)` 身份、可见顶边裁剪与移动状态追踪。
- `platform/windows`：
  - `DreamySnowRenderer`：D3D11 + Direct2D DeviceContext + DirectComposition 透明呈现链与丝绒雪丘位图合成；
  - `ThemeConsoleWindow`：Direct2D + DirectWrite + WIC 无边框圆角控制台窗口（支持内嵌 `RCDATA` 与外部 `assets/` PNG 热替换）；
  - `FullscreenPausePolicy`：按屏幕独立全屏抑制与锁屏/息屏零功耗状态机策略；
  - `UpdateChecker`：`WinHTTP` 零外部依赖异步双源（Gitee 优先 -> GitHub 回退）Release 版本解析与更新检测；
  - `DisplayRegistry` / `WindowSceneProvider` / `LegacySceneAdapter`：多屏 DPI 拓扑与原生窗口/任务栏采集；
  - `AppSettings`：`settings.json` 原子读写与 `Startup\Yuki.lnk` 零注册表自启管理。
- `snow/src/Main.cpp`：控制器生命周期、电源/锁屏通知、托盘菜单与控制台联动。
- `tools/windows/PackageRelease.ps1`：一键生成干净的 `dist/Yuki/Yuki.exe` 绿色便携包。
