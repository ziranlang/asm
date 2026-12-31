/* PSHUFB uses the same byte selectors for register and memory operands.
 * Stage a checked memory read in D before the lane loop snapshots the old
 * destination there. Only legacy XMM memory controls require alignment. */
static int vector_lane_source(Assembler *a, Operand right, Operand d, int w, int vex) {
  if (right.kind != MEM) {
    return vector_read(a, "B", right, w);
  }
  if (w != 8 || (right.width && right.width != d.width)) {
    return as_fail(a, "expected byte shuffle control matching destination width");
  }
  return vector_memory(a, right, d.width, !vex && d.kind == XMM, "D", 0, 0) &&
         lower_emit(a, "for(i=0;i<%d;++i)B[i]=(D[i/8]>>(8*(i&7)))&255;", d.width / 8);
}
