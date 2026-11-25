[CmdletBinding()]
param(
    [ValidateSet('all', 'plugin', 'tests', 'installer')]
    [string] $Mode = 'all',

    [ValidateSet('RelWithDebInfo', 'Release', 'Debug', 'MinSizeRel')]
    [string] $Configuration = 'RelWithDebInfo'
)

$ErrorActionPreference = 'Stop'

function Resolve-CMakeBinDir {
    $cmd = Get-Command cmake -ErrorAction SilentlyContinue
    if ($cmd) {
        return Split-Path -Parent $cmd.Source
    }

    $candidates = @(
        'C:\Program Files\CMake\bin',
        'C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin',
        'C:\Program Files\Microsoft Visual Studio\2022\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin',
        'C:\Program Files\Microsoft Visual Studio\2022\Professional\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin',
        'C:\Program Files\Microsoft Visual Studio\2022\Enterprise\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin',
        'C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin',
        'C:\Program Files (x86)\Microsoft Visual Studio\2019\BuildTools\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin'
    )

    foreach ($dir in $candidates) {
        if (Test-Path (Join-Path $dir 'cmake.exe')) {
            return $dir
        }
    }

    throw 'cmake.exe nao encontrado. Instale o CMake ou os componentes CMake do Visual Studio.'
}

$runTests = ($Mode -eq 'all' -or $Mode -eq 'tests')
$runPlugin = ($Mode -eq 'all' -or $Mode -eq 'plugin')
$runInstaller = ($Mode -eq 'all' -or $Mode -eq 'installer')

if ($runTests -or $runPlugin) {
    $cmakeBin = Resolve-CMakeBinDir
    if (-not ($env:PATH.Split(';') -contains $cmakeBin)) {
        $env:PATH = "$cmakeBin;$env:PATH"
    }

    Write-Host "[StreamMedia] Usando CMake em: $cmakeBin"
    & cmake --version
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
}

Push-Location $PSScriptRoot
try {
    if ($runTests) {
        Write-Host "`n=== [1/3] Compilando e executando testes unitarios standalone ==="
        & cmake --preset standalone-tests
        if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

        & cmake --build --preset standalone-tests --config $Configuration --parallel
        if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

        & ctest --test-dir build_tests --output-on-failure -C $Configuration
        if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    }

    if ($runPlugin) {
        Write-Host "`n=== [2/3] Configurando, compilando e instalando plugin OBS (windows-x64) ==="
        & cmake --preset windows-x64
        if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

        & cmake --build --preset windows-x64 --config $Configuration --parallel
        if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

        $prefix = Join-Path $PSScriptRoot "release/$Configuration"
        $legacyBinDir = Join-Path $prefix 'stream-media-plugin/bin'
        if (Test-Path -LiteralPath $legacyBinDir) {
            Remove-Item -LiteralPath $legacyBinDir -Recurse -Force
        }
        & cmake --install build_x64 --prefix $prefix --config $Configuration
        if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

        $dllPath = Join-Path $prefix 'stream-media-plugin/stream-media-plugin.dll'
        if (Test-Path $dllPath) {
            Write-Host "`n[OK] Plugin compilado com sucesso: $dllPath"
        } else {
            Write-Warning "Instalacao concluida, mas DLL esperada nao encontrada em: $dllPath"
        }
    }

    if ($runInstaller) {
        Write-Host "`n=== [3/3] Empacotando instalador Windows (Inno Setup 6) ==="
        $installerScript = Join-Path $PSScriptRoot 'scripts\Build-Installer.ps1'
        & $installerScript -Configuration $Configuration
    }
}
finally {
    Pop-Location
}
