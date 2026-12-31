/* Grow through the ELF section-number boundary with repeated local names. */
#include "../section_table.inc"
#include <assert.h>
#include <stdio.h>

int main(void) {
  AsmSections table = {0};
  assert(!as_sections_get(&table, "", 6, 16));
  assert(as_sections_get(&table, ".text", 6, 16) == 1);
  assert(as_sections_get(&table, ".text", 6, 1) == 1);
  assert(table.items[0].align == 16);
  while (table.count < ASM_LAST_SECTION) {
    table.first_private = table.count;
    assert(as_sections_get(&table, ".text", 6, 16) == 1);
    unsigned n = as_sections_get(&table, ".data", 3, 4);
    assert(n == table.first_private + 1);
    assert(as_sections_get(&table, ".data", 3, 4) == n);
    assert(!table.info[n].capacity && !table.info[n].base && !table.info[n].referenced);
    table.info[n].base = UINT64_C(0x80000000) + n;
    table.info[n].capacity = n * 3;
    table.info[n].referenced = n % 3;
    if (n == 2) {
      table.items[1].data = as_name("preserved");
      assert(table.items[1].data);
    }
    assert(as_sections_get(&table, ".bss", 3, 32) == n + 1);
    assert(table.items[n].type == 8 && table.items[n].align == 32);
  }
  assert(table.count == ASM_LAST_SECTION);
  assert(as_sections_get(&table, ".text", 6, 16) == 1);
  assert(!as_sections_get(&table, ".rodata", 2, 4));
  assert(!strcmp(table.items[1].data, "preserved"));
  assert(table.info[0].base == 0);
  for (unsigned n = 2; n < table.count; n += 2) {
    assert(!strcmp(table.items[n - 1].name, ".data"));
    assert(table.info[n].base == UINT64_C(0x80000000) + n);
    assert(table.info[n].capacity == n * 3);
    assert(table.info[n].referenced == (int)(n % 3));
    assert(!table.info[n + 1].base);
  }
  printf("%u sections, %u private data/BSS pairs, reserved index rejected\n",
         table.count, (table.count - 1) / 2);
  as_sections_free(&table);
  assert(!table.items && !table.info && !table.capacity && !table.count);
  as_sections_free(&table);
  return 0;
}
