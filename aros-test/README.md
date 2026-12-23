# aros-test: programs under AROS, JIT against interpreter

This test starts WinUAE with its built-in AROS ROM and runs the same Amiga
programs with the interpreter and with the Arm64 JIT. The results and a picture
of the screen must be the same. The interpreter is the reference.

[jitfuzz](../jitfuzz/README.md) tests single instructions much more thoroughly,
but without an operating system. This test finds errors that need one: several
tasks, interrupts, exceptions, self-modifying code, graphics and a restart.

No Amiga ROM or software is needed.

## Standard check

Run it after a change in `jit\arm` or after a merge from upstream. It needs a
WinUAE build in `out\` and Git for Windows, whose Perl runs the assembler:

```powershell
powershell -ExecutionPolicy Bypass -File aros-test\run-aros-test.ps1
```

It tests the 68020 and the 68040 and prints `PASSED` or `FAILED` after about 20
seconds, or a few minutes when the computer is busy with something else. A run
that does not finish within `-Timeout` seconds is an error. All processors:

```powershell
powershell -ExecutionPolicy Bypass -File aros-test\run-aros-test.ps1 -Cpu 68020,68030,68040,68060
```

`-Exe` tests another build. `-JitConfig` adds configuration lines to the runs
with the JIT, for example its other settings:

```powershell
powershell -ExecutionPolicy Bypass -File aros-test\run-aros-test.ps1 -JitConfig comp_trustbyte=indirect,comp_trustword=indirect,comp_trustlong=indirect,comp_trustnaddr=indirect
powershell -ExecutionPolicy Bypass -File aros-test\run-aros-test.ps1 -JitConfig comp_flushmode=hard,comp_constjump=false
```

The emulator windows stay minimised and close by themselves. The test uses its
own settings and does not change those of an installed WinUAE. Other
instances of WinUAE can run at the same time.

## What it runs

| Program | What it does |
|---|---|
| `reboot.s` | restarts the Amiga once, everything else runs after that |
| `calc.s` | CRC, sieve, sort, multiplication and division, self-modifying code, exceptions, FPU |
| `tasks.s` | a calculation in three tasks at once, then two tasks that keep numbers in FP0-FP7 |
| `fsave.s` | the type of the frame that `FSAVE` stores after different FPU instructions |
| `gfx.s` | lines, areas, text, copies and windows on a screen of its own; with the 68040 on a graphics card |

`asm68k.pl` is a small assembler for these programs. It only knows the
instructions that they use.

## Looking for an error

The results stay in `out\aros-test\`, which is not in git, with one folder for
every run:

- `hd\calc.txt`, `hd\tasks.txt`, `hd\fsave.txt`: the results that are compared
- `hd\time.txt`: time before and after parts of `calc.s` in 1/50 s, not compared
- `001.png`: the picture of the screen
- `winuaebootlog.txt`, `winuaelog.txt`: the logs of WinUAE, of the start and of the
  rest
- `amiga-tasks.txt`, `registers.txt`: tasks and CPU state, only of a run that
  did not finish

In `tasks.txt`, a result like `BAD00002` means that the number in FP2 changed
while a task was using it. `wrong` counts such results and must be 0, also with
the interpreter.

## What it does not test

Sound, disks, keyboard and mouse, the MMU, exact timing, a real Kickstart ROM
and real software.
