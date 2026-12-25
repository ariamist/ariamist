param(
    [ValidateSet("auto", "debug", "release")]
    [string]$Config = "auto",
    [Parameter(ValueFromRemainingArguments = $true)]
    [string[]]$AppArgs
)

$ErrorActionPreference = "Stop"

if ($env:ARIAMIST_BIN) {
    if (-not (Test-Path -LiteralPath $env:ARIAMIST_BIN -PathType Leaf)) {
        Write-Error "ARIAMIST_BIN does not exist: $env:ARIAMIST_BIN"
        exit 1
    }
    Write-Host "Launching: $env:ARIAMIST_BIN"
    & $env:ARIAMIST_BIN @AppArgs
    exit $LASTEXITCODE
}

$repoRoot = $PSScriptRoot
$configs = if ($Config -eq "auto") { @("release", "debug") } else { @($Config) }
$candidates = [System.Collections.Generic.List[System.IO.FileInfo]]::new()

foreach ($cfg in $configs) {
    $cap = $cfg.Substring(0, 1).ToUpperInvariant() + $cfg.Substring(1)
    $patterns = @(
        (Join-Path $repoRoot ".huxerui\build\home-*\windows\$cfg\ariamist.exe"),
        (Join-Path $repoRoot ".huxerui\build\home-*\windows\$cfg\$cap\ariamist.exe"),
        (Join-Path $repoRoot "build\$cfg\ariamist.exe"),
        (Join-Path $repoRoot "build\$cap\ariamist.exe")
    )
    foreach ($pattern in $patterns) {
        Get-Item -Path $pattern -ErrorAction SilentlyContinue |
            Where-Object { -not $_.PSIsContainer } |
            ForEach-Object { $candidates.Add($_) }
    }
}

if ($Config -eq "auto") {
    Get-Item -Path (Join-Path $repoRoot "build\ariamist.exe") -ErrorAction SilentlyContinue |
        Where-Object { -not $_.PSIsContainer } |
        ForEach-Object { $candidates.Add($_) }
}

$selected = $candidates |
    Sort-Object -Property LastWriteTimeUtc -Descending |
    Select-Object -First 1

if (-not $selected) {
    if ($Config -eq "auto") {
        Write-Error "No built Ariamist binary found for Windows. Build it first with: huxerui build windows"
    } else {
        Write-Error "No built Ariamist $Config binary found for Windows. Build it first with: huxerui build windows --config $Config"
    }
    exit 1
}

Write-Host "Launching: $($selected.FullName)"
& $selected.FullName @AppArgs
exit $LASTEXITCODE
