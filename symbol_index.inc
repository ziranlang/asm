/* Index the visible spellings only. The object writer, relocations and
 * emitted labels keep their original one-based symbol IDs, even when the
 * symbol array moves or the next NASM unit defines the same private name. */
#include "../elf/ziran_elf.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
  unsigned *slots;
  size_t capacity, count;
} AsmNames;

/* A local label consists of the enclosing scope and a suffix from the
 * current line. Hash both slices without making a temporary C string. */
static unsigned *as_name_slot(AsmNames *names, const ziran_elf_symbol *symbols,
                              const char *scope, size_t prefix, const char *name,
                              size_t length) {
  uint32_t hash = 2166136261u;
  for (size_t i = 0; i < prefix; ++i) {
    hash = (hash ^ (unsigned char)scope[i]) * 16777619u;
  }
  for (size_t i = 0; i < length; ++i) {
    hash = (hash ^ (unsigned char)name[i]) * 16777619u;
  }
  size_t mask = names->capacity - 1;
  size_t at = hash & mask;
  while (names->slots[at]) {
    const char *key = symbols[names->slots[at] - 1].name;
    if (strlen(key) == prefix + length && (!prefix || !memcmp(key, scope, prefix)) &&
        !memcmp(key + prefix, name, length)) {
      break;
    }
    at = (at + 1) & mask;
  }
  return names->slots + at;
}

static unsigned as_names_find(AsmNames *names, const ziran_elf_symbol *symbols,
                              const char *scope, size_t prefix, const char *name,
                              size_t length) {
  if (!names->count) {
    return 0;
  }
  return *as_name_slot(names, symbols, scope, prefix, name, length);
}

static int as_names_add(AsmNames *names, const ziran_elf_symbol *symbols, unsigned id) {
  if (names->count >= names->capacity / 2) {
    if (names->capacity > SIZE_MAX / 2 / sizeof *names->slots) {
      return 0;
    }
    AsmNames next = {NULL, names->capacity ? names->capacity * 2 : 64, names->count};
    next.slots = calloc(next.capacity, sizeof *next.slots);
    if (!next.slots) {
      return 0;
    }
    for (size_t i = 0; i < names->capacity; ++i) {
      unsigned old = names->slots[i];
      if (old) {
        const char *key = symbols[old - 1].name;
        *as_name_slot(&next, symbols, NULL, 0, key, strlen(key)) = old;
      }
    }
    free(names->slots);
    *names = next;
  }
  const char *key = symbols[id - 1].name;
  unsigned *slot = as_name_slot(names, symbols, NULL, 0, key, strlen(key));
  if (*slot) {
    return *slot == id;
  }
  *slot = id;
  ++names->count;
  return 1;
}

static void as_names_clear(AsmNames *names) {
  if (names->count) {
    memset(names->slots, 0, names->capacity * sizeof *names->slots);
    names->count = 0;
  }
}
