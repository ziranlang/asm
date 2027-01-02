/* Index the visible spellings only. The object writer, relocations and
 * emitted labels keep their original one-based symbol IDs, even when the
 * symbol array moves or the next NASM unit defines the same private name. */
#include "../elf/ziran_elf.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
  uint32_t hash;
  unsigned id;
} AsmNameSlot;

typedef struct {
  AsmNameSlot *slots;
  size_t capacity, count;
} AsmNames;

static uint32_t as_hash_extend(uint32_t hash, const char *name, size_t length) {
  for (size_t i = 0; i < length; ++i) {
    hash = (hash ^ (unsigned char)name[i]) * 16777619u;
  }
  return hash;
}

/* A local label consists of the enclosing scope and a suffix from the
 * current line. Hash both slices without making a temporary C string. */
static uint32_t as_name_hash(const char *scope, size_t prefix, const char *name,
                             size_t length) {
  return as_hash_extend(as_hash_extend(2166136261u, scope, prefix), name, length);
}

static AsmNameSlot *as_name_slot(AsmNames *names, const ziran_elf_symbol *symbols,
                                 const char *scope, size_t prefix, const char *name,
                                 size_t length, uint32_t hash) {
  size_t mask = names->capacity - 1;
  size_t at = hash & mask;
  while (names->slots[at].id) {
    if (names->slots[at].hash == hash) {
      const char *key = symbols[names->slots[at].id - 1].name;
      if (strlen(key) == prefix + length && (!prefix || !memcmp(key, scope, prefix)) &&
          !memcmp(key + prefix, name, length)) {
        break;
      }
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
  uint32_t hash = as_name_hash(scope, prefix, name, length);
  return as_name_slot(names, symbols, scope, prefix, name, length, hash)->id;
}

/* Existing spellings are unique, so growth only needs the stored hashes.
 * The returned slot survives symbol array growth, but not another insert. */
static AsmNameSlot *as_names_prepare(AsmNames *names, const ziran_elf_symbol *symbols,
                                     const char *scope, size_t prefix, const char *name,
                                     size_t length, uint32_t hash) {
  if (names->count >= names->capacity / 2) {
    if (names->capacity > SIZE_MAX / 2 / sizeof *names->slots) {
      return NULL;
    }
    size_t capacity = names->capacity ? names->capacity * 2 : 64;
    AsmNameSlot *slots = calloc(capacity, sizeof *slots);
    if (!slots) {
      return NULL;
    }
    for (size_t i = 0; i < names->capacity; ++i) {
      AsmNameSlot old = names->slots[i];
      if (old.id) {
        size_t at = old.hash & (capacity - 1);
        while (slots[at].id) {
          at = (at + 1) & (capacity - 1);
        }
        slots[at] = old;
      }
    }
    free(names->slots);
    names->capacity = capacity;
    names->slots = slots;
  }
  AsmNameSlot *slot = as_name_slot(names, symbols, scope, prefix, name, length, hash);
  slot->hash = hash;
  return slot;
}

static int as_names_add(AsmNames *names, const ziran_elf_symbol *symbols, unsigned id) {
  const char *key = symbols[id - 1].name;
  size_t length = strlen(key);
  AsmNameSlot *slot = as_names_prepare(names, symbols, NULL, 0, key, length,
                                       as_name_hash(NULL, 0, key, length));
  if (!slot || slot->id) {
    return slot && slot->id == id;
  }
  slot->id = id;
  ++names->count;
  return 1;
}

static void as_names_clear(AsmNames *names) {
  if (names->count) {
    memset(names->slots, 0, names->capacity * sizeof *names->slots);
    names->count = 0;
  }
}
