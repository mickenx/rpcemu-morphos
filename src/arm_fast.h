/*
  Fast path of the ARM interpreter. Included by execarm() in arm.c.

  Handles the common forms of the most used instructions, in 32-bit modes only.
  Anything else is left to the switch in execarm() ("goto do_switch"), so nothing
  may be changed here before it is certain that the instruction can be completed.

  What makes this fast:
   - as long as there is no jump, 'ip' points to the current instruction and
     'r15' is a copy of arm.reg[15], so that neither has to be looked up again
   - every instruction jumps directly to the code for the next one, which the
     host processor can predict better than a jump shared by all of them

  arm.reg[15] is always up to date and has bits 0 and 1 clear here, so R15 can be
  read like any other register.
 */

/* Finish an instruction that didn't change R15, and start the next */
#define NEXT() \
	do { \
		if (UNLIKELY(armirq)) { \
			goto check_irq; \
		} \
		r15 += 4; \
		arm.reg[15] = r15; \
		if (UNLIKELY(--left == 0)) { \
			goto block_end; \
		} \
		if (UNLIKELY(((r15 - 8) & 0xffc) == 0)) { \
			goto fetch; /* Another page */ \
		} \
		opcode = *++ip; \
		if ((opcode >> 28) != 14 && \
		    !flaglookup[opcode >> 28][arm.reg[16] >> 28]) \
		{ \
			goto not_executed; \
		} \
		goto *fast_ops[(opcode >> 20) & 0xff]; \
	} while (0)

#define FAST_NZ(res) \
	(((res) & NFLAG) | ((res) == 0 ? ZFLAG : 0))

#define FAST_SET_NZ(res) \
	arm.reg[16] = (arm.reg[16] & 0x3fffffff) | FAST_NZ(res)

#define FAST_SET_SUB(a, b, res) \
	arm.reg[16] = (arm.reg[16] & 0x0fffffff) | FAST_NZ(res) | \
	              ((a) >= (b) ? CFLAG : 0) | \
	              (((((a) ^ (b)) & ((a) ^ (res))) >> 31) << 28)

#define FAST_SET_ADD(a, b, res) \
	arm.reg[16] = (arm.reg[16] & 0x0fffffff) | FAST_NZ(res) | \
	              ((res) < (a) ? CFLAG : 0) | \
	              (((((a) ^ (res)) & ((b) ^ (res))) >> 31) << 28)

#define FAST_CARRY	((arm.reg[16] >> 29) & 1)

/* Bits 7 and 4 set: not a data processing instruction but a multiply etc. */
#define FAST_IS_EXTENSION	((opcode & 0x90) == 0x90)

/* Data processing. The operand is a register (rhs = shift...) or immediate */
#define FAST_DP(name, not_this, operand, expr, flags) \
name: \
	if (UNLIKELY(RD == 15 || (not_this))) { \
		goto do_switch; \
	} \
	lhs = arm.reg[RN]; \
	rhs = operand; \
	dest = expr; \
	flags; \
	arm.reg[RD] = dest; \
	NEXT();

/* The same for TST, TEQ, CMP and CMN */
#define FAST_COMPARE(name, not_this, operand, expr, flags) \
name: \
	if (UNLIKELY(RD == 15 || (not_this))) { \
		goto do_switch; \
	} \
	lhs = arm.reg[RN]; \
	rhs = operand; \
	dest = expr; \
	flags; \
	NEXT();

#define FAST_DP_BOTH(name, expr) \
	FAST_DP(name##_reg, FAST_IS_EXTENSION, shift2(opcode), expr, ) \
	FAST_DP(name##_imm, 0, arm_imm(opcode), expr, )

/* Arithmetic with S flag: the operand doesn't affect the C flag */
#define FAST_DPS_BOTH(name, expr, flags) \
	FAST_DP(name##_reg, FAST_IS_EXTENSION, shift2(opcode), expr, flags) \
	FAST_DP(name##_imm, 0, arm_imm(opcode), expr, flags)

/* Logical operations with S flag: C is set by the shift */
#define FAST_DPL_BOTH(name, expr) \
	FAST_DP(name##_reg, FAST_IS_EXTENSION, shift(opcode), expr, FAST_SET_NZ(dest)) \
	FAST_DP(name##_imm, 0, arm_imm_cflag(opcode), expr, FAST_SET_NZ(dest))

FAST_DP_BOTH(fast_and, lhs & rhs)
FAST_DP_BOTH(fast_eor, lhs ^ rhs)
FAST_DP_BOTH(fast_sub, lhs - rhs)
FAST_DP_BOTH(fast_rsb, rhs - lhs)
FAST_DP_BOTH(fast_add, lhs + rhs)
FAST_DP_BOTH(fast_adc, lhs + rhs + FAST_CARRY)
FAST_DP_BOTH(fast_orr, lhs | rhs)
FAST_DP_BOTH(fast_mov, rhs)
FAST_DP_BOTH(fast_bic, lhs & ~rhs)
FAST_DP_BOTH(fast_mvn, ~rhs)

FAST_DPS_BOTH(fast_subs, lhs - rhs, FAST_SET_SUB(lhs, rhs, dest))
FAST_DPS_BOTH(fast_rsbs, rhs - lhs, FAST_SET_SUB(rhs, lhs, dest))
FAST_DPS_BOTH(fast_adds, lhs + rhs, FAST_SET_ADD(lhs, rhs, dest))

FAST_DPL_BOTH(fast_ands, lhs & rhs)
FAST_DPL_BOTH(fast_eors, lhs ^ rhs)
FAST_DPL_BOTH(fast_orrs, lhs | rhs)
FAST_DPL_BOTH(fast_movs, rhs)
FAST_DPL_BOTH(fast_bics, lhs & ~rhs)

FAST_COMPARE(fast_tst_reg, FAST_IS_EXTENSION, shift(opcode), lhs & rhs, FAST_SET_NZ(dest))
FAST_COMPARE(fast_tst_imm, 0, arm_imm_cflag(opcode), lhs & rhs, FAST_SET_NZ(dest))
FAST_COMPARE(fast_teq_reg, FAST_IS_EXTENSION, shift(opcode), lhs ^ rhs, FAST_SET_NZ(dest))
FAST_COMPARE(fast_teq_imm, 0, arm_imm_cflag(opcode), lhs ^ rhs, FAST_SET_NZ(dest))
FAST_COMPARE(fast_cmp_reg, FAST_IS_EXTENSION, shift2(opcode), lhs - rhs, FAST_SET_SUB(lhs, rhs, dest))
FAST_COMPARE(fast_cmp_imm, 0, arm_imm(opcode), lhs - rhs, FAST_SET_SUB(lhs, rhs, dest))
FAST_COMPARE(fast_cmn_reg, FAST_IS_EXTENSION, shift2(opcode), lhs + rhs, FAST_SET_ADD(lhs, rhs, dest))
FAST_COMPARE(fast_cmn_imm, 0, arm_imm(opcode), lhs + rhs, FAST_SET_ADD(lhs, rhs, dest))

/* Single transfers, only from/to pages that can be accessed directly, so that
   there can't be a Data Abort.

   offset_addr: address with the offset applied
   use_addr:    address used for the transfer */
#define FAST_TRANSFER(name, not_this, offs, offset_addr, use_addr, table, bits, extra, access, wb) \
name: \
	offset = offs; \
	addr = arm.reg[RN]; \
	writeback = offset_addr; \
	addr = use_addr; \
	templ = addr >> 12; \
	if (UNLIKELY((table[templ] & (bits)) || RD == 15 || (extra) || (not_this))) { \
		goto do_switch; \
	} \
	access; \
	wb; \
	NEXT();

#define FAST_WB_LOAD	do { data = dest; arm.reg[RN] = writeback; arm.reg[RD] = data; } while (0)
#define FAST_NO_WB_LOAD	arm.reg[RD] = dest
#define FAST_WB_STORE	arm.reg[RN] = writeback

#ifdef _RPCEMU_BIG_ENDIAN
#define FAST_BYTE_ADDR	(addr ^ 3)
#else
#define FAST_BYTE_ADDR	addr
#endif

#define FAST_LDR	dest = *((const uint32_t *) (addr + vraddrl[templ]))
#define FAST_LDRB	dest = *((const uint8_t *) (FAST_BYTE_ADDR + vraddrl[templ]))
#define FAST_STR	*((uint32_t *) ((addr & ~3u) + vwaddrl[templ])) = arm.reg[RD]
#define FAST_STRB	*((uint8_t *) (FAST_BYTE_ADDR + vwaddrl[templ])) = (uint8_t) arm.reg[RD]

/* The forms are: offset, pre-indexed with writeback, post-indexed; each up or down */
#define FAST_FORMS(name, not_this, offs, table, bits, extra, access, wb, no_wb) \
	FAST_TRANSFER(name##_up,   not_this, offs, addr + offset, writeback, table, bits, extra, access, no_wb) \
	FAST_TRANSFER(name##_down, not_this, offs, addr - offset, writeback, table, bits, extra, access, no_wb) \
	FAST_TRANSFER(name##_pre_up,   (not_this) || RN == 15, offs, addr + offset, writeback, table, bits, extra, access, wb) \
	FAST_TRANSFER(name##_pre_down, (not_this) || RN == 15, offs, addr - offset, writeback, table, bits, extra, access, wb) \
	FAST_TRANSFER(name##_post_up,   (not_this) || RN == 15, offs, addr + offset, addr, table, bits, extra, access, wb) \
	FAST_TRANSFER(name##_post_down, (not_this) || RN == 15, offs, addr - offset, addr, table, bits, extra, access, wb)

#define FAST_FORMS_BOTH(name, table, bits, extra, access, wb, no_wb) \
	FAST_FORMS(name##_imm, 0, opcode & 0xfff, table, bits, extra, access, wb, no_wb) \
	FAST_FORMS(name##_reg, opcode & 0x10, shift2(opcode), table, bits, extra, access, wb, no_wb)

FAST_FORMS_BOTH(fast_ldr, vraddrl, 1, addr & 3, FAST_LDR, FAST_WB_LOAD, FAST_NO_WB_LOAD)
FAST_FORMS_BOTH(fast_ldrb, vraddrl, 1, 0, FAST_LDRB, FAST_WB_LOAD, FAST_NO_WB_LOAD)
FAST_FORMS_BOTH(fast_str, vwaddrl, 3, 0, FAST_STR, FAST_WB_STORE, )
FAST_FORMS_BOTH(fast_strb, vwaddrl, 3, 0, FAST_STRB, FAST_WB_STORE, )

/* Multiple transfers without ^ */
#define FAST_MULTIPLE(name, address, wb_address, function) \
name: \
	offset = arm_ldm_stm_offset(opcode); \
	addr = arm.reg[RN]; \
	function(opcode, address, wb_address);

#define FAST_STM(name, address, wb_address) \
	FAST_MULTIPLE(name, address, wb_address, arm_store_multiple) \
	NEXT();

#define FAST_LDM(name, address, wb_address) \
	FAST_MULTIPLE(name, address, wb_address, arm_load_multiple) \
	if (opcode & (1 << 15)) { \
		goto check_irq; /* Has changed R15 */ \
	} \
	NEXT();

FAST_STM(fast_stmda, addr - offset + 4, addr - offset)
FAST_STM(fast_stmia, addr, addr + offset)
FAST_STM(fast_stmdb, addr - offset, addr - offset)
FAST_STM(fast_stmib, addr + 4, addr + offset)
FAST_LDM(fast_ldmda, addr - offset + 4, addr - offset)
FAST_LDM(fast_ldmia, addr, addr + offset)
FAST_LDM(fast_ldmdb, addr - offset, addr - offset)
FAST_LDM(fast_ldmib, addr + 4, addr + offset)

fast_bl:
	arm.reg[14] = r15 - 4;
	/* Fall-through */
fast_b:
	/* Extract offset bits, and sign-extend */
	offset = (uint32_t) ((int32_t) (opcode << 8) >> 6);
	arm.reg[15] = r15 + offset + 4;
	goto check_irq;

not_executed:
	NEXT();
