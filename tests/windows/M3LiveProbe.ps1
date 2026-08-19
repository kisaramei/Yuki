[CmdletBinding(DefaultParameterSetName = 'Once')]
param(
    [Parameter(Mandatory = $true, ParameterSetName = 'Once')]
    [Parameter(Mandatory = $true, ParameterSetName = 'Before')]
    [Parameter(Mandatory = $true, ParameterSetName = 'After')]
    [Parameter(Mandatory = $true, ParameterSetName = 'Poll')]
    [ValidateRange(1, [int]::MaxValue)]
    [int]$ProcessId,

    [Parameter(ParameterSetName = 'Once')]
    [switch]$Once,

    [Parameter(Mandatory = $true, ParameterSetName = 'Before')]
    [switch]$Before,

    [Parameter(Mandatory = $true, ParameterSetName = 'After')]
    [switch]$After,

    [Parameter(Mandatory = $true, ParameterSetName = 'Poll')]
    [switch]$Poll,

    [Parameter(Mandatory = $true, ParameterSetName = 'Before')]
    [Parameter(Mandatory = $true, ParameterSetName = 'After')]
    [string]$StatePath,

    [Parameter(ParameterSetName = 'Poll')]
    [string]$BeforeStatePath,

    [Parameter(ParameterSetName = 'Poll')]
    [string]$AfterStatePath,

    [ValidateRange(100, 60000)]
    [int]$TimeoutMilliseconds = 2000,

    [ValidateRange(10, 2000)]
    [int]$PollIntervalMilliseconds = 50,

    [string]$LogPath = (Join-Path $env:LOCALAPPDATA 'Yuki\yuki-m1.log'),

    [ValidateRange(0, 5000)]
    [int]$ExpectedParticleCount = 1000,

    [switch]$RequireLog,
    [switch]$RequireRefreshLog,
    [switch]$RequireTaskbarReady,

    [Parameter(Mandatory = $true, ParameterSetName = 'ContractTest')]
    [switch]$ContractTest,

    # Useful for exercising the diagnostic path without changing display
    # settings. Physical acceptance must leave this switch off.
    [switch]$AllowNoTopologyChange
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version 2.0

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

    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
    public struct MONITORINFOEX
    {
        public int Size;
        public RECT Monitor;
        public RECT Work;
        public uint Flags;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 32)]
        public string DeviceName;
    }

    [StructLayout(LayoutKind.Sequential)]
    public struct COPYDATASTRUCT
    {
        public IntPtr Data;
        public int ByteCount;
        public IntPtr Payload;
    }

    [StructLayout(LayoutKind.Sequential)]
    public struct APPBARDATA
    {
        public int Size;
        public IntPtr Window;
        public uint CallbackMessage;
        public uint Edge;
        public RECT Rect;
        public IntPtr Parameter;
    }

    public delegate bool WindowCallback(IntPtr window, IntPtr context);
    public delegate bool MonitorCallback(IntPtr monitor, IntPtr dc,
                                         ref RECT rect, IntPtr context);

    [DllImport("user32.dll")] public static extern bool EnumWindows(WindowCallback callback, IntPtr context);
    [DllImport("user32.dll")] public static extern bool EnumDisplayMonitors(IntPtr dc, IntPtr clip, MonitorCallback callback, IntPtr context);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern bool GetMonitorInfo(IntPtr monitor, ref MONITORINFOEX info);
    [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr window, out uint processId);
    [DllImport("user32.dll")] public static extern IntPtr GetShellWindow();
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern IntPtr FindWindow(string className, string windowName);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern int GetClassName(IntPtr window, StringBuilder text, int capacity);
    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr window, out RECT rect);
    [DllImport("user32.dll", SetLastError = true)] public static extern int GetWindowRgn(IntPtr window, IntPtr region);
    [DllImport("gdi32.dll", SetLastError = true)] public static extern IntPtr CreateRectRgn(int left, int top, int right, int bottom);
    [DllImport("gdi32.dll", SetLastError = true)] public static extern int GetRgnBox(IntPtr region, out RECT rect);
    [DllImport("gdi32.dll")] public static extern bool DeleteObject(IntPtr value);
    [DllImport("user32.dll", EntryPoint = "GetWindowLongPtrW")] public static extern IntPtr GetWindowLongPtr(IntPtr window, int index);
    [DllImport("user32.dll")] public static extern IntPtr GetWindow(IntPtr window, uint command);
    [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr window);
    [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
    [DllImport("user32.dll")] public static extern IntPtr SetThreadDpiAwarenessContext(IntPtr context);
    [DllImport("user32.dll")] public static extern IntPtr GetWindowDpiAwarenessContext(IntPtr window);
    [DllImport("user32.dll")] public static extern bool AreDpiAwarenessContextsEqual(IntPtr first, IntPtr second);
    [DllImport("user32.dll", SetLastError = true)] public static extern IntPtr SendMessageTimeout(IntPtr window, uint message, IntPtr wParam, IntPtr lParam, uint flags, uint timeoutMilliseconds, out IntPtr result);
    [DllImport("shell32.dll")] public static extern UIntPtr SHAppBarMessage(uint message, ref APPBARDATA data);

    public sealed class WindowRecord
    {
        public IntPtr Handle, Owner, DpiContext;
        public string ClassName = "";
        public RECT Rect;
        public long Style, ExtendedStyle;
        public bool Visible;
    }

    public sealed class MonitorRecord
    {
        public IntPtr Handle;
        public string DeviceName = "";
        public RECT Rect, WorkRect;
        public bool Primary;
    }

    public sealed class TaskbarRecord
    {
        public IntPtr Handle;
        public string ClassRole = "";
        public RECT OuterRect, LocalRegionRect, EffectiveRect, Insets;
        public int RegionKind, Error;
        public bool OuterSucceeded;

        public string KindName()
        {
            switch (RegionKind)
            {
            case 1: return "null";
            case 2: return "simple";
            case 3: return "complex";
            case 4: return "implicit_rect";
            default: return "error";
            }
        }

        public string SourceName()
        {
            return RegionKind == 4 ? "shell_implicit_rect" : "window_region";
        }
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

    public static MonitorRecord[] Monitors()
    {
        var records = new List<MonitorRecord>();
        EnumDisplayMonitors(IntPtr.Zero, IntPtr.Zero,
            (IntPtr monitor, IntPtr dc, ref RECT rect, IntPtr ignored) => {
                var info = new MONITORINFOEX();
                info.Size = Marshal.SizeOf(typeof(MONITORINFOEX));
                if (!GetMonitorInfo(monitor, ref info)) return true;
                records.Add(new MonitorRecord {
                    Handle = monitor,
                    DeviceName = info.DeviceName ?? "",
                    Rect = info.Monitor,
                    WorkRect = info.Work,
                    Primary = (info.Flags & 1u) != 0
                });
                return true;
            }, IntPtr.Zero);
        return records.ToArray();
    }

    public static TaskbarRecord[] Taskbars()
    {
        var records = new List<TaskbarRecord>();
        IntPtr shellWindow = GetShellWindow();
        uint shellProcessId = 0;
        bool shellProcessKnown = shellWindow != IntPtr.Zero &&
            GetWindowThreadProcessId(shellWindow, out shellProcessId) != 0 &&
            shellProcessId != 0;
        IntPtr primaryTaskbar = FindWindow("Shell_TrayWnd", null);
        EnumWindows((window, ignored) => {
            if (!IsWindowVisible(window)) return true;
            var name = new StringBuilder(64);
            if (GetClassName(window, name, name.Capacity) == 0) return true;
            string className = name.ToString();
            string role;
            if (className == "Shell_TrayWnd") role = "primary";
            else if (className == "Shell_SecondaryTrayWnd") role = "secondary";
            else return true;

            uint taskbarProcessId = 0;
            bool trustedShellWindow = shellProcessKnown &&
                GetWindowThreadProcessId(window, out taskbarProcessId) != 0 &&
                taskbarProcessId == shellProcessId &&
                (role != "primary" || window == primaryTaskbar);

            RECT outerBefore;
            RECT outerAfter;
            bool outerBeforeSucceeded = GetWindowRect(window, out outerBefore);

            RECT local = new RECT();
            int kind = 0;
            int error = 0;
            IntPtr region = CreateRectRgn(0, 0, 0, 0);
            if (region == IntPtr.Zero)
            {
                error = Marshal.GetLastWin32Error();
                if (error == 0) error = 8;
            }
            else
            {
                try
                {
                    kind = GetWindowRgn(window, region);
                    if (kind == 2)
                    {
                        int boxKind = GetRgnBox(region, out local);
                        if (boxKind != 2)
                        {
                            kind = 0;
                            error = 13;
                        }
                    }
                    else if (kind != 0 && kind != 1 && kind != 3)
                    {
                        kind = 0;
                        error = 13;
                    }
                }
                finally
                {
                    if (!DeleteObject(region) && error == 0) error = 31;
                }
            }

            bool outerAfterSucceeded = GetWindowRect(window, out outerAfter);
            IntPtr shellWindowAfter = GetShellWindow();
            uint shellProcessIdAfter = 0;
            bool trustedShellWindowAfter = shellWindowAfter != IntPtr.Zero &&
                GetWindowThreadProcessId(shellWindowAfter,
                                         out shellProcessIdAfter) != 0 &&
                shellProcessIdAfter == shellProcessId &&
                GetWindowThreadProcessId(window, out taskbarProcessId) != 0 &&
                taskbarProcessId == shellProcessIdAfter &&
                (role != "primary" ||
                 window == FindWindow("Shell_TrayWnd", null));
            bool outerStable = outerBeforeSucceeded && outerAfterSucceeded &&
                outerBefore.Left == outerAfter.Left &&
                outerBefore.Top == outerAfter.Top &&
                outerBefore.Right == outerAfter.Right &&
                outerBefore.Bottom == outerAfter.Bottom;
            RECT outer = outerAfterSucceeded ? outerAfter : outerBefore;
            trustedShellWindow = trustedShellWindow &&
                trustedShellWindowAfter;
            if (!trustedShellWindow && error == 0) error = 1237;
            if (!outerStable && error == 0) error = 1237;

            // GetWindowRgn reports ERROR both for a genuine failure and for a
            // window without an explicit Region. Match production exactly:
            // only a stable, class/PID-validated Shell taskbar may use its
            // complete local outer rectangle as the implicit Region.
            if (kind == 0 && error == 0 && trustedShellWindow && outerStable)
            {
                long width = (long)outer.Right - outer.Left;
                long height = (long)outer.Bottom - outer.Top;
                if (width > 0 && height > 0 &&
                    width <= Int32.MaxValue && height <= Int32.MaxValue)
                {
                    local.Left = 0;
                    local.Top = 0;
                    local.Right = (int)width;
                    local.Bottom = (int)height;
                    kind = 4;
                }
                else
                {
                    error = 13;
                }
            }

            RECT effective = new RECT();
            RECT insets = new RECT();
            if (outerStable && error == 0 && (kind == 2 || kind == 4))
            {
                effective.Left = outer.Left + local.Left;
                effective.Top = outer.Top + local.Top;
                effective.Right = outer.Left + local.Right;
                effective.Bottom = outer.Top + local.Bottom;
                insets.Left = local.Left;
                insets.Top = local.Top;
                insets.Right = (outer.Right - outer.Left) - local.Right;
                insets.Bottom = (outer.Bottom - outer.Top) - local.Bottom;
            }
            records.Add(new TaskbarRecord {
                Handle = window,
                ClassRole = role,
                OuterRect = outer,
                LocalRegionRect = local,
                EffectiveRect = effective,
                Insets = insets,
                RegionKind = kind,
                Error = error,
                OuterSucceeded = outerStable
            });
            return true;
        }, IntPtr.Zero);
        return records.ToArray();
    }

    // Returns "fixed" only when the global AppBar state does not advertise
    // auto-hide. Once auto-hide is advertised, an exact per-monitor/per-edge
    // owner match is required; mismatch and query ambiguity stay "unknown".
    public static string TaskbarAutoHideState(long rawWindow, uint edge,
                                               int left, int top,
                                               int right, int bottom)
    {
        IntPtr window = new IntPtr(rawWindow);
        if (window == IntPtr.Zero || edge > 3u) return "unknown";
        var state = new APPBARDATA();
        state.Size = Marshal.SizeOf(typeof(APPBARDATA));
        state.Window = window;
        ulong flags = SHAppBarMessage(4u, ref state).ToUInt64();
        if ((flags & 1u) == 0u) return "fixed";

        var owner = new APPBARDATA();
        owner.Size = Marshal.SizeOf(typeof(APPBARDATA));
        owner.Edge = edge;
        owner.Rect.Left = left;
        owner.Rect.Top = top;
        owner.Rect.Right = right;
        owner.Rect.Bottom = bottom;
        IntPtr registered = new IntPtr(unchecked((long)
            SHAppBarMessage(11u, ref owner).ToUInt64()));
        return registered == window ? "registered" : "unknown";
    }

    public static bool IsResponsive(IntPtr window, uint timeoutMilliseconds)
    {
        IntPtr result;
        const uint WM_NULL = 0;
        const uint SMTO_ABORTIFHUNG = 2;
        return SendMessageTimeout(window, WM_NULL, IntPtr.Zero, IntPtr.Zero,
                                  SMTO_ABORTIFHUNG, timeoutMilliseconds,
                                  out result) != IntPtr.Zero;
    }
}
'@

if (-not ('YukiM3Probe' -as [type])) {
    Add-Type -TypeDefinition $source
}

function Convert-ToUtcTimestamp {
    param([string]$Text)
    $value = [datetime]::MinValue
    if (-not [datetime]::TryParseExact($Text, 'yyyy-MM-dd HH:mm:ss.fff',
            [Globalization.CultureInfo]::InvariantCulture,
            [Globalization.DateTimeStyles]::AssumeLocal, [ref]$value)) {
        return $null
    }
    return $value.ToUniversalTime()
}

function Test-LogLineAtOrAfter {
    param([string]$Line, [datetime]$SinceUtc)
    if ([string]::IsNullOrEmpty($Line) -or $Line.Length -lt 23) {
        return $false
    }
    $timestamp = Convert-ToUtcTimestamp $Line.Substring(0, 23)
    return $null -ne $timestamp -and $timestamp -ge $SinceUtc
}

function Convert-ToKeyValueMap {
    param([string]$Line)
    $values = @{}
    foreach ($match in [regex]::Matches($Line, '(?<key>[A-Za-z0-9_]+)=(?<value>[^ ]+)')) {
        $values[$match.Groups['key'].Value] = $match.Groups['value'].Value
    }
    return $values
}

function Convert-ToKeyValueDictionary {
    param([object]$Value)
    if ($null -eq $Value) { return $null }
    if ($Value -is [Collections.IDictionary]) { return $Value }
    $map = @{}
    foreach ($property in $Value.PSObject.Properties) {
        $map[$property.Name] = $property.Value
    }
    return $map
}

function Convert-ToTaskbarRectText {
    param([string]$Text)
    if ($Text -notmatch '^\((?<l>-?\d+),(?<t>-?\d+)\)-\((?<r>-?\d+),(?<b>-?\d+)\)$') {
        return $null
    }
    return '{0},{1},{2},{3}' -f $Matches.l, $Matches.t,
        $Matches.r, $Matches.b
}

function Convert-ToTaskbarInsetText {
    param([string]$Text)
    if ($Text -notmatch '^\((?<l>-?\d+),(?<t>-?\d+),(?<r>-?\d+),(?<b>-?\d+)\)$') {
        return $null
    }
    return '{0},{1},{2},{3}' -f $Matches.l, $Matches.t,
        $Matches.r, $Matches.b
}

function Convert-ToTaskbarCoordinates {
    param([string]$Text)
    if ($Text -notmatch '^(?<l>-?\d+),(?<t>-?\d+),(?<r>-?\d+),(?<b>-?\d+)$') {
        return $null
    }
    return [pscustomobject]@{
        Left = [int64]$Matches.l
        Top = [int64]$Matches.t
        Right = [int64]$Matches.r
        Bottom = [int64]$Matches.b
    }
}

function Convert-TaskbarCoordinatesToText {
    param([object]$Rect)
    return '{0},{1},{2},{3}' -f $Rect.Left, $Rect.Top,
        $Rect.Right, $Rect.Bottom
}

function Test-TaskbarRegionSourceKindPair {
    param([string]$Source, [string]$Kind)
    return ($Source -eq 'window_region' -and $Kind -eq 'simple') -or
        ($Source -eq 'shell_implicit_rect' -and $Kind -eq 'implicit_rect')
}

function Get-TaskbarFragmentEdge {
    param([object]$Fragment, [object]$Monitor)
    $horizontal =
        $Fragment.Left -eq $Monitor.Left -and
        $Fragment.Right -eq $Monitor.Right -and
        ($Fragment.Bottom - $Fragment.Top) -lt
            ($Monitor.Bottom - $Monitor.Top)
    if ($horizontal -and $Fragment.Top -eq $Monitor.Top) { return 'top' }
    if ($horizontal -and $Fragment.Bottom -eq $Monitor.Bottom) {
        return 'bottom'
    }
    $vertical =
        $Fragment.Top -eq $Monitor.Top -and
        $Fragment.Bottom -eq $Monitor.Bottom -and
        ($Fragment.Right - $Fragment.Left) -lt
            ($Monitor.Right - $Monitor.Left)
    if ($vertical -and $Fragment.Left -eq $Monitor.Left) { return 'left' }
    if ($vertical -and $Fragment.Right -eq $Monitor.Right) { return 'right' }
    return 'none'
}

function Get-WhollyOffscreenTaskbarEdge {
    param([object]$Outer, [object]$Region, [object]$Monitor)
    $horizontalSpan =
        $Region.Left -eq $Monitor.Left -and
        $Region.Right -eq $Monitor.Right
    if ($horizontalSpan) {
        if ($Region.Bottom -le $Monitor.Top -and
            (Test-OuterSupportsTaskbarEdge $Outer $Monitor 'top')) {
            return 'top'
        }
        if ($Region.Top -ge $Monitor.Bottom -and
            (Test-OuterSupportsTaskbarEdge $Outer $Monitor 'bottom')) {
            return 'bottom'
        }
    }
    $verticalSpan =
        $Region.Top -eq $Monitor.Top -and
        $Region.Bottom -eq $Monitor.Bottom
    if ($verticalSpan) {
        if ($Region.Right -le $Monitor.Left -and
            (Test-OuterSupportsTaskbarEdge $Outer $Monitor 'left')) {
            return 'left'
        }
        if ($Region.Left -ge $Monitor.Right -and
            (Test-OuterSupportsTaskbarEdge $Outer $Monitor 'right')) {
            return 'right'
        }
    }
    return 'none'
}

function Test-OuterSupportsTaskbarEdge {
    param([object]$Outer, [object]$Monitor, [string]$Edge)
    switch ($Edge) {
    'top' {
        return $Outer.Left -eq $Monitor.Left -and
            $Outer.Right -eq $Monitor.Right -and
            $Outer.Top -le $Monitor.Top -and
            $Outer.Bottom -ge $Monitor.Top
    }
    'bottom' {
        return $Outer.Left -eq $Monitor.Left -and
            $Outer.Right -eq $Monitor.Right -and
            $Outer.Top -le $Monitor.Bottom -and
            $Outer.Bottom -ge $Monitor.Bottom
    }
    'left' {
        return $Outer.Top -eq $Monitor.Top -and
            $Outer.Bottom -eq $Monitor.Bottom -and
            $Outer.Left -le $Monitor.Left -and
            $Outer.Right -ge $Monitor.Left
    }
    'right' {
        return $Outer.Top -eq $Monitor.Top -and
            $Outer.Bottom -eq $Monitor.Bottom -and
            $Outer.Left -le $Monitor.Right -and
            $Outer.Right -ge $Monitor.Right
    }
    default { return $false }
    }
}

function Test-WorkAreaReservesTaskbarEdge {
    param([object]$Monitor, [object]$Work, [string]$Edge)
    switch ($Edge) {
    'top' { return $Work.Top -gt $Monitor.Top }
    'bottom' { return $Work.Bottom -lt $Monitor.Bottom }
    'left' { return $Work.Left -gt $Monitor.Left }
    'right' { return $Work.Right -lt $Monitor.Right }
    default { return $true }
    }
}

function Resolve-LiveTaskbarRegions {
    param([object[]]$RawTaskbars, [object[]]$Monitors)

    $resolutionErrors = [Collections.Generic.List[string]]::new()
    $monitorByRect = @{}
    foreach ($monitorInput in @($Monitors)) {
        $monitorMap = Convert-ToKeyValueDictionary $monitorInput
        $rect = if ($null -ne $monitorMap -and
            $monitorMap.ContainsKey('rect')) {
            Convert-ToTaskbarCoordinates ([string]$monitorMap.rect)
        } else { $null }
        $work = if ($null -ne $monitorMap -and
            $monitorMap.ContainsKey('work')) {
            Convert-ToTaskbarCoordinates ([string]$monitorMap.work)
        } else { $null }
        if ($null -eq $rect -or $null -eq $work -or
            $rect.Left -ge $rect.Right -or $rect.Top -ge $rect.Bottom -or
            $work.Left -lt $rect.Left -or $work.Top -lt $rect.Top -or
            $work.Right -gt $rect.Right -or
            $work.Bottom -gt $rect.Bottom) {
            $resolutionErrors.Add('live monitor/work rectangle is invalid')
            continue
        }
        $key = Convert-TaskbarCoordinatesToText $rect
        if ($monitorByRect.ContainsKey($key)) {
            $existing = $monitorByRect[$key]
            if ((Convert-TaskbarCoordinatesToText $existing.Work) -ne
                (Convert-TaskbarCoordinatesToText $work)) {
                $resolutionErrors.Add(
                    "clone monitor $key has contradictory work rectangles")
            }
            $existing.Primary = [bool]$existing.Primary -or
                [bool]$monitorMap.primary
            continue
        }
        $monitorByRect[$key] = [pscustomobject]@{
            Rect = $rect
            Work = $work
            Primary = [bool]$monitorMap.primary
            RectText = $key
        }
    }
    $logicalMonitors = @($monitorByRect.Values)

    $resolved = [Collections.Generic.List[object]]::new()
    $rawIndex = 0
    foreach ($rawInput in @($RawTaskbars)) {
        ++$rawIndex
        $raw = Convert-ToKeyValueDictionary $rawInput
        $role = if ($null -ne $raw -and $raw.ContainsKey('class')) {
            [string]$raw.class
        } else { 'unknown' }
        $label = "live $role taskbar[$rawIndex]"
        $localErrors = [Collections.Generic.List[string]]::new()
        if ($null -eq $raw -or -not $raw.ContainsKey('outer_succeeded') -or
            -not [bool]$raw.outer_succeeded) {
            $localErrors.Add("$label outer rectangle query failed")
        }
        $rawSource = if ($null -ne $raw -and $raw.ContainsKey('source')) {
            [string]$raw.source
        } else { '' }
        $rawKind = if ($null -ne $raw -and $raw.ContainsKey('kind')) {
            [string]$raw.kind
        } else { '' }
        if (-not (Test-TaskbarRegionSourceKindPair $rawSource $rawKind)) {
            $localErrors.Add(
                "$label source/kind=$rawSource/$rawKind is not an approved Shell Region observation")
        }
        $nativeError = [uint64]0
        if ($null -eq $raw -or -not $raw.ContainsKey('error') -or
            -not [uint64]::TryParse(
                [string]$raw.error, [ref]$nativeError) -or
            $nativeError -ne 0) {
            $localErrors.Add("$label region query failed")
        }
        $outer = if ($null -ne $raw -and $raw.ContainsKey('outer')) {
            Convert-ToTaskbarCoordinates ([string]$raw.outer)
        } else { $null }
        $local = if ($null -ne $raw -and $raw.ContainsKey('local')) {
            Convert-ToTaskbarCoordinates ([string]$raw.local)
        } else { $null }
        if ($null -eq $outer -or $null -eq $local -or
            $outer.Left -ge $outer.Right -or $outer.Top -ge $outer.Bottom) {
            $localErrors.Add("$label has malformed geometry")
        }

        $rawEffective = $null
        $insetText = ''
        if ($null -ne $outer -and $null -ne $local -and
            $outer.Left -lt $outer.Right -and $outer.Top -lt $outer.Bottom) {
            $outerWidth = $outer.Right - $outer.Left
            $outerHeight = $outer.Bottom - $outer.Top
            if ($local.Left -lt 0 -or $local.Top -lt 0 -or
                $local.Right -le $local.Left -or
                $local.Bottom -le $local.Top -or
                $local.Right -gt $outerWidth -or
                $local.Bottom -gt $outerHeight) {
                $localErrors.Add("$label local region is outside its outer rectangle")
            } else {
                $rawEffective = [pscustomobject]@{
                    Left = $outer.Left + $local.Left
                    Top = $outer.Top + $local.Top
                    Right = $outer.Left + $local.Right
                    Bottom = $outer.Top + $local.Bottom
                }
                $insetText = '{0},{1},{2},{3}' -f
                    $local.Left, $local.Top,
                    ($outerWidth - $local.Right),
                    ($outerHeight - $local.Bottom)
                if ($raw.ContainsKey('raw_effective') -and
                    [string]$raw.raw_effective -ne
                        (Convert-TaskbarCoordinatesToText $rawEffective)) {
                    $localErrors.Add("$label raw effective rectangle changed")
                }
                if ($raw.ContainsKey('inset') -and
                    [string]$raw.inset -ne $insetText) {
                    $localErrors.Add("$label inset is inconsistent")
                }
                if ($rawKind -eq 'implicit_rect' -and
                    ($local.Left -ne 0 -or $local.Top -ne 0 -or
                     $local.Right -ne $outerWidth -or
                     $local.Bottom -ne $outerHeight)) {
                    $localErrors.Add(
                        "$label implicit Region is not the complete local outer rectangle")
                }
            }
        }

        $carrier = '0'
        $edge = 'none'
        $effectiveText = '0,0,0,0'
        $ownerRect = ''
        $ownerPrimary = $false
        $autoHideState = 'unknown'
        $snowSurface = 'unavailable'
        if ($null -ne $rawEffective) {
            $candidates = [Collections.Generic.List[object]]::new()
            $positiveIntersectionCount = 0
            $invalidIntersection = $false
            foreach ($monitor in $logicalMonitors) {
                $fragment = [pscustomobject]@{
                    Left = [math]::Max($rawEffective.Left, $monitor.Rect.Left)
                    Top = [math]::Max($rawEffective.Top, $monitor.Rect.Top)
                    Right = [math]::Min($rawEffective.Right, $monitor.Rect.Right)
                    Bottom = [math]::Min($rawEffective.Bottom, $monitor.Rect.Bottom)
                }
                $hasIntersection =
                    $fragment.Left -lt $fragment.Right -and
                    $fragment.Top -lt $fragment.Bottom
                if ($hasIntersection) {
                    ++$positiveIntersectionCount
                    $candidateEdge =
                        Get-TaskbarFragmentEdge $fragment $monitor.Rect
                    if ($candidateEdge -eq 'none' -or
                        -not (Test-OuterSupportsTaskbarEdge `
                            $outer $monitor.Rect $candidateEdge)) {
                        $invalidIntersection = $true
                        continue
                    }
                } else {
                    $candidateEdge = Get-WhollyOffscreenTaskbarEdge `
                        $outer $rawEffective $monitor.Rect
                    if ($candidateEdge -eq 'none') { continue }
                }

                $candidates.Add([pscustomobject]@{
                    Monitor = $monitor
                    Edge = $candidateEdge
                    HasCarrier = [bool]$hasIntersection
                    Fragment = $fragment
                    Reserved = -not $hasIntersection -and
                        (Test-WorkAreaReservesTaskbarEdge `
                            $monitor.Rect $monitor.Work $candidateEdge)
                })
            }
            if ($positiveIntersectionCount -gt 1 -or
                $candidates.Count -gt 1) {
                $localErrors.Add("$label maps to multiple displays")
            }
            if ($invalidIntersection) {
                $localErrors.Add("$label is not supported by one full-span edge")
            }
            if ($candidates.Count -eq 0) {
                $localErrors.Add("$label has no display-edge owner")
            }
            if ($positiveIntersectionCount -le 1 -and
                $candidates.Count -eq 1 -and -not $invalidIntersection) {
                $match = $candidates[0]
                if ($match.Reserved) {
                    $localErrors.Add(
                        "$label is offdesktop on a reserved work-area edge")
                } else {
                    $carrier = if ($match.HasCarrier) { '1' } else { '0' }
                    $edge = [string]$match.Edge
                    if ($match.HasCarrier) {
                        $effectiveText =
                            Convert-TaskbarCoordinatesToText $match.Fragment
                    } else {
                        $effectiveText = '0,0,0,0'
                    }
                    $ownerRect = [string]$match.Monitor.RectText
                    $ownerPrimary = [bool]$match.Monitor.Primary

                    if ($raw.ContainsKey('auto_hide_state')) {
                        $autoHideState = [string]$raw.auto_hide_state
                    } elseif ($raw.ContainsKey('handle')) {
                        $rawWindow = [int64]0
                        $edgeValue = switch ($edge) {
                            'left' { 0 }
                            'top' { 1 }
                            'right' { 2 }
                            'bottom' { 3 }
                            default { -1 }
                        }
                        if ($edgeValue -ge 0 -and
                            [int64]::TryParse(
                                [string]$raw.handle, [ref]$rawWindow)) {
                            $autoHideState =
                                [YukiM3Probe]::TaskbarAutoHideState(
                                    $rawWindow, [uint32]$edgeValue,
                                    [int]$match.Monitor.Rect.Left,
                                    [int]$match.Monitor.Rect.Top,
                                    [int]$match.Monitor.Rect.Right,
                                    [int]$match.Monitor.Rect.Bottom)
                        }
                    }

                    $nominalThickness = if ($edge -in @('top', 'bottom')) {
                        $local.Bottom - $local.Top
                    } else {
                        $local.Right - $local.Left
                    }
                    $visibleThickness = if ($edge -in @('top', 'bottom')) {
                        $match.Fragment.Bottom - $match.Fragment.Top
                    } else {
                        $match.Fragment.Right - $match.Fragment.Left
                    }
                    $fullyExposed = $match.HasCarrier -and
                        $nominalThickness -gt 2 -and
                        $visibleThickness -gt 0 -and
                        $visibleThickness -le ($nominalThickness + 2) -and
                        ($visibleThickness + 2) -ge $nominalThickness
                    if ($fullyExposed -and $autoHideState -eq 'fixed') {
                        $snowSurface = 'fixed_visible'
                    } elseif ($fullyExposed -and
                        $autoHideState -eq 'registered') {
                        $snowSurface = 'autohide_exposed'
                    }
                }
            }
        }
        if ($role -eq 'primary' -and -not $ownerPrimary) {
            $localErrors.Add("$label is not owned by the primary display")
        }
        foreach ($localError in $localErrors) {
            $resolutionErrors.Add([string]$localError)
        }
        $resolved.Add([pscustomobject]@{
            class = $role
            outer = if ($null -ne $outer) {
                Convert-TaskbarCoordinatesToText $outer
            } else { '' }
            local = if ($null -ne $local) {
                Convert-TaskbarCoordinatesToText $local
            } else { '' }
            raw_effective = if ($null -ne $rawEffective) {
                Convert-TaskbarCoordinatesToText $rawEffective
            } else { '' }
            effective = $effectiveText
            inset = $insetText
            kind = if ($null -ne $raw -and $raw.ContainsKey('kind')) {
                [string]$raw.kind
            } else { '' }
            source = $rawSource
            error = if ($null -ne $raw -and $raw.ContainsKey('error')) {
                [string]$raw.error
            } else { '' }
            carrier = $carrier
            edge = $edge
            auto_hide_state = $autoHideState
            snow_surface = $snowSurface
            owner_rect = $ownerRect
            owner_primary = $ownerPrimary
            outer_succeeded = $null -ne $raw -and
                $raw.ContainsKey('outer_succeeded') -and
                [bool]$raw.outer_succeeded
            valid = $localErrors.Count -eq 0
        })
    }
    return [pscustomobject]@{
        Records = @($resolved)
        Errors = @($resolutionErrors)
    }
}

function Get-TaskbarRegionRecordErrors {
    param(
        [object]$Record,
        [string]$Label,
        [bool]$RequireOuterSucceeded
    )

    $recordMap = Convert-ToKeyValueDictionary $Record
    $recordErrors = [Collections.Generic.List[string]]::new()
    foreach ($requiredKey in @(
        'class', 'outer', 'local', 'effective', 'inset', 'source', 'kind', 'error',
        'carrier', 'edge', 'snow_surface')) {
        if ($null -eq $recordMap -or
            -not $recordMap.ContainsKey($requiredKey)) {
            $recordErrors.Add("$Label missing $requiredKey")
        }
    }
    if ($null -eq $recordMap) { return @($recordErrors) }
    if ($RequireOuterSucceeded -and
        (-not $recordMap.ContainsKey('outer_succeeded') -or
         -not [bool]$recordMap.outer_succeeded)) {
        $recordErrors.Add("$Label outer rectangle query failed")
    }
    if ($RequireOuterSucceeded -and
        $recordMap.ContainsKey('valid') -and
        -not [bool]$recordMap.valid) {
        $recordErrors.Add("$Label did not form a valid taskbar observation")
    }
    if ($recordMap.ContainsKey('class') -and
        [string]$recordMap.class -notin @('primary', 'secondary')) {
        $recordErrors.Add("$Label class=$($recordMap.class)")
    }
    if ($recordMap.ContainsKey('source') -and
        $recordMap.ContainsKey('kind') -and
        -not (Test-TaskbarRegionSourceKindPair `
            ([string]$recordMap.source) ([string]$recordMap.kind))) {
        $recordErrors.Add(
            "$Label source/kind=$($recordMap.source)/$($recordMap.kind)")
    }
    if ($recordMap.ContainsKey('error')) {
        $regionError = [uint64]0
        if (-not [uint64]::TryParse(
                [string]$recordMap.error, [ref]$regionError) -or
            $regionError -ne 0) {
            $recordErrors.Add("$Label error=$($recordMap.error), expected=0")
        }
    }
    $carrier = [uint64]2
    $carrierText = if ($recordMap.ContainsKey('carrier')) {
        [string]$recordMap.carrier
    } else { '' }
    if (-not $recordMap.ContainsKey('carrier') -or
        -not [uint64]::TryParse(
            $carrierText, [ref]$carrier) -or
        $carrier -gt 1) {
        $recordErrors.Add("$Label carrier=$carrierText")
    }
    $edgeText = if ($recordMap.ContainsKey('edge')) {
        [string]$recordMap.edge
    } else { '' }
    if ($edgeText -notin @('top', 'bottom', 'left', 'right')) {
        $recordErrors.Add("$Label edge=$edgeText")
    }
    $snowSurfaceText = if ($recordMap.ContainsKey('snow_surface')) {
        [string]$recordMap.snow_surface
    } else { '' }
    if ($snowSurfaceText -notin @(
            'unavailable', 'fixed_visible', 'autohide_exposed')) {
        $recordErrors.Add("$Label snow_surface=$snowSurfaceText")
    }
    if ($snowSurfaceText -ne 'unavailable' -and $carrier -ne 1) {
        $recordErrors.Add(
            "$Label snow_surface=$snowSurfaceText has no raw carrier")
    }
    if ($recordMap.ContainsKey('auto_hide_state')) {
        $autoHideState = [string]$recordMap.auto_hide_state
        if ($autoHideState -notin @('unknown', 'fixed', 'registered')) {
            $recordErrors.Add("$Label auto_hide_state=$autoHideState")
        } elseif (($snowSurfaceText -eq 'fixed_visible' -and
                   $autoHideState -ne 'fixed') -or
                  ($snowSurfaceText -eq 'autohide_exposed' -and
                   $autoHideState -ne 'registered')) {
            $recordErrors.Add(
                "$Label snow_surface=$snowSurfaceText contradicts auto_hide_state=$autoHideState")
        }
    }
    if ($recordMap.ContainsKey('display')) {
        $display = [uint64]0
        if (-not [uint64]::TryParse(
                [string]$recordMap.display, [ref]$display) -or
            $display -eq 0) {
            $recordErrors.Add("$Label display=$($recordMap.display)")
        }
    }

    if (-not $recordMap.ContainsKey('outer') -or
        -not $recordMap.ContainsKey('local') -or
        -not $recordMap.ContainsKey('effective') -or
        -not $recordMap.ContainsKey('inset')) {
        return @($recordErrors)
    }
    $outer = Convert-ToTaskbarCoordinates ([string]$recordMap.outer)
    $local = Convert-ToTaskbarCoordinates ([string]$recordMap.local)
    $effective = Convert-ToTaskbarCoordinates ([string]$recordMap.effective)
    $inset = Convert-ToTaskbarCoordinates ([string]$recordMap.inset)
    if ($null -eq $outer -or $null -eq $local -or
        $null -eq $effective -or $null -eq $inset) {
        $recordErrors.Add("$Label contains malformed rectangle coordinates")
        return @($recordErrors)
    }

    $outerWidth = $outer.Right - $outer.Left
    $outerHeight = $outer.Bottom - $outer.Top
    if ($outerWidth -le 0 -or $outerHeight -le 0 -or
        $local.Left -lt 0 -or $local.Top -lt 0 -or
        $local.Right -le $local.Left -or $local.Bottom -le $local.Top -or
        $local.Right -gt $outerWidth -or
        $local.Bottom -gt $outerHeight) {
        $recordErrors.Add("$Label local region is outside its outer rectangle")
        return @($recordErrors)
    }
    if ([string]$recordMap.kind -eq 'implicit_rect' -and
        ($local.Left -ne 0 -or $local.Top -ne 0 -or
         $local.Right -ne $outerWidth -or
         $local.Bottom -ne $outerHeight)) {
        $recordErrors.Add(
            "$Label implicit Region is not the complete local outer rectangle")
    }

    $rawEffective = [pscustomobject]@{
        Left = $outer.Left + $local.Left
        Top = $outer.Top + $local.Top
        Right = $outer.Left + $local.Right
        Bottom = $outer.Top + $local.Bottom
    }
    $expectedRawEffective = '{0},{1},{2},{3}' -f
        ($outer.Left + $local.Left), ($outer.Top + $local.Top),
        ($outer.Left + $local.Right), ($outer.Top + $local.Bottom)
    $expectedInset = '{0},{1},{2},{3}' -f
        $local.Left, $local.Top,
        ($outerWidth - $local.Right), ($outerHeight - $local.Bottom)
    if ($recordMap.ContainsKey('raw_effective') -and
        [string]$recordMap.raw_effective -ne $expectedRawEffective) {
        $recordErrors.Add("$Label raw effective rectangle is inconsistent")
    }
    if ($carrier -eq 1) {
        if ($effective.Left -ge $effective.Right -or
            $effective.Top -ge $effective.Bottom -or
            $effective.Left -lt $rawEffective.Left -or
            $effective.Top -lt $rawEffective.Top -or
            $effective.Right -gt $rawEffective.Right -or
            $effective.Bottom -gt $rawEffective.Bottom) {
            $recordErrors.Add(
                "$Label visible carrier is outside its raw region")
        }
    } elseif ($carrier -eq 0 -and
        ($effective.Left -ne 0 -or $effective.Top -ne 0 -or
         $effective.Right -ne 0 -or $effective.Bottom -ne 0)) {
        $recordErrors.Add(
            "$Label no-carrier observation has a nonempty effective rectangle")
    }
    if ($snowSurfaceText -ne 'unavailable') {
        $nominalThickness = if ($edgeText -in @('top', 'bottom')) {
            $local.Bottom - $local.Top
        } else {
            $local.Right - $local.Left
        }
        $visibleThickness = if ($edgeText -in @('top', 'bottom')) {
            $effective.Bottom - $effective.Top
        } else {
            $effective.Right - $effective.Left
        }
        if ($nominalThickness -le 2 -or $visibleThickness -le 0 -or
            $visibleThickness -gt ($nominalThickness + 2) -or
            ($visibleThickness + 2) -lt $nominalThickness) {
            $recordErrors.Add(
                "$Label publishes a snow surface without full exposure")
        }
    }
    if ([string]$recordMap.inset -ne $expectedInset) {
        $recordErrors.Add("$Label inset is inconsistent")
    }
    return @($recordErrors)
}

function Select-TaskbarCarrierState {
    param(
        [object[]]$Lines,
        [string]$ExpectedSessionIdentity,
        [object]$ExpectedSequence,
        [datetime]$NotBeforeUtc
    )

    $selectionErrors = [Collections.Generic.List[string]]::new()
    $candidates = [Collections.Generic.List[object]]::new()
    $lineIndex = 0
    foreach ($line in @($Lines)) {
        ++$lineIndex
        $lineText = [string]$line
        if ($lineText -notmatch ' taskbar_carrier_state ') { continue }
        $values = Convert-ToKeyValueMap $lineText
        $label = "taskbar_carrier_state[$lineIndex]"

        if (-not $values.ContainsKey('session') -or
            [string]$values.session -ne $ExpectedSessionIdentity) {
            $selectionErrors.Add("$label belongs to another or malformed session")
            continue
        }
        $sequence = [uint64]0
        if (-not $values.ContainsKey('sequence') -or
            -not [uint64]::TryParse(
                [string]$values.sequence, [ref]$sequence)) {
            $selectionErrors.Add("$label has invalid sequence")
            continue
        }
        if ($null -eq $ExpectedSequence -or
            $sequence -ne [uint64]$ExpectedSequence -or
            -not (Test-LogLineAtOrAfter $lineText $NotBeforeUtc)) {
            continue
        }

        foreach ($requiredKey in @(
            'session', 'sequence', 'generation', 'status', 'source',
            'observed', 'taskbar_carriers', 'stale', 'error_carrier',
            'capture', 'failure', 'error')) {
            if (-not $values.ContainsKey($requiredKey)) {
                $selectionErrors.Add("$label missing $requiredKey")
            }
        }

        $numeric = @{}
        foreach ($key in @(
            'generation', 'observed', 'taskbar_carriers', 'stale',
            'error_carrier', 'capture', 'error')) {
            $parsed = [uint64]0
            if (-not $values.ContainsKey($key) -or
                -not [uint64]::TryParse(
                    [string]$values[$key], [ref]$parsed)) {
                $selectionErrors.Add("$label has invalid $key")
            } else {
                $numeric[$key] = $parsed
            }
        }
        if ($numeric.ContainsKey('generation') -and
            [uint64]$numeric.generation -eq 0) {
            $selectionErrors.Add("$label generation must be nonzero")
        }
        if ($numeric.ContainsKey('stale') -and
            [uint64]$numeric.stale -ne 0) {
            $selectionErrors.Add("$label stale=$($numeric.stale), expected=0")
        }
        if ($numeric.ContainsKey('error_carrier') -and
            [uint64]$numeric.error_carrier -gt 1) {
            $selectionErrors.Add(
                "$label error_carrier=$($numeric.error_carrier)")
        }
        if ($numeric.ContainsKey('observed') -and
            $numeric.ContainsKey('taskbar_carriers') -and
            [uint64]$numeric.taskbar_carriers -gt
                [uint64]$numeric.observed) {
            $selectionErrors.Add(
                "$label taskbar_carriers exceeds observed")
        }

        $status = if ($values.ContainsKey('status')) {
            [string]$values.status
        } else { '' }
        $source = if ($values.ContainsKey('source')) {
            [string]$values.source
        } else { '' }
        $failure = if ($values.ContainsKey('failure')) {
            [string]$values.failure
        } else { '' }
        if ($status -notin @('ready', 'pending', 'recovered')) {
            $selectionErrors.Add("$label status=$status")
        }
        if ($source -notin @('topology_commit', 'periodic')) {
            $selectionErrors.Add("$label source=$source")
        }
        if ($status -eq 'recovered' -and $source -ne 'periodic') {
            $selectionErrors.Add("$label recovered source=$source")
        }

        $hasAllSemanticFields =
            $numeric.ContainsKey('observed') -and
            $numeric.ContainsKey('taskbar_carriers') -and
            $numeric.ContainsKey('error_carrier') -and
            $numeric.ContainsKey('capture') -and
            $numeric.ContainsKey('error') -and
            -not [string]::IsNullOrEmpty($failure)
        if ($hasAllSemanticFields) {
            $errorCarrier = [uint64]$numeric.error_carrier
            $capture = [uint64]$numeric.capture
            $error = [uint64]$numeric.error
            $observed = [uint64]$numeric.observed
            $carrierCount = [uint64]$numeric.taskbar_carriers
            if ($status -in @('ready', 'recovered')) {
                if ($errorCarrier -ne 0 -or $capture -eq 0 -or
                    $failure -ne 'none' -or $error -ne 0) {
                    $selectionErrors.Add(
                        "$label $status state has inconsistent carrier health")
                }
            } elseif ($status -eq 'pending' -and $errorCarrier -eq 1) {
                if ($carrierCount -ne 0 -or $observed -ne 0 -or
                    $capture -ne 0 -or $failure -eq 'none' -or
                    $error -eq 0) {
                    $selectionErrors.Add(
                        "$label pending error-carrier state is inconsistent")
                }
            } elseif ($status -eq 'pending' -and $errorCarrier -eq 0) {
                if ($capture -eq 0 -or
                    $failure -notin @('continuity', 'primary_continuity') -or
                    $error -eq 0) {
                    $selectionErrors.Add(
                        "$label pending verified-carrier state is inconsistent")
                }
            }
        }

        $candidates.Add([pscustomobject]@{
            Values = $values
            RawStatus = $status
            SceneState = if ($status -eq 'pending') { 'pending' } else { 'ready' }
            RequiresRegion = $hasAllSemanticFields -and
                [uint64]$numeric.error_carrier -eq 0
            BindExactCapture = $status -eq 'recovered' -or
                ($status -eq 'ready' -and $source -eq 'periodic') -or
                ($status -eq 'pending' -and $hasAllSemanticFields -and
                 [uint64]$numeric.error_carrier -eq 0)
            Capture = if ($numeric.ContainsKey('capture')) {
                [uint64]$numeric.capture
            } else { $null }
            Utc = if ($lineText.Length -ge 23) {
                Convert-ToUtcTimestamp $lineText.Substring(0, 23)
            } else { $null }
            Line = $lineText
        })
    }

    if ($candidates.Count -eq 0) {
        $selectionErrors.Add(
            "no taskbar_carrier_state for session=$ExpectedSessionIdentity sequence=$ExpectedSequence")
        return [pscustomobject]@{
            State = $null
            Errors = @($selectionErrors)
        }
    }
    return [pscustomobject]@{
        State = $candidates[$candidates.Count - 1]
        Errors = @($selectionErrors)
    }
}

function Select-TaskbarRegionVerifiedBatch {
    param(
        [object[]]$Lines,
        [string]$ExpectedSessionIdentity,
        [bool]$NeedRefresh,
        [object]$ExpectedCapture
    )

    $selectionErrors = [Collections.Generic.List[string]]::new()
    $records = [Collections.Generic.List[object]]::new()
    $lineIndex = 0
    foreach ($line in @($Lines)) {
        ++$lineIndex
        $values = Convert-ToKeyValueMap ([string]$line)
        $label = "taskbar_region[$lineIndex]"
        foreach ($requiredKey in @(
            'session', 'capture', 'index', 'total', 'stage', 'context')) {
            if (-not $values.ContainsKey($requiredKey)) {
                $selectionErrors.Add("$label missing $requiredKey")
            }
        }
        if ($values.ContainsKey('session') -and
            [string]$values.session -ne $ExpectedSessionIdentity) {
            $selectionErrors.Add("$label belongs to another session")
        }
        if ($values.ContainsKey('stage') -and
            [string]$values.stage -ne 'verified') {
            $selectionErrors.Add("$label stage=$($values.stage), expected=verified")
        }
        if ($values.ContainsKey('context') -and
            [string]$values.context -notin @(
                'initial_pre_overlay', 'initial_pre_commit',
                'refresh_pre_overlay',
                'refresh_pre_commit', 'periodic')) {
            $selectionErrors.Add("$label context=$($values.context)")
        }

        $capture = [uint64]0
        $index = [uint64]0
        $total = [uint64]0
        $captureValid = $values.ContainsKey('capture') -and
            [uint64]::TryParse([string]$values.capture, [ref]$capture)
        $indexValid = $values.ContainsKey('index') -and
            [uint64]::TryParse([string]$values.index, [ref]$index)
        $totalValid = $values.ContainsKey('total') -and
            [uint64]::TryParse([string]$values.total, [ref]$total)
        if (-not $captureValid) { $selectionErrors.Add("$label invalid capture") }
        if (-not $indexValid) { $selectionErrors.Add("$label invalid index") }
        if (-not $totalValid) { $selectionErrors.Add("$label invalid total") }
        if ($totalValid -and $indexValid -and
            (($total -eq 0 -and $index -ne 0) -or
             ($total -gt 0 -and $index -ge $total))) {
            $selectionErrors.Add("$label index=$index is outside total=$total")
        }
        if ($totalValid -and $total -gt 4096) {
            $selectionErrors.Add("$label total=$total exceeds the probe bound")
        }

        if ($totalValid -and $total -gt 0) {
            foreach ($requiredKey in @(
                'source', 'class', 'outer', 'local', 'effective',
                'inset', 'kind', 'status', 'error', 'display',
                'carrier', 'edge', 'snow_surface')) {
                if (-not $values.ContainsKey($requiredKey)) {
                    $selectionErrors.Add("$label missing $requiredKey")
                }
            }
            if ($values.ContainsKey('source') -and
                $values.ContainsKey('kind') -and
                -not (Test-TaskbarRegionSourceKindPair `
                    ([string]$values.source) ([string]$values.kind))) {
                $selectionErrors.Add(
                    "$label source/kind=$($values.source)/$($values.kind)")
            }
            if ($values.ContainsKey('status') -and
                [string]$values.status -ne 'success') {
                $selectionErrors.Add("$label status=$($values.status), expected=success")
            }
            $regionError = [uint64]0
            if (-not $values.ContainsKey('error') -or
                -not [uint64]::TryParse(
                    [string]$values.error, [ref]$regionError) -or
                $regionError -ne 0) {
                $selectionErrors.Add("$label error must be zero")
            }
            $display = [uint64]0
            if (-not $values.ContainsKey('display') -or
                -not [uint64]::TryParse(
                    [string]$values.display, [ref]$display)) {
                $selectionErrors.Add("$label invalid display")
            }

            $normalized = @{
                class = if ($values.ContainsKey('class')) {
                    [string]$values.class
                } else { '' }
                outer = if ($values.ContainsKey('outer')) {
                    [string](Convert-ToTaskbarRectText $values.outer)
                } else { '' }
                local = if ($values.ContainsKey('local')) {
                    [string](Convert-ToTaskbarRectText $values.local)
                } else { '' }
                effective = if ($values.ContainsKey('effective')) {
                    [string](Convert-ToTaskbarRectText $values.effective)
                } else { '' }
                inset = if ($values.ContainsKey('inset')) {
                    [string](Convert-ToTaskbarInsetText $values.inset)
                } else { '' }
                kind = if ($values.ContainsKey('kind')) {
                    [string]$values.kind
                } else { '' }
                source = if ($values.ContainsKey('source')) {
                    [string]$values.source
                } else { '' }
                error = if ($values.ContainsKey('error')) {
                    [string]$values.error
                } else { '' }
                carrier = if ($values.ContainsKey('carrier')) {
                    [string]$values.carrier
                } else { '' }
                edge = if ($values.ContainsKey('edge')) {
                    [string]$values.edge
                } else { '' }
                snow_surface = if ($values.ContainsKey('snow_surface')) {
                    [string]$values.snow_surface
                } else { '' }
                display = if ($values.ContainsKey('display')) {
                    [string]$values.display
                } else { '' }
            }
            foreach ($regionContractError in @(
                Get-TaskbarRegionRecordErrors $normalized $label $false)) {
                if (-not [string]::IsNullOrWhiteSpace(
                        [string]$regionContractError)) {
                    $selectionErrors.Add([string]$regionContractError)
                }
            }
        } else {
            # A zero-taskbar desktop is represented by one total=0 marker.
            foreach ($requiredKey in @(
                'source', 'class', 'outer', 'local', 'effective',
                'inset', 'kind', 'status', 'error', 'display',
                'carrier', 'edge', 'snow_surface')) {
                if (-not $values.ContainsKey($requiredKey)) {
                    $selectionErrors.Add("$label empty marker missing $requiredKey")
                }
            }
            foreach ($field in @{
                source = 'none'
                class = 'none'
                outer = '(0,0)-(0,0)'
                local = '(0,0)-(0,0)'
                effective = '(0,0)-(0,0)'
                inset = '(0,0,0,0)'
                kind = 'none'
                status = 'empty'
                error = '0'
                display = '0'
                carrier = '0'
                edge = 'none'
                snow_surface = 'unavailable'
            }.GetEnumerator()) {
                if ($values.ContainsKey([string]$field.Key) -and
                    [string]$values[[string]$field.Key] -ne
                        [string]$field.Value) {
                    $selectionErrors.Add(
                        "$label empty marker $($field.Key)=$($values[[string]$field.Key])")
                }
            }
        }
        if ($values.ContainsKey('status') -and
            [string]$values.status -notin @('success', 'empty')) {
            $selectionErrors.Add("$label status=$($values.status)")
        }

        if ($captureValid -and $indexValid -and $totalValid -and
            $values.ContainsKey('session') -and
            $values.ContainsKey('stage') -and
            $values.ContainsKey('context')) {
            $records.Add([pscustomobject]@{
                Capture = $capture
                Index = $index
                Total = $total
                Context = [string]$values.context
                Line = [string]$line
            })
        }
    }

    $allowedContexts = if ($NeedRefresh) {
        @('refresh_pre_commit', 'periodic')
    } else {
        @('initial_pre_overlay', 'initial_pre_commit', 'periodic')
    }
    $eligible = @($records | Where-Object {
        $_.Context -in $allowedContexts -and
        ($null -eq $ExpectedCapture -or
         [uint64]$_.Capture -eq [uint64]$ExpectedCapture)
    })
    if ($eligible.Count -eq 0) {
        if ($null -ne $Lines -and $Lines.Length -gt 0) {
            $selectionErrors.Add(
                "no verified taskbar batch for context=$($allowedContexts -join '|') capture=$ExpectedCapture")
        }
        return [pscustomobject]@{
            Lines = @()
            EmptyBatch = $false
            Capture = $null
            Context = $null
            Errors = @($selectionErrors)
        }
    }

    $latestCapture = [uint64]($eligible |
        Measure-Object -Property Capture -Maximum).Maximum
    $latest = @($eligible | Where-Object {
        [uint64]$_.Capture -eq $latestCapture
    })
    $contexts = @($latest | ForEach-Object Context | Sort-Object -Unique)
    if ($contexts.Count -ne 1) {
        $selectionErrors.Add(
            "taskbar capture=$latestCapture has multiple eligible contexts")
    }
    $context = if ($contexts.Count -gt 0) { [string]$contexts[-1] } else { $null }
    $batch = @($latest | Where-Object { $_.Context -eq $context })
    $totals = @($batch | ForEach-Object Total | Sort-Object -Unique)
    if ($totals.Count -ne 1) {
        $selectionErrors.Add(
            "taskbar capture=$latestCapture has inconsistent total values")
        $total = [uint64]0
    } else {
        $total = [uint64]$totals[0]
    }
    $indexes = @($batch | ForEach-Object Index)
    $uniqueIndexes = @($indexes | Sort-Object -Unique)
    if ($uniqueIndexes.Count -ne $indexes.Count) {
        $selectionErrors.Add(
            "taskbar capture=$latestCapture has duplicate indexes")
    }
    if ($total -eq 0) {
        if ($batch.Count -ne 1 -or $uniqueIndexes.Count -ne 1 -or
            [uint64]$uniqueIndexes[0] -ne 0) {
            $selectionErrors.Add(
                "taskbar capture=$latestCapture has an invalid total=0 marker")
        }
    } elseif ($total -le 4096) {
        if ([uint64]$batch.Count -ne $total) {
            $selectionErrors.Add(
                "taskbar capture=$latestCapture has $($batch.Count)/$total rows")
        }
        for ($expectedIndex = [uint64]0;
             $expectedIndex -lt $total; ++$expectedIndex) {
            if ($uniqueIndexes -notcontains $expectedIndex) {
                $selectionErrors.Add(
                    "taskbar capture=$latestCapture missing index=$expectedIndex")
            }
        }
    }

    return [pscustomobject]@{
        Lines = if ($total -eq 0) { @() } else {
            @($batch | Sort-Object Index | ForEach-Object Line)
        }
        EmptyBatch = $total -eq 0
        Capture = $latestCapture
        Context = $context
        Errors = @($selectionErrors)
    }
}

function Select-BoundTaskbarRegionVerifiedBatch {
    param(
        [object[]]$Lines,
        [string]$ExpectedSessionIdentity,
        [datetime]$SinceUtc,
        [bool]$NeedRefresh,
        [object]$RefreshSelection,
        [object]$ExpectedCapture
    )

    # A refresh probe may use the post-commit periodic observation that sees a
    # Shell taskbar created shortly after its monitor. It must not admit a row
    # from before the committed+settled refresh selected by its sequence
    # watermark.
    $taskbarCandidates = @()
    $taskbarNotBeforeUtc = $SinceUtc
    $hasBoundRefresh = $null -ne $RefreshSelection -and
        $null -ne $RefreshSelection.Refresh -and
        $null -ne $RefreshSelection.Settled -and
        $null -ne $RefreshSelection.RefreshUtc
    if (-not $NeedRefresh -or $hasBoundRefresh) {
        if ($NeedRefresh) {
            $taskbarNotBeforeUtc = [datetime]$RefreshSelection.RefreshUtc
        }
        $taskbarCandidates = @($Lines | Where-Object {
            $_ -match ' taskbar_region ' -and
            (Test-LogLineAtOrAfter $_ $taskbarNotBeforeUtc)
        })
    }

    return Select-TaskbarRegionVerifiedBatch `
        $taskbarCandidates $ExpectedSessionIdentity $NeedRefresh `
        $ExpectedCapture
}

function Get-TaskbarRegionContractErrors {
    param(
        [object[]]$LiveTaskbars,
        [object[]]$LogLines,
        [bool]$RequireLogEvidence,
        [bool]$EmptyBatch
    )

    $contractErrors = [Collections.Generic.List[string]]::new()
    $liveByKey = @{}
    foreach ($liveInput in @($LiveTaskbars)) {
        $live = Convert-ToKeyValueDictionary $liveInput
        $label = "live taskbar"
        if ($null -ne $live -and $live.ContainsKey('class')) {
            $label = "live $($live.class) taskbar"
        }
        foreach ($recordError in @(Get-TaskbarRegionRecordErrors `
            $live $label $true)) {
            if (-not [string]::IsNullOrWhiteSpace([string]$recordError)) {
                $contractErrors.Add([string]$recordError)
            }
        }
        if ($null -eq $live -or -not $live.ContainsKey('class') -or
            -not $live.ContainsKey('outer')) {
            continue
        }
        $key = "$($live.class)|$($live.outer)"
        if ($liveByKey.ContainsKey($key)) {
            $contractErrors.Add("duplicate live taskbar $key")
        } else {
            $liveByKey[$key] = $live
        }
    }
    $liveOwners = @{}
    $liveEffective = @{}
    foreach ($key in @($liveByKey.Keys)) {
        $live = $liveByKey[$key]
        if ($live.ContainsKey('owner_rect') -and
            -not [string]::IsNullOrEmpty([string]$live.owner_rect)) {
            $owner = [string]$live.owner_rect
            if ($liveOwners.ContainsKey($owner) -and
                [string]$liveOwners[$owner] -ne [string]$key) {
                $contractErrors.Add(
                    "live taskbars $($liveOwners[$owner]) and $key share display $owner")
            } else {
                $liveOwners[$owner] = $key
            }
        }
        if ($live.ContainsKey('carrier') -and
            [string]$live.carrier -eq '1' -and
            $live.ContainsKey('effective')) {
            $effectiveKey = [string]$live.effective
            if ($liveEffective.ContainsKey($effectiveKey) -and
                [string]$liveEffective[$effectiveKey] -ne [string]$key) {
                $contractErrors.Add(
                    "live taskbars $($liveEffective[$effectiveKey]) and $key share effective carrier $effectiveKey")
            } else {
                $liveEffective[$effectiveKey] = $key
            }
        }
    }

    if (-not $RequireLogEvidence) {
        return @($contractErrors)
    }
    if ($EmptyBatch) {
        if ($liveByKey.Count -ne 0) {
            $contractErrors.Add(
                'taskbar_region reports total=0 but live taskbars exist')
        }
        return @($contractErrors)
    }
    if ($null -eq $LogLines -or $LogLines.Length -eq 0) {
        $contractErrors.Add('no taskbar_region log evidence in operation window')
        return @($contractErrors)
    }

    $loggedByKey = @{}
    $lineIndex = 0
    foreach ($line in @($LogLines)) {
        ++$lineIndex
        $values = Convert-ToKeyValueMap ([string]$line)
        $label = "taskbar_region[$lineIndex]"
        foreach ($requiredKey in @(
            'source', 'class', 'outer', 'local', 'effective',
            'inset', 'kind', 'error', 'carrier', 'edge', 'snow_surface',
            'display')) {
            if (-not $values.ContainsKey($requiredKey)) {
                $contractErrors.Add("$label missing $requiredKey")
            }
        }
        if ($values.ContainsKey('source') -and
            $values.ContainsKey('kind') -and
            -not (Test-TaskbarRegionSourceKindPair `
                ([string]$values.source) ([string]$values.kind))) {
            $contractErrors.Add(
                "$label source/kind=$($values.source)/$($values.kind)")
        }

        $outer = if ($values.ContainsKey('outer')) {
            Convert-ToTaskbarRectText ([string]$values.outer)
        } else { $null }
        $local = if ($values.ContainsKey('local')) {
            Convert-ToTaskbarRectText ([string]$values.local)
        } else { $null }
        $effective = if ($values.ContainsKey('effective')) {
            Convert-ToTaskbarRectText ([string]$values.effective)
        } else { $null }
        $inset = if ($values.ContainsKey('inset')) {
            Convert-ToTaskbarInsetText ([string]$values.inset)
        } else { $null }
        foreach ($entry in @(
            @('outer', $outer), @('local', $local),
            @('effective', $effective), @('inset', $inset))) {
            if ($null -eq $entry[1]) {
                $contractErrors.Add("$label malformed $($entry[0])")
            }
        }

        $logged = @{
            class = if ($values.ContainsKey('class')) {
                [string]$values.class
            } else { '' }
            outer = [string]$outer
            local = [string]$local
            effective = [string]$effective
            inset = [string]$inset
            kind = if ($values.ContainsKey('kind')) {
                [string]$values.kind
            } else { '' }
            source = if ($values.ContainsKey('source')) {
                [string]$values.source
            } else { '' }
            error = if ($values.ContainsKey('error')) {
                [string]$values.error
            } else { '' }
            carrier = if ($values.ContainsKey('carrier')) {
                [string]$values.carrier
            } else { '' }
            edge = if ($values.ContainsKey('edge')) {
                [string]$values.edge
            } else { '' }
            snow_surface = if ($values.ContainsKey('snow_surface')) {
                [string]$values.snow_surface
            } else { '' }
            display = if ($values.ContainsKey('display')) {
                [string]$values.display
            } else { '' }
        }
        foreach ($recordError in @(Get-TaskbarRegionRecordErrors `
            $logged $label $false)) {
            if (-not [string]::IsNullOrWhiteSpace([string]$recordError)) {
                $contractErrors.Add([string]$recordError)
            }
        }
        $key = "$($logged.class)|$($logged.outer)"
        if ($loggedByKey.ContainsKey($key)) {
            $contractErrors.Add("duplicate logged taskbar $key")
        } else {
            $loggedByKey[$key] = $logged
        }
    }
    $loggedDisplays = @{}
    $loggedEffective = @{}
    foreach ($key in @($loggedByKey.Keys)) {
        $logged = $loggedByKey[$key]
        $display = [string]$logged.display
        if ($loggedDisplays.ContainsKey($display) -and
            [string]$loggedDisplays[$display] -ne [string]$key) {
            $contractErrors.Add(
                "taskbar_region records $($loggedDisplays[$display]) and $key share display=$display")
        } else {
            $loggedDisplays[$display] = $key
        }
        if ([string]$logged.carrier -eq '1') {
            $effectiveKey = [string]$logged.effective
            if ($loggedEffective.ContainsKey($effectiveKey) -and
                [string]$loggedEffective[$effectiveKey] -ne [string]$key) {
                $contractErrors.Add(
                    "taskbar_region records $($loggedEffective[$effectiveKey]) and $key share effective carrier $effectiveKey")
            } else {
                $loggedEffective[$effectiveKey] = $key
            }
        }
    }

    foreach ($key in @($liveByKey.Keys)) {
        if (-not $loggedByKey.ContainsKey($key)) {
            $contractErrors.Add("missing taskbar_region for live $key")
            continue
        }
        $live = $liveByKey[$key]
        $logged = $loggedByKey[$key]
        foreach ($field in @(
            'local', 'effective', 'inset', 'source', 'kind', 'error',
            'carrier', 'edge', 'snow_surface')) {
            if ([string]$live[$field] -ne [string]$logged[$field]) {
                $contractErrors.Add(
                    "taskbar_region $key $field does not match live region")
            }
        }
    }
    foreach ($key in @($loggedByKey.Keys)) {
        if (-not $liveByKey.ContainsKey($key)) {
            $contractErrors.Add("taskbar_region has no live taskbar $key")
        }
    }
    return @($contractErrors)
}

function Get-TaskbarCarrierRegionErrors {
    param(
        [object]$CarrierState,
        [object[]]$RegionLines,
        [bool]$EmptyBatch,
        [object]$RegionCapture
    )

    $contractErrors = [Collections.Generic.List[string]]::new()
    if ($null -eq $CarrierState -or
        -not [bool]$CarrierState.RequiresRegion) {
        return @($contractErrors)
    }
    $values = Convert-ToKeyValueDictionary $CarrierState.Values
    if ($null -eq $values) {
        $contractErrors.Add('taskbar carrier state has no values')
        return @($contractErrors)
    }
    if ($null -eq $RegionCapture) {
        $contractErrors.Add('taskbar carrier has no bound Region capture')
    } elseif ([bool]$CarrierState.BindExactCapture -and
              [uint64]$RegionCapture -ne [uint64]$CarrierState.Capture) {
        $contractErrors.Add(
            "taskbar carrier capture=$($CarrierState.Capture) was not selected")
    }

    $observed = if ($EmptyBatch) { [uint64]0 } else {
        [uint64]@($RegionLines).Count
    }
    $carrierCount = [uint64]0
    foreach ($line in @($RegionLines)) {
        $row = Convert-ToKeyValueMap ([string]$line)
        if ($row.ContainsKey('snow_surface') -and
            [string]$row.snow_surface -in @(
                'fixed_visible', 'autohide_exposed')) {
            ++$carrierCount
        }
    }
    if ($values.ContainsKey('observed') -and
        $observed -ne [uint64]$values.observed) {
        $contractErrors.Add(
            "taskbar carrier observed=$($values.observed), Region rows=$observed")
    }
    if ($values.ContainsKey('taskbar_carriers') -and
        $carrierCount -ne [uint64]$values.taskbar_carriers) {
        $contractErrors.Add(
            "taskbar carriers=$($values.taskbar_carriers), Region carriers=$carrierCount")
    }
    return @($contractErrors)
}

function Get-TopologyEpochContractErrors {
    param(
        [object]$Values,
        [string]$RecordName,
        [bool]$RequireFields
    )

    $valuesMap = Convert-ToKeyValueDictionary $Values
    $contractErrors = [Collections.Generic.List[string]]::new()
    foreach ($key in @('scene_epoch_valid', 'taskbar_observed', 'mismatch')) {
        if ($null -eq $valuesMap -or -not $valuesMap.ContainsKey($key)) {
            if ($RequireFields) {
                $contractErrors.Add("$RecordName missing $key")
            }
            continue
        }

        $parsed = [uint64]0
        if (-not [uint64]::TryParse([string]$valuesMap[$key], [ref]$parsed)) {
            $contractErrors.Add(
                "$RecordName $key=$($valuesMap[$key]) is not a non-negative integer")
            continue
        }
        if ($key -eq 'scene_epoch_valid' -and $parsed -ne 1) {
            $contractErrors.Add(
                "$RecordName scene_epoch_valid=$parsed, expected=1")
        }
    }
    return @($contractErrors)
}

function Get-TopologySettledRequiredKeys {
    return @(
        'session', 'sequence', 'initial', 'elapsed_ms', 'displays',
        'overlays', 'particles', 'invalid',
        'overlay_create', 'overlay_destroy', 'overlay_outstanding',
        'factory_create', 'factory_release', 'factory_outstanding',
        'target_create', 'target_release', 'target_outstanding',
        'bitmap_create', 'bitmap_release', 'bitmap_outstanding',
        'retry_pending', 'scene_epoch_valid', 'taskbar_observed', 'mismatch',
        'taskbar_state'
    )
}

function Get-TopologySettledHealthErrors {
    param(
        [object]$Values,
        [int]$ExpectedParticles,
        [int]$ExpectedOverlays
    )

    $valuesMap = Convert-ToKeyValueDictionary $Values
    $healthErrors = [Collections.Generic.List[string]]::new()
    foreach ($requiredKey in @(Get-TopologySettledRequiredKeys)) {
        if ($null -eq $valuesMap -or
            -not $valuesMap.ContainsKey($requiredKey)) {
            $healthErrors.Add("m3_topology_settled missing $requiredKey")
        }
    }
    foreach ($contractError in @(Get-TopologyEpochContractErrors `
        $valuesMap 'm3_topology_settled' $false)) {
        $healthErrors.Add([string]$contractError)
    }
    if ($null -eq $valuesMap) {
        return @($healthErrors)
    }

    if ($valuesMap.ContainsKey('particles') -and
        [int]$valuesMap.particles -ne $ExpectedParticles) {
        $healthErrors.Add(
            "global particles=$($valuesMap.particles), expected=$ExpectedParticles")
    }
    if ($valuesMap.ContainsKey('invalid') -and
        [int]$valuesMap.invalid -ne 0) {
        $healthErrors.Add("invalid particles=$($valuesMap.invalid)")
    }
    if ($valuesMap.ContainsKey('retry_pending') -and
        [int]$valuesMap.retry_pending -ne 0) {
        $healthErrors.Add("baseline retry_pending=$($valuesMap.retry_pending)")
    }
    if ($valuesMap.ContainsKey('taskbar_state') -and
        [string]$valuesMap.taskbar_state -notin @('ready', 'pending')) {
        $healthErrors.Add(
            "baseline taskbar_state=$($valuesMap.taskbar_state)")
    }
    if ($valuesMap.ContainsKey('displays') -and
        $valuesMap.ContainsKey('overlays') -and
        ([int64]$valuesMap.displays -ne [int64]$valuesMap.overlays -or
         [int64]$valuesMap.overlays -ne $ExpectedOverlays)) {
        $healthErrors.Add('baseline displays/overlays/live count mismatch')
    }
    foreach ($resourcePrefix in @('overlay', 'factory', 'target', 'bitmap')) {
        $createKey = "${resourcePrefix}_create"
        $releaseKey = "${resourcePrefix}_release"
        $outstandingKey = "${resourcePrefix}_outstanding"
        if ($valuesMap.ContainsKey($createKey) -and
            $valuesMap.ContainsKey($releaseKey) -and
            $valuesMap.ContainsKey($outstandingKey) -and
            $valuesMap.ContainsKey('overlays')) {
            $calculatedOutstanding = [int64]$valuesMap[$createKey] -
                                     [int64]$valuesMap[$releaseKey]
            if ($calculatedOutstanding -ne [int64]$valuesMap.overlays -or
                [int64]$valuesMap[$outstandingKey] -ne
                    $calculatedOutstanding) {
                $healthErrors.Add(
                    "baseline $resourcePrefix resource algebra is inconsistent")
            }
        }
    }
    return @($healthErrors)
}

function Get-TopologyConvergenceTimings {
    param(
        [object]$Refresh,
        [object]$Settled,
        [object]$CarrierState,
        [object]$RefreshUtc
    )

    $refreshMap = Convert-ToKeyValueDictionary $Refresh
    $settledMap = Convert-ToKeyValueDictionary $Settled
    $overlayMilliseconds = $null
    $taskbarMilliseconds = $null
    if ($null -ne $refreshMap -and $null -ne $settledMap -and
        $refreshMap.ContainsKey('elapsed_ms') -and
        $settledMap.ContainsKey('elapsed_ms')) {
        $overlayMilliseconds = [int64]$refreshMap.elapsed_ms +
            [int64]$settledMap.elapsed_ms
    }
    if ($null -ne $refreshMap -and
        $refreshMap.ContainsKey('elapsed_ms') -and
        $null -ne $CarrierState -and
        [string]$CarrierState.SceneState -eq 'ready') {
        if ([string]$CarrierState.RawStatus -eq 'ready' -and
            [string]$CarrierState.Values.source -eq 'topology_commit') {
            $taskbarMilliseconds = [int64]$refreshMap.elapsed_ms
        } elseif ([string]$CarrierState.RawStatus -in @('ready', 'recovered') -and
                  [string]$CarrierState.Values.source -eq 'periodic' -and
                  $null -ne $CarrierState.Utc -and
                  $null -ne $RefreshUtc) {
            $operationStartUtc =
                ([datetime]$RefreshUtc).AddMilliseconds(
                    -[int64]$refreshMap.elapsed_ms)
            $taskbarMilliseconds = [int64][math]::Max(
                [double]0,
                [math]::Round(
                    (([datetime]$CarrierState.Utc) -
                     $operationStartUtc).TotalMilliseconds))
        }
    }
    return [pscustomobject]@{
        OverlayConvergenceMilliseconds = $overlayMilliseconds
        TaskbarReadyMilliseconds = $taskbarMilliseconds
    }
}

function Test-StructuredSessionMatch {
    param([string]$Line, [string]$ExpectedSessionIdentity)
    $values = Convert-ToKeyValueMap $Line
    return $values.ContainsKey('session') -and
           [string]$values.session -eq $ExpectedSessionIdentity
}

function Test-StructuredSequenceAfterWatermark {
    param(
        [string]$Line,
        [string]$ExpectedSessionIdentity,
        [uint64]$MinimumSequence
    )
    if (-not (Test-StructuredSessionMatch $Line $ExpectedSessionIdentity)) {
        return $false
    }
    $values = Convert-ToKeyValueMap $Line
    return $values.ContainsKey('sequence') -and
           [uint64]$values.sequence -gt $MinimumSequence
}

function Test-ProcessIdentityMatch {
    param(
        [object]$ExpectedIdentity,
        [object]$ActualIdentity,
        [int]$ExpectedProcessId
    )
    if ($null -eq $ExpectedIdentity -or $null -eq $ActualIdentity -or
        -not $ExpectedIdentity.PSObject.Properties['ProcessId'] -or
        -not $ExpectedIdentity.PSObject.Properties['StartUtc'] -or
        -not $ActualIdentity.PSObject.Properties['ProcessId'] -or
        -not $ActualIdentity.PSObject.Properties['StartUtc']) {
        return $false
    }
    try {
        $expectedStart = [datetime]::Parse(
            [string]$ExpectedIdentity.StartUtc).ToUniversalTime()
        $actualStart = [datetime]::Parse(
            [string]$ActualIdentity.StartUtc).ToUniversalTime()
        return [int]$ExpectedIdentity.ProcessId -eq $ExpectedProcessId -and
               [int]$ActualIdentity.ProcessId -eq $ExpectedProcessId -and
               $expectedStart -eq $actualStart
    } catch {
        return $false
    }
}

function Get-TargetProcessIdentity {
    $process = Get-Process -Id $ProcessId -ErrorAction Stop
    return [pscustomobject]@{
        ProcessId = [int]$process.Id
        ProcessName = [string]$process.ProcessName
        StartUtc = $process.StartTime.ToUniversalTime().ToString('o')
    }
}

function Read-SharedUtf8File {
    param([string]$Path)

    $sharing = [IO.FileShare]::ReadWrite -bor [IO.FileShare]::Delete
    $stream = [IO.File]::Open($Path, [IO.FileMode]::Open,
                              [IO.FileAccess]::Read, $sharing)
    try {
        $length = $stream.Length
        if ($length -gt [int]::MaxValue) {
            throw "log is too large for the live probe: $length bytes"
        }
        $bytes = New-Object byte[] ([int]$length)
        $read = 0
        while ($read -lt $bytes.Length) {
            $count = $stream.Read($bytes, $read, $bytes.Length - $read)
            if ($count -eq 0) { break }
            $read += $count
        }
        if ($read -ne $bytes.Length) {
            throw "short log read: expected=$($bytes.Length), actual=$read"
        }
        return [pscustomobject]@{
            Length = [int64]$length
            Bytes = $bytes
            Text = [Text.Encoding]::UTF8.GetString($bytes).TrimStart([char]0xFEFF)
        }
    }
    finally {
        $stream.Dispose()
    }
}

function Select-TopologyRefreshCandidate {
    param(
        [object[]]$RefreshLines,
        [object[]]$SettledLines,
        [bool]$AllowNoChange
    )

    $settledBySequence = @{}
    foreach ($line in @($SettledLines)) {
        $values = Convert-ToKeyValueMap ([string]$line)
        if ($values.ContainsKey('sequence')) {
            $settledBySequence[[string]([uint64]$values.sequence)] = $values
        }
    }

    $candidateRefresh = $null
    $candidateSettled = $null
    $candidateRefreshUtc = $null
    $latestQualifyingSequence = $null
    $terminalLines = [Collections.Generic.List[string]]::new()
    $lastStatus = $null
    foreach ($line in @($RefreshLines)) {
        $values = Convert-ToKeyValueMap ([string]$line)
        if ($values.ContainsKey('status')) {
            $lastStatus = [string]$values.status
            if ($lastStatus -eq 'terminal') {
                $terminalLines.Add([string]$line)
            }
        }
        if (-not $values.ContainsKey('sequence') -or
            -not $values.ContainsKey('status') -or
            -not $values.ContainsKey('initial') -or
            -not $values.ContainsKey('added') -or
            -not $values.ContainsKey('updated') -or
            -not $values.ContainsKey('removed') -or
            $values.status -ne 'committed' -or
            [int]$values.initial -ne 0) {
            continue
        }
        $hasChange = ([int64]$values.added + [int64]$values.updated +
                      [int64]$values.removed) -ne 0
        $sequenceKey = [string]([uint64]$values.sequence)
        if ($AllowNoChange -or $hasChange) {
            $latestQualifyingSequence = [uint64]$values.sequence
        }
        if (($AllowNoChange -or $hasChange) -and
            $settledBySequence.ContainsKey($sequenceKey)) {
            $candidateRefresh = $values
            $candidateSettled = $settledBySequence[$sequenceKey]
            $lineText = [string]$line
            $candidateRefreshUtc = if ($lineText.Length -ge 23) {
                Convert-ToUtcTimestamp $lineText.Substring(0, 23)
            } else { $null }
        }
    }

    return [pscustomobject]@{
        Refresh = $candidateRefresh
        Settled = $candidateSettled
        RefreshUtc = $candidateRefreshUtc
        TerminalLines = @($terminalLines)
        UnrecoveredRollback = $lastStatus -eq 'rolled_back'
        UnsettledChangeAfterCandidate =
            $null -ne $latestQualifyingSequence -and
            ($null -eq $candidateRefresh -or
             $latestQualifyingSequence -gt [uint64]$candidateRefresh.sequence)
        LastStatus = $lastStatus
    }
}

function Get-LogEvidence {
    param(
        [datetime]$SinceUtc,
        [datetime]$ProcessStartUtc,
        [string]$ExpectedSessionIdentity,
        [object]$MinimumByteOffset,
        [object]$MinimumRefreshSequence,
        [bool]$AllowSessionInheritance,
        [object]$TrustedSettledHealth,
        [bool]$NeedRefresh
    )

    $TrustedSettledHealth =
        Convert-ToKeyValueDictionary $TrustedSettledHealth

    $evidence = [ordered]@{
        Available = $false
        SessionFound = $false
        SessionInherited = $false
        SessionBoundToProcess = $false
        SessionMatchesExpected = $false
        SessionActive = $false
        WatermarkValid = $true
        WatermarkWrapped = $false
        FileLength = [int64]0
        SessionIdentity = $null
        SessionProcessId = $null
        StructuredSessionMismatchLines = @()
        RefreshLines = @()
        SettledLines = @()
        TaskbarRegionLines = @()
        TaskbarRegionEmptyBatch = $false
        TaskbarRegionCapture = $null
        TaskbarRegionContext = $null
        TaskbarRegionBatchErrors = @()
        TaskbarCarrierState = $null
        TaskbarCarrierErrors = @()
        TaskbarRegionRequired = $false
        TaskbarRegionExpectedCapture = $null
        OverlayReadyLines = @()
        StatsLines = @()
        LatestRefresh = $null
        LatestRefreshUtc = $null
        LatestSettled = $null
        LatestSessionSettled = $null
        HealthInherited = $false
        TerminalRefreshLines = @()
        UnrecoveredRollback = $false
        UnsettledChangeAfterCandidate = $false
        LastRefreshStatus = $null
        LatestStats = $null
        LatestSoak = $null
        LatestSessionEnd = $null
        SessionStartUtc = $null
        LastRefreshSequence = if ($null -ne $MinimumRefreshSequence) {
            [uint64]$MinimumRefreshSequence
        } else { [uint64]0 }
        Errors = @()
    }
    if ([string]::IsNullOrWhiteSpace($LogPath) -or -not (Test-Path -LiteralPath $LogPath -PathType Leaf)) {
        return [pscustomobject]$evidence
    }

    $evidence.Available = $true
    $file = Read-SharedUtf8File $LogPath
    $evidence.FileLength = $file.Length
    $lines = @($file.Text -split "`r?`n")
    $sessionIndex = -1
    for ($index = $lines.Count - 1; $index -ge 0; --$index) {
        if ($lines[$index] -match '^\d{4}-\d{2}-\d{2} .* session_start ') {
            $sessionIndex = $index
            break
        }
    }

    $sessionLines = @()
    if ($sessionIndex -ge 0) {
        $evidence.SessionFound = $true
        $sessionStartValues = Convert-ToKeyValueMap $lines[$sessionIndex]
        if ($sessionStartValues.ContainsKey('pid')) {
            $evidence.SessionProcessId = [int64]$sessionStartValues.pid
        }
        if ($sessionStartValues.ContainsKey('session')) {
            $evidence.SessionIdentity = [string]$sessionStartValues.session
        } elseif ($sessionStartValues.ContainsKey('session_id')) {
            $evidence.SessionIdentity = [string]$sessionStartValues.session_id
        }
        if ($lines[$sessionIndex].Length -ge 23) {
            $evidence.SessionStartUtc =
                Convert-ToUtcTimestamp $lines[$sessionIndex].Substring(0, 23)
        }
        $sessionLines = @($lines[$sessionIndex..($lines.Count - 1)])
        $evidence.SessionMatchesExpected =
            [string]::IsNullOrEmpty($ExpectedSessionIdentity) -or
            $evidence.SessionIdentity -eq $ExpectedSessionIdentity
        if ($null -ne $evidence.SessionStartUtc -and
            $null -ne $evidence.SessionProcessId) {
            $startDeltaSeconds =
                ($evidence.SessionStartUtc - $ProcessStartUtc).TotalSeconds
            $evidence.SessionBoundToProcess =
                $evidence.SessionProcessId -eq $ProcessId -and
                -not [string]::IsNullOrEmpty($evidence.SessionIdentity) -and
                $startDeltaSeconds -ge -2.0 -and
                $startDeltaSeconds -le 60.0
        }
        $sessionEnds = @($sessionLines | Where-Object {
            $_ -match ' session_end '
        })
        if ($sessionEnds.Count -gt 0) {
            $evidence.LatestSessionEnd =
                Convert-ToKeyValueMap $sessionEnds[-1]
        }
        $evidence.SessionActive = $sessionEnds.Count -eq 0
    } elseif ($AllowSessionInheritance -and
              -not [string]::IsNullOrEmpty($ExpectedSessionIdentity)) {
        # The live PID/start-time comparison is performed before this function
        # is called. A previously successful baseline may therefore bridge a
        # size-cap truncation that removed session_start from the same file.
        $evidence.SessionInherited = $true
        $evidence.SessionIdentity = $ExpectedSessionIdentity
        $evidence.SessionProcessId = [int64]$ProcessId
        $evidence.SessionStartUtc = $ProcessStartUtc
        $evidence.SessionMatchesExpected = $true
        $evidence.SessionBoundToProcess = $true
        $evidence.SessionActive = $true
        $sessionLines = @($lines)
    } else {
        return [pscustomobject]$evidence
    }

    # Machine-readable M3 records carry the session token. They remain safe to
    # consume after truncation; untagged records never establish identity.
    $sameSessionRefreshLines = [Collections.Generic.List[string]]::new()
    $sameSessionSettledLines = [Collections.Generic.List[string]]::new()
    $sessionMismatchLines = [Collections.Generic.List[string]]::new()
    foreach ($line in $sessionLines) {
        $isRefresh = $line -match ' m3_topology_refresh '
        $isSettled = $line -match ' m3_topology_settled '
        if (-not $isRefresh -and -not $isSettled) { continue }
        $values = Convert-ToKeyValueMap $line
        if (-not (Test-StructuredSessionMatch $line `
            ([string]$evidence.SessionIdentity))) {
            $sessionMismatchLines.Add([string]$line)
            continue
        }
        if ($isRefresh) {
            $sameSessionRefreshLines.Add([string]$line)
        } else {
            $sameSessionSettledLines.Add([string]$line)
        }
    }
    $evidence.StructuredSessionMismatchLines = @($sessionMismatchLines)

    $candidateLines = @($sessionLines)
    if ($null -ne $MinimumByteOffset) {
        $offset = [int64]$MinimumByteOffset
        if ($offset -lt 0) {
            $evidence.WatermarkValid = $false
            $candidateLines = @()
        } elseif ($offset -gt $file.Length) {
            # Byte offsets rewind when the capped log is truncated. A bound
            # session plus a monotonic sequence watermark replaces byte order
            # for structured refresh/settled evidence. Keep the current file
            # as the time-filtered candidate window so that a plain ERROR line
            # emitted after the operation began is still fatal.
            $evidence.WatermarkWrapped = $true
            $evidence.WatermarkValid =
                $AllowSessionInheritance -and
                $null -ne $MinimumRefreshSequence
            $candidateLines = @($sessionLines)
        } else {
            $tailLength = [int]($file.Length - $offset)
            if ($tailLength -eq 0) {
                $candidateLines = @()
            } else {
                $tailText = [Text.Encoding]::UTF8.GetString(
                    $file.Bytes, [int]$offset, $tailLength)
                $candidateLines = @($tailText -split "`r?`n")
            }
        }
    }

    $sinceLines = [Collections.Generic.List[string]]::new()
    foreach ($line in $candidateLines) {
        if ($line.Length -lt 23) { continue }
        $timestamp = Convert-ToUtcTimestamp $line.Substring(0, 23)
        if ($null -ne $timestamp -and $timestamp -ge $SinceUtc) {
            $sinceLines.Add($line)
        }
    }

    foreach ($line in @($sameSessionRefreshLines)) {
        $values = Convert-ToKeyValueMap $line
        if ($values.ContainsKey('sequence')) {
            $sequence = [uint64]$values.sequence
            if ($sequence -gt $evidence.LastRefreshSequence) {
                $evidence.LastRefreshSequence = $sequence
            }
        }
    }
    $currentSettledHealth = $null
    foreach ($line in @($sameSessionSettledLines)) {
        $values = Convert-ToKeyValueMap $line
        if ($values.ContainsKey('sequence') -and
            ($null -eq $currentSettledHealth -or
             [uint64]$values.sequence -ge
                 [uint64]$currentSettledHealth.sequence)) {
            $currentSettledHealth = $values
        }
    }
    $trustedHealthSequence = if ($null -ne $TrustedSettledHealth -and
        $TrustedSettledHealth.ContainsKey('sequence')) {
        [uint64]$TrustedSettledHealth.sequence
    } else { [uint64]0 }
    if ($null -ne $currentSettledHealth -and
        ($null -eq $TrustedSettledHealth -or
         [uint64]$currentSettledHealth.sequence -ge $trustedHealthSequence)) {
        $evidence.LatestSessionSettled = $currentSettledHealth
    } elseif ($null -ne $TrustedSettledHealth) {
        $evidence.LatestSessionSettled = $TrustedSettledHealth
        $evidence.HealthInherited = $true
    }

    $refreshCandidates = @()
    if ($null -ne $MinimumRefreshSequence) {
        $refreshCandidates = @($sameSessionRefreshLines | Where-Object {
            (Test-StructuredSequenceAfterWatermark $_ `
                ([string]$evidence.SessionIdentity) `
                ([uint64]$MinimumRefreshSequence)) -and
            (Test-LogLineAtOrAfter $_ $SinceUtc)
        })
    } else {
        $refreshCandidates = @($sinceLines | Where-Object {
            if ($_ -notmatch ' m3_topology_refresh ') { return $false }
            $values = Convert-ToKeyValueMap $_
            $values.ContainsKey('session') -and
            [string]$values.session -eq [string]$evidence.SessionIdentity
        })
    }
    $settledCandidates = @()
    if ($null -ne $MinimumRefreshSequence) {
        $settledCandidates = @($sameSessionSettledLines | Where-Object {
            (Test-StructuredSequenceAfterWatermark $_ `
                ([string]$evidence.SessionIdentity) `
                ([uint64]$MinimumRefreshSequence)) -and
            (Test-LogLineAtOrAfter $_ $SinceUtc)
        })
    } else {
        $settledCandidates = @($sinceLines | Where-Object {
            if ($_ -notmatch ' m3_topology_settled ') { return $false }
            $values = Convert-ToKeyValueMap $_
            $values.ContainsKey('session') -and
            [string]$values.session -eq [string]$evidence.SessionIdentity
        })
    }
    $evidence.RefreshLines = @($refreshCandidates)
    $evidence.SettledLines = @($settledCandidates)
    $selection = Select-TopologyRefreshCandidate `
        $evidence.RefreshLines $evidence.SettledLines `
        ([bool]$AllowNoTopologyChange)
    $evidence.LatestRefresh = $selection.Refresh
    $evidence.LatestRefreshUtc = $selection.RefreshUtc
    $evidence.LatestSettled = $selection.Settled
    $evidence.TerminalRefreshLines = @($selection.TerminalLines)
    $evidence.UnrecoveredRollback = $selection.UnrecoveredRollback
    $evidence.UnsettledChangeAfterCandidate =
        $selection.UnsettledChangeAfterCandidate
    $evidence.LastRefreshStatus = $selection.LastStatus

    $carrierSequence = $null
    $carrierNotBeforeUtc = $ProcessStartUtc
    if ($NeedRefresh) {
        if ($null -ne $selection.Refresh -and
            $null -ne $selection.Settled -and
            $null -ne $selection.RefreshUtc) {
            $carrierSequence = [uint64]$selection.Refresh.sequence
            $carrierNotBeforeUtc = [datetime]$selection.RefreshUtc
        }
    } elseif ($null -ne $evidence.LatestSessionSettled -and
              $evidence.LatestSessionSettled.ContainsKey('sequence')) {
        $carrierSequence =
            [uint64]$evidence.LatestSessionSettled.sequence
    }
    $carrierSelection = Select-TaskbarCarrierState `
        $sessionLines ([string]$evidence.SessionIdentity) `
        $carrierSequence $carrierNotBeforeUtc
    $evidence.TaskbarCarrierState = $carrierSelection.State
    $evidence.TaskbarCarrierErrors = @($carrierSelection.Errors)
    if ($null -ne $carrierSelection.State) {
        $evidence.TaskbarRegionRequired =
            [bool]$carrierSelection.State.RequiresRegion
        if ([bool]$carrierSelection.State.BindExactCapture) {
            $evidence.TaskbarRegionExpectedCapture =
                [uint64]$carrierSelection.State.Capture
        }
    }

    # Region rows remain safe across capped-log truncation because selection is
    # independently bound by session, timestamp, capture, index, and total.
    if ($evidence.TaskbarRegionRequired) {
        $taskbarSelection = Select-BoundTaskbarRegionVerifiedBatch `
            $sessionLines ([string]$evidence.SessionIdentity) $SinceUtc `
            $NeedRefresh $selection `
            $evidence.TaskbarRegionExpectedCapture
        $evidence.TaskbarRegionLines = @($taskbarSelection.Lines)
        $evidence.TaskbarRegionEmptyBatch =
            [bool]$taskbarSelection.EmptyBatch
        $evidence.TaskbarRegionCapture = $taskbarSelection.Capture
        $evidence.TaskbarRegionContext = $taskbarSelection.Context
        $evidence.TaskbarRegionBatchErrors = @($taskbarSelection.Errors)
    }
    # Keep the complete current-session mapping: a stable display may not have
    # emitted overlay_ready during this phase when its geometry did not change.
    if ($evidence.SessionFound) {
        $evidence.OverlayReadyLines = @($sessionLines | Where-Object {
            $_ -match ' overlay_ready '
        })
        $evidence.StatsLines = @($sessionLines | Where-Object {
            $_ -match ' stats '
        })
    }
    if ($evidence.StatsLines.Count -gt 0) {
        $evidence.LatestStats = Convert-ToKeyValueMap $evidence.StatsLines[-1]
    }
    $soakLines = @()
    if ($evidence.SessionFound) {
        $soakLines = @($sessionLines | Where-Object {
            $_ -match ' M1_SOAK_RESULT '
        })
    }
    if (@($soakLines).Count -gt 0) {
        $evidence.LatestSoak = Convert-ToKeyValueMap $soakLines[-1]
    }
    # ERROR lines predate the session-tagged schema. Attribute them only after
    # either an in-file session_start or a previously validated exact
    # PID/start-time/session anchor has established continuity.
    $evidence.Errors = @()
    if ($evidence.SessionFound -or $evidence.SessionInherited) {
        # With inherited identity the byte offset may appear valid only because
        # a truncated file has already regrown past it. Scan the complete
        # current file by timestamp so errors before the stale offset survive.
        $errorCandidateLines = if ($evidence.SessionInherited) {
            @($sessionLines)
        } else {
            @($candidateLines)
        }
        $evidence.Errors = @($errorCandidateLines | Where-Object {
            $_ -match ' ERROR: ' -and
            (Test-LogLineAtOrAfter $_ $SinceUtc)
        })
    }
    return [pscustomobject]$evidence
}

function Get-OverlayIdentityMap {
    param([object]$LogEvidence)

    $map = @{}
    foreach ($line in @($LogEvidence.OverlayReadyLines)) {
        $values = Convert-ToKeyValueMap $line
        if ($values.ContainsKey('display') -and
            $line -match 'rect=\((?<l>-?\d+),(?<t>-?\d+)\)-\((?<r>-?\d+),(?<b>-?\d+)\)') {
            $key = '{0},{1},{2},{3}' -f $Matches.l, $Matches.t, $Matches.r, $Matches.b
            $identityKey = $null
            foreach ($candidate in @('stable_key', 'stable', 'device')) {
                if ($values.ContainsKey($candidate)) {
                    $identityKey = [string]$values[$candidate]
                    break
                }
            }
            $map[$key] = [pscustomobject]@{
                DisplayId = [uint64]$values.display
                IdentityKey = $identityKey
            }
        }
    }
    return $map
}

function Get-LiveSnapshot {
    param(
        [datetime]$SinceUtc,
        [object]$ExpectedProcessIdentity,
        [bool]$UseLog,
        [string]$ExpectedSessionIdentity,
        [object]$MinimumByteOffset,
        [object]$MinimumRefreshSequence,
        [bool]$NeedRefresh,
        [object]$TrustedBaseline
    )

    $errors = [Collections.Generic.List[string]]::new()
    $actualProcessIdentity = Get-TargetProcessIdentity
    if ($null -ne $ExpectedProcessIdentity -and
        -not (Test-ProcessIdentityMatch $ExpectedProcessIdentity `
            $actualProcessIdentity $ProcessId)) {
        $errors.Add('target process identity changed (exit or PID reuse)')
    }
    $pmv2 = [IntPtr](-4)
    $windows = @([YukiM3Probe]::Windows([uint32]$ProcessId))
    $controllers = @($windows | Where-Object ClassName -eq 'SnowWindowClass')
    $overlays = @($windows | Where-Object ClassName -eq 'YukiDisplayOverlayClass')
    $monitors = @([YukiM3Probe]::Monitors())
    $taskbars = @([YukiM3Probe]::Taskbars())
    $rawTaskbarState = @($taskbars | ForEach-Object {
        [pscustomobject]@{
            handle = [string]$_.Handle.ToInt64()
            class = [string]$_.ClassRole
            outer = [string]$_.OuterRect
            local = [string]$_.LocalRegionRect
            raw_effective = [string]$_.EffectiveRect
            inset = [string]$_.Insets
            kind = [string]$_.KindName()
            source = [string]$_.SourceName()
            error = [string]$_.Error
            outer_succeeded = [bool]$_.OuterSucceeded
        }
    })
    $monitorGeometryState = @($monitors | ForEach-Object {
        [pscustomobject]@{
            rect = [string]$_.Rect
            work = [string]$_.WorkRect
            primary = [bool]$_.Primary
        }
    })
    $taskbarResolution = Resolve-LiveTaskbarRegions `
        $rawTaskbarState $monitorGeometryState
    $liveTaskbarState = @($taskbarResolution.Records)
    $taskbarResolutionErrors = @($taskbarResolution.Errors | Where-Object {
        -not [string]::IsNullOrWhiteSpace([string]$_)
    })
    $monitorRects = @($monitors | ForEach-Object { $_.Rect.ToString() } | Sort-Object -Unique)
    # Clone outputs can enumerate more than one HMONITOR for the same logical
    # desktop rectangle. Keep all device aliases on the logical target.
    $logicalMonitors = @($monitors |
        Group-Object { $_.Rect.ToString() } |
        ForEach-Object {
            [pscustomobject]@{
                Rect = [string]$_.Name
                DeviceNames = @($_.Group | ForEach-Object DeviceName |
                    Sort-Object -Unique)
            }
        })
    $overlayRects = @($overlays | ForEach-Object { $_.Rect.ToString() } | Sort-Object -Unique)

    if ($controllers.Count -ne 1) { $errors.Add("controller count=$($controllers.Count)") }
    elseif ($controllers[0].Visible) { $errors.Add('controller is visible') }
    if ($overlays.Count -ne $monitorRects.Count) {
        $errors.Add("overlay=$($overlays.Count), monitor=$($monitorRects.Count)")
    }
    if (@(Compare-Object $monitorRects $overlayRects).Count -ne 0) {
        $errors.Add('overlay and unique monitor rectangle sets differ')
    }
    if ($overlayRects.Count -ne $overlays.Count) { $errors.Add('duplicate overlay rectangle') }

    $foreground = [YukiM3Probe]::GetForegroundWindow()
    $requiredExtendedStyle = 0x08000000L -bor 0x00000020L -bor 0x00000008L -bor 0x00000080L -bor 0x00080000L
    foreach ($overlay in $overlays) {
        if (-not $overlay.Visible) { $errors.Add("hidden overlay $($overlay.Handle)") }
        if ($controllers.Count -eq 1 -and $overlay.Owner -ne $controllers[0].Handle) {
            $errors.Add("bad owner $($overlay.Handle)")
        }
        if (($overlay.Style -band 0x80000000L) -eq 0 -or
            ($overlay.Style -band 0x40000000L) -ne 0) {
            $errors.Add("bad style $($overlay.Handle)")
        }
        if (($overlay.ExtendedStyle -band $requiredExtendedStyle) -ne $requiredExtendedStyle) {
            $errors.Add("bad extended style $($overlay.Handle)")
        }
        if (-not [YukiM3Probe]::AreDpiAwarenessContextsEqual($overlay.DpiContext, $pmv2)) {
            $errors.Add("not PMv2 $($overlay.Handle)")
        }
        if ($overlay.Handle -eq $foreground) {
            $errors.Add("overlay owns foreground $($overlay.Handle)")
        }
        if (-not [YukiM3Probe]::IsResponsive($overlay.Handle, 250)) {
            $errors.Add("unresponsive overlay $($overlay.Handle)")
        }
    }
    if ($controllers.Count -eq 1 -and
        -not [YukiM3Probe]::IsResponsive($controllers[0].Handle, 250)) {
        $errors.Add("unresponsive controller $($controllers[0].Handle)")
    }

    $logEvidence = $null
    $overlayConvergenceMilliseconds = $null
    $taskbarReadyMilliseconds = $null
    if ($UseLog) {
        $allowSessionInheritance = $null -ne $TrustedBaseline -and
            -not [string]::IsNullOrEmpty($ExpectedSessionIdentity)
        $trustedSettledHealth = $null
        if ($allowSessionInheritance -and
            $TrustedBaseline.PSObject.Properties['Log'] -and
            $null -ne $TrustedBaseline.Log -and
            $TrustedBaseline.Log.PSObject.Properties['LatestSessionSettled']) {
            $trustedSettledHealth =
                $TrustedBaseline.Log.LatestSessionSettled
        }
        $processStartUtc = [datetime]::Parse(
            [string]$actualProcessIdentity.StartUtc).ToUniversalTime()
        $logEvidence = Get-LogEvidence $SinceUtc $processStartUtc `
            $ExpectedSessionIdentity $MinimumByteOffset `
            $MinimumRefreshSequence $allowSessionInheritance `
            $trustedSettledHealth $NeedRefresh
        if (-not $logEvidence.Available -or
            (-not $logEvidence.SessionFound -and
             -not $logEvidence.SessionInherited)) {
            $errors.Add("current-session log unavailable: $LogPath")
        } else {
            if (-not $logEvidence.SessionBoundToProcess) {
                $errors.Add('latest log session is not bound to target PID/start time')
            }
            if (-not $logEvidence.SessionMatchesExpected) {
                $errors.Add('log session changed since baseline')
            }
            if (-not $logEvidence.SessionActive) {
                $errors.Add('target log session has already ended')
            }
            if (-not $logEvidence.WatermarkValid) {
                $errors.Add('log byte watermark is invalid and no trusted sequence recovery is available')
            }
        }
        if (@($logEvidence.StructuredSessionMismatchLines).Count -ne 0) {
            $errors.Add("structured log belongs to another or malformed session: $(@($logEvidence.StructuredSessionMismatchLines) -join ' || ')")
        }
        foreach ($batchError in @($logEvidence.TaskbarRegionBatchErrors)) {
            $errors.Add([string]$batchError)
        }
        foreach ($carrierError in @($logEvidence.TaskbarCarrierErrors)) {
            $errors.Add([string]$carrierError)
        }
        if (@($logEvidence.Errors).Count -ne 0) {
            $errors.Add("log contains errors in operation window: $(@($logEvidence.Errors) -join ' || ')")
        }
        if (@($logEvidence.TerminalRefreshLines).Count -ne 0) {
            $errors.Add("terminal topology refresh in operation window: $(@($logEvidence.TerminalRefreshLines) -join ' || ')")
        }
        if ($logEvidence.UnrecoveredRollback) {
            $errors.Add('operation window ends with an unrecovered rolled_back refresh')
        }
        if ($logEvidence.UnsettledChangeAfterCandidate) {
            $errors.Add('a later topology-changing commit has not settled yet')
        }

        # Periodic stats remain available in the result for diagnostics, but
        # their ten-second cadence is deliberately outside the two-second gate.
        if (-not $NeedRefresh) {
            $baselineHealth = $logEvidence.LatestSessionSettled
            if ($null -eq $baselineHealth) {
                $errors.Add('no current-session m3_topology_settled health evidence')
            } else {
                foreach ($healthError in @(Get-TopologySettledHealthErrors `
                    $baselineHealth $ExpectedParticleCount $overlays.Count)) {
                    $errors.Add([string]$healthError)
                }
            }
            if ($logEvidence.HealthInherited -and
                $null -ne $TrustedBaseline -and
                @(Compare-Object @($TrustedBaseline.MonitorRects) `
                    @($monitorRects)).Count -ne 0) {
                $errors.Add('cannot inherit settled health across a topology change')
            }
        }

        if ($NeedRefresh) {
            $latestRefresh = $logEvidence.LatestRefresh
            if ($null -eq $latestRefresh) {
                $errors.Add('no eligible committed, non-initial topology refresh with matching settled evidence after baseline')
            } else {
                foreach ($requiredKey in @(
                    'session', 'sequence', 'initial', 'status', 'elapsed_ms', 'displays',
                    'overlays', 'added', 'updated', 'removed', 'particles',
                    'invalid', 'overlay_create', 'overlay_destroy',
                    'factory_create', 'factory_release', 'target_create',
                    'target_release', 'bitmap_create', 'bitmap_release',
                    'retry_pending', 'scene_epoch_valid',
                    'taskbar_observed', 'mismatch', 'taskbar_state')) {
                    if (-not $latestRefresh.ContainsKey($requiredKey)) {
                        $errors.Add("m3_topology_refresh missing $requiredKey")
                    }
                }
                foreach ($contractError in @(Get-TopologyEpochContractErrors `
                    $latestRefresh 'm3_topology_refresh' $false)) {
                    $errors.Add([string]$contractError)
                }
                if ($latestRefresh.ContainsKey('initial') -and
                    [int]$latestRefresh.initial -ne 0) {
                    $errors.Add('initial topology refresh cannot prove a physical change')
                }
                if ($latestRefresh.ContainsKey('session') -and
                    [string]$latestRefresh.session -ne
                        [string]$logEvidence.SessionIdentity) {
                    $errors.Add('refresh session does not match target session')
                }
                if ($latestRefresh.ContainsKey('status') -and
                    $latestRefresh.status -ne 'committed') {
                    $errors.Add("latest topology refresh status=$($latestRefresh.status)")
                }
                if ($latestRefresh.ContainsKey('elapsed_ms') -and
                    [int64]$latestRefresh.elapsed_ms -gt 2000) {
                    $errors.Add("logged topology refresh elapsed=$($latestRefresh.elapsed_ms) ms")
                }
                if ($latestRefresh.ContainsKey('retry_pending') -and
                    [int]$latestRefresh.retry_pending -ne 0) {
                    $errors.Add("refresh retry_pending=$($latestRefresh.retry_pending)")
                }
                if ($latestRefresh.ContainsKey('taskbar_state') -and
                    [string]$latestRefresh.taskbar_state -notin
                        @('ready', 'pending')) {
                    $errors.Add(
                        "refresh taskbar_state=$($latestRefresh.taskbar_state)")
                }
                if ($latestRefresh.ContainsKey('particles') -and
                    [int]$latestRefresh.particles -ne $ExpectedParticleCount) {
                    $errors.Add("refresh global particles=$($latestRefresh.particles), expected=$ExpectedParticleCount")
                }
                if ($latestRefresh.ContainsKey('invalid') -and
                    [int]$latestRefresh.invalid -ne 0) {
                    $errors.Add("refresh invalid particles=$($latestRefresh.invalid)")
                }
                if ($latestRefresh.ContainsKey('displays') -and
                    $latestRefresh.ContainsKey('overlays') -and
                    ([int64]$latestRefresh.displays -ne
                         [int64]$latestRefresh.overlays -or
                     [int64]$latestRefresh.overlays -ne $overlays.Count)) {
                    $errors.Add("refresh displays/overlays/live count mismatch: $($latestRefresh.displays)/$($latestRefresh.overlays)/$($overlays.Count)")
                }
                if ($latestRefresh.ContainsKey('overlay_create') -and
                    $latestRefresh.ContainsKey('overlay_destroy') -and
                    ([int64]$latestRefresh.overlay_create -
                     [int64]$latestRefresh.overlay_destroy) -ne $overlays.Count) {
                    $errors.Add('refresh overlay create-release does not equal live overlays')
                }
                foreach ($resourcePrefix in @('factory', 'target', 'bitmap')) {
                    $createKey = "${resourcePrefix}_create"
                    $releaseKey = "${resourcePrefix}_release"
                    if ($latestRefresh.ContainsKey($createKey) -and
                        $latestRefresh.ContainsKey($releaseKey) -and
                        $latestRefresh.ContainsKey('overlays')) {
                        $outstanding = [int64]$latestRefresh[$createKey] -
                                       [int64]$latestRefresh[$releaseKey]
                        if ($outstanding -lt 0 -or
                            $outstanding -gt [int64]$latestRefresh.overlays) {
                            $errors.Add("refresh $resourcePrefix outstanding=$outstanding, expected lazy range=0..$($latestRefresh.overlays)")
                        }
                    }
                }
            }

            $latestSettled = $logEvidence.LatestSettled
            if ($null -eq $latestSettled) {
                $errors.Add('no m3_topology_settled for the new refresh sequence')
            } else {
                foreach ($requiredKey in @(Get-TopologySettledRequiredKeys)) {
                    if (-not $latestSettled.ContainsKey($requiredKey)) {
                        $errors.Add("m3_topology_settled missing $requiredKey")
                    }
                }
                foreach ($contractError in @(Get-TopologyEpochContractErrors `
                    $latestSettled 'm3_topology_settled' $false)) {
                    $errors.Add([string]$contractError)
                }
                if ($latestSettled.ContainsKey('session') -and
                    [string]$latestSettled.session -ne
                        [string]$logEvidence.SessionIdentity) {
                    $errors.Add('settled session does not match target session')
                }
                if ($latestSettled.ContainsKey('initial') -and
                    [int]$latestSettled.initial -ne 0) {
                    $errors.Add('initial topology settlement cannot prove a physical change')
                }
                if ($latestSettled.ContainsKey('elapsed_ms') -and
                    [int64]$latestSettled.elapsed_ms -gt 2000) {
                    $errors.Add("logged topology settle elapsed=$($latestSettled.elapsed_ms) ms")
                }
                if ($null -ne $latestRefresh -and
                    $latestRefresh.ContainsKey('elapsed_ms') -and
                    $latestSettled.ContainsKey('elapsed_ms') -and
                    ([int64]$latestRefresh.elapsed_ms +
                     [int64]$latestSettled.elapsed_ms) -gt 2000) {
                    $errors.Add("logged refresh+settle convergence exceeds 2000 ms")
                }
                if ($latestSettled.ContainsKey('displays') -and
                    $latestSettled.ContainsKey('overlays') -and
                    ([int64]$latestSettled.displays -ne
                         [int64]$latestSettled.overlays -or
                     [int64]$latestSettled.overlays -ne $overlays.Count)) {
                    $errors.Add('settled displays/overlays/live count mismatch')
                }
                if ($latestSettled.ContainsKey('particles') -and
                    [int]$latestSettled.particles -ne $ExpectedParticleCount) {
                    $errors.Add("settled global particles=$($latestSettled.particles), expected=$ExpectedParticleCount")
                }
                if ($latestSettled.ContainsKey('invalid') -and
                    [int]$latestSettled.invalid -ne 0) {
                    $errors.Add("settled invalid particles=$($latestSettled.invalid)")
                }
                if ($latestSettled.ContainsKey('retry_pending') -and
                    [int]$latestSettled.retry_pending -ne 0) {
                    $errors.Add("settled retry_pending=$($latestSettled.retry_pending)")
                }
                if ($latestSettled.ContainsKey('taskbar_state') -and
                    [string]$latestSettled.taskbar_state -notin
                        @('ready', 'pending')) {
                    $errors.Add(
                        "settled taskbar_state=$($latestSettled.taskbar_state)")
                }
                if ($null -ne $latestRefresh -and
                    $latestRefresh.ContainsKey('taskbar_state') -and
                    $latestSettled.ContainsKey('taskbar_state') -and
                    [string]$latestRefresh.taskbar_state -ne
                        [string]$latestSettled.taskbar_state) {
                    $errors.Add(
                        'refresh and settled taskbar_state disagree for one sequence')
                }
                foreach ($resourcePrefix in @('overlay', 'factory', 'target', 'bitmap')) {
                    $createKey = "${resourcePrefix}_create"
                    $releaseKey = "${resourcePrefix}_release"
                    if ($latestSettled.ContainsKey($createKey) -and
                        $latestSettled.ContainsKey($releaseKey) -and
                        $latestSettled.ContainsKey('overlays')) {
                        $outstanding = [int64]$latestSettled[$createKey] -
                                       [int64]$latestSettled[$releaseKey]
                        if ($outstanding -ne [int64]$latestSettled.overlays) {
                            $errors.Add("settled $resourcePrefix outstanding=$outstanding, expected=$($latestSettled.overlays)")
                        }
                        $outstandingKey = "${resourcePrefix}_outstanding"
                        if ($latestSettled.ContainsKey($outstandingKey) -and
                            ([int64]$latestSettled[$outstandingKey] -ne
                                 $outstanding -or
                             [int64]$latestSettled[$outstandingKey] -ne
                                 [int64]$latestSettled.overlays)) {
                            $errors.Add("settled $resourcePrefix reported outstanding is inconsistent")
                        }
                    }
                }
            }
        }

        $carrierState = $logEvidence.TaskbarCarrierState
        if ($null -ne $carrierState) {
            $mustBeReady = -not $NeedRefresh -or $RequireTaskbarReady
            if ($mustBeReady -and
                [string]$carrierState.SceneState -ne 'ready') {
                $errors.Add(
                    "taskbar carrier state=$($carrierState.RawStatus), expected=ready")
            }
        }

        if ($NeedRefresh) {
            $timings = Get-TopologyConvergenceTimings `
                $logEvidence.LatestRefresh $logEvidence.LatestSettled `
                $carrierState $logEvidence.LatestRefreshUtc
            $overlayConvergenceMilliseconds =
                $timings.OverlayConvergenceMilliseconds
            $taskbarReadyMilliseconds =
                $timings.TaskbarReadyMilliseconds
        }
    }

    $taskbarLogLines = if ($UseLog -and $null -ne $logEvidence) {
        @($logEvidence.TaskbarRegionLines)
    } else { @() }
    $emptyTaskbarLogBatch = $UseLog -and $null -ne $logEvidence -and
        [bool]$logEvidence.TaskbarRegionEmptyBatch
    $requireTaskbarRegionLog = $UseLog -and $null -ne $logEvidence -and
        [bool]$logEvidence.TaskbarRegionRequired
    $requireLiveTaskbarGeometry = -not $UseLog -or
        $requireTaskbarRegionLog
    if ($requireLiveTaskbarGeometry) {
        foreach ($resolutionError in @($taskbarResolutionErrors)) {
            $errors.Add([string]$resolutionError)
        }
        foreach ($taskbarError in @(Get-TaskbarRegionContractErrors `
            $liveTaskbarState $taskbarLogLines `
            $requireTaskbarRegionLog $emptyTaskbarLogBatch)) {
            if (-not [string]::IsNullOrWhiteSpace([string]$taskbarError)) {
                $errors.Add([string]$taskbarError)
            }
        }
    }
    if ($UseLog -and $null -ne $logEvidence) {
        foreach ($carrierRegionError in @(
            Get-TaskbarCarrierRegionErrors `
                $logEvidence.TaskbarCarrierState $taskbarLogLines `
                $emptyTaskbarLogBatch $logEvidence.TaskbarRegionCapture)) {
            if (-not [string]::IsNullOrWhiteSpace(
                    [string]$carrierRegionError)) {
                $errors.Add([string]$carrierRegionError)
            }
        }
    }

    $identityMap = if ($UseLog) {
        Get-OverlayIdentityMap $logEvidence
    } else { @{} }
    $monitorState = @($logicalMonitors | Sort-Object Rect | ForEach-Object {
        $rect = [string]$_.Rect
        $mapping = if ($identityMap.ContainsKey($rect)) {
            $identityMap[$rect]
        } else { $null }
        if ($null -eq $mapping -and $null -ne $TrustedBaseline -and
            $TrustedBaseline.PSObject.Properties['Monitors']) {
            $currentDevices = @($_.DeviceNames)
            $trustedMatches = @($TrustedBaseline.Monitors | Where-Object {
                $trustedDevices = @($_.DeviceNames)
                [string]$_.Rect -eq $rect -or
                @($trustedDevices | Where-Object {
                    $currentDevices -contains $_
                }).Count -gt 0
            })
            $trustedIds = @($trustedMatches | Where-Object {
                $null -ne $_.DisplayId
            } | Select-Object -ExpandProperty DisplayId -Unique)
            if ($trustedIds.Count -eq 1) {
                $trustedMatch = @($trustedMatches | Where-Object {
                    $null -ne $_.DisplayId -and
                    [uint64]$_.DisplayId -eq [uint64]$trustedIds[0]
                })[0]
                $mapping = [pscustomobject]@{
                    DisplayId = [uint64]$trustedIds[0]
                    IdentityKey = [string]$trustedMatch.IdentityKey
                }
            }
        }
        [pscustomobject]@{
            DeviceNames = @($_.DeviceNames)
            Rect = $rect
            DisplayId = if ($null -ne $mapping) {
                [uint64]$mapping.DisplayId
            } else { $null }
            IdentityKey = if ($null -ne $mapping) {
                [string]$mapping.IdentityKey
            } else { $null }
        }
    })

    return [pscustomobject]@{
        ProcessId = $ProcessId
        ProcessStartUtc = $actualProcessIdentity.StartUtc
        CapturedUtc = [datetime]::UtcNow.ToString('o')
        Pass = $errors.Count -eq 0
        ControllerCount = $controllers.Count
        OverlayCount = $overlays.Count
        MonitorCount = $monitorRects.Count
        MonitorRects = @($monitorRects)
        OverlayRects = @($overlayRects)
        Monitors = $monitorState
        Taskbars = @($liveTaskbarState)
        TaskbarLiveDiagnostics = @($taskbarResolutionErrors)
        TaskbarState = if ($UseLog -and $null -ne $logEvidence -and
            $null -ne $logEvidence.TaskbarCarrierState) {
            [string]$logEvidence.TaskbarCarrierState.SceneState
        } else { 'not_checked' }
        TaskbarStatus = if ($UseLog -and $null -ne $logEvidence -and
            $null -ne $logEvidence.TaskbarCarrierState) {
            [string]$logEvidence.TaskbarCarrierState.RawStatus
        } else { 'not_checked' }
        OverlayConvergenceMilliseconds =
            $overlayConvergenceMilliseconds
        TaskbarReadyMilliseconds = $taskbarReadyMilliseconds
        Log = $logEvidence
        Errors = @($errors)
    }
}

function Read-StateFile {
    param([string]$Path)
    if (-not (Test-Path -LiteralPath $Path -PathType Leaf)) {
        throw "state file does not exist: $Path"
    }
    return Get-Content -LiteralPath $Path -Raw -Encoding utf8 | ConvertFrom-Json
}

function Write-StateFile {
    param([object]$Snapshot, [string]$Path)
    $parent = Split-Path -Parent $Path
    if (-not [string]::IsNullOrEmpty($parent) -and -not (Test-Path -LiteralPath $parent)) {
        New-Item -ItemType Directory -Path $parent -Force | Out-Null
    }
    $Snapshot | ConvertTo-Json -Depth 8 | Set-Content -LiteralPath $Path -Encoding utf8
}

function Compare-DisplayIdentity {
    param([object]$BeforeSnapshot, [object]$AfterSnapshot)
    $errors = [Collections.Generic.List[string]]::new()
    $beforeMonitors = @($BeforeSnapshot.Monitors)
    $afterMonitors = @($AfterSnapshot.Monitors)

    foreach ($side in @(
        [pscustomobject]@{ Name = 'before'; Monitors = $beforeMonitors },
        [pscustomobject]@{ Name = 'after'; Monitors = $afterMonitors })) {
        $mappedIds = @($side.Monitors | Where-Object {
            $null -ne $_.DisplayId
        } | ForEach-Object { [uint64]$_.DisplayId })
        $uniqueIds = @($mappedIds | Sort-Object -Unique)
        if ($mappedIds.Count -ne $uniqueIds.Count) {
            $errors.Add("duplicate DisplayId in $($side.Name) logical targets")
        }
    }

    $predecessorsByAfter = @{}
    $successorsByBefore = @{}
    for ($beforeIndex = 0; $beforeIndex -lt $beforeMonitors.Count;
         ++$beforeIndex) {
        $successorsByBefore[$beforeIndex] =
            [Collections.Generic.List[int]]::new()
    }
    for ($afterIndex = 0; $afterIndex -lt $afterMonitors.Count;
         ++$afterIndex) {
        $predecessorsByAfter[$afterIndex] =
            [Collections.Generic.List[int]]::new()
    }

    for ($beforeIndex = 0; $beforeIndex -lt $beforeMonitors.Count;
         ++$beforeIndex) {
        $beforeMonitor = $beforeMonitors[$beforeIndex]
        $beforeDevices = @($beforeMonitor.DeviceNames)
        for ($afterIndex = 0; $afterIndex -lt $afterMonitors.Count;
             ++$afterIndex) {
            $afterMonitor = $afterMonitors[$afterIndex]
            $afterDevices = @($afterMonitor.DeviceNames)
            $sameIdentity =
                -not [string]::IsNullOrEmpty(
                    [string]$beforeMonitor.IdentityKey) -and
                [string]$afterMonitor.IdentityKey -eq
                    [string]$beforeMonitor.IdentityKey
            $sharesDevice = @($beforeDevices | Where-Object {
                $afterDevices -contains $_
            }).Count -gt 0
            if ($sameIdentity -or $sharesDevice) {
                $successorsByBefore[$beforeIndex].Add($afterIndex)
                $predecessorsByAfter[$afterIndex].Add($beforeIndex)
            }
        }
    }

    # Clone mode can collapse several physical/source aliases into one logical
    # target. That target must retain exactly one predecessor ID; requiring all
    # merged predecessors to survive is impossible by definition.
    for ($afterIndex = 0; $afterIndex -lt $afterMonitors.Count;
         ++$afterIndex) {
        $predecessors = @($predecessorsByAfter[$afterIndex])
        if ($predecessors.Count -le 1) { continue }
        $afterMonitor = $afterMonitors[$afterIndex]
        if ($null -eq $afterMonitor.DisplayId) {
            $errors.Add("DisplayId continuity unavailable for merged logical target $($afterMonitor.Rect)")
            continue
        }
        $inherited = @($predecessors | Where-Object {
            $candidate = $beforeMonitors[[int]$_]
            $null -ne $candidate.DisplayId -and
            [uint64]$candidate.DisplayId -eq
                [uint64]$afterMonitor.DisplayId
        })
        if ($inherited.Count -ne 1) {
            $oldIds = @($predecessors | ForEach-Object {
                $beforeMonitors[[int]$_].DisplayId
            }) -join ','
            $errors.Add(
                "merged logical target $($afterMonitor.Rect) inherited $($inherited.Count) predecessor IDs: $oldIds -> $($afterMonitor.DisplayId)")
        }
    }

    # Restoring extend mode can split one clone target into several successors.
    # At least one successor must retain the clone ID, and the global duplicate
    # check above prevents that ID from being assigned to more than one target.
    for ($beforeIndex = 0; $beforeIndex -lt $beforeMonitors.Count;
         ++$beforeIndex) {
        $successors = @($successorsByBefore[$beforeIndex])
        if ($successors.Count -le 1) { continue }
        $beforeMonitor = $beforeMonitors[$beforeIndex]
        if ($null -eq $beforeMonitor.DisplayId) {
            $errors.Add("DisplayId continuity unavailable for split logical target $($beforeMonitor.Rect)")
            continue
        }
        $inherited = @($successors | Where-Object {
            $candidate = $afterMonitors[[int]$_]
            $null -ne $candidate.DisplayId -and
            [uint64]$candidate.DisplayId -eq
                [uint64]$beforeMonitor.DisplayId
        })
        if ($inherited.Count -lt 1) {
            $newIds = @($successors | ForEach-Object {
                $afterMonitors[[int]$_].DisplayId
            }) -join ','
            $errors.Add(
                "split logical target $($beforeMonitor.Rect) did not retain DisplayId $($beforeMonitor.DisplayId): $newIds")
        }
    }

    # Ordinary one-to-one continuity remains strict. Edges participating in a
    # merge or split were handled by the rules above.
    for ($beforeIndex = 0; $beforeIndex -lt $beforeMonitors.Count;
         ++$beforeIndex) {
        $successors = @($successorsByBefore[$beforeIndex])
        if ($successors.Count -ne 1) { continue }
        $afterIndex = [int]$successors[0]
        if (@($predecessorsByAfter[$afterIndex]).Count -ne 1) { continue }
        $beforeMonitor = $beforeMonitors[$beforeIndex]
        $afterMonitor = $afterMonitors[$afterIndex]
        if ($null -eq $beforeMonitor.DisplayId -or
            $null -eq $afterMonitor.DisplayId) {
            $errors.Add(
                "DisplayId continuity unavailable for $(@($beforeMonitor.DeviceNames) -join ',')")
        } elseif ([uint64]$beforeMonitor.DisplayId -ne
                  [uint64]$afterMonitor.DisplayId) {
            $errors.Add(
                "DisplayId changed for $(@($beforeMonitor.DeviceNames) -join ','): $($beforeMonitor.DisplayId) -> $($afterMonitor.DisplayId)")
        }
    }
    return @($errors)
}

function Invoke-M3ProbeContractTests {
    $checks = 0
    $assert = {
        param([bool]$Condition, [string]$Message)
        if (-not $Condition) { throw "probe contract failed: $Message" }
        ++$script:probeContractChecks
    }
    $script:probeContractChecks = 0
    $since = Convert-ToUtcTimestamp '2026-08-18 12:00:00.000'
    $readyLine =
        '2026-08-18 12:00:00.010 taskbar_carrier_state session=42 sequence=7 generation=3 status=ready source=topology_commit observed=1 taskbar_carriers=1 stale=0 error_carrier=0 capture=10 failure=none error=0'
    $pendingZeroLine =
        '2026-08-18 12:00:00.020 taskbar_carrier_state session=42 sequence=7 generation=3 status=pending source=periodic observed=0 taskbar_carriers=0 stale=0 error_carrier=1 capture=0 failure=after_enumeration error=1237'
    $pendingVerifiedLine =
        '2026-08-18 12:00:00.030 taskbar_carrier_state session=42 sequence=7 generation=3 status=pending source=topology_commit observed=1 taskbar_carriers=1 stale=0 error_carrier=0 capture=11 failure=continuity error=1237'
    $recoveredLine =
        '2026-08-18 12:00:00.040 taskbar_carrier_state session=42 sequence=7 generation=3 status=recovered source=periodic observed=1 taskbar_carriers=1 stale=0 error_carrier=0 capture=12 failure=none error=0'
    $readyPeriodicLine =
        '2026-08-18 12:00:00.035 taskbar_carrier_state session=42 sequence=7 generation=3 status=ready source=periodic observed=1 taskbar_carriers=1 stale=0 error_carrier=0 capture=13 failure=none error=0'

    $parsed = Convert-ToKeyValueMap $readyLine
    & $assert ($parsed.taskbar_carriers -eq '1' -and
        $parsed.status -eq 'ready') 'key-value parser lost carrier fields'

    $ready = Select-TaskbarCarrierState @($readyLine) '42' 7 $since
    & $assert (@($ready.Errors).Count -eq 0 -and
        $ready.State.SceneState -eq 'ready' -and
        -not $ready.State.BindExactCapture) 'ready carrier selection'

    $pendingZero = Select-TaskbarCarrierState `
        @($pendingZeroLine) '42' 7 $since
    & $assert (@($pendingZero.Errors).Count -eq 0 -and
        $pendingZero.State.SceneState -eq 'pending' -and
        -not $pendingZero.State.RequiresRegion) `
        'safe zero-carrier pending selection'

    $pendingVerified = Select-TaskbarCarrierState `
        @($pendingVerifiedLine) '42' 7 $since
    & $assert (@($pendingVerified.Errors).Count -eq 0 -and
        $pendingVerified.State.RequiresRegion -and
        $pendingVerified.State.BindExactCapture -and
        [uint64]$pendingVerified.State.Capture -eq 11) `
        'verified-carrier pending selection'

    $recovered = Select-TaskbarCarrierState `
        @($readyLine, $recoveredLine) '42' 7 $since
    & $assert (@($recovered.Errors).Count -eq 0 -and
        $recovered.State.RawStatus -eq 'recovered' -and
        $recovered.State.BindExactCapture) 'recovered carrier selection'

    $readyPeriodic = Select-TaskbarCarrierState `
        @($readyPeriodicLine) '42' 7 $since
    & $assert (@($readyPeriodic.Errors).Count -eq 0 -and
        $readyPeriodic.State.RawStatus -eq 'ready' -and
        $readyPeriodic.State.BindExactCapture) `
        'ready periodic geometry-update selection'

    $timings = Get-TopologyConvergenceTimings `
        @{ elapsed_ms = '100' } @{ elapsed_ms = '25' } `
        $recovered.State (Convert-ToUtcTimestamp '2026-08-18 12:00:00.010')
    & $assert ($timings.OverlayConvergenceMilliseconds -eq 125 -and
        $timings.TaskbarReadyMilliseconds -eq 130) `
        'Overlay and recovered taskbar timings were not separated'
    $pendingTimings = Get-TopologyConvergenceTimings `
        @{ elapsed_ms = '100' } @{ elapsed_ms = '25' } `
        $pendingZero.State (Convert-ToUtcTimestamp '2026-08-18 12:00:00.010')
    & $assert ($pendingTimings.OverlayConvergenceMilliseconds -eq 125 -and
        $null -eq $pendingTimings.TaskbarReadyMilliseconds) `
        'pending taskbar readiness must remain null'
    $readyPeriodicTimings = Get-TopologyConvergenceTimings `
        @{ elapsed_ms = '100' } @{ elapsed_ms = '25' } `
        $readyPeriodic.State `
        (Convert-ToUtcTimestamp '2026-08-18 12:00:00.010')
    & $assert ($readyPeriodicTimings.OverlayConvergenceMilliseconds -eq 125 -and
        $readyPeriodicTimings.TaskbarReadyMilliseconds -eq 125) `
        'periodic ready timing must be measured from the display operation start'

    $badStaleLine = $pendingZeroLine.Replace('stale=0', 'stale=1')
    $badStale = Select-TaskbarCarrierState @($badStaleLine) '42' 7 $since
    & $assert (@($badStale.Errors).Count -gt 0) `
        'stale carrier was accepted'

    $nullSelection = Select-TaskbarCarrierState $null '42' 7 $since
    & $assert (@($nullSelection.Errors).Count -gt 0 -and
        $null -eq $nullSelection.State) `
        'StrictMode null-array selection contract'

    $region10 =
        '2026-08-18 12:00:00.011 taskbar_region session=42 capture=10 index=0 total=1 stage=verified context=periodic source=window_region class=primary kind=simple status=success error=0 carrier=1 edge=bottom snow_surface=fixed_visible outer=(0,100)-(100,120) local=(0,0)-(100,20) effective=(0,100)-(100,120) inset=(0,0,0,0) display=1'
    $region12 = $region10.Replace('capture=10', 'capture=12').Replace(
        '12:00:00.011', '12:00:00.041')
    $region = Select-TaskbarRegionVerifiedBatch `
        @($region10, $region12) '42' $true 12
    & $assert (@($region.Errors).Count -eq 0 -and
        [uint64]$region.Capture -eq 12 -and @($region.Lines).Count -eq 1) `
        "exact recovered Region capture binding errors=$(@($region.Errors) -join '|') capture=$($region.Capture) lines=$(@($region.Lines).Count)"
    $carrierRegionErrors = Get-TaskbarCarrierRegionErrors `
        $recovered.State $region.Lines $region.EmptyBatch $region.Capture
    & $assert (@($carrierRegionErrors).Count -eq 0) `
        'carrier/Region aggregate contract'

    $hiddenCarrierLine = $readyLine.Replace(
        'taskbar_carriers=1', 'taskbar_carriers=0').Replace(
        'capture=10', 'capture=14')
    $hiddenCarrier = Select-TaskbarCarrierState `
        @($hiddenCarrierLine) '42' 7 $since
    $hiddenRegion = $region10.Replace('capture=10', 'capture=14').Replace(
        'snow_surface=fixed_visible', 'snow_surface=unavailable')
    $hiddenRegionSelection = Select-TaskbarRegionVerifiedBatch `
        @($hiddenRegion) '42' $true 14
    $hiddenCarrierErrors = Get-TaskbarCarrierRegionErrors `
        $hiddenCarrier.State $hiddenRegionSelection.Lines `
        $hiddenRegionSelection.EmptyBatch $hiddenRegionSelection.Capture
    & $assert (@($hiddenCarrier.Errors).Count -eq 0 -and
        @($hiddenRegionSelection.Errors).Count -eq 0 -and
        @($hiddenCarrierErrors).Count -eq 0) `
        'raw wake-strip carrier with unavailable snow surface aggregates to zero published carriers'
    $oldWakeCountErrors = Get-TaskbarCarrierRegionErrors `
        $ready.State $hiddenRegionSelection.Lines `
        $hiddenRegionSelection.EmptyBatch $hiddenRegionSelection.Capture
    & $assert (@($oldWakeCountErrors).Count -gt 0) `
        'raw carrier count was incorrectly accepted as a published snow carrier count'

    $implicitRegion = $region12.Replace(
        'source=window_region', 'source=shell_implicit_rect').Replace(
        'kind=simple', 'kind=implicit_rect')
    $implicitSelection = Select-TaskbarRegionVerifiedBatch `
        @($implicitRegion) '42' $true 12
    & $assert (@($implicitSelection.Errors).Count -eq 0 -and
        @($implicitSelection.Lines).Count -eq 1) `
        "trusted Shell implicit Region log contract errors=$(@($implicitSelection.Errors) -join '|')"

    $mismatchedRegion = $implicitRegion.Replace(
        'source=shell_implicit_rect', 'source=window_region')
    $mismatchedSelection = Select-TaskbarRegionVerifiedBatch `
        @($mismatchedRegion) '42' $true 12
    & $assert (@($mismatchedSelection.Errors).Count -gt 0) `
        'mismatched taskbar Region source/kind pair was accepted'

    $liveImplicitRaw = [pscustomobject]@{
        class = 'primary'
        outer = '0,100,100,120'
        local = '0,0,100,20'
        raw_effective = '0,100,100,120'
        inset = '0,0,0,0'
        source = 'shell_implicit_rect'
        kind = 'implicit_rect'
        error = '0'
        auto_hide_state = 'fixed'
        outer_succeeded = $true
    }
    $liveMonitor = [pscustomobject]@{
        rect = '0,0,100,120'
        work = '0,0,100,100'
        primary = $true
    }
    $liveImplicit = Resolve-LiveTaskbarRegions `
        @($liveImplicitRaw) @($liveMonitor)
    & $assert (@($liveImplicit.Errors).Count -eq 0 -and
        @($liveImplicit.Records).Count -eq 1 -and
        [string]$liveImplicit.Records[0].source -eq 'shell_implicit_rect' -and
        [string]$liveImplicit.Records[0].carrier -eq '1' -and
        [string]$liveImplicit.Records[0].snow_surface -eq 'fixed_visible') `
        "live implicit Shell rectangle did not resolve errors=$(@($liveImplicit.Errors) -join '|')"

    $unknownOwnerRaw = $liveImplicitRaw | Select-Object *
    $unknownOwnerRaw.auto_hide_state = 'unknown'
    $unknownOwner = Resolve-LiveTaskbarRegions `
        @($unknownOwnerRaw) @($liveMonitor)
    $registeredExpandedRaw = $liveImplicitRaw | Select-Object *
    $registeredExpandedRaw.auto_hide_state = 'registered'
    $registeredExpanded = Resolve-LiveTaskbarRegions `
        @($registeredExpandedRaw) @($liveMonitor)
    & $assert (@($unknownOwner.Errors).Count -eq 0 -and
        [string]$unknownOwner.Records[0].snow_surface -eq 'unavailable' -and
        @($registeredExpanded.Errors).Count -eq 0 -and
        [string]$registeredExpanded.Records[0].snow_surface -eq
            'autohide_exposed') `
        'AppBar owner uncertainty and exact expanded auto-hide ownership were not separated'

    $registeredWakeRaw = [pscustomobject]@{
        class = 'primary'
        outer = '0,119,100,139'
        local = '0,0,100,20'
        raw_effective = '0,119,100,139'
        inset = '0,0,0,0'
        source = 'shell_implicit_rect'
        kind = 'implicit_rect'
        error = '0'
        auto_hide_state = 'registered'
        outer_succeeded = $true
    }
    $registeredWake = Resolve-LiveTaskbarRegions `
        @($registeredWakeRaw) @($liveMonitor)
    & $assert (@($registeredWake.Errors).Count -eq 0 -and
        [string]$registeredWake.Records[0].carrier -eq '1' -and
        [string]$registeredWake.Records[0].snow_surface -eq 'unavailable') `
        'registered one-pixel wake strip became a published snow surface'

    $badLiveImplicit = [pscustomobject]@{
        class = 'primary'
        outer = '0,100,100,120'
        local = '0,1,100,20'
        raw_effective = '0,101,100,120'
        inset = '0,1,0,0'
        source = 'shell_implicit_rect'
        kind = 'implicit_rect'
        error = '0'
        auto_hide_state = 'fixed'
        outer_succeeded = $true
    }
    $badLiveResolution = Resolve-LiveTaskbarRegions `
        @($badLiveImplicit) @($liveMonitor)
    & $assert (@($badLiveResolution.Errors).Count -gt 0) `
        'inset live rectangle was accepted as an implicit Shell Region'

    $makeMonitor = {
        param([string[]]$Devices, [uint64]$Id,
              [string]$Identity, [string]$Rect)
        [pscustomobject]@{
            DeviceNames = @($Devices)
            DisplayId = $Id
            IdentityKey = $Identity
            Rect = $Rect
        }
    }
    $beforeExtend = [pscustomobject]@{ Monitors = @(
        (& $makeMonitor @('DISPLAY1') 1 'source:a' '0,0,100,100'),
        (& $makeMonitor @('DISPLAY2') 2 'source:b' '100,0,200,100')) }
    $afterClone = [pscustomobject]@{ Monitors = @(
        (& $makeMonitor @('DISPLAY1', 'DISPLAY2') 1 'source:a' `
            '0,0,100,100')) }
    & $assert (@(Compare-DisplayIdentity `
        $beforeExtend $afterClone).Count -eq 0) `
        'many-to-one clone continuity'

    $badClone = [pscustomobject]@{ Monitors = @(
        (& $makeMonitor @('DISPLAY1', 'DISPLAY2') 3 'source:new' `
            '0,0,100,100')) }
    & $assert (@(Compare-DisplayIdentity `
        $beforeExtend $badClone).Count -gt 0) `
        'clone without a predecessor ID was accepted'

    $afterRestore = [pscustomobject]@{ Monitors = @(
        (& $makeMonitor @('DISPLAY1') 1 'source:a' '0,0,100,100'),
        (& $makeMonitor @('DISPLAY2') 2 'source:b' '100,0,200,100')) }
    & $assert (@(Compare-DisplayIdentity `
        $afterClone $afterRestore).Count -eq 0) `
        'one-to-many restore continuity'

    $duplicateRestore = [pscustomobject]@{ Monitors = @(
        (& $makeMonitor @('DISPLAY1') 1 'source:a' '0,0,100,100'),
        (& $makeMonitor @('DISPLAY2') 1 'source:b' '100,0,200,100')) }
    & $assert (@(Compare-DisplayIdentity `
        $afterClone $duplicateRestore).Count -gt 0) `
        'duplicate successor DisplayId was accepted'

    $changedOneToOne = [pscustomobject]@{ Monitors = @(
        (& $makeMonitor @('DISPLAY1') 9 'source:a' '0,0,100,100')) }
    $beforeOne = [pscustomobject]@{ Monitors = @(
        (& $makeMonitor @('DISPLAY1') 1 'source:a' '0,0,100,100')) }
    & $assert (@(Compare-DisplayIdentity `
        $beforeOne $changedOneToOne).Count -gt 0) `
        'one-to-one DisplayId change was accepted'

    $checks = $script:probeContractChecks
    Remove-Variable -Name probeContractChecks -Scope Script
    Write-Output "PASS: $checks M3 live-probe contract checks"
}

if ($PSCmdlet.ParameterSetName -eq 'ContractTest') {
    Invoke-M3ProbeContractTests
    exit 0
}

$previousContext = [YukiM3Probe]::SetThreadDpiAwarenessContext([IntPtr](-4))
try {
    $invocationUtc = [datetime]::UtcNow
    $processIdentity = Get-TargetProcessIdentity
    # Strict taskbar readiness is a log-backed contract: the live Shell
    # geometry alone cannot prove that Yuki adopted the matching carrier
    # generation for this topology sequence.
    $useLog = $RequireLog -or $RequireRefreshLog -or $RequireTaskbarReady
    if ($PSCmdlet.ParameterSetName -eq 'Before') {
        $trustedBaseline = $null
        if (Test-Path -LiteralPath $StatePath -PathType Leaf) {
            $existingBaseline = Read-StateFile $StatePath
            if ($existingBaseline.PSObject.Properties['BaselinePass'] -and
                [bool]$existingBaseline.BaselinePass) {
                if (-not $existingBaseline.PSObject.Properties['ProcessIdentity'] -or
                    -not (Test-ProcessIdentityMatch `
                        $existingBaseline.ProcessIdentity $processIdentity `
                        $ProcessId)) {
                    throw 'existing baseline belongs to another process instance (PID reuse or StartUtc mismatch)'
                }
                if ($useLog -and
                    $existingBaseline.PSObject.Properties['LogSessionIdentity'] -and
                    -not [string]::IsNullOrEmpty(
                        [string]$existingBaseline.LogSessionIdentity) -and
                    $existingBaseline.PSObject.Properties['LogByteWatermark'] -and
                    $existingBaseline.PSObject.Properties['RefreshSequenceWatermark'] -and
                    $existingBaseline.PSObject.Properties['Log'] -and
                    $null -ne $existingBaseline.Log -and
                    $existingBaseline.Log.PSObject.Properties['LatestSessionSettled'] -and
                    $null -ne $existingBaseline.Log.LatestSessionSettled) {
                    $trustedBaseline = $existingBaseline
                }
            }
        }
        $processStartUtc = [datetime]::Parse(
            [string]$processIdentity.StartUtc).ToUniversalTime()
        $expectedSession = if ($null -ne $trustedBaseline) {
            [string]$trustedBaseline.LogSessionIdentity
        } else { $null }
        $minimumOffset = if ($null -ne $trustedBaseline) {
            [int64]$trustedBaseline.LogByteWatermark
        } else { $null }
        $minimumSequence = if ($null -ne $trustedBaseline) {
            [uint64]$trustedBaseline.RefreshSequenceWatermark
        } else { $null }
        $snapshot = Get-LiveSnapshot $processStartUtc `
            $processIdentity $useLog $expectedSession $minimumOffset `
            $minimumSequence $false $trustedBaseline
        $snapshot | Select-Object ProcessId, Pass, ControllerCount, OverlayCount,
            MonitorCount, MonitorRects, OverlayRects, TaskbarState,
            TaskbarStatus, OverlayConvergenceMilliseconds,
            TaskbarReadyMilliseconds, Errors | Format-List
        if (-not $snapshot.Pass) { exit 1 }
        # Capture the watermark only after all baseline checks pass. A partial
        # failure can never replace the last known-good baseline.
        $snapshot | Add-Member -NotePropertyName BaselinePass `
            -NotePropertyValue $true -Force
        $snapshot | Add-Member -NotePropertyName ProcessIdentity `
            -NotePropertyValue $processIdentity -Force
        $snapshot | Add-Member -NotePropertyName LogSessionIdentity `
            -NotePropertyValue $(if ($useLog) {
                [string]$snapshot.Log.SessionIdentity
            } else { $null }) -Force
        $snapshot | Add-Member -NotePropertyName LogByteWatermark `
            -NotePropertyValue $(if ($useLog) {
                [int64]$snapshot.Log.FileLength
            } else { $null }) -Force
        $snapshot | Add-Member -NotePropertyName RefreshSequenceWatermark `
            -NotePropertyValue $(if ($useLog) {
                [uint64]$snapshot.Log.LastRefreshSequence
            } else { $null }) -Force
        Write-StateFile $snapshot $StatePath
        exit 0
    }

    $beforeSnapshot = $null
    if ($PSCmdlet.ParameterSetName -eq 'Poll' -and
        [string]::IsNullOrWhiteSpace($BeforeStatePath)) {
        throw 'Poll requires -BeforeStatePath for a bounded physical-change probe'
    }
    if ($PSCmdlet.ParameterSetName -eq 'After') {
        $beforeSnapshot = Read-StateFile $StatePath
    } elseif ($PSCmdlet.ParameterSetName -eq 'Poll' -and
              -not [string]::IsNullOrWhiteSpace($BeforeStatePath)) {
        $beforeSnapshot = Read-StateFile $BeforeStatePath
    }
    if ($null -ne $beforeSnapshot) {
        if (-not $beforeSnapshot.PSObject.Properties['BaselinePass'] -or
            -not [bool]$beforeSnapshot.BaselinePass) {
            throw 'state file is not a successful baseline'
        }
        if (-not $beforeSnapshot.PSObject.Properties['ProcessIdentity'] -or
            [int]$beforeSnapshot.ProcessIdentity.ProcessId -ne $ProcessId -or
            [datetime]::Parse([string]$beforeSnapshot.ProcessIdentity.StartUtc).ToUniversalTime() -ne
                [datetime]::Parse([string]$processIdentity.StartUtc).ToUniversalTime()) {
            throw 'state file belongs to another process instance'
        }
        if ($useLog -and
            (-not $beforeSnapshot.PSObject.Properties['LogSessionIdentity'] -or
             [string]::IsNullOrEmpty(
                 [string]$beforeSnapshot.LogSessionIdentity) -or
             -not $beforeSnapshot.PSObject.Properties['LogByteWatermark'] -or
             -not $beforeSnapshot.PSObject.Properties['RefreshSequenceWatermark'])) {
            throw 'state file has no bound log-session watermark; recapture with -RequireLog'
        }
    }

    # Poll starts before the physical action and therefore owns a precise
    # evidence window. After still uses the saved byte/sequence watermarks to
    # reject every line that existed at Before time.
    $phaseStartUtc = if ($PSCmdlet.ParameterSetName -eq 'Poll') {
        $invocationUtc
    } elseif ($null -ne $beforeSnapshot) {
        [datetime]::Parse($beforeSnapshot.CapturedUtc).ToUniversalTime()
    } else { $invocationUtc }
    $expectedSession = if ($null -ne $beforeSnapshot) {
        [string]$beforeSnapshot.LogSessionIdentity
    } else { $null }
    $minimumOffset = if ($null -ne $beforeSnapshot) {
        [int64]$beforeSnapshot.LogByteWatermark
    } else { $null }
    $minimumSequence = if ($null -ne $beforeSnapshot) {
        [uint64]$beforeSnapshot.RefreshSequenceWatermark
    } else { $null }
    $needRefresh = $RequireRefreshLog

    $stopwatch = [Diagnostics.Stopwatch]::StartNew()
    $snapshot = $null
    do {
        try {
            $snapshot = Get-LiveSnapshot $phaseStartUtc $processIdentity `
                $useLog $expectedSession $minimumOffset $minimumSequence `
                $needRefresh $beforeSnapshot
            $identityErrors = @()
            if ($useLog -and $null -ne $beforeSnapshot) {
                $identityErrors = @(
                    Compare-DisplayIdentity $beforeSnapshot $snapshot)
            }
            if (@($identityErrors).Count -gt 0) {
                $snapshot.Pass = $false
                $snapshot.Errors = @($snapshot.Errors) + @($identityErrors)
            }
        } catch {
            $snapshot = [pscustomobject]@{
                Pass = $false
                Errors = @($_.Exception.Message) +
                    @($_.InvocationInfo.PositionMessage | Where-Object {
                        -not [string]::IsNullOrWhiteSpace($_)
                    })
            }
        }
        if ($snapshot.Pass) { break }
        if ($stopwatch.ElapsedMilliseconds -lt $TimeoutMilliseconds) {
            Start-Sleep -Milliseconds $PollIntervalMilliseconds
        }
    } while ($stopwatch.ElapsedMilliseconds -lt $TimeoutMilliseconds)
    $stopwatch.Stop()

    $pass = $snapshot.Pass -and
            $stopwatch.ElapsedMilliseconds -le $TimeoutMilliseconds
    $result = [pscustomobject]@{
        ProcessId = $ProcessId
        Pass = $pass
        # Compatibility: this remains the wall time spent by this probe call,
        # not either production convergence milestone below.
        ConvergenceMilliseconds = $stopwatch.ElapsedMilliseconds
        ConvergenceMillisecondsKind = 'probe_observation_legacy'
        ProbeObservationMilliseconds = $stopwatch.ElapsedMilliseconds
        OverlayConvergenceMilliseconds =
            if ($snapshot.PSObject.Properties[
                    'OverlayConvergenceMilliseconds']) {
                $snapshot.OverlayConvergenceMilliseconds
            } else { $null }
        TaskbarReadyMilliseconds =
            if ($snapshot.PSObject.Properties['TaskbarReadyMilliseconds']) {
                $snapshot.TaskbarReadyMilliseconds
            } else { $null }
        ControllerCount = if ($snapshot.PSObject.Properties['ControllerCount']) { $snapshot.ControllerCount } else { $null }
        OverlayCount = if ($snapshot.PSObject.Properties['OverlayCount']) { $snapshot.OverlayCount } else { $null }
        MonitorCount = if ($snapshot.PSObject.Properties['MonitorCount']) { $snapshot.MonitorCount } else { $null }
        MonitorRects = if ($snapshot.PSObject.Properties['MonitorRects']) { @($snapshot.MonitorRects) } else { @() }
        OverlayRects = if ($snapshot.PSObject.Properties['OverlayRects']) { @($snapshot.OverlayRects) } else { @() }
        TaskbarState = if ($snapshot.PSObject.Properties['TaskbarState']) {
            [string]$snapshot.TaskbarState
        } else { 'unknown' }
        TaskbarStatus = if ($snapshot.PSObject.Properties['TaskbarStatus']) {
            [string]$snapshot.TaskbarStatus
        } else { 'unknown' }
        RefreshLogCount = if ($snapshot.PSObject.Properties['Log'] -and
                                 $null -ne $snapshot.Log) {
            @($snapshot.Log.RefreshLines).Count
        } else { 0 }
        Errors = @($snapshot.Errors)
    }
    $result | Format-List

    if ($PSCmdlet.ParameterSetName -eq 'Poll' -and
              -not [string]::IsNullOrWhiteSpace($AfterStatePath)) {
        Write-StateFile $snapshot $AfterStatePath
    }
    if (-not $result.Pass) { exit 1 }
}
finally {
    if ($previousContext -ne [IntPtr]::Zero) {
        [void][YukiM3Probe]::SetThreadDpiAwarenessContext($previousContext)
    }
}

<#
Physical acceptance workflow (run in an ordinary PowerShell console):

  $yukiPid = (Get-Process yuki_windows).Id
  $state = Join-Path $env:TEMP 'yuki-m3-state.json'

  # Capture the stable starting topology before changing Windows display settings.
  .\tests\windows\M3LiveProbe.ps1 -ProcessId $yukiPid -Before -StatePath $state -RequireLog

  # Change exactly one physical condition, then validate it against the saved
  # byte/sequence watermark. For the strictest operation-time window, start
  # Poll immediately before making the physical change instead.
  .\tests\windows\M3LiveProbe.ps1 -ProcessId $yukiPid -After -StatePath $state `
      -TimeoutMilliseconds 2000 -RequireLog -RequireRefreshLog

  # Start this command, then make one physical change while it is polling.
  # It does not overwrite the baseline and may save a distinct result.
  .\tests\windows\M3LiveProbe.ps1 -ProcessId $yukiPid -Poll `
      -BeforeStatePath $state -AfterStatePath "$state.after.json" `
      -TimeoutMilliseconds 2000 -RequireLog -RequireRefreshLog

Repeat Before -> one physical operation -> After for negative-X placement,
disconnect/reconnect, rotation, primary-display switch, and clone/extend mode.
Every failure exits nonzero. Omit RequireRefreshLog only with an older binary
that does not yet emit machine-readable m3_topology_refresh diagnostics.
#>
