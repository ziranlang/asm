#ifndef ZIRAN_ASM_ARM_SECTIONS_INCLUDED
#define ZIRAN_ASM_ARM_SECTIONS_INCLUDED
#include <ctype.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* Shared ELF section stack from the AArch64 reader. Save both names, never
 * their location counters. Reopening a pushed section appends to it. */
typedef struct {
  unsigned current, previous, line;
} arm_section_frame;

typedef struct {
  arm_section_frame *frames;
  unsigned depth, capacity;
} arm_section_stack;

static const char *arm_section_push(arm_section_stack *stack, arm_section_frame frame,
                                    char **args, int count, int *flags) {
  if (!count) {
    return ".pushsection requires a section name";
  }
  *flags = 1;
  if (count > 1 &&
      (isdigit((unsigned char)*args[1]) || *args[1] == '-' || *args[1] == '+')) {
    (*flags)++;
  }
  if (count > *flags && *args[*flags] != '"') {
    return ".pushsection requires quoted flags";
  }
  if (stack->depth == stack->capacity) {
    unsigned cap = stack->depth ? stack->depth * 2 : 8;
    arm_section_frame *p = realloc(stack->frames, cap * sizeof *p);
    if (!p) {
      return ".pushsection allocation failed";
    }
    stack->frames = p;
    stack->capacity = cap;
  }
  stack->frames[stack->depth++] = frame;
  return NULL;
}

static const char *arm_section_restore(arm_section_stack *stack, const char *op,
                                       int count, arm_section_frame *frame) {
  if (!strcmp(op, ".popsection")) {
    if (count || !stack->depth) {
      return count ? ".popsection takes no operands"
                   : ".popsection without .pushsection";
    }
    *frame = stack->frames[--stack->depth];
  } else {
    if (count || frame->previous == UINT32_MAX) {
      return count ? ".previous takes no operands" : ".previous without prior section";
    }
    unsigned prior = frame->previous;
    frame->previous = frame->current;
    frame->current = prior;
  }
  return NULL;
}
#endif
