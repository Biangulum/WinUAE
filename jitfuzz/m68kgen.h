/*
 * Random 68020-68060 and FPU instruction generator for jitfuzz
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
 * A test is a short sequence of instructions. The register use is arranged so
 * that a sequence normally stays inside its own memory area ("arena"):
 *
 *   D0-D5  data (D5 is the counter when the test is a loop)
 *   D6-D7  small values, used as index registers and bit field offsets
 *   A0-A3  addresses near the middle of the arena, used as base registers
 *   A4     small value, used as index register
 *   A5-A6  scratch
 *   A7     stack in the arena, also used as base register
 *
 * Accesses that still leave the arena are harmless as long as both emulators
 * do the same; exceptions are caught and compared like any other result.
 */
#pragma once
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#include <vector>

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
typedef int32_t s32;

// xorshift64*; the same seed always gives the same test
struct Rng {
	u64 s;
	explicit Rng(u64 seed) {
		s = seed * 0x9E3779B97F4A7C15ull + 0x1234567;
		for (int i = 0; i < 4; i++)
			next();
	}
	u64 next() {
		s ^= s << 13;
		s ^= s >> 7;
		s ^= s << 17;
		return s * 0x2545F4914F6CDD1Dull;
	}
	u32 bits() { return (u32)(next() >> 32); }
	u32 below(u32 m) { return (u32)(((u64)bits() * m) >> 32); }
	bool percent(int pct) { return (int)below(100) < pct; }
	s32 range(s32 a, s32 b) { return a + (s32)below(b - a + 1); }
};

enum InsnKind { PLAIN, BCC, DBCC, FBCC, BSR }; // all but PLAIN: w[1] is a displacement to target

struct Insn {
	u16 w[16];
	int n = 0;     // number of words
	std::string t; // disassembly
	int kind = PLAIN;
	int id = 0;      // position in the generated test, counted from 1
	int target = -1; // id of the branch target
	int grp = 0;     // instructions that only make sense together have the same group
};

struct Test {
	std::vector<Insn> v;
	u64 seed = 0;
};

enum {
	ARENA = 0x8000,   // size of the memory area of one test
	ACENTER = 0x4000, // the address registers point near this offset
	NIT = 16          // iterations: every test runs with this many sets of inputs
};

struct GenOptions {
	std::vector<std::string> only; // instructions to test, as prefixes of the disassembly
	std::vector<std::string> skip; // instructions to leave out
	bool single = false;           // one instruction per test
	bool loop = false;             // every test is a loop
};

static bool hasPrefix(const std::vector<std::string> &list, const std::string &t) {
	for (auto &x : list)
		if (t.compare(0, x.size(), x) == 0)
			return true;
	return false;
}

// a 32-bit value with a good chance of being an interesting one
static inline u32 pattern(Rng &r) {
	switch (r.below(9)) {
	case 0:
		return 0;
	case 1:
		return 0xffffffff;
	case 2:
		return 0x80000000u >> r.below(32);
	case 3:
		return 0x7fffffffu >> r.below(32);
	case 4:
		return r.below(256);
	case 5:
		return 0u - r.below(300);
	case 6:
		return (u32)((s32)0x80000000 >> r.below(32));
	default:
		return r.bits();
	}
}

static std::string fmt(const char *f, ...) {
	char b[200];
	va_list a;
	va_start(a, f);
	vsnprintf(b, 200, f, a);
	va_end(a);
	return b;
}

static const char *sizeName[3] = {".B", ".W", ".L"};
static const char *ccName[16] = {"T",  "F",  "HI", "LS", "CC", "CS", "NE", "EQ",
                                 "VC", "VS", "PL", "MI", "GE", "LT", "GT", "LE"};

struct Gen {
	Rng r;
	u32 arena;
	int cpu;
	int fpu;
	const GenOptions &opt;
	int loopReg = -1;
	Insn *I = 0;
	Test *T = 0;
	int nextGroup = 1;
	int group = 0;

	Gen(u64 seed, u32 ar, int c, int f, const GenOptions &o) : r(seed), arena(ar), cpu(c), fpu(f), opt(o) {}

	void word(u32 x) { I->w[I->n++] = (u16)x; }
	void lng(u32 x) {
		word(x >> 16);
		word(x);
	}
	Insn *newInsn() {
		T->v.emplace_back();
		I = &T->v.back();
		I->id = (int)T->v.size();
		I->grp = group ? group : nextGroup++;
		return I;
	}

	// random registers, by role (see the table at the top)
	int dstD() { // data destination
		for (;;) {
			int d = r.below(6);
			if (d != loopReg)
				return d;
		}
	}
	int dstDsz(int sz) { return sz == 0 && r.percent(15) ? 6 + r.below(2) : dstD(); } // byte writes may also hit D6-D7
	int anyD() { return r.below(8); }
	int scratchA() { return 5 + r.below(2); }
	int baseA() {
		static const int b[] = {0, 1, 2, 3, 7};
		return b[r.below(5)];
	}
	int indexD() { return 6 + r.below(2); }

	u32 arenaAddr() { return arena + ACENTER + r.range(-0x200, 0x200); }

	// adds the brief or full extension word of an indexed address and its displacements; pc: the base register is PC
	void extWord(std::string &s, const char *base, bool pc) {
		int xr = r.below(3);
		bool xa = xr == 2;
		int xn = xa ? 4 : 6 + xr;
		bool xl = r.percent(60);
		int sc = r.below(4);
		u32 e = (xa ? 0x8000 : 0) | xn << 12 | (xl ? 0x800 : 0) | sc << 9;
		std::string xs = fmt("%c%d.%c*%d", xa ? 'A' : 'D', xn, xl ? 'L' : 'W', 1 << sc);
		int k = r.below(10);
		if (k < 6) {
			int d = r.range(-128, 127);
			word(e | (d & 0xff));
			s = fmt("(%d,%s,%s)", d, base, xs.c_str());
			return;
		}
		if (k == 6) {
			int d = r.range(-600, 600);
			word(e | 0x100 | 0x20);
			word(d);
			s = fmt("(%d.W,%s,%s)", d, base, xs.c_str());
			return;
		}
		if (k == 7 && !pc) {
			u32 a = arenaAddr();
			word(e | 0x100 | 0x80 | 0x30);
			lng(a);
			s = fmt("($%X.L,%s)", a, xs.c_str());
			return;
		}
		if (k == 8 && !pc) {
			int d = r.range(-600, 600);
			word(0x100 | 0x40 | 0x20);
			word(d);
			s = fmt("(%d.W,%s,nox)", d, base);
			return;
		}
		if (k == 9 && !pc) {
			u32 a = arena + 4 * r.below(16);
			if (r.percent(50)) {
				int d = r.range(-300, 300);
				word(0x100 | 0x80 | 0x40 | 0x30 | 2);
				lng(a);
				word(d);
				s = fmt("([$%X.L],%d)", a, d);
			} else {
				int d = r.range(-300, 300);
				word(e | 0x100 | 0x80 | 0x30 | 6);
				lng(a);
				word(d);
				s = fmt("([$%X.L],%s,%d)", a, xs.c_str(), d);
			}
			return;
		}
		int d = r.range(-600, 600);
		word(e | 0x100 | 0x30);
		lng(d);
		s = fmt("(%d.L,%s,%s)", d, base, xs.c_str());
	}

	// classes of effective addresses
	enum {
		DN = 1,
		AN = 2,
		IND = 4,
		INC = 8,
		DEC = 16,
		D16 = 32,
		X = 64,
		ABS = 128,
		PCR = 256,
		IMM = 512,
		CTL = IND | D16 | X | ABS,
		MEMA = CTL | INC | DEC,
		ALT = DN | MEMA,
		ALL = ALT | AN | PCR | IMM
	};

	// adds the extension words of a random effective address of class cls and returns its mode and register bits
	int ea(int cls, int sz, std::string &s, bool dst = false) {
		for (;;) {
			int k = r.below(20);
			if (k < 6) {
				if (!(cls & DN))
					continue;
				int d = dst ? dstDsz(sz) : anyD();
				s = fmt("D%d", d);
				return d;
			}
			if (k < 7) {
				if (!(cls & AN) || sz == 0)
					continue;
				int a = dst ? scratchA() : r.below(8);
				s = fmt("A%d", a);
				return 8 | a;
			}
			int a = baseA();
			if (k < 9) {
				if (!(cls & IND))
					continue;
				s = fmt("(A%d)", a);
				return 0x10 | a;
			}
			if (k < 11) {
				if (!(cls & INC))
					continue;
				s = fmt("(A%d)+", a);
				return 0x18 | a;
			}
			if (k < 13) {
				if (!(cls & DEC))
					continue;
				s = fmt("-(A%d)", a);
				return 0x20 | a;
			}
			if (k < 15) {
				if (!(cls & D16))
					continue;
				int d = r.range(-700, 700);
				word(d);
				s = fmt("(%d,A%d)", d, a);
				return 0x28 | a;
			}
			if (k < 17) {
				if (!(cls & X))
					continue;
				char b[4];
				sprintf(b, "A%d", a);
				extWord(s, b, false);
				return 0x30 | a;
			}
			if (k < 18) {
				if (!(cls & ABS))
					continue;
				u32 x = arenaAddr();
				lng(x);
				s = fmt("$%X.L", x);
				return 0x39;
			}
			if (k < 19) {
				if (!(cls & PCR))
					continue;
				if (r.percent(50)) {
					int d = r.range(-40, 60);
					word(d);
					s = fmt("(%d,PC)", d);
					return 0x3a;
				}
				extWord(s, "PC", true);
				return 0x3b;
			}
			if (!(cls & IMM))
				continue;
			u32 v = pattern(r);
			if (sz == 2) {
				lng(v);
				s = fmt("#$%X", v);
			} else {
				if (sz == 0)
					v &= 0xff;
				else
					v &= 0xffff;
				word(v);
				s = fmt("#$%X", v);
			}
			return 0x3c;
		}
	}

	// MOVE has the mode and register fields of the destination swapped
	static int moveDst(int e) { return ((e & 7) << 3 | e >> 3); }

	// an instruction with one effective address and nothing else
	void op1(u32 o, const char *nm, int cls, int sz, bool dst, const char *post = "", bool ss = true) {
		newInsn();
		word(o);
		std::string s;
		int e = ea(cls, sz, s, dst);
		I->w[0] |= e;
		I->t = std::string(nm) + (ss ? sizeName[sz] : "") + " " + s + post;
	}

	// adds one instruction, or one group of them, that passes the -only and -skip lists
	void addInsn(bool useFpu) {
		for (int tries = 0; tries < 1000000; tries++) {
			size_t n = T->v.size();
			group = 0;
			if (useFpu)
				fpuInsn();
			else
				cpuInsn();
			bool bad = opt.only.size() && (T->v.size() != n + 1 || !hasPrefix(opt.only, T->v[n].t));
			for (size_t i = n; i < T->v.size(); i++)
				bad |= hasPrefix(opt.skip, T->v[i].t);
			if (!bad)
				return;
			T->v.resize(n);
		}
		printf("no instruction matches the -only and -skip lists\n");
		exit(2);
	}

	// integer instructions; the weights in PICK are parts of 1000
	void cpuInsn() {
		int k = r.below(1000);
		int sz = r.below(3);
		std::string s, d;
#define PICK(weight) if ((k -= (weight)) < 0)
		PICK (130) {
			newInsn();
			word(0);
			int e = ea(ALL, sz, s), f = ea(ALT, sz, d, true);
			static const int m[] = {1, 3, 2};
			I->w[0] = m[sz] << 12 | moveDst(f) << 6 | e;
			I->t = "MOVE" + std::string(sizeName[sz]) + " " + s + "," + d;
			return;
		}
		PICK (35) {
			sz = 1 + r.below(2);
			int a = scratchA();
			newInsn();
			word((sz == 1 ? 0x3040 : 0x2040) | a << 9);
			int e = ea(ALL, sz, s);
			I->w[0] |= e;
			I->t = fmt("MOVEA%s %s,A%d", sizeName[sz], s.c_str(), a);
			return;
		}
		PICK (35) {
			newInsn();
			int q = dstD();
			int v = r.percent(50) ? r.range(-128, 127) : r.range(-2, 8);
			word(0x7000 | q << 9 | (v & 0xff));
			I->t = fmt("MOVEQ #%d,D%d", v, q);
			return;
		}
		PICK (110) {
			static const u32 o[] = {0xD000, 0x9000, 0xC000, 0x8000, 0xB000};
			static const char *n[] = {"ADD", "SUB", "AND", "OR", "CMP"};
			int i = r.below(5);
			int q = i == 4 ? anyD() : dstDsz(sz);
			newInsn();
			word(o[i] | q << 9 | sz << 6);
			int e = ea(i == 2 || i == 3 ? ALL & ~AN : ALL, sz, s);
			I->w[0] |= e;
			I->t = fmt("%s%s %s,D%d", n[i], sizeName[sz], s.c_str(), q);
			return;
		}
		PICK (60) {
			static const u32 o[] = {0xD100, 0x9100, 0xC100, 0x8100, 0xB100};
			static const char *n[] = {"ADD", "SUB", "AND", "OR", "EOR"};
			int i = r.below(5);
			int q = anyD();
			newInsn();
			word(o[i] | q << 9 | sz << 6);
			int e = ea(i == 4 ? ALT : MEMA, sz, s, true);
			I->w[0] |= e;
			I->t = fmt("%s%s D%d,%s", n[i], sizeName[sz], q, s.c_str());
			return;
		}
		PICK (35) {
			static const u32 o[] = {0xD0C0, 0x90C0, 0xB0C0};
			static const char *n[] = {"ADDA", "SUBA", "CMPA"};
			int i = r.below(3);
			sz = 1 + r.below(2);
			int a = i == 2 ? r.below(8) : scratchA();
			newInsn();
			word(o[i] | a << 9 | (sz == 2 ? 0x100 : 0));
			int e = ea(ALL, sz, s);
			I->w[0] |= e;
			I->t = fmt("%s%s %s,A%d", n[i], sizeName[sz], s.c_str(), a);
			return;
		}
		PICK (60) {
			static const u32 o[] = {0x0600, 0x0400, 0x0200, 0x0000, 0x0A00, 0x0C00};
			static const char *n[] = {"ADDI", "SUBI", "ANDI", "ORI", "EORI", "CMPI"};
			int i = r.below(6);
			newInsn();
			word(o[i] | sz << 6);
			u32 v = pattern(r);
			if (sz == 2)
				lng(v);
			else
				word(v = sz ? v & 0xffff : v & 0xff);
			int e = ea(i == 5 ? ALT | PCR : ALT, sz, s, i != 5);
			I->w[0] |= e;
			I->t = fmt("%s%s #$%X,%s", n[i], sizeName[sz], v, s.c_str());
			return;
		}
		PICK (50) {
			bool sub = r.percent(50);
			int q = r.below(8);
			newInsn();
			word(0x5000 | q << 9 | (sub ? 0x100 : 0) | sz << 6);
			int e = ea(ALT | AN, sz, s, true);
			I->w[0] |= e;
			I->t = fmt("%s%s #%d,%s", sub ? "SUBQ" : "ADDQ", sizeName[sz], q ? q : 8, s.c_str());
			return;
		}
		PICK (50) {
			bool sub = r.percent(50);
			bool m = r.percent(25);
			int x = m ? baseA() : dstDsz(sz), y = m ? baseA() : anyD();
			newInsn();
			word((sub ? 0x9100 : 0xD100) | x << 9 | sz << 6 | (m ? 8 : 0) | y);
			I->t = fmt(m ? "%s%s -(A%d),-(A%d)" : "%s%s D%d,D%d", sub ? "SUBX" : "ADDX", sizeName[sz], y, x);
			return;
		}
		PICK (70) {
			static const u32 o[] = {0x4400, 0x4000, 0x4600, 0x4200, 0x4A00};
			static const char *n[] = {"NEG", "NEGX", "NOT", "CLR", "TST"};
			int i = r.below(5);
			op1(o[i] | sz << 6, n[i], i == 4 ? ALL : ALT, sz, i != 4);
			return;
		}
		PICK (35) {
			static const u32 o[] = {0x4840, 0x4880, 0x48C0, 0x49C0};
			static const char *n[] = {"SWAP", "EXT.W", "EXT.L", "EXTB.L"};
			int i = r.below(4);
			int q = dstD();
			newInsn();
			word(o[i] | q);
			I->t = fmt("%s D%d", n[i], q);
			return;
		}
		PICK (110) {
			static const char *n[] = {"AS", "LS", "ROX", "RO"};
			int ty = r.below(4), dr = r.below(2), c = r.below(8);
			bool ir = r.percent(50);
			int q = dstDsz(sz);
			newInsn();
			word(0xE000 | c << 9 | dr << 8 | sz << 6 | (ir ? 0x20 : 0) | ty << 3 | q);
			I->t = ir ? fmt("%s%c%s D%d,D%d", n[ty], dr ? 'L' : 'R', sizeName[sz], c, q)
			          : fmt("%s%c%s #%d,D%d", n[ty], dr ? 'L' : 'R', sizeName[sz], c ? c : 8, q);
			return;
		}
		PICK (20) {
			static const char *n[] = {"AS", "LS", "ROX", "RO"};
			int ty = r.below(4), dr = r.below(2);
			newInsn();
			word(0xE0C0 | ty << 9 | dr << 8);
			int e = ea(MEMA, 1, s);
			I->w[0] |= e;
			I->t = fmt("%s%c.W %s", n[ty], dr ? 'L' : 'R', s.c_str());
			return;
		}
		PICK (60) {
			static const char *n[] = {"BTST", "BCHG", "BCLR", "BSET"};
			int i = r.below(4);
			bool im = r.percent(50);
			newInsn();
			int q = anyD();
			if (im) {
				word(0x0800 | i << 6);
				word(q = r.below(r.percent(80) ? 32 : 256));
			} else
				word(0x0100 | q << 9 | i << 6);
			bool dn = r.percent(50);
			int e;
			if (dn) {
				int z = i ? dstD() : anyD();
				e = z;
				s = fmt("D%d", z);
			} else
				e = ea(i ? MEMA : im ? MEMA | PCR : MEMA | PCR | IMM, 0, s, i != 0);
			I->w[0] |= e;
			I->t = fmt("%s %c%d,%s", n[i], im ? '#' : 'D', q, s.c_str());
			return;
		}
		PICK (40) {
			bool sg = r.percent(50);
			newInsn();
			if (r.percent(50)) {
				int q = dstD();
				word((sg ? 0xC1C0 : 0xC0C0) | q << 9);
				int e = ea(ALL & ~AN, 1, s);
				I->w[0] |= e;
				I->t = fmt("MUL%c.W %s,D%d", sg ? 'S' : 'U', s.c_str(), q);
			} else {
				bool b = r.percent(50);
				int q = dstD(), h;
				do
					h = dstD();
				while (h == q);
				word(0x4C00);
				word(q << 12 | (sg ? 0x800 : 0) | (b ? 0x400 : 0) | h);
				int e = ea(ALL & ~AN, 2, s);
				I->w[0] |= e;
				I->t = b ? fmt("MUL%c.L %s,D%d:D%d", sg ? 'S' : 'U', s.c_str(), h, q)
				         : fmt("MUL%c.L %s,D%d", sg ? 'S' : 'U', s.c_str(), q);
				if (!b)
					I->w[1] = (I->w[1] & ~7) | q;
			}
			return;
		}
		PICK (25) {
			bool sg = r.percent(50);
			newInsn();
			if (r.percent(50)) {
				int q = dstD();
				word((sg ? 0x81C0 : 0x80C0) | q << 9);
				int e = ea(ALL & ~AN, 1, s);
				I->w[0] |= e;
				I->t = fmt("DIV%c.W %s,D%d", sg ? 'S' : 'U', s.c_str(), q);
			} else {
				bool b = r.percent(30);
				int q = dstD(), h = dstD();
				if (b)
					while (h == q)
						h = dstD();
				word(0x4C40);
				word(q << 12 | (sg ? 0x800 : 0) | (b ? 0x400 : 0) | h);
				int e = ea(ALL & ~AN, 2, s);
				I->w[0] |= e;
				I->t = fmt("DIV%c%s.L %s,D%d:D%d", sg ? 'S' : 'U', b ? "64" : "", s.c_str(), h, q);
			}
			return;
		}
		PICK (50) {
			static const char *n[] = {"BFTST", "BFEXTU", "BFCHG", "BFEXTS", "BFCLR", "BFFFO", "BFSET", "BFINS"};
			int i = r.below(8);
			bool m = r.percent(40);
			int q = (i == 1 || i == 3 || i == 5) ? dstD() : i == 7 ? anyD() : 0;
			bool od = r.percent(40), wd = r.percent(40);
			int o = od ? (m ? indexD() : anyD()) : r.below(32), wi = wd ? anyD() : r.below(32);
			newInsn();
			word(0xE8C0 | i << 8);
			word(q << 12 | (od ? 0x800 : 0) | o << 6 | (wd ? 0x20 : 0) | wi);
			int e;
			if (m)
				e = ea(CTL, 2, s);
			else {
				e = (i == 2 || i == 4 || i == 6 || i == 7) ? dstD() : anyD();
				s = fmt("D%d", e);
			}
			I->w[0] |= e;
			I->t = fmt("%s %s{%s%d:%s%d}", n[i], s.c_str(), od ? "D" : "", o, wd ? "D" : "", wd || wi ? wi : 32) +
			       ((i == 1 || i == 3 || i == 5 || i == 7) ? fmt(",D%d", q) : "");
			return;
		}
		PICK (30) {
			int c = r.below(16);
			newInsn();
			word(0x50C0 | c << 8);
			int e = ea(ALT, 0, s, true);
			I->w[0] |= e;
			I->t = fmt("S%s %s", ccName[c], s.c_str());
			return;
		}
		PICK (70) {
			int c = r.percent(5) ? 0 : 2 + r.below(14);
			newInsn();
			word(0x6000 | c << 8);
			word(0);
			I->kind = BCC;
			I->target = I->id + 1 + r.below(4);
			I->t = fmt("B%s", c ? ccName[c] : "RA");
			return;
		}
		PICK (15) {
			int i = r.below(4);
			newInsn();
			if (i == 0) {
				int a = dstD(), b = dstD();
				word(0xC140 | a << 9 | b);
				I->t = fmt("EXG D%d,D%d", a, b);
			} else if (i == 1) {
				word(0xC148 | 5 << 9 | 6);
				I->t = "EXG A5,A6";
			} else if (i == 2) {
				int a = r.below(4), b = r.below(4);
				word(0xC148 | a << 9 | b);
				I->t = fmt("EXG A%d,A%d", a, b);
			} else {
				int a = dstD(), b = scratchA();
				word(0xC188 | a << 9 | b);
				I->t = fmt("EXG D%d,A%d", a, b);
			}
			return;
		}
		PICK (25) {
			int a = scratchA();
			if (r.percent(70)) {
				newInsn();
				word(0x41C0 | a << 9);
				int e = ea(CTL | PCR, 2, s);
				I->w[0] |= e;
				I->t = fmt("LEA %s,A%d", s.c_str(), a);
			} else
				op1(0x4840, "PEA", CTL | PCR, 2, false, "", false);
			return;
		}
		PICK (30) {
			bool ld = r.percent(50);
			sz = 1 + r.below(2);
			newInsn();
			word((ld ? 0x4C80 : 0x4880) | (sz == 2 ? 0x40 : 0));
			u32 m = r.bits() & 0xffff;
			if (ld) {
				m &= 0x603f;
				if (loopReg >= 0)
					m &= ~(1u << loopReg);
			}
			word(m);
			int e = ea(ld ? CTL | INC | PCR : CTL | DEC, 2, s);
			if ((e & 0x38) == 0x20) {
				u32 q = 0;
				for (int i = 0; i < 16; i++)
					if (m >> i & 1)
						q |= 0x8000 >> i;
				I->w[1] = (u16)q;
			}
			I->w[0] |= e;
			I->t = ld ? fmt("MOVEM%s %s,{%04X}", sizeName[sz], s.c_str(), m)
			          : fmt("MOVEM%s {%04X},%s", sizeName[sz], m, s.c_str());
			return;
		}
		PICK (20) {
			int x = baseA(), y = baseA();
			newInsn();
			word(0xB108 | x << 9 | sz << 6 | y);
			I->t = fmt("CMPM%s (A%d)+,(A%d)+", sizeName[sz], y, x);
			return;
		}
		PICK (20) {
			int i = r.below(3);
			if (i == 2) {
				op1(0x4800, "NBCD", ALT, 0, true, "", false);
				return;
			}
			bool m = r.percent(30);
			int x = m ? baseA() : dstD(), y = m ? baseA() : anyD();
			newInsn();
			word((i ? 0x8100 : 0xC100) | x << 9 | (m ? 8 : 0) | y);
			I->t = fmt(m ? "%s -(A%d),-(A%d)" : "%s D%d,D%d", i ? "SBCD" : "ABCD", y, x);
			return;
		}
		PICK (10) {
			bool u = r.percent(50), m = r.percent(30);
			int x = m ? baseA() : dstD(), y = m ? baseA() : anyD();
			newInsn();
			word((u ? 0x8180 : 0x8140) | x << 9 | (m ? 8 : 0) | y);
			word(r.bits());
			I->t = fmt(m ? "%s -(A%d),-(A%d),#$%X" : "%s D%d,D%d,#$%X", u ? "UNPK" : "PACK", y, x, I->w[1]);
			return;
		}
		PICK (8) {
			op1(0x4AC0, "TAS", ALT, 0, true, "", false);
			return;
		}
		PICK (8) {
			int i = r.below(2);
			newInsn();
			if (i) {
				sz = 1 + r.below(2);
				int q = anyD();
				word((sz == 1 ? 0x4180 : 0x4100) | q << 9);
				int e = ea(ALL & ~AN, sz, s);
				I->w[0] |= e;
				I->t = fmt("CHK%s %s,D%d", sizeName[sz], s.c_str(), q);
			} else {
				bool c = r.percent(20);
				int q = r.below(16);
				word(0x00C0 | sz << 9);
				word(q << 12 | (c ? 0x800 : 0));
				int e = ea(CTL | PCR, sz, s);
				I->w[0] |= e;
				I->t = fmt("%s%s %s,%c%d", c ? "CHK2" : "CMP2", sizeName[sz], s.c_str(), q > 7 ? 'A' : 'D', q & 7);
			}
			return;
		}
		PICK (10) {
			int c = dstD(), u = anyD();
			newInsn();
			word(0x08C0 | (sz + 1) << 9);
			word(u << 6 | c);
			int e = ea(MEMA, sz, s);
			I->w[0] |= e;
			I->t = fmt("CAS%s D%d,D%d,%s", sizeName[sz], c, u, s.c_str());
			return;
		}
		PICK (35) {
			int i = r.below(5);
			if (i == 0) {
				op1(0x42C0, "MOVE CCR,", ALT, 1, true, "", false);
				return;
			}
			newInsn();
			if (i == 1) {
				word(0x44C0);
				int e = ea(ALL & ~AN, 1, s);
				I->w[0] |= e;
				I->t = "MOVE " + s + ",CCR";
				return;
			}
			static const u32 o[] = {0x023C, 0x003C, 0x0A3C};
			static const char *n[] = {"ANDI", "ORI", "EORI"};
			word(o[i - 2]);
			word(r.below(32));
			I->t = fmt("%s #$%X,CCR", n[i - 2], I->w[1]);
			return;
		}
		PICK (6) {
			group = nextGroup++;
			newInsn();
			int q = -(int)r.below(40);
			if (r.percent(50)) {
				word(0x4E55);
				word(q);
			} else {
				word(0x480D);
				lng(q);
			}
			I->t = fmt("LINK A5,#%d", q);
			if (r.percent(60)) {
				newInsn();
				word(0x4E5D);
				I->t = "UNLK A5";
			}
			group = 0;
			return;
		}
		PICK (8) {
			int o = r.below(4);
			int q = o < 2 ? dstD() : anyD(), a = baseA();
			newInsn();
			int dd = r.range(-200, 200);
			word(0x0108 | q << 9 | o << 6 | a);
			word(dd);
			I->t = fmt("MOVEP%s %s D%d,(%d,A%d)", o & 1 ? ".L" : ".W", o < 2 ? "<-" : "->", q, dd, a);
			return;
		}
		PICK (35) {
			int i = r.below(7);
			int a = r.below(4), b = baseA();
			newInsn();
			if (i == 0) {
				word(0x41C0 | a << 9 | 0x28 | b);
				int q = r.range(-64, 64);
				word(q);
				I->t = fmt("LEA (%d,A%d),A%d", q, b, a);
			} else if (i == 1) {
				word(0x2048 | a << 9 | b);
				I->t = fmt("MOVEA.L A%d,A%d", b, a);
			} else if (i == 2) {
				u32 x = arenaAddr();
				word(0x207C | a << 9);
				lng(x);
				I->t = fmt("MOVEA.L #$%X,A%d", x, a);
			} else if (i == 3) {
				int q = r.range(-64, 64);
				word((r.percent(50) ? 0xD0FC : 0x90FC) | a << 9);
				word(q);
				I->t = fmt("ADDA/SUBA.W #%d,A%d", q, a);
			} else if (i == 4) {
				int q = r.below(8);
				bool sb = r.percent(50);
				sz = 1 + r.below(2);
				word(0x5008 | q << 9 | (sb ? 0x100 : 0) | sz << 6 | b);
				I->t = fmt("%s%s #%d,A%d", sb ? "SUBQ" : "ADDQ", sizeName[sz], q ? q : 8, b);
			} else if (i == 5) {
				int q = indexD();
				word(0xD1C0 | a << 9 | q);
				I->t = fmt("ADDA.L D%d,A%d", q, a);
			} else {
				u32 x = arenaAddr();
				word(0x41F9 | a << 9);
				lng(x);
				I->t = fmt("LEA $%X.L,A%d", x, a);
			}
			return;
		}
		PICK (30) {
			int i = r.below(6);
			int q = indexD();
			if (i == 0) {
				newInsn();
				int v = r.range(-128, 127);
				word(0x7000 | q << 9 | (v & 0xff));
				I->t = fmt("MOVEQ #%d,D%d", v, q);
			} else if (i == 1) {
				group = nextGroup++;
				newInsn();
				word(0x2000 | q << 9);
				int e = ea(ALL & ~IMM, 2, s);
				I->w[0] |= e;
				I->t = fmt("MOVE.L %s,D%d", s.c_str(), q);
				newInsn();
				word(0x0280 | q);
				lng(0x1ff);
				I->t = fmt("ANDI.L #$1FF,D%d", q);
				group = 0;
			} else if (i == 2) {
				newInsn();
				u32 v = r.range(-500, 500);
				word(0x203C | q << 9);
				lng(v);
				I->t = fmt("MOVE.L #%d,D%d", (int)v, q);
			} else if (i == 3) {
				newInsn();
				int v = r.range(-500, 500);
				word(0x387C);
				word(v);
				I->t = fmt("MOVEA.W #%d,A4", v);
			} else if (i == 4) {
				group = nextGroup++;
				newInsn();
				word(0x3000 | q << 9);
				int e = ea(ALL & ~IMM, 1, s);
				I->w[0] |= e;
				I->t = fmt("MOVE.W %s,D%d", s.c_str(), q);
				newInsn();
				word(0x0240 | q);
				word(0xff);
				I->t = fmt("ANDI.W #$FF,D%d", q);
				newInsn();
				word(0x48C0 | q);
				I->t = fmt("EXT.L D%d", q);
				group = 0;
			} else {
				newInsn();
				word(0x2840 | q);
				I->t = fmt("MOVEA.L D%d,A4", q);
			}
			return;
		}
		PICK (30) {
			group = nextGroup++;
			int q = dstD();
			newInsn();
			u32 m = 0x3ff >> r.below(3);
			word(0x0240 | q);
			word(m);
			I->t = fmt("ANDI.W #$%X,D%d", m, q);
			newInsn();
			int a = baseA(), sc = r.below(4), dd = r.range(-100, 100), z = dstD();
			bool st = r.percent(30);
			word(0);
			word(q << 12 | sc << 9 | (dd & 0xff));
			static const int mm[] = {1, 3, 2};
			I->w[0] = st ? (mm[sz] << 12 | a << 9 | 6 << 6 | z) : (mm[sz] << 12 | z << 9 | 0x30 | a);
			I->t = st ? fmt("MOVE%s D%d,(%d,A%d,D%d.W*%d)", sizeName[sz], z, dd, a, q, 1 << sc)
			          : fmt("MOVE%s (%d,A%d,D%d.W*%d),D%d", sizeName[sz], dd, a, q, 1 << sc, z);
			group = 0;
			return;
		}
		PICK (8) {
			group = nextGroup++;
			if (r.percent(50)) {
				newInsn();
				word(0x6100);
				word(0);
				I->kind = BSR;
				I->target = I->id + 1;
				I->t = "BSR";
				newInsn();
				word(0x588F);
				I->t = "ADDQ.L #4,A7";
			} else {
				int a = scratchA();
				newInsn();
				word(0x41FA | a << 9);
				word(4);
				I->t = fmt("LEA (4,PC),A%d", a);
				newInsn();
				word(0x4ED0 | a);
				I->t = fmt("JMP (A%d)", a);
			}
			group = 0;
			return;
		}
		if (cpu >= 68040 && r.percent(50)) {
			int x = r.below(4), y = r.below(4);
			newInsn();
			word(0xF620 | x);
			word(0x8000 | y << 12);
			I->t = fmt("MOVE16 (A%d)+,(A%d)+", x, y);
			return;
		}
		cpuInsn();
#undef PICK
	}

	void fpuInsn() {
		static const char *fn[8] = {".L", ".S", ".X", ".P", ".W", ".D", ".B", ""};
		std::string s;
		int k = r.below(100);
		static const struct {
			int op;
			const char *n;
			int wt;
		} ops[] = {{0, "FMOVE", 10},     {0x22, "FADD", 10},   {0x28, "FSUB", 10}, {0x23, "FMUL", 10},
		           {0x20, "FDIV", 8},    {0x38, "FCMP", 8},    {0x3a, "FTST", 5},  {0x18, "FABS", 5},
		           {0x1a, "FNEG", 5},    {0x04, "FSQRT", 4},   {0x01, "FINT", 4},  {0x03, "FINTRZ", 4},
		           {0x24, "FSGLDIV", 2}, {0x27, "FSGLMUL", 2}, {0x21, "FMOD", 1},  {0x25, "FREM", 1},
		           {0x1e, "FGETEXP", 1}, {0x1f, "FGETMAN", 1}, {0x26, "FSCALE", 1}};
		static const struct {
			int op;
			const char *n;
		} op4[] = {{0x40, "FSMOVE"}, {0x44, "FDMOVE"}, {0x41, "FSSQRT"}, {0x45, "FDSQRT"},
		           {0x58, "FSABS"},  {0x5c, "FDABS"},  {0x5a, "FSNEG"},  {0x5e, "FDNEG"},
		           {0x60, "FSDIV"},  {0x64, "FDDIV"},  {0x62, "FSADD"},  {0x66, "FDADD"},
		           {0x63, "FSMUL"},  {0x67, "FDMUL"},  {0x68, "FSSUB"},  {0x6c, "FDSUB"}};
		if (k < 62) {
			int op;
			const char *nm;
			bool f40 = fpu == 68040 || fpu == 68060;
			if (f40 && r.percent(35)) {
				int i = r.below(16);
				op = op4[i].op;
				nm = op4[i].n;
			} else
				for (;;) {
					int tot = 0;
					for (auto &o : ops)
						tot += o.wt;
					int q = r.below(tot), i = 0;
					while (q >= ops[i].wt)
						q -= ops[i++].wt;
					op = ops[i].op;
					nm = ops[i].n;
					if (f40 && (op == 1 || op == 3 || op == 0x24 || op == 0x27 || op == 0x21 || op == 0x25 ||
					            op == 0x1e || op == 0x1f || op == 0x26))
						continue;
					break;
				}
			int fd = r.below(8);
			newInsn();
			word(0xF200);
			if (r.percent(50)) {
				int fs = r.below(8);
				word(fs << 10 | fd << 7 | op);
				I->t = fmt("%s.X FP%d,FP%d", nm, fs, fd);
				return;
			}
			static const int fm[] = {0, 1, 4, 5, 6, 5, 1};
			int f = fm[r.below(7)];
			word(0x4000 | f << 10 | fd << 7 | op);
			int sz = f == 6 ? 0 : f == 4 ? 1 : 2;
			int e;
			if (f == 5) {
				for (;;) {
					e = ea(MEMA | PCR, 2, s);
					if ((e & 0x3f) != 0x3c)
						break;
				}
			} else
				e = ea(ALL & ~AN, sz, s);
			I->w[0] |= e;
			I->t = fmt("%s%s %s,FP%d", nm, fn[f], s.c_str(), fd);
			return;
		}
		if (k < 76) {
			static const int fm[] = {0, 1, 4, 5, 6};
			int f = fm[r.below(5)];
			int fs = r.below(8);
			newInsn();
			word(0xF200);
			word(0x6000 | f << 10 | fs << 7);
			int sz = f == 6 ? 0 : f == 4 ? 1 : 2;
			int e = ea(f == 5 ? MEMA : ALT, sz, s, true);
			I->w[0] |= e;
			I->t = fmt("FMOVE%s FP%d,%s", fn[f], fs, s.c_str());
			return;
		}
		if (k < 84) {
			int c = r.below(32);
			newInsn();
			word(0xF280 | c);
			word(0);
			I->kind = FBCC;
			I->target = I->id + 1 + r.below(3);
			I->t = fmt("FB<%02X>", c);
			return;
		}
		if (k < 88) {
			int c = r.below(32);
			newInsn();
			word(0xF240);
			word(c);
			int e = ea(ALT, 0, s, true);
			I->w[0] |= e;
			I->t = fmt("FS<%02X> %s", c, s.c_str());
			return;
		}
		if (k < 91) {
			int fd = r.below(8);
			static const int rc[] = {0,    0xb,  0xc,  0xd,  0xe,  0xf,  0x30, 0x31, 0x32,
			                         0x33, 0x34, 0x35, 0x36, 0x37, 0x38, 0x39, 0x3a, 0x3b};
			int c = rc[r.below(18)];
			newInsn();
			word(0xF200);
			word(0x5C00 | fd << 7 | c);
			I->t = fmt("FMOVECR #$%X,FP%d", c, fd);
			return;
		}
		if (k < 95) {
			bool ld = r.percent(50);
			u32 m = r.bits() & 0xff;
			newInsn();
			word(0xF200);
			if (ld) {
				word(0xD000 | m);
				int e = ea(CTL | INC, 2, s);
				I->w[0] |= e;
				I->t = fmt("FMOVEM.X %s,{%02X}", s.c_str(), m);
			} else {
				int e = ea(CTL, 2, s);
				u16 t[16];
				int n = I->n;
				memcpy(t, I->w, n * 2);
				I->n = 1;
				word(0xF000 | m);
				for (int i = 1; i < n; i++)
					word(t[i]);
				I->w[0] |= e;
				I->t = fmt("FMOVEM.X {%02X},%s", m, s.c_str());
			}
			return;
		}
		if (k < 98) {
			int q = dstD();
			newInsn();
			word(0xF200 | q);
			word(0xA800);
			I->t = fmt("FMOVE.L FPSR,D%d", q);
			return;
		}
		static const u32 cr[] = {0, 0x10, 0x20, 0x30, 0x40, 0x80};
		u32 v = cr[r.below(6)];
		newInsn();
		word(0xF23C);
		word(0x9000);
		lng(v);
		I->t = fmt("FMOVE.L #$%X,FPCR", v);
	}

	// generates a test with len instructions (or groups); every fifth one is a DBcc loop
	void gen(Test &t, int len) {
		T = &t;
		t.v.clear();
		bool loop = r.percent(20);
		if (opt.loop) {
			loop = true;
			len = 2 + r.below(4);
		} else if (opt.single || opt.only.size()) {
			loop = false;
			len = 1;
		}
		int cnt = r.below(4);
		int lg = 0;
		if (loop) {
			loopReg = 5;
			lg = group = nextGroup++;
			newInsn();
			word(0x7A00 | cnt);
			I->t = fmt("MOVEQ #%d,D5", cnt);
			group = 0;
		}
		int fpuShare = opt.loop ? 45 : 65;
		if (opt.only.size()) {
			int f = 0;
			for (auto &x : opt.only)
				f += x[0] == 'F';
			fpuShare = 100 * f / (int)opt.only.size();
		} else if (opt.single)
			fpuShare = 100;
		int start = (int)t.v.size() + 1;
		for (int i = 0; i < len; i++)
			addInsn(fpu && r.percent(fpuShare));
		if (loop) {
			group = lg;
			newInsn();
			int c = r.percent(opt.loop ? 10 : 70) ? 1 : 2 + r.below(14);
			word(0x50C8 | c << 8 | 5);
			word(0);
			I->kind = DBCC;
			I->target = start;
			I->t = fmt("DB%s D5", ccName[c]);
			group = 0;
			loopReg = -1;
		}
	}
};

// writes the code of a test to out, ending with a JMP to common, and its listing to txt; returns the bytes used
static int assemble(const Test &t, u32 common, u8 *out, std::string *txt) {
	std::vector<int> off;
	int o = 0;
	for (auto &i : t.v) {
		off.push_back(o);
		o += i.n * 2;
	}
	int end = o;
	auto labelOffset = [&](int id) {
		for (size_t j = 0; j < t.v.size(); j++)
			if (t.v[j].id >= id)
				return off[j];
		return end;
	};
	for (size_t j = 0; j < t.v.size(); j++) {
		Insn i = t.v[j];
		if (i.kind) {
			int tg = labelOffset(i.target);
			i.w[1] = (u16)(tg - (off[j] + 2));
			if (txt)
				i.t += fmt(" -> +%X", tg);
		}
		if (txt) {
			*txt += fmt("  +%03X  ", off[j]);
			std::string h;
			for (int k = 0; k < i.n; k++)
				h += fmt("%04X ", i.w[k]);
			*txt += fmt("%-34s ", h.c_str()) + i.t + "\n";
		}
		for (int k = 0; k < i.n; k++) {
			out[off[j] + k * 2] = i.w[k] >> 8;
			out[off[j] + k * 2 + 1] = (u8)i.w[k];
		}
	}
	u16 e[3] = {0x4EF9, (u16)(common >> 16), (u16)common};
	for (int k = 0; k < 3; k++) {
		out[end + k * 2] = e[k] >> 8;
		out[end + k * 2 + 1] = (u8)e[k];
	}
	return end + 6;
}
