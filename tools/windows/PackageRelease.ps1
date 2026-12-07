param(
    [string]$BuildExe = "$PSScriptRoot\..\..\out\build\windows-msvc-release\Release\yuki_windows.exe",
    [string]$OutDir   = "$PSScriptRoot\..\..\dist\Yuki",
    [switch]$CreateZip = $true
)

$ErrorActionPreference = "Stop"
$ProgressPreference = "SilentlyContinue"
Add-Type -AssemblyName System.IO.Compression.FileSystem
Add-Type -AssemblyName System.IO.Compression

$resolvedExe = (Resolve-Path $BuildExe).Path
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null

# Clean up any previously unlocked running backups
Get-ChildItem -Path $OutDir -Filter "Yuki.running_*.bak" -ErrorAction SilentlyContinue | ForEach-Object {
    Remove-Item -Force $_.FullName -ErrorAction SilentlyContinue
}

$targetExe = Join-Path $OutDir "Yuki.exe"
if (Test-Path $targetExe) {
    try {
        $fs = [IO.File]::OpenWrite($targetExe)
        $fs.Close()
    } catch {
        $bak = Join-Path $OutDir ("Yuki.running_" + (Get-Date -Format "HHmmss") + ".bak")
        Move-Item -Force $targetExe $bak
        Write-Output "Moved currently running Yuki.exe aside to $bak"
    }
}
Copy-Item -Force $resolvedExe $targetExe

$guidePath = Join-Path $OutDir "使用说明.txt"
$guideText = @"
Yuki 桌面梦幻飘雪 v2.2 (Windows 11 x64 绿色便携版)
==================================================

1. 启动与控制
   - 直接双击运行 Yuki.exe 即可开启桌面飘雪并自动弹出「女仆酱的雪花控制台」（纯静态单文件绿色运行，无需安装，不依赖任何 VC++ 运行库）。
   - 控制台右上角点「—」可最小化到 Windows 任务栏，点「×」或「保存设置」则关闭面板回到右下角系统托盘常驻。
   - 双击托盘雪花头饰图标：一键暂停 / 恢复飘雪。
   - 右键托盘图标（或再次双击 Yuki.exe）：唤起控制台、检查更新 (Gitee / GitHub) 或快捷切换风格。

2. 主要特性
   - 四套雪景风格：暮色漫雪（默认）、千禧粉紫、清透纯冰、暖金街灯，支持「☾ 深暮 / ☀ 奶咖」双主题界面。
   - 物理与交互：丝绒雪丘自然堆积滑坡、移窗积雪倾泻、鼠标气流推雪与扫雪、平滑密度渐变与长周期呼吸微风。
   - 多屏全屏智能避让：主屏全屏运行游戏或视频时仅暂停主屏渲染，副屏照常飘雪；所有屏幕全屏、锁屏或息屏时自动进入 0% 占用待机。
   - 双源检查更新：内置 Gitee 优先 + GitHub 自动回退检查更新接口，发现新版后一键跳转浏览器下载页。
   - 零注册表静默开机自启：开启后仅在用户启动目录 (%APPDATA%\Microsoft\Windows\Start Menu\Programs\Startup\Yuki.lnk) 创建带 --silent 参数的快捷方式（开机自动静默进托盘不打扰），取消勾选即彻底删除，绝不写入注册表。

3. 配置文件与自定义素材替换
   - 配置文件路径：%LOCALAPPDATA%\Yuki\settings.json
   - 可选外部美术热替换：在 Yuki.exe 同级新建 assets 文件夹，放入 yuki_peek_left.png（左下角探头图）或 hairpin_badge.png（左上角头饰徽章）即可覆盖内置素材，无需重新编译。
"@

$utf8Bom = New-Object System.Text.UTF8Encoding($true)
[IO.File]::WriteAllText($guidePath, $guideText, $utf8Bom)

if ($CreateZip) {
    $zipPath = Join-Path (Split-Path -Parent $OutDir) "Yuki-Windows-x64-Portable.zip"
    if (Test-Path $zipPath) {
        Remove-Item -Force $zipPath
    }
    $zip = [System.IO.Compression.ZipFile]::Open($zipPath, [System.IO.Compression.ZipArchiveMode]::Create)
    try {
        [System.IO.Compression.ZipFileExtensions]::CreateEntryFromFile($zip, $targetExe, "Yuki/Yuki.exe") | Out-Null
        [System.IO.Compression.ZipFileExtensions]::CreateEntryFromFile($zip, $guidePath, "Yuki/使用说明.txt") | Out-Null
    } finally {
        $zip.Dispose()
    }
    Write-Output "Created portable archive: $zipPath"
}

$ver = (Get-Item $targetExe).VersionInfo
Write-Output ("Packaged Yuki.exe -> " + $targetExe)
Write-Output ("Product: " + $ver.ProductName + " | Version: " + $ver.FileVersion + " | Description: " + $ver.FileDescription)
