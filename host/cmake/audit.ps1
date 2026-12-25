param([Parameter(Mandatory)][string]$Directory,[switch]$CloudOnly)
$ErrorActionPreference='Stop'
$files=Get-ChildItem -LiteralPath $Directory -File -Recurse
$images=@($files | Where-Object { $_.Extension -in '.dll','.exe' })
$ort=@($images | Where-Object { $_.Name -like 'onnxruntime*.dll' })
if ($ort.Count -ne 1 -or $ort[0].Name -ne 'onnxruntime.dll') {throw 'Expected one CPU ORT binary'}
if (@($images | Where-Object Extension -eq '.exe').Count -ne 1) {throw 'Unexpected executable in portable package'}
$modelCount = if ($CloudOnly) { 2 } else { 5 }
if (@($files | Where-Object Extension -eq '.onnx').Count -ne $modelCount) {throw 'Unexpected model set'}
$offline = @($images | Where-Object Name -eq 'sherpa-onnx-c-api.dll').Count
if ($CloudOnly -and ($offline -or ($files.FullName -match 'zipformer'))) {throw 'Offline ASR in cloud package'}
if (!$CloudOnly -and $offline -ne 1) {throw 'Missing offline ASR'}
if ($CloudOnly -and ($files | Measure-Object -Property Length -Sum).Sum -gt 64MB) {throw 'Light package exceeds 64 MiB'}
foreach ($file in $images) {
    if ($file.Name -match 'python|opencv|electron|cuda|directml|onnxruntime_providers') {throw "Unexpected $($file.Name)"}
    $headers = & dumpbin.exe /nologo /headers $file.FullName
    if ($LASTEXITCODE -ne 0 -or !($headers -match '8664 machine')) {throw "Not x64: $($file.Name)"}
    $output = & dumpbin.exe /nologo /dependents $file.FullName
    if ($LASTEXITCODE -ne 0) {throw "dumpbin failed for $($file.Name)"}
    $imports = @($output | Where-Object { $_ -match '^\s+[^ ]+\.dll\s*$' } | ForEach-Object { $_.Trim() })
    if (!$imports.Count) {throw "No imports for $($file.Name)"}
    if ($file.Name -in 'RobotHost.exe','sherpa-onnx-c-api.dll' -and
        @($imports | Where-Object { $_ -eq 'onnxruntime.dll' }).Count -ne 1) {throw "Invalid ORT binding in $($file.Name)"}
    if ($file.Name -eq 'RobotHost.exe' -and 'sherpa-onnx-c-api.dll' -in $imports) {throw 'Offline ASR must be loaded on demand'}
    foreach ($i in $imports) {
        if ($i -match 'python|opencv|electron|cuda|directml|onnxruntime_providers|VCRUNTIME\d+d\.|MSVCP\d+d\.') {
            throw "Unexpected dependency $i"
        }
        if ($i -match '^(api|ext)-ms-' -or (Test-Path -LiteralPath (Join-Path $Directory $i))) { continue }
        if ($i -match '^(vcruntime|msvcp|concrt|onnxruntime|turbojpeg|sherpa-)' -or
            !(Test-Path -LiteralPath "$env:SystemRoot\System32\$i")) {throw "Missing app-local import: $i"}
    }
    Write-Host ($file.Name + ' -> ' + (($imports | Where-Object { $_ -notmatch '^(api|ext)-ms-' }) -join ', '))
}
$bytes=($files|Measure-Object -Property Length -Sum).Sum
if ($bytes -gt 170MB) {throw 'Portable package exceeds 170 MiB'}
Write-Host ('x64 release, single CPU ORT, package {0:N2} MiB' -f ($bytes/1MB))
