# Record native behavior; this is not a conformance pass/fail runner.
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)]
    [string]$SpatialProvider,
    [Parameter(Mandatory = $true)]
    [string]$EndpointSettings,
    [string]$OutputDirectory = (Join-Path $PWD ("spatial-reference-" + (Get-Date -Format "yyyyMMdd-HHmmss")))
)

$ErrorActionPreference = "Stop"
if (Test-Path -LiteralPath $OutputDirectory) {
    throw "Output directory already exists; choose a new directory to preserve the previous results."
}
foreach ($bits in @(64, 32)) {
    if (-not (Test-Path -LiteralPath (Join-Path $PSScriptRoot "observe$bits.exe"))) {
        throw "Missing observe$bits.exe beside this script."
    }
}
$directory = New-Item -ItemType Directory -Path $OutputDirectory
$results = @()
foreach ($bits in @(64, 32)) {
    $program = Join-Path $PSScriptRoot "observe$bits.exe"
    $output = Join-Path $directory.FullName "observe$bits.jsonl"
    $errors = Join-Path $directory.FullName "observe$bits.stderr.txt"
    $process = Start-Process -FilePath $program -NoNewWindow -PassThru `
        -RedirectStandardOutput $output -RedirectStandardError $errors
    if (-not $process.WaitForExit(60000)) {
        $process.Kill()
        $process.WaitForExit()
        $status = "timed_out"
    } else {
        $process.WaitForExit()
        $status = if ($process.ExitCode -eq 77) { "spatial_unavailable" } `
            elseif ($process.ExitCode -eq 0) { "observations_recorded" } else { "failed" }
    }
    $malformed = $false
    $observations = @(foreach ($line in Get-Content -LiteralPath $output) {
        try { $line | ConvertFrom-Json } catch { $malformed = $true }
    })
    if ($status -eq "observations_recorded" -and
        ($malformed -or -not ($observations | Where-Object { $_.implementation -eq "windows" }))) {
        $status = "invalid_output"
    }
    if ($observations | Where-Object { $_.implementation -eq "wine" }) {
        $status = "not_native_windows"
    }
    $results += [ordered]@{
        bits = $bits
        executable_sha256 = (Get-FileHash -LiteralPath $program -Algorithm SHA256).Hash.ToLowerInvariant()
        status = $status
        exit_code = $process.ExitCode
        malformed_output = $malformed
        output = "observe$bits.jsonl"
    }
}
[ordered]@{
    recorded_utc = [DateTime]::UtcNow.ToString("o")
    spatial_provider = $SpatialProvider
    endpoint_settings = $EndpointSettings
    os_version = [Environment]::OSVersion.Version.ToString()
    results = $results
} | ConvertTo-Json -Depth 4 | Set-Content -LiteralPath (Join-Path $directory.FullName "manifest.json") -Encoding UTF8
Write-Output "Recorded observations in $($directory.FullName). A skipped or failed probe is not compatibility evidence."
