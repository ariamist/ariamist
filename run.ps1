param(
    [ValidateSet("auto", "debug", "release")]
    [string]$Config = "debug",
    [switch]$NoBuild,
    [Parameter(ValueFromRemainingArguments = $true)]
    [string[]]$AppArgs
)

$ErrorActionPreference = "Stop"

if ($env:ARIAMIST_BIN) {
    if (-not (Test-Path -LiteralPath $env:ARIAMIST_BIN -PathType Leaf)) {
        throw "ARIAMIST_BIN does not exist: $env:ARIAMIST_BIN"
    }
    & $env:ARIAMIST_BIN @AppArgs
    exit $LASTEXITCODE
}

function Find-AriamistBuild {
    $configs = if ($Config -eq "auto") { "debug", "release" } else { $Config.ToLowerInvariant() }
    $rootBuild = Join-Path $PSScriptRoot "build"
    foreach ($cfg in $configs) {
        $variant = $cfg.Substring(0, 1).ToUpperInvariant() + $cfg.Substring(1)
        $dirs = @(
            Get-Item -Path (Join-Path $PSScriptRoot ".huxerui/build/home-*/windows/$cfg") -ErrorAction SilentlyContinue
            Get-Item -LiteralPath $rootBuild -ErrorAction SilentlyContinue
            Get-Item -LiteralPath (Join-Path $rootBuild $cfg) -ErrorAction SilentlyContinue
        )
        foreach ($dir in $dirs) {
            $cache = Join-Path $dir.FullName "CMakeCache.txt"
            $paths = @()
            if ($dir.FullName -ne $rootBuild -or
                ((Test-Path -LiteralPath $cache) -and
                 (Select-String -LiteralPath $cache -Pattern '^CMAKE_CONFIGURATION_TYPES:' -Quiet))) {
                $paths += "$variant/ariamist.exe"
            }
            if ($dir.FullName -ne $rootBuild -or $Config -eq "auto" -or
                ((Test-Path -LiteralPath $cache) -and
                 (Select-String -LiteralPath $cache -Pattern "^CMAKE_BUILD_TYPE:[^=]+=$cfg$" -Quiet))) {
                $paths += "ariamist.exe"
            }
            foreach ($path in $paths) {
                $exe = Get-Item -LiteralPath (Join-Path $dir.FullName $path) -ErrorAction SilentlyContinue
                if ($exe -and -not $exe.PSIsContainer) {
                    [PSCustomObject]@{
                        Executable = $exe.FullName
                        BuildDir = $dir.FullName
                        Variant = $variant
                        LastWriteTimeUtc = $exe.LastWriteTimeUtc
                    }
                }
            }
        }
    }
}

$selected = Find-AriamistBuild | Sort-Object LastWriteTimeUtc -Descending | Select-Object -First 1
if (-not $NoBuild -and $Config -ne "auto") {
    if (-not $selected) {
        Push-Location -LiteralPath $PSScriptRoot
        try {
            & huxerui build windows --config $Config.ToLowerInvariant()
            if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
        } finally {
            Pop-Location
        }
        $selected = Find-AriamistBuild | Sort-Object LastWriteTimeUtc -Descending | Select-Object -First 1
    } elseif (Test-Path -LiteralPath (Join-Path $selected.BuildDir "CMakeCache.txt")) {
        & cmake --build $selected.BuildDir --config $selected.Variant --target ariamist
        if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    }
}
if (-not $selected) {
    throw "No $Config executable found. Run huxerui build windows or set ARIAMIST_BIN."
}

Write-Host "Launching: $($selected.Executable)"
& $selected.Executable @AppArgs
exit $LASTEXITCODE
