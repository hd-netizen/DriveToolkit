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
    # Exercise the same renderer availability and settings as the portable package.
    $tools = Join-Path (Split-Path -Parent (Resolve-Path -LiteralPath $Executable).Path) 'tools'
    if (Test-Path -LiteralPath $tools) { Copy-Item -LiteralPath $tools -Destination $fixture -Recurse }
    $filingDestination = Join-Path $fixture 'lists'
    $baseline = Join-Path $fixture 'baseline.tsv'
    New-Item -ItemType Directory -Path $filingDestination | Out-Null
    @"
[Options]
ShowElevationPrompt=0
AutoElevate=0
DarkMode=$([int][bool]$Dark)
[Transfer]
LastDestination=$filingDestination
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
    python (Join-Path $PSScriptRoot 'Make-UtilityPdf.py') (Join-Path $nested 'Records.pdf')
    if ($LASTEXITCODE -ne 0) { throw 'Could not prepare PDF preview fixture.' }
    $word = [IO.Compression.ZipFile]::Open((Join-Path $nested 'Peek-Word.docx'), [IO.Compression.ZipArchiveMode]::Create)
    try {
        $writer = [IO.StreamWriter]::new($word.CreateEntry('word/document.xml').Open())
        try {
            $writer.Write('<w:document xmlns:w="http://schemas.openxmlformats.org/wordprocessingml/2006/main"><w:body><w:p><w:r><w:t>Word preview fixture</w:t></w:r></w:p></w:body></w:document>')
        } finally { $writer.Dispose() }
    } finally { $word.Dispose() }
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
    [IO.File]::WriteAllBytes((Join-Path $large 'Entry-0001.dat'), [byte[]]::new(2MB))
    [IO.File]::WriteAllText((Join-Path $nested 'Lone-photo.jpg'), 'synthetic photo')
    [IO.File]::WriteAllText((Join-Path $nested 'Lone-photo.jpg.xmp'), 'synthetic companion')
    $snapshot = Join-Path $fixture 'saved-inventory.tsv'
    $snapshotJob = Start-Process -FilePath $app -ArgumentList ('/saveto "{0}" "{1}"' -f $snapshot, $source) -PassThru
    if (!$snapshotJob.WaitForExit(60000)) { $snapshotJob.Kill(); throw 'Snapshot save timed out.' }
    if ($snapshotJob.ExitCode -ne 0) { throw 'Snapshot save failed.' }
    Add-Type @'
using System;
using System.Runtime.InteropServices;
public static class WorkspaceUi {
    private delegate bool EnumChildProc(IntPtr window, IntPtr data);
    [DllImport("user32.dll")] private static extern bool EnumChildWindows(IntPtr window, EnumChildProc cb, IntPtr data);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] private static extern int GetClassName(IntPtr window, System.Text.StringBuilder name, int count);
    [DllImport("user32.dll")] private static extern IntPtr GetParent(IntPtr window);
    [DllImport("user32.dll")] private static extern int GetDlgCtrlID(IntPtr window);
    public static string ClassName(IntPtr window) {
        var name = new System.Text.StringBuilder(128);
        GetClassName(window,name,name.Capacity); return name.ToString();
    }
    public static IntPtr PickerEdit(IntPtr window) {
        IntPtr match = IntPtr.Zero;
        var edits = new System.Collections.Generic.List<IntPtr>();
        EnumChildWindows(window, (child, data) => {
            if (ClassName(child) != "Edit" || !IsWindowVisible(child) || !IsWindowEnabled(child)) return true;
            edits.Add(child);
            for (IntPtr p = child; p != IntPtr.Zero && p != window; p = GetParent(p)) {
                int id = GetDlgCtrlID(p);
                if (id == 1148 || id == 1152) { match = child; return false; }
            }
            return true;
        }, IntPtr.Zero);
        if (match != IntPtr.Zero) return match;
        foreach (var edit in edits) if (GetDlgCtrlID(edit) == 1001 && ClassName(GetParent(edit)).Contains("Combo")) return edit;
        return edits.Count == 1 ? edits[0] : IntPtr.Zero;
    }
    public static string PickerDiagnostics(IntPtr window) {
        var entries = new System.Collections.Generic.List<string>();
        EnumChildWindows(window, (child, data) => {
            entries.Add(ClassName(child) + "#" + GetDlgCtrlID(child) + (IsWindowVisible(child) ? ":visible" : ":hidden"));
            return true;
        }, IntPtr.Zero);
        return string.Join(", ", entries);
    }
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
        if ($details) {
            Write-Host "details=$([WorkspaceUi]::IsWindowVisible($details)) tree=$([WorkspaceUi]::IsWindowVisible($tree)) peek=$([WorkspaceUi]::IsWindowVisible($peek)) rows=$(Get-RowCount $details)/$(Get-RowCount $peek) breadcrumb=$(Get-ControlText $breadcrumb)"
            Save-WorkspacePreview 'failed-layout.png'
            $active = [WorkspaceUi]::GetLastActivePopup($window)
            Write-Host "Active popup $(Get-ControlText $active)"
            if ($active -ne $window) { Save-WorkspacePreview 'failed-dialog.png' $active }
        }
        throw "Timed out waiting for layout: $condition"
    }
    function Get-ControlText([IntPtr]$control) {
        $buffer = [Text.StringBuilder]::new(4096)
        $result = [IntPtr]::Zero
        [void][WorkspaceUi]::SendMessageTimeout(
            $control, 0x000D, [IntPtr]$buffer.Capacity, $buffer, 2, 1000, [ref]$result)
        return $buffer.ToString()
    }

    function Save-WorkspacePreview([string]$name, [IntPtr]$window = $script:window) {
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
    $driveTile = [WorkspaceUi]::GetDlgItem($window, 33500)
    Wait-For { [WorkspaceUi]::IsWindowVisible($driveTile) -and ![WorkspaceUi]::IsWindowVisible($scan) }
    [void][WorkspaceUi]::SetWindowPos($window, [IntPtr]::Zero, 20, 20, 940, 725, 0x0014)
    Save-WorkspacePreview 'module-home.png'
    foreach ($id in @(33500,33501,33502,33503,33508,33509)) {
        if (![WorkspaceUi]::IsWindowVisible([WorkspaceUi]::GetDlgItem($window,$id))) { throw 'Missing module tile' }
    }

    # Exercise the real home tile, native pickers and batch output (same binaries shipped in the ZIP).
    if (!$Dark) {
        $markdownInput = Join-Path $fixture 'markdown inputs'
        $markdownOutput = Join-Path $fixture 'markdown outputs'
        [void][IO.Directory]::CreateDirectory($markdownInput)
        [void][IO.Directory]::CreateDirectory($markdownOutput)
        $inputFiles = @(
            (Join-Path $markdownInput '工程 report.txt'),
            (Join-Path $markdownInput '工程 report.html'),
            (Join-Path $markdownInput 'empty.txt')
        )
        [IO.File]::WriteAllText($inputFiles[0], 'Site record: concrete quantity 42.')
        [IO.File]::WriteAllText($inputFiles[1], '<h1>工程報告</h1><table><tr><th>Item</th><th>Quantity</th></tr><tr><td>Excavation</td><td>17</td></tr></table>')
        [IO.File]::WriteAllBytes($inputFiles[2], [byte[]]::new(0))
        $hashes = @($inputFiles | ForEach-Object { (Get-FileHash -LiteralPath $_).Hash })
        [IO.File]::WriteAllText((Join-Path $markdownOutput '工程 report.md'), 'Do not replace this file.')
        function Find-PickerEdit([IntPtr]$popup) {
            $edit = [WorkspaceUi]::PickerEdit($popup)
            if ($edit -ne [IntPtr]::Zero) { return $edit }
        }
        function Set-PickerValue([IntPtr]$popup,[string]$value) {
            $edit = [IntPtr]::Zero
            for ($i=0; $i -lt 100; $i++) {
                $edit = [WorkspaceUi]::PickerEdit($popup)
                if ($edit -ne [IntPtr]::Zero) { break }
                Start-Sleep -Milliseconds 100
            }
            if ($edit -eq [IntPtr]::Zero) {
                Save-WorkspacePreview 'markdown-picker-failed.png' $popup
                throw "Could not locate picker edit. Children: $([WorkspaceUi]::PickerDiagnostics($popup))"
            }
            [void][WorkspaceUi]::SetText($edit,0x000C,[IntPtr]::Zero,$value)
            if ((Get-ControlText $edit) -ne $value) { throw 'Picker did not accept file selection.' }
        }
        function Wait-Popup([string]$title) {
            for ($i=0; $i -lt 600; $i++) {
                $process.Refresh()
                if ($process.HasExited) { throw 'Application exited during Markdown conversion.' }
                $popup = [WorkspaceUi]::GetLastActivePopup($window)
                if ($popup -ne $window -and [WorkspaceUi]::IsWindowVisible($popup) -and (Get-ControlText $popup) -eq $title) { return $popup }
                Start-Sleep -Milliseconds 100
            }
            $active = [WorkspaceUi]::GetLastActivePopup($window)
            Save-WorkspacePreview 'markdown-dialog-failed.png' $active
            Write-Host "Picker diagnostics: $([WorkspaceUi]::PickerDiagnostics($active))"
            throw "Markdown dialog did not appear: $title. Active: $(Get-ControlText $active)"
        }
        function Accept-Dialog([IntPtr]$popup,[int]$id) {
            $button = [WorkspaceUi]::GetDlgItem($popup,$id)
            if ($button -eq [IntPtr]::Zero) { throw "Missing dialog button $id : $(Get-ControlText $popup)" }
            [void][WorkspaceUi]::PostMessage($popup,0x0111,[IntPtr]$id,$button)
        }
        [void][WorkspaceUi]::PostMessage($window,0x0111,[IntPtr]33508,[WorkspaceUi]::GetDlgItem($window,33508))
        $picker = Wait-Popup 'Select documents to convert to Markdown'
        Set-PickerValue $picker ('"' + ($inputFiles -join '" "') + '"')
        Accept-Dialog $picker 1
        # Folder picker caption can vary; identify it by its editable field.
        Wait-For {
            $next = [WorkspaceUi]::GetLastActivePopup($window)
            $next -ne $window -and $next -ne $picker -and [WorkspaceUi]::IsWindowVisible($next) -and
                [WorkspaceUi]::GetDlgItem($next,1) -ne [IntPtr]::Zero -and $null -ne (Find-PickerEdit $next)
        }
        $folderPicker = [WorkspaceUi]::GetLastActivePopup($window)
        Set-PickerValue $folderPicker $markdownOutput
        Accept-Dialog $folderPicker 1
        # A folder path in the Explorer picker can first navigate into that folder.
        # If still open, click Select Folder once more to accept the current location.
        for ($i=0; $i -lt 20; $i++) {
            Start-Sleep -Milliseconds 250
            $active = [WorkspaceUi]::GetLastActivePopup($window)
            if ($active -ne $folderPicker -or ![WorkspaceUi]::IsWindowVisible($folderPicker)) { break }
            if ($i -eq 7) {
                Save-WorkspacePreview 'markdown-folder-picker.png' $folderPicker
                $edit = [WorkspaceUi]::PickerEdit($folderPicker)
                Write-Host "Folder picker remains open after path navigation. Field: $(Get-ControlText $edit)"
                # Selecting the current folder is valid when the path was navigated to.
                Accept-Dialog $folderPicker 1
            }
        }
        $reviewMarkdown = Wait-Popup 'Review Markdown conversion'
        Save-WorkspacePreview 'markdown-review.png' $reviewMarkdown
        if ((Get-ControlText ([WorkspaceUi]::GetDlgItem($reviewMarkdown,1070))) -notmatch 'Convert 3 selected files') { throw 'Markdown review does not list three selected files.' }
        # CMessageBoxDlg uses fixed control slots rather than IDYES/IDOK.
        Accept-Dialog $reviewMarkdown 1065
        $resultMarkdown = Wait-Popup 'Markdown conversion results'
        Save-WorkspacePreview 'markdown-results.png' $resultMarkdown
        $batches = @(Get-ChildItem -LiteralPath $markdownOutput -Directory -Filter 'Markdown_*')
        if ($batches.Count -ne 1) { throw 'Expected exactly one Markdown batch output directory.' }
        $outputs = @(Get-ChildItem -LiteralPath $batches[0].FullName -File)
        $names = @($outputs.Name | Sort-Object)
        if (Compare-Object $names @('工程 report (2).md','工程 report.md')) { throw "Unexpected Markdown names: $names" }
        $body = ($outputs | ForEach-Object { Get-Content -LiteralPath $_.FullName -Raw -Encoding utf8 }) -join [Environment]::NewLine
        if ($body -notmatch 'Site record: concrete quantity 42' -or $body -notmatch '工程報告' -or
            $body -notmatch 'Excavation' -or $body -notmatch '17') { throw 'Markdown output lost expected text or table values.' }
        if (Compare-Object $hashes @($inputFiles | ForEach-Object { (Get-FileHash -LiteralPath $_).Hash })) { throw 'Markdown conversion modified a source document.' }
        if ((Get-Content -LiteralPath (Join-Path $markdownOutput '工程 report.md') -Raw) -ne 'Do not replace this file.') { throw 'Existing output was modified.' }
        if ((Get-ControlText ([WorkspaceUi]::GetDlgItem($resultMarkdown,1070))) -notmatch 'Converted 2 of 3 documents') { throw 'Markdown results did not report two successful conversions and one failure.' }
        Accept-Dialog $resultMarkdown 1066
        $openFolder = Wait-Popup 'Convert to Markdown'
        Accept-Dialog $openFolder 7
        Wait-For { [WorkspaceUi]::IsWindowEnabled($window) -and [WorkspaceUi]::IsWindowVisible($driveTile) }
        Write-Host 'Markdown UI batch passed: two local documents, empty-file rejection, duplicate names, Unicode, table values, unchanged originals and existing output.'
    }

    [void][WorkspaceUi]::PostMessage($window,0x0111,[IntPtr]33501,[IntPtr]::Zero)
    Wait-For { (Get-ControlText $scan) -eq 'Choose PDF…' -and [WorkspaceUi]::IsWindowVisible([WorkspaceUi]::GetDlgItem($window,33523)) }
    if (![WorkspaceUi]::IsWindowVisible([WorkspaceUi]::GetDlgItem($window,33518)) -or
        ![WorkspaceUi]::IsWindowVisible([WorkspaceUi]::GetDlgItem($window,33522)) -or
        [WorkspaceUi]::IsWindowVisible([WorkspaceUi]::GetDlgItem($window,33510)) -or
        [WorkspaceUi]::IsWindowEnabled([WorkspaceUi]::GetDlgItem($window,33507))) { throw 'Target slider, input, collapsed advanced settings or save gate missing.' }
    Save-WorkspacePreview 'pdf-empty.png'
    $advanced=[WorkspaceUi]::GetDlgItem($window,33524)
    [void][WorkspaceUi]::PostMessage($window,0x0111,[IntPtr]33524,$advanced)
    Wait-For { [WorkspaceUi]::IsWindowVisible([WorkspaceUi]::GetDlgItem($window,33510)) }
    Save-WorkspacePreview 'pdf-advanced.png'
    [void][WorkspaceUi]::PostMessage($window,0x0111,[IntPtr]33524,$advanced)
    Wait-For { ![WorkspaceUi]::IsWindowVisible([WorkspaceUi]::GetDlgItem($window,33510)) }
    [void][WorkspaceUi]::PostMessage($window,0x0111,[IntPtr]33009,[IntPtr]::Zero)
    Wait-For { [WorkspaceUi]::IsWindowVisible([WorkspaceUi]::GetDlgItem($window,33520)) -and (Get-ControlText $scan) -eq 'Add PDFs…' }
    if ([WorkspaceUi]::IsWindowEnabled([WorkspaceUi]::GetDlgItem($window,33020))) { throw 'Empty page list must not enable merge.' }
    Save-WorkspacePreview 'pdf-pages.png'
    [void][WorkspaceUi]::PostMessage($window,0x0111,[IntPtr]33006,[IntPtr]::Zero)
    Wait-For { (Get-ControlText $scan) -eq 'Choose PDF…' }
    [void][WorkspaceUi]::SetWindowPos($window,[IntPtr]::Zero,20,20,680,530,0x0014)
    Save-WorkspacePreview 'pdf-compact.png'
    [void][WorkspaceUi]::SetWindowPos($window,[IntPtr]::Zero,20,20,940,725,0x0014)
    [void][WorkspaceUi]::PostMessage($window,0x0111,[IntPtr]33504,[IntPtr]::Zero)
    Wait-For { [WorkspaceUi]::IsWindowVisible($driveTile) }
    [void][WorkspaceUi]::PostMessage($window,0x0111,[IntPtr]33502,[IntPtr]::Zero)
    Wait-For { (Get-ControlText ([WorkspaceUi]::GetDlgItem($window,33012))) -eq 'Pack Downloads…' }
    Save-WorkspacePreview 'downloads.png'
    [void][WorkspaceUi]::PostMessage($window,0x0111,[IntPtr]33500,[IntPtr]::Zero)
    Wait-For { [WorkspaceUi]::IsWindowVisible($scan) }
    Save-WorkspacePreview 'first-launch.png'
    $selectStep = [WorkspaceUi]::GetDlgItem($window, 33002)
    if ([WorkspaceUi]::IsWindowEnabled($selectStep)) { throw 'Select needs a completed scan.' }
    [void][WorkspaceUi]::PostMessage($window, 0x0111, [IntPtr]33003, [IntPtr]::Zero)
    Wait-For { (Get-ControlText $export) -eq 'Import filing lists…' -and [WorkspaceUi]::IsWindowVisible($export) }
    Save-WorkspacePreview 'copy-empty.png'
    [void][WorkspaceUi]::PostMessage($window, 0x0010, [IntPtr]::Zero, [IntPtr]::Zero)
    if (!$process.WaitForExit(10000)) { throw 'The empty workspace could not close.' }

    # A normal folder launch must publish and reopen a complete inventory before enabling Explorer.
    $downloads = [Environment]::ExpandEnvironmentVariables((Get-ItemPropertyValue -LiteralPath 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Explorer\User Shell Folders' -Name '{374DE290-123F-4565-9164-39C4925E467B}' -ErrorAction SilentlyContinue) ?? (Join-Path $env:USERPROFILE 'Downloads'))
    [void][IO.Directory]::CreateDirectory($downloads)
    $before = @(Get-ChildItem -LiteralPath $downloads -Filter 'DriveToolkit_Scan_*.tsv' -File).FullName
    $process = Start-Process -FilePath $app -ArgumentList ('"{0}"' -f $source) -PassThru
    Wait-For { $process.MainWindowHandle -ne [IntPtr]::Zero }
    $window = $process.MainWindowHandle
    $selectStep = [WorkspaceUi]::GetDlgItem($window, 33002)
    Wait-For { [WorkspaceUi]::IsWindowEnabled($selectStep) }
    $newScans = @(Get-ChildItem -LiteralPath $downloads -Filter 'DriveToolkit_Scan_*.tsv' -File |
        Where-Object { $_.FullName -notin $before -and $_.Name -match '^DriveToolkit_Scan_[0-9]{8}_[0-9]{6}_[0-9]{3}\.tsv$' })
    if ($newScans.Count -ne 1 -or (Get-Content -LiteralPath $newScans[0].FullName -Tail 1) -cne 'DriveToolkit Scan End') {
        throw 'Interactive scan did not save one complete timestamped inventory.'
    }
    [void][WorkspaceUi]::PostMessage($window, 0x0010, [IntPtr]::Zero, [IntPtr]::Zero)
    if (!$process.WaitForExit(10000)) { throw 'The scan workspace could not close.' }
    # Keep the generated inventory in the temporary Windows runner profile.

    $example = (Resolve-Path (Join-Path $PSScriptRoot '../tool/Saved_Scan_Template.tsv')).Path
    $schema = "Type`tPath`tBytes`tDiskBytes`tModifiedUTC`tFlags`tExtension`tDirectFiles`tDirectFolders`tTotalFiles`tTotalFolders`tStatus"
    foreach ($path in @($example, $snapshot, $newScans[0].FullName)) {
        if ((Get-Content -LiteralPath $path -TotalCount 1) -cne $schema) { throw 'Frozen scan header changed.' }
    }
    $inventory = @(Get-Content -LiteralPath $snapshot -Encoding utf8 | Select-Object -SkipLast 1 | ConvertFrom-Csv -Delimiter "`t")
    $largeRow = @($inventory | Where-Object Path -like '*\Large folder')
    $document = @($inventory | Where-Object Path -like '*\Document.txt')
    if ($largeRow.Count -ne 1 -or $largeRow[0].DirectFiles -ne '2048' -or $largeRow[0].TotalFiles -ne '2048' -or
        [int]$inventory[0].TotalFolders -le [int]$inventory[0].DirectFolders -or $document.Count -ne 1 -or
        $document[0].Extension -cne '.txt' -or $document[0].DirectFiles) {
        throw 'Offline scan extension or folder counts are inconsistent.'
    }
    $process = Start-Process -FilePath $app -ArgumentList ('/loadfrom "{0}"' -f $example) -PassThru
    Wait-For { $process.MainWindowHandle -ne [IntPtr]::Zero }
    $window = $process.MainWindowHandle
    Wait-For { [WorkspaceUi]::IsWindowEnabled([WorkspaceUi]::GetDlgItem($window,33002)) }
    [void][WorkspaceUi]::PostMessage($window,0x0111,[IntPtr]33002,[WorkspaceUi]::GetDlgItem($window,33002))
    Wait-For {
        $exampleList = [WorkspaceUi]::GetDlgItem([WorkspaceUi]::GetDlgItem($window,33024),33202)
        [WorkspaceUi]::IsWindowVisible($exampleList) -and [int][WorkspaceUi]::Message($exampleList,0x1004,[IntPtr]::Zero,[IntPtr]::Zero) -eq 1
    }
    [void][WorkspaceUi]::PostMessage($window,0x0010,[IntPtr]::Zero,[IntPtr]::Zero)
    if (!$process.WaitForExit(10000)) { throw 'Scan template did not close.' }

    $metrics = [ordered]@{}
    $timing = [Diagnostics.Stopwatch]::StartNew()
    $process = Start-Process -FilePath $app -ArgumentList ('/loadfrom "{0}"' -f $snapshot) -PassThru
    Wait-For { $process.MainWindowHandle -ne [IntPtr]::Zero }
    $window = $process.MainWindowHandle
    [void][WorkspaceUi]::SetWindowPos($window, [IntPtr]::Zero, 20, 20, 940, 725, 0x0014)
    $folderMap = [WorkspaceUi]::GetDlgItem($window, 33019)
    $selectStep = [WorkspaceUi]::GetDlgItem($window, 33002)
    Wait-For { [WorkspaceUi]::IsWindowEnabled($selectStep) }
    [void][WorkspaceUi]::PostMessage($window, 0x0111, [IntPtr]33002, $selectStep)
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
    $review = [WorkspaceUi]::GetDlgItem($explorer, 33222)
    if (![WorkspaceUi]::IsWindowVisible($review) -or [WorkspaceUi]::IsWindowVisible($selectionMenu) -or [WorkspaceUi]::IsWindowVisible($copySelected)) { throw 'Unexpected filing list actions.' }
    Save-WorkspacePreview 'explorer-details.png'
    # The Audit tab now opens the photo workspace directly, with one sampling setting.
    $sharedAction = [WorkspaceUi]::GetDlgItem($window,33023)
    [void][WorkspaceUi]::PostMessage($window,0x0111,[IntPtr]33504,[IntPtr]::Zero)
    Wait-For { [WorkspaceUi]::IsWindowVisible([WorkspaceUi]::GetDlgItem($window,33501)) }
    [void][WorkspaceUi]::PostMessage($window,0x0111,[IntPtr]33501,[IntPtr]::Zero)
    Wait-For { (Get-ControlText $sharedAction) -eq 'Show compressed' -and ![WorkspaceUi]::IsWindowEnabled($sharedAction) }
    [void][WorkspaceUi]::PostMessage($window,0x0111,[IntPtr]33504,[IntPtr]::Zero)
    Wait-For { [WorkspaceUi]::IsWindowVisible([WorkspaceUi]::GetDlgItem($window,33500)) }
    [void][WorkspaceUi]::PostMessage($window,0x0111,[IntPtr]33500,[IntPtr]::Zero)
    Wait-For { [WorkspaceUi]::IsWindowVisible([WorkspaceUi]::GetDlgItem($window,33004)) }
    $photos = [WorkspaceUi]::GetDlgItem($window, 33004)
    [void][WorkspaceUi]::PostMessage($window, 0x0111, [IntPtr]33004, $photos)
    $selectionRate = [WorkspaceUi]::GetDlgItem($window,33015)
    $advanced = [WorkspaceUi]::GetDlgItem($window,33016)
    $populationPane = [WorkspaceUi]::GetDlgItem($window,33191)
    $samplePane = [WorkspaceUi]::GetDlgItem($window,33192)
    Wait-For {
        [WorkspaceUi]::IsWindowVisible($folderMap) -and ![WorkspaceUi]::IsWindowVisible($populationPane) -and
        [WorkspaceUi]::IsWindowVisible($selectionRate) -and (Get-ControlText $selectionRate) -eq 'Selection: 20%' -and
        [WorkspaceUi]::IsWindowVisible($advanced) -and (Get-ControlText $advanced) -eq 'Advanced settings…' -and
        [WorkspaceUi]::IsWindowEnabled($sharedAction) -and (Get-ControlText $sharedAction) -eq 'Preview sample'
    }
    Save-WorkspacePreview 'audit.png'
    Save-WorkspacePreview 'photo-selection.png'
    [void][WorkspaceUi]::PostMessage($window,0x0111,[IntPtr]33015,$selectionRate)
    Wait-For {
        $dialog = [WorkspaceUi]::GetLastActivePopup($window)
        $dialog -ne $window -and [WorkspaceUi]::IsWindowVisible([WorkspaceUi]::GetDlgItem($dialog,1206))
    }
    $auditDialog = [WorkspaceUi]::GetLastActivePopup($window)
    $amount = [WorkspaceUi]::GetDlgItem($auditDialog,1206)
    if ((Get-ControlText $amount) -ne '20' -or [WorkspaceUi]::GetDlgItem($auditDialog,1237) -ne [IntPtr]::Zero) {
        throw 'Photo Audit must present only the selection percentage.'
    }
    [void][WorkspaceUi]::SetText($amount,0x000C,[IntPtr]::Zero,'1')
    [void][WorkspaceUi]::PostMessage($auditDialog,0x0111,[IntPtr]1,[IntPtr]::Zero)
    Wait-For { ![WorkspaceUi]::IsWindowVisible($auditDialog) -and (Get-ControlText $selectionRate) -eq 'Selection: 1%' }
    [void][WorkspaceUi]::PostMessage($window,0x0111,[IntPtr]33023,$sharedAction)
    # Two one-photo folders: one root photo, plus the nested photo and XMP companion.
    foreach ($auditPane in @($populationPane, $samplePane)) {
        Wait-For { [WorkspaceUi]::IsWindowVisible($auditPane) -and
            ![WorkspaceUi]::IsWindowVisible($folderMap) -and
            [int][WorkspaceUi]::Message($auditPane,0x1105,[IntPtr]::Zero,[IntPtr]::Zero) -eq 5 }
    }
    Start-Sleep -Milliseconds 500
    Save-WorkspacePreview 'photo-comparison.png'
    [void][WorkspaceUi]::PostMessage($window, 0x0111, [IntPtr]33001, [IntPtr]::Zero)
    Wait-For { [WorkspaceUi]::IsWindowVisible($folderMap) }
    $fitAll = [WorkspaceUi]::GetDlgItem($window,33022)
    Wait-For { [WorkspaceUi]::IsWindowVisible($fitAll) -and [WorkspaceUi]::IsWindowEnabled($fitAll) -and (Get-ControlText $fitAll) -eq 'Fit all' }
    [void][WorkspaceUi]::PostMessage($window,0x0111,[IntPtr]33022,$fitAll)
    Save-WorkspacePreview 'analysis.png'
    [void][WorkspaceUi]::PostMessage($window, 0x0111, [IntPtr]33002, $selectStep)
    Wait-For { [WorkspaceUi]::IsWindowVisible($details) }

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
    foreach ($expectedState in $true,$false) {
        [void][WorkspaceUi]::PostMessage($header,0x0201,[IntPtr]1,[IntPtr]0x80008)
        [void][WorkspaceUi]::PostMessage($header,0x0202,[IntPtr]::Zero,[IntPtr]0x80008)
        Wait-For { [WorkspaceUi]::IsWindowEnabled($exportList) -eq $expectedState }
    }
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
    if ([WorkspaceUi]::IsWindowVisible($pin)) { throw 'Unexpected Peek toolbar.' }
    Send-ListKey $details 0x28
    Wait-For { (Get-RowCount $peek) -eq 2048 }
    Send-ListKey $details 0x20
    Wait-For { [WorkspaceUi]::IsWindowEnabled($exportList) }
    Save-WorkspacePreview 'explorer-selection.png'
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
        [WorkspaceUi]::IsWindowEnabled($window) -and
            @(Get-ChildItem -LiteralPath $filingDestination -Filter 'Filing_List_*.tsv').Count -eq 1
    }
    $list = @(Get-ChildItem -LiteralPath $filingDestination -Filter 'Filing_List_*.tsv')
    if ($list.Count -ne 1) { throw 'Explorer did not save exactly one timestamped filing list.' }
    $records = @(Get-Content -LiteralPath $list[0].FullName -Encoding utf8)
    if ($records[0] -cne 'DriveToolkit Snapshot Filing List v1' -or !$records[1].StartsWith("root`t") -or
        $records[-1] -cne 'DriveToolkit Filing List End') {
        throw 'The Explorer filing list header, root metadata, or completion record is invalid.'
    }
    $expected = @("D`tEmpty folder", "D`tLarge folder") + @(1..2048 | ForEach-Object { "F`tLarge folder\Entry-{0:D4}.dat" -f $_ })
    if (Compare-Object $expected $records[2..($records.Count - 2)] -CaseSensitive) {
        throw 'The Explorer filing list did not match the exact checked folders and files.'
    }
    [void][WorkspaceUi]::PostMessage($explorer,0x0111,[IntPtr]33222,$review)
    Wait-For { (Get-ControlText $review) -eq 'Back to files' -and [int][WorkspaceUi]::Message([WorkspaceUi]::GetDlgItem($explorer,33330),0x1105,[IntPtr]::Zero,[IntPtr]::Zero) -eq 2050 }
    Save-WorkspacePreview 'checked-preview.png'
    [void][WorkspaceUi]::PostMessage($explorer,0x0111,[IntPtr]33222,$review)
    Wait-For { (Get-ControlText $review) -eq 'Review checked' }
    [void][WorkspaceUi]::PostMessage($window,0x0111,[IntPtr]33003,[IntPtr]::Zero)
    $copyTree = [WorkspaceUi]::GetDlgItem($window,33190)
    Wait-For { [WorkspaceUi]::IsWindowVisible($copyTree) -and [int][WorkspaceUi]::Message($copyTree,0x1105,[IntPtr]::Zero,[IntPtr]::Zero) -ge 2050 }
    if ([WorkspaceUi]::IsWindowVisible([WorkspaceUi]::GetDlgItem($window,33010))) { throw 'A snapshot source must follow the filing list.' }
    $sourceTree = [WorkspaceUi]::GetDlgItem($window,33193)
    if (![WorkspaceUi]::IsWindowVisible($sourceTree) -or [int][WorkspaceUi]::Message($sourceTree,0x1105,[IntPtr]::Zero,[IntPtr]::Zero) -lt 2050) { throw 'Source preview missing.' }
    foreach ($id in 33530,33531) { if (![WorkspaceUi]::IsWindowVisible([WorkspaceUi]::GetDlgItem($window,$id))) { throw 'Preview depth control missing.' } }
    $flatten = [WorkspaceUi]::GetDlgItem($window,33017)
    if (![WorkspaceUi]::IsWindowVisible($flatten) -or ![WorkspaceUi]::IsWindowEnabled($flatten) -or
        (Get-ControlText $flatten) -notmatch '^Flatten folders: Off') { throw 'Copy must show a separate flattening control defaulting to Off.' }
    if (![WorkspaceUi]::IsWindowVisible([WorkspaceUi]::GetDlgItem($window,33022)) -or
        ![WorkspaceUi]::IsWindowVisible([WorkspaceUi]::GetDlgItem($window,33015))) { throw 'Copy destination layout controls missing.' }
    Save-WorkspacePreview 'copy-filing-list.png'
    $runCopy = [WorkspaceUi]::GetDlgItem($window,33020)
    Wait-For { [WorkspaceUi]::IsWindowEnabled($runCopy) }
    [void][WorkspaceUi]::PostMessage($window,0x0111,[IntPtr]33020,$runCopy)
    Wait-For {
        $popup = [WorkspaceUi]::GetLastActivePopup($window)
        $planControl = [WorkspaceUi]::GetDlgItem($popup,33400)
        $startControl = [WorkspaceUi]::GetDlgItem($popup,1236)
        $popup -ne $window -and $planControl -ne [IntPtr]::Zero -and $startControl -ne [IntPtr]::Zero -and
            [WorkspaceUi]::IsWindowEnabled($startControl) -and (Get-ControlText $planControl) -match '2,?048 files'
    }
    $dialog = [WorkspaceUi]::GetLastActivePopup($window)
    $plan = Get-ControlText ([WorkspaceUi]::GetDlgItem($dialog,33400))
    if ($plan -notmatch '2,?048 files' -or $plan -notmatch '2.*MiB') { throw "Wrong confirmation plan $plan" }
    Save-WorkspacePreview 'copy-confirm.png' $dialog
    [void][WorkspaceUi]::PostMessage($dialog,0x0111,[IntPtr]1236,[WorkspaceUi]::GetDlgItem($dialog,1236))
    Wait-For { (Get-ControlText ([WorkspaceUi]::GetDlgItem($dialog,2))) -eq 'Stop' -or (Get-ControlText ([WorkspaceUi]::GetDlgItem($dialog,1))) -eq 'Close' }
    Start-Sleep -Milliseconds 400
    Save-WorkspacePreview 'copy-progress.png' $dialog
    for ($wait = 0; $wait -lt 900; ++$wait) {
        if ((Get-ControlText ([WorkspaceUi]::GetDlgItem($dialog,1))) -eq 'Close') { break }
        Start-Sleep -Milliseconds 100
    }
    if ($wait -eq 900) { throw 'The copy window did not reach completion.' }
    Save-WorkspacePreview 'copy-finished.png' $dialog
    [void][WorkspaceUi]::PostMessage([WorkspaceUi]::GetDlgItem($dialog,1),0x00F5,[IntPtr]::Zero,[IntPtr]::Zero)
    Wait-For { ![WorkspaceUi]::IsWindowVisible($dialog) }
    Wait-For { [WorkspaceUi]::IsWindowEnabled($window) }
    if (@(Get-ChildItem $filingDestination -Recurse -Filter 'Entry-*.dat').Count -ne 2048) { throw 'Incorrect number of copied files.' }
    [void][WorkspaceUi]::PostMessage($window,0x0111,[IntPtr]33002,$selectStep)
    Wait-For { [WorkspaceUi]::IsWindowVisible($details) }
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
    $previewFile = [WorkspaceUi]::GetDlgItem($explorer, 33228)
    Send-ListKey $details 0x24
    for ($index = 0; $index -lt 5; $index++) { Send-ListKey $details 0x28 }
    Wait-For { [WorkspaceUi]::IsWindowVisible($previewFile) -and (Get-ControlText $previewFile) -eq 'Preview text' }
    [void][WorkspaceUi]::PostMessage($explorer, 0x0111, [IntPtr]33228, $previewFile)
    Wait-For { (Get-ControlText $previewFile) -eq 'Metadata' }
    $textPreview = [WorkspaceUi]::FindWindowEx($explorer, $search, 'Edit', $null)
    if (!(Get-ControlText $textPreview).StartsWith('First 64 KiB')) { throw 'The bounded text preview did not load.' }
    for ($index = 0; $index -lt 2; $index++) { Send-ListKey $details 0x28 }
    Wait-For { [WorkspaceUi]::IsWindowVisible($previewFile) -and (Get-ControlText $previewFile) -eq 'Metadata' }
    Save-WorkspacePreview 'explorer-image-peek.png'
    if (Test-Path -LiteralPath (Join-Path $fixture 'tools/pdf-images/pdf-images.exe')) {
        Set-ExplorerCombo $scope 33206 1
        foreach ($item in @('Records.pdf', 'Peek-Word.docx')) {
            [void][WorkspaceUi]::SetText($search, 0x000C, [IntPtr]::Zero, '')
            Wait-For { (Get-RowCount $details) -gt 1 }
            [void][WorkspaceUi]::SetText($search, 0x000C, [IntPtr]::Zero, $item)
            Wait-For { (Get-RowCount $details) -eq 1 }
            Click-ExplorerRow ([int](52 * $dpi / 96)) $rowY
            Wait-For {
                (Get-ControlText $previewFile) -eq 'Metadata' -and
                ($(if ($item -eq 'Peek-Word.docx') { ([WorkspaceUi]::IsWindowVisible($textPreview) -and
                    (Get-ControlText $textPreview) -match 'Word preview fixture') } else { ![WorkspaceUi]::IsWindowVisible($textPreview) }))
            }
        }
    }
    if ([WorkspaceUi]::IsWindowEnabled($exportList)) { throw 'Opening previews changed the extraction selection.' }
    Write-Host 'Folder Peek loaded the explicit text preview and automatic file previews without changing selection.'
    $process.Refresh()
    $metrics.observed_peak_working_set_bytes = $process.PeakWorkingSet64
    $metrics.inventory_files = @($inventory | Where-Object Type -eq F).Count
    $metrics.dpi = [WorkspaceUi]::GetDpiForWindow($window)
    if ($PreviewDirectory) {
        $metrics | ConvertTo-Json | Set-Content -Encoding utf8 -LiteralPath (Join-Path $PreviewDirectory 'explorer-metrics.json')
    }
    [void][WorkspaceUi]::PostMessage($window, 0x0010, [IntPtr]::Zero, [IntPtr]::Zero)
    if (!$process.WaitForExit(10000)) { throw 'The interactive workspace did not close.' }
}
finally {
    if ($process -and !$process.HasExited) { $process.Kill(); $process.WaitForExit() }
    if (Test-Path -LiteralPath $fixture) { Remove-Item -LiteralPath $fixture -Recurse -Force }
}
