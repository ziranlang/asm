#ifndef ZIRAN_ASM_H
#define ZIRAN_ASM_H

#include <stddef.h>
#include <stdint.h>

#ifndef ZIRAN_ASM_API
#define ZIRAN_ASM_API
#endif

/* Assemble preprocessed GNU x86-64 source. The .code16 and .code32 directives
 * change instruction defaults within the object. Returns 1 and an owned ELF64
 * relocatable object (release with free), or 0 with cleared outputs and a
 * diagnostic in error, if supplied. No source or object file I/O. */
ZIRAN_ASM_API int ziran_asm_x86_64(const char *source, size_t length,
                                   unsigned char **object, size_t *size, char *error,
                                   size_t capacity);

/* Same ownership contract for Windows AMD64 COFF and x64 SEH records. */
ZIRAN_ASM_API int ziran_asm_coff_x86_64(const char *source, size_t length,
                                        unsigned char **object, size_t *size,
                                        char *error, size_t capacity);

/* Expand in-memory NASM without file access. Free the result with free(). */
ZIRAN_ASM_API int ziran_nasm_expand(const char *text, size_t len, char **out,
                                    char *error, size_t capacity);

/* The SDK supplies borrowed include bytes and a resolved path, both valid
 * until lowering returns. Return NULL for a missing file. */
typedef struct {
  void *context;
  const char *path;
  const char *(*read)(void *context, const char *from, const char *name,
                      const char **resolved, size_t *length);
} ZiranAsmIncludes;

/* Each NASM input has independent macros and private labels. Link explicit
 * globals and externs into one portable program with a global main or Linux _start. */
typedef struct {
  const char *source;
  size_t length;
  const ZiranAsmIncludes *includes;
} ZiranNasmSource;

ZIRAN_ASM_API int ziran_asm_lower_nasm(const ZiranNasmSource *sources, size_t count,
                                       char **program, char *error, size_t capacity);

/* GNU ARM and AArch64 input uses the same ownership convention as x86-64.
 * ISA selection is independent of the host and the later ZX output target. */
ZIRAN_ASM_API int ziran_asm_lower_arm(const char *source, size_t length, char **program,
                                      char *error, size_t capacity);
ZIRAN_ASM_API int ziran_asm_lower_aarch64(const char *source, size_t length,
                                          char **program, char *error, size_t capacity);

/* The source path selects .arm.s / .arm32.s / .armv7.s or .arm64.s /
 * .aarch64.s. All other files use the specified x86-64 dialect. */
ZIRAN_ASM_API int ziran_asm_lower_file(const char *source, size_t length, int intel,
                                       const ZiranAsmIncludes *includes, char **program,
                                       char *error, size_t capacity);

/* Lower an x86-64 main or global NASM _start to owned C99 input. Free the
 * returned string with free(). Unsupported instructions fail during parsing. */
ZIRAN_ASM_API int ziran_asm_lower_x86_64(const char *source, size_t length, int intel,
                                         char **program, char *error, size_t capacity);

/* Direct scalar producer. The caller opens a parameterless i32 function
 * and discards it on error. Handles belong to that function. UINT32_MAX
 * signals a failed definition. No generated source is returned or parsed.
 * Currently accepts one main with 32-bit mov/add/sub and ret. */
typedef struct {
  void *context;
  uint32_t (*constant_i32)(void *, uint32_t bits);
  uint32_t (*add_i32)(void *, uint32_t left, uint32_t right);
  uint32_t (*sub_i32)(void *, uint32_t left, uint32_t right);
  int (*return_i32)(void *, uint32_t value);
} ZiranAsmIr;

ZIRAN_ASM_API int ziran_asm_ir_x86_64(const char *source, size_t length, int intel,
                                      const ZiranAsmIr *ir, char *error,
                                      size_t capacity);

/* Normalized i32 control flow for a main function. The callback borrows the
 * validated event stream until it returns. Targets index the first event of
 * the destination, including backward edges. Registers use x86 numbering.
 * Branch conditions are x86 condition codes, 16 means unconditional.
 * Version 1 emits only 32-bit arithmetic. Version 2 also admits byte and
 * word operations, placing the width (8, 16, 32) in condition for non-branch
 * arithmetic and moves. Registers 16..19 denote AH, CH, DH and BH. */
enum {
  ZIRAN_ASM_MOV,
  ZIRAN_ASM_ADD,
  ZIRAN_ASM_SUB,
  ZIRAN_ASM_CMP,
  ZIRAN_ASM_AND,
  ZIRAN_ASM_OR,
  ZIRAN_ASM_XOR,
  ZIRAN_ASM_TEST,
  ZIRAN_ASM_JUMP,
  ZIRAN_ASM_RETURN,
  ZIRAN_ASM_LOAD,
  ZIRAN_ASM_STORE,
  ZIRAN_ASM_LEA,
  ZIRAN_ASM_PUSH,
  ZIRAN_ASM_POP,
  ZIRAN_ASM_CALL,
  ZIRAN_ASM_SHL,
  ZIRAN_ASM_SHR,
  ZIRAN_ASM_SAR,
  ZIRAN_ASM_DIV,
  ZIRAN_ASM_IMUL,
  ZIRAN_ASM_CPUID,
  ZIRAN_ASM_XGETBV,
  ZIRAN_ASM_BT,
  ZIRAN_ASM_CMOV,
  ZIRAN_ASM_SET,
  ZIRAN_ASM_NEG,
  ZIRAN_ASM_NOT,
  ZIRAN_ASM_BSWAP,
  ZIRAN_ASM_DIRECTION,
  ZIRAN_ASM_MOVS,
  ZIRAN_ASM_STOS,
  ZIRAN_ASM_LODS,
  ZIRAN_ASM_CARRY,
  ZIRAN_ASM_WRITE_IF,
  ZIRAN_ASM_SYSCALL,
  ZIRAN_ASM_ABORT,
  ZIRAN_ASM_XMM,
  ZIRAN_ASM_X87,
  /* Unit v14 adds the high sign word and ZIRAN_ASM_SIGNED on DIV. */
  ZIRAN_ASM_SIGN_HIGH,
  ZIRAN_ASM_SCAN,   /* Unit v15, condition is one for reverse. */
  ZIRAN_ASM_TARGET, /* Unit v17 snapshots reg before the call pushes a token. */
  /* Unit v18 uses the shift count convention for all rotates. */
  ZIRAN_ASM_ROL,
  ZIRAN_ASM_ROR,
  ZIRAN_ASM_RCL,
  ZIRAN_ASM_RCR,
  ZIRAN_ASM_PRODUCT, /* Unit v22. Like DIV, reg names the explicit input. */
  ZIRAN_ASM_YMM,
  /* Unit v42. Console imports return an unsigned int in EAX. PUTCHAR
   * consumes the low byte of EDI. Both use ordinary guest returns. */
  ZIRAN_ASM_GETCHAR,
  ZIRAN_ASM_PUTCHAR
};

/* Unit v17 dispatch compares the full saved target with a zero-extended
 * guest text address in the high operand word. Low word is the step index. */
enum { ZIRAN_ASM_TARGET_EQ = 20, ZIRAN_ASM_TARGET_ABOVE = 21 };

typedef struct {
  uint32_t operand, line;
  unsigned char op, reg, immediate, condition;
} ZiranAsmStep;

typedef struct {
  unsigned version;
  void *context;
  int (*emit)(void *, const ZiranAsmStep *, size_t count);
} ZiranAsmFlow;

ZIRAN_ASM_API int ziran_asm_flow_x86_64(const char *source, size_t length, int intel,
                                        const ZiranAsmFlow *flow, char *error,
                                        size_t capacity);

/* Full-width scalar stream. The callback borrows all records for the
 * duration of emit. Arithmetic width and branch condition are independent.
 * Immediate operands carry the exact bits, including 64-bit movabs. */
typedef struct {
  uint64_t operand;
  uint32_t line;
  unsigned char op, reg, width, condition;
} ZiranAsmStep64;

/* Source registers are encoded as 0..19 in operand when the immediate bit
 * in reg is clear. Branches always name an instruction index. */
enum { ZIRAN_ASM_IMMEDIATE = 128 };

/* Flow64 version 3 also accepts local calls. CALL names the first step of
 * the callee. Its continuation is the next step, and its guest stack token
 * is the one-based ordinal of the call in source order.
 * Flow64 version 2 adds register transfers to guest memory and stack
 * operations. Memory operands store signed disp32 followed by four bytes
 * for base+1, index+1, scale and address size. A zero register field means
 * absent. Addresses are guest integers, never pointers into this stream. */
static inline int ziran_asm_base(uint64_t a) {
  return (int)((a >> 32) & 255) - 1;
}

static inline int ziran_asm_index(uint64_t a) {
  return (int)((a >> 40) & 255) - 1;
}

static inline unsigned ziran_asm_scale(uint64_t a) {
  return (a >> 48) & 255;
}

static inline unsigned ziran_asm_address_bits(uint64_t a) {
  return a >> 56;
}

typedef struct {
  unsigned version;
  void *context;
  int (*emit)(void *, const ZiranAsmStep64 *, size_t count);
} ZiranAsmFlow64;

ZIRAN_ASM_API int ziran_asm_flow64_x86_64(const char *source, size_t length, int intel,
                                          const ZiranAsmFlow64 *flow, char *error,
                                          size_t capacity);

/* Unit version 2 decomposes memory arithmetic and immediate stores. TEMP
 * is a full replacement scratch register private to one source instruction.
 * No branch targets its intermediate steps. For an extending MOV, condition
 * contains the input width with SIGNED set for sign extension. */
/* Unit v13 x87 stack operations use condition for the operation, reg for
 * ST(i) and operand for a second stack index or memory descriptor. */
enum {
  ZIRAN_FP_CLEAR,
  ZIRAN_FP_ONE,
  ZIRAN_FP_LOAD,
  ZIRAN_FP_STORE,
  ZIRAN_FP_DUP,
  ZIRAN_FP_POP,
  ZIRAN_FP_SWAP,
  ZIRAN_FP_ADD_POP,
  ZIRAN_FP_SUB,
  ZIRAN_FP_RSUB,
  ZIRAN_FP_LOG,
  ZIRAN_FP_ATAN,
  ZIRAN_FP_ROUND,
  ZIRAN_FP_EXP,
  ZIRAN_FP_SCALE,
  ZIRAN_FP_SIN,
  ZIRAN_FP_COS,
  ZIRAN_FP_SINCOS
};

/* Unit v12 scalar SSE and packed register operations. reg is the
 * destination, operand is the source. GPR marks an integer source and
 * INT64 the integer precision for conversions. Width is the floating
 * precision (destination precision for float-to-float conversions). */
enum {
  ZIRAN_XMM_MERGE,
  ZIRAN_XMM_INSERT,
  ZIRAN_XMM_EXTRACT,
  ZIRAN_XMM_COPY,
  ZIRAN_XMM_XOR,
  ZIRAN_XMM_AND,
  ZIRAN_XMM_OR,
  ZIRAN_XMM_FROM_INT,
  ZIRAN_XMM_TRUNC,
  ZIRAN_XMM_CONVERT,
  ZIRAN_XMM_COMPARE,
  ZIRAN_XMM_ADD,
  ZIRAN_XMM_SUB,
  ZIRAN_XMM_MUL,
  ZIRAN_XMM_DIV,
  ZIRAN_XMM_MIN,
  ZIRAN_XMM_MAX,
  ZIRAN_XMM_SQRT,
  /* Unit v15. Packed transfers carry the full memory descriptor in operand.
   * Register 16 is private to a memory-source instruction. SHUFFLE stores
   * the source in bits 0..7 and the immediate in bits 8..15. */
  ZIRAN_XMM_LOAD,
  ZIRAN_XMM_STORE,
  ZIRAN_XMM_SHUFFLE,
  ZIRAN_XMM_EQ_BYTE,
  ZIRAN_XMM_BYTE_MASK,
  /* Unit v16 marks aligned packed memory and nearest-even conversions. */
  ZIRAN_XMM_ROUND_INT,
  /* Unit v20 packed SSE arithmetic, conversions and lane operations. */
  ZIRAN_XMM_SHUF_PS,
  ZIRAN_XMM_ADD_PS,
  ZIRAN_XMM_SUB_PS,
  ZIRAN_XMM_MUL_PS,
  ZIRAN_XMM_DIV_PS,
  ZIRAN_XMM_MIN_PS,
  ZIRAN_XMM_MAX_PS,
  ZIRAN_XMM_LT_PS,
  ZIRAN_XMM_AND_NOT,
  ZIRAN_XMM_INT_PS,
  ZIRAN_XMM_TRUNC_PS,
  ZIRAN_XMM_ROUND_PS,
  ZIRAN_XMM_PACK_I16,
  ZIRAN_XMM_UNPACK_8,
  ZIRAN_XMM_UNPACK_16,
  ZIRAN_XMM_UNPACK_32,
  ZIRAN_XMM_UNPACK_64,
  ZIRAN_XMM_MASK_PS,
  /* Unit v21 packed integers. Immediate counts use operand bits 8..15. */
  ZIRAN_XMM_PADDW,
  ZIRAN_XMM_PSUBW,
  ZIRAN_XMM_PADDD,
  ZIRAN_XMM_PSUBD,
  ZIRAN_XMM_PADDSW,
  ZIRAN_XMM_PMULLW,
  ZIRAN_XMM_PMULHUW,
  ZIRAN_XMM_PACKUSWB,
  ZIRAN_XMM_PSHUFB,
  ZIRAN_XMM_PSHUFLW,
  ZIRAN_XMM_PSHUFHW,
  ZIRAN_XMM_PSRLW,
  ZIRAN_XMM_PSRAW,
  ZIRAN_XMM_PSLLD,
  ZIRAN_XMM_PSRLD,
  ZIRAN_XMM_PSLLQ,
  ZIRAN_XMM_PSRLQ,
  ZIRAN_XMM_PSLLDQ,
  ZIRAN_XMM_PSRLDQ,
  ZIRAN_XMM_EXTENDED,
  ZIRAN_XMM_ALIGNED = 64,
  ZIRAN_XMM_KIND = 63,
  ZIRAN_XMM_INT64 = 64,
  ZIRAN_XMM_GPR = 128
};

/* Unit v27 marks the synthetic first jump of a linked _start image in
 * reg. The consumer supplies the process stack and rejects a top-level RET. */
enum { ZIRAN_ASM_PROCESS_ENTRY = 1 };

/* Unit v26 YMM steps have width 32 bytes. LOAD/STORE carry the usual
 * memory descriptor. Otherwise operand bytes are the two source registers
 * and the control byte. Register 16 holds a checked memory input. */
enum {
  ZIRAN_YMM_ROUND = 64,
  ZIRAN_YMM_FMA213,
  ZIRAN_YMM_FMA231
};

/* Unit v25 extends the packed operation space. Operand bytes from low to
 * high are source register, control byte and operation selector. */
enum {
  ZIRAN_XMM_AESENC,
  ZIRAN_XMM_AESENCLAST,
  ZIRAN_XMM_AESKEYGENASSIST,
  ZIRAN_XMM_PCLMULQDQ
};

/* Unit version 11 adds SYSCALL and terminal HLT/UD2 (ABORT). The low
 * operand word is the guest return PC. When condition is one, the high
 * word is a proven EAX value. reg is a proven console descriptor (0..2)
 * or 255. Other arguments and dynamic numbers come from the guest GPRs. */
/* Unit version 10 adds CLC/STC (operand 0/1) and CMPXCHG. WRITE_IF
 * preserves the entire register on a false predicate, even at width 32. */
/* Unit version 9 adds direction changes (operand 0 forward, 1 backward)
 * and string transfers. The latter carry address width in operand and
 * set condition to 1 when repeated by the count register. */
/* Unit v24 SHL/SHR can receive bits from a second register. */
enum { ZIRAN_ASM_DOUBLE_SHIFT = 16 };

/* Unit v23 LOAD/STORE for memory bit strings. The low four condition
 * bits select a signed register index in bits, rounded down to a word. */
enum { ZIRAN_ASM_BIT_STRING = 32 };

/* Unit v19 permits unreachable instructions. ADD/SUB with USE_CARRY
 * consume CF. CARRY operand 2 toggles CF. BT condition selects the write. */
enum {
  ZIRAN_ASM_USE_CARRY = 2,
  ZIRAN_ASM_BIT_SET = 1,
  ZIRAN_ASM_BIT_RESET = 2,
  ZIRAN_ASM_BIT_FLIP = 3
};

/* Unit version 8 adds exchange operations. SAVED, like TEMP, is local to
 * one instruction. Paired LOAD and STORE with LOCKED in condition must
 * execute indivisibly, including for an implicit lock on memory XCHG.
 * No intervening step can branch or change the address registers. */
enum { ZIRAN_ASM_SAVED = 21, ZIRAN_ASM_LOCKED = 1 };

/* Unit version 7 adds conditional writes and unary integer operations.
 * CMOV and SET use the same condition numbers as conditional jumps. */
/* Unit version 6 adds CPU queries and register bit tests. */
/* Unit version 5 adds truncating signed multiply with CF and OF. */
/* Unit version 4 adds unsigned DIV. reg names the divisor, including TEMP.
 * The dividend and results use the implicit x86 register pair. */
/* Unit version 3 adds shifts with masked immediate counts or CL. */
/* ADD/SUB with KEEP_CARRY in condition implement INC/DEC. */
enum { ZIRAN_ASM_TEMP = 20, ZIRAN_ASM_SIGNED = 128, ZIRAN_ASM_KEEP_CARRY = 1 };

/* Borrowed static sections use the portable guest layout. Bytes are NULL
 * for zero-filled storage. Initializers include resolved data relocations. */
typedef struct {
  const unsigned char *bytes;
  uint32_t base, size;
  int writable;
} ZiranAsmSection;

enum { ZIRAN_ASM_UNIT_VERSION = 48 };

typedef struct {
  unsigned version;
  void *context;
  int (*emit)(void *, const ZiranAsmStep64 *, size_t count, const ZiranAsmSection *,
              size_t sections);
} ZiranAsmUnit;

enum { ZIRAN_ARM_ALWAYS = 10, ZIRAN_ARM_PREDICATES = 15 };
enum { ZIRAN_ARM_KEEP, ZIRAN_ARM_INC, ZIRAN_ARM_INV, ZIRAN_ARM_NEG };

/* Unit v28 arithmetic and logical instructions can shift a register before
 * use. transform is SHL, SHR, SAR or ROR, the low operand word is the source
 * register and the high word is a count or ZIRAN_ARM_COUNT_REG plus a GPR.
 * The layout of unmodified operands and conditional selects is unchanged. */
enum { ZIRAN_ARM_COUNT_REG = 256 };

/* Unit v29. AArch64 extends the low 8, 16, 32 or 64 bits before shifting
 * left by the high operand word (0..4). Keep the signed group in width order. */
enum {
  ZIRAN_ARM_UXTB = 128, ZIRAN_ARM_UXTH, ZIRAN_ARM_UXTW, ZIRAN_ARM_UXTX,
  ZIRAN_ARM_SXTB, ZIRAN_ARM_SXTH, ZIRAN_ARM_SXTW, ZIRAN_ARM_SXTX
};

/* Unit v30. AArch64 AND with flags sets N and Z from the width-truncated
 * result and clears C and V. TST discards the result using destination 32. */

/* Unit v31. Invert the right operand after shifting, independently of NZCV. */
enum { ZIRAN_ARM_SET_FLAGS = 1, ZIRAN_ARM_INVERT_RIGHT = 2 };

/* Unit v32. DIV takes two same-width registers and preserves NZCV. Zero
 * divisors produce zero and signed minimum divided by -1 wraps to minimum. */
enum { ZIRAN_ARM_SIGNED_DIV = 4 };

/* Unit v33. Field transforms take a register or immediate in the low word
 * and three bytes (source offset, destination offset, width) above it.
 * MOV replaces the register. OR keeps left outside the destination field. */
enum { ZIRAN_ARM_FIELD_U = 136, ZIRAN_ARM_FIELD_S };

/* Unit v34. Unary MOV transforms read the low operand register. EXTR uses
 * OR with left as the high register and the high operand word as the shift. */
enum {
  ZIRAN_ARM_CLZ = 138,
  ZIRAN_ARM_CLS,
  ZIRAN_ARM_CTZ,
  ZIRAN_ARM_CNT,
  ZIRAN_ARM_ABS,
  ZIRAN_ARM_RBIT,
  ZIRAN_ARM_REV16,
  ZIRAN_ARM_REV32,
  ZIRAN_ARM_REV64,
  ZIRAN_ARM_REVSH,
  ZIRAN_ARM_EXTR
};

/* Unit v35. IMUL reads left and the low operand register. LONG widens
 * 32-bit factors. For ARM32 LONG, dst and the high operand register form
 * the low/high result pair and optional accumulator. Otherwise the high
 * operand word names the accumulator when ACC is set. HIGH returns the
 * upper half of a 64x64 product. All these forms preserve NZCV. */
enum {
  ZIRAN_ARM_MUL_LONG = 8,
  ZIRAN_ARM_MUL_SIGNED = 16,
  ZIRAN_ARM_MUL_SUB = 32,
  ZIRAN_ARM_MUL_ACC = 64,
  ZIRAN_ARM_MUL_HIGH = 128
};

/* Unit v36. ARM32 SET_FLAGS on a product or logical result updates N
 * and Z at result width, preserving V and C. A rotated immediate replaces
 * C with its top bit before inversion. Register pair products test all 64 bits. */
enum { ZIRAN_ARM_ROTATED_IMMEDIATE = 2 };

/* Unit v37. ARM32 flag-setting shifts use MOV with a shifted operand.
 * Logical operations take carry from the last shifted bit before inversion.
 * Zero counts preserve carry. RRX shifts once with incoming carry in bit 31. */
enum { ZIRAN_ARM_RRX = 149 };

/* Unit v38. ADD/SUB consume C when requested. Reverse SUB exchanges the
 * operands after shifting. SUB with carry subtracts an extra (1 - C). */
enum { ZIRAN_ARM_CARRY_IN = 4, ZIRAN_ARM_REVERSE = 8 };

/* Unit v39. ARM32 byte/halfword extensions rotate the source right by the
 * high operand word before extending. A64 min/max use unconditional CMOV
 * comparing left and operand without changing the condition flags. */
enum { ZIRAN_ARM_SMIN = 4, ZIRAN_ARM_SMAX, ZIRAN_ARM_UMIN, ZIRAN_ARM_UMAX };

/* Unit v40. AArch64 conditional CMP and ADD discard the result and write
 * NZCV on both paths. The low operand word holds the register or imm5 and
 * the high word holds the four literal flags for a false predicate. */
enum { ZIRAN_ARM_CONDITIONAL_COMPARE = 16 };

/* Unit v41. ARM32 PKH uses OR and keeps one halfword of left. The high
 * operand word gives the LSL (BT) or ASR (TB) amount. Parallel extensions
 * rotate by that word and extend bytes 0 and 2 into independent halfwords.
 * ADD accumulates each halfword separately. All six forms preserve NZCV. */
enum { ZIRAN_ARM_PKHBT = 150, ZIRAN_ARM_PKHTB, ZIRAN_ARM_UXTB16, ZIRAN_ARM_SXTB16 };

/* Unit v43. ARM32 HIGH takes the top word after signed 32x32 multiply
 * and optional accumulation into the high word. ROUND adds 2^31 before
 * extracting it. ADD_WORDS adds the two LONG destinations independently. */
enum { ZIRAN_ARM_ROUND_HIGH = 154, ZIRAN_ARM_ADD_WORDS };

/* Unit v44. Signed IMUL selects bottom/top halves of left and right.
 * WB/WT use the whole left word and shift the product right by 16.
 * Single-word accumulation sets sticky Q on signed overflow. MOV with
 * MRS reads APSR into dst. MSR writes the selected fields from operand. */
enum {
  ZIRAN_ARM_MUL_BB = 156,
  ZIRAN_ARM_MUL_BT,
  ZIRAN_ARM_MUL_TB,
  ZIRAN_ARM_MUL_TT,
  ZIRAN_ARM_MUL_WB,
  ZIRAN_ARM_MUL_WT,
  ZIRAN_ARM_MRS,
  ZIRAN_ARM_MSR_NZCVQ,
  ZIRAN_ARM_MSR_G,
  ZIRAN_ARM_MSR_NZCVQG
};

/* Unit v46. ARM32 packed OR rows read left and operand before writing dst.
 * SEL reads APSR.GE. Other rows combine the LANES marker with these bits.
 * CROSS exchanges the right halfwords and reverses SUB in the high lane.
 * Plain arithmetic updates GE. HALF and SAT preserve it. */
enum {
  ZIRAN_ARM_SEL = 191,
  ZIRAN_ARM_LANES = 192,
  ZIRAN_ARM_LANE_SIGNED = 1,
  ZIRAN_ARM_LANE_HALF = 2,
  ZIRAN_ARM_LANE_SAT = 4,
  ZIRAN_ARM_LANE_16 = 8,
  ZIRAN_ARM_LANE_SUB = 16,
  ZIRAN_ARM_LANE_CROSS = 32
};

/* Unit v47. ARM32 IMUL reduces signed halfword products, optionally
 * exchanging the right halves (X) and subtracting the second product.
 * SAD8 sums unsigned byte distances. ACC and LONG use the ordinary IMUL
 * accumulator layout. Only single-word dual products can set sticky Q. */
enum {
  ZIRAN_ARM_DUAL_ADD = 166,
  ZIRAN_ARM_DUAL_ADD_X,
  ZIRAN_ARM_DUAL_SUB,
  ZIRAN_ARM_DUAL_SUB_X,
  ZIRAN_ARM_SAD8
};

/* Unit v48. Saturating ADD/SUB optionally double and clip operand first.
 * Saturating MOV carries the limit width in bits 32..39, optional shift
 * amount in 40..47 and ASR in bit 48. All forms preserve sticky Q. */
enum {
  ZIRAN_ARM_QSAT = 171,
  ZIRAN_ARM_QDOUBLE,
  ZIRAN_ARM_SSAT,
  ZIRAN_ARM_USAT,
  ZIRAN_ARM_SSAT16,
  ZIRAN_ARM_USAT16
};

/* Register-only ARM stream. Branch targets and entry are row indices.
 * Predicates are eq, ne, lt, le, gt, ge, lo, ls, hi, hs, always, mi, pl, vs, vc.
 * A nonzero jump width tests left against zero, optionally masked to bit
 * (immediate - 1). CMOV transforms its false operand before selection.
 * Register 32 reads as zero. The stream is borrowed for one call. */
typedef struct {
  uint64_t operand;
  uint32_t line;
  unsigned char op, width, dst, left, immediate, predicate, flags, transform;
} ZiranArmStep;

typedef int (*ZiranArmEmit)(void *, const ZiranArmStep *, size_t count,
                            unsigned entry, unsigned bits);
ZIRAN_ASM_API int ziran_asm_direct_file(const char *source, size_t length, int intel,
                                        const ZiranAsmIncludes *includes,
                                        const ZiranAsmUnit *unit, ZiranArmEmit arm,
                                        char *error, size_t capacity);

/* Direct single-source lowering uses the same architecture selection and
 * include origins as lower_file. Unsupported architectures fail before emit. */
ZIRAN_ASM_API int ziran_asm_unit_file(const char *source, size_t length, int intel,
                                      const ZiranAsmIncludes *includes,
                                      const ZiranAsmUnit *unit, char *error,
                                      size_t capacity);

ZIRAN_ASM_API int ziran_asm_unit_x86_64(const char *source, size_t length, int intel,
                                        const ZiranAsmUnit *unit, char *error,
                                        size_t capacity);

/* Ordered NASM v45. A JUMP with this condition dispatches the full saved
 * target through a sorted table. Its low operand word names the miss trap,
 * the high word counts the following TARGET_EQ records. Those records are
 * data, not fallthrough instructions. Each maps one guest address (high)
 * to a step index (low). A unit has at most one such table. */
enum { ZIRAN_ASM_TARGET_TABLE = 22 };

/* Ordered NASM translation units with private labels and an exported main.
 * The same include provider and declaration rules apply as for C output. */
ZIRAN_ASM_API int ziran_asm_unit_nasm(const ZiranNasmSource *sources, size_t count,
                                      const ZiranAsmUnit *unit, char *error,
                                      size_t capacity);

/* Same ordered link and version rules, with exclusive access to the step
 * buffer for the duration of emit. Only the first count records are valid.
 * The consumer can rewrite up to capacity records but must neither free nor
 * retain the buffer. Section bytes remain read-only. */
typedef int (*ZiranAsmEdit)(void *, ZiranAsmStep64 *, size_t count, size_t capacity,
                            const ZiranAsmSection *, size_t sections);
ZIRAN_ASM_API int ziran_asm_edit_nasm(const ZiranNasmSource *sources, size_t count,
                                      unsigned version, void *context,
                                      ZiranAsmEdit emit, char *error, size_t capacity);

/* Ordered link with bounded source lookahead. The host may run consume on
 * a worker while it runs expand on the calling thread. Both tasks must be
 * called exactly once and finish before pair returns. Include providers
 * must tolerate reads from later units before a preceding error. The
 * final emitter always runs on the caller after the last pair has joined. */
typedef void (*ZiranAsmTask)(void *);
typedef void (*ZiranAsmPair)(void *host, ZiranAsmTask consume, void *current,
                             ZiranAsmTask expand, void *next);
ZIRAN_ASM_API int ziran_asm_pipeline_nasm(const ZiranNasmSource *sources, size_t count,
                                          unsigned version, void *context,
                                          ZiranAsmEdit emit, ZiranAsmPair pair,
                                          void *host, char *error, size_t capacity);

/* As above, with optional reads during expansion for units with NULL source.
 * Each such unit needs a path and a declared length. Return nonzero after
 * filling exactly length bytes. The buffer is borrowed only for this call. */
typedef int (*ZiranNasmRead)(const ZiranAsmIncludes *includes, char *bytes,
                             size_t length);
ZIRAN_ASM_API int ziran_asm_stream_nasm(const ZiranNasmSource *sources, size_t count,
                                        unsigned version, void *context,
                                        ZiranAsmEdit emit, ZiranAsmPair pair,
                                        void *host, ZiranNasmRead read, char *error,
                                        size_t capacity);

#endif
