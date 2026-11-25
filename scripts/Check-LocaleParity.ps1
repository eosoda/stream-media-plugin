[CmdletBinding()]
param(
    [string] $LocaleDir = ''
)

$ErrorActionPreference = 'Stop'

if ([string]::IsNullOrWhiteSpace($LocaleDir)) {
    $LocaleDir = Join-Path (Resolve-Path (Join-Path $PSScriptRoot '..')) 'data\locale'
}

function Read-IniKeys {
    param([string] $FilePath)
    $keys = [System.Collections.Generic.HashSet[string]]::new([System.StringComparer]::Ordinal)
    $duplicates = [System.Collections.Generic.List[string]]::new()
    $lineNo = 0
    foreach ($line in Get-Content -LiteralPath $FilePath -Encoding UTF8) {
        $lineNo++
        $trimmed = $line.Trim()
        if ([string]::IsNullOrEmpty($trimmed) -or $trimmed.StartsWith('#') -or $trimmed.StartsWith(';')) {
            continue
        }
        $eq = $trimmed.IndexOf('=')
        if ($eq -le 0) { continue }
        $key = $trimmed.Substring(0, $eq).Trim()
        if (-not $keys.Add($key)) {
            $duplicates.Add("${key} (line ${lineNo})")
        }
    }
    return [pscustomobject]@{
        Keys = $keys
        Duplicates = $duplicates
    }
}

$ptPath = Join-Path $LocaleDir 'pt-BR.ini'
$enPath = Join-Path $LocaleDir 'en-US.ini'
if (-not (Test-Path -LiteralPath $ptPath) -or -not (Test-Path -LiteralPath $enPath)) {
    throw "Locale files not found under '$LocaleDir'."
}

$pt = Read-IniKeys -FilePath $ptPath
$en = Read-IniKeys -FilePath $enPath

$errors = [System.Collections.Generic.List[string]]::new()

if ($pt.Duplicates.Count -gt 0) {
    $errors.Add("Duplicate keys in pt-BR.ini: $($pt.Duplicates -join ', ')")
}
if ($en.Duplicates.Count -gt 0) {
    $errors.Add("Duplicate keys in en-US.ini: $($en.Duplicates -join ', ')")
}

$missingInEn = $pt.Keys | Where-Object { -not $en.Keys.Contains($_) } | Sort-Object
$missingInPt = $en.Keys | Where-Object { -not $pt.Keys.Contains($_) } | Sort-Object

if ($missingInEn) {
    $errors.Add("Keys present in pt-BR.ini but missing in en-US.ini: $($missingInEn -join ', ')")
}
if ($missingInPt) {
    $errors.Add("Keys present in en-US.ini but missing in pt-BR.ini: $($missingInPt -join ', ')")
}

if ($errors.Count -gt 0) {
    foreach ($e in $errors) { Write-Error $e }
    exit 1
}

Write-Host "[OK] Locale parity verified: $($pt.Keys.Count) unique keys in pt-BR.ini and en-US.ini, 0 duplicates."
