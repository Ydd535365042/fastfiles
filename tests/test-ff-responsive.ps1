# Test the responsive layouts in a fresh data directory. All messages target the process started below.
param([ValidateSet('light','dark')][string]$Theme = 'light')
$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot
$exe = if ($env:FF_TEST_EXE) { $env:FF_TEST_EXE } else { Join-Path $repo 'build\Release\FastFiles.exe' }
$exe = (Resolve-Path -LiteralPath $exe).Path
if ($exe -notlike "$repo\build\*") { throw "Expected a FastFiles executable under the build folder: $exe" }
$root = Join-Path $env:TEMP ('ff-test-responsive-' + [guid]::NewGuid().ToString('N'))
$env:FASTFILES_DATA = Join-Path $root 'data'
$files = Join-Path $root 'files'
New-Item -ItemType Directory -Path $env:FASTFILES_DATA,$files | Out-Null
$file = Join-Path $files 'Example.txt'
[IO.File]::WriteAllText($file, 'File to preview')
[IO.File]::WriteAllLines((Join-Path $env:FASTFILES_DATA 'settings.txt'),
    @("theme=$Theme",'theme.backdrop=solid','instance.single=0','tray=0','background=0','layout.default=details','language=en-US'))

Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
using System.Text;
public static class FFResponsive {
    [StructLayout(LayoutKind.Sequential)] public struct RECT {
        public int L, T, R, B;
        public int Width { get { return R-L; } }
    }
    [StructLayout(LayoutKind.Sequential)] struct Gui {
        public int Size, Flags;
        public IntPtr Active, Focus, Capture, Menu, MoveSize, Caret;
        public RECT CaretRect;
    }
    delegate bool EnumProc(IntPtr h, IntPtr data);
    [DllImport("user32.dll")] static extern bool EnumThreadWindows(uint t, EnumProc fn, IntPtr data);
    [DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr h, IntPtr pid);
    [DllImport("user32.dll")] static extern bool GetGUIThreadInfo(uint t, ref Gui gui);
    [DllImport("user32.dll", CharSet=CharSet.Unicode)] static extern int GetClassName(IntPtr h, StringBuilder text, int len);
    [DllImport("user32.dll", CharSet=CharSet.Unicode)] static extern int GetWindowText(IntPtr h, StringBuilder text, int len);
    [DllImport("user32.dll")] static extern bool GetWindowRect(IntPtr h, out RECT r);
    [DllImport("user32.dll")] public static extern int GetWindowRgnBox(IntPtr h, out RECT r);
    [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr h);
    [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
    [DllImport("user32.dll")] public static extern uint GetDpiForWindow(IntPtr h);
    [DllImport("user32.dll")] public static extern bool IsZoomed(IntPtr h);
    [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern IntPtr GetProp(IntPtr h, string name);
    [DllImport("user32.dll", CharSet=CharSet.Unicode)]
    public static extern IntPtr FindWindowEx(IntPtr parent, IntPtr after, string cls, string title);
    [DllImport("user32.dll")] public static extern IntPtr GetDlgItem(IntPtr h, int id);
    [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr h, IntPtr after, int x, int y, int w, int height, uint flags);
    [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr h, uint msg, IntPtr wp, IntPtr lp);
    [DllImport("user32.dll")] public static extern IntPtr SendMessage(IntPtr h, uint msg, IntPtr wp, IntPtr lp);
    [DllImport("user32.dll", EntryPoint="SendMessageW", CharSet=CharSet.Unicode)]
    public static extern IntPtr SetText(IntPtr h, uint msg, IntPtr wp, string text);
    public static RECT Rect(IntPtr h) { RECT r; GetWindowRect(h, out r); return r; }
    public static string Text(IntPtr h) {
        var s = new StringBuilder(256); GetWindowText(h, s, s.Capacity); return s.ToString();
    }
    public static IntPtr Focus(IntPtr h) {
        var gui = new Gui { Size = Marshal.SizeOf(typeof(Gui)) };
        return GetGUIThreadInfo(GetWindowThreadProcessId(h, IntPtr.Zero), ref gui) ? gui.Focus : IntPtr.Zero;
    }
    public static IntPtr Popup(IntPtr h, string cls) {
        IntPtr found = IntPtr.Zero;
        EnumThreadWindows(GetWindowThreadProcessId(h, IntPtr.Zero), (c, data) => {
            var s = new StringBuilder(80); GetClassName(c, s, s.Capacity);
            if (!IsWindowVisible(c) || s.ToString() != cls) return true;
            found = c; return false;
        }, IntPtr.Zero);
        return found;
    }
}
'@

function Check($message, [bool]$ok) {
    if (-not $ok) { throw $message }
    Write-Output "PASS $message"
}
function WaitFor($get) {
    $timer = [Diagnostics.Stopwatch]::StartNew()
    do { $value = & $get; if ($value -and $value -ne [IntPtr]::Zero) { return $value }; Start-Sleep -Milliseconds 50 }
    while ($timer.ElapsedMilliseconds -lt 5000)
    throw 'Expected test window or popup did not appear'
}
function Dip([int]$v) { [int][Math]::Round($v * $dpi / 96.0, [MidpointRounding]::AwayFromZero) }
function Pos([int]$w,[int]$ht) {
    if (-not [FFResponsive]::SetWindowPos($h,[IntPtr]::Zero,160,100,(Dip $w),(Dip $ht),0x14)) { throw 'SetWindowPos failed' }
}
function Send([int]$msg,[int]$w=0,[int]$l=0) {
    [void][FFResponsive]::SendMessage($h,$msg,[IntPtr]$w,[IntPtr]$l)
}
function Cmd($id) {
    [void][FFResponsive]::SendMessage($h,0x111,[IntPtr]$id,[FFResponsive]::GetDlgItem($h,107))
}
function VisiblePanes {
    $pane = [IntPtr]::Zero
    while (($pane = [FFResponsive]::FindWindowEx($h,$pane,'FastFiles.TabHost',$null)) -ne [IntPtr]::Zero) {
        if ([FFResponsive]::IsWindowVisible($pane)) { [FFResponsive]::Rect($pane) }
    }
}
$header = [IO.File]::ReadAllText((Join-Path $repo 'src\MainWindow.h'))
$enum = [regex]::Match($header, '(?s)ActToggleHidden = 400,(.*?)ActLast').Groups[1].Value
$names = @('ActToggleHidden') + (($enum -replace '\s','').Split(',') | Where-Object { $_ })
$actions = @{}
for ($i=0; $i -lt $names.Count; $i++) { $actions[$names[$i]] = 400 + $i }
[void][FFResponsive]::SetProcessDPIAware()

$p = Start-Process $exe -ArgumentList ('"{0}"' -f $file) -PassThru
try {
    $h = WaitFor { $p.Refresh(); if ($p.HasExited) { throw 'FastFiles exited during startup' }; $p.MainWindowHandle }
    if ($p.Path -ne $exe) { throw 'Unexpected process path' }
    try { $dpi = [FFResponsive]::GetDpiForWindow($h) } catch { $dpi = 96 }
    $bar = [FFResponsive]::GetDlgItem($h,109)
    $tabs = [FFResponsive]::GetDlgItem($h,100)
    $search = [FFResponsive]::GetDlgItem($h,111)
    $side = [FFResponsive]::GetDlgItem($h,113)
    $info = [FFResponsive]::GetDlgItem($h,114)
    $settings = [FFResponsive]::GetDlgItem($h,120)
    $status = [FFResponsive]::GetDlgItem($h,107)
    Pos 1120 700
    Start-Sleep -Milliseconds 500

    $frame = [FFResponsive]::Rect($h)
    $settingsBefore = [FFResponsive]::Rect($settings)
    $statusBefore = [FFResponsive]::Rect($status)
    Check 'Settings and status are visible before resizing' (
        [FFResponsive]::IsWindowVisible($settings) -and [FFResponsive]::IsWindowVisible($status))
    Send 0x0231
    foreach ($step in @(8,16,8,-6,-12,0)) {
        Pos (1120+$step) (700+$step)
        $next = [FFResponsive]::Rect($h)
        $settingsNow = [FFResponsive]::Rect($settings)
        $statusNow = [FFResponsive]::Rect($status)
        if ($settingsNow.L - $next.L -ne $settingsBefore.L - $frame.L -or
            $next.B - $settingsNow.B -ne $frame.B - $settingsBefore.B -or
            $next.R - $statusNow.R -ne $frame.R - $statusBefore.R -or
            $next.B - $statusNow.B -ne $frame.B - $statusBefore.B) {
            throw "Bottom controls lost their edge offsets on resize step $step"
        }
    }
    Send 0x0232
    Check 'Settings and status keep their bottom edge offsets during resize' $true

    $midX = ($frame.L + $frame.R) -shr 1
    $midY = ($frame.T + $frame.B) -shr 1
    $edge = Dip 4
    foreach ($target in @(@(($frame.L+$edge),$midY,10),@(($frame.R-$edge),$midY,11),
                          @($midX,($frame.B-$edge),15),@(($frame.R-$edge),($frame.B-$edge),17))) {
        $point = $target[0] + ($target[1] -shl 16)
        Check "Resize edge returns hit code $($target[2])" (
            [FFResponsive]::SendMessage($h,0x84,[IntPtr]::Zero,[IntPtr]$point) -eq [IntPtr]$target[2])
    }
    $region = New-Object 'FFResponsive+RECT'
    if ([FFResponsive]::GetWindowRgnBox($h,[ref]$region) -ne 0) {
        $leftPoint = ($frame.L+$edge) + ($midY -shl 16)
        $bottomLeft = ($frame.L+$edge) + (($frame.B-$edge) -shl 16)
        $settingsPoint = ($frame.L+(Dip 30)) + (($frame.B-(Dip 22)) -shl 16)
        Check 'Sidebar and Settings yield the resize band' (
            [FFResponsive]::SendMessage($side,0x84,[IntPtr]::Zero,[IntPtr]$leftPoint) -eq [IntPtr](-1) -and
            [FFResponsive]::SendMessage($settings,0x84,[IntPtr]::Zero,[IntPtr]$bottomLeft) -eq [IntPtr](-1))
        Check 'Settings still owns the button interior' (
            [FFResponsive]::SendMessage($settings,0x84,[IntPtr]::Zero,[IntPtr]$settingsPoint) -eq [IntPtr]1)
    }

    Cmd $actions.ActFocusSearch
    [void][FFResponsive]::SetText($search,0xC,[IntPtr]::Zero,'Example')
    $popup = WaitFor { [FFResponsive]::Popup($h,'FastFiles.SearchSuggest') }
    Start-Sleep -Milliseconds 400
    $before = ([FFResponsive]::Rect($popup)).R - ([FFResponsive]::Rect($search)).R
    Send 0x0231
    Pos 1000 700
    Send 0x0232
    $after = ([FFResponsive]::Rect($popup)).R - ([FFResponsive]::Rect($search)).R
    Check 'Search suggestions follow the search field' ([FFResponsive]::IsWindowVisible($popup) -and [Math]::Abs($before - $after) -le 2)
    Cmd $actions.ActFocusAddress

    Cmd $actions.ActDetailsPane
    $origin = [FFResponsive]::Rect($tabs)
    $gripX = ([FFResponsive]::Rect($info)).L - $origin.L - (Dip 5)
    $gripY = (Dip 220) -shl 16
    $initialInfo = [FFResponsive]::Rect($info)
    Send 0x201 1 ($gripX + $gripY)
    Send 0x200 1 ($gripX + $gripY)
    Check 'Grabbing the details splitter keeps its position' (([FFResponsive]::Rect($info)).Width -eq $initialInfo.Width)
    Send 0x200 1 ($gripX + (Dip 12) + $gripY)
    Send 0x202 0 ($gripX + (Dip 12) + $gripY)
    Check 'Details splitter tracks the mouse displacement' (
        [Math]::Abs($initialInfo.Width - ([FFResponsive]::Rect($info)).Width - (Dip 12)) -le 1)
    $wideInfo = [FFResponsive]::Rect($info)
    foreach ($w in @(955,954,955,954)) {
        Pos $w 700
        $current = [FFResponsive]::Rect($info)
        if ($current.T -ne $wideInfo.T) { throw 'The details pane changed sides near the width threshold' }
    }
    Check 'Details stay on the same side near the breakpoint' ([FFResponsive]::IsWindowVisible($info))
    Pos 900 700
    Check 'Details move underneath when clearly narrower' (([FFResponsive]::Rect($info)).T -gt $wideInfo.T)
    Pos 900 360
    Check 'A short window uses the side position when the pane fits' ([FFResponsive]::IsWindowVisible($info) -and ([FFResponsive]::Rect($info)).T -eq $wideInfo.T)
    Cmd $actions.ActDetailsPane

    Pos 1120 700
    $origin = [FFResponsive]::Rect($tabs)
    $from = ([FFResponsive]::Rect($side)).R - $origin.L + (Dip 3)
    $to = Dip 599
    $y = (Dip 180) -shl 16
    $initialSide = [FFResponsive]::Rect($side)
    Send 0x201 1 ($from + $y)
    Send 0x200 1 ($from + $y)
    Check 'Grabbing the sidebar splitter keeps its position' (([FFResponsive]::Rect($side)).Width -eq $initialSide.Width)
    Send 0x200 1 ($to + $y)
    Send 0x202 0 ($to + $y)
    $wideSide = [FFResponsive]::Rect($side)
    Pos 560 460
    Check 'Wide sidebar leaves room for the file area when resized' (
        $wideSide.Width -gt (Dip 550) -and ([FFResponsive]::Rect($bar)).Width -ge (Dip 290))

    Cmd $actions.ActFocusSearch
    $stops = for ($i=0; $i -lt 30; $i++) {
        $focus = [FFResponsive]::Focus($h)
        if ($focus -eq [IntPtr]::Zero) { throw 'Test window lost focus' }
        [void][FFResponsive]::PostMessage($focus,0x100,[IntPtr]9,[IntPtr]1)
        Start-Sleep -Milliseconds 35
        if ([FFResponsive]::Focus($h) -eq $bar) { [FFResponsive]::Text($bar) }
    }
    Check 'Tab reaches More and skips the overflowed Sort button' (
        ($stops -contains 'More options...') -and ($stops -notcontains 'Sorting and grouping'))

    Cmd $actions.ActToggleCompact
    $address = [FFResponsive]::GetDlgItem($h,108)
    Check 'Compact overlay leaves room for the address and search fields' (
        ([FFResponsive]::Rect($address)).Width -ge (Dip 100) -and ([FFResponsive]::Rect($search)).Width -ge (Dip 80))
    Pos 320 350
    Check 'Minimum compact width keeps both fields usable' (
        ([FFResponsive]::Rect($address)).Width -ge (Dip 100) -and ([FFResponsive]::Rect($search)).Width -ge (Dip 80))
    Cmd $actions.ActToggleCompact
    Pos 1120 700
    Check 'Widening restores the saved sidebar width' (([FFResponsive]::Rect($side)).Width -eq $wideSide.Width)

    $frame = [FFResponsive]::Rect($h)
    if ([FFResponsive]::GetProp($h,'FastFiles.NativeCaption') -ne [IntPtr]::Zero) {
        $captionPoint = ($frame.R - (Dip 28)) + (($frame.T + (Dip 14)) -shl 16)
        $hit = [FFResponsive]::SendMessage($h,0x84,[IntPtr]::Zero,[IntPtr]$captionPoint)
        Check 'The system close button owns its hit area' ($hit -eq [IntPtr]20)
    }
    Send 0x112 0xF030
    Check 'Window can maximize' ([FFResponsive]::IsZoomed($h))
    Send 0x112 0xF120
    Check 'Restore returns the window to its previous width' (
        -not [FFResponsive]::IsZoomed($h) -and ([FFResponsive]::Rect($h)).Width -eq $frame.Width)

    Cmd $actions.ActSplitVertical
    $panes = @(VisiblePanes | Sort-Object L)
    Check 'Vertical split displays two panes' ($panes.Count -eq 2)
    $origin = [FFResponsive]::Rect($tabs)
    $gripX = $panes[0].R - $origin.L + (Dip 1)
    $gripY = ($panes[0].T - $origin.T + (Dip 42)) -shl 16
    Send 0x201 1 ($gripX + $gripY)
    Send 0x200 1 ($gripX + $gripY)
    $beforeMove = @(VisiblePanes | Sort-Object L)
    Check 'Grabbing the dual-pane splitter keeps its position' ($beforeMove[0].Width -eq $panes[0].Width)
    Send 0x200 1 ($gripX + (Dip 12) + $gripY)
    Send 0x202 0 ($gripX + (Dip 12) + $gripY)
    $afterMove = @(VisiblePanes | Sort-Object L)
    Check 'Dual-pane splitter tracks the mouse displacement' (
        [Math]::Abs($afterMove[0].Width - $panes[0].Width - (Dip 12)) -le 1)
} finally {
    if (-not $p.HasExited -and $p.Path -eq $exe) {
        [void]$p.CloseMainWindow()
        if (-not $p.WaitForExit(2000)) { $p.Kill(); [void]$p.WaitForExit(2000) }
    }
}
