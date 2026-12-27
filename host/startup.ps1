# Explicit opt-in only. This helper is never run by the application.
[CmdletBinding(SupportsShouldProcess)]
param([ValidateSet('Status','Enable','Disable','SelfTest')][string]$Action='Status')
$ErrorActionPreference='Stop'
$exe=(Resolve-Path -LiteralPath (Join-Path $PSScriptRoot 'RobotHost.exe')).Path
$folder=[Environment]::GetFolderPath('Startup')
if($Action -eq 'SelfTest'){$folder=Join-Path $PSScriptRoot '.build'}
if(!$folder -or !(Test-Path -LiteralPath $folder -PathType Container)){throw 'Startup folder unavailable'}
$name=if($Action -eq 'SelfTest'){"RobotHost-startup-test-$([Guid]::NewGuid()).lnk"}else{'RobotHost-Tray.lnk'}
$file=Join-Path $folder $name
$shell=New-Object -ComObject WScript.Shell
function Test-RobotShortcut {
    if(!(Test-Path -LiteralPath $file)){return $false}
    $lnk=$shell.CreateShortcut($file)
    if($lnk.TargetPath -ne $exe -or $lnk.Arguments -ne '--tray'){throw 'The existing shortcut belongs to a different application or location'}
    return $true
}
$present=Test-RobotShortcut
if($Action -eq 'Status'){Write-Output "RobotHost startup enabled = $present";return}
if($Action -eq 'Disable'){
    if($present -and $PSCmdlet.ShouldProcess($file,'Remove RobotHost startup shortcut')){Remove-Item -LiteralPath $file}
    return
}
if(!$present -and $PSCmdlet.ShouldProcess($file,'Create RobotHost shortcut')){
    try{
        $lnk=$shell.CreateShortcut($file)
        $lnk.TargetPath=$exe
        $lnk.Arguments='--tray'
        $lnk.WorkingDirectory=$PSScriptRoot
        $lnk.Save()
        if(!(Test-RobotShortcut)){throw 'Shortcut verification failed'}
        Write-Output "Verified $file"
    }finally{
        if($Action -eq 'SelfTest' -and (Test-Path -LiteralPath $file)){Remove-Item -LiteralPath $file}
    }
}
