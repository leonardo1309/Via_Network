<#
.SYNOPSIS
    Compila y corre el simulador de escritorio del validador Via Network.

.DESCRIPTION
    Compila lib/via_core + sim/sim_main.cpp como un ejecutable nativo de PC. No necesita ESP32,
    ni PlatformIO, ni el lector NFC, ni el modulo GPS.

    Busca un compilador en este orden:
      1. g++ en el PATH (MinGW/MSYS2/WSL)
      2. cl.exe de Visual Studio (lo localiza con vswhere y carga vcvars64.bat)

    Nota: `pio run -e native` NO sirve aqui — el platform "native" de PlatformIO invoca g++ a
    secas y no sabe usar MSVC, que es el unico compilador de escritorio instalado en esta maquina.

.PARAMETER Test
    Corre la prueba de extremo a extremo automatica en vez de la consola interactiva.
    Devuelve codigo de salida 0 si todas las verificaciones pasan.

.PARAMETER BuildOnly
    Solo compila, no ejecuta.

.EXAMPLE
    .\build_sim.ps1
    Compila y abre la consola interactiva.

.EXAMPLE
    .\build_sim.ps1 -Test
    Compila y corre la prueba automatica.
#>
[CmdletBinding()]
param(
    [switch]$Test,
    [switch]$BuildOnly,
    # Todo lo que no sea -Test/-BuildOnly se pasa tal cual al simulador, p.ej.
    #   .\build_sim.ps1 -- --operator 0xABC... --account via-deployer
    [Parameter(ValueFromRemainingArguments = $true)]
    [string[]]$SimArgs
)

$ErrorActionPreference = 'Stop'

$simDir = $PSScriptRoot
$firmwareDir = Split-Path -Parent $simDir
$coreDir = Join-Path $firmwareDir 'lib\via_core'
$buildDir = Join-Path $simDir 'build'
$exePath = Join-Path $buildDir 'via_sim.exe'

if (-not (Test-Path $buildDir)) {
    New-Item -ItemType Directory -Path $buildDir | Out-Null
}

$sources = @()
$sources += (Get-ChildItem -Path $coreDir -Filter '*.cpp' | ForEach-Object { $_.FullName })
$sources += (Join-Path $simDir 'sim_main.cpp')

Write-Host "Compilando el simulador..." -ForegroundColor Cyan
Write-Host "  nucleo : $coreDir"
Write-Host "  fuentes: $($sources.Count) archivos"

# --- 1. g++ si esta disponible ---
$gpp = Get-Command g++ -ErrorAction SilentlyContinue
if ($gpp) {
    Write-Host "  toolchain: g++ ($($gpp.Source))" -ForegroundColor DarkGray
    $args = @('-std=c++17', '-O2', '-Wall', '-Wextra', "-DVIA_NATIVE_BUILD", "-I$coreDir", '-o', $exePath) + $sources
    & $gpp.Source @args
    if ($LASTEXITCODE -ne 0) { throw "g++ fallo con codigo $LASTEXITCODE" }
}
else {
    # --- 2. MSVC ---
    $vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
    if (-not (Test-Path $vswhere)) {
        throw "No se encontro ni g++ ni vswhere.exe. Instala MinGW-w64 o las C++ build tools de Visual Studio."
    }

    $vsRoot = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    if (-not $vsRoot) {
        throw "Visual Studio esta instalado pero sin el componente 'Desktop development with C++'."
    }

    $vcvars = Join-Path $vsRoot 'VC\Auxiliary\Build\vcvars64.bat'
    if (-not (Test-Path $vcvars)) {
        throw "No se encontro vcvars64.bat en $vsRoot"
    }

    Write-Host "  toolchain: MSVC ($vsRoot)" -ForegroundColor DarkGray

    # /wd4996 : MSVC marca snprintf/strcpy como "inseguras"; son estandar C99 y el codigo tiene que
    #           compilar igual para el ESP32, asi que no se usan las variantes _s de Microsoft.
    $quotedSources = ($sources | ForEach-Object { "`"$_`"" }) -join ' '
    # El backslash duplicado antes de la comilla de cierre es obligatorio: la ruta del proyecto
    # tiene un espacio ("VIA Network") asi que hay que citarla, y un `\"` final lo interpretaria
    # cl.exe como comilla escapada, comiendose el cierre. `\\"` produce la ruta con su backslash.
    $clArgs = "/nologo /EHsc /std:c++17 /W3 /wd4996 /DVIA_NATIVE_BUILD /I`"$coreDir`" $quotedSources /Fe:`"$exePath`" /Fo:`"$buildDir\\`""

    $cmd = "`"$vcvars`" >nul 2>&1 && cl $clArgs"
    $output = & cmd /c $cmd 2>&1
    if ($LASTEXITCODE -ne 0) {
        $output | ForEach-Object { Write-Host $_ }
        throw "cl.exe fallo con codigo $LASTEXITCODE"
    }
}

Write-Host "OK -> $exePath" -ForegroundColor Green

if ($BuildOnly) { return }

Write-Host ""
$runArgs = @()
if ($Test) { $runArgs += '--test' }
if ($SimArgs) { $runArgs += $SimArgs }

& $exePath @runArgs
if ($Test) { exit $LASTEXITCODE }
