[CmdletBinding()]
param(
    [ValidateSet('RelWithDebInfo', 'Release', 'Debug', 'MinSizeRel')]
    [string] $Configuration = $(if ($env:BUILD_CONFIG) { $env:BUILD_CONFIG } else { 'RelWithDebInfo' })
)

$ErrorActionPreference = 'Stop'

$projectRoot = Resolve-Path (Join-Path $PSScriptRoot '..')
$buildSpecPath = Join-Path $projectRoot 'buildspec.json'
$buildSpec = Get-Content -LiteralPath $buildSpecPath -Raw | ConvertFrom-Json

$isccCmd = Get-Command ISCC.exe -ErrorAction SilentlyContinue
$compilerCandidates = @(
    $(if ($isccCmd) { $isccCmd.Source }),
    (Join-Path $env:LOCALAPPDATA 'Programs\Inno Setup 6\ISCC.exe'),
    'C:\Program Files (x86)\Inno Setup 6\ISCC.exe',
    'C:\Program Files\Inno Setup 6\ISCC.exe'
) | Where-Object { -not [string]::IsNullOrWhiteSpace($_) }

$compiler = $compilerCandidates | Where-Object { Test-Path -LiteralPath $_ } | Select-Object -First 1
if (-not $compiler) {
    throw 'Inno Setup 6 (ISCC.exe) nao foi encontrado. Instale o Inno Setup 6 para gerar o instalador.'
}

$pluginName = $buildSpec.name
$pluginVersion = $buildSpec.version
$payloadDll = Join-Path $projectRoot "release\$Configuration\$pluginName\bin\64bit\$pluginName.dll"
if (-not (Test-Path -LiteralPath $payloadDll)) {
    throw "Payload do plugin nao encontrado em '$payloadDll'. Compile e instale o plugin antes de gerar o instalador."
}

$signScript = Join-Path $PSScriptRoot 'Sign-WindowsArtifact.ps1'
$canSign = (-not [string]::IsNullOrWhiteSpace($env:WINDOWS_SIGNING_CERTIFICATE_BASE64)) -and
           (-not [string]::IsNullOrWhiteSpace($env:WINDOWS_SIGNING_CERTIFICATE_PASSWORD)) -and
           (Test-Path -LiteralPath $signScript)

if ($canSign) {
    Write-Host "[StreamMedia] Assinando DLL do plugin antes de empacotar..."
    & powershell.exe -NoProfile -ExecutionPolicy Bypass -File $signScript -Path $payloadDll
    if ($LASTEXITCODE -ne 0) {
        throw "Assinatura da DLL falhou com codigo $LASTEXITCODE."
    }
}

$issPath = Join-Path $projectRoot 'installer\stream-media-plugin.iss'
$compilerArguments = @(
    "/DPluginConfig=$Configuration",
    "/DPluginVersion=$pluginVersion"
)
if ($canSign) {
    $compilerArguments += '/DSignBuild=1'
    $compilerArguments += "/Sstreammedia=powershell.exe -NoProfile -ExecutionPolicy Bypass -File `"$signScript`" -Path `$f"
}
$compilerArguments += $issPath

Get-Process "$pluginName-$pluginVersion-windows-x64-installer*" -ErrorAction SilentlyContinue |
    Stop-Process -Force -ErrorAction SilentlyContinue
Start-Sleep -Milliseconds 300

Write-Host "[StreamMedia] Gerando instalador com Inno Setup ($compiler)..."
& $compiler @compilerArguments
if ($LASTEXITCODE -ne 0) {
    throw "Inno Setup terminou com codigo $LASTEXITCODE."
}

$installerPath = Join-Path $projectRoot "release\$pluginName-$pluginVersion-windows-x64-installer.exe"
if (-not (Test-Path -LiteralPath $installerPath)) {
    throw "Instalador esperado nao encontrado em '$installerPath'."
}

Write-Host "[OK] Instalador gerado com sucesso: $installerPath"
