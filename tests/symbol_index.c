#include "../symbol_index.inc"
#include <assert.h>
#include <stdio.h>

int main(void) {
  enum { count = 32768 };

  AsmNames names = {0};
  ziran_elf_symbol *symbols = NULL;
  as_names_clear(&names);
  assert(!as_names_find(&names, NULL, NULL, 0, "missing", 7));
  for (unsigned i = 0; i < count; ++i) {
    if (!(i % 1024)) {
      symbols = realloc(symbols, (i + 1024) * sizeof *symbols);
      assert(symbols);
    }
    char *key = malloc(32);
    assert(key);
    snprintf(key, 32, "scope%u.loop", i);
    symbols[i] = (ziran_elf_symbol){.name = key};
    assert(as_names_add(&names, symbols, i + 1));
  }
  assert(names.count == count);
  for (unsigned i = 0; i < count; ++i) {
    char scope[32];
    size_t prefix = (size_t)snprintf(scope, sizeof scope, "scope%u", i);
    const char *name = symbols[i].name;
    assert(as_names_find(&names, symbols, NULL, 0, name, strlen(name)) == i + 1);
    assert(as_names_find(&names, symbols, scope, prefix, ".loop+4", 5) == i + 1);
    assert(!as_names_find(&names, symbols, scope, prefix, ".Loop", 5));
  }
  /* Keep a single declared import across a unit boundary. A private name
   * in the next unit can use the old spelling without changing its owner. */
  as_names_clear(&names);
  assert(as_names_add(&names, symbols, 1025));
  const char *saved = symbols[1].name;
  symbols[1].name = symbols[0].name;
  assert(as_names_add(&names, symbols, 2));
  assert(!as_names_add(&names, symbols, 1));
  assert(as_names_find(&names, symbols, NULL, 0, "scope0.loop", 11) == 2);
  assert(as_names_find(&names, symbols, "scope1024", 9, ".loop", 5) == 1025);
  assert(names.count == 2);
  symbols[1].name = saved;
  for (unsigned i = 0; i < count; ++i) {
    free((void *)symbols[i].name);
  }
  free(symbols);
  /* A hash match still requires exact byte equality across both slices. */
  as_names_clear(&names);
  ziran_elf_symbol pair[] = {{.name = "costarring"}, {.name = "liquid"}};
  assert(as_name_hash("co", 2, "starring", 8) == as_name_hash(NULL, 0, "liquid", 6));
  assert(as_names_add(&names, pair, 1) && as_names_add(&names, pair, 2));
  assert(as_names_find(&names, pair, "co", 2, "starring", 8) == 1);
  assert(as_names_find(&names, pair, NULL, 0, "liquid", 6) == 2);
  free(names.slots);
  puts(
      "32768 scoped symbols, relocation, duplicate spelling and unit isolation passed");
  return 0;
}
