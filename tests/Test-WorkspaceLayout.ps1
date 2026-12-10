param(
    [Parameter(Mandatory)][string]$Executable,
    [string]$PreviewDirectory,
    [switch]$Dark
)

$ErrorActionPreference = 'Stop'
$fixture = Join-Path $env:RUNNER_TEMP ("workspace-" + [guid]::NewGuid())
$source = Join-Path $fixture 'source'
New-Item -ItemType Directory -Path $source -Force | Out-Null
$process = $null
try {
    $app = Join-Path $fixture 'DriveToolkit-portable.exe'
    Copy-Item -LiteralPath $Executable -Destination $app
    $filingDestination = Join-Path $fixture 'lists'
    $baseline = Join-Path $fixture 'baseline.txt'
    New-Item -ItemType Directory -Path $filingDestination | Out-Null
    @"
[Options]
ShowElevationPrompt=0
AutoElevate=0
DarkMode=$([int][bool]$Dark)
[Transfer]
LastFilingList=$(Join-Path $filingDestination 'previous.tsv')
[Inventory]
LastComparisonBaseline=$baseline
"@ |
        Set-Content -LiteralPath (Join-Path $fixture 'DriveToolkit-portable.ini') -Encoding ascii
    $samples = @{ 'Video.mp4' = 920; 'Photo.jpg' = 480; 'Backup.zip' = 420
        'Document.txt' = 250; 'App.msi' = 180; 'Other.bin' = 110 }
    foreach ($sample in $samples.GetEnumerator()) {
        # File names and sizes exercise the extension grouping without using real media.
        [IO.File]::WriteAllBytes((Join-Path $source $sample.Key), [byte[]]::new($sample.Value * 1024))
    }
    $nested = Join-Path $source 'Project\Archive'
    New-Item -ItemType Directory -Path $nested -Force | Out-Null
    [IO.File]::WriteAllBytes((Join-Path $nested 'Records.pdf'), [byte[]]::new(2MB))
    $deep = Join-Path $source ('Project\Archive\' + ('Level\' * 14) + '日本語-é-資料')
    New-Item -ItemType Directory -Path $deep -Force | Out-Null
    New-Item -ItemType Directory -Path (Join-Path $source 'Empty folder') | Out-Null
    [IO.File]::WriteAllBytes((Join-Path $deep ('資料-' + ('é' * 80) + '.txt')), [byte[]]::new(128))
    $oldFile = Join-Path $source 'Only in baseline.txt'
    [IO.File]::WriteAllText($oldFile, 'baseline')
    $baselineJob = Start-Process -FilePath $app -ArgumentList ('/saveto "{0}" "{1}"' -f $baseline, $source) -PassThru
    if (!$baselineJob.WaitForExit(60000)) { $baselineJob.Kill(); throw 'Baseline snapshot save timed out.' }
    if ($baselineJob.ExitCode -ne 0) { throw 'Baseline snapshot save failed.' }
    Remove-Item -LiteralPath $oldFile
    [IO.File]::WriteAllText((Join-Path $source 'Document.txt'), ('Preview fixture' + [string]::new([char]'a', 251KB)))
    [IO.File]::WriteAllBytes((Join-Path $source 'Photo.jpg'), [Convert]::FromBase64String('iVBORw0KGgoAAAANSUhEUgAAACAAAAAgCAIAAAD8GO2jAAAAL0lEQVR4nGMQaj9FEnqx3ZkkxDBqwagFoxaMWjBqwagFoxaMWjBqwagFoxYMFQsAB4GKWwaAKc8AAAAASUVORK5CYII='))
    $large = Join-Path $source 'Large folder'
    New-Item -ItemType Directory -Path $large | Out-Null
    foreach ($n in 1..2048) {
        [IO.File]::WriteAllBytes((Join-Path $large ('Entry-{0:D4}.dat' -f $n)), [byte[]]::new(0))
    }
    $snapshot = Join-Path $fixture 'saved-inventory.txt'
    $snapshotJob = Start-Process -FilePath $app -ArgumentList ('/saveto "{0}" "{1}"' -f $snapshot, $source) -PassThru
    if (!$snapshotJob.WaitForExit(60000)) { $snapshotJob.Kill(); throw 'Snapshot save timed out.' }
    if ($snapshotJob.ExitCode -ne 0) { throw 'Snapshot save failed.' }
    Add-Type @'
using System;
using System.Runtime.InteropServices;
public static class WorkspaceUi {
    [DllImport("user32.dll")] public static extern IntPtr GetMenu(IntPtr window);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern IntPtr FindWindowEx(
        IntPtr parent, IntPtr after, string className, string title);
    [DllImport("user32.dll")] public static extern IntPtr GetDlgItem(IntPtr parent, int id);
    [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr window);
    [DllImport("user32.dll")] public static extern bool IsWindowEnabled(IntPtr window);
    [StructLayout(LayoutKind.Sequential)] public struct Rect {
        public int Left, Top, Right, Bottom;
    }
    [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr window, IntPtr insertAfter,
        int x, int y, int cx, int cy, uint flags);
    [DllImport("user32.dll")] public static extern uint GetDpiForWindow(IntPtr window);
    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr window, out Rect rect);
    [DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr window, IntPtr dc, uint flags);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern IntPtr SendMessageTimeout(
        IntPtr window, uint message, IntPtr wParam, System.Text.StringBuilder lParam,
        uint flags, uint timeout, out IntPtr result);
    [DllImport("user32.dll", EntryPoint = "SendMessageW")] public static extern IntPtr Message(
        IntPtr window, uint message, IntPtr wParam, IntPtr lParam);
    [DllImport("user32.dll", EntryPoint = "SendMessageW", CharSet = CharSet.Unicode)] public static extern IntPtr SetText(
        IntPtr window, uint message, IntPtr wParam, string text);
    [DllImport("user32.dll")] public static extern IntPtr GetLastActivePopup(IntPtr owner);
    [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr window, uint message, IntPtr wParam, IntPtr lParam);
}
'@
    function Wait-For([scriptblock]$condition) {
        for ($i = 0; $i -lt 100; $i++) {
            $process.Refresh()
            if ($process.HasExited) { throw 'DriveToolkit exited during its interactive workspace smoke test.' }
            if (& $condition) { return }
            Start-Sleep -Milliseconds 100
        }
        throw "Timed out waiting for layout: $condition"
    }
    function Get-ControlText([IntPtr]$control) {
        $buffer = [Text.StringBuilder]::new(128)
        $result = [IntPtr]::Zero
        [void][WorkspaceUi]::SendMessageTimeout(
            $control, 0x000D, [IntPtr]$buffer.Capacity, $buffer, 2, 1000, [ref]$result)
        return $buffer.ToString()
    }

    function Save-WorkspacePreview([string]$name) {
        if (!$PreviewDirectory) { return }
        $bitmap = $null
        $graphics = $null
        try {
            Add-Type -AssemblyName System.Drawing
            $rect = [WorkspaceUi+Rect]::new()
            if (![WorkspaceUi]::GetWindowRect($window, [ref]$rect)) { throw 'Cannot read window size.' }
            $bitmap = [Drawing.Bitmap]::new(($rect.Right - $rect.Left), ($rect.Bottom - $rect.Top))
            $graphics = [Drawing.Graphics]::FromImage($bitmap)
            $dc = $graphics.GetHdc()
            try { $captured = [WorkspaceUi]::PrintWindow($window, $dc, 2) }
            finally { $graphics.ReleaseHdc($dc) }
            if (!$captured) { throw 'The runner did not provide a window capture.' }
            $colors = [Collections.Generic.HashSet[int]]::new()
            for ($y = 0; $y -lt $bitmap.Height; $y += 24) {
                for ($x = 0; $x -lt $bitmap.Width; $x += 24) {
                    [void]$colors.Add($bitmap.GetPixel($x, $y).ToArgb())
                }
            }
            if ($colors.Count -lt 5) { throw 'The capture lacks enough rendered window detail.' }
            New-Item -ItemType Directory -Path $PreviewDirectory -Force | Out-Null
            $bitmap.Save([IO.Path]::GetFullPath((Join-Path $PreviewDirectory $name)), [Drawing.Imaging.ImageFormat]::Png)
        }
        catch {
            $message = "Workspace preview unavailable for ${name}. $_"
            Write-Warning $message
            New-Item -ItemType Directory -Path $PreviewDirectory -Force | Out-Null
            Add-Content -LiteralPath (Join-Path $PreviewDirectory 'capture-unavailable.txt') -Value $message
        }
        finally {
            if ($graphics) { $graphics.Dispose() }
            if ($bitmap) { $bitmap.Dispose() }
        }
    }

    $process = Start-Process -FilePath $app -PassThru
    Wait-For { $process.MainWindowHandle -ne [IntPtr]::Zero }
    $window = $process.MainWindowHandle
    $scan = [WorkspaceUi]::GetDlgItem($window, 33010)
    $export = [WorkspaceUi]::GetDlgItem($window, 33011)
    Wait-For { [WorkspaceUi]::IsWindowVisible($scan) -and ![WorkspaceUi]::IsWindowEnabled($export) }
    [void][WorkspaceUi]::SetWindowPos($window, [IntPtr]::Zero, 20, 20, 940, 725, 0x0014)
    $startOpen = [WorkspaceUi]::GetDlgItem($window, 33021)
    $startBrowse = [WorkspaceUi]::GetDlgItem($window, 33012)
    if (![WorkspaceUi]::IsWindowVisible($startOpen) -or ![WorkspaceUi]::IsWindowVisible($startBrowse) -or [WorkspaceUi]::IsWindowVisible($export)) { throw 'Fresh launch must offer scan, browse and open only.' }
    Save-WorkspacePreview 'first-launch.png'
    [void][WorkspaceUi]::PostMessage($window, 0x0111, [IntPtr]33004, [IntPtr]::Zero)
    $emptyAudit = [WorkspaceUi]::GetDlgItem($window, 33023)
    Wait-For { [WorkspaceUi]::IsWindowVisible($emptyAudit) -and (Get-ControlText $emptyAudit) -eq 'Choose source…' }
    Save-WorkspacePreview 'audit-empty.png'
    [void][WorkspaceUi]::PostMessage($window, 0x0111, [IntPtr]33002, [IntPtr]::Zero)
    $live = [WorkspaceUi]::GetDlgItem($window, 33024)
    $liveList = [WorkspaceUi]::GetDlgItem($live, 33202)
    $livePeek = [WorkspaceUi]::GetDlgItem($live, 33203)
    $liveAddress = [WorkspaceUi]::GetDlgItem($live, 33208)
    $liveEdit = [WorkspaceUi]::GetDlgItem($live, 33230)
    $liveMode = [WorkspaceUi]::GetDlgItem($live, 33205)
    Wait-For {
        [WorkspaceUi]::IsWindowVisible($liveList) -and
        [int][WorkspaceUi]::Message($liveMode, 0x0147, [IntPtr]::Zero, [IntPtr]::Zero) -eq 3 -and
        [int][WorkspaceUi]::Message($liveList, 0x1004, [IntPtr]::Zero, [IntPtr]::Zero) -gt 0
    }
    [void][WorkspaceUi]::PostMessage($live, 0x0111, [IntPtr]33208, $liveAddress)
    Wait-For { [WorkspaceUi]::IsWindowVisible($liveEdit) }
    [void][WorkspaceUi]::SetText($liveEdit, 0x000C, [IntPtr]::Zero, $source)
    [void][WorkspaceUi]::PostMessage($liveEdit, 0x0100, [IntPtr]13, [IntPtr]1)
    Wait-For {
        (Get-ControlText $liveAddress) -eq $source -and
        [int][WorkspaceUi]::Message($liveList, 0x1004, [IntPtr]::Zero, [IntPtr]::Zero) -eq 9 -and
        [int][WorkspaceUi]::Message($livePeek, 0x1004, [IntPtr]::Zero, [IntPtr]::Zero) -eq 9
    }
    if ([WorkspaceUi]::IsWindowVisible([WorkspaceUi]::GetDlgItem($live, 33224))) { throw 'Live browsing unexpectedly exposes extraction.' }
    Save-WorkspacePreview 'explorer-live.png'
    [void][WorkspaceUi]::PostMessage($window, 0x0010, [IntPtr]::Zero, [IntPtr]::Zero)
    if (!$process.WaitForExit(10000)) { throw 'The empty workspace could not close.' }

    $metrics = [ordered]@{}
    $timing = [Diagnostics.Stopwatch]::StartNew()
    $process = Start-Process -FilePath $app -ArgumentList ('/loadfrom "{0}"' -f $snapshot) -PassThru
    Wait-For { $process.MainWindowHandle -ne [IntPtr]::Zero }
    $window = $process.MainWindowHandle
    [void][WorkspaceUi]::SetWindowPos($window, [IntPtr]::Zero, 20, 20, 940, 725, 0x0014)
    $analyzer = [WorkspaceUi]::GetDlgItem($window, 33001)
    $transfer = [WorkspaceUi]::GetDlgItem($window, 33003)
    $scan = [WorkspaceUi]::GetDlgItem($window, 33010)
    $export = [WorkspaceUi]::GetDlgItem($window, 33011)
    $extra = [WorkspaceUi]::GetDlgItem($window, 33012)
    $openInventory = [WorkspaceUi]::GetDlgItem($window, 33021)
    $advanced = [WorkspaceUi]::GetDlgItem($window, 33014)
    $audit = [WorkspaceUi]::GetDlgItem($window, 33004)
    $folderMap = [WorkspaceUi]::GetDlgItem($window, 33019)
    $layout = [WorkspaceUi]::GetDlgItem($window, 33015)
    if ([WorkspaceUi]::GetDlgItem($window, 33007) -ne [IntPtr]::Zero) { throw 'Reports is still in the sidebar.' }
    if ([WorkspaceUi]::GetMenu($window) -ne [IntPtr]::Zero -or
        [WorkspaceUi]::FindWindowEx($window, [IntPtr]::Zero, 'ToolbarWindow32', $null) -ne [IntPtr]::Zero) {
        throw 'The legacy menu bar or toolbar is still attached to the main window.'
    }
    if (![WorkspaceUi]::IsWindowVisible($advanced)) { throw 'Advanced is missing.' }
    Wait-For { [WorkspaceUi]::IsWindowVisible($scan) -and [WorkspaceUi]::IsWindowEnabled($export) }
    $metrics.start_and_open_inventory_ms = $timing.ElapsedMilliseconds
    if ([WorkspaceUi]::IsWindowVisible($extra)) { throw 'Browse action should not duplicate Explorer after scanning.' }
    # Dispatch the standard button-click notification through the native frame.
    if (![WorkspaceUi]::IsWindowVisible($openInventory)) { throw 'Open inventory is missing.' }
    if (![WorkspaceUi]::IsWindowVisible($layout)) { throw 'View layout is missing.' }
    if ($PreviewDirectory) {
        New-Item -ItemType Directory -Path $PreviewDirectory -Force | Out-Null
        "DPI=$([WorkspaceUi]::GetDpiForWindow($window)) Dark=$Dark" |
            Set-Content -LiteralPath (Join-Path $PreviewDirectory 'display.txt')
    }
    Save-WorkspacePreview 'disk-analyzer.png'
    [void][WorkspaceUi]::SetWindowPos($window, [IntPtr]::Zero, 20, 20, 680, 530, 0x0014)
    $openRect = [WorkspaceUi+Rect]::new()
    $layoutRect = [WorkspaceUi+Rect]::new()
    Wait-For {
        [WorkspaceUi]::GetWindowRect($openInventory, [ref]$openRect) -and
        [WorkspaceUi]::GetWindowRect($layout, [ref]$layoutRect) -and $openRect.Right -le $layoutRect.Left
    }
    Save-WorkspacePreview 'disk-analyzer-compact.png'
    [void][WorkspaceUi]::SetWindowPos($window, [IntPtr]::Zero, 20, 20, 940, 725, 0x0014)
    [void][WorkspaceUi]::PostMessage($window, 0x0111, [IntPtr]33014, $advanced)
    Wait-For { [WorkspaceUi]::FindWindowEx([IntPtr]::Zero, [IntPtr]::Zero, '#32768', $null) -ne [IntPtr]::Zero }
    [void][WorkspaceUi]::PostMessage($window, 0x001F, [IntPtr]::Zero, [IntPtr]::Zero)
    Wait-For { [WorkspaceUi]::FindWindowEx([IntPtr]::Zero, [IntPtr]::Zero, '#32768', $null) -eq [IntPtr]::Zero }
    # The advanced menu's treemap command can be routed without opening another dialog.
    [void][WorkspaceUi]::PostMessage($window, 0x0111, [IntPtr]33013, [IntPtr]::Zero)
    [void][WorkspaceUi]::PostMessage($window, 0x0111, [IntPtr]33013, [IntPtr]::Zero)
    [void][WorkspaceUi]::PostMessage($window, 0x0111, [IntPtr]33003, $transfer)
    Wait-For { [WorkspaceUi]::IsWindowVisible($extra) -and (Get-ControlText $extra) -eq 'Choose destination…' -and (Get-ControlText $scan) -eq 'Choose source…' -and (Get-ControlText $export) -eq 'Choose files…' }
    $quick = [WorkspaceUi]::GetDlgItem($window, 33023)
    Wait-For { [WorkspaceUi]::IsWindowVisible($quick) -and (Get-ControlText $quick) -eq 'Copy history' }
    Save-WorkspacePreview 'transfer.png'
    [void][WorkspaceUi]::PostMessage($window, 0x0111, [IntPtr]33004, $audit)
    Wait-For { ![WorkspaceUi]::IsWindowVisible($scan) -and (Get-ControlText $export) -eq 'Export photo list' -and [WorkspaceUi]::IsWindowVisible($folderMap) }
    Wait-For { [WorkspaceUi]::IsWindowVisible($quick) -and (Get-ControlText $quick) -eq 'Random files' }
    Save-WorkspacePreview 'audit.png'
    [void][WorkspaceUi]::PostMessage($window, 0x0111, [IntPtr]33002, [IntPtr]::Zero)
    $explorer = [WorkspaceUi]::GetDlgItem($window, 33024)
    $tree = [WorkspaceUi]::GetDlgItem($explorer, 33201)
    $details = [WorkspaceUi]::GetDlgItem($explorer, 33202)
    $peek = [WorkspaceUi]::GetDlgItem($explorer, 33203)
    $gallery = [WorkspaceUi]::GetDlgItem($explorer, 33204)
    $view = [WorkspaceUi]::GetDlgItem($explorer, 33205)
    $scope = [WorkspaceUi]::GetDlgItem($explorer, 33206)
    $search = [WorkspaceUi]::GetDlgItem($explorer, 33207)
    $breadcrumb = [WorkspaceUi]::GetDlgItem($explorer, 33208)
    $toggleTree = [WorkspaceUi]::GetDlgItem($explorer, 33213)
    $togglePeek = [WorkspaceUi]::GetDlgItem($explorer, 33214)
    $pin = [WorkspaceUi]::GetDlgItem($explorer, 33219)
    $clear = [WorkspaceUi]::GetDlgItem($explorer, 33223)
    $exportList = [WorkspaceUi]::GetDlgItem($explorer, 33224)
    function Get-RowCount([IntPtr]$list) {
        return [int][WorkspaceUi]::Message($list, 0x1004, [IntPtr]::Zero, [IntPtr]::Zero)
    }
    function Set-ExplorerCombo([IntPtr]$control, [int]$id, [int]$choice) {
        [void][WorkspaceUi]::Message($control, 0x014E, [IntPtr]$choice, [IntPtr]::Zero)
        [void][WorkspaceUi]::PostMessage($explorer, 0x0111, [IntPtr]((1 -shl 16) -bor $id), $control)
    }
    Wait-For {
        [WorkspaceUi]::IsWindowVisible($details) -and [WorkspaceUi]::IsWindowVisible($peek) -and
        [WorkspaceUi]::IsWindowVisible($tree) -and ![WorkspaceUi]::IsWindowVisible($folderMap) -and
        (Get-RowCount $details) -eq 9 -and (Get-RowCount $peek) -eq 9
    }
    if ($exportList -eq [IntPtr]::Zero -or [WorkspaceUi]::IsWindowEnabled($exportList)) {
        throw 'An empty extraction selection must not enable export.'
    }
    $forward = [WorkspaceUi]::GetDlgItem($explorer, 33229)
    if ($forward -eq [IntPtr]::Zero) { throw 'Explorer forward navigation is missing.' }
    if (![WorkspaceUi]::IsWindowVisible($exportList) -or [WorkspaceUi]::IsWindowVisible($clear)) { throw 'Export must be directly visible; secondary selection commands belong in Checked menu.' }
    $selectionMenu = [WorkspaceUi]::GetDlgItem($explorer, 33227)
    $copySelected = [WorkspaceUi]::GetDlgItem($explorer, 33225)
    $review = $exportList
    if (![WorkspaceUi]::IsWindowVisible($selectionMenu) -or ![WorkspaceUi]::IsWindowVisible($copySelected) -or ![WorkspaceUi]::IsWindowVisible($review)) { throw 'Primary checked-list controls missing.' }
    $menuRect = [WorkspaceUi+Rect]::new(); $reviewRect = [WorkspaceUi+Rect]::new(); $copyRect = [WorkspaceUi+Rect]::new()
    if (![WorkspaceUi]::GetWindowRect($selectionMenu, [ref]$menuRect) -or ![WorkspaceUi]::GetWindowRect($review, [ref]$reviewRect) -or ![WorkspaceUi]::GetWindowRect($copySelected, [ref]$copyRect) -or $menuRect.Right -gt $reviewRect.Left -or $reviewRect.Right -gt $copyRect.Left) { throw 'Primary selection controls overlap.' }
    Save-WorkspacePreview 'explorer-details.png'
    function Send-ListKey([IntPtr]$list, [int]$key) {
        [void][WorkspaceUi]::PostMessage($list, 0x0100, [IntPtr]$key, [IntPtr]1)
        [void][WorkspaceUi]::PostMessage($list, 0x0101, [IntPtr]$key, [IntPtr]1)
    }
    # Actual mouse click on row text must not check it. Check icon is independent.
    $listRect = [WorkspaceUi+Rect]::new()
    $headerRect = [WorkspaceUi+Rect]::new()
    $header = [WorkspaceUi]::Message($details, 0x101F, [IntPtr]::Zero, [IntPtr]::Zero)
    if (![WorkspaceUi]::GetWindowRect($details, [ref]$listRect) -or ![WorkspaceUi]::GetWindowRect($header, [ref]$headerRect)) { throw 'Cannot locate Explorer row.' }
    $dpi = [WorkspaceUi]::GetDpiForWindow($details)
    $rowY = $headerRect.Bottom - $listRect.Top + [int](7 * $dpi / 96)
    function Click-ExplorerRow([int]$x, [int]$y) {
        $point = [IntPtr](($y -shl 16) -bor $x)
        [void][WorkspaceUi]::PostMessage($details, 0x0201, [IntPtr]1, $point)
        [void][WorkspaceUi]::PostMessage($details, 0x0202, [IntPtr]::Zero, $point)
    }
    Click-ExplorerRow ([int](52 * $dpi / 96)) $rowY
    Wait-For { [int][WorkspaceUi]::Message($details, 0x100C, [IntPtr](-1), [IntPtr]1) -eq 0 -and (Get-RowCount $peek) -eq 0 }
    if ([WorkspaceUi]::IsWindowEnabled($exportList) -or [WorkspaceUi]::IsWindowEnabled($copySelected)) { throw 'Clicking a row added it to the checked list.' }
    Click-ExplorerRow ([int](8 * $dpi / 96)) $rowY
    Wait-For { [WorkspaceUi]::IsWindowEnabled($exportList) -and [WorkspaceUi]::IsWindowEnabled($copySelected) }
    Click-ExplorerRow ([int](8 * $dpi / 96)) $rowY
    Wait-For { ![WorkspaceUi]::IsWindowEnabled($exportList) -and ![WorkspaceUi]::IsWindowEnabled($copySelected) }
    Send-ListKey $details 0x24
    Wait-For { (Get-RowCount $peek) -eq 0 }
    [void][WorkspaceUi]::PostMessage($explorer, 0x0111, [IntPtr]33219, $pin)
    Wait-For { (Get-ControlText $pin) -eq 'Unpin' }
    Send-ListKey $details 0x28
    Wait-For { [int][WorkspaceUi]::Message($details, 0x100C, [IntPtr](-1), [IntPtr]1) -eq 1 }
    if ((Get-RowCount $peek) -ne 0 -or [WorkspaceUi]::IsWindowEnabled($exportList)) {
        throw 'Pinned Peek moved or browsing changed the extraction selection.'
    }
    [void][WorkspaceUi]::PostMessage($explorer, 0x0111, [IntPtr]33219, $pin)
    Wait-For { (Get-RowCount $peek) -eq 2048 }
    Send-ListKey $details 0x20
    Wait-For { [WorkspaceUi]::IsWindowEnabled($exportList) }
    Save-WorkspacePreview 'explorer-selection.png'
    Set-ExplorerCombo $view 33205 2
    Wait-For { [WorkspaceUi]::IsWindowVisible($gallery) -and [WorkspaceUi]::IsWindowEnabled($exportList) }
    Set-ExplorerCombo $view 33205 0
    Wait-For { [WorkspaceUi]::IsWindowVisible($details) -and [WorkspaceUi]::IsWindowEnabled($exportList) }
    Send-ListKey $details 0x24
    Wait-For { (Get-RowCount $peek) -eq 0 }
    Send-ListKey $details 0x20
    Send-ListKey $details 0x28
    Send-ListKey $details 0x28
    Wait-For { [int][WorkspaceUi]::Message($details, 0x100C, [IntPtr](-1), [IntPtr]1) -eq 2 }
    # The third row is highlighted but not checked; the exact exported set below must exclude it.
    [void][WorkspaceUi]::PostMessage($explorer, 0x0111, [IntPtr]33224, $exportList)
    Wait-For {
        $picker = [WorkspaceUi]::GetLastActivePopup($window)
        $ok = [WorkspaceUi]::GetDlgItem($picker, 1)
        $picker -ne $window -and [WorkspaceUi]::IsWindowVisible($picker) -and
            $ok -ne [IntPtr]::Zero -and [WorkspaceUi]::IsWindowEnabled($ok)
    }
    $picker = [WorkspaceUi]::GetLastActivePopup($window)
    [void][WorkspaceUi]::PostMessage($picker, 0x0111, [IntPtr]1, [WorkspaceUi]::GetDlgItem($picker, 1))
    Wait-For {
        $saved = [WorkspaceUi]::GetLastActivePopup($window)
        $saved -ne $picker -and $saved -ne $window -and (Get-ControlText $saved) -eq 'Filing list saved'
    }
    $saved = [WorkspaceUi]::GetLastActivePopup($window)
    [void][WorkspaceUi]::PostMessage($saved, 0x0111, [IntPtr]1, [WorkspaceUi]::GetDlgItem($saved, 1))
    $list = @(Get-ChildItem -LiteralPath $filingDestination -Filter 'Filing_List_*.tsv')
    if ($list.Count -ne 1) { throw 'Explorer did not save exactly one timestamped filing list.' }
    $records = @(Get-Content -LiteralPath $list[0].FullName -Encoding utf8)
    if ($records[0] -cne 'DriveToolkit Filing List v3' -or !$records[1].StartsWith("root`tsource`t") -or
        $records[-1] -cne 'DriveToolkit Filing List End') {
        throw 'The Explorer filing list header, root metadata, or completion record is invalid.'
    }
    $expected = @("D`tEmpty folder", "D`tLarge folder") + @(1..2048 | ForEach-Object { "F`tLarge folder\Entry-{0:D4}.dat" -f $_ })
    if (Compare-Object $expected $records[2..($records.Count - 2)] -CaseSensitive) {
        throw 'The Explorer filing list did not match the exact checked folders and files.'
    }
    [void][WorkspaceUi]::PostMessage($explorer, 0x0111, [IntPtr]33223, $clear)
    Wait-For { ![WorkspaceUi]::IsWindowEnabled($exportList) }
    [void][WorkspaceUi]::PostMessage($explorer, 0x0111, [IntPtr]33213, $toggleTree)
    Wait-For { ![WorkspaceUi]::IsWindowVisible($tree) -and [WorkspaceUi]::IsWindowVisible($peek) }
    [void][WorkspaceUi]::PostMessage($explorer, 0x0111, [IntPtr]33214, $togglePeek)
    Wait-For { ![WorkspaceUi]::IsWindowVisible($peek) }
    [void][WorkspaceUi]::PostMessage($explorer, 0x0111, [IntPtr]33213, $toggleTree)
    [void][WorkspaceUi]::PostMessage($explorer, 0x0111, [IntPtr]33214, $togglePeek)
    Wait-For { [WorkspaceUi]::IsWindowVisible($tree) -and [WorkspaceUi]::IsWindowVisible($peek) }
    $clearSearch = [WorkspaceUi]::GetDlgItem($explorer, 33231)
    if ([WorkspaceUi]::IsWindowVisible($clearSearch)) { throw 'Clear search must not appear for an empty query.' }
    Set-ExplorerCombo $scope 33206 1
    $timing.Restart()
    [void][WorkspaceUi]::SetText($search, 0x000C, [IntPtr]::Zero, 'ext:dat')
    Wait-For { (Get-RowCount $details) -eq 2048 -and [WorkspaceUi]::IsWindowVisible($clearSearch) }
    $metrics.search_for_2048_matches_ms = $timing.ElapsedMilliseconds
    [void][WorkspaceUi]::SetText($search, 0x000C, [IntPtr]::Zero, '資料')
    Wait-For { (Get-RowCount $details) -eq 2 }
    if ([WorkspaceUi]::IsWindowEnabled($exportList)) { throw 'Search unexpectedly changed the extraction selection.' }
    [void][WorkspaceUi]::SetText($search, 0x000C, [IntPtr]::Zero, '')
    Set-ExplorerCombo $scope 33206 0
    Wait-For { (Get-RowCount $details) -eq 9 }
    $timing.Restart()
    Set-ExplorerCombo $view 33205 1
    Wait-For { [WorkspaceUi]::IsWindowVisible($folderMap) -and ![WorkspaceUi]::IsWindowVisible($details) }
    Save-WorkspacePreview 'explorer-graph.png'
    $metrics.switch_to_graph_and_capture_ms = $timing.ElapsedMilliseconds
    Set-ExplorerCombo $view 33205 2
    Wait-For { [WorkspaceUi]::IsWindowVisible($gallery) -and (Get-RowCount $gallery) -eq 9 -and ![WorkspaceUi]::IsWindowVisible($folderMap) }
    Save-WorkspacePreview 'explorer-gallery.png'
    Set-ExplorerCombo $view 33205 0
    [void][WorkspaceUi]::SetWindowPos($window, [IntPtr]::Zero, 20, 20, 680, 530, 0x0014)
    Wait-For { [WorkspaceUi]::IsWindowVisible($details) -and ![WorkspaceUi]::IsWindowEnabled($exportList) }
    if ((Get-ControlText $breadcrumb) -ne 'source') { throw 'The compact breadcrumb lost the current folder label.' }
    $detailsRect = [WorkspaceUi+Rect]::new()
    $peekRect = [WorkspaceUi+Rect]::new()
    if (![WorkspaceUi]::GetWindowRect($details, [ref]$detailsRect) -or
        ![WorkspaceUi]::GetWindowRect($peek, [ref]$peekRect) -or $detailsRect.Right -gt $peekRect.Left) {
        throw 'The Details list and Folder Peek overlap at the compact size.'
    }
    Save-WorkspacePreview 'explorer-compact.png'
    Write-Host "Explorer: Details default, pinned Peek, keyboard extraction, exact filing list, pane toggles, 2,048 matches, deep Unicode names, Graph, Gallery and compact layout passed (DPI $([WorkspaceUi]::GetDpiForWindow($window)))."
    $previewFile = [WorkspaceUi]::GetDlgItem($explorer, 33228)
    Send-ListKey $details 0x24
    for ($index = 0; $index -lt 5; $index++) { Send-ListKey $details 0x28 }
    Wait-For { [WorkspaceUi]::IsWindowVisible($previewFile) -and (Get-ControlText $previewFile) -eq 'Preview text' }
    [void][WorkspaceUi]::PostMessage($explorer, 0x0111, [IntPtr]33228, $previewFile)
    Wait-For { (Get-ControlText $previewFile) -eq 'Metadata' }
    $textPreview = [WorkspaceUi]::FindWindowEx($explorer, $search, 'Edit', $null)
    if (!(Get-ControlText $textPreview).StartsWith('First 64 KiB')) { throw 'The bounded text preview did not load.' }
    for ($index = 0; $index -lt 2; $index++) { Send-ListKey $details 0x28 }
    Wait-For { [WorkspaceUi]::IsWindowVisible($previewFile) -and (Get-ControlText $previewFile) -eq 'Preview image' }
    [void][WorkspaceUi]::PostMessage($explorer, 0x0111, [IntPtr]33228, $previewFile)
    Wait-For { (Get-ControlText $previewFile) -eq 'Metadata' }
    Save-WorkspacePreview 'explorer-image-peek.png'
    if ([WorkspaceUi]::IsWindowEnabled($exportList)) { throw 'Opening previews changed the extraction selection.' }
    Write-Host 'Folder Peek loaded bounded text and image previews without changing selection.'

    [void][WorkspaceUi]::PostMessage($window, 0x0111, [IntPtr]32975, [IntPtr]::Zero)
    Wait-For {
        $picker = [WorkspaceUi]::GetLastActivePopup($window)
        $picker -ne $window -and [WorkspaceUi]::IsWindowVisible($picker) -and
            [WorkspaceUi]::IsWindowEnabled([WorkspaceUi]::GetDlgItem($picker, 1))
    }
    $baselinePicker = [WorkspaceUi]::GetLastActivePopup($window)
    [void][WorkspaceUi]::PostMessage($baselinePicker, 0x0111, [IntPtr]1, [WorkspaceUi]::GetDlgItem($baselinePicker, 1))
    Wait-For {
        $picker = [WorkspaceUi]::GetLastActivePopup($window)
        $picker -ne $baselinePicker -and $picker -ne $window -and [WorkspaceUi]::IsWindowVisible($picker) -and
            [WorkspaceUi]::IsWindowEnabled([WorkspaceUi]::GetDlgItem($picker, 1))
    }
    $comparisonPicker = [WorkspaceUi]::GetLastActivePopup($window)
    [void][WorkspaceUi]::PostMessage($comparisonPicker, 0x0111, [IntPtr]1, [WorkspaceUi]::GetDlgItem($comparisonPicker, 1))
    Wait-For { (Get-ControlText ([WorkspaceUi]::GetLastActivePopup($window))) -eq 'Snapshot comparison saved' }
    $comparisonSaved = [WorkspaceUi]::GetLastActivePopup($window)
    [void][WorkspaceUi]::PostMessage($comparisonSaved, 0x0111, [IntPtr]1, [WorkspaceUi]::GetDlgItem($comparisonSaved, 1))
    $comparison = @(Get-ChildItem -LiteralPath $filingDestination -Directory -Filter 'Snapshot-Comparison-*')
    if ($comparison.Count -ne 1) { throw 'Snapshot comparison did not create one report.' }
    $comparisonRows = @(Import-Csv -LiteralPath (Join-Path $comparison[0].FullName 'Snapshot_Changes.csv'))
    if (!($comparisonRows | Where-Object { $_.relative_path -eq 'Only in baseline.txt' -and $_.status -eq 'not-listed-in-current' }) -or
        !($comparisonRows | Where-Object { $_.relative_path -eq 'Document.txt' -and $_.status -eq 'metadata-changed' }) -or
        !($comparisonRows | Where-Object { $_.relative_path -eq 'Large folder\Entry-2048.dat' -and $_.status -eq 'newly-listed' })) {
        throw 'Snapshot comparison missed a new, changed, or previously listed file.'
    }
    Write-Host 'Snapshot comparison correctly reported new, changed, and previously listed files.'

    [void][WorkspaceUi]::PostMessage($window, 0x0111, [IntPtr]32976, [IntPtr]::Zero)
    Wait-For {
        $picker = [WorkspaceUi]::GetLastActivePopup($window)
        $picker -ne $window -and [WorkspaceUi]::IsWindowVisible($picker) -and
            [WorkspaceUi]::IsWindowEnabled([WorkspaceUi]::GetDlgItem($picker, 1))
    }
    $templatePicker = [WorkspaceUi]::GetLastActivePopup($window)
    [void][WorkspaceUi]::PostMessage($templatePicker, 0x0111, [IntPtr]1, [WorkspaceUi]::GetDlgItem($templatePicker, 1))
    Wait-For { (Get-ControlText ([WorkspaceUi]::GetLastActivePopup($window))) -eq 'Recovery template saved' }
    $templateSaved = [WorkspaceUi]::GetLastActivePopup($window)
    [void][WorkspaceUi]::PostMessage($templateSaved, 0x0111, [IntPtr]1, [WorkspaceUi]::GetDlgItem($templateSaved, 1))
    $templates = @(Get-ChildItem -LiteralPath $filingDestination -Filter 'Recovery_Selection_Template_*.tsv')
    if ($templates.Count -ne 1) { throw 'Expected one standalone template beside the filing lists.' }
    $templateRows = @(Get-Content -LiteralPath $templates[0].FullName -Encoding utf8)
    if ($templateRows.Count -ne 3 -or $templateRows[0] -cne 'DriveToolkit Recovery Selection v1' -or
        $templateRows[1] -cne "root`t$source" -or $templateRows[2] -cne 'DriveToolkit Recovery Selection End') {
        throw 'The standalone recovery template lost its source root or format.'
    }
    Write-Host 'A reopened inventory produced a standalone recovery selection template with the exact source root.'

    # A 100% General Audit keeps even a singleton stratum and hands off a complete relative filing list.
    [void][WorkspaceUi]::PostMessage($window, 0x0111, [IntPtr]33004, $audit)
    Wait-For { [WorkspaceUi]::IsWindowVisible($folderMap) }
    [void][WorkspaceUi]::PostMessage($window, 0x0111, [IntPtr]33023, $quick)
    Wait-For {
        $dialog = [WorkspaceUi]::GetLastActivePopup($window)
        $dialog -ne $window -and [WorkspaceUi]::IsWindowVisible($dialog) -and
            [WorkspaceUi]::GetDlgItem($dialog, 1206) -ne [IntPtr]::Zero -and
            [WorkspaceUi]::GetDlgItem($dialog, 1238) -ne [IntPtr]::Zero
    }
    $auditSettings = [WorkspaceUi]::GetLastActivePopup($window)
    [void][WorkspaceUi]::SetText([WorkspaceUi]::GetDlgItem($auditSettings, 1206), 0x000C, [IntPtr]::Zero, '100')
    [void][WorkspaceUi]::SetText([WorkspaceUi]::GetDlgItem($auditSettings, 1207), 0x000C, [IntPtr]::Zero, '42')
    $grouping = [WorkspaceUi]::GetDlgItem($auditSettings, 1238)
    [void][WorkspaceUi]::Message($grouping, 0x014E, [IntPtr]1, [IntPtr]::Zero)
    [void][WorkspaceUi]::PostMessage($auditSettings, 0x0111, [IntPtr]1, [WorkspaceUi]::GetDlgItem($auditSettings, 1))
    Wait-For { (Get-ControlText ([WorkspaceUi]::GetLastActivePopup($window))) -eq 'General Audit preview' }
    $confirmation = [WorkspaceUi]::GetLastActivePopup($window)
    $yes = if ($Dark) { 1064 } else { 6 }
    [void][WorkspaceUi]::PostMessage($confirmation, 0x0111, [IntPtr]$yes, [WorkspaceUi]::GetDlgItem($confirmation, $yes))
    Wait-For {
        $picker = [WorkspaceUi]::GetLastActivePopup($window)
        $picker -ne $confirmation -and $picker -ne $window -and
            [WorkspaceUi]::IsWindowVisible($picker) -and [WorkspaceUi]::IsWindowEnabled([WorkspaceUi]::GetDlgItem($picker, 1))
    }
    $auditPicker = [WorkspaceUi]::GetLastActivePopup($window)
    [void][WorkspaceUi]::PostMessage($auditPicker, 0x0111, [IntPtr]1, [WorkspaceUi]::GetDlgItem($auditPicker, 1))
    Wait-For { (Get-ControlText ([WorkspaceUi]::GetLastActivePopup($window))) -eq 'General Audit saved' }
    $savedAudit = [WorkspaceUi]::GetLastActivePopup($window)
    $no = if ($Dark) { 1066 } else { 7 }
    [void][WorkspaceUi]::PostMessage($savedAudit, 0x0111, [IntPtr]$no, [WorkspaceUi]::GetDlgItem($savedAudit, $no))
    $auditOutput = @(Get-ChildItem -LiteralPath $filingDestination -Directory -Filter 'General-Audit-*')
    if ($auditOutput.Count -ne 1) { throw 'General Audit did not create a single audit package.' }
    $auditManifest = Get-Content -Raw -LiteralPath (Join-Path $auditOutput[0].FullName 'Export_Manifest.json') | ConvertFrom-Json
    if (!$auditManifest.export_complete -or $auditManifest.population -ne 2056 -or $auditManifest.sample -ne 2056 -or
        $auditManifest.seed -ne 42 -or $auditManifest.grouping -ne 'parent-folder') {
        throw 'General Audit did not preserve the complete population, seed, and strata.'
    }
    $auditList = @(Get-Content -Encoding utf8 -LiteralPath (Join-Path $auditOutput[0].FullName 'Sample_Filing_List.tsv'))
    if ($auditList.Count -ne 2059 -or $auditList[-1] -ne 'DriveToolkit Filing List End' -or
        !($auditList -match 'Records.pdf$')) { throw 'The audit filing list is incomplete.' }
    Write-Host 'General Audit exported all 2,056 files, including singleton strata, with seed 42.'
    $process.Refresh()
    $metrics.observed_peak_working_set_bytes = $process.PeakWorkingSet64
    $metrics.inventory_files = 2056
    $metrics.dpi = [WorkspaceUi]::GetDpiForWindow($window)
    if ($PreviewDirectory) {
        $metrics | ConvertTo-Json | Set-Content -Encoding utf8 -LiteralPath (Join-Path $PreviewDirectory 'explorer-metrics.json')
    }
    [void][WorkspaceUi]::PostMessage($window, 0x0111, [IntPtr]33001, $analyzer)
    Wait-For { [WorkspaceUi]::IsWindowVisible($scan) }
    [void][WorkspaceUi]::PostMessage($window, 0x0010, [IntPtr]::Zero, [IntPtr]::Zero)
    if (!$process.WaitForExit(10000)) { throw 'The interactive workspace did not close.' }
}
finally {
    if ($process -and !$process.HasExited) { $process.Kill(); $process.WaitForExit() }
    if (Test-Path -LiteralPath $fixture) { Remove-Item -LiteralPath $fixture -Recurse -Force }
}
