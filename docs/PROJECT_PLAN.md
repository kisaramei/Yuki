# Yuki 产品与架构规划（v2.3 跨平台模块化基线）

> 更新：2026-12-10
> 当前主线：`yuki_windows.exe`（便携发布包 `dist/Yuki/Yuki.exe`），已完成 `yuki_core` 跨平台提纯、零全局变量 `AppRuntime` 收敛与多平台接口解耦。

## 1. 产品核心定位

1. **视觉方向（冬日纵深梦幻雪景）**
   - 四层空间层次：**远景星尘微粒** + **中景有机雪花团与十字星闪** + **近景发光六角冰晶（带三维翻飞透视）** + **镜头前柔焦大雪团**；
   - 内置四套实时切换雪景风格：**暮色漫雪（默认）**、**千禧粉紫**、**清透纯冰**、**暖金街灯**；
   - 密度调大采用顶部渐进自然加密，调小采用平滑淡出退场，配合 `34–58s` 同向长周期呼吸风场。

2. **堆积与物理手感（丝绒雪丘 + 屋顶重力倾泻）**
   - **屋檐挡雪与丝绒雪丘**：`2-DIP` 颗粒网格承载细密雪沙，结合跨平台 CPU 高斯平滑高度包络光栅器绘制无锯齿丝绒雪丘，可见应用窗口承雪并遮挡正下方直落雪；
   - **移窗重力倾泻**：窗口移动/缩放/关闭时，屋顶积雪整片转化为高重力倾泻粒子群与碎雪雾，自然砸落至下层窗口或地面雪堆；
   - **鼠标气流推雪与扫雪**：支持轨迹胶囊体气流分流推雪与划过雪堆表层扬雪。

3. **系统常驻智能层与角色主题控制台**
   - **多屏独立全屏避让（`pauseOnFullscreen`）**：仅对进入全屏独占/无边框全屏的显示器清空并暂停渲染，其余副屏照常飘雪；全部屏幕全屏、锁屏或显示器息屏时切入 `500ms` 零功耗休眠；
   - **零注册表静默开机自启**：基于用户启动目录 `Yuki.lnk` 附带 `--silent` 参数（开机静默进托盘不弹窗；手动双击 `Yuki.exe` 默认弹出控制台）；
   - **无边框「露露叶的雪花执勤台」与双源更新检查**：基于跨平台 `ConsolePresenter` 管理参数归一化、主题 Token 与角色表情/互动台词触发器，支持「☾ 冬夜 / ☀ 奶咖」双主题切换、实时预览与取消回滚，以及 Gitee 主源 → GitHub 备源异步检查更新。内嵌 4 张 Q 版表情立绘，支持通过 `assets/` 热替换。默认开启「窗口前飘雪」，应用内容区内的雪花自动柔化亮度与闪光，标题栏承雪区和壁纸区域保持原有亮度。

## 2. 分层模块职责

- **`yuki_core`（纯 C++20，零平台头文件依赖，全平台通用）**：
  - `DreamySnowEngine` / `DreamySnowConfig`：四层飘雪、呼吸风场、落沙网格、屋檐挡雪与屋顶倾泻引擎；
  - `DreamyPaletteSpec` / `DreamySandRasterizer`：四套主题色值与丝绒雪丘预乘 BGRA/RGBA 位图光栅化；
  - `SceneTracker` / `WindowScene`：稳定 `(WindowId, DisplayId)` 身份、可见顶边裁剪与移动状态追踪；
  - `AppRuntime` / `SuspendPolicy`：零全局变量运行时帧推进、设置预览/提交/回滚事务、全屏与锁屏息屏待机决策；
  - `AppSettings`：应用偏好数据模型与纯 C++ JSON 序列化/反序列化；
  - `ReleaseUpdatePolicy`：语义化版本解析与 Gitee → GitHub 双源更新决策；
  - `ConsolePresenter`：控制台主题色令、滑块映射与角色表情/台词互动状态机。
- **`platform/include/yuki/platform/`（薄平台抽象契约）**：
  - `IDesktopSceneBackend`、`IOverlayBackend`、`ISystemServices`、`IConsoleShell`（移植规范详见 [PORTING_GUIDE.md](PORTING_GUIDE.md)）。
- **`platform/windows/`（Windows 11 原生后端）**：
  - `WindowsAppHost`：主控窗口、单实例互斥与高精度帧循环装配；
  - `OverlayWindowHost` / `DreamySnowRenderer`：每屏透明穿透 HWND 宿主与 D3D11 + Direct2D + DirectComposition 渲染器；
  - `DisplayRegistry` / `WindowSceneProvider` / `TaskbarSceneCollector` / `DesktopSceneProjector`：多屏混合 DPI 拓扑与原生窗口/任务栏采集投影；
  - `ThemeConsoleWindow`（`.h` + `.cpp`）：Direct2D + DirectWrite + WIC 无边框圆角控制台窗口；
  - `TrayAndPowerMonitor` / `WindowsStartup` / `WinHttpUpdater` / `WindowsLogger`：系统托盘、电源/会话监听、`.lnk` 自启与 `WinHTTP` 网络传输。
- **`snow/src/Main.cpp`**：轻量 Win32 启动入口（DPI 感知、STA COM 初始化与命令行参数解析）。
