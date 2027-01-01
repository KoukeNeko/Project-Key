# Installs build\out (or -Source, an unpacked release) into Program Files
# (where apps in a sandbox can read it), registers the input method, and starts
# the engine server now and at sign-in, then opens the welcome window, which adds
# it as a keyboard (the settings app with --welcome, which closes when it is added).
# -Update: run by the settings window's 更新 button, which it stops; opens it again instead.
# -Zip and -Digest: a downloaded release and its SHA-256 (sha256:<hex>), unpacked only once
# elevated, in a folder under Program Files that only administrators can change.
# -Setup: run by the setup window (ProjectKeySettings --setup), which adds the keyboard itself and
# shows the result: opens no window, and exits 1223 (ERROR_CANCELLED) when the administrator prompt is declined.
param([string]$Source = (Join-Path $PSScriptRoot 'build\out'), [string]$Zip, [string]$Digest, [switch]$Elevated, [switch]$Update, [switch]$Setup)
$ErrorActionPreference = 'Stop'
$Dest = Join-Path $env:ProgramFiles 'Project Key'
# The settings app Windows opens: WinUI 3 from Windows 11, the system's own XAML before it (Common/Win.h SettingsExe).
$SettingsExe = Join-Path $Dest "$(if ([Environment]::OSVersion.Version.Build -ge 22000) { 'Settings' } else { 'Settings10' })\ProjectKeySettings.exe"
if (-not $Zip -and -not (Test-Path "$Source\ProjectKey.dll")) { throw 'run .\build.ps1 first' }

function Quote-Arg([string]$s) {
  '"' + ($s -replace '(\\*)"', '$1$1\"' -replace '(\\+)$', '$1$1') + '"'
}

# Renames an installed file out of the way, to the top folder, where the next install deletes it.
$moved = @{}
function Move-Aside([string]$installed) {
  if (-not (Test-Path -LiteralPath $installed)) { return }
  $aside = Join-Path $Dest "$(Split-Path $installed -Leaf).$([guid]::NewGuid()).old"
  Move-Item -LiteralPath $installed $aside
  $moved[$installed] = $aside
}

if ($Elevated) {
  $logDir = Join-Path $env:ProgramData 'Project Key'
  $log = Join-Path $logDir 'install.log'
  $staging = Join-Path $env:ProgramFiles 'Project Key Update'
  try {
    if ($Zip) {
      # The zip came from the user's %TEMP%, which anything they run can change: it is checked
      # again only once copied where they cannot.
      if (Test-Path $staging) { Remove-Item $staging -Recurse -Force }
      New-Item -ItemType Directory $staging | Out-Null
      Copy-Item -LiteralPath $Zip "$staging\package.zip"
      if ("sha256:$((Get-FileHash "$staging\package.zip" -Algorithm SHA256).Hash.ToLowerInvariant())" -ne $Digest) {
        throw 'the downloaded release does not match its SHA-256'
      }
      Expand-Archive "$staging\package.zip" "$staging\package"
      $Source = "$staging\package"
      if (-not (Test-Path "$Source\ProjectKey.dll")) { throw 'the downloaded release has no ProjectKey.dll' }
    }
    # Apps keep the old DLL loaded and the server and settings keep their files
    # open: stop those and move loaded DLLs aside; they are deleted once unused.
    # The server moves aside first: an open app starts it again the moment it stops,
    # which would lock the files about to be replaced.
    $serverExe = "$Dest\ProjectKeyServer.exe"
    Move-Aside $serverExe
    # Only the installed ones: the setup window runs a ProjectKeySettings from the unpacked release.
    Get-Process ProjectKeyServer, ProjectKeySettings, ProjectKeyOcr -ErrorAction SilentlyContinue | Where-Object Path -like "$Dest\*" | Stop-Process -Force
    Start-Sleep -Milliseconds 300
    New-Item -ItemType Directory -Force $Dest | Out-Null
    # Not the server just moved aside: a failed install needs it back.
    Get-ChildItem $Dest -Filter '*.old' | Where-Object FullName -notin $moved.Values | ForEach-Object { Remove-Item $_.FullName -Force -ErrorAction SilentlyContinue }
    # A running program may hold the DLLs, and the secure engine inside one the models: neither can be
    # overwritten then, but both can be renamed.
    Move-Aside "$Dest\ProjectKey.dll"
    Move-Aside "$Dest\ProjectKeySecure.dll"
    $sourceRoot = (Resolve-Path -LiteralPath $Source).Path.TrimEnd('\')
    foreach ($model in Get-ChildItem -LiteralPath $sourceRoot -Recurse -File | Where-Object Extension -in '.bin', '.txt', '.tsv', '.pklx') {
      Move-Aside (Join-Path $Dest $model.FullName.Substring($sourceRoot.Length + 1))
    }
    # robocopy, not Copy-Item, which flattens subfolders into odd names when they exist.
    # The server goes last (after registration), so an app that starts it finds every model
    # in place and a failed install restores the previous server. A locked file fails the
    # install: robocopy's default is a million retries, 30 seconds apart.
    & robocopy $Source $Dest /E /R:3 /W:1 /XF *.lib *.exp ProjectKeyServer.exe /NJH /NJS /NFL /NDL /NP | Out-Null
    if ($LASTEXITCODE -ge 8) { throw "robocopy failed with exit code $LASTEXITCODE" }
    # The updater runs this copy, which only administrators can change; a release brings its own.
    if (-not (Test-Path "$Source\install.ps1") -and $PSCommandPath -ne "$Dest\install.ps1") { Copy-Item $PSCommandPath "$Dest\install.ps1" -Force }
    # Files an earlier Copy-Item flattened out of Settings\.
    Remove-Item "$Dest\SettingsApp.xbf", "$Dest\SettingsMainWindow.xbf" -ErrorAction SilentlyContinue
    # Retired with 聯想詞; an older release, or a build folder kept from one, may still have it.
    Remove-Item "$Dest\associated-phrases-v2.txt" -ErrorAction SilentlyContinue
    # A GUI program: & would not wait for it, nor set its exit code.
    $register = Start-Process "$env:SystemRoot\System32\regsvr32.exe" -ArgumentList '/s', "`"$Dest\ProjectKey.dll`"" -Wait -PassThru
    if ($register.ExitCode) { throw "regsvr32 failed with exit code $($register.ExitCode)" }
    Copy-Item "$Source\ProjectKeyServer.exe" $serverExe -Force
    # Apps & Features lists it, and removes it with the setup window (uninstall.ps1 deletes the entry).
    $entry = 'HKLM:\Software\Microsoft\Windows\CurrentVersion\Uninstall\ProjectKey'
    New-Item $entry -Force | Out-Null
    @{ DisplayName = 'Project Key'; DisplayVersion = (Get-Item "$Dest\ProjectKey.dll").VersionInfo.ProductVersion; Publisher = 'KoukeNeko'
       DisplayIcon = "$Dest\Settings\ProjectKey.ico"; InstallLocation = $Dest; URLInfoAbout = 'https://github.com/KoukeNeko/Project-Key'
       UninstallString = "`"$SettingsExe`" --uninstall" }.GetEnumerator() | ForEach-Object { Set-ItemProperty $entry $_.Key $_.Value }
    $size = (Get-ChildItem $Dest -Recurse -File | Measure-Object Length -Sum).Sum
    foreach ($flag in @{ NoModify = 1; NoRepair = 1; EstimatedSize = [int]($size / 1KB) }.GetEnumerator()) {
      Set-ItemProperty $entry $flag.Key $flag.Value -Type DWord
    }
  } catch {
    New-Item -ItemType Directory -Force $logDir -ErrorAction SilentlyContinue | Out-Null
    Set-Content -LiteralPath $log "$_" -ErrorAction SilentlyContinue
    # A failed install puts back everything it moved: a mix of old and new files may not work together.
    # The server goes out first and comes back last, so an app cannot start one while models are missing.
    function Remove-Replacement([string]$installed) {
      if (Test-Path $installed) { Move-Item $installed (Join-Path $Dest "$([guid]::NewGuid().ToString('N')).old") }
    }
    try {
      if ($moved.ContainsKey($serverExe)) { Remove-Replacement $serverExe }
    } catch {
      Add-Content -LiteralPath $log "$_" -ErrorAction SilentlyContinue
    }
    foreach ($installed in $moved.Keys | Sort-Object { $_ -eq $serverExe }) {
      try {
        if (-not (Test-Path $moved[$installed])) { throw "no backup left of $installed" }
        Remove-Replacement $installed
        Move-Item $moved[$installed] $installed
      } catch {
        Add-Content -LiteralPath $log "$_" -ErrorAction SilentlyContinue
      }
    }
    exit 1
  } finally {
    if ($Zip -and (Test-Path $staging)) { Remove-Item $staging -Recurse -Force -ErrorAction SilentlyContinue }
  }
  exit 0
}

$pwsh = (Get-Process -Id $PID).Path
$arguments = '-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', (Quote-Arg $PSCommandPath), '-Elevated'
$arguments += if ($Zip) { '-Zip', (Quote-Arg $Zip), '-Digest', (Quote-Arg $Digest) } else { '-Source', (Quote-Arg $Source) }
# Start-Process fails here only when the administrator prompt is declined or not allowed.
try { $admin = Start-Process $pwsh -Verb RunAs -WindowStyle Hidden -Wait -PassThru -ArgumentList $arguments } catch { if ($Setup) { exit 1223 }; throw }
if ($admin.ExitCode) {
  $log = Join-Path $env:ProgramData 'Project Key\install.log'
  throw "installing into $Dest failed: $(Get-Content -LiteralPath $log -ErrorAction SilentlyContinue)"
}

# The server runs as the user, not elevated.
$server = Join-Path $Dest 'ProjectKeyServer.exe'
Set-ItemProperty 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Run' 'ProjectKeyServer' "`"$server`""
Start-Process $server
# In the Start menu, so the settings open even when the keyboard list or its tray icon does not.
$shortcut = (New-Object -ComObject WScript.Shell).CreateShortcut((Join-Path ([Environment]::GetFolderPath('Programs')) 'Project Key.lnk'))
$shortcut.TargetPath = $SettingsExe
$shortcut.Description = 'Settings for the Project Key Zhuyin input method'
$shortcut.Save()
if ($Update) {
  Start-Process $SettingsExe '--whats-new-auto'
  exit 0  # nobody sees the apps still on the old version; they switch when they restart
}
if (-not $Setup) { Start-Process $SettingsExe '--welcome' }
Write-Host "installed $Dest"

# A loaded DLL cannot be replaced: apps keep the version they loaded until they
# restart, and type with the new server meanwhile (Protocol.h keeps versions
# compatible). Builds are deterministic, so the PE header stamp tells versions apart.
Add-Type -Namespace ProjectKeyInstall -Name Native -MemberDefinition @'
[DllImport("kernel32.dll")] public static extern System.IntPtr OpenProcess(uint access, bool inherit, int pid);
[DllImport("kernel32.dll")] public static extern bool ReadProcessMemory(System.IntPtr process, System.IntPtr address, byte[] buffer, System.UIntPtr size, out System.UIntPtr read);
[DllImport("kernel32.dll")] public static extern bool CloseHandle(System.IntPtr handle);
'@
function Get-Stamp([byte[]]$header) { [BitConverter]::ToUInt32($header, [BitConverter]::ToInt32($header, 0x3C) + 8) }
$current = Get-Stamp ([IO.File]::ReadAllBytes("$Dest\ProjectKey.dll"))
$stale = Get-Process | ForEach-Object {
  $process = $_
  $module = try { $process.Modules | Where-Object ModuleName -eq 'ProjectKey.dll' } catch { $null }
  if (-not $module) { return }
  $handle = [ProjectKeyInstall.Native]::OpenProcess(0x0410, $false, $process.Id)
  $header = [byte[]]::new(4096)
  $read = [System.UIntPtr]::Zero
  # [uint32] first: Windows PowerShell 5.1, which the setup window runs this with, cannot cast an int to UIntPtr.
  if ([ProjectKeyInstall.Native]::ReadProcessMemory($handle, $module.BaseAddress, $header, [UIntPtr][uint32]4096, [ref]$read) -and (Get-Stamp $header) -ne $current) {
    $process.ProcessName
  }
  [void][ProjectKeyInstall.Native]::CloseHandle($handle)
} | Sort-Object -Unique
if ($stale) { Write-Host "these apps load the new text service when they restart: $($stale -join ', ')" }
