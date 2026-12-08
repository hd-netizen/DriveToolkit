param(
    [Parameter(Mandatory)]
    [string]$Executable
)

$ErrorActionPreference = 'Stop'
$exe = (Resolve-Path -LiteralPath $Executable).Path
$fixture = Join-Path ([System.IO.Path]::GetTempPath()) ('DriveToolkitSmoke-' + [guid]::NewGuid())
try {
    $source = Join-Path $fixture 'source'
    $subfolder = Join-Path $source '子目錄'
    $destination = Join-Path $fixture 'inventory'
    New-Item -ItemType Directory -Path $subfolder -Force | Out-Null
    $files = @{
        (Join-Path $source 'a,b.JPG') = 'hello'
        (Join-Path $subfolder '報告.txt') = 'world'
        (Join-Path $subfolder 'archive.zip') = 'another file'
    }
    foreach ($file in $files.Keys) {
        [System.IO.File]::WriteAllText($file, $files[$file])
    }
    $arguments = '/inventoryto "{0}" "{1}"' -f $destination, $source
    $process = Start-Process -FilePath $exe -ArgumentList $arguments -PassThru
    if (!$process.WaitForExit(60000)) {
        $process.Kill()
        throw 'The portable scan timed out.'
    }
    if ($process.ExitCode -ne 0) { throw "Scan exited with code $($process.ExitCode)" }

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
