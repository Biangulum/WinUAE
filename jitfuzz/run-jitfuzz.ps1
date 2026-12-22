<#
  Builds jitfuzz and runs the standard comparison of the ARM64 JIT with the
  interpreter.

  Copyright 2026 Drazen Hudoletnjak

  This program is free software; you can redistribute it and/or modify
  it under the terms of the GNU General Public License version 2 as
  published by the Free Software Foundation.

  This program is distributed in the hope that it will be useful,
  but WITHOUT ANY WARRANTY; without even the implied warranty of
  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
  GNU General Public License for more details.

  Integer instructions must give the same results in both, so any difference
  is an error. The FPU tests (-Fpu) always give some differences, see
  README.md; with -Baseline they are compared with those of an older build, and
  only a test that is different in the new build alone is an error. A hang or a
  crash of the tested build is always an error.

  The tool and the reports are written to out\jitfuzz\. The exit code is 0 when
  the check passed, 1 when it found an error and 2 when it could not run.

  Usage:
    powershell -ExecutionPolicy Bypass -File jitfuzz\run-jitfuzz.ps1
    powershell -ExecutionPolicy Bypass -File jitfuzz\run-jitfuzz.ps1 -Fpu -Baseline C:\old\winuaearm64.exe
    powershell -ExecutionPolicy Bypass -File jitfuzz\run-jitfuzz.ps1 -BuildOnly
#>

[CmdletBinding()]
param(
	# WinUAE build to test
	[string]$Exe,
	# older build to compare the FPU results with
	[string]$Baseline,
	# test the FPU instructions instead of the integer ones
	[switch]$Fpu,
	# time for every run
	[int]$Seconds = 20,
	# start of the random tests; a new one every time when it is not given
	[int]$Seed = (Get-Random -Minimum 1 -Maximum 1000000),
	[switch]$BuildOnly
)

$ErrorActionPreference = 'Stop'
$Root = Split-Path -Parent $PSScriptRoot
$OutDir = Join-Path $Root 'out\jitfuzz'
$Tool = Join-Path $OutDir 'jitfuzz.exe'

function Exit-Error([string]$Message) {
	Write-Host "ERROR: $Message" -ForegroundColor Red
	exit 2
}

# --- build ------------------------------------------------------------------

# $env:PROCESSOR_ARCHITECTURE is wrong when an x64 program, such as Git Bash, started this script.
$Machine = Get-ItemProperty 'HKLM:\SYSTEM\CurrentControlSet\Control\Session Manager\Environment'
if ($Machine.PROCESSOR_ARCHITECTURE -ne 'ARM64') { Exit-Error 'This check needs Windows on Arm.' }
New-Item -ItemType Directory -Force $OutDir | Out-Null

$Sources = Get-ChildItem $PSScriptRoot -File | Where-Object { $_.Extension -in '.cpp', '.h' }
$Newest = ($Sources | Sort-Object LastWriteTime -Descending)[0].LastWriteTime
if (-not (Test-Path $Tool) -or (Get-Item $Tool).LastWriteTime -lt $Newest) {
	$Installer = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer'
	$VsWhere = Join-Path $Installer 'vswhere.exe'
	if (-not (Test-Path $VsWhere)) { Exit-Error 'Visual Studio was not found.' }
	$VsPath = & $VsWhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.ARM64 -property installationPath
	if (-not $VsPath) { Exit-Error 'Visual Studio with the ARM64 C++ build tools was not found.' }
	$VcVars = Join-Path $VsPath 'VC\Auxiliary\Build\vcvarsarm64.bat'
	$BuildCmd = Join-Path $OutDir 'build.cmd'
	Set-Content -Encoding Oem $BuildCmd @"
@echo off
set "PATH=$Installer;%PATH%"
call "$VcVars" >nul || exit /b 1
cd /d "$OutDir" || exit /b 1
cl /nologo /O2 /W3 /EHsc /std:c++17 /D_CRT_SECURE_NO_WARNINGS "$PSScriptRoot\jitfuzz.cpp"
"@
	& $env:ComSpec /c "`"$BuildCmd`""
	if ($LASTEXITCODE -ne 0) { Exit-Error 'The build of jitfuzz failed.' }
}
if ($BuildOnly) {
	Write-Host "Built $Tool"
	exit 0
}

# --- run --------------------------------------------------------------------

if (-not $Exe) { $Exe = Join-Path $Root 'out\winuaearm64.exe' }
if (-not (Test-Path $Exe)) { Exit-Error "$Exe was not found. Build WinUAE first or use -Exe." }
$Exe = (Resolve-Path $Exe).ProviderPath
if ($Baseline) {
	if (-not $Fpu) { Exit-Error '-Baseline needs -Fpu; the integer tests need no older build.' }
	if (-not (Test-Path $Baseline)) { Exit-Error "$Baseline was not found." }
	$Baseline = (Resolve-Path $Baseline).ProviderPath
}

$Runs = @()
function Add-Run([string]$Name, [string]$Program, [string]$Options, [switch]$IsBaseline) {
	$script:Runs += [pscustomobject]@{ Name = $Name; Program = $Program; Options = $Options; IsBaseline = [bool]$IsBaseline; Process = $null; Log = Join-Path $OutDir "$Name.txt" }
}
if ($Fpu) {
	# Left out: instructions whose results are known to be different for nearly every input.
	$Common = '-list -skip "FMOVEM,FMOVECR,FMOVE.L FPSR"'
	foreach ($Model in @(@(68020, 68882), @(68040, 68040))) {
		$Options = "-cpu $($Model[0]) -fpu $($Model[1]) $Common"
		Add-Run "fpu$($Model[1])" $Exe $Options
		if ($Baseline) { Add-Run "fpu$($Model[1])-baseline" $Baseline $Options -IsBaseline }
	}
} else {
	foreach ($Cpu in 68020, 68040) {
		Add-Run "cpu$Cpu" $Exe "-cpu $Cpu"
		Add-Run "cpu$Cpu-loop" $Exe "-cpu $Cpu -loop"
	}
}

Write-Host "Testing $Exe, seed $Seed, $($Runs.Count) runs of $Seconds s"
# Every run is two emulators that keep the processor busy: with more than two
# runs at once all of them together do fewer tests.
foreach ($Run in $Runs) {
	while (@($Runs | Where-Object { $_.Process -and -not $_.Process.HasExited }).Count -ge 2) { Start-Sleep -Milliseconds 200 }
	$Arguments = "-exe `"$($Run.Program)`" -work `"$(Join-Path $OutDir "work-$($Run.Name)")`" -seed $Seed -seconds $Seconds $($Run.Options)"
	$Run.Process = Start-Process $Tool $Arguments -NoNewWindow -PassThru -RedirectStandardOutput $Run.Log
	$null = $Run.Process.Handle # needed to get the exit code later
	Start-Sleep -Seconds 2
}
$Runs | ForEach-Object { $_.Process.WaitForExit() }
# The copies of the emulator are no longer needed; the reports are in the logs.
$Runs | ForEach-Object { Remove-Item -Recurse -Force -ErrorAction Ignore (Join-Path $OutDir "work-$($_.Name)") }

# --- result -----------------------------------------------------------------

$Failed = $false
$NotCompared = @()
foreach ($Run in $Runs) {
	$Text = @(Get-Content $Run.Log)
	if ($Run.Process.ExitCode -notin 0, 1 -or $Text[-1] -notmatch '^batches (\d+), tests (\d+), different (\d+)') {
		$Text | Write-Host
		Exit-Error "$($Run.Name) could not run."
	}
	$Run | Add-Member Batches ([int]$Matches[1])
	Write-Host ('{0,-20} {1}' -f $Run.Name, $Text[-1])
	# Batches without results, because an emulator hung or crashed.
	$Stopped = @(foreach ($Line in $Text) { if ($Line -match '^batch (\d+): (hang|crash)') { [int]$Matches[1] } })
	$Run | Add-Member Stopped $Stopped
	if ($Stopped.Count) { Write-Host "$($Run.Name): hang or crash in $($Stopped.Count) of $($Run.Batches) batches" }
	# Differences are expected with an FPU, a hang or a crash of the tested build is not.
	if (($Fpu -and $Stopped.Count -and -not $Run.IsBaseline) -or (-not $Fpu -and $Run.Process.ExitCode -ne 0)) {
		$Failed = $true
		$Text | Where-Object { $_ -notlike 'BAD *' } | Select-Object -First 60 | Write-Host
		Write-Host "Full report: $($Run.Log)"
	}
}

if ($Baseline) {
	foreach ($Run in $Runs | Where-Object { -not $_.IsBaseline }) {
		$OldRun = $Runs | Where-Object { $_.Name -eq "$($Run.Name)-baseline" }
		# The runs are limited by time: compare the batches for which both have results.
		$Batches = [Math]::Min($Run.Batches, $OldRun.Batches)
		$Compared = @(0..$Batches | Where-Object { $_ -lt $Batches -and $_ -notin $Run.Stopped -and $_ -notin $OldRun.Stopped })
		if (-not $Compared.Count) {
			$NotCompared += $Run.Name
			continue
		}
		$New = @{}; $Old = @{}
		foreach ($Pair in @(@($Run, $New), @($OldRun, $Old))) {
			foreach ($Line in Get-Content $Pair[0].Log) {
				if ($Line -match '^BAD (\d+) (\d+) (.*)' -and [int]$Matches[1] -in $Compared) { $Pair[1][$Matches[2]] = $Matches[3] }
			}
		}
		$OnlyNew = @($New.Keys | Where-Object { -not $Old.ContainsKey($_) } | Sort-Object)
		$OnlyOld = @($Old.Keys | Where-Object { -not $New.ContainsKey($_) })
		Write-Host "$($Run.Name): $($Compared.Count) batches compared, different in both builds $($New.Count - $OnlyNew.Count), only in the baseline $($OnlyOld.Count), only in the new build $($OnlyNew.Count)"
		if ($OnlyNew.Count) {
			$Failed = $true
			$OnlyNew | Select-Object -First 20 | ForEach-Object { Write-Host "  seed $_ $($New[$_])" }
		}
	}
} elseif ($Fpu) {
	Write-Host 'Some differences are expected here (see jitfuzz\README.md). Use -Baseline to find new ones.'
}

if ($Failed) {
	Write-Host 'FAILED' -ForegroundColor Red
	exit 1
}
if ($NotCompared) { Exit-Error "No batch of $($NotCompared -join ', ') could be compared with the baseline." }
if ($Fpu -and -not $Baseline) { Write-Host 'DONE' } else { Write-Host 'PASSED' -ForegroundColor Green }
exit 0
