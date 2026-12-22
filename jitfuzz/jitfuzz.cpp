/*
 * jitfuzz - compares WinUAE's JIT with its interpreter
 *
 * Copyright 2026 Drazen Hudoletnjak
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
 * GNU General Public License for more details.
 *
 * Starts two copies of the same WinUAE build, one without and one with the
 * JIT, and runs the same random 68k instruction sequences in both. Registers,
 * condition codes, exceptions, FPU registers and memory must be the same
 * afterwards. A sequence that gives a difference is shortened to the
 * instructions that matter and printed with its inputs and results.
 *
 * No Amiga ROM or software is needed: the program makes its own small boot
 * ROM. It exchanges tests and results with the emulated machine by writing to
 * and reading from the RAM of the emulated machine inside the emulator's
 * process. See README.md for the usage.
 */
#include "m68kgen.h"
#include <algorithm>
#include <map>
#include <thread>
#include <windows.h>

// Memory map of the emulated machine: 128 MB of RAM (mbresmem) at BASE.
enum : u32 {
	ROM = 0xF80000,
	ROMSIZE = 0x80000,

	BASE = 0x08000000,
	MARKER = BASE,        // the ROM writes MAGIC here when it is ready
	REQUEST = BASE + 4,   // number of the batch to run, written by this program
	ACCEPTED = BASE + 8,  // number of the batch the ROM is running
	FINISHED = BASE + 12, // number of the last finished batch
	NTESTS = BASE + 16,   // number of tests in the batch

	VECTORS = BASE + 0x1000, // exception vectors

	VARS = BASE + 0x2000, // variables of the driver
	CURIN = VARS,         // address of the current input record
	CUROUT = VARS + 4,    // address of the current output record
	CODEPTR = VARS + 8,   // address of the current test's code
	TESTSLEFT = VARS + 12,
	ITERLEFT = VARS + 16,
	CURTEST = VARS + 20, // address of the current entry of TESTS
	SAVEDCCR = VARS + 24,
	EXCEPTION = VARS + 28,
	SAVEDREGS = VARS + 32, // D0-D7, A0-A7
	SAVEDSP = VARS + 100,
	SAVEDFPU = VARS + 128, // FP0-FP7 as doubles, FPSR

	DRIVER = BASE + 0x10000,
	STUBS = BASE + 0x18000,   // exception handlers
	TESTS = BASE + 0x20000,   // code addresses of the tests
	STACK = BASE + 0x70000,   // stack of the driver
	CODE = BASE + 0x100000,   // code of the tests
	INPUTS = BASE + 0x400000, // input records
	OUTPUTS = BASE + 0x900000,
	ARENAS = BASE + 0x1000000, // one memory area for every test
};

enum {
	MAGIC = 0x4A46555A,
	MAXTESTS = 800,    // tests in a batch
	MAXFPUTESTS = 400, // the same with FPU instructions
	CODESIZE = 1024,   // bytes of code for every test
	INSIZE = 200,      // bytes of an input record
	// output record in longs: D0-A7, CCR and exception number, FP0-FP7, FPSR, 2 unused
	OUT_CCR = 16,
	OUT_FP = 17,
	OUT_FPSR = 33,
	OUT_USED = 34,
	OUTLONGS = 36,
	OUTSIZE = OUTLONGS * 4,
};

enum Result { SAME, DIFFERENT, HANG, DIED };

struct Options {
	std::wstring exe, work = L"jitfuzz-work";
	int cpu = 68040, fpu = 0;
	u64 seed = 1;
	int seconds = 20;
	u64 batches = 0; // 0: no limit
	int reports = 20;
	bool list = false, summary = false;
	std::vector<std::vector<Insn>> sequences;
	GenOptions gen;
};

static Options opt;
static HANDLE job;
static u32 testExit; // the tests jump to this address in the driver
static bool quiet;   // no message for every hang while a test is being shortened

static void put32(u8 *p, u32 v) {
	p[0] = v >> 24;
	p[1] = v >> 16;
	p[2] = v >> 8;
	p[3] = (u8)v;
}

static u32 get32(const u8 *p) {
	return p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3];
}

static u64 get64(const u8 *p) {
	return (u64)get32(p) << 32 | get32(p + 4);
}

static void putDouble(u8 *p, double d) {
	u64 q;
	memcpy(&q, &d, 8);
	put32(p, q >> 32);
	put32(p + 4, (u32)q);
}

static void putFloat(u8 *p, float f) {
	u32 v;
	memcpy(&v, &f, 4);
	put32(p, v);
}

// ---------------------------------------------------------------------------
// 68k side: boot ROM, driver and exception handlers
// ---------------------------------------------------------------------------

struct Code {
	std::vector<u8> b;
	u32 org;
	Code(u32 o) : org(o) {}
	u32 pc() { return org + (u32)b.size(); }
	void w(u32 x) {
		b.push_back(x >> 8);
		b.push_back((u8)x);
	}
	void l(u32 x) {
		w(x >> 16);
		w(x & 0xffff);
	}
	void op(u32 opcode, u32 a) { // opcode with one long operand
		w(opcode);
		l(a);
	}
	void op(u32 opcode, u32 a, u32 b) {
		w(opcode);
		l(a);
		l(b);
	}
	void branch(u32 opcode, u32 to) { // Bcc.W or DBcc
		w(opcode);
		w((u16)(to - pc()));
	}
};

// Opcodes with absolute long addresses
enum {
	MOVEL_IMM_ABS = 0x23FC, // MOVE.L #x,y
	MOVEL_ABS_ABS = 0x23F9, // MOVE.L x,y
	MOVEW_ABS_A1 = 0x32F9,  // MOVE.W x,(A1)+
	MOVEM_ALL_ABS = 0x48F9, // MOVEM.L regs,x (register mask follows the opcode)
	BNE = 0x6600,
	BEQ = 0x6700,
	BRA = 0x6000,
	DBF_D0 = 0x51C8,
};

static void saveRegs(Code &a) {
	a.w(MOVEM_ALL_ABS); // MOVEM.L D0-A7,SAVEDREGS
	a.w(0xFFFF);
	a.l(SAVEDREGS);
}

static void clearFpcr(Code &a) {
	a.w(0xF23C); // FMOVE.L #0,FPCR
	a.w(0x9000);
	a.l(0);
}

// Waits for a batch, calls the driver, reports the batch as finished.
static std::vector<u8> makeRom() {
	Code a(ROM);
	a.l(STACK); // reset vectors: stack pointer, start address
	a.l(ROM + 0x10);
	a.l(0);
	a.l(0);
	a.w(0x46FC); // MOVE #$2700,SR
	a.w(0x2700);
	a.w(0x13FC); // MOVE.B #3,$BFE201 (CIA port directions)
	a.w(3);
	a.l(0xBFE201);
	a.w(0x13FC); // MOVE.B #2,$BFE001 (ROM overlay off)
	a.w(2);
	a.l(0xBFE001);
	for (u32 reg : {0xDFF09Au, 0xDFF09Cu, 0xDFF096u}) { // MOVE.W #$7FFF,INTENA/INTREQ/DMACON
		a.w(0x33FC);
		a.w(0x7FFF);
		a.l(reg);
	}
	a.op(0x203C, VECTORS); // MOVE.L #VECTORS,D0
	a.w(0x4E7B);           // MOVEC D0,VBR
	a.w(0x0801);
	a.op(0x203C, opt.cpu >= 68040 ? 0x80008000u : 9u); // caches on
	a.w(0x4E7B);                                       // MOVEC D0,CACR
	a.w(0x0002);
	a.op(MOVEL_IMM_ABS, MAGIC, MARKER);

	u32 loop = a.pc();
	a.op(0x2039, REQUEST);  // MOVE.L REQUEST,D0
	a.op(0xB0B9, ACCEPTED); // CMP.L ACCEPTED,D0
	a.branch(BEQ, loop);
	a.op(0x23C0, ACCEPTED); // MOVE.L D0,ACCEPTED
	// The code of the tests is new: flush the caches, which makes the JIT drop its translations.
	if (opt.cpu >= 68040)
		a.w(0xF4F8); // CPUSHA BC
	else {
		a.w(0x7209); // MOVEQ #9,D1
		a.w(0x4E7B); // MOVEC D1,CACR
		a.w(0x1002);
	}
	a.op(0x4EB9, DRIVER); // JSR DRIVER
	a.op(MOVEL_ABS_ABS, ACCEPTED, FINISHED);
	a.branch(BRA, loop);
	a.b.resize(ROMSIZE, 0);
	return a.b;
}

// Runs NTESTS tests NIT times each: loads the registers from the input record,
// jumps to the test, and stores the registers to the output record.
static std::vector<u8> makeDriver() {
	Code a(DRIVER);
	a.op(MOVEL_IMM_ABS, INPUTS, CURIN);
	a.op(MOVEL_IMM_ABS, OUTPUTS, CUROUT);
	a.op(MOVEL_IMM_ABS, TESTS, CURTEST);
	a.op(MOVEL_ABS_ABS, NTESTS, TESTSLEFT);
	a.op(0x23CF, SAVEDSP); // MOVE.L A7,SAVEDSP

	u32 nextTest = a.pc();
	a.op(0x2079, CURTEST); // MOVEA.L CURTEST,A0
	a.op(0x23D8, CODEPTR); // MOVE.L (A0)+,CODEPTR
	a.op(0x23C8, CURTEST); // MOVE.L A0,CURTEST
	a.op(MOVEL_IMM_ABS, NIT, ITERLEFT);

	u32 nextIteration = a.pc();
	a.op(0x42B9, EXCEPTION); // CLR.L EXCEPTION
	a.op(0x2E79, CURIN);     // MOVEA.L CURIN,A7
	if (opt.fpu) {
		clearFpcr(a);
		for (int i = 0; i < 8; i++) { // FMOVE.D (A7)+,FPi
			a.w(0xF21F);
			a.w(0x5400 | i << 7);
		}
	}
	a.w(0x44DF); // MOVE (A7)+,CCR
	a.w(0x4CDF); // MOVEM.L (A7)+,D0-A6
	a.w(0x7FFF);
	a.w(0x2E57); // MOVEA.L (A7),A7
	a.w(0x4EF0); // JMP ([CODEPTR])
	a.w(0x01F1);
	a.l(CODEPTR);

	testExit = a.pc();
	a.op(0x42F9, SAVEDCCR); // MOVE CCR,SAVEDCCR
	saveRegs(a);
	u32 afterException = a.pc();
	if (opt.fpu) {
		a.w(0xF239); // FMOVE.L FPSR,SAVEDFPU+64
		a.w(0xA800);
		a.l(SAVEDFPU + 64);
		clearFpcr(a);
		for (int i = 0; i < 8; i++) { // FMOVE.D FPi,SAVEDFPU+i*8
			a.w(0xF239);
			a.w(0x7400 | i << 7);
			a.l(SAVEDFPU + i * 8);
		}
	}
	a.op(0x2E79, SAVEDSP);   // MOVEA.L SAVEDSP,A7
	a.op(0x2279, CUROUT);    // MOVEA.L CUROUT,A1
	a.op(0x41F9, SAVEDREGS); // LEA SAVEDREGS,A0
	a.w(0x700F);             // MOVEQ #15,D0
	u32 copy = a.pc();
	a.w(0x22D8); // MOVE.L (A0)+,(A1)+
	a.branch(DBF_D0, copy);
	a.op(MOVEW_ABS_A1, SAVEDCCR);
	a.op(MOVEW_ABS_A1, EXCEPTION + 2);
	if (opt.fpu) {
		a.op(0x41F9, SAVEDFPU); // LEA SAVEDFPU,A0
		a.w(0x7010);            // MOVEQ #16,D0
		copy = a.pc();
		a.w(0x22D8); // MOVE.L (A0)+,(A1)+
		a.branch(DBF_D0, copy);
	} else {
		a.w(0x43E9); // LEA 17*4(A1),A1
		a.w((OUT_USED - OUT_FP) * 4);
	}
	a.w(0x43E9); // LEA 2*4(A1),A1
	a.w((OUTLONGS - OUT_USED) * 4);
	a.op(0x23C9, CUROUT);        // MOVE.L A1,CUROUT
	a.op(0x06B9, INSIZE, CURIN); // ADDI.L #INSIZE,CURIN
	a.op(0x53B9, ITERLEFT);      // SUBQ.L #1,ITERLEFT
	a.branch(BNE, nextIteration);
	a.op(0x53B9, TESTSLEFT); // SUBQ.L #1,TESTSLEFT
	a.branch(BNE, nextTest);
	a.w(0x4E75); // RTS
	a.b.resize(STUBS - DRIVER, 0);

	// One handler for every exception: it saves the registers and the CCR of the stack frame and ends the iteration.
	Code s(STUBS);
	std::vector<u32> handler;
	for (int v = 0; v < 64; v++) {
		handler.push_back(s.pc());
		saveRegs(s);
		s.op(MOVEL_IMM_ABS, v, EXCEPTION);
		s.op(0x33D7, SAVEDCCR);       // MOVE.W (A7),SAVEDCCR
		s.op(0x4EF9, afterException); // JMP
	}
	a.b.insert(a.b.end(), s.b.begin(), s.b.end());

	// The vector table comes last; Emulator::start() writes it to VECTORS.
	Code t(0);
	for (int v = 0; v < 256; v++)
		t.l(handler[v < 64 ? v : 63]);
	a.b.insert(a.b.end(), t.b.begin(), t.b.end());
	return a.b;
}

// ---------------------------------------------------------------------------
// A batch of tests with its inputs
// ---------------------------------------------------------------------------

struct Batch {
	int n = 0;
	std::vector<u8> tests, code, in, arenas;
	Batch(const std::vector<Test> &ts);
};

// fills the arena of a test with patterns, some floating point numbers and addresses for the memory indirect modes
static void fillArena(Rng &r, u8 *p, u32 addr) {
	for (int k = 0; k < ARENA; k += 4)
		put32(p + k, (k & 64) ? r.bits() : pattern(r));
	if (opt.fpu)
		for (int k = 0x3000; k < 0x5000; k += 8)
			if (r.percent(60)) {
				double d;
				if (r.percent(50))
					d = (double)r.range(-1000, 1000) / (1 << r.below(8));
				else
					d = (double)(s32)r.bits() * (r.percent(50) ? 1e-5 : 1e5);
				if (r.percent(50))
					putDouble(p + k, d);
				else {
					putFloat(p + k, (float)d);
					putFloat(p + k + 4, (float)r.range(-9, 9));
				}
			}
	for (int k = 0; k < 16; k++)
		put32(p + k * 4, addr + ACENTER + r.range(-0x100, 0x100));
}

static double randomDouble(Rng &r, int reg) {
	switch (r.below(8)) {
	case 0:
		return 0;
	case 1:
		return -0.0;
	case 2:
		return (double)r.range(-5, 5);
	case 3:
		return 1.0 / 3 * (s32)r.bits();
	case 4:
		return (double)(s32)r.bits();
	case 5: { // sometimes an infinity
		u64 q = (u64)(r.percent(50) ? 0x7ff : 0xfff) << 52;
		double d;
		memcpy(&d, &q, 8);
		return r.percent(70) ? 0.1 * reg : d;
	}
	default:
		return (double)r.range(-100000, 100000) / 997.0;
	}
}

// input record: FP0-FP7 (only with an FPU), CCR, D0-D7, A0-A7; the driver pops it in this order
static void fillInput(Rng &r, u8 *p, u32 arena) {
	if (opt.fpu)
		for (int k = 0; k < 8; k++, p += 8)
			putDouble(p, randomDouble(r, k));
	p[0] = 0;
	p[1] = r.below(32);
	p += 2;
	for (int k = 0; k < 8; k++, p += 4)
		put32(p, k < 6 ? pattern(r) : (u32)r.range(-0x1ff, 0x1ff));
	for (int k = 0; k < 4; k++, p += 4) {
		int o = r.range(-0x100, 0x100);
		if (r.percent(75))
			o &= ~3;
		put32(p, arena + ACENTER + o);
	}
	put32(p, (u32)r.range(-0x1ff, 0x1ff));
	p += 4;
	for (int k = 0; k < 2; k++, p += 4)
		put32(p, pattern(r));
	int o = r.range(-0x40, 0x40);
	put32(p, arena + ACENTER + (r.percent(90) ? o & ~3 : o));
}

Batch::Batch(const std::vector<Test> &ts) : n((int)ts.size()) {
	tests.assign(n * 4, 0);
	code.assign(n * CODESIZE, 0);
	in.assign((size_t)n * NIT * INSIZE, 0);
	arenas.resize((size_t)n * ARENA);
	for (int i = 0; i < n; i++) {
		put32(&tests[i * 4], CODE + i * CODESIZE);
		assemble(ts[i], testExit, &code[i * CODESIZE], 0);
		u32 arena = ARENAS + i * ARENA;
		Rng r(ts[i].seed ^ 0xABCDEF);
		fillArena(r, &arenas[(size_t)i * ARENA], arena);
		for (int it = 0; it < NIT; it++)
			fillInput(r, &in[((size_t)i * NIT + it) * INSIZE], arena);
	}
}

// ---------------------------------------------------------------------------
// The two emulators
// ---------------------------------------------------------------------------

static bool writeFile(const std::wstring &name, const void *data, size_t size) {
	FILE *f = _wfopen(name.c_str(), L"wb");
	bool ok = f && fwrite(data, 1, size, f) == size;
	if (f)
		fclose(f);
	if (!ok)
		printf("cannot write %ls\n", name.c_str());
	return ok;
}

struct Emulator {
	const char *name;
	bool jit;
	std::wstring dir, exe;
	PROCESS_INFORMATION pi{};
	u8 *ram = 0; // address of the emulated RAM in the emulator's process
	u32 request = 0;
	int restarts = 0;
	std::vector<u8> driver;
	std::vector<u8> out, arenas; // results of the last batch

	Emulator(const char *n, bool j) : name(n), jit(j) {}

	// makes a folder with a copy of WinUAE, its settings, the configuration and the ROM
	bool prepare() {
		dir = opt.work + L"\\" + (jit ? L"jit" : L"interpreter");
		CreateDirectoryW(dir.c_str(), 0);
		exe = dir + L"\\" + opt.exe.substr(opt.exe.find_last_of(L"\\/") + 1);
		if (!CopyFileW(opt.exe.c_str(), exe.c_str(), FALSE)) {
			printf("cannot copy %ls to %ls (error %lu)\n", opt.exe.c_str(), exe.c_str(), GetLastError());
			return false;
		}
		std::string cfg = "use_gui=no\n"
						  "win32.logfile=false\n"
						  "win32.active_pause=false\n"
						  "win32.inactive_pause=false\n"
						  "win32.inactive_priority=0\n"
						  "win32.iconified_pause=false\n"
						  "win32.iconified_nosound=true\n"
						  "win32.iconified_priority=0\n"
						  "sound_output=none\n"
						  "nr_floppies=0\n"
						  "floppy0type=-1\n"
						  "chipset=aga\n"
						  "chipmem_size=4\n"
						  "bogomem_size=0\n"
						  "mbresmem_size=128\n"
						  "kickstart_rom_file=test.rom\n"
						  "mmu_model=0\n"
						  "cpu_speed=max\n"
						  "cpu_compatible=false\n"
						  "cpu_24bit_addressing=false\n"
						  "cycle_exact=false\n"
						  "fpu_strict=true\n"
						  "comp_trustbyte=direct\n"
						  "comp_trustword=direct\n"
						  "comp_trustlong=direct\n"
						  "comp_trustnaddr=direct\n"
						  "comp_nf=true\n"
						  "comp_constjump=true\n"
						  "comp_flushmode=soft\n"
						  "gfx_width=720\n"
						  "gfx_height=568\n"
						  "gfx_fullscreen_amiga=false\n"
						  "gfx_api=directdraw\n"
						  "gfx_api_options=software\n"
						  "warp=true\n";
		cfg += fmt("cpu_model=%d\nfpu_model=%d\n", opt.cpu, opt.fpu);
		cfg += fmt("cachesize=%d\ncompfpu=%s\n", jit ? 16384 : 0, jit && opt.fpu ? "true" : "false");
		std::vector<u8> rom = makeRom();
		driver = makeDriver();
		return writeFile(dir + L"\\test.uae", cfg.data(), cfg.size()) &&
		       writeFile(dir + L"\\test.rom", rom.data(), rom.size());
	}

	bool start() {
		// Portable mode settings that keep the first start from showing messages: a version newer than any build
		// and a list of known ROMs (no ROM scan), and the value that turns the beta message off.
		static const char ini[] = "[WinUAE]\r\n"
								  "Beta_Just_Shut_Up=68010\r\n"
								  "PathMode=WinUAE\r\n"
								  "RelativePaths=1\r\n"
								  "ROMCheckVersion=WinUAE 99.0.0\r\n"
								  "Version=WinUAE 99.0.0\r\n"
								  "\r\n"
								  "[DetectedROMs]\r\n"
								  "ROM_087=:NOROM\r\n";
		if (!writeFile(dir + L"\\winuae.ini", ini, sizeof ini - 1))
			return false;
		std::wstring cmd = L"\"" + exe + L"\" -portable -f \"" + dir + L"\\test.uae\" -s use_gui=no";
		STARTUPINFOW si{sizeof si};
		si.dwFlags = STARTF_USESHOWWINDOW;
		si.wShowWindow = SW_SHOWMINNOACTIVE;
		if (!CreateProcessW(exe.c_str(), &cmd[0], 0, 0, FALSE, CREATE_SUSPENDED, 0, dir.c_str(), &si, &pi)) {
			printf("cannot start %ls (error %lu)\n", exe.c_str(), GetLastError());
			return false;
		}
		AssignProcessToJobObject(job, pi.hProcess);
		// Windows slows minimised programs down unless they opt out.
		PROCESS_POWER_THROTTLING_STATE ps{};
		ps.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
		ps.ControlMask = PROCESS_POWER_THROTTLING_EXECUTION_SPEED | PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION;
		SetProcessInformation(pi.hProcess, ProcessPowerThrottling, &ps, sizeof ps);
		ResumeThread(pi.hThread);

		request = 0;
		ram = 0;
		ULONGLONG t0 = GetTickCount64();
		while (!(ram = findRam())) {
			if (GetTickCount64() - t0 > 20000 || WaitForSingleObject(pi.hProcess, 50) == WAIT_OBJECT_0) {
				printf("%s: the emulator did not get ready\n", name);
				stop();
				return false;
			}
		}
		size_t code = driver.size() - 1024;
		return write(DRIVER, driver.data(), code) && write(VECTORS, &driver[code], 1024);
	}

	bool startOrRetry() { return start() || start(); }

	void stop() {
		if (!pi.hProcess)
			return;
		TerminateProcess(pi.hProcess, 0);
		WaitForSingleObject(pi.hProcess, 5000);
		CloseHandle(pi.hProcess);
		CloseHandle(pi.hThread);
		pi = {};
	}

	// looks for the marker that the ROM writes to the start of the RAM
	u8 *findRam() {
		MEMORY_BASIC_INFORMATION m;
		for (u8 *p = 0; VirtualQueryEx(pi.hProcess, p, &m, sizeof m); p = (u8 *)m.BaseAddress + m.RegionSize) {
			if (m.State != MEM_COMMIT || m.Type != MEM_PRIVATE || m.RegionSize < 0x1000000 ||
			    (m.Protect & (PAGE_NOACCESS | PAGE_GUARD)))
				continue;
			for (size_t o = 0; o < m.RegionSize; o += 0x10000) {
				u8 b[4];
				u8 *q = (u8 *)m.BaseAddress + o;
				if (ReadProcessMemory(pi.hProcess, q, b, 4, 0) && get32(b) == MAGIC)
					return q;
			}
		}
		return 0;
	}

	// amount of code the emulator has generated: the used part of its private executable memory
	size_t generatedCode() {
		size_t used = 0;
		MEMORY_BASIC_INFORMATION m;
		for (u8 *p = 0; VirtualQueryEx(pi.hProcess, p, &m, sizeof m); p = (u8 *)m.BaseAddress + m.RegionSize) {
			if (m.State != MEM_COMMIT || m.Type != MEM_PRIVATE ||
			    !(m.Protect & (PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE)))
				continue;
			std::vector<u32> d(m.RegionSize / 4);
			SIZE_T n = 0;
			ReadProcessMemory(pi.hProcess, m.BaseAddress, d.data(), d.size() * 4, &n);
			for (size_t i = 0; i < n / 4; i++)
				used += d[i] ? 4 : 0;
		}
		return used;
	}

	bool write(u32 a, const void *d, size_t n) { return WriteProcessMemory(pi.hProcess, ram + (a - BASE), d, n, 0); }
	bool read(u32 a, void *d, size_t n) { return ReadProcessMemory(pi.hProcess, ram + (a - BASE), d, n, 0); }

	Result run(const Batch &b, int timeout) {
		u8 v[4];
		put32(v, b.n);
		bool ok = write(NTESTS, v, 4) && write(TESTS, b.tests.data(), b.tests.size()) &&
		          write(CODE, b.code.data(), b.code.size()) && write(INPUTS, b.in.data(), b.in.size()) &&
		          write(ARENAS, b.arenas.data(), b.arenas.size());
		put32(v, ++request);
		if (!ok || !write(REQUEST, v, 4))
			return DIED;
		ULONGLONG t0 = GetTickCount64();
		for (;;) {
			if (!read(FINISHED, v, 4))
				return DIED;
			if (get32(v) == request)
				break;
			if (GetTickCount64() - t0 > (ULONGLONG)timeout)
				return HANG;
			if (WaitForSingleObject(pi.hProcess, 1) == WAIT_OBJECT_0)
				return DIED;
		}
		out.resize((size_t)b.n * NIT * OUTSIZE);
		arenas.resize((size_t)b.n * ARENA);
		if (!read(OUTPUTS, out.data(), out.size()) || !read(ARENAS, arenas.data(), arenas.size()))
			return DIED;
		if (opt.fpu) // compare only the condition codes of the FPSR
			for (size_t o = 0; o < out.size(); o += OUTSIZE)
				put32(&out[o + OUT_FPSR * 4], get32(&out[o + OUT_FPSR * 4]) & 0x0f000000);
		return SAME;
	}

	const u8 *record(int test, int it) const { return &out[((size_t)test * NIT + it) * OUTSIZE]; }
};

static Emulator ref("interpreter", false), dut("JIT", true); // the reference and the emulator under test

static void quit(int code) {
	ref.stop();
	dut.stop();
	exit(code);
}

// Runs the tests in both emulators; bad gets the numbers of the tests with different results.
static Result runTests(const std::vector<Test> &ts, std::vector<int> &bad, int timeout = 10000) {
	bad.clear();
	Batch b(ts);
	Result rr, rd;
	std::thread t([&] { rr = ref.run(b, timeout); });
	rd = dut.run(b, timeout);
	t.join();
	Result r = SAME;
	for (auto x : {std::make_pair(&ref, rr), std::make_pair(&dut, rd)}) {
		if (x.second == SAME)
			continue;
		if (!quiet)
			printf("  [%s: %s]\n", x.first->name, x.second == HANG ? "hang" : "crash");
		x.first->stop();
		x.first->restarts++;
		if (!x.first->startOrRetry())
			quit(2);
		r = x.second;
	}
	if (r != SAME)
		return r;
	for (int i = 0; i < b.n; i++)
		if (memcmp(ref.record(i, 0), dut.record(i, 0), NIT * OUTSIZE) ||
		    memcmp(&ref.arenas[(size_t)i * ARENA], &dut.arenas[(size_t)i * ARENA], ARENA))
			bad.push_back(i);
	return bad.empty() ? SAME : DIFFERENT;
}

// ---------------------------------------------------------------------------
// Reports
// ---------------------------------------------------------------------------

static std::string mnemonic(const std::string &t) {
	return t.substr(0, t.find(' '));
}

// generates the test of a seed; the code depends on the place in the batch because it contains arena addresses
static Test makeTest(u64 seed, int slot) {
	Test t;
	t.seed = seed;
	Rng length(seed);
	Gen g(seed ^ 0x55, ARENAS + slot * ARENA, opt.cpu, opt.fpu, opt.gen);
	g.gen(t, 1 + length.below(14));
	return t;
}

static std::vector<Test> makeTests(const std::vector<u64> &seeds) {
	std::vector<Test> ts;
	for (size_t i = 0; i < seeds.size(); i++)
		ts.push_back(makeTest(seeds[i], (int)i));
	return ts;
}

static bool fails(const Test &t) {
	std::vector<int> bad;
	bool before = quiet;
	quiet = true;
	bool f = runTests({t}, bad, 3000) != SAME || runTests({t}, bad, 3000) != SAME;
	quiet = before;
	return f;
}

// removes every instruction (or group) that is not needed for the difference
static Test minimise(Test t) {
	for (bool changed = true; changed;) {
		changed = false;
		std::vector<int> groups;
		for (auto &i : t.v)
			if (std::find(groups.begin(), groups.end(), i.grp) == groups.end())
				groups.push_back(i.grp);
		for (size_t q = groups.size(); q-- > 0;) {
			Test c = t;
			c.v.clear();
			for (auto &i : t.v)
				if (i.grp != groups[q])
					c.v.push_back(i);
			if (!c.v.empty() && fails(c)) {
				t = c;
				changed = true;
			}
		}
	}
	return t;
}

static std::string resultName(int q) {
	if (q < 16)
		return fmt("%c%d", q < 8 ? 'D' : 'A', q & 7);
	if (q == OUT_CCR)
		return "CCR/EXC";
	if (q == OUT_FPSR)
		return "FPSR";
	return fmt("FP%d%c", (q - OUT_FP) / 2, (q - OUT_FP) & 1 ? 'l' : 'h');
}

// prints a test and its first differences
static void report(const Test &t) {
	std::vector<u8> code(CODESIZE);
	std::string text;
	assemble(t, testExit, code.data(), &text);
	printf("%s", text.c_str());
	std::vector<int> bad;
	Result r = runTests({t}, bad, 3000);
	if (r != DIFFERENT) {
		printf("  -> %s\n", r == SAME ? "not reproduced alone" : r == HANG ? "hang" : "crash");
		return;
	}
	Batch b({t});
	int count = 0;
	for (int it = 0; it < NIT; it++) {
		const u8 *x = ref.record(0, it), *y = dut.record(0, it);
		if (!memcmp(x, y, OUTSIZE) || count++ >= 2)
			continue;
		printf("  iteration %d:", it);
		for (int q = 0; q < OUT_USED; q++)
			if (get32(x + q * 4) != get32(y + q * 4))
				printf(" %s expected %08X got %08X", resultName(q).c_str(), get32(x + q * 4), get32(y + q * 4));
		const u8 *in = &b.in[it * INSIZE];
		if (opt.fpu) {
			printf("\n    in FP");
			for (int q = 0; q < 8; q++, in += 8) {
				u64 z = get64(in);
				double d;
				memcpy(&d, &z, 8);
				printf(" %.17g", d);
			}
		}
		printf("\n    in CCR %02X D", in[1]);
		for (int q = 0; q < 16; q++)
			printf("%s %08X", q == 8 ? " A" : "", get32(in + 2 + q * 4));
		printf("\n");
	}
	int longs = 0;
	for (int q = 0; q < ARENA; q += 4) {
		u32 e = get32(&ref.arenas[q]), g = get32(&dut.arenas[q]);
		if (e != g && longs++ < 4)
			printf("  memory %08X expected %08X got %08X\n", ARENAS + q, e, g);
	}
	printf("  %d of %d iterations and %d longs of memory differ\n", count, NIT, longs);
}

static const char *fpDifference(u64 e, u64 g) {
	double x, y;
	memcpy(&x, &e, 8);
	memcpy(&y, &g, 8);
	bool nx = x != x, ny = y != y;
	if (nx || ny)
		return nx && ny ? "NaN bits" : nx ? "NaN expected" : "NaN got";
	if (x == y)
		return "sign of zero";
	bool ix = x - x != 0, iy = y - y != 0;
	if (ix || iy)
		return ix && iy ? "sign of infinity" : "infinity";
	if ((e ^ g) >> 63)
		return "sign";
	u64 d = e > g ? e - g : g - e;
	return d == 1 ? "last bit" : d <= 4 ? "last bits" : d < (1ull << 30) ? "rounding" : "value";
}

struct Kind {
	int count = 0;
	std::string example;
};
static std::map<std::string, Kind> kinds;

// -summary: counts the differences of a one-instruction test by what is different
static void countKinds(const Test &t, int slot) {
	const std::string &text = t.v[0].t;
	bool found = false;
	for (int it = 0; it < NIT; it++) {
		const u8 *x = ref.record(slot, it), *y = dut.record(slot, it);
		if (!memcmp(x, y, OUTSIZE))
			continue;
		found = true;
		std::string key = mnemonic(text) + ":", detail;
		u32 e = get32(x + OUT_CCR * 4), g = get32(y + OUT_CCR * 4);
		if ((e | g) & 0xffff)
			key += fmt(" exception %d/%d", e & 0xffff, g & 0xffff);
		for (int q = 0; q < 16; q += 8)
			if (memcmp(x + q * 4, y + q * 4, 32))
				key += q ? " An" : " Dn";
		if (((e ^ g) >> 16) & 0x1f) {
			key += " CCR ";
			for (int q = 4; q >= 0; q--)
				if ((e ^ g) >> (16 + q) & 1)
					key += "CVZNX"[q];
			detail += fmt("  CCR expected %02X got %02X", e >> 16 & 0x1f, g >> 16 & 0x1f);
		}
		if (opt.fpu) {
			bool first = true;
			for (int q = 0; q < 8; q++) {
				u64 a = get64(x + (OUT_FP + q * 2) * 4), b = get64(y + (OUT_FP + q * 2) * 4);
				if (a == b)
					continue;
				if (first)
					key += std::string(" FPn ") + fpDifference(a, b);
				first = false;
				detail += fmt("  FP%d expected %016llX got %016llX", q, a, b);
			}
			u32 f = (get32(x + OUT_FPSR * 4) ^ get32(y + OUT_FPSR * 4)) >> 24;
			if (f) {
				static const char *bit[] = {" NaN", " I", " Z", " N"};
				key += " FPSR";
				for (int q = 3; q >= 0; q--)
					if (f >> q & 1)
						key += bit[q];
			}
		}
		if (!kinds[key].count++)
			kinds[key].example = text + detail;
	}
	if (!found && !kinds[mnemonic(text) + ": memory"].count++)
		kinds[mnemonic(text) + ": memory"].example = text;
}

// A batch hung or crashed: finds the test that does it.
static void bisect(std::vector<u64> seeds) {
	std::vector<int> bad;
	quiet = true;
	while (seeds.size() > 1) {
		std::vector<u64> a(seeds.begin(), seeds.begin() + seeds.size() / 2),
			b(seeds.begin() + seeds.size() / 2, seeds.end());
		if (runTests(makeTests(a), bad, 5000) >= HANG)
			seeds = a;
		else if (runTests(makeTests(b), bad, 5000) >= HANG)
			seeds = b;
		else {
			quiet = false;
			printf("  only in a batch of %zu tests\n", seeds.size());
			return;
		}
	}
	printf("--- seed %llu\n", seeds[0]);
	quiet = false;
	report(minimise(makeTest(seeds[0], 0)));
}

// ---------------------------------------------------------------------------
// Command line
// ---------------------------------------------------------------------------

static void usage() {
	printf("jitfuzz -exe <WinUAE executable> [options]\n"
	       "  -cpu <model>      68020, 68030, 68040 (default) or 68060\n"
	       "  -fpu <model>      0 (none, default), 68882, 68040 or 68060\n"
	       "  -seed <number>    start of the random tests (default 1)\n"
	       "  -seconds <n>      run time (default 20)\n"
	       "  -batches <n>      stop after n batches\n"
	       "  -work <folder>    folder for the emulator copies (default jitfuzz-work)\n"
	       "  -only <list>      test single instructions that start with one of these, e.g. ADD.,ROXL,FCMP\n"
	       "  -skip <list>      leave out instructions that start with one of these\n"
	       "  -single           test single instructions (with an FPU: FPU instructions)\n"
	       "  -loop             put every test into a loop\n"
	       "  -reports <n>      number of differences to print in detail (default 20)\n"
	       "  -summary          with -only or -single: count the kinds of differences instead\n"
	       "  -list             print the seeds of the tests with differences instead\n"
	       "  -seq <opcodes>    test these sequences, e.g. \"D081 4840;E388\"\n"
	       "Exit code: 0 no differences, 1 differences, 2 the test could not run\n");
}

static std::vector<std::string> split(const std::string &s, char sep) {
	std::vector<std::string> v;
	std::string w;
	for (char c : s + sep) {
		if (c != sep)
			w += c;
		else if (w.size()) {
			v.push_back(w);
			w.clear();
		}
	}
	return v;
}

// instructions in hexadecimal, separated by spaces; sequences separated by semicolons
static bool parseSequences(const std::string &s) {
	for (auto &seq : split(s, ';')) {
		std::vector<Insn> v;
		for (auto &w : split(seq, ' ')) {
			if (w.size() % 4 || w.size() > 4 * 16 || w.find_first_not_of("0123456789abcdefABCDEF") != std::string::npos)
				return false;
			Insn i;
			for (size_t k = 0; k < w.size(); k += 4)
				i.w[i.n++] = (u16)strtoul(w.substr(k, 4).c_str(), 0, 16);
			i.t = "";
			i.id = i.grp = (int)v.size() + 1;
			v.push_back(i);
		}
		if (v.empty() || v.size() > 40)
			return false;
		opt.sequences.push_back(v);
	}
	return !opt.sequences.empty();
}

static bool parseOptions(int argc, wchar_t **argv) {
	for (int i = 1; i < argc; i++) {
		std::wstring a = argv[i];
		if (a == L"-list")
			opt.list = true;
		else if (a == L"-summary")
			opt.summary = true;
		else if (a == L"-single")
			opt.gen.single = true;
		else if (a == L"-loop")
			opt.gen.loop = true;
		else if (i + 1 >= argc)
			return false;
		else {
			std::wstring w = argv[++i];
			std::string s;
			for (wchar_t c : w)
				s += (char)c;
			int n = atoi(s.c_str());
			if (a == L"-exe")
				opt.exe = w;
			else if (a == L"-work")
				opt.work = w;
			else if (a == L"-cpu")
				opt.cpu = n;
			else if (a == L"-fpu")
				opt.fpu = n;
			else if (a == L"-seed")
				opt.seed = strtoull(s.c_str(), 0, 0);
			else if (a == L"-seconds")
				opt.seconds = n;
			else if (a == L"-batches")
				opt.batches = n;
			else if (a == L"-reports")
				opt.reports = n;
			else if (a == L"-only")
				opt.gen.only = split(s, ',');
			else if (a == L"-skip")
				opt.gen.skip = split(s, ',');
			else if (a != L"-seq" || !parseSequences(s))
				return false;
		}
	}
	if (opt.summary && !opt.gen.single && opt.gen.only.empty())
		return false;
	if (opt.cpu < 68020 || opt.exe.empty())
		return false;
	wchar_t full[1024];
	if (!GetFullPathNameW(opt.exe.c_str(), 1024, full, 0))
		return false;
	opt.exe = full;
	if (!GetFullPathNameW(opt.work.c_str(), 1024, full, 0))
		return false;
	opt.work = full;
	return true;
}

int wmain(int argc, wchar_t **argv) {
	setvbuf(stdout, 0, _IONBF, 0);
	if (!parseOptions(argc, argv)) {
		usage();
		return 2;
	}
	// The emulators end with this program, however it ends.
	job = CreateJobObjectW(0, 0);
	JOBOBJECT_EXTENDED_LIMIT_INFORMATION limit{};
	limit.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
	SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limit, sizeof limit);

	CreateDirectoryW(opt.work.c_str(), 0);
	if (!ref.prepare() || !dut.prepare() || !ref.startOrRetry() || !dut.startOrRetry())
		quit(2);
	printf("cpu %d fpu %d seed %llu\n", opt.cpu, opt.fpu, opt.seed);

	ULONGLONG t0 = GetTickCount64();
	u64 batch = 0, total = 0, different = 0;
	int reports = 0;
	std::map<std::string, int> shortened;                            // shortened tests by their instructions
	std::vector<int> seqBad(opt.sequences.size()), seqTotal(seqBad); // -seq: results of every sequence
	int nt = opt.fpu ? MAXFPUTESTS : MAXTESTS;

	for (; GetTickCount64() - t0 < (ULONGLONG)opt.seconds * 1000 && (!opt.batches || batch < opt.batches); batch++) {
		std::vector<u64> seeds;
		for (int i = 0; i < nt; i++)
			seeds.push_back(opt.seed * 1000003 + batch * 4096 + i);
		std::vector<Test> ts;
		if (opt.sequences.empty())
			ts = makeTests(seeds);
		for (int i = 0; ts.size() < (size_t)nt; i++) {
			Test t;
			t.seed = seeds[i];
			t.v = opt.sequences[i % opt.sequences.size()];
			seqTotal[i % seqTotal.size()]++;
			ts.push_back(t);
		}

		std::vector<int> bad;
		Result r = runTests(ts, bad);
		total += nt;
		different += r >= HANG ? 1 : bad.size();
		if (batch == 0 && r < HANG) {
			size_t n = dut.generatedCode();
			printf("generated code: interpreter %zu KB, JIT %zu KB\n", ref.generatedCode() / 1024, n / 1024);
			if (n < 0x10000) {
				printf("the JIT is not working\n");
				quit(2);
			}
		}

		if (!opt.sequences.empty()) {
			if (r >= HANG)
				printf("batch %llu: %s\n", batch, r == HANG ? "hang" : "crash");
			for (int i : bad) {
				size_t q = i % seqBad.size();
				if (!seqBad[q]++ && fails(ts[i])) {
					printf("--- sequence %zu, seed %llu\n", q + 1, ts[i].seed);
					report(ts[i]);
				}
			}
			continue;
		}
		if (r >= HANG) {
			// run-jitfuzz.ps1 looks for this line
			printf("batch %llu: %s, looking for the test\n", batch, r == HANG ? "hang" : "crash");
			bisect(seeds);
			reports++;
			continue;
		}
		for (int i : bad) {
			if (opt.list) {
				printf("BAD %llu %llu", batch, seeds[i]);
				for (auto &x : ts[i].v)
					printf(" %s", mnemonic(x.t).c_str());
				printf("\n");
			} else if (opt.summary)
				countKinds(ts[i], i);
			else if (reports < opt.reports) {
				Test t = makeTest(seeds[i], 0);
				if (!fails(t)) {
					shortened["(not reproduced alone)"]++;
					continue;
				}
				Test m = minimise(t);
				std::string key;
				for (auto &x : m.v)
					key += mnemonic(x.t) + " ";
				if (shortened[key]++ >= 2) // two examples of the same instructions are enough
					continue;
				printf("--- seed %llu (%zu instructions, shortened to %zu)\n", t.seed, t.v.size(), m.v.size());
				report(m);
				reports++;
			}
		}
	}

	for (size_t q = 0; q < opt.sequences.size(); q++)
		printf("sequence %zu: %d of %d different\n", q + 1, seqBad[q], seqTotal[q]);
	std::vector<std::pair<int, std::string>> lines;
	for (auto &x : shortened)
		lines.push_back({x.second, x.first});
	for (auto &x : kinds)
		lines.push_back({x.second.count, fmt("%-45s ", x.first.c_str()) + x.second.example});
	std::sort(lines.rbegin(), lines.rend());
	for (auto &x : lines)
		printf("%6d  %s\n", x.first, x.second.c_str());
	if (ref.restarts || dut.restarts)
		printf("restarts: interpreter %d, JIT %d\n", ref.restarts, dut.restarts);
	printf("batches %llu, tests %llu, different %llu, %.0f s\n", batch, total, different,
	       (GetTickCount64() - t0) / 1000.0);
	quit(different ? 1 : 0);
}
