# .\build.ps1 -Bootstrap -Test   (first build on a fresh Windows host)
# .\build.ps1 -Test              (cached toolchain; includes real RobotHost loopback)
[CmdletBinding()]
param(
    [switch]$Bootstrap,
    [switch]$Test,
    [switch]$TestOnly,
    [switch]$Menuconfig,
    [switch]$Qemu,
    [switch]$CameraCheck,
    [switch]$FirstBoard,
    [ValidateSet("first","screen","camera","daily")][string]$Stage,
    [string]$Measurements,
    [string]$BootstrapPython = "python.exe"
)

$ErrorActionPreference = 'Stop'
if ($FirstBoard -and $TestOnly) { throw 'FirstBoard needs an IDF build. Use -Test instead of -TestOnly.' }
if ($Stage -and ($FirstBoard -or $Menuconfig -or $Qemu -or $Test -or $TestOnly -or $CameraCheck)) {
    throw 'Build one measured stage at a time, separately from the first-board checks.'
}
if ($Measurements) {
    if (!$Stage) { throw 'Specify -Stage with -Measurements.' }
    $Measurements=(Resolve-Path -LiteralPath $Measurements).Path
}
function Invoke-DeviceTool([string]$Program, [string[]]$Arguments) {
    & $Program @Arguments
    if ($LASTEXITCODE -ne 0) { throw "$Program exited with $LASTEXITCODE" }
}
function Set-DesktopCompiler {
    $deps=(Resolve-Path -LiteralPath '..\host\.deps').Path
    $env:Path="$deps\cmake-4.2.1-windows-x86_64\bin;$deps;$env:Path"
    $tools="$deps\vc\Contents\VC\Tools\MSVC\14.44.35207"
    if (!(Test-Path -LiteralPath "$tools\bin\HostX64\x64\cl.exe")) {
        if (!(Get-Command cl.exe -ErrorAction SilentlyContinue)) { throw 'Use the M1 build tools or open a VS x64 developer shell.' }
        return
    }
    $sdk="$deps\sdk\c"
    $libs="$deps\sdkx64\c"
    $inc="$sdk\Include\10.0.26100.0"
    $env:Path="$tools\bin\HostX64\x64;$sdk\bin\10.0.26100.0\x64;$env:Path"
    $env:INCLUDE="$tools\include;$inc\ucrt;$inc\shared;$inc\um;$inc\winrt;$inc\cppwinrt"
    $env:LIB="$tools\lib\x64;$libs\um\x64;$libs\ucrt\x64"
    $env:VSCMD_ARG_TGT_ARCH='x64'
    $env:VCToolsInstallDir="$tools\"
    $env:WindowsSdkDir="$sdk\"
    $env:WindowsSDKVersion='10.0.26100.0\'
}
Push-Location -LiteralPath $PSScriptRoot
$previous=@{}
$keys=@('Path','INCLUDE','LIB','VSCMD_ARG_TGT_ARCH','VCToolsInstallDir','WindowsSdkDir','WindowsSDKVersion',
        'IDF_PATH','IDF_TOOLS_PATH','IDF_PYTHON_ENV_PATH','IDF_TARGET','ESP_IDF_VERSION','PYTHONUTF8','ESP_ROM_ELF_DIR')
foreach($key in $keys) { $previous[$key]=[Environment]::GetEnvironmentVariable($key,'Process') }
try {
    $env:PYTHONUTF8='1'
    if ($Bootstrap) { Invoke-DeviceTool $BootstrapPython @('tools/bootstrap.py') }
    if (!$TestOnly) {
        $py='python.exe'
        if (Test-Path -LiteralPath '.tools\venv\Scripts\python.exe') {
            $env:IDF_TOOLS_PATH=(Resolve-Path -LiteralPath '.tools').Path
            $env:IDF_PATH="$env:IDF_TOOLS_PATH\esp-idf-v5.5.7"
            $env:IDF_PYTHON_ENV_PATH="$env:IDF_TOOLS_PATH\venv"
            $env:ESP_IDF_VERSION='5.5'
            $tools="$env:IDF_TOOLS_PATH\tools"
            $env:ESP_ROM_ELF_DIR="$tools\esp-rom-elfs\20260528"
            $env:Path="$env:IDF_PYTHON_ENV_PATH\Scripts;$env:IDF_PATH\tools;$tools\xtensa-esp-elf\esp-14.4.0_20261030\xtensa-esp-elf\bin;$tools\esp32ulp-elf\2.38_20240113\esp32ulp-elf\bin;$tools\cmake\3.30.2\bin;$tools\ninja\1.12.1;$env:Path"
            $py="$env:IDF_PYTHON_ENV_PATH\Scripts\python.exe"
        }
        if (!$env:IDF_PATH) { throw 'Run .\build.ps1 -Bootstrap, or export ESP-IDF 5.5.x first.' }
        $env:IDF_TARGET='esp32s3'
        $idf="$env:IDF_PATH\tools\idf.py"
        if ($Stage) {
            $stageArgs=@('tools/profiles.py',$Stage,'--idf',$idf)
            if ($Measurements) { $stageArgs+=@('--record',$Measurements) }
            Invoke-DeviceTool $py $stageArgs
            return
        }
        if (!(Test-Path -LiteralPath 'build/config/sdkconfig.json') -or
            (Get-Item -LiteralPath 'main/Kconfig.projbuild').LastWriteTimeUtc -gt (Get-Item -LiteralPath 'build/config/sdkconfig.json').LastWriteTimeUtc) {
            Invoke-DeviceTool $py @($idf,'-B','build','reconfigure')
        }
        if ($Menuconfig) { Invoke-DeviceTool $py @($idf,'-B','build','menuconfig') }
        Invoke-DeviceTool $py @($idf,'-B','build','build')
        Invoke-DeviceTool $py @('tools/check_image.py','build')
        if ($FirstBoard) {
            Invoke-DeviceTool $py @('tests/first_board.py','build')
            Invoke-DeviceTool $py @('tools/profiles.py','first','--verify','build')
            $symbols=& xtensa-esp-elf-nm.exe 'build/RobotDevice.elf'
            if ($LASTEXITCODE -ne 0) { throw 'First-board ELF inspection failed' }
            if ($symbols -match '\s[Tt]\s(esp_camera_init|cam_take)$') {
                throw 'Camera driver linked in first-board image'
            }
            Write-Host 'First-board ELF has no camera capture driver.'
        }
        if ($CameraCheck) {
            # In a separate build tree only. No device or release settings are touched.
            $camArgs=@($idf,'-B','build-camera','-D',"SDKCONFIG=$PSScriptRoot\build-camera\sdkconfig",
                       '-D','SDKCONFIG_DEFAULTS=sdkconfig.defaults;tests/camera.defaults','build')
            $camConfig='build-camera/config/sdkconfig.json'
            if (!(Test-Path -LiteralPath $camConfig) -or
                (Get-Item -LiteralPath 'main/Kconfig.projbuild').LastWriteTimeUtc -gt (Get-Item -LiteralPath $camConfig).LastWriteTimeUtc -or
                (Get-Item -LiteralPath 'tests/camera.defaults').LastWriteTimeUtc -gt (Get-Item -LiteralPath $camConfig).LastWriteTimeUtc) {
                Invoke-DeviceTool $py ($camArgs[0..($camArgs.Count-2)] + @('reconfigure'))
            }
            Invoke-DeviceTool $py $camArgs
            Invoke-DeviceTool $py @('tools/check_image.py','build-camera')
            $symbols=& xtensa-esp-elf-nm.exe 'build-camera/RobotDevice.elf'
            if ($LASTEXITCODE -ne 0) { throw 'Camera ELF inspection failed' }
            foreach ($symbol in @('esp_camera_init','cam_take','i2c_new_master_bus')) {
                if (!($symbols -match " T $symbol$")) { throw "Missing linked driver: $symbol" }
            }
            Write-Host 'Camera variant linked OK (compile check only).'
        }
        if ($Qemu) {
            if ($Bootstrap) {
                Invoke-DeviceTool $py @("$env:IDF_PATH\tools\idf_tools.py",'install','qemu-xtensa','xtensa-esp-elf-gdb')
            }
            Invoke-DeviceTool $py @('tests/qemu_boot.py','build')
        }
    }
    if ($Test -or $TestOnly) {
        Set-DesktopCompiler
        Invoke-DeviceTool cmake.exe @('-S','tests','-B','build-native','-G','Ninja','-DCMAKE_BUILD_TYPE=Release')
        Invoke-DeviceTool cmake.exe @('--build','build-native','-j','6')
        Invoke-DeviceTool ctest.exe @('--test-dir','build-native','--output-on-failure')
        if ($Qemu -and !$TestOnly) {
            Invoke-DeviceTool $py @('tests/qemu_pwm.py')
        }
    }
} finally {
    foreach ($key in $keys) { [Environment]::SetEnvironmentVariable($key,$previous[$key],'Process') }
    Pop-Location
}
