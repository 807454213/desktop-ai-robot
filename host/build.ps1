# Windows x64. Dependencies and tool binaries stay inside host/.deps.
[CmdletBinding()]
param(
    [ValidateRange(1,32)] [int]$Jobs = 4,
    [switch]$Offline, [switch]$LocalMSVC, [switch]$SkipTests, [switch]$Soak, [switch]$Zip, [switch]$Single,
    [string]$Proxy = ''
)
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
if ($SkipTests -and $Soak) { throw 'Remove -SkipTests when requesting -Soak' }
$previous = @{}
foreach ($key in @('PATH','INCLUDE','LIB','VCToolsRedistDir','VSCMD_ARG_TGT_ARCH','VCToolsInstallDir',
                   'WindowsSdkDir','WindowsSDKVersion','UniversalCRTSdkDir','UCRTVersion')) {
    $previous[$key] = [Environment]::GetEnvironmentVariable($key,'Process')
}
$lock = Import-PowerShellDataFile "$PSScriptRoot\cmake\packages.psd1"
$deps = (New-Item -ItemType Directory -Force "$PSScriptRoot\.deps").FullName
function Invoke-Checked([string]$tool, [string[]]$params) {
    & $tool @params
    if ($LASTEXITCODE) { throw "$tool exited $LASTEXITCODE" }
}
function Get-VerifiedPackage([string]$name) {
    $hash, $url = $lock[$name]
    $path = Join-Path $deps $name
    if ((Test-Path -LiteralPath $path) -and (Get-FileHash -LiteralPath $path).Hash -eq $hash) { return }
    if ($Offline) { throw "Missing or incorrect SHA-256: $name" }
    $options = @('--fail','--location','--silent','--show-error','--retry','2',
                 '--proto','=https','--connect-timeout','20','--max-time','900')
    if ($Proxy) { $options += @('--noproxy', 'localhost', '--proxy', $Proxy) }
    Write-Host "Fetching $name"
    Invoke-Checked curl.exe ($options + @($url, '-o', "$path.part"))
    if ((Get-FileHash -LiteralPath "$path.part").Hash -ne $hash) { throw "SHA-256 mismatch: $name" }
    Move-Item -LiteralPath "$path.part" -Destination $path -Force
}
function Expand-Checked([string]$name, [string]$check, [string[]]$selection = @()) {
    Get-VerifiedPackage $name
    $stamp = "$deps\.$name.sha256"
    if ((Test-Path -LiteralPath "$deps\$check") -and (Test-Path -LiteralPath $stamp) -and
        ((Get-Content -LiteralPath $stamp -Raw).Trim() -eq $lock[$name][0])) { return }
    Push-Location $deps
    try {
        if ($name -in 'cmake.zip','ninja.zip') { Invoke-Checked tar.exe @('-xf',$name) }
        elseif ($name -like '*.vsix' -or $name -in 'sdk.zip','sdkx64.zip') {
            $dest = if ($name -like '*.vsix') { 'vc' } else { $name.Split('.')[0] }
            [void](New-Item -ItemType Directory -Force $dest)
            # MSVC's PDB server may still hold identically versioned tool binaries.
            $mode = if ($name -like '*.Tools.HostX64.*.vsix') { '-kxf' } else { '-xf' }
            Invoke-Checked tar.exe (@($mode,$name,'-C',$dest) + $selection)
        } else { Invoke-Checked cmake.exe (@('-E','tar','xf',$name) + $selection) }
        if (!(Test-Path -LiteralPath $check)) { throw "Missing $check after extraction" }
        Set-Content -LiteralPath $stamp -Encoding ASCII -Value $lock[$name][0]
    } finally { Pop-Location }
}
Push-Location $PSScriptRoot
try {
    Expand-Checked cmake.zip 'cmake-4.2.1-windows-x86_64\bin\cmake.exe'
    Expand-Checked ninja.zip 'ninja.exe'
    $env:PATH = "$deps\cmake-4.2.1-windows-x86_64\bin;$deps;$deps\nasm-2.16.03;$env:PATH"
    if ($LocalMSVC -or !(Get-Command cl.exe -ErrorAction SilentlyContinue) -or
        $env:VSCMD_ARG_TGT_ARCH -ne 'x64') {
        foreach ($name in ($lock.Keys | Where-Object { $_ -like '*.vsix' } | Sort-Object)) {
            Expand-Checked $name 'vc\Contents\VC' @('Contents/VC')
        }
        Expand-Checked sdk.zip 'sdk\c\Include\10.0.26100.0\um\Windows.h' @('c/Include','c/bin/10.0.26100.0/x64')
        Expand-Checked sdkx64.zip 'sdkx64\c\um\x64\kernel32.lib' @('c/um/x64','c/ucrt/x64')
        $tools="$deps\vc\Contents\VC\Tools\MSVC\14.44.35207"
        $sdk="$deps\sdk\c"
        $libs="$deps\sdkx64\c"
        $inc="$sdk\Include\10.0.26100.0"
        $env:PATH="$tools\bin\HostX64\x64;$sdk\bin\10.0.26100.0\x64;$deps\nasm-2.16.03;$env:PATH"
        $env:INCLUDE="$tools\include;$inc\ucrt;$inc\shared;$inc\um;$inc\winrt;$inc\cppwinrt"
        $env:LIB="$tools\lib\x64;$libs\um\x64;$libs\ucrt\x64"
        $env:VCToolsRedistDir="$deps\vc\Contents\VC\Redist\MSVC\14.44.35112\"
        $env:VSCMD_ARG_TGT_ARCH='x64'
        $env:VCToolsInstallDir="$tools\"
        $env:WindowsSdkDir="$sdk\"
        $env:WindowsSDKVersion="10.0.26100.0\"
        $env:UniversalCRTSdkDir="$sdk\"
        $env:UCRTVersion="10.0.26100.0"
    }
    Expand-Checked nasm.zip 'nasm-2.16.03\nasm.exe'
    $sh = 'sherpa-onnx-1.13.0'
    Expand-Checked sherpa.tar.gz "$sh\sherpa-onnx\c-api\c-api.h" @(
        "$sh/CMakeLists.txt", "$sh/LICENSE", "$sh/cmake", "$sh/sherpa-onnx/CMakeLists.txt",
        "$sh/sherpa-onnx/c-api", "$sh/sherpa-onnx/csrc")
    Expand-Checked onnxruntime.zip 'onnxruntime-win-x64-1.23.2\lib\onnxruntime.lib'
    Expand-Checked mbedtls.tar.bz2 'mbedtls-3.6.8\CMakeLists.txt'
    Expand-Checked sqlite.zip 'sqlite-amalgamation-3510300\sqlite3.c'
    Expand-Checked turbo.tar.gz 'libjpeg-turbo-3.1.2\src\turbojpeg.h'
    Expand-Checked kaldi-native-fbank.tar.gz 'kaldi-native-fbank-1.22.3\CMakeLists.txt'
    Expand-Checked kaldi-decoder.tar.gz 'kaldi-decoder-0.3.0\CMakeLists.txt'
    Expand-Checked kaldifst.tar.gz 'kaldifst-1.8.0\CMakeLists.txt'
    Expand-Checked eigen.tar.gz 'eigen-5.0.1\CMakeLists.txt'
    Expand-Checked openfst.tar.gz 'openfst-1.8.5-2026-04-11\CMakeLists.txt'
    Expand-Checked simple-sentencepiece.tar.gz 'simple-sentencepiece-0.7\CMakeLists.txt'
    Expand-Checked json.tar.gz 'json-3.12.0\single_include\nlohmann\json.hpp'
    Expand-Checked kissfft.zip 'kissfft-febd4caeed32e33ad8b2e0bb5ea77542c40f18ec\kiss_fft.c'
    Expand-Checked zipformer.tar.bz2 'sherpa-onnx-streaming-zipformer-zh-14M-2023-02-23\tokens.txt'
    foreach ($name in ($lock.Keys | Where-Object { $_ -match '\.(onnx|license)$' })) { Get-VerifiedPackage $name }
    if (!$SkipTests) { Get-VerifiedPackage 'astronaut.png' }
    $common = @('-G','Ninja','-DCMAKE_BUILD_TYPE=Release','-DCMAKE_POLICY_VERSION_MINIMUM=3.10')
    Invoke-Checked cmake.exe ($common + @('-S','.deps/libjpeg-turbo-3.1.2','-B','.build/jpeg',
        '-DCMAKE_C_FLAGS=/DWIN32 /D_WINDOWS /utf-8',
        '-DENABLE_STATIC=OFF','-DENABLE_SHARED=ON','-DWITH_TURBOJPEG=ON','-DWITH_TOOLS=OFF',
        '-DWITH_TESTS=OFF','-DWITH_CRT_DLL=ON','-DREQUIRE_SIMD=ON'))
    Invoke-Checked cmake.exe @('--build','.build/jpeg','--target','turbojpeg','--parallel',$Jobs)
    Invoke-Checked cmake.exe ($common + @('-S','.','-B','.build/host',"-DROBOT_TESTS=$(!$SkipTests)","-DROBOT_SOAK=$([bool]$Soak)"))
    Invoke-Checked cmake.exe @('--build','.build/host','--parallel',$Jobs)
    Invoke-Checked cmake.exe @('--install','.build/host','--prefix',"$PSScriptRoot\RobotHost")
    Invoke-Checked cmake.exe @('--install','.build/host','--component','Unspecified','--prefix',"$PSScriptRoot\RobotHost-Cloud")
    if (!$SkipTests) { Invoke-Checked ctest.exe @('--test-dir','.build/host','--output-on-failure') }
    & "$PSScriptRoot\cmake\audit.ps1" -Directory "$PSScriptRoot\RobotHost"
    & "$PSScriptRoot\cmake\audit.ps1" -Directory "$PSScriptRoot\RobotHost-Cloud" -CloudOnly
    if ((Get-FileHash "$PSScriptRoot\RobotHost-Cloud\RobotHost.exe").Hash -ne (Get-FileHash "$PSScriptRoot\RobotHost\RobotHost.exe").Hash) {throw 'Portable binaries differ'}
    if ($Single) {
        Invoke-Checked cmake.exe ($common + @('-S','.','-B','.build/single','-DROBOT_SINGLE=ON','-DROBOT_TESTS=OFF'))
        Invoke-Checked cmake.exe @('--build','.build/single','--target','RobotHost','--parallel',$Jobs)
        $standalone = "$PSScriptRoot\.build\single\bin"
        $app = "$standalone\RobotHost.exe"
        if ((Get-ChildItem -LiteralPath $standalone -Force | Measure-Object).Count -ne 1 -or
            (Get-Item -LiteralPath $app).Length -gt 64MB) { throw 'Unexpected standalone package' }
        if (!$SkipTests) {
            $tag = (Get-Content -Raw -LiteralPath '.build\single\runtime-tag.txt').Trim()
            if ($tag -notmatch '^[0-9a-f]{20}$') {throw 'Invalid runtime tag'}
            Push-Location '.build\single'
            try {
                Invoke-Checked "$PSScriptRoot\.build\host\bin\SettingsUI.exe" @($app,'--single')
                Invoke-Checked "$PSScriptRoot\.build\host\bin\SpeechSim.exe" @($standalone,$deps,'--single',$tag)
            } finally { Pop-Location }
        }
        Copy-Item -LiteralPath $app -Destination "$PSScriptRoot\RobotHost.exe" -Force
        Write-Host ('RobotHost.exe SHA256 ' + (Get-FileHash -LiteralPath 'RobotHost.exe').Hash)
    }
    if ($Zip) {
        # Allow only this build's CMake install manifest. Never zip a user's
        # working folder, profile, API credentials, test files or recordings.
        $root = [IO.Path]::GetFullPath("$PSScriptRoot\RobotHost-Cloud\")
        $items = @(foreach ($entry in (Get-Content -LiteralPath '.build\host\install_manifest_Unspecified.txt' -Encoding UTF8)) {
            $full = [IO.Path]::GetFullPath($entry)
            if (!$full.StartsWith($root,[StringComparison]::OrdinalIgnoreCase)) {throw 'Invalid package prefix'}
            $rel = $full.Substring($root.Length).Replace('\','/')
            if ($rel -notmatch '^(RobotHost\.exe|[a-z0-9_.-]+\.dll|models/face_[a-z0-9_.-]+\.onnx|licenses/[^:]+)$') {throw "Unexpected archive input: $rel"}
            'RobotHost-Cloud/'+$rel
        })
        if ($items.Count -lt 10 -or $items -notcontains 'RobotHost-Cloud/RobotHost.exe') {throw 'Incomplete manifest'}
        Invoke-Checked cmake.exe (@('-E','tar','cf','RobotHost-Cloud.zip','--format=zip') + $items)
        Write-Host ('RobotHost-Cloud.zip SHA256 ' + (Get-FileHash -LiteralPath 'RobotHost-Cloud.zip').Hash)
    }
} finally {
    foreach ($key in $previous.Keys) { [Environment]::SetEnvironmentVariable($key,$previous[$key],'Process') }
    Pop-Location
}
