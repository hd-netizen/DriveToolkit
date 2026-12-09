param(
    [Parameter(Mandatory)][string]$Executable,
    [Parameter(Mandatory)][string]$Output,
    [ValidateSet(100000,1000000,5000000)][int]$Records = 100000
)

$ErrorActionPreference = 'Stop'
$app = (Resolve-Path -LiteralPath $Executable).Path
$fixture = Join-Path ([System.IO.Path]::GetTempPath()) ('drivetoolkit-benchmark-' + [guid]::NewGuid())
$source = Join-Path $fixture 'inventory-source'
New-Item -ItemType Directory -Path $source -Force | Out-Null
$measurements = @()

function Measure-CommandLine([string]$name, [string]$arguments) {
    $clock = [Diagnostics.Stopwatch]::StartNew()
    $process = Start-Process -FilePath $app -ArgumentList $arguments -PassThru
    $peak = 0L
    try {
        do {
            try {
                $process.Refresh()
                $peak = [Math]::Max($peak, $process.PeakWorkingSet64)
            } catch [InvalidOperationException] {
                if (!$process.HasExited) { throw }
            }
            if ($clock.Elapsed.TotalMinutes -gt 15) { throw "$name timed out" }
        } while (!$process.WaitForExit(50))
        if ($process.ExitCode -ne 0) { throw "$name exited with code $($process.ExitCode)" }
        [ordered]@{
            operation = $name
            elapsed_seconds = [Math]::Round($clock.Elapsed.TotalSeconds, 3)
            observed_peak_working_set_bytes = $peak
        }
    } finally {
        if (!$process.HasExited) { $process.Kill(); $process.WaitForExit() }
        $process.Dispose()
    }
}

try {
    $itemsPerDirectory = 1000
    for ($directory = 0; $directory -lt $Records / $itemsPerDirectory; $directory++) {
        $folder = Join-Path $source ('folder-{0:D5}' -f $directory)
        [void][IO.Directory]::CreateDirectory($folder)
        for ($i = 0; $i -lt $itemsPerDirectory; $i++) {
            [IO.File]::Create((Join-Path $folder ('report-{0:D4}.txt' -f $i))).Dispose()
        }
    }
    $snapshot = Join-Path $fixture 'inventory.txt'
    $review = Join-Path $fixture 'review'
    $measurements += Measure-CommandLine 'scan_and_save_txt_snapshot' ('/saveto "{0}" "{1}"' -f $snapshot, $source)
    $measurements += Measure-CommandLine 'scan_and_export_ai_review' ('/aireviewto "{0}" "{1}"' -f $review, $source)
    $manifest = Get-Content -LiteralPath (Join-Path $review 'Export_Manifest.json') -Raw | ConvertFrom-Json
    $inventory = @($manifest.reports | Where-Object name -EQ 'All_Files.csv')
    if ($inventory.Count -ne 1 -or $inventory[0].rows -ne $Records) { throw 'Benchmark output record count mismatch' }
    $result = [ordered]@{
        records = $Records
        files_per_directory = $itemsPerDirectory
        bytes_per_file = 0
        os = [Environment]::OSVersion.VersionString
        logical_processors = [Environment]::ProcessorCount
        runner = $env:RUNNER_ENVIRONMENT
        measurements = $measurements
    } | ConvertTo-Json -Depth 5
    $result | Set-Content -LiteralPath $Output -Encoding utf8
    Write-Output $result
} finally {
    Remove-Item -LiteralPath $fixture -Recurse -Force
}
