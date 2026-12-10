# Yuki

Yuki 是一个面向 Windows 11 的轻量常驻**梦幻桌面飘雪程序**：雪花在透明、鼠标穿透（Click-through）的全显示器覆盖层上以 60 FPS 飘落，并与可见窗口顶边、任务栏和桌面底边产生丝绒雪丘堆积、滑坡与移窗倾泻互动。

## 核心特性

- **四层纵深梦幻雪景 + 四套实时主题预设**：
  - **远景星尘 + 中景有机雪花团 + 近景发光六角羽晶 + 镜头前柔焦雪团**，配合 `34–58s` 长周期同向呼吸风场与顶部渐进落雪过渡；
  - 内置四套实时切换雪景风格：**暮色漫雪（默认）**、**千禧粉紫**、**清透纯冰**、**暖金街灯**。
- **丝绒雪丘堆积 + 屋檐挡雪 + 移窗倾泻**：
  - `2-DIP` 细粒度落沙网格配合高斯平滑包络渲染柔和丝绒雪丘，可见的窗口顶边能够承雪；
  - **窗口前飘雪**默认开启，普通窗口和最大化应用前都能看到飘雪。在应用和浏览器的内容区域内，雪花会自动降低不透明度并减弱闪光，方便阅读。关闭后切换为仅壁纸背景雪，窗口内的飘雪由窗口遮挡；
  - 拖动、缩放、最小化或关闭窗口瞬间，顶边积雪整片剥离并重力倾泻至下层窗口或地面雪堆；支持鼠标气流推雪与扫雪扬粒。
- **多屏全屏智能避让 & 锁屏/息屏零功耗挂起**：
  - 按显示器独立判定全屏独占/无边框全屏应用：主屏全屏打游戏或看视频时**仅清空并暂停主屏渲染，副屏照常飘雪**；普通窗口最大化不误判；
  - 当所有屏幕均处于全屏、系统锁屏（`Win+L`）或显示器息屏休眠时，主循环自动切入 `500ms` 零功耗待机（`0%` CPU/GPU）。
- **Direct2D 无边框「露露叶的雪花执勤台」、任务栏最小化与双源更新检查**：
  - 手动双击 `Yuki.exe` 在开启桌面飘雪的同时**默认弹出控制台**；标题栏配备 **`—` 任务栏最小化** 与 **`×` 关闭回托盘**，支持标准 Windows 11 任务栏驻留与 `Alt+Tab` 切换；
  - 自绘圆角面板支持 **「☾ 冬夜 / ☀ 奶咖」** 深浅主题一键切换、色卡预览、实时参数滑动预览与取消回滚，拖拽控制台期间桌面飘雪保持 60 FPS 不冻结；
  - 内置 **Gitee（主源 `kisarakira/Yuki`）→ GitHub（备源 `kisaramei/Yuki`）双源异步检查更新**（`WinHTTP` 零外部依赖）；
  - **零注册表静默开机自启**：采用标准用户启动目录 `%APPDATA%\Microsoft\Windows\Start Menu\Programs\Startup\Yuki.lnk` 快捷方式并附带 `--silent` 参数（开机静默进托盘不弹窗，取消勾选即彻底删除，移动目录自动修复路径）。
  - `/MT` 静态编译为单文件，无需安装 VC++ 运行库。配置保存在 `%LOCALAPPDATA%\Yuki\settings.json`。

## 启动与打包

开发构建产物或便携版均可单文件直接运行：

```powershell
# 直接运行构建产物
.\out\build\windows-msvc-release\Release\yuki_windows.exe

# 生成干净的绿色便携发布目录 dist\Yuki\Yuki.exe 与压缩包
powershell -ExecutionPolicy Bypass -File .\tools\windows\PackageRelease.ps1
```

- **手动运行 `Yuki.exe`**：启动桌面飘雪并自动打开 **露露叶的雪花执勤台**（点 `—` 最小化到任务栏，点 `×` 关闭回托盘；开机自启 `--silent` 时自动静默进托盘）
- **双击托盘雪花头饰图标**：一键暂停 / 继续飘雪
- **右键托盘图标**：唤起控制台、**检查更新（Gitee / GitHub）**，或快捷切换风格、窗口前飘雪、鼠标推雪、雪丘堆积、底部积雪消融、全屏避让及开机自启，也可清空积雪

## 自定义控制台美术

在 `Yuki.exe` 同级创建 `assets/` 文件夹，放入同名透明 PNG 即可覆盖对应的内嵌美术，无需重新编译。重新打开控制台即可加载替换素材。

| 文件 | 用途 |
| --- | --- |
| `hairpin_badge.png` | 标题栏头饰徽章 |
| `yuki_peek_left.png` | 基础探头立绘与惊讶表情 |
| `yuki_expr_smile.png` | 开心与平静表情 |
| `yuki_expr_pout.png` | 得意表情 |
| `yuki_expr_deadpan.png` | 专注与困倦表情 |

## 构建与测试

```powershell
cmake --preset windows-msvc-release
cmake --build --preset windows-msvc-release
ctest --preset windows-msvc-release --output-on-failure
```

## 目录结构

| 路径 | 说明 |
| --- | --- |
| `core/include/yuki/`、`core/src/` | 100% 平台无关 C++20 核心库：四层雪景与落沙倾泻引擎、丝绒雪丘像素光栅器、窗口承雪追踪、`AppRuntime` 运行时、配置 JSON、双源更新协议与 `ConsolePresenter` 角色互动状态层 |
| `platform/include/yuki/platform/` | 面向多系统（Windows / macOS / Linux）的 4 个薄平台后端契约（移植规范见 `docs/PORTING_GUIDE.md`） |
| `platform/windows/` | Windows 11 原生实现：`WindowsAppHost`、DirectComposition 覆盖层宿主与渲染器、Direct2D 主题控制台、窗口/任务栏采集投影、托盘/电源监听、`WinHTTP` 更新器与 `.lnk` 自启 |
| `snow/` | 轻量 Windows 可执行入口及内嵌图标 / PNG 美术资源 |
| `tools/windows/` | `SceneProbe` 场景诊断工具与 `PackageRelease.ps1` 绿色便携打包脚本 |
| `tests/` | 跨平台核心单元测试、头文件平台中立架构检查及 Windows 原生场景/拓扑测试 |
