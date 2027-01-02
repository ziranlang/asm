/* One balanced search per unit. Only named instructions can be targeted.
 * The snapshot is private and survives the ordinary CALL stack write. */
typedef struct {
  uint32_t address, step;
} FlowTarget;

/* A leaf checks up to three addresses and traps on a miss. For two
 * or three targets this takes no more comparisons in the worst case
 * than splitting down to singletons. With k leaves the tree contains
 * n equality checks, k traps and k-1 splits. */
enum { FLOW_LEAF = 3 };

static void flow_target_tree(ZiranAsmStep64 *steps, size_t at, const FlowTarget *items,
                             size_t n, size_t leaves, unsigned line) {
  if (leaves == 1) {
    for (size_t i = 0; i < n; ++i) {
      uint64_t key = (uint64_t)items[i].address << 32;
      steps[at++] = (ZiranAsmStep64){.op = ZIRAN_ASM_JUMP,
                                     .condition = ZIRAN_ASM_TARGET_EQ,
                                     .operand = key | items[i].step,
                                     .line = line};
    }
    steps[at] = (ZiranAsmStep64){.op = ZIRAN_ASM_ABORT, .line = line};
    return;
  }
  size_t left = leaves / 2, mid = FLOW_LEAF * left;
  size_t right = at + mid + 2 * left;
  uint64_t pivot = (uint64_t)items[mid - 1].address << 32;
  steps[at] = (ZiranAsmStep64){.op = ZIRAN_ASM_JUMP,
                               .condition = ZIRAN_ASM_TARGET_ABOVE,
                               .operand = pivot | right,
                               .line = line};
  flow_target_tree(steps, at + 1, items, mid, left, line);
  flow_target_tree(steps, right, items + mid, n - mid, leaves - left, line);
}

static int flow_targets(Assembler *a, const FlowTarget *items, size_t n) {
  Portable *p = a->portable;
  if (!n) {
    return as_fail(a, "no indirect IR targets");
  }
  /* Reserve the guard and entire tree before taking any step pointers.
   * Both the symbol and step arrays are bounded by ASM_LIMIT. */
  size_t leaves = (n + FLOW_LEAF - 1) / FLOW_LEAF;
  /* Small searches cost less as ordinary branches. Large compact units
   * can lower one multi-way edge without materializing the search tree. */
  int table = p->flow->linked && p->flow->unit->version >= 45 && n >= 32;
  size_t end = p->used + n + (table ? 2 : 2 * leaves);
  if (end > p->capacity && !flow_grow(a, end)) {
    return 0;
  }
  p->steps[p->used] = (ZiranAsmStep64){.op = ZIRAN_ASM_ABORT, .line = p->line};
  if (table) {
    ZiranAsmStep64 *header = &p->steps[p->used + 1];
    *header = (ZiranAsmStep64){.op = ZIRAN_ASM_JUMP,
                               .condition = ZIRAN_ASM_TARGET_TABLE,
                               .operand = ((uint64_t)n << 32) | p->used,
                               .line = p->line};
    for (size_t i = 0; i < n; ++i) {
      header[i + 1] = (ZiranAsmStep64){.op = ZIRAN_ASM_JUMP,
                                       .condition = ZIRAN_ASM_TARGET_EQ,
                                       .operand = ((uint64_t)items[i].address << 32) |
                                                  items[i].step,
                                       .line = p->line};
    }
  } else {
    flow_target_tree(p->steps, p->used + 1, items, n, leaves, p->line);
  }
  p->used = end;
  return 1;
}
