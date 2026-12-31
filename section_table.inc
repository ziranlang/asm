/* The ELF writer takes a contiguous array of sections. Keep assembly-only
 * metadata separate, indexed by the same one-based IDs as symbols and
 * fixups. Section zero is reserved for undefined symbols. */
#include "../elf/ziran_elf.h"
#include <stdlib.h>
#include <string.h>

enum { ASM_LAST_SECTION = 0xfeff };

typedef struct {
  size_t capacity;
  uint64_t base;
  int referenced;
} AsmSectionInfo;

typedef struct {
  ziran_elf_section *items;
  AsmSectionInfo *info;
  unsigned count, capacity, first_private;
} AsmSections;

static char *as_name(const char *s) {
  size_t n = strlen(s) + 1;
  char *p = malloc(n);
  if (p) {
    memcpy(p, s, n);
  }
  return p;
}

static void as_sections_free(AsmSections *table) {
  for (unsigned i = 0; i < table->count; ++i) {
    free((void *)table->items[i].name);
    free((void *)table->items[i].data);
  }
  free(table->items);
  free(table->info);
  *table = (AsmSections){0};
}

/* Never publish a partial resize. Only indices, not pointers into these
 * arrays, remain valid when a section is added. */
static int as_sections_grow(AsmSections *table) {
  if (table->capacity == ASM_LAST_SECTION) {
    return 0;
  }
  unsigned n = table->capacity ? 2 * table->capacity : 8;
  if (n > ASM_LAST_SECTION) {
    n = ASM_LAST_SECTION;
  }
  ziran_elf_section *items = calloc(n, sizeof *items);
  AsmSectionInfo *info = calloc(n + 1, sizeof *info);
  if (!items || !info) {
    free(items);
    free(info);
    return 0;
  }
  if (table->count) {
    memcpy(items, table->items, table->count * sizeof *items);
    memcpy(info, table->info, (table->count + 1) * sizeof *info);
  }
  free(table->items);
  free(table->info);
  table->items = items;
  table->info = info;
  table->capacity = n;
  return 1;
}

/* Linked NASM objects share section 1 (.text). Each other name is local to
 * the current input. A single object has first_private == 0. */
static unsigned as_sections_get(AsmSections *table, const char *name, unsigned flags,
                                unsigned align) {
  if (table->first_private && !strcmp(table->items[0].name, name)) {
    return 1;
  }
  for (unsigned i = table->first_private; i < table->count; ++i) {
    if (!strcmp(table->items[i].name, name)) {
      return i + 1;
    }
  }
  if (!*name || (table->count == table->capacity && !as_sections_grow(table))) {
    return 0;
  }
  ziran_elf_section *sec = &table->items[table->count];
  sec->name = as_name(name);
  if (!sec->name) {
    return 0;
  }
  sec->flags = flags;
  sec->align = align;
  sec->type = !strcmp(name, ".bss") ? 8 : 1;
  return ++table->count;
}
