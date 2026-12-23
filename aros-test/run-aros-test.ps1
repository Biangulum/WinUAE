<#
  Runs the same Amiga programs under the built-in AROS ROM with the interpreter
  and with the JIT, and compares their results and pictures.

  Copyright 2026 Drazen Hudoletnjak

  This program is free software; you can redistribute it and/or modify
  it under the terms of the GNU General Public License version 2 as
  published by the Free Software Foundation.

  This program is distributed in the hope that it will be useful,
  but WITHOUT ANY WARRANTY; without even the implied warranty of
  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
  GNU General Public License for more details.

  The interpreter is the reference. Any difference is an error, also a wrong
  result that the programs find themselves, and a JIT run that does not finish.
  See README.md for what the programs do.

  The programs and the results are written to out\aros-test\. The exit code is 0
  when the check passed, 1 when it found an error and 2 when it could not run.

  Usage:
    powershell -ExecutionPolicy Bypass -File aros-test\run-aros-test.ps1
    powershell -ExecutionPolicy Bypass -File aros-test\run-aros-test.ps1 -Cpu 68020,68030,68040,68060
    powershell -ExecutionPolicy Bypass -File aros-test\run-aros-test.ps1 -JitConfig comp_flushmode=hard,comp_constjump=false
#>

[CmdletBinding()]
param(
	# WinUAE build to test
	[string]$Exe,
	# processors to test: 68020, 68030, 68040, 68060
	[string[]]$Cpu = @('68020', '68040'),
	# more configuration lines for the runs with the JIT
	[string[]]$JitConfig = @(),
	# time limit in seconds for every run; long, because a busy computer can make it several times slower
	[int]$Timeout = 240
)

$ErrorActionPreference = 'Stop'
$Root = Split-Path -Parent $PSScriptRoot
$OutDir = Join-Path $Root 'out\aros-test'
$ProgramDir = Join-Path $OutDir 'programs'
$Results = 'calc.txt', 'tasks.txt', 'fsave.txt'

function Exit-Error([string]$Message) {
	Write-Host "ERROR: $Message" -ForegroundColor Red
	exit 2
}

if (-not $Exe) { $Exe = Join-Path $Root 'out\winuaearm64.exe' }
if (-not (Test-Path $Exe)) { Exit-Error "$Exe was not found. Build WinUAE first or use -Exe." }
$Exe = (Resolve-Path $Exe).ProviderPath

$Models = @{
	'68020' = 'cpu_model=68020', 'fpu_model=68882'
	'68030' = 'cpu_model=68030', 'fpu_model=68882'
	# with a graphics card, so that the programs open their screen on it
	'68040' = 'cpu_model=68040', 'fpu_model=68040', 'gfxcard_type=ZorroIII', 'gfxcard_size=8'
	'68060' = 'cpu_model=68060', 'fpu_model=68060'
}
# With -File, PowerShell passes "a,b" as one string.
$Cpu = @($Cpu -split ',' | ForEach-Object { $_.Trim() } | Where-Object { $_ })
$JitConfig = @($JitConfig -split ',' | ForEach-Object { $_.Trim() } | Where-Object { $_ })
if (-not $Cpu) { Exit-Error 'No processor was given.' }
foreach ($Model in $Cpu) { if (-not $Models.ContainsKey($Model)) { Exit-Error "Unknown processor $Model." } }

# --- programs ---------------------------------------------------------------

# Perl is part of Git for Windows, but usually not in the path.
$Perl = Get-Command perl -CommandType Application -ErrorAction Ignore | Select-Object -First 1 -ExpandProperty Source
if (-not $Perl) {
	$Git = Get-Command git -CommandType Application -ErrorAction Ignore | Select-Object -First 1 -ExpandProperty Source
	$GitDirs = @(if ($Git) { Split-Path (Split-Path $Git) }) + (Join-Path $env:ProgramFiles 'Git')
	$Perl = $GitDirs | ForEach-Object { Join-Path $_ 'usr\bin\perl.exe' } | Where-Object { Test-Path $_ } | Select-Object -First 1
}
if (-not $Perl) { Exit-Error 'Perl was not found. It is part of Git for Windows.' }

New-Item -ItemType Directory -Force $ProgramDir | Out-Null
foreach ($Program in 'reboot', 'calc', 'tasks', 'fsave', 'gfx') {
	& $Perl "$PSScriptRoot\asm68k.pl" "$PSScriptRoot\$Program.s" "$ProgramDir\$Program"
	if ($LASTEXITCODE -ne 0) { Exit-Error "$Program.s could not be assembled." }
}

# The AROS ROM contains the commands of this script; there are no others.
$StartupSequence = @'
If NOT EXISTS DH0:second
  Echo "x" >DH0:second
  DH0:reboot
EndIf
DH0:calc
DH0:tasks
DH0:fsave
DH0:gfx
'@ -replace "`r", ''

# --- emulator ---------------------------------------------------------------

$CommonConfig = @(
	'use_gui=no', 'kickstart_rom_file=:AROS', 'chipset=aga', 'chipmem_size=4', 'bogomem_size=0', 'z3mem_size=64', 'nr_floppies=1',
	'mmu_model=0', 'cpu_speed=max', 'cpu_compatible=false', 'cycle_exact=false', 'cpu_24bit_addressing=false',
	'sound_output=interrupts', 'gfx_width=720', 'gfx_height=568', 'gfx_fullscreen_amiga=false',
	'win32.logfile=true', 'win32.start_not_captured=true', 'win32.active_pause=false', 'win32.inactive_pause=false',
	'win32.iconified_pause=false', 'win32.inactive_priority=0', 'win32.iconified_priority=0'
)
# Used with -portable: no questions at the start and no changes to the user's settings.
$Ini = @(
	'[WinUAE]', 'Beta_Just_Shut_Up=68010', 'PathMode=WinUAE', 'RelativePaths=1', 'ROMCheckVersion=WinUAE 99.0.0', 'Version=WinUAE 99.0.0',
	'', '[DetectedROMs]', 'ROM_087=:NOROM'
)

Add-Type @'
using System;
using System.Runtime.InteropServices;

public static class ArosTest {
	[DllImport("kernel32")]
	static extern IntPtr CreateJobObjectW(IntPtr security, IntPtr name);
	[DllImport("kernel32")]
	static extern bool SetInformationJobObject(IntPtr job, int type, IntPtr data, int size);
	[DllImport("kernel32")]
	static extern bool AssignProcessToJobObject(IntPtr job, IntPtr process);

	static IntPtr job;

	// Windows ends the process together with this one, however this one ends.
	public static bool EndWithScript(IntPtr process) {
		if (job == IntPtr.Zero) {
			// JOBOBJECT_EXTENDED_LIMIT_INFORMATION, only LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE is not 0
			int size = IntPtr.Size == 8 ? 144 : 112;
			IntPtr limit = Marshal.AllocHGlobal(size);
			Marshal.Copy(new byte[size], 0, limit, size);
			Marshal.WriteInt32(limit, 16, 0x2000);
			job = CreateJobObjectW(IntPtr.Zero, IntPtr.Zero);
			SetInformationJobObject(job, 9, limit, size);
			Marshal.FreeHGlobal(limit);
		}
		return AssignProcessToJobObject(job, process);
	}
}
'@

function New-Run([string]$Model, [bool]$Jit) {
	$Name = "cpu$Model-$(if ($Jit) { 'jit' } else { 'interpreter' })"
	$Dir = Join-Path $OutDir $Name
	if (Test-Path $Dir) { Remove-Item -Recurse -Force $Dir }
	New-Item -ItemType Directory -Force "$Dir\hd\S" | Out-Null
	Copy-Item "$ProgramDir\*" "$Dir\hd"
	[IO.File]::WriteAllText("$Dir\hd\S\Startup-Sequence", "$StartupSequence`n")
	# The path is relative to the folder of the run, because a comma or a letter like U+017E would need special treatment.
	$Config = $CommonConfig + $Models[$Model] + 'filesystem2=rw,DH0:Test:.\hd,5'
	$Config += if ($Jit) { @('cachesize=16384', 'compfpu=true') + $JitConfig } else { 'cachesize=0', 'compfpu=false' }
	[IO.File]::WriteAllLines("$Dir\test.uae", $Config)
	[IO.File]::WriteAllLines("$Dir\winuae.ini", $Ini)
	return [pscustomobject]@{ Name = $Name; Jit = $Jit; Dir = $Dir; Process = $null; Pipe = $null; Started = $null; Seconds = 0; State = 'running' }
}

function Start-Run($Run) {
	Copy-Item $Exe "$($Run.Dir)\winuae-test.exe"
	# With -nocrashdump a crash ends WinUAE, otherwise it waits in a message window. -logflush keeps the log up to the crash.
	$Arguments = "-portable -bootlog -logflush -nocrashdump -f `"$($Run.Dir)\test.uae`" -s use_gui=no"
	$Run.Process = Start-Process "$($Run.Dir)\winuae-test.exe" $Arguments -WorkingDirectory $Run.Dir -WindowStyle Minimized -PassThru
	$null = [ArosTest]::EndWithScript($Run.Process.Handle) # the handle is also needed to get the exit code later
	$Run.Started = Get-Date
}

# Every WinUAE has a pipe for commands. Its name depends on the instances that
# run already and is in the log of the start. Never try the names instead: WinUAE
# closes its pipe for good when somebody connects to it and leaves at once.
function Get-Pipe($Run) {
	$Log = Get-Content "$($Run.Dir)\winuaebootlog.txt" -Raw -ErrorAction Ignore
	if ($Log -match "Named Pipe '.*\\(WinUAE\w*)' open") { return $Matches[1] }
}

function Send-Command($Run, [string]$Command) {
	if (-not $Run.Pipe) { $Run.Pipe = Get-Pipe $Run }
	if (-not $Run.Pipe) {
		Write-Host "$($Run.Name): WinUAE has no pipe for commands"
		return
	}
	$Pipe = New-Object IO.Pipes.NamedPipeClientStream '.', $Run.Pipe, 'InOut'
	try {
		$Pipe.Connect(5000)
		$Pipe.ReadMode = 'Message'
		$Bytes = [Text.Encoding]::Unicode.GetPreamble() + [Text.Encoding]::Unicode.GetBytes("$Command`0")
		$Pipe.Write($Bytes, 0, $Bytes.Length)
		$Buffer = New-Object byte[] 65536
		$Read = $Pipe.ReadAsync($Buffer, 0, $Buffer.Length)
		if ($Read.Wait(5000)) { return [Text.Encoding]::Unicode.GetString($Buffer, 0, $Read.Result).Trim([char]0, [char]0xfeff) }
	} catch {
		Write-Host "$($Run.Name): no answer to $Command"
	} finally {
		$Pipe.Dispose()
	}
}

# The picture is complete when its size does not change any more.
function Save-Picture($Run) {
	$null = Send-Command $Run 'EVT SPC_SCREENSHOT 1'
	$Size = -1
	foreach ($i in 1..20) {
		Start-Sleep -Milliseconds 250
		$File = Get-Item "$($Run.Dir)\001.png" -ErrorAction Ignore
		if ($File -and $File.Length -gt 0 -and $File.Length -eq $Size) { return }
		$Size = if ($File) { $File.Length } else { -1 }
	}
}

function Wait-Run($Group) {
	while ($Active = @($Group | Where-Object { $_.State -eq 'running' })) {
		Start-Sleep -Milliseconds 250
		foreach ($Run in $Active) {
			$Run.Seconds = ((Get-Date) - $Run.Started).TotalSeconds
			if (Test-Path "$($Run.Dir)\hd\done") {
				$Run.State = 'finished'
				Save-Picture $Run
			} elseif ($Run.Process.HasExited) {
				$Run.State = "crash, exit code $($Run.Process.ExitCode)"
			} elseif ($Run.Seconds -gt $Timeout) {
				$Run.State = "not finished after $Timeout s"
				Send-Command $Run 'DBG Tt' | Set-Content "$($Run.Dir)\amiga-tasks.txt"
				Send-Command $Run 'DBG r' | Set-Content "$($Run.Dir)\registers.txt"
				Save-Picture $Run
			}
		}
	}
}

# --- run --------------------------------------------------------------------

$Runs = @(foreach ($Model in $Cpu) { New-Run $Model $false; New-Run $Model $true })
Write-Host "Testing $Exe with $($Cpu -join ', ')"
# At most four emulators at once, they keep the processor busy.
for ($i = 0; $i -lt $Runs.Count; $i += 4) {
	$Group = $Runs[$i..([Math]::Min($i + 3, $Runs.Count - 1))]
	try {
		$Group | ForEach-Object { Start-Run $_ }
		Wait-Run $Group
	} finally {
		foreach ($Run in $Group | Where-Object { $_.Process }) {
			if (-not $Run.Process.HasExited) { $Run.Process.Kill() }
			$Run.Process.WaitForExit()
			# A virus scanner can still have the file open for a moment.
			foreach ($Try in 1..20) {
				Remove-Item "$($Run.Dir)\winuae-test.exe" -ErrorAction Ignore
				if (-not (Test-Path "$($Run.Dir)\winuae-test.exe")) { break }
				Start-Sleep -Milliseconds 250
			}
		}
	}
}

# --- result -----------------------------------------------------------------

function Read-Result($Run, [string]$File) { return @(Get-Content "$($Run.Dir)\hd\$File" -ErrorAction Ignore) }

$Failed = $false
foreach ($Run in $Runs | Where-Object { -not $_.Jit }) {
	if ($Run.State -ne 'finished') { Exit-Error "$($Run.Name): $($Run.State). There is no reference without the interpreter. See $($Run.Dir)" }
}
for ($i = 0; $i -lt $Runs.Count; $i += 2) {
	$Reference = $Runs[$i]
	$Run = $Runs[$i + 1]
	$Errors = @()
	if ($Run.State -ne 'finished') { $Errors += $Run.State }
	# Without this the test would also pass when WinUAE does not use the JIT at all.
	$Log = Get-Content "$($Run.Dir)\winuaelog.txt" -ErrorAction Ignore | Where-Object { $_ -match '^CPU=\d+.* JIT=' } | Select-Object -Last 1
	if ($Log -notmatch 'JIT=CPU') { $Errors += "the JIT was not active: $Log" }
	foreach ($File in $Results) {
		$Expected = Read-Result $Reference $File
		$Got = Read-Result $Run $File
		if (-not $Expected) { Exit-Error "$($Reference.Name): no results in $File." }
		if (-not $Got) { $Errors += "${File}: no results" }
		elseif (($Expected -join "`n") -cne ($Got -join "`n")) {
			$Errors += "${File}: different (- interpreter, + JIT)"
			$Errors += Compare-Object $Expected $Got -CaseSensitive | ForEach-Object { "  $(if ($_.SideIndicator -eq '<=') { '-' } else { '+' }) $($_.InputObject)" }
		}
	}
	if ($Run.State -eq 'finished') {
		$Hashes = @(foreach ($Dir in $Reference.Dir, $Run.Dir) { if (Test-Path "$Dir\001.png") { (Get-FileHash "$Dir\001.png").Hash } })
		if ($Hashes.Count -ne 2) { $Errors += 'a picture is missing' }
		elseif ($Hashes[0] -ne $Hashes[1]) { $Errors += "the pictures are different: $($Reference.Dir)\001.png and $($Run.Dir)\001.png" }
	}
	# These must be right in the interpreter, too.
	foreach ($Line in Read-Result $Reference 'tasks.txt') {
		if ($Line -match '^(wrong +0*[1-9A-F]|switched +0+$)') { $Errors += "interpreter, tasks.txt: $Line" }
	}
	Write-Host ('{0,-20} {1,3:0} s, interpreter {2,3:0} s: {3}' -f $Run.Name, $Run.Seconds, $Reference.Seconds, $(if ($Errors) { 'errors' } else { 'results and picture same' }))
	if ($Errors) {
		$Failed = $true
		$Errors | Select-Object -First 40 | ForEach-Object { Write-Host "  $_" }
		if ($Errors.Count -gt 40) { Write-Host "  ... and $($Errors.Count - 40) more lines" }
	}
}

if ($Failed) {
	Write-Host "All results are in $OutDir"
	Write-Host 'FAILED' -ForegroundColor Red
	exit 1
}
Write-Host 'PASSED' -ForegroundColor Green
exit 0
