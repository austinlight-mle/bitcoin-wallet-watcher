#requires -Version 5.1
<#
.SYNOPSIS
    Builds Bitcoin Wallet Watcher (native C++/Win32) with the MSVC Build Tools.

.DESCRIPTION
    Produces build\BtcWalletWatcher.exe and dist\BtcWalletWatcher.exe (statically linked CRT).
    With -Tests the core test executable is built; with -RunTests it is also executed.

.EXAMPLE
    powershell -ExecutionPolicy Bypass -File .\build.ps1 -Tests -RunTests
#>
param(
    [switch]$Tests,
    [switch]$RunTests,
    [switch]$Live,
    [switch]$Clean
)

$ErrorActionPreference = 'Stop'
$Root = Split-Path -Parent $MyInvocation.MyCommand.Path
Set-Location $Root

function Find-VsDevCmd {
    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
    if (-not (Test-Path $vswhere)) { throw 'vswhere.exe was not found. Install Visual Studio Build Tools 2022 with the C++ workload.' }
    $install = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    if (-not $install) { throw 'MSVC C++ build tools were not found. Install the Desktop development with C++ workload.' }
    $vcvars = Join-Path $install 'VC\Auxiliary\Build\vcvars64.bat'
    if (-not (Test-Path $vcvars)) { throw "vcvars64.bat was not found under $install" }
    return $vcvars
}

function Import-VsEnvironment {
    if ((Get-Command cl.exe -ErrorAction SilentlyContinue) -and $env:INCLUDE -and $env:LIB) { return }
    $vcvars = Find-VsDevCmd
    Write-Host "Loading MSVC environment from $vcvars"
    $lines = & cmd.exe /d /s /c "`"$vcvars`" >nul && set"
    if ($LASTEXITCODE -ne 0) { throw 'Failed to initialize the Visual Studio developer environment.' }
    foreach ($line in $lines) {
        if ($line -match '^([^=]+)=(.*)$') {
            Set-Item -Path ("Env:" + $matches[1]) -Value $matches[2]
        }
    }
    if (-not (Get-Command cl.exe -ErrorAction SilentlyContinue)) { throw 'cl.exe is still not available after loading vcvars64.' }
}

function Invoke-Tool {
    param([string]$Exe, [string[]]$Arguments)
    & $Exe @Arguments
    if ($LASTEXITCODE -ne 0) { throw "$Exe failed with exit code $LASTEXITCODE" }
}

Import-VsEnvironment

$BuildDir = Join-Path $Root 'build'
$ObjDir = Join-Path $BuildDir 'obj'
$DistDir = Join-Path $Root 'dist'
if ($Clean) {
    if (Test-Path $ObjDir) { Remove-Item -Recurse -Force $ObjDir }
    foreach ($f in @('BtcWalletWatcher.exe', 'test_core.exe')) {
        $p = Join-Path $BuildDir $f
        if (Test-Path $p) { Remove-Item -Force $p }
    }
}
New-Item -ItemType Directory -Force -Path $ObjDir, $DistDir | Out-Null

$rc = (Get-Command rc.exe -ErrorAction SilentlyContinue)
if ($rc) {
    $RcExe = $rc.Source
} else {
    $sdk = Get-ChildItem (Join-Path ${env:ProgramFiles(x86)} 'Windows Kits\10\bin') -Directory -ErrorAction SilentlyContinue |
        Where-Object { Test-Path (Join-Path $_.FullName 'x64\rc.exe') } | Sort-Object Name -Descending | Select-Object -First 1
    if (-not $sdk) { throw 'rc.exe (Windows SDK Resource Compiler) was not found.' }
    $RcExe = Join-Path $sdk.FullName 'x64\rc.exe'
}

$CoreCpp = @('util', 'crypto', 'bitcoin', 'spreadsheet', 'config', 'api', 'watcher', 'import')
$UiCpp = @('ui_theme', 'ui_dialogs', 'ui_main', 'main')

$CppFlags = @(
    '/nologo', '/c', '/O2', '/MT', '/std:c++17', '/EHsc', '/utf-8', '/W3', '/wd4996',
    '/DUNICODE', '/D_UNICODE', '/D_WIN32_WINNT=0x0A00', '/DWINVER=0x0A00',
    '/D_CRT_SECURE_NO_WARNINGS', '/DSECP256K1_STATIC',
    '/Ithird_party', '/Ithird_party/secp256k1/include', '/Ithird_party/libxls/include', '/Ithird_party/miniz', '/Isrc'
)

Write-Host 'Compiling third-party C sources...'
$CCommon = @('/nologo', '/c', '/TC', '/O2', '/MT', '/D_CRT_SECURE_NO_WARNINGS')
Invoke-Tool 'cl.exe' ($CCommon + @('/DSECP256K1_STATIC', '/DENABLE_MODULE_SCHNORRSIG=1', '/DENABLE_MODULE_EXTRAKEYS=1',
    '/DECMULT_WINDOW_SIZE=15', '/DCOMB_BLOCKS=43', '/DCOMB_TEETH=6',
    '/Ithird_party/secp256k1/include', '/Ithird_party/secp256k1/src',
    "/Fo$ObjDir\secp256k1.obj", 'third_party/secp256k1/src/secp256k1.c'))
foreach ($f in @('precomputed_ecmult', 'precomputed_ecmult_gen')) {
    Invoke-Tool 'cl.exe' ($CCommon + @('/DSECP256K1_STATIC', '/DENABLE_MODULE_SCHNORRSIG=1', '/DENABLE_MODULE_EXTRAKEYS=1',
        '/DECMULT_WINDOW_SIZE=15', '/DCOMB_BLOCKS=43', '/DCOMB_TEETH=6',
        '/Ithird_party/secp256k1/include', '/Ithird_party/secp256k1/src',
        "/Fo$ObjDir\$f.obj", ('third_party/secp256k1/src/' + $f + '.c')))
}
Invoke-Tool 'cl.exe' ($CCommon + @('/Ithird_party/miniz', "/Fo$ObjDir\miniz.obj", 'third_party/miniz/miniz.c'))
foreach ($f in @('xls', 'ole', 'xlstool', 'endian', 'locale')) {
    Invoke-Tool 'cl.exe' ($CCommon + @('/D_CRT_NONSTDC_NO_WARNINGS', '/Drestrict=__restrict',
        '/Ithird_party/libxls', '/Ithird_party/libxls/include', '/Ithird_party/libxls/src',
        "/Fo$ObjDir\xls_$f.obj", ('third_party/libxls/src/' + $f + '.c')))
}

Write-Host 'Compiling core C++ sources...'
foreach ($name in $CoreCpp) {
    Invoke-Tool 'cl.exe' ($CppFlags + @("/Fo$ObjDir\$name.obj", ('src/' + $name + '.cpp')))
}

Write-Host 'Compiling UI and application sources...'
foreach ($name in $UiCpp) {
    Invoke-Tool 'cl.exe' ($CppFlags + @("/Fo$ObjDir\$name.obj", ('src/' + $name + '.cpp')))
}

Write-Host 'Compiling resources...'
Invoke-Tool $RcExe @('/nologo', '/fo', (Join-Path $ObjDir 'app.res'), 'app.rc')

$CObjs = @('secp256k1', 'precomputed_ecmult', 'precomputed_ecmult_gen', 'miniz', 'xls_xls', 'xls_ole', 'xls_xlstool', 'xls_endian', 'xls_locale') |
    ForEach-Object { Join-Path $ObjDir ($_ + '.obj') }
$CoreObjs = $CoreCpp | ForEach-Object { Join-Path $ObjDir ($_ + '.obj') }
$UiObjs = $UiCpp | ForEach-Object { Join-Path $ObjDir ($_ + '.obj') }
$AppLibs = @('user32.lib', 'gdi32.lib', 'gdiplus.lib', 'winhttp.lib', 'bcrypt.lib', 'crypt32.lib', 'shell32.lib', 'shlwapi.lib',
    'ole32.lib', 'comctl32.lib', 'comdlg32.lib', 'uxtheme.lib', 'advapi32.lib', 'oleaut32.lib', 'uuid.lib')

Write-Host 'Linking BtcWalletWatcher.exe...'
$AppExe = Join-Path $BuildDir 'BtcWalletWatcher.exe'
Invoke-Tool 'cl.exe' (@('/nologo', ('/Fe:' + $AppExe)) + $UiObjs + $CoreObjs + $CObjs + @((Join-Path $ObjDir 'app.res')) + $AppLibs +
    @('/link', '/SUBSYSTEM:WINDOWS', '/MANIFEST:NO'))
Copy-Item -Force $AppExe (Join-Path $DistDir 'BtcWalletWatcher.exe')
Write-Host ("Built: {0} ({1:N0} bytes)" -f (Join-Path $DistDir 'BtcWalletWatcher.exe'), (Get-Item (Join-Path $DistDir 'BtcWalletWatcher.exe')).Length)

if ($Tests -or $RunTests) {
    Write-Host 'Compiling tests...'
    Invoke-Tool 'cl.exe' ($CppFlags + @("/Fo$ObjDir\test_core.obj", 'tests/test_core.cpp'))
    $TestExe = Join-Path $BuildDir 'test_core.exe'
    Invoke-Tool 'cl.exe' (@('/nologo', ('/Fe:' + $TestExe), (Join-Path $ObjDir 'test_core.obj')) + $CoreObjs + $CObjs +
        @('winhttp.lib', 'bcrypt.lib', 'crypt32.lib'))
    Write-Host "Built: $TestExe"
    if ($RunTests) {
        $testArgs = @()
        if ($Live) { $testArgs += '--live' }
        Invoke-Tool $TestExe $testArgs
    }
}

Write-Host 'Build succeeded.'
