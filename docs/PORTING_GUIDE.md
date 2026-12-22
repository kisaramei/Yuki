# Yuki 跨平台架构与移植施工指南 (`PORTING_GUIDE.md`)

本文档定义 Yuki 重构后的核心与平台边界契约，供后续新增跨平台功能，以及开发 **macOS (`platform/macos/`)** 与 **Linux (`platform/linux/`)** 原生后端时直接作为工程规范与 Agent 施工基准。

---

## 1. 不可妥协的架构铁律

1. **`yuki_core` 100% 平台中立**：
   - `core/include/` 严禁出现任何操作系统/图形 API 头文件、`wchar_t` / `std::wstring`、`<filesystem>` 或 `<locale>`（由 `cmake/CheckCoreHeaders.cmake` 在 CTest 中自动强制校验）。
   - 所有跨平台状态、物理仿真、配置 JSON、双源更新协议、丝绒雪丘像素光栅与控制台角色状态机均只能写在 `yuki_core` 内，严禁在各平台目录里复制业务逻辑。
2. **显示器局部 `DIP` (`SceneUnit`) 唯一坐标制**：
   - 平台层负责把桌面物理像素裁剪并除以其所属显示器的缩放因子（如 Windows `dpi / 96.0f`、macOS `backingScaleFactor`、Wayland/X11 `output_scale`），向 `yuki_core` 提交显示器本地 `[0, logicalWidth) × [0, logicalHeight)` 半开区间坐标。
   - `yuki_core` 绝不感知虚拟桌面负坐标原点或跨屏混合 DPI 原始像素。
3. **无全局变量装配**：
   - 运行时统一由单个 `yuki::AppRuntime` 实例驱动，禁止新增业务级全局变量。

---

## 2. 跨平台核心复用清单（新平台零重写直接调用）

| 核心模块 | 头文件 | 新平台直接复用的能力 |
| --- | --- | --- |
| 运行时总控 | `yuki/runtime/AppRuntime.h` | 60Hz 固定步长推进、实时参数预览与取消回滚（`beginEditSession` / `commitEditSession` / `rollbackEditSession`）、`16ms` 活跃与 `500ms` 零功耗待机帧率决策 |
| 飘雪与落沙物理 | `yuki/dreamy/DreamySnowEngine.h` | 四层景深飘雪、长周期呼吸风场、`2-DIP` 落沙网格、屋檐挡雪、移窗重力雪崩、鼠标轨迹推雪 |
| 主题色板与雪丘轮廓 | `yuki/dreamy/DreamyPaletteSpec.h`<br>`yuki/dreamy/DreamySandRasterizer.h` | 双旗舰主题色值（`twilightSnowscape` / `sakuraBlossom`）与深/浅底色积雪渐变/投影色表（`getDreamySnowDriftStyle`）、HiDPI 矢量雪丘样条轮廓提取（`buildBottomSnowContours` / `buildRoofSnowContours`）及底部/窗口顶边软件位图光栅化回退（`rasterizeBottomSandBand` / `rasterizeRoofSnowPile`，支持 `bgraPremultiplied` 与 `rgbaPremultiplied` 双字节序，可直接上传 Metal / OpenGL / Vulkan / Cairo 纹理） |
| 底色明暗适配 | `yuki/dreamy/DreamySnowConfig.h`<br>`yuki/runtime/AppRuntime.h`<br>`yuki/dreamy/DreamySnowEngine.h` | `DreamyBackdropMode`（`autoDetect` / `darkBackdrop` / `lightBackdrop`）、`resolveLightBackdrop`、`AppRuntime::setDetectedLightBackdrop(bool)` 与渲染帧标志 `DreamyRenderFrame::useLightBackdropContrast`（由平台层在启动与壁纸变更时一次性注入亮度判定结果） |
| 场景与全屏策略 | `yuki/scene/WindowScene.h`<br>`yuki/scene/SceneTracker.h`<br>`yuki/runtime/SuspendPolicy.h` | Z 序可见顶边裁剪（`BuildWindowScene`）、跨帧稳定 `(WindowId, DisplayId)` 承雪生命周期、多屏独立全屏避让判定 |
| 配置与双源更新 | `yuki/config/AppSettings.h`<br>`yuki/update/ReleaseUpdatePolicy.h` | `settings.json` 解析/序列化、Gitee 主源 → GitHub 备源版本比对（平台仅需注入一个 `HttpGetCallback`） |
| 控制台状态与互动 | `yuki/ui/ConsolePresenter.h` | 深浅主题色令表、5 组滑块归一化/量化/文本格式化、角色表情差分与事件触发台词状态机 |

---

## 3. 新平台移植只需实现的 4 个薄后端契约

接口定义位于 `platform/include/yuki/platform/`：

### 3.1 `IDesktopSceneBackend`（显示器拓扑、窗口顶边与指针采集）
- **macOS (`platform/macos/`)**：
  - 显示器拓扑监听：`NSScreen.screens` + `NSApplicationDidChangeScreenParametersNotification`（逻辑尺寸为 `frame.size`，像素缩放为 `backingScaleFactor`；注意将 macOS 左下角原点翻转为主屏/单屏左上角向下 `+Y`）。
  - 可见窗口枚举：`CGWindowListCopyWindowInfo(kCGWindowListOptionOnScreenOnly | kCGWindowListExcludeDesktopElements, kCGNullWindowID)` 读取 `kCGWindowNumber`、`kCGWindowOwnerPID`、`kCGWindowLayer`（`layer == 0` 为普通应用窗口）与 `kCGWindowBounds`（**无需录制屏幕权限**）。
  - 菜单栏/Dock：读取 `NSScreen.visibleFrame` 与 `frame` 差值生成顶部菜单栏 / 底部 Dock 的 `CarrierSurface`。
- **Linux (`platform/linux/`)**：
  - **X11 会话**：通过 `XRandR` 获取多屏拓扑；通过 EWMH `_NET_CLIENT_LIST_STACKING` + `_NET_WM_EXTENTS` / `XGetGeometry` 采集可见窗口顶边，`_NET_WM_STRUT_PARTIAL` 采集面板/任务栏。
  - **Wayland 会话**：通过 `wl_output` / `xdg_output_manager_v1` 获取多屏尺寸与缩放；在通用合成器（如 GNOME）下安全输出 `SnapshotHealth::failed`（自动进入 `DisplaySceneMode::groundFallback` 纯地面丝绒雪丘模式）；在 KDE KWin / Hyprland / Sway 下可选接入对应 IPC 获取窗口矩形。

### 3.2 `IOverlayBackend`（每屏透明鼠标穿透渲染层）
- **原生矢量雪线优先，位图光栅化回退**：新平台优先使用 `buildBottomSnowContours` / `buildRoofSnowContours` 输出的 `SnowDriftContourSpan` 连续轮廓与 `getDreamySnowDriftStyle(palette, frame.useLightBackdropContrast)` 配色，以中点二次贝塞尔样条绘制高分屏抗锯齿积雪填充、双层柔和接触投影与雪脊高光；若目标图形后端暂不方便构造矢量路径，可直接回退调用 `rasterizeBottomSandBand` / `rasterizeRoofSnowPile` 生成 `rgbaPremultiplied` 纹理上传。
- **一次性壁纸明暗感知（零常驻开销）**：平台层可在启动及壁纸变更时对当前壁纸缩采样计算 Rec.709 亮度（参考 `platform/windows/WallpaperBackdropDetector.cpp`，阈值 `0.58f`），并调用 `AppRuntime::setDetectedLightBackdrop(bool)`：
  - **macOS**：读取 `NSWorkspace.sharedWorkspace.desktopImageURLForScreen:`（配合 `NSWorkspaceActiveSpaceDidChangeNotification` 或定时/事件检查）；
  - **Linux**：读取桌面壁纸路径（如 GNOME `gsettings` / KDE 配置 / X11 根窗口背景色）并采样。
- **macOS**：每块 `NSScreen` 创建一个无边框 `NSWindow`（`styleMask: .borderless`、`isOpaque = false`、`backgroundColor = .clear`、`ignoresMouseEvents = true`、`level = .screenSaver` 或 `.floating`、`collectionBehavior = [.canJoinAllSpaces, .fullScreenAuxiliary, .stationary]`），承载 `CAMetalLayer` / CoreGraphics / Metal 绘制四层雪花精灵，并基于 `buildBottomSnowContours` / `buildRoofSnowContours`（或回退位图纹理）渲染底部与窗口顶边积雪。
- **Linux**：
  - **Wayland**：基于 `zwlr_layer_shell_v1`（`ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY`，`keyboard_interactivity = none`）配合空的 `wl_region`（`wl_surface_set_input_region`）实现零遮挡鼠标穿透，使用 OpenGL ES / Vulkan / Cairo 渲染。
  - **X11**：`override_redirect` ARGB32 窗口 + `XFixesCreateRegion` 空输入区域（`ShapeInput`）实现鼠标穿透。

### 3.3 `ISystemServices`（配置路径、开机自启、电源锁屏与 HTTPS）
- **配置文件路径**：
  - Windows：`%LOCALAPPDATA%\Yuki\settings.json`
  - macOS：`~/Library/Application Support/Yuki/settings.json`
  - Linux：`$XDG_CONFIG_HOME/yuki/settings.json`（回退 `~/.config/yuki/settings.json`）
- **零侵入静默开机自启（附带 `--silent` 参数）**：
  - Windows：`%APPDATA%\Microsoft\Windows\Start Menu\Programs\Startup\Yuki.lnk`
  - macOS：`~/Library/LaunchAgents/com.yuki.desktopsnow.plist`（或 `SMAppService`）
  - Linux：`~/.config/autostart/yuki.desktop`
- **锁屏/息屏信号 & HTTPS GET**：
  - macOS：`com.apple.screenIsLocked` / `NSWorkspaceScreensDidSleepNotification`；网络层用 `NSURLSession`。
  - Linux：`org.freedesktop.login1.Session` (`LockedHint`) / DPMS；网络层用 `libcurl`。

### 3.4 `IConsoleShell`（状态栏托盘与控制台窗口）
- **macOS**：`NSStatusBar.system.statusItem` + SwiftUI / AppKit 无边框圆角面板（直接绑定 `yuki::ConsolePresenter` 与 `yuki::AppRuntime` 的预览/保存/回滚回调）。
- **Linux**：`StatusNotifierItem` (D-Bus Tray) + GTK4 / Qt6 或自绘面板（同样直接绑定 `yuki::ConsolePresenter`）。

---

## 4. 构建与验证命令

- **Windows (MSVC Release)**：
  ```powershell
  cmake --preset windows-msvc-release
  cmake --build --preset windows-msvc-release
  ctest --preset windows-msvc-release --output-on-failure
  ```
- **macOS / Linux（核心层与测试现已可直接编译验证）**：
  - macOS 前置依赖：`brew install cmake ninja`
  - Ubuntu 前置依赖：`sudo apt install build-essential cmake ninja-build`
  ```bash
  cmake --preset macos-clang-release   # 或 linux-ninja-release
  cmake --build --preset macos-clang-release
  ctest --preset macos-clang-release --output-on-failure
  ```
