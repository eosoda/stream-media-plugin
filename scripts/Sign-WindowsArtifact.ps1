[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)]
    [string]$Path
)

$ErrorActionPreference = 'Stop'

if (-not (Test-Path -LiteralPath $Path)) {
    throw "Artefato nao encontrado para assinatura: '$Path'"
}

$certBase64 = $env:WINDOWS_SIGNING_CERTIFICATE_BASE64
$certPassword = $env:WINDOWS_SIGNING_CERTIFICATE_PASSWORD
if ([string]::IsNullOrWhiteSpace($certBase64) -or [string]::IsNullOrWhiteSpace($certPassword)) {
    Write-Host "[Sign] Credenciais WINDOWS_SIGNING_CERTIFICATE_* nao configuradas; pulando assinatura de '$Path'."
    exit 0
}

$signtool = Get-Command signtool.exe -ErrorAction SilentlyContinue | Select-Object -ExpandProperty Source -First 1
if (-not $signtool) {
    $kitRoot = 'C:\Program Files (x86)\Windows Kits\10\bin'
    if (Test-Path -LiteralPath $kitRoot) {
        $signtool = Get-ChildItem -LiteralPath $kitRoot -Filter 'signtool.exe' -Recurse -ErrorAction SilentlyContinue |
            Where-Object { $_.FullName -match '\\x64\\signtool\.exe$' } |
            Sort-Object FullName -Descending |
            Select-Object -ExpandProperty FullName -First 1
    }
}

if (-not $signtool) {
    throw 'signtool.exe nao encontrado no sistema. Instale o Windows 10/11 SDK ou ajuste o PATH.'
}

$tempPfx = Join-Path ([System.IO.Path]::GetTempPath()) ("sm-sign-" + [System.Guid]::NewGuid().ToString('N') + '.pfx')
try {
    $bytes = [System.Convert]::FromBase64String($certBase64.Trim())
    [System.IO.File]::WriteAllBytes($tempPfx, $bytes)

    Write-Host "[Sign] Assinando '$Path'..."
    & $signtool sign /f $tempPfx /p $certPassword /fd SHA256 /tr 'http://timestamp.digicert.com' /td SHA256 $Path
    if ($LASTEXITCODE -ne 0) {
        throw "signtool falhou com codigo $LASTEXITCODE para '$Path'."
    }
    Write-Host "[Sign] Assinado com sucesso: '$Path'"
} finally {
    if (Test-Path -LiteralPath $tempPfx) {
        Remove-Item -LiteralPath $tempPfx -Force -ErrorAction SilentlyContinue
    }
}
