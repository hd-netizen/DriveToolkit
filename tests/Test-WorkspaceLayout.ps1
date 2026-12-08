param([Parameter(Mandatory)][string]$Executable)

$ErrorActionPreference = 'Stop'
$fixture = Join-Path $env:RUNNER_TEMP ("workspace-" + [guid]::NewGuid())
$source = Join-Path $fixture 'source'
New-Item -ItemType Directory -Path $source -Force | Out-Null
$process = $null
try {
    $app = Join-Path $fixture 'DriveToolkit-portable.exe'
    Copy-Item -LiteralPath $Executable -Destination $app
    "[Options]`r`nShowElevationPrompt=0`r`nAutoElevate=0" |
        Set-Content -LiteralPath (Join-Path $fixture 'DriveToolkit-portable.ini') -Encoding ascii
    Set-Content -LiteralPath (Join-Path $source 'sample.txt') -Value 'layout fixture'
    Add-Type @'
using System;
using System.Runtime.InteropServices;
public static class WorkspaceUi {
    [DllImport("user32.dll")] public static extern IntPtr GetDlgItem(IntPtr parent, int id);
    [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr window);
    [DllImport("user32.dll")] public static extern bool IsWindowEnabled(IntPtr window);
    [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr window, uint message, IntPtr wParam, IntPtr lParam);
}
'@
    $process = Start-Process -FilePath $app -ArgumentList ('"{0}"' -f $source) -PassThru
    function Wait-For([scriptblock]$condition) {
        for ($i = 0; $i -lt 100; $i++) {
            $process.Refresh()
            if ($process.HasExited) { throw 'DriveToolkit exited during its interactive workspace smoke test.' }
            if (& $condition) { return }
            Start-Sleep -Milliseconds 100
        }
        throw "Timed out waiting for layout: $condition"
    }
    Wait-For { $process.MainWindowHandle -ne [IntPtr]::Zero }
    $window = $process.MainWindowHandle
    $analyzer = [WorkspaceUi]::GetDlgItem($window, 33001)
    $transfer = [WorkspaceUi]::GetDlgItem($window, 33003)
    $scan = [WorkspaceUi]::GetDlgItem($window, 33010)
    $export = [WorkspaceUi]::GetDlgItem($window, 33011)
    $recover = [WorkspaceUi]::GetDlgItem($window, 33012)
    Wait-For { [WorkspaceUi]::IsWindowVisible($scan) -and [WorkspaceUi]::IsWindowEnabled($export) }
    if ([WorkspaceUi]::IsWindowVisible($recover)) { throw 'Recovery button is visible in the analyzer.' }
    # Dispatch the standard button-click notification through the native frame.
    [void][WorkspaceUi]::PostMessage($window, 0x0111, [IntPtr]33003, $transfer)
    Wait-For { [WorkspaceUi]::IsWindowVisible($recover) -and ![WorkspaceUi]::IsWindowVisible($scan) }
    [void][WorkspaceUi]::PostMessage($window, 0x0111, [IntPtr]33001, $analyzer)
    Wait-For { [WorkspaceUi]::IsWindowVisible($scan) -and ![WorkspaceUi]::IsWindowVisible($recover) }
    [void][WorkspaceUi]::PostMessage($window, 0x0010, [IntPtr]::Zero, [IntPtr]::Zero)
    if (!$process.WaitForExit(10000)) { throw 'The interactive workspace did not close.' }
}
finally {
    if ($process -and !$process.HasExited) { $process.Kill(); $process.WaitForExit() }
    if (Test-Path -LiteralPath $fixture) { Remove-Item -LiteralPath $fixture -Recurse -Force }
}
