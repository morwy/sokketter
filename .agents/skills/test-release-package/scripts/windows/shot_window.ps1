param(
    [Parameter(Mandatory = $true)][string]$Out,
    [string]$ProcessName = 'sokketter'
)
# Captures the main window of the given process from the screen, including its title bar, and
# prints the window rectangle in physical pixels (useful for position checks).
Add-Type -AssemblyName System.Drawing
Add-Type @"
using System;
using System.Runtime.InteropServices;
public class PtrShotWindow {
  [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L, T, R, B; }
  [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
  [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
  [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
}
"@
[PtrShotWindow]::SetProcessDPIAware() | Out-Null
$process = Get-Process $ProcessName | Where-Object { $_.MainWindowHandle -ne 0 } | Select-Object -First 1
if (-not $process) { throw "no window of process '$ProcessName'" }
$handle = $process.MainWindowHandle
[PtrShotWindow]::SetForegroundWindow($handle) | Out-Null
Start-Sleep -Milliseconds 400
$rect = New-Object PtrShotWindow+RECT
[PtrShotWindow]::GetWindowRect($handle, [ref]$rect) | Out-Null
$width = $rect.R - $rect.L
$height = $rect.B - $rect.T
$bitmap = New-Object System.Drawing.Bitmap $width, $height
$graphics = [System.Drawing.Graphics]::FromImage($bitmap)
$graphics.CopyFromScreen($rect.L, $rect.T, 0, 0, $bitmap.Size)
$bitmap.Save($Out, [System.Drawing.Imaging.ImageFormat]::Png)
"rect L=$($rect.L) T=$($rect.T) W=$width H=$height -> $Out"
