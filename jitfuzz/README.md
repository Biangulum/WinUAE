# jitfuzz: JIT against interpreter

`jitfuzz` checks the Arm64 JIT of this fork. It starts two copies of the same
WinUAE build, one with the interpreter and one with the JIT, runs the same
random 68k instruction sequences in both and compares the registers, condition
codes, exceptions, FPU registers and memory. The interpreter is the reference.

No Amiga ROM or software is needed. The tool makes its own small boot ROM.

## Standard check

Run it after a change in `jit\arm` or after a merge from upstream. It needs
Windows on Arm, Visual Studio with the ARM64 C++ build tools, and a WinUAE
build in `out\`:

```powershell
powershell -ExecutionPolicy Bypass -File jitfuzz\run-jitfuzz.ps1
```

The script builds the tool, tests the integer instructions on the 68020 and
the 68040, with and without loops, and prints `PASSED` or `FAILED`. It takes
about a minute. Any difference is an error. The tests are random, so another
run can find an error that this one missed; `-Seconds` gives it more time, and
`-Seed` repeats a run.

FPU instructions always give some differences (see below). Compare them with
those of an older build to find new errors:

```powershell
powershell -ExecutionPolicy Bypass -File jitfuzz\run-jitfuzz.ps1 -Fpu -Baseline C:\old\winuaearm64.exe
```

A hang or a crash of the tested build is always an error, also with `-Fpu`.

The reports of a run stay in `out\jitfuzz\`, which is not in git. The emulator
windows stay minimised and close by themselves.

## Looking for an error

`out\jitfuzz\jitfuzz.exe` can also be started directly; without options it
lists all of them. Some examples:

```powershell
# one kind of instruction, with a 68040 FPU, sorted by kind of difference
out\jitfuzz\jitfuzz.exe -exe out\winuaearm64.exe -fpu 68040 -only FCMP,FTST -summary

# given instructions: MOVEQ #1,D1 / ADD.L D1,D2 and a second sequence, SWAP D0
out\jitfuzz\jitfuzz.exe -exe out\winuaearm64.exe -seq "7201 D481;4840"
```

A report shows the shortened sequence, the first two iterations with different
results, their inputs and the changed memory:

```
--- seed 1000080 (11 instructions, shortened to 1)
  +000  87E0                               DIVS.W -(A0),D3
  iteration 1: CCR/EXC expected 00160000 got 00120000
```

"Expected" is the interpreter's result. In `CCR/EXC` the first half is the
CCR, the second half the number of the exception (0: none). Every test runs 16
times, each time with different inputs.

`-only` and `-skip` compare the start of the instruction as it is printed in a
report: `ADD` also means `ADDI`, `ADDA` and so on, `ADD.` only `ADD`.

## Differences that are expected with an FPU

The JIT calculates with 64-bit numbers and does not keep every detail of the
FPSR:

- the N and infinity bits of the FPSR after `FCMP`
- the exception bits of the FPSR (`FMOVE.L FPSR,Dn`)
- a NaN converted to an integer
- the last bit of some `FMOVECR` constants
- `FMOVEM.X` from memory that does not hold numbers

The script leaves `FMOVEM`, `FMOVECR` and `FMOVE.L FPSR` out for this reason.

## What it does not test

The MMU, self-modifying code, timing, the custom chips and real software.
