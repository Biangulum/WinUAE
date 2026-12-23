#!/usr/bin/perl
#
# Small 68020 and FPU assembler for the programs of the AROS test.
#
# Copyright 2026 Drazen Hudoletnjak
#
# This program is free software; you can redistribute it and/or modify
# it under the terms of the GNU General Public License version 2 as
# published by the Free Software Foundation.
#
# This program is distributed in the hope that it will be useful,
# but WITHOUT ANY WARRANTY; without even the implied warranty of
# MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
# GNU General Public License for more details.
#
# Usage: perl asm68k.pl source output
#
# The output is an AmigaOS executable with one code hunk and no relocations, so
# programs must address their data relative to the PC. Only the instructions and
# addressing modes that the test programs use are known. Branches are always 16
# bits wide. Without a size an instruction is a word, FMOVEM and FPU register
# operations are extended. Apart from instructions there are "name = value",
# dc, ds and include.

use strict;
use warnings;

my ($in, $out) = @ARGV;
defined $out or die "usage: asm68k.pl source output\n";

my %label;
my ($pc, $pass, $line, $where);

my %cond = (t => 0, f => 1, hi => 2, ls => 3, cc => 4, hs => 4, cs => 5, lo => 5, ne => 6, eq => 7,
	vc => 8, vs => 9, pl => 10, mi => 11, ge => 12, lt => 13, gt => 14, le => 15);
my %fcond = (eq => 1, ogt => 2, oge => 3, olt => 4, ole => 5, ogl => 6, or => 7, un => 8, ne => 14);
my %size = (b => 0, w => 1, l => 2);
my %fsize = (l => 0, s => 1, x => 2, w => 4, d => 5, b => 6);

my %plain = (rts => 0x4e75, rte => 0x4e73, nop => 0x4e71, illegal => 0x4afc, trapv => 0x4e76);
my %arith = (add => 0xd000, sub => 0x9000, and => 0xc000, or => 0x8000, cmp => 0xb000);
my %immediate = (add => 0x600, sub => 0x400, and => 0x200, or => 0, cmp => 0xc00, eor => 0xa00);
my %unary = (clr => 0x4200, neg => 0x4400, not => 0x4600, tst => 0x4a00, negx => 0x4000);
my %shift = (asr => 0, asl => 0x100, lsr => 8, lsl => 0x108, roxr => 0x10, roxl => 0x110, ror => 0x18, rol => 0x118);
my %bitop = (tst => 0, chg => 1, clr => 2, set => 3);
my %fop = (fmove => 0, fint => 1, fintrz => 3, fsqrt => 4, fatan => 0x0a, fsin => 0x0e, fetox => 0x10, flogn => 0x14,
	fabs => 0x18, fneg => 0x1a, fcos => 0x1d, fdiv => 0x20, fadd => 0x22, fmul => 0x23, fsub => 0x28, fcmp => 0x38, ftst => 0x3a);

sub fail { die "$where: $_[0]: $line\n" }

sub words { my $v = shift; return (($v >> 16) & 0xffff, $v & 0xffff) }

# the value of an expression with labels, decimal and $hexadecimal numbers
sub value {
	my $e = shift;
	$e =~ s/\$([0-9a-fA-F]+)/hex $1/ge;
	$e =~ s/([A-Za-z_]\w*)/exists $label{$1} ? $label{$1} : $pass == 1 ? 0 : fail("unknown symbol $1")/ge;
	$e =~ /^[-+*\/()\d\s]+$/ or fail("bad expression $e");
	my $v = eval $e;
	defined $v or fail("bad expression $e");
	return $v;
}

sub imm { my $o = shift; $o =~ /^#(.+)$/ or fail("immediate value expected"); return value($1) }

sub reg {
	my ($type, $o) = @_;
	$o =~ s/^sp$/a7/;
	$o =~ /^$type(\d)$/ or fail("$type register expected");
	return $1;
}

# extension word of (d8,An,Xn.size*scale) and (d8,PC,Xn.size*scale)
sub index_word {
	my ($r, $disp) = @_;
	$r =~ /^([da])(\d)\.([wl])(?:\*([1248]))?$/ or fail("bad index $r");
	my %scale = (1 => 0, 2 => 1, 4 => 2, 8 => 3);
	return ($1 eq 'a') << 15 | $2 << 12 | ($3 eq 'l') << 11 | $scale{$4 || 1} << 9 | ($disp & 255);
}

# mode and register of an operand and its extension words; $before = number of
# words of the instruction before these extension words
sub ea {
	my ($o, $s, $before) = @_;
	$o =~ s/\bsp\b/a7/g;
	return $1 if $o =~ /^d(\d)$/;
	return 0x08 | $1 if $o =~ /^a(\d)$/;
	return 0x10 | $1 if $o =~ /^\(a(\d)\)$/;
	return 0x18 | $1 if $o =~ /^\(a(\d)\)\+$/;
	return 0x20 | $1 if $o =~ /^-\(a(\d)\)$/;
	if ($o =~ /^(.+)\(a(\d)\)$/) { my ($d, $r) = ($1, $2); return (0x28 | $r, value($d) & 0xffff) }
	if ($o =~ /^(.*)\(a(\d),(.+)\)$/) { my ($d, $r, $i) = ($1, $2, $3); return (0x30 | $r, index_word($i, $d ne '' ? value($d) : 0)) }
	if ($o =~ /^#(.+)$/) {
		my $e = $1;
		return (0x3c, unpack('n*', pack('f>', $e))) if $s eq 's';
		return (0x3c, unpack('n*', pack('d>', $e))) if $s eq 'd';
		my $v = value($e);
		return $s eq 'l' ? (0x3c, words($v)) : (0x3c, $v & ($s eq 'b' ? 0xff : 0xffff));
	}
	if ($o =~ /^(.+)\.w$/) { return (0x38, value($1) & 0xffff) }
	my $at = $pc + 2 * ($before // 1);
	if ($o =~ /^(\w+)\(pc,(.+)\)$/) { my ($d, $i) = ($1, $2); return (0x3b, index_word($i, value($d) - $at)) }
	if ($o =~ /^(\w+)(?:\(pc\))?$/) { return (0x3a, (value($1) - $at) & 0xffff) }
	fail("bad operand $o");
}

# register lists of MOVEM and FMOVEM, bit 0 = D0 or FP0
sub reg_list {
	my $mask = 0;
	for (split m!/!, $_[0]) {
		/^([da])(\d)(?:-[da]?(\d))?$/ or fail('bad register list');
		my ($first, $last, $base) = ($2, $3 // $2, $1 eq 'a' ? 8 : 0);
		$mask |= 1 << ($_ + $base) for $first .. $last;
	}
	return $mask;
}

sub freg_list {
	my $mask = 0;
	for (split m!/!, $_[0]) {
		/^fp(\d)(?:-fp(\d))?$/ or fail('bad register list');
		$mask |= 1 << $_ for $1 .. ($2 // $1);
	}
	return $mask;
}

sub reverse_bits {
	my ($mask, $n) = @_;
	my $r = 0;
	$r |= (($mask >> $_) & 1) << ($n - 1 - $_) for 0 .. $n - 1;
	return $r;
}

sub data {
	my ($s, @o) = @_;
	my $bytes = '';
	for (@o) {
		if (/^"(.*)"$/) { $bytes .= $1; next }
		my $v = value($_);
		$bytes .= $s eq 'b' ? pack('C', $v & 0xff) : $s eq 'w' ? pack('n', $v & 0xffff) : pack('N', $v & 0xffffffff);
	}
	$bytes .= "\0" if length($bytes) & 1;
	return unpack('n*', $bytes);
}

# the words of one instruction
sub instruction {
	my ($m, $s, @o) = @_;
	my $z = $size{$s};

	return data($s, @o) if $m eq 'dc';
	return (0) x (value($o[0]) / 2) if $m eq 'ds';
	return $plain{$m} if exists $plain{$m};
	return 0x4e40 | imm($o[0]) if $m eq 'trap';
	return 0x7000 | reg('d', $o[1]) << 9 | (imm($o[0]) & 255) if $m eq 'moveq';
	if ($m =~ /^movea?$/) {
		my ($src, @x) = ea($o[0], $s, 1);
		my ($dst, @y) = ea($o[1], $s, 1 + @x);
		return ({ b => 1, w => 3, l => 2 }->{$s} << 12 | ($dst & 7) << 9 | ($dst >> 3) << 6 | $src, @x, @y);
	}
	if ($m eq 'lea') {
		my ($src, @x) = ea($o[0], 'l', 1);
		return (0x41c0 | reg('a', $o[1]) << 9 | $src, @x);
	}
	if ($m =~ /^(jsr|jmp|pea)$/) {
		my ($dst, @x) = ea($o[0], 'l', 1);
		return ({ jsr => 0x4e80, jmp => 0x4ec0, pea => 0x4840 }->{$m} | $dst, @x);
	}
	if (@o == 1 && $m =~ /^b(\w\w)$/ && ($1 eq 'ra' || $1 eq 'sr' || exists $cond{$1})) {
		my $c = $1 eq 'ra' ? 0 : $1 eq 'sr' ? 1 : $cond{$1};
		return (0x6000 | $c << 8, (value($o[0]) - $pc - 2) & 0xffff);
	}
	if ($m =~ /^db(\w+)$/ && ($1 eq 'ra' || exists $cond{$1})) {
		my $c = $1 eq 'ra' ? 1 : $cond{$1};
		return (0x50c8 | $c << 8 | reg('d', $o[0]), (value($o[1]) - $pc - 2) & 0xffff);
	}
	if ($m =~ /^s(\w+)$/ && exists $cond{$1}) {
		my $c = $cond{$1};
		my ($dst, @x) = ea($o[0], 'b', 1);
		return (0x50c0 | $c << 8 | $dst, @x);
	}
	if ($m =~ /^(addq|subq)$/) {
		my ($dst, @x) = ea($o[1], $s, 1);
		return (0x5000 | (imm($o[0]) & 7) << 9 | ($m eq 'subq') << 8 | $z << 6 | $dst, @x);
	}
	(my $base = $m) =~ s/^(add|sub|cmp)a$/$1/;
	if (exists $arith{$base}) {
		if ($o[1] =~ /^(a\d|sp)$/) {
			my ($src, @x) = ea($o[0], $s, 1);
			return ($arith{$base} | reg('a', $o[1]) << 9 | ($s eq 'l' ? 7 : 3) << 6 | $src, @x);
		}
		if ($o[1] =~ /^d/) {
			my ($src, @x) = ea($o[0], $s, 1);
			return ($arith{$m} | reg('d', $o[1]) << 9 | $z << 6 | $src, @x);
		}
		if ($o[0] =~ /^d/) {
			my ($dst, @x) = ea($o[1], $s, 1);
			return ($arith{$m} | reg('d', $o[0]) << 9 | (4 | $z) << 6 | $dst, @x);
		}
	}
	if (exists $immediate{$m} && $o[0] =~ /^#/) {
		my (undef, @i) = ea($o[0], $s, 1);
		my ($dst, @x) = ea($o[1], $s, 1 + @i);
		return ($immediate{$m} | $z << 6 | $dst, @i, @x);
	}
	if ($m eq 'eor') {
		my ($dst, @x) = ea($o[1], $s, 1);
		return (0xb100 | reg('d', $o[0]) << 9 | $z << 6 | $dst, @x);
	}
	if (exists $unary{$m}) {
		my ($dst, @x) = ea($o[0], $s, 1);
		return ($unary{$m} | $z << 6 | $dst, @x);
	}
	return 0x4840 | reg('d', $o[0]) if $m eq 'swap';
	return ($s eq 'l' ? 0x48c0 : 0x4880) | reg('d', $o[0]) if $m eq 'ext';
	return 0x49c0 | reg('d', $o[0]) if $m eq 'extb';
	if (exists $shift{$m}) {
		my $count = $o[0] =~ /^#/ ? (imm($o[0]) & 7) << 9 : 0x20 | reg('d', $o[0]) << 9;
		return 0xe000 | $shift{$m} | $count | $z << 6 | reg('d', $o[1]);
	}
	if ($m =~ /^(mul|div)([us])$/) {
		my ($mul, $signed) = ($1 eq 'mul', $2 eq 's' ? 1 : 0);
		if ($s eq 'l') {
			my ($high, $low) = $o[1] =~ /^d(\d):d(\d)$/ ? ($1, $2) : (reg('d', $o[1])) x 2;
			my ($src, @x) = ea($o[0], 'l', 2);
			return (($mul ? 0x4c00 : 0x4c40) | $src, $low << 12 | $signed << 11 | $high, @x);
		}
		my ($src, @x) = ea($o[0], 'w', 1);
		return (($mul ? 0xc0c0 : 0x80c0) | $signed << 8 | reg('d', $o[1]) << 9 | $src, @x);
	}
	if ($m =~ /^b(tst|chg|clr|set)$/) {
		my $k = $bitop{$1};
		if ($o[0] =~ /^#/) {
			my ($dst, @x) = ea($o[1], 'b', 2);
			return (0x800 | $k << 6 | $dst, imm($o[0]), @x);
		}
		my ($dst, @x) = ea($o[1], 'b', 1);
		return (0x100 | reg('d', $o[0]) << 9 | $k << 6 | $dst, @x);
	}
	if ($m eq 'movem') {
		if ($o[1] =~ /^-/) {
			my ($dst) = ea($o[1], $s, 2);
			return (0x4880 | ($s eq 'l') << 6 | $dst, reverse_bits(reg_list($o[0]), 16));
		}
		my ($src, @x) = ea($o[0], $s, 2);
		return (0x4c80 | ($s eq 'l') << 6 | $src, reg_list($o[1]), @x);
	}
	return (0x4e50 | reg('a', $o[0]), imm($o[1]) & 0xffff) if $m eq 'link';
	return 0x4e58 | reg('a', $o[0]) if $m eq 'unlk';

	if ($m =~ /^fb(\w+)$/ && exists $fcond{$1}) {
		return (0xf280 | $fcond{$1}, (value($o[0]) - $pc - 2) & 0xffff);
	}
	if ($m eq 'fsave' || $m eq 'frestore') {
		my ($addr, @x) = ea($o[0], 'l', 1);
		return (($m eq 'fsave' ? 0xf300 : 0xf340) | $addr, @x);
	}
	if ($m eq 'fmovem') {
		if ($o[1] =~ /^-/) {
			my ($dst) = ea($o[1], 'x', 2);
			return (0xf200 | $dst, 0xe000 | freg_list($o[0]));
		}
		my ($src, @x) = ea($o[0], 'x', 2);
		return (0xf200 | $src, 0xd000 | reverse_bits(freg_list($o[1]), 8), @x);
	}
	return (0xf200, 0x5c00 | reg('fp', $o[1]) << 7 | imm($o[0])) if $m eq 'fmovecr';
	if (exists $fop{$m}) {
		my $dst = $o[1] // $o[0];
		if ($m eq 'fmove' && $o[0] =~ /^fp(\d)$/ && $dst !~ /^fp/) {
			my $src = $1;
			my ($addr, @x) = ea($dst, $s, 2);
			return (0xf200 | $addr, 0x6000 | $fsize{$s} << 10 | $src << 7, @x);
		}
		return (0xf200, reg('fp', $o[0]) << 10 | reg('fp', $dst) << 7 | $fop{$m}) if $o[0] =~ /^fp/;
		my ($src, @x) = ea($o[0], $s, 2);
		return (0xf200 | $src, 0x4000 | $fsize{$s} << 10 | reg('fp', $dst) << 7 | $fop{$m}, @x);
	}
	fail('unknown instruction');
}

# a source file as [place, line], with the included files
sub load {
	my $name = shift;
	my ($dir, $file) = $name =~ m!^(.*[/\\])?(.*)$!; # not File::Basename: Perl of Git for Windows does not know "\"
	$dir //= "";
	my @lines;
	open my $f, '<', $name or die "$name: $!\n";
	while (<$f>) {
		s/\s+$//;
		if (/^\s+include\s+"([^"]+)"/) { push @lines, load("$dir$1") }
		else { push @lines, ["$file:$.", $_] }
	}
	close $f;
	return @lines;
}

my @source = load($in);
my @code;
for my $p (1, 2) {
	$pass = $p;
	$pc = 0;
	@code = ();
	for (@source) {
		($where, $line) = @$_;
		my $text = $line;
		$text =~ s/;.*// unless $text =~ /"/;
		$text =~ s/\s+$//;
		next if $text eq '';
		if ($text =~ /^(\w+)\s*=\s*(.+)$/) { my ($name, $e) = ($1, $2); $label{$name} = value($e); next }
		if ($text =~ s/^(\w+)://) {
			fail("label $1 defined twice") if $pass == 1 && exists $label{$1};
			$label{$1} = $pc;
			next if $text eq '';
		}
		$text =~ /^\s+([a-z]+)(?:\.([bwlsdx]))?\s*(.*)$/ or fail('syntax error');
		my ($m, $s, $rest) = ($1, $2 // 'w', $3);
		my @o;
		if ($rest =~ /"/) {
			push @o, $1 while $rest =~ /\G\s*("[^"]*"|[^,]+)(?:,|$)/g;
		} else {
			$rest =~ s/\s//g;
			push @o, $1 while $rest =~ /\G((?:[^,(]|\([^)]*\))+)(?:,|$)/g;
		}
		my @w = instruction($m, $s, @o);
		push @code, @w;
		$pc += 2 * @w;
	}
}

# hunk header, one code hunk, hunk end
push @code, 0x4e71 if @code & 1;
my $longs = @code / 2;
open my $f, '>:raw', $out or die "$out: $!\n";
print $f pack('N*', 0x3f3, 0, 1, 0, 0, $longs, 0x3e9, $longs), pack('n*', @code), pack('N', 0x3f2);
close $f or die "$out: $!\n";
