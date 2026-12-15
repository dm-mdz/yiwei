# SPDX-License-Identifier: Apache-2.0
# Yiwei (一苇输入法) transactional Windows installer / uninstaller script.
# Handles atomic staging, SHA-256 verification, crash recovery, locked TSF DLL
# in-volume rename-swap + reboot cleanup, AppContainer RX ACLs, TSF regsvr32
# registration with CLSID readback, and full rollback on error.
# NOTE: Never touches certificate stores or user data (%LOCALAPPDATA%\Yiwei).

[CmdletBinding()]
param(
    [Parameter(Mandatory)][ValidateSet('Install','Uninstall')][string]$Mode,
    [Parameter(Mandatory)][string]$InstallDir,
    [string]$Payload = '',
    [ValidateSet('0','1')][string]$DesktopShortcut = '0',
    [string]$ExpectedVersion = ''
)

$ErrorActionPreference = 'Stop'
$script:code = 21
$script:txn = $null
$utf8 = New-Object System.Text.UTF8Encoding($false)

$appId = 'org.yiwei.ime'
$appKey = "SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\$appId"
$legacyAppKey = 'SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\Yiwei'
$runKey = 'Software\Microsoft\Windows\CurrentVersion\Run'
$runValueName = 'YiweiTray'

# Verified against shell/win/yw_tsf_guid.h (YW_TSF_CLSID_STR / YW_GUID_PROFILE_ZH_CN)
$tsfClsid = '{8E5B2D41-7C93-4A6F-9B18-2D4E6F8A1C35}'
$tsfClsidKey = "SOFTWARE\Classes\CLSID\$tsfClsid"
$tsfInprocKey = "$tsfClsidKey\InprocServer32"
$tsfTipKey = "SOFTWARE\Microsoft\CTF\TIP\$tsfClsid"

$appExe = 'yiwei_tray.exe'
$tsfDll = 'yiwei_tsf.dll'
$uninstaller = 'Uninstall Yiwei.exe'
$ownFile = '.yiwei-install.json'
$displayName = '一苇输入法'
$publisher = 'Yiwei Contributors'

$regLm = [Microsoft.Win32.RegistryKey]::OpenBaseKey('LocalMachine', 'Registry64')
$regCu = [Microsoft.Win32.RegistryKey]::OpenBaseKey('CurrentUser', 'Registry64')

$localAppData = [Environment]::GetFolderPath('LocalApplicationData')
$userDataDir = if ($localAppData) { Join-Path $localAppData 'Yiwei' } else { '' }
$programData = [Environment]::GetFolderPath('CommonApplicationData')
$work = Join-Path $programData 'YiweiInstaller'
$journal = Join-Path $work 'transaction.json'

# Avoid inherited CWD inside NSIS $PLUGINSDIR where native 32-bit System.dll
# breaks Add-Type / csc.exe metadata loading (CS0009).
if ($env:SystemRoot -and (Test-Path -LiteralPath $env:SystemRoot)) {
    [Environment]::CurrentDirectory = $env:SystemRoot
    Set-Location -LiteralPath $env:SystemRoot
}

if (-not ([System.Management.Automation.PSTypeName]'YiweiNativeFs').Type) {
    Add-Type -TypeDefinition @"
using System;
using System.Runtime.InteropServices;
public static class YiweiNativeFs {
    public const uint MOVEFILE_DELAY_UNTIL_REBOOT = 0x00000004;
    [DllImport("kernel32.dll", SetLastError = true, CharSet = CharSet.Unicode)]
    [return: MarshalAs(UnmanagedType.Bool)]
    public static extern bool MoveFileExW(string lpExistingFileName, string lpNewFileName, uint dwFlags);
}
"@
}

function ScheduleDeleteOnReboot([string]$filePath) {
    if (!$filePath) { return }
    $ok = [YiweiNativeFs]::MoveFileExW($filePath, $null, [YiweiNativeFs]::MOVEFILE_DELAY_UNTIL_REBOOT)
    if (!$ok) {
        $err = [Runtime.InteropServices.Marshal]::GetLastWin32Error()
        Write-Host "Warning: MoveFileExW delayed delete returned Win32 error $err for $filePath"
    }
}

function GetSystemTool([string]$exeName) {
    if ([Environment]::Is64BitOperatingSystem -and -not [Environment]::Is64BitProcess) {
        return Join-Path $env:WINDIR "Sysnative\$exeName"
    }
    return Join-Path $env:WINDIR "System32\$exeName"
}

function RunExternal([string]$fileName, [string]$arguments, [int]$timeoutMs) {
    $psi = New-Object System.Diagnostics.ProcessStartInfo
    $psi.FileName = $fileName
    $psi.Arguments = $arguments
    $psi.UseShellExecute = $false
    $psi.CreateNoWindow = $true
    $psi.RedirectStandardOutput = $true
    $psi.RedirectStandardError = $true
    $proc = [Diagnostics.Process]::Start($psi)
    try {
        $stdoutTask = $proc.StandardOutput.ReadToEndAsync()
        $stderrTask = $proc.StandardError.ReadToEndAsync()
        if (!$proc.WaitForExit($timeoutMs)) {
            try { $proc.Kill() } catch {}
            [void]$proc.WaitForExit(3000)
            throw "External command timed out: $fileName"
        }
        [void]$stdoutTask.Wait(2000)
        [void]$stderrTask.Wait(2000)
        return $proc.ExitCode
    } finally {
        $proc.Dispose()
    }
}

function Below([string]$child, [string]$parent) {
    if (!$child -or !$parent) { return $false }
    return $child.StartsWith($parent.TrimEnd('\') + '\', [StringComparison]::OrdinalIgnoreCase)
}

function PathEquals([string]$a, [string]$b) {
    if (!$a -or !$b) { return $false }
    return [string]::Equals($a.TrimEnd('\'), $b.TrimEnd('\'), [StringComparison]::OrdinalIgnoreCase)
}

function CheckedPath([string]$value) {
    if (!$value -or $value -notmatch '^[A-Za-z]:\\' -or $value.Substring(2).Contains(':')) {
        throw 'Expected an absolute local path'
    }
    $path = [IO.Path]::GetFullPath($value).TrimEnd('\')
    $drive = [IO.Path]::GetPathRoot($value)
    if ($path -eq $drive.TrimEnd('\')) { throw 'Drive root is forbidden' }
    $cursor = $drive
    foreach ($part in $path.Substring($drive.Length).Split('\')) {
        if (!$part -or $part -match '[. ]$|^(?i:con|prn|aux|nul|com[1-9]|lpt[1-9])(?:\.|$)') {
            throw 'Invalid Windows path component'
        }
        $cursor = Join-Path $cursor $part
        $entry = Get-Item -LiteralPath $cursor -Force -ErrorAction SilentlyContinue
        if ($entry -and ($entry.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
            throw 'Reparse points are forbidden'
        }
        if ($entry -and $cursor -ne $path -and !$entry.PSIsContainer) {
            throw 'Expected a directory ancestor'
        }
    }
    return $path
}

function Under([string]$root, [string]$relative) {
    $path = CheckedPath (Join-Path $root $relative)
    if (!(Below $path $root)) { throw 'Path escapes its root' }
    return $path
}

function CheckInstallRoot([string]$root) {
    # Directories that must never overlap with $root (neither equal, parent, nor child)
    $noOverlap = @(
        $env:WINDIR,
        [Environment]::GetFolderPath('ApplicationData'),
        $userDataDir,
        $work
    )
    foreach ($item in $noOverlap) {
        if (!$item) { continue }
        $norm = [IO.Path]::GetFullPath($item).TrimEnd('\')
        if ((PathEquals $root $norm) -or (Below $root $norm) -or (Below $norm $root)) {
            throw 'Install root overlaps protected user or system data'
        }
    }

    # Container directories that $root may be placed INSIDE (e.g. C:\Program Files\Yiwei),
    # but $root must never equal them or be an ancestor of them.
    $protectedContainers = @(
        $env:ProgramFiles,
        ${env:ProgramFiles(x86)},
        $programData,
        $localAppData,
        $env:USERPROFILE
    )
    foreach ($item in $protectedContainers) {
        if (!$item) { continue }
        $norm = [IO.Path]::GetFullPath($item).TrimEnd('\')
        if ((PathEquals $root $norm) -or (Below $norm $root)) {
            throw 'Install root cannot equal or enclose a protected system container'
        }
    }
}

function Parent([string]$file) {
    [void][IO.Directory]::CreateDirectory((CheckedPath ([IO.Path]::GetDirectoryName($file))))
}

function JsonWrite([string]$file, $value) {
    $temp = CheckedPath "$file.new"
    [IO.File]::WriteAllText($temp, (ConvertTo-Json -InputObject $value -Depth 12 -Compress), $utf8)
    if ([IO.File]::Exists($file)) { [IO.File]::Replace($temp, $file, [NullString]::Value) }
    else { [IO.File]::Move($temp, $file) }
}

function Save {
    if ($script:txn) { JsonWrite $journal $script:txn }
}

function RegState($base, [string]$key, [string]$name) {
    $row = @{ keyExists = $false; exists = $false; kind = ''; value = $null }
    $entry = $base.OpenSubKey($key, $false)
    if (!$entry) { return $row }
    try {
        $row.keyExists = $true
        if ($entry.GetValueNames() -contains $name) {
            $row.exists = $true
            $row.kind = $entry.GetValueKind($name).ToString()
            $row.value = $entry.GetValue($name, $null, 'DoNotExpandEnvironmentNames')
        }
        return $row
    } finally { $entry.Dispose() }
}

function EqualValue($a, $b) {
    if ([bool]$a.exists -ne [bool]$b.exists) { return $false }
    if (!$a.exists) { return $true }
    if ($a.kind -ne $b.kind) { return $false }
    if ($a.kind -eq 'DWord' -or $a.kind -eq 'QWord') {
        return ([int64]$a.value -eq [int64]$b.value)
    }
    return ([string]$a.value -ceq [string]$b.value)
}

function RegApply($base, [string]$key, [string]$name, $value) {
    if ($value.exists) {
        $entry = $base.CreateSubKey($key)
        try {
            $valToSet = if ($value.kind -eq 'DWord') { [int]$value.value }
                        elseif ($value.kind -eq 'QWord') { [int64]$value.value }
                        else { $value.value }
            $entry.SetValue($name, $valToSet, [Microsoft.Win32.RegistryValueKind]$value.kind)
        } finally { $entry.Dispose() }
        return
    }
    $entry = $base.OpenSubKey($key, $true)
    if (!$entry) { return }
    try {
        $entry.DeleteValue($name, $false)
        $empty = ($entry.ValueCount -eq 0 -and $entry.SubKeyCount -eq 0)
    } finally { $entry.Dispose() }
    if ($empty -and !$value.keyExists) { $base.DeleteSubKey($key, $false) }
}

function RegChange([string]$hive, [string]$key, [string]$name, $before, $after) {
    $script:code = 24
    $base = if ($hive -eq 'HKCU') { $regCu } else { $regLm }
    if (!(EqualValue (RegState $base $key $name) $before)) {
        throw 'Registry changed since preflight'
    }
    $script:txn.registry += @{ hive = $hive; key = $key; name = $name; before = $before; after = $after }
    Save
    RegApply $base $key $name $after
    if (!(EqualValue (RegState $base $key $name) $after)) {
        throw 'Registry readback mismatch'
    }
}

function HashFile([string]$file) {
    if (![IO.File]::Exists($file)) { return '' }
    $sha = [System.Security.Cryptography.SHA256]::Create()
    $stream = [IO.File]::OpenRead($file)
    try {
        return ([BitConverter]::ToString($sha.ComputeHash($stream))).Replace('-', '').ToUpperInvariant()
    } finally {
        $stream.Dispose()
        $sha.Dispose()
    }
}

function FileChange([string]$dest, [string]$source, [bool]$allowDelayDelete = $false) {
    [void](CheckedPath $dest)
    if ([IO.Directory]::Exists($dest)) { throw 'File target is a directory' }
    $before = HashFile $dest
    $after = if ($source) { HashFile (CheckedPath $source) } else { '' }
    if ($source -and !$after) { throw 'Transaction source is missing' }
    if ($before -eq $after) { return }

    $backupName = 'backup-' + @($script:txn.files).Count
    if ($before) { [IO.File]::Copy($dest, (Under $work $backupName), $true) }
    $script:txn.files += @{ path = $dest; backup = $backupName; before = $before; after = $after }
    Save

    if (!$source) {
        try {
            [IO.File]::Delete($dest)
        } catch [IO.IOException],[UnauthorizedAccessException] {
            if (!$allowDelayDelete) { throw }
            # Locked binary during uninstall (e.g. yiwei_tsf.dll mapped by host app):
            # rename in-volume and schedule deletion on next reboot at commit.
            $retired = CheckedPath "$dest.old.$($script:txn.id)"
            [IO.File]::Move($dest, $retired)
            $script:txn.delayedDeletes += $retired
            Save
        }
        return
    }

    Parent $dest
    $temp = CheckedPath "$dest.yiwei-$($script:txn.id).tmp"
    [IO.File]::Copy($source, $temp, $true)
    if ((HashFile $temp) -ne $after) { throw 'Staged file digest changed' }
    if ($before) { [IO.File]::Replace($temp, $dest, [NullString]::Value) }
    else { [IO.File]::Move($temp, $dest) }
}

function TsfFileChange([string]$dest, [string]$source) {
    [void](CheckedPath $dest)
    if ([IO.Directory]::Exists($dest)) { throw 'TSF target is a directory' }
    $before = HashFile $dest
    $after = HashFile (CheckedPath $source)
    if (!$after) { throw 'TSF source file is missing' }
    if ($before -eq $after) { return }

    Parent $dest
    $temp = CheckedPath "$dest.yiwei-$($script:txn.id).tmp"
    [IO.File]::Copy($source, $temp, $true)
    if ((HashFile $temp) -ne $after) { throw 'Staged TSF DLL digest changed' }

    if (!$before) {
        $backupName = 'backup-' + @($script:txn.files).Count
        $script:txn.files += @{ path = $dest; backup = $backupName; before = ''; after = $after }
        Save
        [IO.File]::Move($temp, $dest)
        return
    }

    $backupName = 'backup-' + @($script:txn.files).Count
    [IO.File]::Copy($dest, (Under $work $backupName), $true)
    $entryIndex = @($script:txn.files).Count
    $script:txn.files += @{ path = $dest; backup = $backupName; before = $before; after = $after }
    Save

    try {
        [IO.File]::Replace($temp, $dest, [NullString]::Value)
        return
    } catch [IO.IOException],[UnauthorizedAccessException] {
        # Active TSF DLL is mapped in host processes (explorer/notepad/edge).
        # Replace via NTFS in-volume rename and register delayed delete on commit.
        if (@($script:txn.files).Count -gt $entryIndex) {
            if ($entryIndex -eq 0) { $script:txn.files = @() }
            else { $script:txn.files = @($script:txn.files[0..($entryIndex - 1)]) }
        }
        $retired = CheckedPath "$dest.old.$($script:txn.id)"
        $script:txn.tsfSwapped = @{ active = $dest; retired = $retired; before = $before; after = $after }
        Save
        [IO.File]::Move($dest, $retired)
        [IO.File]::Move($temp, $dest)
        if ((HashFile $dest) -ne $after) { throw 'Replaced TSF DLL digest mismatch' }
        Write-Host "Locked yiwei_tsf.dll swapped via rename to $retired (scheduled for reboot cleanup)."
    }
}

function CleanupStaleTsfOld([string]$root) {
    if (![IO.Directory]::Exists($root)) { return }
    foreach ($old in (Get-ChildItem -LiteralPath $root -Filter 'yiwei_tsf.dll.old.*' -File -ErrorAction SilentlyContinue)) {
        try {
            [IO.File]::Delete((CheckedPath $old.FullName))
        } catch {
            # Still mapped by another process; skip without failing installation.
        }
    }
}

function CollectKnownRoots([string]$root) {
    $roots = New-Object System.Collections.Generic.List[string]
    $roots.Add($root)
    foreach ($pair in @(
        @{ base = $regLm; key = $appKey },
        @{ base = $regLm; key = $legacyAppKey },
        @{ base = $regCu; key = $legacyAppKey }
    )) {
        $st = RegState $pair.base $pair.key 'InstallLocation'
        if ($st.exists -and $st.kind -eq 'String' -and $st.value) {
            try {
                $cand = CheckedPath $st.value
                $dup = $false
                foreach ($existing in $roots) {
                    if (PathEquals $existing $cand) { $dup = $true; break }
                }
                if (!$dup) { $roots.Add($cand) }
            } catch {}
        }
    }
    return @($roots)
}

function StopYiweiProcesses([string[]]$roots) {
    $script:code = 21
    $targetNames = @('yiwei_tray.exe', 'yiwei_d.exe', 'yiwei_share_d.exe', 'yiwei_capture.exe')
    $ownedSet = New-Object 'System.Collections.Generic.HashSet[string]' ([StringComparer]::OrdinalIgnoreCase)
    foreach ($r in $roots) {
        foreach ($exe in $targetNames) {
            try { [void]$ownedSet.Add((Under $r $exe)) } catch {}
        }
    }

    $filter = "Name='yiwei_tray.exe' OR Name='yiwei_d.exe' OR Name='yiwei_share_d.exe' OR Name='yiwei_capture.exe'"
    $stoppedAny = $false
    foreach ($row in (Get-CimInstance Win32_Process -Filter $filter -ErrorAction SilentlyContinue)) {
        if (!$row.ExecutablePath -or !$ownedSet.Contains($row.ExecutablePath)) { continue }
        $proc = Get-Process -Id $row.ProcessId -ErrorAction SilentlyContinue
        if (!$proc) { continue }
        $procPath = ''
        try { $procPath = $proc.Path } catch {}
        if (!$procPath -or !$ownedSet.Contains($procPath)) { continue }

        $stoppedAny = $true
        if ($proc.MainWindowHandle -ne [IntPtr]::Zero) {
            [void]$proc.CloseMainWindow()
        }
        if (!$proc.WaitForExit(3000)) {
            # Re-verify path before force-stopping to prevent PID reuse race.
            $recheck = Get-Process -Id $row.ProcessId -ErrorAction SilentlyContinue
            if ($recheck) {
                $recheckPath = ''
                try { $recheckPath = $recheck.Path } catch {}
                if ($recheckPath -and $ownedSet.Contains($recheckPath)) {
                    Stop-Process -Id $recheck.Id -Force -ErrorAction SilentlyContinue
                    if (!$recheck.WaitForExit(2000)) {
                        throw "Installation in use; failed to stop $($row.Name) (PID $($row.ProcessId))"
                    }
                }
            }
        }
    }
    if ($stoppedAny) { Start-Sleep -Milliseconds 250 }
}

function GrantAppContainerAcl([string]$dir, [string]$tsfPath) {
    $script:code = 23
    $icacls = GetSystemTool 'icacls.exe'
    $rcDir = RunExternal $icacls "`"$dir`" /grant `"*S-1-15-2-1:(OI)(CI)(RX)`" /Q" 15000
    if ($rcDir -ne 0) {
        throw "icacls failed on install directory (exit $rcDir)"
    }
    $rcDll = RunExternal $icacls "`"$tsfPath`" /grant `"*S-1-15-2-1:(RX)`" /Q" 15000
    if ($rcDll -ne 0) {
        throw "icacls failed on yiwei_tsf.dll (exit $rcDll)"
    }
}

function RegisterTsf([string]$tsfPath) {
    $script:code = 23
    $regsvr = GetSystemTool 'regsvr32.exe'
    $rc = RunExternal $regsvr "/s `"$tsfPath`"" 15000
    if ($rc -ne 0) {
        throw "regsvr32 registration failed for yiwei_tsf.dll (exit $rc)"
    }
    $inproc = RegState $regLm $tsfInprocKey ''
    if (!$inproc.exists -or $inproc.kind -ne 'String' -or !$inproc.value) {
        throw 'TSF CLSID InprocServer32 registry key missing after registration'
    }
    $registeredPath = CheckedPath ([string]$inproc.value)
    if (!(PathEquals $registeredPath $tsfPath)) {
        throw "TSF CLSID InprocServer32 path mismatch: $registeredPath"
    }
    $script:txn.tsfRegistered = $tsfPath
    Save
}

function UnregisterTsf([string]$tsfPath) {
    $regsvr = GetSystemTool 'regsvr32.exe'
    if ($tsfPath -and [IO.File]::Exists($tsfPath)) {
        try {
            [void](RunExternal $regsvr "/s /u `"$tsfPath`"" 15000)
        } catch {
            Write-Host "Warning: regsvr32 /u failed: $($_.Exception.Message)"
        }
    }
    # Fallback cleanup for CLSID and CTF TIP keys if regsvr32 /u left remnants
    foreach ($subKey in @($tsfClsidKey, $tsfTipKey)) {
        try {
            $k = $regLm.OpenSubKey($subKey, $false)
            if ($k) {
                $k.Dispose()
                $regLm.DeleteSubKeyTree($subKey, $false)
            }
        } catch {}
    }
}

function LinkChange([string]$file, [string]$target, [bool]$enable, [int]$slot) {
    [void](CheckedPath $file)
    $wsh = New-Object -ComObject WScript.Shell
    if ([IO.File]::Exists($file)) {
        $existingTarget = ''
        try { $existingTarget = $wsh.CreateShortcut($file).TargetPath } catch {}
        if ($existingTarget -and !(PathEquals $existingTarget $target)) {
            Write-Host "Skipped foreign shortcut: $file"
            return
        }
    }
    if (!$enable) {
        FileChange $file ''
        return
    }
    $scratch = Under $work "link-$slot.lnk"
    $link = $wsh.CreateShortcut($scratch)
    $link.TargetPath = $target
    $link.WorkingDirectory = [IO.Path]::GetDirectoryName($target)
    $link.IconLocation = "$target,0"
    $link.Save()
    FileChange $file $scratch
}

function RemoveLegacyUninstallKeys {
    foreach ($base in @($regLm, $regCu)) {
        try {
            $k = $base.OpenSubKey($legacyAppKey, $false)
            if ($k) {
                $k.Dispose()
                $base.DeleteSubKeyTree($legacyAppKey, $false)
            }
        } catch {}
    }
}

function Rollback {
    # 1. Undo TSF registration / restore locked TSF DLL swap first
    $swapped = $script:txn.tsfSwapped
    if ($swapped -and $swapped.active -and $swapped.retired) {
        $activeTsf = CheckedPath $swapped.active
        $retiredTsf = CheckedPath $swapped.retired
        $regsvr = GetSystemTool 'regsvr32.exe'
        if ([IO.File]::Exists($activeTsf)) {
            try { [void](RunExternal $regsvr "/s /u `"$activeTsf`"" 15000) } catch {}
            if ((HashFile $activeTsf) -eq $swapped.after) {
                try { [IO.File]::Delete($activeTsf) } catch {}
            }
        }
        if ([IO.File]::Exists($retiredTsf) -and ![IO.File]::Exists($activeTsf)) {
            [IO.File]::Move($retiredTsf, $activeTsf)
        }
        if ([IO.File]::Exists($activeTsf)) {
            try { [void](RunExternal $regsvr "/s `"$activeTsf`"" 15000) } catch {}
        }
    } elseif ($script:txn.tsfRegistered) {
        $regTsf = CheckedPath $script:txn.tsfRegistered
        $regsvr = GetSystemTool 'regsvr32.exe'
        if ([IO.File]::Exists($regTsf)) {
            try { [void](RunExternal $regsvr "/s /u `"$regTsf`"" 15000) } catch {}
        }
    }

    # 2. Reverse registry changes
    $regRows = @($script:txn.registry)
    for ($i = $regRows.Count - 1; $i -ge 0; $i--) {
        $row = $regRows[$i]
        if ($row.key -notin @($appKey, $runKey)) { throw 'Invalid journal registry key' }
        $base = if ($row.hive -eq 'HKCU') { $regCu } else { $regLm }
        if (EqualValue (RegState $base $row.key $row.name) $row.after) {
            RegApply $base $row.key $row.name $row.before
            if (!(EqualValue (RegState $base $row.key $row.name) $row.before)) {
                throw 'Rollback registry readback mismatch'
            }
        }
    }

    # 3. Reverse file changes
    $fileRows = @($script:txn.files)
    for ($i = $fileRows.Count - 1; $i -ge 0; $i--) {
        $row = $fileRows[$i]
        $file = CheckedPath $row.path
        if (!(Below $file $script:txn.root) -and $file -notin $links) {
            throw 'Invalid journal file path'
        }
        $pending = CheckedPath "$file.yiwei-$($script:txn.id).tmp"
        if ([IO.File]::Exists($pending)) { [IO.File]::Delete($pending) }
        if ((HashFile $file) -ne $row.after) { continue }
        if ($row.before) {
            $backup = Under $work $row.backup
            if ((HashFile $backup) -ne $row.before) { throw 'Backup integrity check failed' }
            Parent $file
            $restore = CheckedPath "$file.yiwei-$($script:txn.id).tmp"
            [IO.File]::Copy($backup, $restore, $true)
            if ([IO.File]::Exists($file)) { [IO.File]::Replace($restore, $file, [NullString]::Value) }
            else { [IO.File]::Move($restore, $file) }
        } elseif ([IO.File]::Exists($file)) {
            [IO.File]::Delete($file)
        }
    }

    # 4. If an older yiwei_tsf.dll was restored from backup (non-swap upgrade), re-register it
    if (!$swapped -and $script:txn.tsfRegistered) {
        $restoredTsf = Under $script:txn.root $tsfDll
        if ([IO.File]::Exists($restoredTsf)) {
            $regsvr = GetSystemTool 'regsvr32.exe'
            try { [void](RunExternal $regsvr "/s `"$restoredTsf`"" 15000) } catch {}
        }
    }
}

function CleanupJournal {
    if ([IO.Directory]::Exists($work)) {
        foreach ($file in (Get-ChildItem -LiteralPath $work -File -Force -ErrorAction SilentlyContinue)) {
            if ($file.Name -match '^(backup-\d+|link-\d+\.lnk|owner\.json(\.new)?|transaction\.json\.new)$') {
                [IO.File]::Delete((CheckedPath $file.FullName))
            }
        }
    }
    if ([IO.File]::Exists($journal)) { [IO.File]::Delete($journal) }
}

function Recover {
    if (![IO.File]::Exists($journal)) { return }
    $script:code = 25
    $script:txn = Get-Content -LiteralPath (CheckedPath $journal) -Raw -Encoding UTF8 | ConvertFrom-Json
    if ($script:txn.id -notmatch '^[0-9a-f]{32}$') { throw 'Invalid transaction ID' }
    $script:txn.root = CheckedPath $script:txn.root
    CheckInstallRoot $script:txn.root
    if (!$script:txn.committed) {
        StopYiweiProcesses @($script:txn.root)
        Rollback
    }
    CleanupJournal
    $script:txn = $null
}

function BeginTransaction([string]$root) {
    $script:txn = @{
        id             = [Guid]::NewGuid().ToString('N')
        root           = $root
        committed      = $false
        files          = @()
        registry       = @()
        tsfSwapped     = $null
        tsfRegistered  = ''
        delayedDeletes = @()
    }
    Save
}

function ReadOwner([string]$root) {
    $file = Under $root $ownFile
    if (![IO.File]::Exists($file)) { return $null }
    $record = Get-Content -LiteralPath $file -Raw -Encoding UTF8 | ConvertFrom-Json
    if ($record.schemaVersion -ne 1 -or !(PathEquals $record.root $root)) {
        throw 'Invalid install ownership record'
    }
    return $record
}

function RemoveEmptyFolders([string]$root, $files) {
    foreach ($relative in $files) {
        try {
            $dir = [IO.Path]::GetDirectoryName((Under $root $relative))
            while (Below $dir $root) {
                if ([IO.Directory]::Exists($dir) -and ![IO.Directory]::GetFileSystemEntries($dir).Count) {
                    [IO.Directory]::Delete($dir)
                }
                $dir = [IO.Path]::GetDirectoryName($dir)
            }
        } catch {}
    }
    if ([IO.Directory]::Exists($root) -and ![IO.Directory]::GetFileSystemEntries($root).Count) {
        [IO.Directory]::Delete($root)
    }
}

function AddPayload([string]$root, $previous) {
    $script:code = 22
    if (!$Payload) { throw 'Payload directory is required for Install mode' }
    $src = CheckedPath $Payload
    if ((PathEquals $root $src) -or (Below $root $src) -or (Below $src $root)) {
        throw 'Unsafe payload root'
    }
    $manifestPath = Under $src 'release-manifest.json'
    if (![IO.File]::Exists($manifestPath)) { throw 'Missing release-manifest.json in payload' }
    $inventory = Get-Content -LiteralPath $manifestPath -Raw -Encoding UTF8 | ConvertFrom-Json
    if ($inventory.schemaVersion -ne 1 -or $inventory.product -cne 'Yiwei' -or
        $inventory.target -cne 'win32-x64' -or !@($inventory.artifacts).Count) {
        throw 'Payload manifest identity mismatch'
    }
    if ($ExpectedVersion -and $inventory.productVersion -cne $ExpectedVersion) {
        throw "Payload version mismatch: expected $ExpectedVersion, got $($inventory.productVersion)"
    }

    $totalBytes = [int64]0
    foreach ($row in $inventory.artifacts) {
        $relNorm = ([string]$row.path).Replace('/', '\')
        $staged = Under $src $relNorm
        if ((HashFile $staged) -ne ([string]$row.sha256).ToUpperInvariant()) {
            throw "Payload digest mismatch: $($row.path)"
        }
        $totalBytes += (Get-Item -LiteralPath $staged).Length
    }

    $files = @(Get-ChildItem -LiteralPath $src -File -Recurse -Force | ForEach-Object {
        (CheckedPath $_.FullName).Substring($src.Length + 1)
    })
    foreach ($required in @($appExe, 'yiwei_d.exe', $tsfDll, $uninstaller)) {
        if ($files -notcontains $required) {
            throw "Required payload file missing: $required"
        }
    }
    if ($files -contains $ownFile) { throw 'Unexpected ownership file in installer payload' }

    BeginTransaction $root
    foreach ($relative in $files) {
        $destPath = Under $root $relative
        $srcPath = Under $src $relative
        if ([string]::Equals($relative, $tsfDll, [StringComparison]::OrdinalIgnoreCase)) {
            TsfFileChange $destPath $srcPath
        } else {
            FileChange $destPath $srcPath
        }
    }

    return @{
        files      = $files
        version    = [string]$inventory.productVersion
        totalBytes = $totalBytes
    }
}

function Install([string]$root) {
    $previous = ReadOwner $root
    $existingLoc = RegState $regLm $appKey 'InstallLocation'
    $legacyLocLm = RegState $regLm $legacyAppKey 'InstallLocation'
    $legacyLocCu = RegState $regCu $legacyAppKey 'InstallLocation'
    $knownInstallDir = ($null -ne $previous) -or
        ($existingLoc.exists -and (PathEquals ([string]$existingLoc.value) $root)) -or
        ($legacyLocLm.exists -and (PathEquals ([string]$legacyLocLm.value) $root)) -or
        ($legacyLocCu.exists -and (PathEquals ([string]$legacyLocCu.value) $root)) -or
        [IO.File]::Exists((Under $root $appExe)) -or
        [IO.File]::Exists((Under $root $tsfDll))
    if (!$knownInstallDir -and [IO.Directory]::Exists($root) -and
        [IO.Directory]::GetFileSystemEntries($root).Count) {
        throw 'Install root is neither owned by Yiwei nor empty'
    }
    CleanupStaleTsfOld $root

    $payloadResult = AddPayload $root $previous
    $files = @($payloadResult.files)
    $version = $payloadResult.version
    $estimatedKb = [int][Math]::Max(1, [Math]::Ceiling($payloadResult.totalBytes / 1024.0))

    $tsfPath = Under $root $tsfDll
    GrantAppContainerAcl $root $tsfPath
    RegisterTsf $tsfPath

    $appFile = Under $root $appExe
    $uninstallFile = Under $root $uninstaller
    $strValues = [ordered]@{
        DisplayName          = $displayName
        DisplayVersion       = $version
        Publisher            = $publisher
        InstallLocation      = $root
        DisplayIcon          = '"' + $appFile + '",0'
        UninstallString      = '"' + $uninstallFile + '"'
        QuietUninstallString = '"' + $uninstallFile + '" /S'
    }
    foreach ($name in $strValues.Keys) {
        $after = @{ exists = $true; kind = 'String'; value = $strValues[$name] }
        RegChange 'HKLM' $appKey $name (RegState $regLm $appKey $name) $after
    }
    $dwordValues = [ordered]@{
        EstimatedSize = $estimatedKb
        NoModify      = 1
        NoRepair      = 1
    }
    foreach ($name in $dwordValues.Keys) {
        $after = @{ exists = $true; kind = 'DWord'; value = $dwordValues[$name] }
        RegChange 'HKLM' $appKey $name (RegState $regLm $appKey $name) $after
    }

    RemoveLegacyUninstallKeys

    $script:code = 22
    LinkChange $links[0] $appFile ($DesktopShortcut -eq '1') 0
    LinkChange $links[1] $appFile $true 1
    LinkChange $links[2] $uninstallFile $true 2

    $stale = @()
    if ($previous) {
        $stale = @($previous.files | Where-Object { $_ -notin $files })
        foreach ($relative in $stale) {
            $stalePath = Under $root $relative
            if ([IO.File]::Exists($stalePath)) {
                FileChange $stalePath '' $true
            }
        }
    }

    $ownerRecord = @{
        schemaVersion   = 1
        root            = $root
        version         = $version
        tsfClsid        = $tsfClsid
        files           = $files
        uninstallValues = $strValues
        uninstallDwords = $dwordValues
    }
    $ownerTemp = Under $work 'owner.json'
    JsonWrite $ownerTemp $ownerRecord
    FileChange (Under $root $ownFile) $ownerTemp

    return $stale
}

function Uninstall([string]$root) {
    $record = ReadOwner $root
    if (!$record) {
        $loc = RegState $regLm $appKey 'InstallLocation'
        if (!$loc.exists -or !(PathEquals ([string]$loc.value) $root)) {
            throw 'Install ownership record is missing'
        }
        $record = [pscustomobject]@{
            schemaVersion   = 1
            root            = $root
            files           = @()
            uninstallValues = $null
            uninstallDwords = $null
        }
    }

    BeginTransaction $root
    $tsfPath = Under $root $tsfDll
    UnregisterTsf $tsfPath

    $absent = @{ exists = $false; keyExists = $false; kind = ''; value = $null }

    # Remove HKLM Uninstall registration if it belongs to this install root
    $locState = RegState $regLm $appKey 'InstallLocation'
    if ($locState.exists -and $locState.kind -eq 'String' -and (PathEquals ([string]$locState.value) $root)) {
        $allNames = @('DisplayName','DisplayVersion','Publisher','InstallLocation','DisplayIcon',
                      'UninstallString','QuietUninstallString','EstimatedSize','NoModify','NoRepair')
        foreach ($name in $allNames) {
            $st = RegState $regLm $appKey $name
            if ($st.exists) {
                RegChange 'HKLM' $appKey $name $st $absent
            }
        }
    }
    RemoveLegacyUninstallKeys

    # Remove per-user auto-start value only (never delete the standard Windows Run key)
    $runState = RegState $regCu $runKey $runValueName
    if ($runState.exists) {
        $absentKeepKey = @{ exists = $false; keyExists = $true; kind = ''; value = $null }
        RegChange 'HKCU' $runKey $runValueName $runState $absentKeepKey
    }

    $script:code = 22
    LinkChange $links[0] (Under $root $appExe) $false 0
    LinkChange $links[1] (Under $root $appExe) $false 1
    LinkChange $links[2] (Under $root $uninstaller) $false 2

    $ownedFiles = @($record.files)
    foreach ($relative in $ownedFiles) {
        $target = Under $root $relative
        if ([IO.File]::Exists($target)) {
            $allowDelay = ([string]::Equals($relative, $tsfDll, [StringComparison]::OrdinalIgnoreCase) -or
                           [string]::Equals($relative, $uninstaller, [StringComparison]::OrdinalIgnoreCase))
            FileChange $target '' $allowDelay
        }
    }
    $ownPath = Under $root $ownFile
    if ([IO.File]::Exists($ownPath)) {
        FileChange $ownPath ''
    }

    CleanupStaleTsfOld $root
    return $ownedFiles
}

$mutex = $null
$held = $false
$result = 0
try {
    $root = CheckedPath $InstallDir
    CheckInstallRoot $root

    $menu = Join-Path ([Environment]::GetFolderPath('CommonPrograms')) $displayName
    $desktop = [Environment]::GetFolderPath('DesktopDirectory')
    $links = @(
        (Join-Path $desktop "$displayName.lnk"),
        (Join-Path $menu "$displayName.lnk"),
        (Join-Path $menu "卸载$displayName.lnk")
    )

    $mutex = New-Object System.Threading.Mutex($false, 'Global\YiweiInstaller')
    try { $held = $mutex.WaitOne(0) } catch [Threading.AbandonedMutexException] { $held = $true }
    if (!$held) { throw 'Another Yiwei installer operation is active' }

    [void][IO.Directory]::CreateDirectory((CheckedPath $work))
    [void](CheckedPath $journal)
    Recover

    $script:code = 21
    $knownRoots = CollectKnownRoots $root
    StopYiweiProcesses $knownRoots

    if ($Mode -eq 'Install') {
        $discarded = @(Install $root)
    } else {
        $discarded = @(Uninstall $root)
    }

    # Schedule reboot-time deletions ONLY at commit time so rollback never loses retired files.
    if ($script:txn.tsfSwapped -and $script:txn.tsfSwapped.retired) {
        ScheduleDeleteOnReboot $script:txn.tsfSwapped.retired
    }
    foreach ($delayPath in @($script:txn.delayedDeletes)) {
        if ($delayPath) { ScheduleDeleteOnReboot $delayPath }
    }

    $script:txn.committed = $true
    Save
    $script:code = 25
    CleanupJournal
    $script:txn = $null

    try {
        RemoveEmptyFolders $root $discarded
        if ([IO.Directory]::Exists($menu) -and ![IO.Directory]::GetFileSystemEntries((CheckedPath $menu)).Count) {
            [IO.Directory]::Delete($menu)
        }
    } catch {
        Write-Host 'Committed. An empty directory could not be removed immediately.'
    }
    Write-Host "Yiwei $Mode committed successfully."
} catch {
    $result = $script:code
    Write-Host "Yiwei transaction failed ($result): $($_.Exception.Message)"
    if ($script:txn -and $result -ne 25) {
        try {
            $script:txn.committed = $false
            Rollback
            CleanupJournal
        } catch {
            $result = 25
            Write-Host "Rollback incomplete ($($_.Exception.Message)). Journal retained for next recovery."
        }
    }
} finally {
    if ($held) { try { $mutex.ReleaseMutex() } catch {} }
    if ($mutex) { $mutex.Dispose() }
    $regLm.Dispose()
    $regCu.Dispose()
}
exit $result
