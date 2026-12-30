# Rebuilds dist\DxfDwgThumb.dll from source (DXF/DWG/STL/STEP).
# MinGW-w64 path. The shipped dist DLL is built with the MSVC toolchain
# (see README); both toolchains compile the same 5 application sources.
# Requires a 64-bit MinGW-w64 GCC toolchain (g++, ar, strip) on PATH.
# Tested with w64devkit x64 2.12.1.7 (GCC 16.2.0) for the DXF/DWG version.
param(
    [string]$GxxPath = '',
    [string]$BuildDir = '',
    [string]$OutFile = ''
)

$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
if (-not $BuildDir) { $BuildDir = Join-Path $root 'build' }
if (-not $OutFile) { $OutFile = Join-Path $root 'dist\DxfDwgThumb.dll' }

if ($GxxPath) {
    $gxx = (Resolve-Path $GxxPath).Path
    $env:PATH = (Split-Path $gxx) + ';' + $env:PATH
} else {
    $cmd = Get-Command g++ -ErrorAction SilentlyContinue
    if (-not $cmd) {
        throw 'g++ not found in PATH. Install a 64-bit MinGW-w64 GCC toolchain (for example w64devkit) and add its bin directory to PATH, or pass -GxxPath.'
    }
    $gxx = $cmd.Source
    $env:PATH = (Split-Path $gxx) + ';' + $env:PATH
}
$ar = (Get-Command ar -ErrorAction Stop).Source
$strip = (Get-Command strip -ErrorAction Stop).Source

New-Item -ItemType Directory -Force -Path $BuildDir | Out-Null
$libRoot = Join-Path $root 'third_party\libdxfrw'
$libSrc = Join-Path $libRoot 'src'
$libObjDir = Join-Path $BuildDir 'libdxfrw-obj'
$libArchive = Join-Path $BuildDir 'libdxfrw_master.a'

if (-not (Test-Path $libArchive)) {
    $sourcesFile = Join-Path $libRoot 'libdxfrw_sources.cmake'
    $text = Get-Content -LiteralPath $sourcesFile -Raw
    $rels = [regex]::Matches($text, '\$\{CMAKE_CURRENT_LIST_DIR\}/([^"]+\.cpp)') |
        ForEach-Object { $_.Groups[1].Value }
    if (-not $rels -or $rels.Count -lt 100) { throw 'Could not parse libdxfrw_sources.cmake.' }
    New-Item -ItemType Directory -Force -Path $libObjDir | Out-Null
    Write-Host "Compiling libdxfrw ($($rels.Count) files)..."
    $sw = [Diagnostics.Stopwatch]::StartNew()
    $rels | ForEach-Object -Parallel {
        $rel = $_
        $src = Join-Path $using:libRoot ($rel -replace '/', '\')
        $obj = Join-Path $using:libObjDir (($rel -replace '/', '\') -replace '\.cpp$', '.o')
        if (Test-Path -LiteralPath $obj) { return }
        $objParent = Split-Path -Parent $obj
        if (-not (Test-Path -LiteralPath $objParent)) {
            New-Item -ItemType Directory -Force -Path $objParent | Out-Null
        }
        $gargs = @(
            '-std=c++17', '-O2', '-DNDEBUG', '-DUNICODE', '-D_UNICODE',
            '-ffunction-sections', '-fdata-sections', '-w',
            '-I' + $using:libSrc, '-I' + (Join-Path $using:libSrc 'intern'),
            '-c', $src, '-o', $obj
        )
        $out = & $using:gxx @gargs 2>&1 | Out-String
        if ($LASTEXITCODE -ne 0) {
            throw "libdxfrw compile failed: $rel`n$out"
        }
    } -ThrottleLimit 8
    $objs = $rels | ForEach-Object {
        Join-Path $libObjDir (($_ -replace '/', '\') -replace '\.cpp$', '.o')
    }
    & $ar rcs $libArchive @objs
    if ($LASTEXITCODE -ne 0) { throw 'ar failed while creating libdxfrw_master.a.' }
    Write-Host "libdxfrw built in $([int]$sw.Elapsed.TotalSeconds)s."
}

$appSrc = Join-Path $root 'src\DxfDwgThumb'
New-Item -ItemType Directory -Force -Path (Split-Path $OutFile) | Out-Null
$dllArgs = @(
    '-std=c++17', '-O2', '-ffunction-sections', '-fdata-sections',
    '-DNOMINMAX', '-DWIN32_LEAN_AND_MEAN', '-DUNICODE', '-D_UNICODE',
    '-I' + $libSrc, '-I' + (Join-Path $libSrc 'intern'), '-I' + $appSrc,
    '-shared',
    (Join-Path $appSrc 'cad_parser.cpp'),
    (Join-Path $appSrc 'cad_render.cpp'),
    (Join-Path $appSrc 'model_parser.cpp'),
    (Join-Path $appSrc 'model_render.cpp'),
    (Join-Path $appSrc 'com_provider.cpp'),
    $libArchive,
    '-o', $OutFile,
    '-static', '-static-libgcc', '-static-libstdc++', '-Wl,--gc-sections',
    '-lgdiplus', '-lole32', '-luuid', '-lshell32', '-lshlwapi', '-ladvapi32', '-lgdi32', '-luser32'
)
& $gxx @dllArgs
if ($LASTEXITCODE -ne 0) { throw 'DLL link failed.' }
& $strip --strip-all $OutFile
Write-Host "Built: $OutFile ($((Get-Item -LiteralPath $OutFile).Length) bytes)"
Write-Host 'Run dist\install.bat to install it for the current user.'