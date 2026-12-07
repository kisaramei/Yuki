# Yuki

Yuki 是一个面向 Windows 11 的轻量常驻**梦幻桌面飘雪程序**：雪花在透明、鼠标穿透（Click-through）的全显示器覆盖层上以 60 FPS 飘落，并与可见窗口顶边、任务栏和桌面底边产生丝绒雪丘堆积、滑坡与移窗倾泻互动。

## 核心特性

- **四层纵深梦幻雪景 + 四套实时主题预设**：
  - **远景星尘 + 中景有机雪花团 + 近景发光六角羽晶 + 镜头前柔焦雪团**，配合 `34–58s` 长周期同向呼吸风场与顶部渐进落雪过渡；
  - 内置四套实时切换雪景风格：**暮色漫雪（默认）**、**千禧粉紫**、**清透纯冰**、**暖金街灯**。
- **丝绒雪丘堆积 + 屋檐挡雪 + 移窗倾泻**：
  - `2-DIP` 细粒度落沙网格配合高斯平滑包络渲染柔和丝绒雪丘，打开的窗口如同屋檐承雪并阻挡正下方落雪；
  - 拖动、缩放、最小化或关闭窗口瞬间，顶边积雪整片剥离并重力倾泻至下层窗口或地面雪堆；支持鼠标气流推雪与扫雪扬粒。
- **多屏全屏智能避让 & 锁屏/息屏零功耗挂起**：
  - 按显示器独立判定全屏独占/无边框全屏应用：主屏全屏打游戏或看视频时**仅清空并暂停主屏渲染，副屏照常飘雪**；普通窗口最大化不误判；
  - 当所有屏幕均处于全屏、系统锁屏（`Win+L`）或显示器息屏休眠时，主循环自动切入 `500ms` 零功耗待机（`0%` CPU/GPU）。
- **Direct2D 无边框「女仆酱的雪花控制台」、任务栏最小化与双源更新检查**：
  - 手动双击 `Yuki.exe` 在开启桌面飘雪的同时**默认弹出控制台**；标题栏配备 **`—` 任务栏最小化** 与 **`×` 关闭回托盘**，支持标准 Windows 11 任务栏驻留与 `Alt+Tab` 切换；
  - 自绘圆角面板支持 **「☾ 深暮 / ☀ 奶咖」** 深浅主题一键切换、色卡预览、实时参数滑动预览与取消回滚，拖拽控制台期间桌面飘雪保持 60 FPS 不冻结；
  - 内置 **Gitee（主源 `kisarakira/Yuki`）→ GitHub（备源 `kisaramei/Yuki`）双源异步检查更新**（`WinHTTP` 零外部依赖）；
  - **零注册表静默开机自启**：采用标准用户启动目录 `%APPDATA%\Microsoft\Windows\Start Menu\Programs\Startup\Yuki.lnk` 快捷方式并附带 `--silent` 参数（开机静默进托盘不弹窗，取消勾选即彻底删除，移动目录自动修复路径）。
  - `/MT` 静态编译单文件零依赖绿色运行（无需安装 VC++ 运行库；配置保存在 `%LOCALAPPDATA%\Yuki\settings.json`，亦支持在 `assets/` 目录放入同名透明 PNG 热替换面板角标）。

## 启动与打包

开发构建产物或便携版均可单文件直接运行：

```powershell
# 直接运行构建产物
.\out\build\windows-msvc-release\Release\yuki_windows.exe

# 生成干净的绿色便携发布目录 dist\Yuki\Yuki.exe 与压缩包
powershell -ExecutionPolicy Bypass -File .\tools\windows\PackageRelease.ps1
```

- **手动运行 `Yuki.exe`**：启动桌面飘雪并自动打开 **女仆酱的雪花控制台**（点 `—` 最小化到任务栏，点 `×` 关闭回托盘；开机自启 `--silent` 时自动静默进托盘）
- **双击托盘雪花头饰图标**：一键暂停 / 继续飘雪
- **右键托盘图标**：唤起控制台、**检查更新（Gitee / GitHub）**，或快捷切换风格、全屏避让、开机自启与清空积雪

## 构建与测试

```powershell
cmake --preset windows-msvc-release
cmake --build --preset windows-msvc-release
ctest --preset windows-msvc-release --output-on-failure
```

## 目录结构

| 路径 | 说明 |
| --- | --- |
| `core/include/yuki/dreamy/`、`core/src/dreamy/` | 平台无关四层雪景、丝绒雪丘落沙、屋檐挡雪、长周期风场与移窗倾泻引擎 |
| `core/include/yuki/scene/`、`core/src/scene/` | 显示器拓扑、稳定窗口身份与四态承雪场景追踪 |
| `platform/windows/` | DirectComposition 雪景渲染器、Direct2D 无边框主题控制台、多屏全屏避让策略、Win32 窗口/任务栏采集与 `.lnk`/JSON 配置管理 |
| `snow/` | Windows 控制器入口、高精度 60 Hz 帧调度、系统托盘及内嵌头饰 `.ico` / PNG 资源 |
| `tools/windows/` | 场景探针工具与 `PackageRelease.ps1` 绿色便携打包脚本 |
| `tests/` | 核心物理/落沙单元测试与 Windows 原生场景、全屏避让策略测试 |
