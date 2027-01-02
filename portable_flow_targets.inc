/* One balanced search per unit. Only named instructions can be targeted.
 * The snapshot is private and survives the ordinary CALL stack write. */
typedef struct {
  uint32_t address, step;
} FlowTarget;

static int flow_target_order(const void *left, const void *right) {
  const FlowTarget *x = left, *y = right;
  return (x->address > y->address) - (x->address < y->address);
}

static int flow_target_tree(Assembler *a, const FlowTarget *items, size_t n) {
  if (n == 1) {
    uint64_t key = (uint64_t)items->address << 32;
    return flow_step(a, (ZiranAsmStep64){.op = ZIRAN_ASM_JUMP,
                                         .condition = ZIRAN_ASM_TARGET_EQ,
                                         .operand = key | items->step}) &&
           flow_step(a, (ZiranAsmStep64){.op = ZIRAN_ASM_ABORT});
  }
  size_t mid = n / 2;
  uint64_t pivot = (uint64_t)items[mid - 1].address << 32;
  size_t at = a->portable->used;
  if (!flow_step(a, (ZiranAsmStep64){.op = ZIRAN_ASM_JUMP,
                                     .condition = ZIRAN_ASM_TARGET_ABOVE,
                                     .operand = pivot}) ||
      !flow_target_tree(a, items, mid)) {
    return 0;
  }
  a->portable->steps[at].operand |= a->portable->used;
  return flow_target_tree(a, items + mid, n - mid);
}

static int flow_targets(Assembler *a, const uint32_t *labels, uint32_t count) {
  FlowTarget *items = malloc(a->nsym * sizeof *items);
  if (!items) {
    return as_fail(a, "cannot allocate IR indirect targets");
  }
  size_t n = 0;
  for (size_t i = 0; i < a->nsym; i++) {
    const ziran_elf_symbol *s = a->symbols + i;
    if (s->section == 1 && labels[i + 1] && labels[i + 1] <= count) {
      items[n++] =
          (FlowTarget){(uint32_t)lower_text_address(s->value), labels[i + 1] - 1};
    }
  }
  qsort(items, n, sizeof *items, flow_target_order);
  size_t used = 0;
  for (size_t i = 0; i < n; i++) {
    if (used && items[used - 1].address == items[i].address) {
      continue;
    }
    items[used++] = items[i];
  }
  int ok =
      used ? flow_target_tree(a, items, used) : as_fail(a, "no indirect IR targets");
  free(items);
  return ok;
}
