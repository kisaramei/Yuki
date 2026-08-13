param(
    [Parameter(Mandatory = $true)]
    [int]$ProcessId
)

$ErrorActionPreference = 'Stop'

$source = @'
using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;
using System.Text;

public static class YukiM3Probe
{
    [StructLayout(LayoutKind.Sequential)]
    public struct RECT
    {
        public int Left, Top, Right, Bottom;
        public override string ToString()
        {
            return string.Format("{0},{1},{2},{3}", Left, Top, Right, Bottom);
        }
    }

    public delegate bool WindowCallback(IntPtr window, IntPtr context);
    public delegate bool MonitorCallback(IntPtr monitor, IntPtr dc,
                                         ref RECT rect, IntPtr context);

    [DllImport("user32.dll")] public static extern bool EnumWindows(WindowCallback callback, IntPtr context);
    [DllImport("user32.dll")] public static extern bool EnumDisplayMonitors(IntPtr dc, IntPtr clip, MonitorCallback callback, IntPtr context);
    [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr window, out uint processId);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern int GetClassName(IntPtr window, StringBuilder text, int capacity);
    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr window, out RECT rect);
    [DllImport("user32.dll", EntryPoint = "GetWindowLongPtrW")] public static extern IntPtr GetWindowLongPtr(IntPtr window, int index);
    [DllImport("user32.dll")] public static extern IntPtr GetWindow(IntPtr window, uint command);
    [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr window);
    [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
    [DllImport("user32.dll")] public static extern IntPtr SetThreadDpiAwarenessContext(IntPtr context);
    [DllImport("user32.dll")] public static extern IntPtr GetWindowDpiAwarenessContext(IntPtr window);
    [DllImport("user32.dll")] public static extern bool AreDpiAwarenessContextsEqual(IntPtr first, IntPtr second);

    public sealed class WindowRecord
    {
        public IntPtr Handle, Owner, DpiContext;
        public string ClassName = "";
        public RECT Rect;
        public long Style, ExtendedStyle;
        public bool Visible;
    }

    public static WindowRecord[] Windows(uint wantedProcessId)
    {
        var records = new List<WindowRecord>();
        EnumWindows((window, ignored) => {
            uint processId;
            GetWindowThreadProcessId(window, out processId);
            if (processId != wantedProcessId) return true;
            var name = new StringBuilder(256);
            GetClassName(window, name, name.Capacity);
            RECT rect;
            GetWindowRect(window, out rect);
            records.Add(new WindowRecord {
                Handle = window,
                Owner = GetWindow(window, 4),
                DpiContext = GetWindowDpiAwarenessContext(window),
                ClassName = name.ToString(),
                Rect = rect,
                Style = GetWindowLongPtr(window, -16).ToInt64(),
                ExtendedStyle = GetWindowLongPtr(window, -20).ToInt64(),
                Visible = IsWindowVisible(window)
            });
            return true;
        }, IntPtr.Zero);
        return records.ToArray();
    }

    public static RECT[] Monitors()
    {
        var records = new List<RECT>();
        EnumDisplayMonitors(IntPtr.Zero, IntPtr.Zero,
            (IntPtr monitor, IntPtr dc, ref RECT rect, IntPtr ignored) => {
                records.Add(rect); return true;
            }, IntPtr.Zero);
        return records.ToArray();
    }
}
'@

if (-not ('YukiM3Probe' -as [type])) {
    Add-Type -TypeDefinition $source
}

$pmv2 = [IntPtr](-4)
$previousContext = [YukiM3Probe]::SetThreadDpiAwarenessContext($pmv2)
try {
    $windows = @([YukiM3Probe]::Windows([uint32]$ProcessId))
    $controllers = @($windows | Where-Object ClassName -eq 'SnowWindowClass')
    $overlays = @($windows | Where-Object ClassName -eq 'YukiDisplayOverlayClass')
    $monitorRects = @([YukiM3Probe]::Monitors() | ForEach-Object ToString | Sort-Object -Unique)
    $overlayRects = @($overlays | ForEach-Object { $_.Rect.ToString() } | Sort-Object -Unique)
    $errors = [Collections.Generic.List[string]]::new()

    if ($controllers.Count -ne 1) { $errors.Add("controller count=$($controllers.Count)") }
    elseif ($controllers[0].Visible) { $errors.Add('controller is visible') }
    if ($overlays.Count -ne $monitorRects.Count) { $errors.Add("overlay=$($overlays.Count), monitor=$($monitorRects.Count)") }
    if (Compare-Object $monitorRects $overlayRects) { $errors.Add('overlay and monitor rectangle sets differ') }
    if ($overlayRects.Count -ne $overlays.Count) { $errors.Add('duplicate overlay rectangle') }

    $foreground = [YukiM3Probe]::GetForegroundWindow()
    $requiredExtendedStyle = 0x08000000L -bor 0x00000020L -bor 0x00000008L -bor 0x00000080L -bor 0x00080000L
    foreach ($overlay in $overlays) {
        if (-not $overlay.Visible) { $errors.Add("hidden overlay $($overlay.Handle)") }
        if ($controllers.Count -eq 1 -and $overlay.Owner -ne $controllers[0].Handle) { $errors.Add("bad owner $($overlay.Handle)") }
        if (($overlay.Style -band 0x80000000L) -eq 0 -or ($overlay.Style -band 0x40000000L) -ne 0) { $errors.Add("bad style $($overlay.Handle)") }
        if (($overlay.ExtendedStyle -band $requiredExtendedStyle) -ne $requiredExtendedStyle) { $errors.Add("bad extended style $($overlay.Handle)") }
        if (-not [YukiM3Probe]::AreDpiAwarenessContextsEqual($overlay.DpiContext, $pmv2)) { $errors.Add("not PMv2 $($overlay.Handle)") }
        if ($overlay.Handle -eq $foreground) { $errors.Add("overlay owns foreground $($overlay.Handle)") }
    }

    $result = [pscustomobject]@{
        ProcessId = $ProcessId
        Pass = $errors.Count -eq 0
        ControllerCount = $controllers.Count
        OverlayCount = $overlays.Count
        MonitorCount = $monitorRects.Count
        MonitorRects = $monitorRects -join ';'
        OverlayRects = $overlayRects -join ';'
        Errors = $errors -join ' | '
    }
    $result | Format-List
    if (-not $result.Pass) { exit 1 }
}
finally {
    if ($previousContext -ne [IntPtr]::Zero) {
        [void][YukiM3Probe]::SetThreadDpiAwarenessContext($previousContext)
    }
}
