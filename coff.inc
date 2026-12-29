/* Standard AMD64 COFF. Reuse the assembler's one-based ELF model, but
 * serialize explicitly so host byte order and structure padding never leak. */
#include "../elf/ziran_elf.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
  uint32_t raw, flags, count, next;
} AsCoffSection;

static void as_coff_put(unsigned char *p, uint64_t v, unsigned width) {
  while (width--) {
    *p++ = (unsigned char)v;
    v >>= 8;
  }
}

/* Long section names use /decimal, long symbol names use a binary offset.
 * Both offsets include the string table's four-byte length prefix. */
static int as_coff_name(unsigned char *p, const char *name, int section,
                        unsigned char *strings, uint64_t *used) {
  if (!name || !*name || (section && name[0] == '/')) {
    return 0;
  }
  size_t n = strlen(name);
  if (n <= 8) {
    if (p) {
      memcpy(p, name, n);
    }
    return 1;
  }
  if ((section && *used > 9999999) || n >= UINT32_MAX - *used) {
    return 0;
  }
  if (p) {
    if (section) {
      char ref[9];
      int len = snprintf(ref, sizeof ref, "/%lu", (unsigned long)*used);
      if (len < 0 || len > 8) {
        return 0;
      }
      memcpy(p, ref, (size_t)len);
    } else {
      as_coff_put(p + 4, *used, 4);
    }
    memcpy(strings + *used, name, n + 1);
  }
  *used += n + 1;
  return 1;
}

static int as_coff_write(const ziran_elf_object *o, unsigned char **data, size_t *size,
                         char *error, size_t capacity) {
  AsCoffSection *layout = NULL;
  unsigned char *buf = NULL;
  const char *why = "invalid COFF object";
  uint64_t names = 4, pos;
  if (data) {
    *data = NULL;
  }
  if (size) {
    *size = 0;
  }
  if (error && capacity) {
    *error = 0;
  }
  if (!o || !data || !size || !o->sections || !o->section_count ||
      o->section_count > 0xfeff || (o->symbol_count && !o->symbols) ||
      (o->reloc_count && !o->relocs) || o->symbol_count > UINT32_MAX / 18 ||
      o->reloc_count > UINT32_MAX / 10) {
    goto fail;
  }
  why = "COFF allocation failed";
  layout = calloc(o->section_count, sizeof *layout);
  if (!layout) {
    goto fail;
  }
  pos = 20 + 40 * (uint64_t)o->section_count;
  for (size_t i = 0; i < o->section_count; ++i) {
    const ziran_elf_section *s = &o->sections[i];
    AsCoffSection *l = &layout[i];
    why = "invalid or unsupported COFF section";
    if (!as_coff_name(NULL, s->name, 1, NULL, &names) || s->comdat ||
        (s->flags & ~UINT64_C(7)) || s->align > 8192 || (s->align & (s->align - 1)) ||
        s->size > UINT32_MAX || (s->type && s->type != 1 && s->type != 8)) {
      goto fail;
    }
    unsigned alignment = 1;
    for (uint64_t a = s->align; a > 1; a >>= 1) {
      ++alignment;
    }
    l->flags = 0x40000000u | ((uint32_t)alignment << 20);
    if (s->flags & 1) {
      l->flags |= 0x80000000u;
    }
    if (s->flags & 4) {
      l->flags |= 0x20000000u;
    }
    if (s->type == 8) {
      l->flags |= 0x80;
    } else {
      l->flags |= (s->flags & 4) ? 0x20 : 0x40;
      if (s->size) {
        if (!s->data || pos + s->size > UINT32_MAX) {
          goto fail;
        }
        l->raw = (uint32_t)pos;
        pos += s->size;
      }
    }
  }
  why = "invalid or unsupported COFF symbol";
  for (size_t i = 0; i < o->symbol_count; ++i) {
    const ziran_elf_symbol *s = &o->symbols[i];
    if (!as_coff_name(NULL, s->name, 0, NULL, &names) || s->bind > 1 || s->type > 2 ||
        s->visibility || s->value > UINT32_MAX ||
        (!s->section && (!s->bind || s->value)) ||
        (s->section > o->section_count && s->section != 0xfff1)) {
      goto fail;
    }
  }
  why = "invalid COFF relocation reference";
  for (size_t i = 0; i < o->reloc_count; ++i) {
    const ziran_elf_reloc *r = &o->relocs[i];
    if (!r->section || r->section > o->section_count || !r->symbol ||
        r->symbol > o->symbol_count) {
      goto fail;
    }
    ++layout[r->section - 1].count;
  }
  why = "COFF object too large";
  for (size_t i = 0; i < o->section_count; ++i) {
    AsCoffSection *l = &layout[i];
    if (!l->count) {
      continue;
    }
    l->next = (uint32_t)pos;
    if (l->count > 65535) {
      l->flags |= 0x01000000;
      pos += 10;
    }
    pos += 10 * (uint64_t)l->count;
  }
  uint64_t str = pos + 18 * (uint64_t)o->symbol_count;
  uint64_t total = str + names;
  if (total > UINT32_MAX || total > SIZE_MAX) {
    goto fail;
  }
  why = "COFF allocation failed";
  buf = calloc(1, (size_t)total);
  if (!buf) {
    goto fail;
  }
  as_coff_put(buf, 0x8664, 2);
  as_coff_put(buf + 2, o->section_count, 2);
  as_coff_put(buf + 8, pos, 4);
  as_coff_put(buf + 12, o->symbol_count, 4);
  as_coff_put(buf + str, names, 4);
  names = 4;
  why = "invalid COFF name";
  for (size_t i = 0; i < o->section_count; ++i) {
    const ziran_elf_section *s = &o->sections[i];
    AsCoffSection *l = &layout[i];
    unsigned char *h = buf + 20 + 40 * i;
    if (!as_coff_name(h, s->name, 1, buf + str, &names)) {
      goto fail;
    }
    as_coff_put(h + 16, s->size, 4);
    as_coff_put(h + 20, l->raw, 4);
    as_coff_put(h + 24, l->next, 4);
    as_coff_put(h + 32, l->count > 65535 ? 65535 : l->count, 2);
    as_coff_put(h + 36, l->flags, 4);
    if (l->raw) {
      memcpy(buf + l->raw, s->data, s->size);
    }
    if (l->count > 65535) {
      /* The overflow record counts itself. */
      as_coff_put(buf + l->next, l->count + 1, 4);
      l->next += 10;
    }
  }
  for (size_t i = 0; i < o->symbol_count; ++i) {
    const ziran_elf_symbol *s = &o->symbols[i];
    unsigned char *p = buf + pos + 18 * i;
    if (!as_coff_name(p, s->name, 0, buf + str, &names)) {
      goto fail;
    }
    as_coff_put(p + 8, s->value, 4);
    as_coff_put(p + 12, s->section == 0xfff1 ? 0xffff : s->section, 2);
    p[14] = s->type == 2 ? 0x20 : 0;
    p[16] = s->bind ? 2 : 3;
  }
  for (size_t i = 0; i < o->reloc_count; ++i) {
    const ziran_elf_reloc *r = &o->relocs[i];
    AsCoffSection *l = &layout[r->section - 1];
    const ziran_elf_section *s = &o->sections[r->section - 1];
    unsigned width = r->type == 1 ? 8 : 4, type;
    int64_t a = r->addend;
    why = "COFF relocation outside initialized data";
    if (!l->raw || r->offset > s->size || width > s->size - r->offset) {
      goto fail;
    }
    why = "COFF relocation addend out of range";
    switch (r->type) {
    case 1:
      type = 1;
      break; /* ADDR64 */
    case 2:
    case 4:
      /* ELF measures from the field, REL32 from its end. */
      if (a < (int64_t)INT32_MIN - 4 || a > INT32_MAX - 4) {
        goto fail;
      }
      a += 4;
      type = 4;
      break;
    case 10:
    case 0x10003:
      if (a < INT32_MIN || a > (int64_t)UINT32_MAX) {
        goto fail;
      }
      type = r->type == 10 ? 2 : 3; /* ADDR32 or image-relative ADDR32NB */
      if (type == 3) {
        uint32_t target = o->symbols[r->symbol - 1].section;
        why = "ADDR32NB needs a section-defined symbol";
        if (!target || target > o->section_count) {
          goto fail;
        }
      }
      break;
    default:
      why = "unsupported AMD64 COFF relocation";
      goto fail;
    }
    as_coff_put(buf + l->raw + r->offset, (uint64_t)a, width);
    unsigned char *p = buf + l->next;
    as_coff_put(p, r->offset, 4);
    as_coff_put(p + 4, r->symbol - 1, 4);
    as_coff_put(p + 8, type, 2);
    l->next += 10;
  }
  free(layout);
  *data = buf;
  *size = (size_t)total;
  return 1;
fail:
  free(layout);
  free(buf);
  if (error && capacity) {
    snprintf(error, capacity, "%s", why);
  }
  return 0;
}
