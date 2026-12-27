param(
    [string]$Root = (Split-Path -Parent $PSScriptRoot)
)

$ErrorActionPreference = 'Stop'
$rootPath = (Resolve-Path -LiteralPath $Root).Path
$failures = [System.Collections.Generic.List[string]]::new()
$today = [datetime]::UtcNow.Date

function Add-Failure([string]$Rule, [string]$RelPath, [int]$Line, [string]$Message) {
    if ($Line -gt 0) {
        $failures.Add("[$Rule] ${RelPath}:$Line - $Message")
    } else {
        $failures.Add("[$Rule] $RelPath - $Message")
    }
}

function Test-Ignored([string]$Rule, [string]$LineText, [string]$RelPath, [int]$LineNum) {
    if ($LineText -match '//\s*check-ignore:\s*([^\s(]+)\s*\([^)]*expires\s+(\d{4}-\d{2}-\d{2})[^)]*approved\s+[^)]+\)') {
        if ($Matches[1] -eq $Rule) {
            $expiry = [datetime]::ParseExact($Matches[2], 'yyyy-MM-dd', $null)
            if ($today -gt $expiry) {
                Add-Failure $Rule $RelPath $LineNum "check-ignore expired on $($Matches[2]); fix the violation or renew with human approval."
                return $false
            }
            return $true
        }
    }
    return $false
}

function Get-RelativePath([string]$FullPath) {
    $rel = $FullPath.Substring($rootPath.Length).TrimStart('\', '/')
    return $rel -replace '\\', '/'
}

# 1. cmake-version-cache
$cmakeFile = Join-Path $rootPath 'CMakeLists.txt'
if (Test-Path -LiteralPath $cmakeFile) {
    $cmakeText = Get-Content -LiteralPath $cmakeFile -Raw
    if ($cmakeText -match '\bset\s*\(\s*VSTMIC_VERSION\b[^\)]*\bCACHE\b') {
        Add-Failure 'cmake-version-cache' 'CMakeLists.txt' 0 'Do not cache VSTMIC_VERSION; use unset(VSTMIC_VERSION CACHE) and VSTMIC_VERSION_OVERRIDE instead.'
    }
    if ($cmakeText -notmatch 'unset\s*\(\s*VSTMIC_VERSION\s+CACHE\s*\)') {
        Add-Failure 'cmake-version-cache' 'CMakeLists.txt' 0 'Missing unset(VSTMIC_VERSION CACHE) to prevent stale cached version strings.'
    }
}

$workflowFile = Join-Path $rootPath '.github/workflows/windows.yml'
if (Test-Path -LiteralPath $workflowFile) {
    $wfLines = Get-Content -LiteralPath $workflowFile
    for ($i = 0; $i -lt $wfLines.Count; $i++) {
        if ($wfLines[$i] -match '-DVSTMIC_VERSION=') {
            Add-Failure 'cmake-version-cache' '.github/workflows/windows.yml' ($i + 1) 'Pass -DVSTMIC_VERSION_OVERRIDE= instead of -DVSTMIC_VERSION=.'
        }
    }
}

# 2. empty-defaults
$defaultsFile = Join-Path $rootPath 'src/config/defaults.json'
if (Test-Path -LiteralPath $defaultsFile) {
    $defaults = Get-Content -LiteralPath $defaultsFile -Raw | ConvertFrom-Json
    if ($defaults.input -ne '' -or $defaults.output -ne '' -or @($defaults.chain).Count -ne 0) {
        Add-Failure 'empty-defaults' 'src/config/defaults.json' 0 'Default configuration must keep input="", output="", and an empty chain ([]).'
    }
}

# 3. shared-word-ipc (channel.hpp layout static_asserts)
$channelFile = Join-Path $rootPath 'src/ipc/include/ipc/channel.hpp'
if (Test-Path -LiteralPath $channelFile) {
    $channelText = Get-Content -LiteralPath $channelFile -Raw
    if ($channelText -notmatch 'is_standard_layout_v<Block>' -or $channelText -notmatch 'sizeof\(Block\)') {
        Add-Failure 'shared-word-ipc' 'src/ipc/include/ipc/channel.hpp' 0 'Block must have static_assert checks for is_standard_layout_v<Block> and sizeof(Block).'
    }
}

# Scan source files in src/
$srcRoot = Join-Path $rootPath 'src'
if (Test-Path -LiteralPath $srcRoot) {
    $srcFiles = Get-ChildItem -LiteralPath $srcRoot -Recurse -File -Include '*.h', '*.hpp', '*.cpp'
    foreach ($file in $srcFiles) {
        $rel = Get-RelativePath $file.FullName
        $lines = Get-Content -LiteralPath $file.FullName
        for ($i = 0; $i -lt $lines.Count; $i++) {
            $line = $lines[$i]
            $lineNum = $i + 1

            # 3b. No raw volatile LONG in src/ipc/ or src/plugin/
            if (($rel -like 'src/ipc/*' -or $rel -like 'src/plugin/*') -and $line -match '\bvolatile\s+LONG\b') {
                if (-not (Test-Ignored 'shared-word-ipc' $line $rel $lineNum)) {
                    Add-Failure 'shared-word-ipc' $rel $lineNum 'Use Counter / SharedWord<T> from src/ipc/include/ipc/shared_word.hpp instead of volatile LONG.'
                }
            }

            # 4. no-terminate
            if ($line -match '\bstd::terminate\s*\(') {
                if (-not (Test-Ignored 'no-terminate' $line $rel $lineNum)) {
                    Add-Failure 'no-terminate' $rel $lineNum 'Do not call std::terminate(); signal stop/finish events and exit cleanly.'
                }
            }

            # 5. guarded-threads
            if ($line -match '\bstd::j?thread\s+\w+\s*\(') {
                $hasTry = $false
                $end = [Math]::Min($i + 8, $lines.Count - 1)
                for ($j = $i; $j -le $end; $j++) {
                    if ($lines[$j] -match '\btry\s*\{') {
                        $hasTry = $true
                        break
                    }
                }
                if (-not $hasTry -and -not (Test-Ignored 'guarded-threads' $line $rel $lineNum)) {
                    Add-Failure 'guarded-threads' $rel $lineNum 'Wrap thread lambda bodies in try { ... } catch (...) { ... } and signal stop/failure events.'
                }
            }

            # 6. no-aborting-swprintf
            if ($line -match '\bswprintf_s\s*\(') {
                if (-not (Test-Ignored 'no-aborting-swprintf' $line $rel $lineNum)) {
                    Add-Failure 'no-aborting-swprintf' $rel $lineNum 'Use _snwprintf_s(buf, _TRUNCATE, ...) instead of aborting swprintf_s.'
                }
            }

            # 7. single-win32-helpers
            if ($line -match '\bGetModuleFileNameW\s*\(' -and
                $rel -ne 'src/ipc/include/ipc/winutil.hpp' -and
                $rel -ne 'src/config/settings.cpp') {
                if (-not (Test-Ignored 'single-win32-helpers' $line $rel $lineNum)) {
                    Add-Failure 'single-win32-helpers' $rel $lineNum 'Use executablePath() / executableDir() from src/ipc/include/ipc/winutil.hpp instead of calling GetModuleFileNameW directly.'
                }
            }
            if ($rel -like 'src/ui/*' -and $rel -ne 'src/ui/view.hpp' -and
                $line -match '\b(GetOpenFileNameW|GetSaveFileNameW|GetEnvironmentVariableW)\s*\(') {
                if (-not (Test-Ignored 'single-win32-helpers' $line $rel $lineNum)) {
                    Add-Failure 'single-win32-helpers' $rel $lineNum 'Use View::pickFile() / View::envVar() from src/ui/view.hpp instead of calling Win32 dialog/env helpers directly.'
                }
            }
        }
    }
}

if ($failures.Count -gt 0) {
    foreach ($f in $failures) {
        [Console]::Error.WriteLine($f)
    }
    exit 1
}

Write-Host 'repo.checks passed'
exit 0
