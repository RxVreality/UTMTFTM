# Runs the real SteamVR with its null headset and a pretend controller, in its own settings and its own driver list, so nothing of
# mine is read or written, and tries the add-on's button hook against it. Waits its turn for the PC first. No headset needed.
# Result: build\rt\result.txt, ending in "finished". after.ps1 closes everything, because the PC's guard takes this SteamVR for me
# playing and cuts this script as soon as the check program ends. That's expected, and the other jobs wait about a minute for it.
# -Gate, or UTMTFTM_HEAVY_GATE, is an optional script that queues heavy jobs on a busy PC. Without one it just runs.
# -Check picks the program: real_hook_check (the button hook, the default), real_upload_check (overlay pictures with a busy graphics
# card), real_lie_check (lying-down mode's turned play space), real_input_check (who gets the trigger while a hand's being placed)
# or real_close_check (Restart twice and Close, on the real program SteamVR starts from dist).
param([string]$Root = (Resolve-Path "$PSScriptRoot\..\..").Path, [string]$Gate = $env:UTMTFTM_HEAVY_GATE, [string]$Check = 'real_hook_check')
$ErrorActionPreference = 'Continue'
$useGate = $Gate -and (Test-Path $Gate)
$rt = "$Root\build\rt"
$out = "$rt\result.txt"
New-Item -ItemType Directory -Force "$rt\config", "$rt\logs", "$rt\localapp", "$rt\testctl\bin\win64", "$rt\testctl\resources\settings" | Out-Null
"waiting for its turn on the PC" | Set-Content $out

$owner = $PID
if ($useGate) { & powershell -NoProfile -ExecutionPolicy Bypass -File $Gate -session "UTMTFTM" -what "real SteamVR $Check" -owner $owner -ram_gb 4 }
if ($useGate -and $LASTEXITCODE -ne 0) { "gave up waiting for the PC`nfinished" | Set-Content $out; exit 4 }

$running = @(Get-Process vrserver, vrcompositor, vrmonitor -ErrorAction SilentlyContinue)
if ($running.Count -gt 0) {
  "SteamVR is already running here. Not touching it.`nfinished" | Set-Content $out
  if ($useGate) { & powershell -NoProfile -ExecutionPolicy Bypass -File $Gate -release -owner $owner }
  exit 3
}

Remove-Item "$rt\localapp\UTMTFTM" -Recurse -Force -ErrorAction SilentlyContinue
Remove-Item "$rt\logs\*" -Force -ErrorAction SilentlyContinue
'{ "alwaysActivate": true, "name": "testctl", "directory": "", "resourceOnly": false, "hmd_presence": [] }' | Set-Content "$rt\testctl\driver.vrdrivermanifest" -Encoding ascii
'{ "driver_testctl": { "enable": true } }' | Set-Content "$rt\testctl\resources\settings\default.vrsettings" -Encoding ascii
Copy-Item "$Root\dist\real_steamvr\driver_testctl.dll" "$rt\testctl\bin\win64\" -Force
@'
{
  "steamvr": { "requireHmd": false, "forcedDriver": "null", "activateMultipleDrivers": true, "enableHomeApp": false, "showAdvancedSettings": true },
  "driver_null": { "enable": true }
}
'@ | Set-Content "$rt\config\steamvr.vrsettings" -Encoding ascii
if ($Check -eq 'real_input_check') {
  # SteamVR's own menu opens by itself here and keeps the game's controls from it. A hand is only placed with the menu shut, so no menu.
  $s = Get-Content "$rt\config\steamvr.vrsettings" -Raw | ConvertFrom-Json
  $s | Add-Member -NotePropertyName dashboard -NotePropertyValue ([pscustomobject]@{ enableDashboard = $false }) -Force
  $s | ConvertTo-Json -Depth 5 | Set-Content "$rt\config\steamvr.vrsettings" -Encoding ascii
}
# Wherever SteamVR is on this PC: since the 2026-11-15 reinstall it's in the Steam library on F:.
$steamvr = @('F:\SteamLibrary\steamapps\common\SteamVR', 'C:\Program Files (x86)\Steam\steamapps\common\SteamVR') | Where-Object { Test-Path "$_\bin\win64\vrserver.exe" } | Select-Object -First 1
$paths = @{ config = @("$rt\config"); external_drivers = @("$Root\dist\driver", "$rt\testctl"); jsonid = 'vrpathreg'; log = @("$rt\logs"); runtime = @($steamvr); version = 1 } | ConvertTo-Json
$paths | Set-Content "$rt\openvrpaths.vrpath" -Encoding ascii

$env:VR_PATHREG_OVERRIDE = "$rt\openvrpaths.vrpath"
$env:VR_CONFIG_PATH = "$rt\config"
$env:VR_LOG_PATH = "$rt\logs"
$env:LOCALAPPDATA = "$rt\localapp"
Set-Location "$Root\dist\real_steamvr"
$started = (Get-Date).AddSeconds(-1).ToString('o')
"start $(Get-Date)" | Set-Content $out
if ($Check -eq 'real_input_check') {
  # Its pretend UTMTFTM is a second program. Started from the check, the PC's guard cuts it as part of the gate's job the moment the
  # test SteamVR comes up (it reads that as me playing, 2026-12-01). Started through Windows, like after.ps1, it isn't in that family.
  # It gets this script's environment (the test SteamVR's paths), waits for the check's shared file, then for the game to connect.
  Remove-Item "$Root\dist\real_steamvr\real_input_check.shm" -Force -ErrorAction SilentlyContinue
  Copy-Item "$Root\dist\real_steamvr\real_input_check.exe" "$Root\dist\real_steamvr\real_input_overlay.exe" -Force
  $envBlock = @(Get-ChildItem env: | ForEach-Object { "$($_.Name)=$($_.Value)" })
  $si = New-CimInstance -ClassName Win32_ProcessStartup -ClientOnly -Property @{ EnvironmentVariables = [string[]]$envBlock; ShowWindow = [uint16]0 }
  $ov = Invoke-CimMethod -ClassName Win32_Process -MethodName Create -Arguments @{
    CommandLine = "`"$Root\dist\real_steamvr\real_input_overlay.exe`" overlay"; CurrentDirectory = "$Root\dist\real_steamvr"; ProcessStartupInformation = $si }
  "pretend UTMTFTM started apart, pid $($ov.ProcessId), code $($ov.ReturnValue)" | Add-Content $out
}
if ($Check -eq 'real_close_check') {
  # SteamVR starts the real UTMTFTM here, as its child. Started from this script, that would be in the gate holder's family, and the
  # guard cuts the family the moment the test SteamVR comes up (see above). Started through Windows, none of it is. It writes its
  # own results file, since this way can't catch what it prints.
  Remove-Item "$rt\check_out.txt" -Force -ErrorAction SilentlyContinue
  $envBlock = @(Get-ChildItem env: | ForEach-Object { "$($_.Name)=$($_.Value)" })
  $si = New-CimInstance -ClassName Win32_ProcessStartup -ClientOnly -Property @{ EnvironmentVariables = [string[]]$envBlock; ShowWindow = [uint16]0 }
  $cc = Invoke-CimMethod -ClassName Win32_Process -MethodName Create -Arguments @{
    CommandLine = "`"$Root\dist\real_steamvr\real_close_check.exe`" `"$rt\check_out.txt`""; CurrentDirectory = "$Root\dist\real_steamvr"; ProcessStartupInformation = $si }
  "the check started apart, pid $($cc.ProcessId), code $($cc.ReturnValue)" | Add-Content $out
  $checkPid = $cc.ProcessId
} else {
  $proc = Start-Process -FilePath "$Root\dist\real_steamvr\$Check.exe" -RedirectStandardOutput "$rt\check_out.txt" -RedirectStandardError "$rt\check_err.txt" -PassThru -WindowStyle Hidden
  $checkPid = $proc.Id
}

# Started apart from this script, so it isn't cut along with it.
$cmd = "powershell -NoProfile -ExecutionPolicy Bypass -WindowStyle Hidden -File `"$PSScriptRoot\after.ps1`" -CheckPid $checkPid -Owner $owner -Rt `"$rt`" -Gate `"$Gate`" -Started `"$started`""
Invoke-CimMethod -ClassName Win32_Process -MethodName Create -Arguments @{ CommandLine = $cmd } | Out-Null

for ($i = 0; $i -lt 300; $i++) {
  if (Select-String -Path $out -Pattern '^finished$' -Quiet) { break }
  Start-Sleep -Seconds 1
}
