/*
  Optional recompiler: translates ARM code to PowerPC code.

  It works together with the interpreter in arm.c, see jit-ppc.c.
 */

#ifndef JIT_PPC_H
#define JIT_PPC_H

#include <stdint.h>

/** Why the translated code returned to execarm() */
enum {
	JIT_EXIT_LOOKUP = 0,	/**< No translated code known for this address (yet) */
	JIT_EXIT_INTERPRET,	/**< Next instruction must be done by the interpreter */
	JIT_EXIT_WINDOW,	/**< No instructions left */
	JIT_EXIT_CHANGED	/**< ARM code isn't the same as when it was translated */
};

/** Returned by jit_find(): next instruction can't be translated */
#define JIT_CODE_NONE	((const uint32_t *) 1)

extern int jit_enabled;		/**< The recompiler is in use */
extern int jit_exact;		/**< For testing: count instructions like the interpreter */
extern int jit_threshold;	/**< Translate code that is executed more often than this */

extern uint32_t jit_clock;	/**< Number of instructions executed. Unlike inscount, never reset */

extern int jit_init(void);
extern void jit_flush(void);
extern void jit_jumps_flush(void);
extern const uint32_t *jit_find(uint32_t pc, const uint32_t *ip);
extern int jit_run(const uint32_t *code, int *left);
extern void jit_changed(uint32_t pc, const uint32_t *ip);
extern void jit_page_written(uintptr_t host_page);

/* In arm.c, called by the translated code */
extern int arm_jit_system(uint32_t opcode);

/* Statistics about what isn't done by translated code */
extern int jit_stats;		/**< Count and print them now and then */
extern void jit_stats_interpreted(uint32_t opcode);
extern void jit_stats_print(void);

#endif /* JIT_PPC_H */
