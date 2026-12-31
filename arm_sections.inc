#ifndef ZIRAN_ASM_ARM_SECTIONS_INCLUDED
#define ZIRAN_ASM_ARM_SECTIONS_INCLUDED
#include <ctype.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* Both readers keep stable section IDs in discovery order. Insert into a
 * separate numeric chain only on first use, before source-order replay.
 * Each reader carries different layout metadata in its section records. */
#define ARM_SUBSECTION_LOOKUP(name, type)                                              \
  static unsigned name(const type *sections, unsigned root, unsigned number) {         \
    unsigned i = root;                                                                 \
    while (sections[i].next && sections[sections[i].next].number <= number) {          \
      i = sections[i].next;                                                            \
    }                                                                                  \
    return i;                                                                          \
  }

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
