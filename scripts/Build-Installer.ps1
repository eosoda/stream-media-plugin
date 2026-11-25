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
$payloadDll = Join-Path $projectRoot "release\$Configuration\$pluginName\$pluginName.dll"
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
    $compilerArguments += "/Sstreammedia=powershell.exe -NoProfile -ExecutionPolicy Bypass -File `"$signScript`" -Path `$q`$f`$q"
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

# Gerar tambem pacote .zip portatil no layout oficial OBS 33+ (stream-media-plugin/stream-media-plugin.dll + data/)
$zipPath = Join-Path $projectRoot "release\$pluginName-$pluginVersion-windows-x64.zip"
$stageRoot = Join-Path $projectRoot "release\_zip_stage"
$stagePluginDir = Join-Path $stageRoot $pluginName
if (Test-Path -LiteralPath $stageRoot) {
    Remove-Item -LiteralPath $stageRoot -Recurse -Force
}
if (Test-Path -LiteralPath $zipPath) {
    Remove-Item -LiteralPath $zipPath -Force
}
New-Item -ItemType Directory -Path $stagePluginDir -Force | Out-Null
Copy-Item -LiteralPath $payloadDll -Destination $stagePluginDir -Force
$payloadDataDir = Join-Path $projectRoot "release\$Configuration\$pluginName\data"
if (Test-Path -LiteralPath $payloadDataDir) {
    Copy-Item -LiteralPath $payloadDataDir -Destination (Join-Path $stagePluginDir 'data') -Recurse -Force
}
$changelogPath = Join-Path $projectRoot 'CHANGELOG.md'
if (Test-Path -LiteralPath $changelogPath) {
    Copy-Item -LiteralPath $changelogPath -Destination $stagePluginDir -Force
}
Compress-Archive -Path $stagePluginDir -DestinationPath $zipPath -CompressionLevel Optimal -Force
Remove-Item -LiteralPath $stageRoot -Recurse -Force
if (-not (Test-Path -LiteralPath $zipPath)) {
    throw "Pacote portatil .zip esperado nao encontrado em '$zipPath'."
}
Write-Host "[OK] Pacote portatil OBS 33+ gerado com sucesso: $zipPath"
