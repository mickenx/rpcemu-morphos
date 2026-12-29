/*
  Optional recompiler: translates ARM code to PowerPC code.

  This program is free software; you can redistribute it and/or modify
  it under the terms of the GNU General Public License as published by
  the Free Software Foundation; either version 2 of the License, or
  (at your option) any later version.

  How it works
  ------------
  execarm() in arm.c counts how often code is executed. Code that is used often
  is translated, a block of at most BLOCK_MAX instructions at a time.

  Whenever something special is needed (I/O, a page that isn't in vraddrl[] or
  vwaddrl[] yet, an unaligned address...) translated code returns to execarm()
  *before* that instruction, and the interpreter does it. So everything that can
  cause an abort or an interrupt happens in the interpreter.

  The only C function that translated code calls is arm_jit_system(), for SWI and
  instructions that change the mode. It is only called if no interrupt is pending,
  and can refuse the instruction, which is left to the interpreter then.

  Only used in 32-bit modes with the MMU enabled.

  Modified ARM code
  -----------------
  As the interpreter always sees the current code, so must this. A page that code
  was translated from is removed from vwaddrl[], so the next write to it arrives
  at jit_page_written(), which discards the translated code of that page. Pages
  where that happens all the time (code and data in one page) are left writable
  instead, and their blocks compare the ARM code before they run.

  Register usage of the translated code
  -------------------------------------
  r0, r3-r8	temporary
  r9		N flag, in bit 31 (other bits undefined)
  r10		Z flag, set if this is 0
  r11		C flag, 0 or 1
  r12		V flag, in bit 31 (other bits undefined)
  r14-r28	ARM R0-R14
  r29		number of instructions left
  r30, r31	vraddrl, vwaddrl
  r1, r2 and r13 belong to the system and are not touched
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stddef.h>

#include "rpcemu.h"
#include "arm.h"
#include "mem.h"
#include "jit-ppc.h"

int jit_enabled = 0;
int jit_exact = 0;
int jit_threshold = 30;
uint32_t jit_clock = 0;
int jit_stats = 0;

#if defined(__powerpc__) || defined(__PPC__)

#ifndef __MORPHOS__
#include <sys/mman.h>
#endif

/* The sizes can be changed for tests */
#ifndef CODE_WORDS
#define CODE_WORDS	(4 * 1024 * 1024)	/**< Size of the buffer for translated code */
#define PAGE_COUNT	3072
#define LINK_COUNT	65536
#endif
#define CODE_RESERVE	16384			/**< More than one block can need, in words */
#define PAGE_HASH_SIZE	4096
#define BLOCK_MAX	32
#define BLOCK_MAX_CHECKED 16
#define JUMP_COUNT	2048			/**< Must be a power of 2 */

/** A branch that is to be changed as soon as its destination is translated */
typedef struct jit_link {
	struct jit_link	*next;
	uint32_t	*from;		/**< PowerPC instruction to replace by a branch */
	uint32_t	index;		/**< Destination, as index in jit_page */
} jit_link;

/** The translated code of a page */
typedef struct jit_page {
	struct jit_page	*next;		/**< With the same hash value */
	uintptr_t	host;		/**< Where the page is in our memory */
	uint32_t	vpage;		/**< Virtual address of the page, >> 12 */
	jit_link	*links;		/**< Branches to code that isn't translated yet */
	uint8_t		watched;	/**< Not in vwaddrl[], writes will be noticed */
	uint8_t		checked;	/**< The blocks compare the ARM code */
	uint8_t		changes;	/**< Number of times it was written to */
	uint32_t	last_change;	/**< jit_clock at that time */
	uint8_t		count[1024];
	const uint32_t	*code[1024];
} jit_page;

/** Destinations of jumps to other pages. Used by the translated code */
static struct {
	uint32_t	pc;		/**< Odd if unused */
	const uint32_t	*code;
} jumps[JUMP_COUNT];

static uint16_t jumps_used[JUMP_COUNT];
static int jumps_used_count;

static uint32_t *code_buffer, *code_start, *code_end, *out;
static jit_page *pages, *page_hash[PAGE_HASH_SIZE], *last_page;
static int pages_used;
static jit_link *links;
static int links_used;

static int32_t run_left;		/**< r29 on return */
static const uint32_t *stub_exit;	/**< Return to C. r3 = address, r4 = reason */
static const uint32_t *stub_system;	/**< Call arm_jit_system(). r3 = opcode, r4 = R15 */
static int (*stub_enter)(const uint32_t *code, int left);

/** For the statistics, since they were last printed */
static struct {
	uint32_t clock;			/**< jit_clock at that time */
	uint32_t translated;		/**< Instructions done by translated code */
	uint32_t exits[4];		/**< Per JIT_EXIT_... */
	uint32_t blocks;		/**< Translated blocks */
	uint32_t written;		/**< Pages with translated code that were written to */
	uint32_t flushes;		/**< All translated code was discarded */
	int	 tlb_flushes;		/**< Value of flushes (in cp15.c) */
} stats;

/* ---- PowerPC instructions ---- */

#define R_N	9
#define R_Z	10
#define R_C	11
#define R_V	12
#define R_ARM	14
#define R_LEFT	29
#define R_READ	30
#define R_WRITE	31

#define LO16(x)	((uint32_t) (x) & 0xffff)
#define HA16(x)	((((uint32_t) (x) + 0x8000) >> 16) & 0xffff)	/* For use with a signed LO16 */

static inline void
emit(uint32_t instruction)
{
	*out++ = instruction;
}

#define D_FORM(op, t, a, imm)	emit(((uint32_t) (op) << 26) | ((t) << 21) | ((a) << 16) | LO16(imm))
#define X_FORM(t, a, b, xo)	emit((31u << 26) | ((t) << 21) | ((a) << 16) | ((b) << 11) | ((xo) << 1))

#define ADDI(t, a, imm)		D_FORM(14, t, a, imm)
#define ADDIS(t, a, imm)	D_FORM(15, t, a, imm)
#define LI(t, imm)		ADDI(t, 0, imm)
#define LIS(t, imm)		ADDIS(t, 0, imm)
#define ADDIC(t, a, imm)	D_FORM(12, t, a, imm)
#define ADDIC_(t, a, imm)	D_FORM(13, t, a, imm)
#define SUBFIC(t, a, imm)	D_FORM(8, t, a, imm)
#define ORI(a, s, imm)		D_FORM(24, s, a, imm)
#define ORIS(a, s, imm)		D_FORM(25, s, a, imm)
#define XORI(a, s, imm)		D_FORM(26, s, a, imm)
#define XORIS(a, s, imm)	D_FORM(27, s, a, imm)
#define ANDI_(a, s, imm)	D_FORM(28, s, a, imm)
#define CMPLWI(a, imm)		D_FORM(10, 0, a, imm)
#define CMPWI(a, imm)		D_FORM(11, 0, a, imm)
#define CMPWI_CR1(a, imm)	D_FORM(11, 4, a, imm)
#define LWZ(t, a, d)		D_FORM(32, t, a, d)
#define STW(s, a, d)		D_FORM(36, s, a, d)
#define STWU(s, a, d)		D_FORM(37, s, a, d)

#define ADD(t, a, b)		X_FORM(t, a, b, 266)
#define ADDC(t, a, b)		X_FORM(t, a, b, 10)
#define ADDE(t, a, b)		X_FORM(t, a, b, 138)
/* These calculate a - b */
#define SUB(t, a, b)		X_FORM(t, b, a, 40)
#define SUBC(t, a, b)		X_FORM(t, b, a, 8)
#define SUBE(t, a, b)		X_FORM(t, b, a, 136)
#define NEG(t, a)		X_FORM(t, a, 0, 104)
#define MULLW(t, a, b)		X_FORM(t, a, b, 235)
#define MULHW(t, a, b)		X_FORM(t, a, b, 75)
#define MULHWU(t, a, b)		X_FORM(t, a, b, 11)
#define AND(a, s, b)		X_FORM(s, a, b, 28)
#define AND_(a, s, b)		emit((31u << 26) | ((s) << 21) | ((a) << 16) | ((b) << 11) | (28 << 1) | 1)
#define ANDC(a, s, b)		X_FORM(s, a, b, 60)
#define OR(a, s, b)		X_FORM(s, a, b, 444)
#define XOR(a, s, b)		X_FORM(s, a, b, 316)
#define XOR_(a, s, b)		emit((31u << 26) | ((s) << 21) | ((a) << 16) | ((b) << 11) | (316 << 1) | 1)
#define NOR(a, s, b)		X_FORM(s, a, b, 124)
#define MR(a, s)		OR(a, s, s)
#define SLW(a, s, b)		X_FORM(s, a, b, 24)
#define SRW(a, s, b)		X_FORM(s, a, b, 536)
#define SRAW(a, s, b)		X_FORM(s, a, b, 792)
#define SRAWI(a, s, n)		X_FORM(s, a, n, 824)
#define EXTSB(a, s)		X_FORM(s, a, 0, 954)
#define CMPLW(a, b)		X_FORM(0, a, b, 32)
#define LWZX(t, a, b)		X_FORM(t, a, b, 23)
#define LBZX(t, a, b)		X_FORM(t, a, b, 87)
#define LHZX(t, a, b)		X_FORM(t, a, b, 279)
#define LHAX(t, a, b)		X_FORM(t, a, b, 343)
#define STWX(s, a, b)		X_FORM(s, a, b, 151)
#define STBX(s, a, b)		X_FORM(s, a, b, 215)
#define STHX(s, a, b)		X_FORM(s, a, b, 407)
#define MFLR(t)			emit(0x7c0802a6 | ((t) << 21))
#define MTLR(s)			emit(0x7c0803a6 | ((s) << 21))
#define MTCTR(s)		emit(0x7c0903a6 | ((s) << 21))
#define BLR()			emit(0x4e800020)
#define BCTR()			emit(0x4e800420)
#define BCTRL()			emit(0x4e800421)
#define CROR(t, a, b)		emit((19u << 26) | ((t) << 21) | ((a) << 16) | ((b) << 11) | (449 << 1))

/* Rotate left, then keep/insert the bits mb-me. Bit 0 is the MSB! */
#define RLWINM(a, s, sh, mb, me) \
	emit((21u << 26) | ((s) << 21) | ((a) << 16) | ((sh) << 11) | ((mb) << 6) | ((me) << 1))
#define RLWIMI(a, s, sh, mb, me) \
	emit((20u << 26) | ((s) << 21) | ((a) << 16) | ((sh) << 11) | ((mb) << 6) | ((me) << 1))
#define RLWNM(a, s, b, mb, me) \
	emit((23u << 26) | ((s) << 21) | ((a) << 16) | ((b) << 11) | ((mb) << 6) | ((me) << 1))

/* Conditional branches on CR0, the destination is filled in later */
#define BLT	0x41800000u
#define BGE	0x40800000u
#define BGT	0x41810000u
#define BLE	0x40810000u
#define BEQ	0x41820000u
#define BNE	0x40820000u

static uint32_t *
emit_branch(uint32_t type)
{
	emit(type);
	return out - 1;
}

static void
branch_here(uint32_t *from)
{
	*from |= ((uintptr_t) out - (uintptr_t) from) & 0xfffc;
}

static uint32_t
branch_to(const uint32_t *from, const uint32_t *to)
{
	return 0x48000000 | (((uintptr_t) to - (uintptr_t) from) & 0x3fffffc);
}

static void
emit_jump(const uint32_t *to)
{
	emit(branch_to(out, to));
}

static void
emit_const(int reg, uint32_t value)
{
	if (value + 0x8000 < 0x10000) {
		LI(reg, value);
	} else {
		LIS(reg, value >> 16);
		if (value & 0xffff) {
			ORI(reg, reg, value);
		}
	}
}

/** Make new instructions visible for the processor. 32 is the smallest line size
    of all PowerPC processors that MorphOS runs on */
static void
cache_flush(const uint32_t *from, const uint32_t *to)
{
	uintptr_t a, start = (uintptr_t) from & ~31, end = (uintptr_t) to;

	for (a = start; a < end; a += 32) {
		__asm__ volatile ("dcbst 0,%0" : : "r" (a) : "memory");
	}
	__asm__ volatile ("sync" : : : "memory");
	for (a = start; a < end; a += 32) {
		__asm__ volatile ("icbi 0,%0" : : "r" (a) : "memory");
	}
	__asm__ volatile ("sync; isync" : : : "memory");
}

/* ---- Entry and exit ---- */

/** Get the flags out of the CPSR in a register */
static void
emit_unpack_flags(int cpsr_reg)
{
	if (cpsr_reg != R_N) {
		MR(R_N, cpsr_reg);
	}
	RLWINM(R_Z, R_N, 2, 31, 31);
	XORI(R_Z, R_Z, 1);
	RLWINM(R_C, R_N, 3, 31, 31);
	RLWINM(R_V, R_N, 3, 0, 0);
}

/** Replace the flags of the CPSR in a register */
static void
emit_pack_flags(int cpsr_reg)
{
	uint32_t *z;

	RLWINM(cpsr_reg, cpsr_reg, 0, 4, 31);
	RLWIMI(cpsr_reg, R_N, 0, 0, 0);
	RLWIMI(cpsr_reg, R_C, 29, 2, 2);
	RLWIMI(cpsr_reg, R_V, 29, 3, 3);
	CMPWI(R_Z, 0);
	z = emit_branch(BNE);
	ORIS(cpsr_reg, cpsr_reg, ZFLAG >> 16);
	branch_here(z);
}

static void
emit_stubs(void)
{
	const uint32_t state = (uint32_t) (uintptr_t) &arm;
	uint32_t *pending;
	int c;

	stub_enter = (int (*)(const uint32_t *, int)) (uintptr_t) out;
	STWU(1, 1, -96);
	MFLR(0);
	STW(0, 1, 100);
	for (c = 14; c < 32; c++) {
		STW(c, 1, 16 + (c - 14) * 4);
	}
	MTCTR(3);
	MR(R_LEFT, 4);
	emit_const(R_READ, (uint32_t) (uintptr_t) vraddrl);
	emit_const(R_WRITE, (uint32_t) (uintptr_t) vwaddrl);
	emit_const(5, state);
	LWZ(R_N, 5, 16 * 4);
	emit_unpack_flags(R_N);
	for (c = 0; c < 15; c++) {
		LWZ(R_ARM + c, 5, c * 4);
	}
	BCTR();

	stub_exit = out;
	emit_const(5, state);
	for (c = 0; c < 15; c++) {
		STW(R_ARM + c, 5, c * 4);
	}
	ADDI(3, 3, 8);
	STW(3, 5, 15 * 4);
	LWZ(6, 5, 16 * 4);
	emit_pack_flags(6);
	STW(6, 5, 16 * 4);
	LIS(5, HA16((uintptr_t) &run_left));
	STW(R_LEFT, 5, LO16((uintptr_t) &run_left));
	MR(3, 4);
	for (c = 14; c < 32; c++) {
		LWZ(c, 1, 16 + (c - 14) * 4);
	}
	LWZ(0, 1, 100);
	MTLR(0);
	ADDI(1, 1, 96);
	BLR();

	/* On return CR0 is EQ if the instruction wasn't executed */
	stub_system = out;
	LIS(5, HA16((uintptr_t) &armirq));
	LWZ(5, 5, LO16((uintptr_t) &armirq));
	CMPWI(5, 0);
	pending = emit_branch(BNE);
	MFLR(0);
	STW(0, 1, 88);
	emit_const(5, state);
	for (c = 0; c < 15; c++) {
		STW(R_ARM + c, 5, c * 4);
	}
	STW(4, 5, 15 * 4);
	LWZ(6, 5, 16 * 4);
	emit_pack_flags(6);
	STW(6, 5, 16 * 4);
	emit_const(6, (uint32_t) (uintptr_t) arm_jit_system);
	MTCTR(6);
	BCTRL();
	emit_const(5, state);
	/* R0-R7 are the same in all modes */
	for (c = 8; c < 15; c++) {
		LWZ(R_ARM + c, 5, c * 4);
	}
	LWZ(R_N, 5, 16 * 4);
	emit_unpack_flags(R_N);
	LWZ(0, 1, 88);
	MTLR(0);
	CMPWI(3, 0);
	BLR();
	branch_here(pending);
	LI(3, 0);
	CMPWI(3, 0);
	BLR();
}

/* ---- Translating a block ---- */

#define FLAG_N	8
#define FLAG_Z	4
#define FLAG_C	2
#define FLAG_V	1
#define FLAG_ALL 15

/* What analyse() says about an instruction */
#define IS_SUPPORTED	1
#define IS_JUMP		2	/* Can write to R15 */
#define IS_STORE	4
#define IS_EXIT		8	/* May need the interpreter */
#define IS_SYSTEM	16	/* Done by emit_system() */

typedef struct {
	uint32_t opcode;
	uint8_t	kind;
	uint8_t	uses;		/* Flags that must be valid before it */
	uint8_t	sets;		/* Flags that are always changed */
	uint8_t	may_set;	/* Flags that can be changed */
	uint8_t	wanted;		/* Flags out of may_set that are used later on */
} Instruction;

/** An exit to be added after the block */
typedef struct {
	uint32_t *from;
	uint32_t pc;
	int	left;		/* Instructions that weren't executed */
	int	reason;
} Exit;

static Instruction block[BLOCK_MAX];
static int block_count;
static Exit exits[BLOCK_MAX * 4 + 4];
static int exit_count;
static jit_page *cur_page;
static uint32_t cur_pc;			/**< Address of the current instruction */
static int cur_left;			/**< Instructions of the block from the current one */

/** The C flag comes out of the shifter: does it with this operand? */
static int
shifter_sets_c(uint32_t opcode)
{
	if (opcode & 0x2000000) {
		return (opcode & 0xf00) != 0;
	}
	return (opcode & 0xff0) != 0;
}

/** Is it a MCR to register 7 of CP15 that is ignored by cp15_write()? */
static int
is_data_cache_operation(uint32_t opcode)
{
	return (opcode & 0x0f100f10) == 0x0e000f10 && RN == 7 && !(opcode & 1);
}

static void
analyse(Instruction *i, uint32_t opcode)
{
	const uint32_t cond = opcode >> 28;
	const uint32_t op = (opcode >> 20) & 0xff;
	/* Which flags each condition needs */
	static const uint8_t cond_uses[16] = {
		FLAG_Z, FLAG_Z, FLAG_C, FLAG_C, FLAG_N, FLAG_N, FLAG_V, FLAG_V,
		FLAG_C | FLAG_Z, FLAG_C | FLAG_Z, FLAG_N | FLAG_V, FLAG_N | FLAG_V,
		FLAG_N | FLAG_V | FLAG_Z, FLAG_N | FLAG_V | FLAG_Z, 0, 0
	};

	memset(i, 0, sizeof(*i));
	i->opcode = opcode;
	if (cond == 15) {
		i->kind = IS_SUPPORTED;	/* Never executed */
		return;
	}

	if (op < 0x40 && (op & 0x20 || (opcode & 0x90) != 0x90)) {
		/* Data processing */
		const uint32_t alu = (op >> 1) & 0xf;

		if (!(op & 1)) {
			if (alu >= 8 && alu <= 11) {
				if (op == 0x10 || op == 0x14) {
					/* MRS */
					if ((opcode & 0xf0fff) != 0xf0000 || RD == 15) {
						return;
					}
				} else if (op == 0x12 || op == 0x16) {
					/* MSR with register */
					if ((opcode & 0xf010) != 0xf000) {
						return;
					}
				} else if ((op != 0x32 && op != 0x36) || RD != 15) {
					return;
				}
				if ((op & 0xf) == 2) {
					i->sets = FLAG_ALL; /* Or some of them */
				}
				i->kind = IS_SUPPORTED | IS_EXIT | IS_SYSTEM;
				goto done;
			}
		} else {
			if (RD == 15) {
				/* Return from an exception. Only the usual forms */
				if (alu != 2 && alu != 4 && alu != 13) {
					return;
				}
				i->kind = IS_SUPPORTED | IS_EXIT | IS_SYSTEM | IS_JUMP;
				goto done;
			}
			i->sets = FLAG_N | FLAG_Z;
			if ((alu >= 2 && alu <= 7) || alu == 10 || alu == 11) {
				i->sets |= FLAG_C | FLAG_V;
			} else if (shifter_sets_c(opcode)) {
				if (!(op & 0x20) && (opcode & 0x10)) {
					i->may_set = FLAG_C; /* Not if shifted by 0 */
				} else {
					i->sets |= FLAG_C;
				}
			}
		}
		if (alu >= 5 && alu <= 7) {
			i->uses = FLAG_C;
		}
		if (!(op & 0x20)) {
			if ((opcode & 0xff0) == 0x60) {
				i->uses |= FLAG_C; /* RRX */
			}
		}
		i->kind = IS_SUPPORTED;
		if (RD == 15 && !(op & 1)) {
			i->kind |= IS_JUMP;
		}
	} else if (op < 0x20) {
		if ((opcode & 0xf0) == 0x90) {
			if (op >= 4 && op < 8) {
				return;
			}
			if (op >= 0x10) {
				return; /* SWP */
			}
			if (MULRD == 15 || MULRM == 15 || MULRS == 15 || MULRN == 15) {
				return;
			}
			i->kind = IS_SUPPORTED;
			if (op & 1) {
				i->sets = FLAG_N | FLAG_Z;
			}
		} else {
			/* Halfwords and signed bytes */
			if (!(op & 1) && (opcode & 0xf0) != 0xb0) {
				return;
			}
			if (RD == 15 || (RN == 15 && (op & 0x12) != 0x10)) {
				return;
			}
			i->kind = IS_SUPPORTED | IS_EXIT | ((op & 1) ? 0 : IS_STORE);
		}
	} else if (op < 0x80) {
		/* LDR, STR, LDRB, STRB */
		if ((op & 0x20) && (opcode & 0x10)) {
			return;
		}
		if (!(op & 0x10) && (op & 2)) {
			return; /* LDRT etc. */
		}
		if (RD == 15 && (op & 5) != 1) {
			return; /* Only LDR */
		}
		if (RN == 15 && (op & 0x12) != 0x10) {
			return;
		}
		i->kind = IS_SUPPORTED | IS_EXIT | ((op & 1) ? 0 : IS_STORE);
		if (RD == 15) {
			i->kind |= IS_JUMP;
		}
		if ((op & 0x20) && (opcode & 0xff0) == 0x60) {
			i->uses = FLAG_C; /* RRX */
		}
	} else if (op < 0xa0) {
		/* LDM, STM */
		if ((op & 4) || RN == 15 || (opcode & 0xffff) == 0) {
			return;
		}
		i->kind = IS_SUPPORTED | IS_EXIT | ((op & 1) ? 0 : IS_STORE);
		if ((op & 1) && (opcode & 0x8000)) {
			i->kind |= IS_JUMP;
		}
	} else if (op < 0xc0) {
		i->kind = IS_SUPPORTED | IS_JUMP;
	} else if (is_data_cache_operation(opcode)) {
		i->kind = IS_SUPPORTED; /* Does nothing */
	} else if (op >= 0xf0) {
		i->kind = IS_SUPPORTED | IS_EXIT | IS_SYSTEM | IS_JUMP;
	} else {
		return;
	}
done:
	i->may_set |= i->sets;
	i->uses |= cond_uses[cond];
	if (cond != 14) {
		i->sets = 0;
	}
	if (i->kind & (IS_EXIT | IS_JUMP)) {
		i->uses = FLAG_ALL;
	}
}

static void
add_exit(uint32_t *from, uint32_t pc, int left, int reason)
{
	exits[exit_count].from = from;
	exits[exit_count].pc = pc;
	exits[exit_count].left = left;
	exits[exit_count].reason = reason;
	exit_count++;
}

/** Leave the current instruction to the interpreter, if the condition is true */
static void
exit_if(uint32_t branch)
{
	add_exit(emit_branch(branch), cur_pc, cur_left, JIT_EXIT_INTERPRET);
}

static void
emit_return(uint32_t pc, int reason)
{
	emit_const(3, pc);
	LI(4, reason);
	emit_jump(stub_exit);
}

/** Continue at another address, that is known now */
static void
emit_goto(uint32_t pc)
{
	if ((pc >> 12) == cur_page->vpage) {
		const uint32_t index = (pc >> 2) & 0x3ff;
		const uint32_t *code = cur_page->code[index];
		jit_link *link;

		if (code != NULL && code != JIT_CODE_NONE) {
			emit_jump(code);
			return;
		}
		if (code == NULL) {
			link = &links[links_used++];
			link->from = out;
			link->index = index;
			link->next = cur_page->links;
			cur_page->links = link;
		}
		/* The first instruction is what a link replaces */
		emit_return(pc, JIT_EXIT_LOOKUP);
	} else {
		const uintptr_t jump = (uintptr_t) &jumps[(pc >> 2) & (JUMP_COUNT - 1)];
		uint32_t *miss;

		emit_const(3, pc);
		LIS(4, HA16(jump));
		LWZ(5, 4, LO16(jump));
		CMPLW(5, 3);
		miss = emit_branch(BNE);
		LIS(4, HA16(jump + 4));
		LWZ(5, 4, LO16(jump + 4));
		MTCTR(5);
		BCTR();
		branch_here(miss);
		LI(4, JIT_EXIT_LOOKUP);
		emit_jump(stub_exit);
	}
}

/** Continue at the address in a register */
static void
emit_goto_reg(int reg)
{
	uint32_t *miss;

	RLWINM(3, reg, 0, 0, 29);
	/* Offset in jumps[]: (pc >> 2) * 8 */
	RLWINM(4, 3, 1, 29 - __builtin_ctz(JUMP_COUNT), 28);
	ADDIS(4, 4, HA16((uintptr_t) jumps));
	ADDI(4, 4, LO16((uintptr_t) jumps));
	LWZ(5, 4, 0);
	CMPLW(5, 3);
	miss = emit_branch(BNE);
	LWZ(5, 4, 4);
	MTCTR(5);
	BCTR();
	branch_here(miss);
	LI(4, JIT_EXIT_LOOKUP);
	emit_jump(stub_exit);
}

/** Instructions after this one won't be executed */
static void
emit_leave_block(void)
{
	if (cur_left > 1) {
		ADDI(R_LEFT, R_LEFT, cur_left - 1);
	}
}

/** The register that contains an ARM register. For R15 its value is put in temp */
static int
arm_reg(uint32_t r, int temp)
{
	if (r == 15) {
		emit_const(temp, cur_pc + 8);
		return temp;
	}
	return R_ARM + r;
}

/**
 * Operand 2 of data processing instructions, if it is a register; also the offset
 * of LDR etc.
 *
 * @param set_c Update the C flag
 * @return The register that contains the value, either of an ARM register or r6
 */
static int
emit_shift(uint32_t opcode, int set_c)
{
	const uint32_t type = (opcode >> 5) & 3;
	const uint32_t n = (opcode >> 7) & 0x1f;
	const int s = arm_reg(RM, 6);
	uint32_t *skip = NULL, *skip2;

	if ((opcode & 0xff0) == 0) {
		return s;
	}

	if (opcode & 0x10) {
		/* Shifted by a register. r7 = shift amount */
		const int rs = arm_reg((opcode >> 8) & 0xf, 7);

		RLWINM(7, rs, 0, 24, 31);
		if (!set_c) {
			switch (type) {
			case 3:
				SUBFIC(7, 7, 32);
				RLWNM(6, s, 7, 0, 31);
				break;
			default:
				/* The processor only looks at 6 bits */
				CMPLWI(7, 32);
				skip = emit_branch(BLE);
				LI(7, 32);
				branch_here(skip);
				if (type == 0) {
					SLW(6, s, 7);
				} else if (type == 1) {
					SRW(6, s, 7);
				} else {
					SRAW(6, s, 7);
				}
				break;
			}
			return 6;
		}
		if (s != 6) {
			MR(6, s);
		}
		CMPWI(7, 0);
		skip = emit_branch(BEQ); /* Neither the value nor C is changed */
		if (type == 3) {
			SUBFIC(7, 7, 32);
			RLWNM(6, 6, 7, 0, 31);
			RLWINM(R_C, 6, 1, 31, 31);
		} else {
			/* Shift by one less, so that the next bit is C */
			CMPLWI(7, 33);
			skip2 = emit_branch(BLE);
			LI(7, 33);
			branch_here(skip2);
			ADDI(7, 7, -1);
			switch (type) {
			case 0:
				SLW(6, 6, 7);
				RLWINM(R_C, 6, 1, 31, 31);
				RLWINM(6, 6, 1, 0, 30);
				break;
			case 1:
				SRW(6, 6, 7);
				RLWINM(R_C, 6, 0, 31, 31);
				RLWINM(6, 6, 31, 1, 31);
				break;
			case 2:
				SRAW(6, 6, 7);
				RLWINM(R_C, 6, 0, 31, 31);
				SRAWI(6, 6, 1);
				break;
			}
		}
		branch_here(skip);
		return 6;
	}

	/* Shifted by a constant. As s can be r6, C is always taken from r8 */
	if (set_c && s == 6) {
		MR(8, s);
	}
#define SET_C_FROM_BIT(bit) \
	if (set_c) { \
		RLWINM(R_C, (s == 6) ? 8 : s, (32 - (bit)) & 31, 31, 31); \
	}
	switch (type) {
	case 0: /* LSL */
		RLWINM(6, s, n, 0, 31 - n);
		SET_C_FROM_BIT(32 - n);
		break;
	case 1: /* LSR */
		if (n == 0) {
			LI(6, 0);
			SET_C_FROM_BIT(31);
		} else {
			RLWINM(6, s, 32 - n, n, 31);
			SET_C_FROM_BIT(n - 1);
		}
		break;
	case 2: /* ASR */
		SRAWI(6, s, (n == 0) ? 31 : n);
		SET_C_FROM_BIT((n == 0) ? 31 : (n - 1));
		break;
	case 3:
		if (n == 0) { /* RRX */
			RLWINM(6, s, 31, 1, 31);
			RLWIMI(6, R_C, 31, 0, 0);
			SET_C_FROM_BIT(0);
		} else {
			RLWINM(6, s, 32 - n, 0, 31);
			SET_C_FROM_BIT(n - 1);
		}
		break;
	}
	return 6;
}

static uint32_t
immediate(uint32_t opcode)
{
	const uint32_t val = opcode & 0xff, amount = (opcode >> 7) & 0x1e;

	return (amount == 0) ? val : ((val >> amount) | (val << (32 - amount)));
}

/** d = s & value */
static void
emit_and_const(int d, int s, uint32_t value)
{
	const uint32_t inverted = ~value;

	if (value == 0) {
		LI(d, 0);
	} else if (inverted == 0) {
		MR(d, s);
	} else if ((value & (value + (value & -value))) == 0) {
		/* The ones are in one group */
		RLWINM(d, s, 0, __builtin_clz(value), 31 - __builtin_ctz(value));
	} else if ((inverted & (inverted + (inverted & -inverted))) == 0) {
		/* The zeros are */
		RLWINM(d, s, 0, 32 - __builtin_ctz(inverted), __builtin_clz(inverted) - 1);
	} else {
		emit_const(8, value);
		AND(d, s, 8);
	}
}

static void
emit_data_processing(const Instruction *i)
{
	const uint32_t opcode = i->opcode;
	const uint32_t alu = (opcode >> 21) & 0xf;
	const int s_flag = (opcode >> 20) & 1;
	const int is_imm = (opcode >> 25) & 1;
	const int logical = !((alu >= 2 && alu <= 7) || alu == 10 || alu == 11);
	const int compare = alu >= 8 && alu <= 11;
	const int wanted = i->wanted;
	const uint32_t imm = is_imm ? immediate(opcode) : 0;
	/* Without flags the result can be written directly */
	const int d = (s_flag || RD == 15) ? 5 : (int) (R_ARM + RD);
	int l = 0, r = 0;

	if (alu != 13 && alu != 15) {
		l = arm_reg(RN, 3);
	}

	if (is_imm && logical) {
		switch (alu) {
		case 0: /* AND */
		case 8: /* TST */
			emit_and_const(d, l, imm);
			break;
		case 1: /* EOR */
		case 9: /* TEQ */
		case 12: /* ORR */
			if (imm == 0) {
				MR(d, l);
				break;
			}
			if (alu == 12) {
				if (imm & 0xffff0000) {
					ORIS(d, l, imm >> 16);
					l = d;
				}
				if (imm & 0xffff) {
					ORI(d, l, imm);
				}
			} else {
				if (imm & 0xffff0000) {
					XORIS(d, l, imm >> 16);
					l = d;
				}
				if (imm & 0xffff) {
					XORI(d, l, imm);
				}
			}
			break;
		case 13: /* MOV */
			emit_const(d, imm);
			break;
		case 14: /* BIC */
			emit_and_const(d, l, ~imm);
			break;
		case 15: /* MVN */
			emit_const(d, ~imm);
			break;
		}
		if ((wanted & FLAG_C) && (opcode & 0xf00)) {
			LI(R_C, imm >> 31);
		}
	} else if (is_imm && !s_flag && (alu == 2 || alu == 4)) {
		const uint32_t value = (alu == 2) ? -imm : imm;

		if (value + 0x8000 < 0x10000) {
			ADDI(d, l, value);
		} else {
			ADDIS(d, l, HA16(value));
			if (value & 0xffff) {
				ADDI(d, d, value);
			}
		}
	} else {
		if (is_imm) {
			r = 6;
			emit_const(6, imm);
		} else {
			r = emit_shift(opcode, logical && (wanted & FLAG_C));
		}
		if (alu >= 5 && alu <= 7) {
			ADDIC(0, R_C, -1); /* Carry = C flag */
		}
		switch (alu) {
		case 0: case 8:	AND(d, l, r); break;
		case 1: case 9:	XOR(d, l, r); break;
		case 2: case 10:
			if (wanted & FLAG_C) {
				SUBC(d, l, r);
			} else {
				SUB(d, l, r);
			}
			break;
		case 3:
			if (wanted & FLAG_C) {
				SUBC(d, r, l);
			} else {
				SUB(d, r, l);
			}
			break;
		case 4: case 11:
			if (wanted & FLAG_C) {
				ADDC(d, l, r);
			} else {
				ADD(d, l, r);
			}
			break;
		case 5:		ADDE(d, l, r); break;
		case 6:		SUBE(d, l, r); break;
		case 7:		SUBE(d, r, l); break;
		case 12:	OR(d, l, r); break;
		case 13:	if (d != r) { MR(d, r); } break;
		case 14:	ANDC(d, l, r); break;
		case 15:	NOR(d, r, r); break;
		}
		if (!logical && s_flag) {
			if (wanted & FLAG_C) {
				LI(R_C, 0);
				ADDE(R_C, R_C, R_C);
			}
			if (wanted & FLAG_V) {
				if (alu == 4 || alu == 5 || alu == 11) {
					XOR(7, l, 5);
					XOR(8, r, 5);
				} else {
					XOR(7, l, r);
					XOR(8, (alu == 3 || alu == 7) ? r : l, 5);
				}
				AND(R_V, 7, 8);
			}
		}
	}

	if (wanted & FLAG_N) {
		MR(R_N, 5);
	}
	if (wanted & FLAG_Z) {
		MR(R_Z, 5);
	}
	if (s_flag && !compare) {
		MR(R_ARM + RD, 5);
	}
	if (RD == 15 && !s_flag) {
		emit_leave_block();
		emit_goto_reg(5);
	}
}

static void
emit_multiply(const Instruction *i)
{
	const uint32_t opcode = i->opcode;
	const uint32_t op = (opcode >> 20) & 0xf;
	const int rd = R_ARM + MULRD, rn = R_ARM + MULRN;
	const int rs = R_ARM + MULRS, rm = R_ARM + MULRM;

	if (op < 4) {
		if (MULRD == MULRM) {
			LI(5, 0); /* Like the interpreter */
		} else {
			MULLW(5, rm, rs);
			if (op & 2) {
				ADD(5, 5, rn);
			}
		}
		MR(rd, 5);
		if (i->wanted & FLAG_N) {
			MR(R_N, 5);
		}
		if (i->wanted & FLAG_Z) {
			MR(R_Z, 5);
		}
		return;
	}

	MULLW(5, rm, rs);
	if (op & 4) {
		MULHW(6, rm, rs);
	} else {
		MULHWU(6, rm, rs);
	}
	if (op & 2) {
		ADDC(5, 5, rn);
		ADDE(6, 6, rd);
	}
	MR(rn, 5);
	MR(rd, 6);
	if (i->wanted & FLAG_N) {
		MR(R_N, 6);
	}
	if (i->wanted & FLAG_Z) {
		OR(R_Z, 5, 6);
	}
}

/**
 * Find the memory for an address, or leave it to the interpreter if it can't be
 * accessed directly or isn't aligned.
 *
 * @param addr  Register with the virtual address
 * @param table R_READ or R_WRITE
 * @param align Bits of the address that must be 0
 * On return r4 is what must be added to the address.
 */
static void
emit_lookup(int addr, int table, int align)
{
	RLWINM(4, addr, 22, 10, 29);	/* (addr >> 12) * 4 */
	LWZX(4, table, 4);
	if (align == 3) {
		OR(7, addr, 4);
		ANDI_(7, 7, 3);
	} else if (align == 1) {
		RLWINM(7, addr, 0, 31, 31);
		OR(7, 7, 4);
		ANDI_(7, 7, 3);
	} else {
		ANDI_(7, 4, 3);
	}
	exit_if(BNE);
}

/** LDR, STR, LDRB, STRB, LDRH, STRH, LDRSB and LDRSH */
static void
emit_transfer(const Instruction *i)
{
	const uint32_t opcode = i->opcode;
	const int extra = ((opcode >> 25) & 7) == 0;
	const int load = (opcode >> 20) & 1;
	const int up = (opcode >> 23) & 1;
	const int pre = (opcode >> 24) & 1;
	const int writeback = !pre || (opcode & 0x200000);
	const int by_reg = extra ? !(opcode & 0x400000) : ((opcode >> 25) & 1);
	enum { WORD, BYTE, HALF, SIGNED_BYTE, SIGNED_HALF } size;
	int32_t imm = 0;
	int rn, offset = 0, addr, d;

	if (extra) {
		size = (opcode & 0x40) ? ((opcode & 0x20) ? SIGNED_HALF : SIGNED_BYTE) : HALF;
	} else {
		size = (opcode & 0x400000) ? BYTE : WORD;
	}
	if (by_reg) {
		offset = extra ? arm_reg(RM, 6) : emit_shift(opcode, 0);
	} else {
		imm = extra ? (((opcode >> 4) & 0xf0) | (opcode & 0xf)) : (opcode & 0xfff);
		if (!up) {
			imm = -imm;
		}
	}

	/* The address. rn is left alone until it is certain that this will work */
	if (RN == 15 && !by_reg) {
		emit_const(3, cur_pc + 8 + imm);
		rn = addr = 3;
	} else {
		rn = arm_reg(RN, 3);
		addr = rn;
		if (pre && by_reg) {
			if (up) {
				ADD(3, rn, offset);
			} else {
				SUB(3, rn, offset);
			}
			addr = 3;
		} else if (pre && imm != 0) {
			ADDI(3, rn, imm);
			addr = 3;
		}
	}

	emit_lookup(addr, load ? R_READ : R_WRITE,
	            (size == WORD) ? 3 : (size == HALF || size == SIGNED_HALF) ? 1 : 0);

	if (size == BYTE || size == SIGNED_BYTE) {
		XORI(8, addr, 3);
	} else if (size == HALF || size == SIGNED_HALF) {
		XORI(8, addr, 2);
	}
	d = R_ARM + RD;
	if (load && (writeback || RD == 15)) {
		d = 5;
	}
	if (load) {
		switch (size) {
		case WORD:	  LWZX(d, addr, 4); break;
		case BYTE:	  LBZX(d, 8, 4); break;
		case HALF:	  LHZX(d, 8, 4); break;
		case SIGNED_BYTE: LBZX(d, 8, 4); EXTSB(d, d); break;
		case SIGNED_HALF: LHAX(d, 8, 4); break;
		}
	} else {
		switch (size) {
		case WORD:	STWX(d, addr, 4); break;
		case BYTE:	STBX(d, 8, 4); break;
		default:	STHX(d, 8, 4); break;
		}
	}
	if (writeback) {
		if (pre) {
			if (addr != rn) {
				MR(rn, addr);
			}
		} else if (!by_reg) {
			if (imm != 0) {
				ADDI(rn, rn, imm);
			}
		} else if (up) {
			ADD(rn, rn, offset);
		} else {
			SUB(rn, rn, offset);
		}
	}
	if (load && RD == 15) {
		emit_leave_block();
		emit_goto_reg(5);
	} else if (load && d == 5) {
		MR(R_ARM + RD, 5);
	}
}

static void
emit_multiple(const Instruction *i)
{
	const uint32_t opcode = i->opcode;
	const int load = (opcode >> 20) & 1;
	const int up = (opcode >> 23) & 1;
	const int pre = (opcode >> 24) & 1;
	const int rn = R_ARM + RN;
	const int size = __builtin_popcount(opcode & 0xffff) * 4;
	int start, addr = rn, c, pos = 0;

	if (up) {
		start = pre ? 4 : 0;
	} else {
		start = pre ? -size : (4 - size);
	}
	if (start != 0) {
		ADDI(3, rn, start);
		addr = 3;
	}
	emit_lookup(addr, load ? R_READ : R_WRITE, 3);
	if (size > 4) {
		/* Must be in one page */
		RLWINM(7, addr, 0, 20, 31);
		CMPLWI(7, 0x1000 - size);
		exit_if(BGT);
	}
	ADD(3, addr, 4);

	if (load && (opcode & 0x200000)) {
		ADDI(rn, rn, up ? size : -size);
	}
	for (c = 0; c < 15; c++) {
		if (opcode & (1u << c)) {
			if (load) {
				LWZ(R_ARM + c, 3, pos);
			} else {
				STW(R_ARM + c, 3, pos);
			}
			pos += 4;
		}
	}
	if (opcode & 0x8000) {
		if (load) {
			LWZ(5, 3, pos);
		} else {
			emit_const(5, cur_pc + 8);
			STW(5, 3, pos);
		}
	}
	if (!load && (opcode & 0x200000)) {
		ADDI(rn, rn, up ? size : -size);
	}
	if (load && (opcode & 0x8000)) {
		emit_leave_block();
		emit_goto_reg(5);
	}
}

/** MRS, MSR, SWI and data processing with S flag and R15 as destination */
static void
emit_system(const Instruction *i)
{
	const uint32_t opcode = i->opcode;
	const uint32_t op = (opcode >> 20) & 0xff;
	const uint32_t state = (uint32_t) (uintptr_t) &arm;

	if (op == 0x10) { /* MRS from CPSR */
		emit_const(5, state);
		LWZ(5, 5, 16 * 4);
		emit_pack_flags(5);
		MR(R_ARM + RD, 5);
		return;
	}
	if (op == 0x14) { /* MRS from SPSR */
		emit_const(5, state);
		LWZ(6, 5, offsetof(ARMState, mode));
		RLWINM(7, 6, 2, 26, 29); /* (mode & 0xf) * 4 */
		CMPWI(7, 0);
		exit_if(BEQ);
		CMPWI(7, 15 * 4);
		exit_if(BEQ);
		ADDI(7, 7, offsetof(ARMState, spsr));
		LWZX(R_ARM + RD, 5, 7);
		return;
	}
	if ((op == 0x12 || op == 0x32) && (opcode & 0xf0000) == 0x80000) {
		/* MSR, only flags */
		if (op == 0x32) {
			emit_const(5, immediate(opcode));
			emit_unpack_flags(5);
		} else {
			emit_unpack_flags(arm_reg(RM, 5));
		}
		return;
	}

	emit_const(3, opcode);
	emit_const(4, cur_pc + 8);
	emit(branch_to(out, stub_system) | 1); /* BL */
	exit_if(BEQ);
	if (i->kind & IS_JUMP) {
		LIS(5, HA16(state + 15 * 4));
		LWZ(5, 5, LO16(state + 15 * 4));
		ADDI(5, 5, -4);
		emit_leave_block();
		emit_goto_reg(5);
	}
}

/** Branch if the condition is false. Returns the branch, to be completed later */
static uint32_t *
emit_unless(uint32_t cond)
{
	switch (cond) {
	case 0:  /* EQ */ CMPWI(R_Z, 0); return emit_branch(BNE);
	case 1:  /* NE */ CMPWI(R_Z, 0); return emit_branch(BEQ);
	case 2:  /* CS */ CMPWI(R_C, 0); return emit_branch(BEQ);
	case 3:  /* CC */ CMPWI(R_C, 0); return emit_branch(BNE);
	case 4:  /* MI */ CMPWI(R_N, 0); return emit_branch(BGE);
	case 5:  /* PL */ CMPWI(R_N, 0); return emit_branch(BLT);
	case 6:  /* VS */ CMPWI(R_V, 0); return emit_branch(BGE);
	case 7:  /* VC */ CMPWI(R_V, 0); return emit_branch(BLT);
	case 8:  /* HI: C && !Z. -C is all ones or all zeros */
		NEG(7, R_C); AND_(7, 7, R_Z); return emit_branch(BEQ);
	case 9:  /* LS */
		NEG(7, R_C); AND_(7, 7, R_Z); return emit_branch(BNE);
	case 10: /* GE */ XOR_(7, R_N, R_V); return emit_branch(BLT);
	case 11: /* LT */ XOR_(7, R_N, R_V); return emit_branch(BGE);
	case 12: /* GT */
	case 13: /* LE */
		/* CR0.LT = LE */
		XOR_(7, R_N, R_V);
		CMPWI_CR1(R_Z, 0);
		CROR(0, 0, 6);
		return emit_branch((cond == 12) ? BLT : BGE);
	}
	return NULL;
}

static void
translate(jit_page *page, uint32_t pc, const uint32_t *ip)
{
	const uint32_t start_pc = pc;
	const uint32_t index = (pc >> 2) & 0x3ff;
	const int max = page->checked ? BLOCK_MAX_CHECKED : BLOCK_MAX;
	uint32_t *start, *skip = NULL;
	uint32_t skip_cond = 14;
	int n, c, ended = 0, stopped = 0;
	uint8_t live = FLAG_ALL;
	jit_link **link;

	/* Which instructions? */
	for (n = 0; n < max && index + n < 1024 && !ended; ) {
		Instruction *i = &block[n];

		analyse(i, ip[n]);
		if (!(i->kind & IS_SUPPORTED)) {
			stopped = 1;
			break;
		}
		n++;
		if ((i->kind & IS_JUMP) && (i->opcode >> 28) == 14) {
			ended = 1;
		}
		if ((i->kind & IS_STORE) && page->checked) {
			break; /* The following instructions must be compared again */
		}
	}
	if (n == 0) {
		page->code[index] = JIT_CODE_NONE;
		return;
	}
	block_count = n;

	/* Which flags have to be calculated? */
	for (c = n - 1; c >= 0; c--) {
		Instruction *i = &block[c];

		i->wanted = i->may_set & live;
		live = (live & ~i->sets) | i->uses;
	}

	cur_page = page;
	exit_count = 0;
	start = out;

	/* Enough instructions left? */
	if (jit_exact) {
		ADDIC_(R_LEFT, R_LEFT, -n);
		add_exit(emit_branch(BLT), start_pc, n, JIT_EXIT_WINDOW);
	} else {
		CMPWI(R_LEFT, 0);
		add_exit(emit_branch(BLE), start_pc, 0, JIT_EXIT_WINDOW);
		ADDI(R_LEFT, R_LEFT, -n);
	}

	if (page->checked) {
		/* Still the same instructions? */
		LIS(3, HA16((uintptr_t) ip));
		ADDI(3, 3, LO16((uintptr_t) ip));
		LI(4, 0);
		for (c = 0; c < n; c++) {
			LWZ(5, 3, c * 4);
			XORIS(5, 5, ip[c] >> 16);
			XORI(5, 5, ip[c]);
			OR(4, 4, 5);
		}
		CMPWI(4, 0);
		add_exit(emit_branch(BNE), start_pc, n, JIT_EXIT_CHANGED);
	}

	for (c = 0; c < n; c++, pc += 4) {
		const Instruction *i = &block[c];
		const uint32_t opcode = i->opcode, cond = opcode >> 28;
		const uint32_t op = (opcode >> 20) & 0xff;

		cur_pc = pc;
		cur_left = n - c;

		if (cond == 15) {
			continue;
		}
		/* Successive instructions with the same condition need one test */
		if (skip != NULL && cond != skip_cond) {
			branch_here(skip);
			skip = NULL;
		}
		if (cond != 14 && skip == NULL) {
			skip = emit_unless(cond);
			skip_cond = cond;
		}

		if (op >= 0xe0 && op < 0xf0) {
			/* Data cache operation, nothing to do */
		} else if (i->kind & IS_SYSTEM) {
			emit_system(i);
		} else if (op >= 0xa0) {
			if (op & 0x10) {
				emit_const(R_ARM + 14, pc + 4);
			}
			emit_leave_block();
			emit_goto(pc + 8 + (uint32_t) ((int32_t) (opcode << 8) >> 6));
		} else if (op >= 0x80) {
			emit_multiple(i);
		} else if (op >= 0x40) {
			emit_transfer(i);
		} else if (!(op & 0x20) && (opcode & 0x90) == 0x90) {
			if ((opcode & 0xf0) == 0x90) {
				emit_multiply(i);
			} else {
				emit_transfer(i);
			}
		} else {
			emit_data_processing(i);
		}
		if (skip != NULL && i->may_set != 0) {
			/* The condition must be tested again */
			branch_here(skip);
			skip = NULL;
		}
	}
	if (skip != NULL) {
		branch_here(skip);
	}
	if (stopped) {
		emit_return(pc, JIT_EXIT_INTERPRET);
	} else if (!ended) {
		emit_goto(pc);
	}

	for (c = 0; c < exit_count; c++) {
		branch_here(exits[c].from);
		if (exits[c].left != 0) {
			ADDI(R_LEFT, R_LEFT, exits[c].left);
		}
		emit_return(exits[c].pc, exits[c].reason);
	}
	cache_flush(start, out);
	page->code[index] = start;
	stats.blocks++;

	/* Let branches that were waiting for this block go directly to it */
	link = &page->links;
	while (*link != NULL) {
		if ((*link)->index == index) {
			uint32_t *from = (*link)->from;

			*from = branch_to(from, start);
			cache_flush(from, from + 1);
			*link = (*link)->next;
		} else {
			link = &(*link)->next;
		}
	}
}

/* ---- Administration ---- */

/** Forget which code belongs to the virtual addresses */
void
jit_jumps_flush(void)
{
	while (jumps_used_count > 0) {
		jumps[jumps_used[--jumps_used_count]].pc = 1;
	}
}

/** Discard all translated code */
void
jit_flush(void)
{
	if (!jit_enabled) {
		return;
	}
	stats.flushes++;
	jit_jumps_flush();
	if (pages_used != 0) {
		memset(page_hash, 0, sizeof(page_hash));
	}
	pages_used = 0;
	links_used = 0;
	last_page = NULL;
	out = code_start;
}

/**
 * Allocate the memory and start using the recompiler.
 *
 * @return 0 if that isn't possible
 */
int
jit_init(void)
{
	int c;

	if (jit_enabled) {
		return 1;
	}
#ifdef __MORPHOS__
	code_buffer = malloc(CODE_WORDS * sizeof(uint32_t));
#else
	code_buffer = mmap(NULL, CODE_WORDS * sizeof(uint32_t), PROT_READ | PROT_WRITE | PROT_EXEC,
	                   MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	if (code_buffer == MAP_FAILED) {
		code_buffer = NULL;
	}
#endif
	pages = malloc(PAGE_COUNT * sizeof(jit_page));
	links = malloc(LINK_COUNT * sizeof(jit_link));
	if (code_buffer == NULL || pages == NULL || links == NULL) {
		return 0;
	}
	for (c = 0; c < JUMP_COUNT; c++) {
		jumps[c].pc = 1;
	}
	code_end = code_buffer + CODE_WORDS - CODE_RESERVE;
	out = code_buffer;
	emit_stubs();
	cache_flush(code_buffer, out);
	code_start = out;
	jit_enabled = 1;
	return 1;
}

static uint32_t
hash_page(uintptr_t host)
{
	return (uint32_t) ((host >> 12) ^ (host >> 24)) & (PAGE_HASH_SIZE - 1);
}

static jit_page *
find_page(uintptr_t host, uint32_t vpage)
{
	const uint32_t hash = hash_page(host);
	jit_page *page;

	if (last_page != NULL && last_page->host == host && last_page->vpage == vpage) {
		return last_page;
	}
	for (page = page_hash[hash]; page != NULL; page = page->next) {
		if (page->host == host && page->vpage == vpage) {
			last_page = page;
			return page;
		}
	}
	if (pages_used == PAGE_COUNT) {
		jit_flush();
	}
	page = &pages[pages_used++];
	memset(page, 0, sizeof(*page));
	page->host = host;
	page->vpage = vpage;
	page->next = page_hash[hash];
	page_hash[hash] = page;
	last_page = page;
	return page;
}

/** Make sure that writes to a page will be noticed */
static void
watch_page(uintptr_t host)
{
	int c;

	for (c = 0; c < 1024; c++) {
		const uint32_t vpage = vwaddrls[c];

		if (vpage != 0xffffffff && vwaddrl[vpage] + (vpage << 12) == host) {
			vwaddrl[vpage] = 0xffffffff;
		}
	}
}

/**
 * Find the translated code for an address. Translates it if it was used often.
 *
 * @param pc Virtual address
 * @param ip The same in our memory
 * @return NULL if there is none, or JIT_CODE_NONE
 */
const uint32_t *
jit_find(uint32_t pc, const uint32_t *ip)
{
	const uintptr_t host = (uintptr_t) ip - (pc & 0xfff);
	const uint32_t index = (pc >> 2) & 0x3ff;
	jit_page *page = find_page(host, pc >> 12);
	const uint32_t *code = page->code[index];
	uint32_t slot;

	if (code == NULL) {
		if (page->count[index] < jit_threshold) {
			page->count[index]++;
			return NULL;
		}
		if (out >= code_end || links_used > LINK_COUNT - 2 * BLOCK_MAX) {
			jit_flush();
			page = find_page(host, pc >> 12);
		}
		if (!page->checked && !page->watched) {
			watch_page(host);
			page->watched = 1;
		}
		translate(page, pc, ip);
		code = page->code[index];
	}
	if (code == JIT_CODE_NONE) {
		return code;
	}

	slot = (pc >> 2) & (JUMP_COUNT - 1);
	if (jumps[slot].pc == 1) {
		jumps_used[jumps_used_count++] = slot;
	}
	jumps[slot].pc = pc;
	jumps[slot].code = code;
	return code;
}

/** Called if translated code found out that the ARM code was changed */
void
jit_changed(uint32_t pc, const uint32_t *ip)
{
	jit_page *page = find_page((uintptr_t) ip - (pc & 0xfff), pc >> 12);
	const uint32_t index = (pc >> 2) & 0x3ff;
	const uint32_t *code = page->code[index];

	if (code != NULL && code != JIT_CODE_NONE) {
		/* Other blocks can still branch to the old code, let that branch
		   to the new code */
		jit_link *link = &links[links_used++];

		link->from = (uint32_t *) code;
		link->index = index;
		link->next = page->links;
		page->links = link;
		page->code[index] = NULL;
		jit_jumps_flush();
	}
}

/**
 * Called before a page is written to and gets into vwaddrl[].
 *
 * @param host Where the page is in our memory
 */
void
jit_page_written(uintptr_t host)
{
	jit_page *page;

	if (!jit_enabled) {
		return;
	}
	for (page = page_hash[hash_page(host)]; page != NULL; page = page->next) {
		if (page->host != host || !page->watched) {
			continue;
		}
		if (jit_clock - page->last_change > 20000000) {
			page->changes = 0;
		}
		stats.written++;
		page->last_change = jit_clock;
		page->changes++;
		if (page->changes >= 4) {
			page->checked = 1;
		}
		page->watched = 0;
		page->links = NULL;
		memset(page->code, 0, sizeof(page->code));
		jit_jumps_flush();
	}
}

/**
 * Run translated code.
 *
 * @param code From jit_find()
 * @param left Number of instructions to execute, is updated
 * @return JIT_EXIT_...
 */
int
jit_run(const uint32_t *code, int *left)
{
	const int reason = stub_enter(code, *left);

	if (jit_stats) {
		stats.translated += *left - run_left;
		stats.exits[reason]++;
	}
	*left = run_left;
	return reason;
}

/* ---- Statistics ---- */

#define STATS_NAMES 64
#define NAME_SIZE 64
#define STATS_PERIOD 1000000000u	/**< Print them after this many instructions */

static struct {
	char	 name[NAME_SIZE];
	uint32_t count;
	uint32_t example;	/**< One of the instructions */
} stats_names[STATS_NAMES];

/** The kind of instruction, if the recompiler doesn't support it */
static void
stats_name_instruction(char *name, uint32_t opcode)
{
	const uint32_t op = (opcode >> 20) & 0xff;
	const char *s;

	if (op >= 0xf0) {
		s = "SWI";
	} else if (op >= 0xe0 && (opcode & 0xf10) == 0xf10) {
		snprintf(name, NAME_SIZE, "%s CP15 register %u", (op & 1) ? "MRC" : "MCR", (unsigned) RN);
		return;
	} else if (op >= 0xc0) {
		snprintf(name, NAME_SIZE, "coprocessor %u (1, 2 = FPA)", (unsigned) ((opcode >> 8) & 0xf));
		return;
	} else if (op >= 0x80) {
		s = !(op & 4) ? "LDM/STM, unusual" :
		    !(op & 1) ? "STM with ^" :
		    (opcode & 0x8000) ? "LDM with PC and ^" : "LDM with ^";
	} else if (op >= 0x40) {
		s = (!(op & 0x10) && (op & 2)) ? "LDRT/STRT" : "LDR/STR, unusual";
	} else if (!(op & 0x20) && (opcode & 0x90) == 0x90) {
		s = ((op & 0xfb) == 0x10 && (opcode & 0xf0) == 0x90) ? "SWP" :
		    "multiply/halfword, unusual";
	} else if (!(op & 1)) {
		s = (op & 2) ? "MSR, unusual" : "MRS, unusual";
	} else {
		s = "data processing with S and PC";
	}
	snprintf(name, NAME_SIZE, "%s", s);
}

/** Why a load or store wasn't done by translated code */
static void
stats_name_transfer(char *name, uint32_t opcode)
{
	const uint32_t op = (opcode >> 20) & 0xff;
	const int store = !(op & 1), up = (op >> 3) & 1, pre = (op >> 4) & 1;
	const char *type;
	uint32_t addr = (RN == 15) ? (arm.reg[15] & ~3u) : arm.reg[RN];
	uint32_t offset, align, last, size = 4;
	uintptr_t entry;

	if (op >= 0x80) {
		type = store ? "STM" : "LDM";
		size = __builtin_popcount(opcode & 0xffff) * 4;
		align = 3;
		if (up) {
			addr += pre ? 4 : 0;
		} else {
			addr -= pre ? size : (size - 4);
		}
	} else {
		if (op >= 0x40) {
			type = store ? "STR" : "LDR";
			align = (op & 4) ? 0 : 3;
			offset = opcode & 0xfff;
			if (op & 0x20) {
				const uint32_t n = (opcode >> 7) & 0x1f;

				offset = arm.reg[RM];
				/* Approximate for the shifts that are hardly used */
				switch ((opcode >> 5) & 3) {
				case 0: offset <<= n; break;
				case 1: offset = n ? (offset >> n) : 0; break;
				case 2: offset = (uint32_t) ((int32_t) offset >> (n ? n : 31)); break;
				}
			}
		} else {
			type = store ? "STRH" : "LDRH/LDRSB/LDRSH";
			align = (opcode & 0x20) ? 1 : 0;
			offset = (op & 4) ? (((opcode >> 4) & 0xf0) | (opcode & 0xf)) : arm.reg[RM];
		}
		if (pre) {
			addr += up ? offset : -offset;
		}
	}
	last = addr + size - 1;
	entry = store ? vwaddrl[addr >> 12] : vraddrl[addr >> 12];

	if (addr & align) {
		snprintf(name, NAME_SIZE, "%s unaligned", type);
	} else if (!(entry & 3)) {
		snprintf(name, NAME_SIZE, "%s %s", type, (op >= 0x80 && ((addr ^ last) >> 12)) ?
		        "across two pages" : "other");
	} else if (!(tlbcache[addr >> 12] & 0xfff)) {
		const uint32_t phys = tlbcache[addr >> 12] & 0x1f000000;

		snprintf(name, NAME_SIZE, "%s %s", type,
		        (phys == 0) ? "ROM" :
		        (phys == 0x02000000 || phys >= 0x10000000) ?
		        "page not ready (RAM)" : "I/O");
	} else {
		snprintf(name, NAME_SIZE, "%s page not ready (no TLB entry)", type);
	}
}

/**
 * Count an instruction that translated code has to leave to the interpreter.
 * Called before it is executed.
 */
void
jit_stats_interpreted(uint32_t opcode)
{
	Instruction i;
	char name[NAME_SIZE];
	int c;

	analyse(&i, opcode);
	if (i.kind & IS_SUPPORTED) {
		if (i.kind & IS_EXIT) {
			stats_name_transfer(name, opcode);
		} else {
			strcpy(name, "other");
		}
		if (i.kind & IS_SYSTEM) {
			strcpy(name, ((opcode >> 24) & 0xf) == 0xf ? "SWI for the emulator, or interrupt pending" :
			       "MSR/MRS/return from exception, or interrupt pending");
		}
	} else {
		stats_name_instruction(name, opcode);
	}

	for (c = 0; c < STATS_NAMES - 1; c++) {
		if (stats_names[c].count == 0) {
			strcpy(stats_names[c].name, name);
			break;
		}
		if (strcmp(stats_names[c].name, name) == 0) {
			break;
		}
	}
	if (stats_names[c].count++ == 0) {
		stats_names[c].example = opcode;
	}
}

/** Print the statistics if it is time for that, and start again */
void
jit_stats_print(void)
{
	extern int flushes;
	const uint32_t total = jit_clock - stats.clock;
	const double million = total / 1e6;
	uint32_t single = 0;
	int c, n;

	if (total < STATS_PERIOD) {
		return;
	}
	for (c = 0; c < STATS_NAMES; c++) {
		single += stats_names[c].count;
	}
	printf("\nJIT: %.0f million instructions, %.1f%% translated, %.1f%% single, %.1f%% not (yet) translated\n",
	       million, stats.translated / million / 1e4, single / million / 1e4,
	       ((double) total - stats.translated - single) / million / 1e4);
	printf("JIT: per million: %.0f lookups, %.0f single, %.0f ends of time slice, %.1f changed, %.1f blocks translated\n",
	       stats.exits[JIT_EXIT_LOOKUP] / million, single / million,
	       stats.exits[JIT_EXIT_WINDOW] / million, stats.exits[JIT_EXIT_CHANGED] / million,
	       stats.blocks / million);
	printf("JIT: %u writes to translated pages, %u times all discarded, %d TLB flushes; %d pages, %u KB code\n",
	       (unsigned) stats.written, (unsigned) stats.flushes, flushes - stats.tlb_flushes,
	       pages_used, (unsigned) ((uintptr_t) out - (uintptr_t) code_buffer) / 1024);
	for (n = 0; n < 16; n++) {
		int best = 0;

		for (c = 1; c < STATS_NAMES; c++) {
			if (stats_names[c].count > stats_names[best].count) {
				best = c;
			}
		}
		if (stats_names[best].count == 0) {
			break;
		}
		printf("JIT: %8.1f per million  %s (%08x)\n", stats_names[best].count / million,
		       (best == STATS_NAMES - 1) ? "everything else" : stats_names[best].name,
		       (unsigned) stats_names[best].example);
		stats_names[best].count = 0;
	}
	fflush(stdout);

	memset(stats_names, 0, sizeof(stats_names));
	memset(&stats, 0, sizeof(stats));
	stats.clock = jit_clock;
	stats.tlb_flushes = flushes;
}

#else /* Not a PowerPC */

int jit_init(void) { return 0; }
void jit_flush(void) { }
void jit_jumps_flush(void) { }
const uint32_t *jit_find(uint32_t pc, const uint32_t *ip) { NOT_USED(pc); NOT_USED(ip); return NULL; }
int jit_run(const uint32_t *code, int *left) { NOT_USED(code); NOT_USED(left); return 0; }
void jit_changed(uint32_t pc, const uint32_t *ip) { NOT_USED(pc); NOT_USED(ip); }
void jit_page_written(uintptr_t host) { NOT_USED(host); }
void jit_stats_interpreted(uint32_t opcode) { NOT_USED(opcode); }
void jit_stats_print(void) { }

#endif
