param(
    [Parameter(Mandatory = $true)][string]$Title,
    [int]$X = -1,
    [int]$Y = -1,
    [string]$Out
)
# Clicks with the real mouse at logical client coordinates (X, Y) of the top-level window with
# the exact title, e.g. a tab of the 'License Dialog' that the MCP tools cannot address. Pass
# X/Y = -1 to only capture. With -Out, the window (including its title bar) is captured afterwards.
Add-Type -AssemblyName System.Drawing
Add-Type @"
using System;
using System.Runtime.InteropServices;
public class PtrClickWindow {
  [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L, T, R, B; }
  [StructLayout(LayoutKind.Sequential)] public struct POINT { public int X, Y; }
  [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern IntPtr FindWindow(string c, string t);
  [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
  [DllImport("user32.dll")] public static extern bool ClientToScreen(IntPtr h, ref POINT p);
  [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
  [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
  [DllImport("user32.dll")] public static extern void mouse_event(int f, int x, int y, int d, int e);
  [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
  [DllImport("user32.dll")] public static extern uint GetDpiForWindow(IntPtr h);
}
"@
[PtrClickWindow]::SetProcessDPIAware() | Out-Null
# [NullString]::Value: passing $null would arrive as "" and match no window class.
$handle = [PtrClickWindow]::FindWindow([NullString]::Value, $Title)
if ($handle -eq [IntPtr]::Zero) { throw "window '$Title' not found" }
[PtrClickWindow]::SetForegroundWindow($handle) | Out-Null
Start-Sleep -Milliseconds 300
$scale = [PtrClickWindow]::GetDpiForWindow($handle) / 96.0
if ($X -ge 0 -and $Y -ge 0) {
    $point = New-Object PtrClickWindow+POINT
    $point.X = [int]($X * $scale)
    $point.Y = [int]($Y * $scale)
    [PtrClickWindow]::ClientToScreen($handle, [ref]$point) | Out-Null
    [PtrClickWindow]::SetCursorPos($point.X, $point.Y) | Out-Null
    [PtrClickWindow]::mouse_event(2, 0, 0, 0, 0)   # left button down
    [PtrClickWindow]::mouse_event(4, 0, 0, 0, 0)   # left button up
    Start-Sleep -Milliseconds 600
}
if ($Out) {
    $rect = New-Object PtrClickWindow+RECT
    [PtrClickWindow]::GetWindowRect($handle, [ref]$rect) | Out-Null
    $bitmap = New-Object System.Drawing.Bitmap ($rect.R - $rect.L), ($rect.B - $rect.T)
    $graphics = [System.Drawing.Graphics]::FromImage($bitmap)
    $graphics.CopyFromScreen($rect.L, $rect.T, 0, 0, $bitmap.Size)
    $bitmap.Save($Out, [System.Drawing.Imaging.ImageFormat]::Png)
    "saved $Out"
}
