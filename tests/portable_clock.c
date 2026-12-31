/* Exercise the production emitter independently of syscall dispatch wiring. */
#include <stdio.h>
typedef FILE Assembler;
#define lower_emit(out, text) (fputs(text, out) >= 0)
#include "../portable_clock.inc"

int main(void) { return !lower_clock_prelude(stdout); }
