param(
    [Parameter(Mandatory)]
    [string]$Executable
)

$ErrorActionPreference = 'Stop'
$testedExecutable = (Resolve-Path -LiteralPath $Executable).Path
$fixture = Join-Path ([System.IO.Path]::GetTempPath()) ('DriveToolkitSmoke-' + [guid]::NewGuid())
try {
    $source = Join-Path $fixture 'source'
    $subfolder = Join-Path $source '子目錄'
    $destination = Join-Path $fixture 'inventory'
    $exe = Join-Path $fixture 'DriveToolkit-portable.exe'
    New-Item -ItemType Directory -Path $subfolder -Force | Out-Null
    Copy-Item -LiteralPath $testedExecutable -Destination $exe
    $files = @{
        (Join-Path $source 'a,b.JPG') = 'hello'
        (Join-Path $subfolder '報告.txt') = 'world'
        (Join-Path $subfolder 'archive.zip') = 'another file'
        (Join-Path $subfolder 'valuable.dtspecial') = 'custom recovery rule'
    }
    foreach ($file in $files.Keys) {
        [System.IO.File]::WriteAllText($file, $files[$file])
    }
    function Invoke-Toolkit([string]$arguments) {
        $process = Start-Process -FilePath $exe -ArgumentList $arguments -PassThru
        if (!$process.WaitForExit(60000)) {
            $process.Kill()
            throw 'DriveToolkit timed out.'
        }
        return $process.ExitCode
    }

    $exitCode = Invoke-Toolkit ('/inventoryto "{0}" "{1}"' -f $destination, $source)
    if ($exitCode -ne 0) { throw "Scan exited with code $exitCode" }

    $rules = Join-Path $fixture 'rules.tsv'
    "DriveToolkit Recovery Rules v1`nextension`tdtspecial`tuser-selected extension" |
        Set-Content -Encoding utf8 -LiteralPath $rules
    $settings = [IO.Path]::ChangeExtension($exe, 'ini')
    $prior = Get-Content -Raw -LiteralPath $settings
    "$prior`n[Recovery]`nReviewRulesPath=$rules" | Set-Content -Encoding unicode -LiteralPath $settings
    $review = Join-Path $fixture 'ai-review'
    $reviewExit = Invoke-Toolkit ('/aireviewto "{0}" "{1}"' -f $review, $source)
    if ($reviewExit -ne 0) { throw "AI review export exited with code $reviewExit" }
    @('AI_Summary.md', 'Top_Level_Folders.csv', 'Folder_Inventory.csv', 'Important_Files.csv',
      'Unclassified_Files.csv', 'All_Files.csv', 'Scan_Errors.txt', 'Recovery_Selection.template.tsv', 'Export_Manifest.json') |
      ForEach-Object {
          if (!(Test-Path -LiteralPath (Join-Path $review $_))) { throw "Missing AI review file $_" }
      }
    $reviewManifest = Get-Content -LiteralPath (Join-Path $review 'Export_Manifest.json') -Raw | ConvertFrom-Json
    if ($reviewManifest.schema -ne 'drivetoolkit-ai-review/1' -or !$reviewManifest.export_complete) {
        throw 'AI review export metadata is invalid'
    }
    $important = @(Import-Csv -Encoding utf8 -LiteralPath (Join-Path $review 'Important_Files.csv'))
    if (!($important | Where-Object { $_.name -eq 'valuable.dtspecial' -and $_.recovery_reason -match 'user-selected extension' })) {
        throw 'A custom recovery rule did not classify its matching file.'
    }
    $snapshot = Join-Path $fixture 'inventory.txt'
    $exitCode = Invoke-Toolkit ('/saveto "{0}" "{1}"' -f $snapshot, $source)
    if ($exitCode -ne 0 -or (Get-Content -LiteralPath $snapshot -Tail 1) -cne '# DriveToolkit snapshot complete') {
        throw 'The TXT inventory snapshot did not finish cleanly.'
    }

    # CLI report destinations must never replace a file, even when it is in the scan.
    $guard = Join-Path $fixture 'must survive.txt'
    [System.IO.File]::WriteAllText($guard, 'preserve this content')
    $exitCode = Invoke-Toolkit ('/saveto "{0}" "{1}"' -f $guard, $source)
    if ($exitCode -ne 1 -or [System.IO.File]::ReadAllText($guard) -cne 'preserve this content') {
        throw 'Legacy report export failed to protect an existing file.'
    }
    $exitCode = Invoke-Toolkit ('/saveto "{0}:extra" "{1}"' -f $guard, $source)
    if ($exitCode -ne 1 -or (Get-Item -LiteralPath $guard -Stream extra -ErrorAction SilentlyContinue)) {
        throw 'Legacy report export accepted an alternate data stream on an existing file.'
    }
    $exitCode = Invoke-Toolkit ('/inventoryto "{0}" "{1}"' -f $destination, $source)
    if ($exitCode -ne 1) { throw 'The inventory command accepted an existing destination directory.' }
    if ((Invoke-Toolkit '/legacyuninstall') -ne 1) { throw 'Legacy uninstall was accepted.' }

    $required = @('Summary.txt', 'Directory_Tree.txt', 'Directory_Summary.csv', 'All_Files.csv',
        'File_Types.csv', 'Largest_Files.csv', 'Recovery_Candidates.csv', 'Scan_Errors.txt', 'Export_Manifest.json')
    foreach ($name in $required) {
        if (!(Test-Path -LiteralPath (Join-Path $destination $name) -PathType Leaf)) {
            throw "Missing report: $name"
        }
    }
    $manifest = Get-Content -Raw -Encoding utf8 (Join-Path $destination 'Export_Manifest.json') | ConvertFrom-Json
    if (!$manifest.export_complete -or $manifest.scope_limited -or $manifest.schema -ne 'drivetoolkit-inventory/1') {
        throw 'Unexpected manifest status.'
    }
    $inventory = @(Import-Csv -Encoding utf8 (Join-Path $destination 'All_Files.csv'))
    if ($inventory.Count -ne $files.Count) { throw 'Unexpected file count.' }
    foreach ($file in $files.Keys) {
        $row = $inventory | Where-Object full_path -CEQ $file
        if (!$row) { throw "Missing inventory path: $file" }
        if ([long]$row.logical_bytes -ne (Get-Item -LiteralPath $file).Length) { throw "Incorrect size: $file" }
        if ([System.IO.File]::ReadAllText($file) -cne $files[$file]) { throw "Source was modified: $file" }
    }
    if (@(Import-Csv (Join-Path $destination 'Directory_Summary.csv')).Count -ne 2) {
        throw 'Unexpected directory count.'
    }
    if (!(Test-Path -LiteralPath ([System.IO.Path]::ChangeExtension($exe, 'ini')))) {
        throw 'Portable configuration file was not created.'
    }
}
finally {
    if (Test-Path -LiteralPath $fixture) { Remove-Item -LiteralPath $fixture -Recurse -Force }
}
