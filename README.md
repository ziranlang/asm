# Assembly for ZX and native x86-64 objects

Use `assemble(source)` from `ziran/asm/asm.c` to turn preprocessed text into an
array of bytes containing an ELF64 relocatable object. Invalid source throws.
For example, `answer: mov $42, %eax` followed by `ret` emits `b8 2a 00 00 00 c3`
in `.text`. Add `.globl answer` to call it from another translation unit.

Native C99 callers include `ziran_asm.h` and compile `ziran_asm.c` together with
`../elf/ziran_elf.c` and `-lm`. `ziran_asm_x86_64` accepts a pointer and byte
length, writes a malloc-owned object and size, and returns one. Free the object
with `free`. Failure clears the outputs and supplies a bounded diagnostic. A
compiler driver can preprocess `.S` with `ziran/cpp` first. An in-memory code
generator can pass text directly. The assembler performs no file or process I/O.

Use `assembleCoff(source)` or `ziran_asm_coff_x86_64` for a Windows AMD64
COFF object. The same parser, encoder and symbol tables feed both writers.
The COFF writer stores addends in the section data. For Windows stack unwinding,
start `.seh_proc name` at the matching label, describe the prologue with
`.seh_pushreg`, `.seh_setframe`, `.seh_stackalloc`, `.seh_savereg` and
`.seh_savexmm`, then mark `.seh_endprologue` and `.seh_endproc`. The assembler
writes version 1 [x64 unwind information](https://learn.microsoft.com/en-us/cpp/build/exception-handling-x64)
in `.xdata` with image-relative references in `.pdata`. Exception handlers,
chained unwind records and ELF call-frame directives in COFF are unsupported.

## Portable ZX programs

`ziran build main.s -o main.zx` reads AT&T syntax. Use `.intel_syntax noprefix`
for Intel order or give the source a `.asm` suffix. Run `ziran run main.zx`.
The x86-64 `main` entry returns its status in `%eax`. NASM can instead
export `_start` for the Linux process entry convention described below.

Clang output can keep its quoted `.file` and `.ident` records, address
significance markers, function sizes, frame directives and mergeable read-only
constant pools. The portable image preserves the constant data. The native
unwind tables are separate from guest memory. A function end label can define
its size but cannot be a jump target. Test with `python3 tests/portable.py`
from this module in a built SDK with Clang 19 and a native x86-64 C compiler.

Choose the input architecture independently of the build machine. Use
`main.arm.s`, `main.arm32.s` or `main.armv7.s` for ARMv7, with `.arm` or
`.thumb` in the source. Use `main.aarch64.s` or `main.arm64.s` for AArch64.
These GNU assembly inputs lower to typed C99 in memory and then to the same
portable ZX format. Return the status in `r0` or `w0`. The SDK uses the
source path to select the parser and rejects unsupported instructions.

```sh
./ziran build main.aarch64.s --target zx -o main.zx
./ziran run main.zx
./ziran build main.zx --target asm --arch arm32 -o main-linux-armv7.s
```

C99 callers can select `ziran_asm_lower_arm` or `ziran_asm_lower_aarch64`
directly. Both return owned compiler input on success, like the x86-64
lowerer. Run `tests/arm_sdk.py` for file routing and `tests/arm32.py` and
`tests/arm64.py` for instruction comparisons with GNU/Linux under QEMU.

`python3 -B tests/arm32_dsp.py` checks ARM and Thumb extension with addition,
rotated byte pairs, signed halfword multiplication, and scalar and halfword
saturation. The test checks all 32 result bits and NZCVQ against QEMU, host
C99 and saved ZX. `MSR APSR_nzcvq` writes these five flags. `MRS APSR` reads
them, including Q set by overflow or saturation. `tests/arm32_parallel.py`
checks packed arithmetic, GE bits and `sel`, dual halfword products and unsigned
byte differences in both instruction modes.

`tests/arm32_neon.py` covers ARM and Thumb table lookups (`vtbl`, `vtbx`),
extraction, narrowing and rounding shifts, including overlapping registers
and the sticky FPSCR saturation flag. `tests/arm32_neon_pairs.py` exercises
widening shifts and integer pairwise operations. `tests/arm32_structure.py`
and `tests/arm64-neon-structures.py` check interleaved transfers, lane loads,
replication and writeback. `tests/arm64-neon-integer.py` covers
integer extrema, absolute differences and halving operations. The AArch64
floating-point tests in `tests/arm64-fp-extra.py` include literal loads,
indexed multiplication and reductions. `tests/arm64-widen.py` covers widening
and indexed saturating products. `tests/arm64-fpsr.py` checks that integer
saturation sets FPSR.QC, that it remains set and that software can clear it.
`tests/arm64-fp-flags.py` and `tests/arm64-fpcr.py` check cumulative exception
flags, flush-to-zero, default NaN and the four rounding directions for supported
scalar FP32 and FP64 operations. `tests/arm64-half.py` checks scalar FP16
transfers, arithmetic and conversions, including all 65,536 bit patterns through
both FP32 and FP64. `tests/arm64-simd-half.py` checks half-precision vector
arithmetic, indexed operands and reductions. `tests/arm64-scaled.py` covers
fixed-point conversions and widening fused multiply-add and subtract.
`tests/arm32_vfp.py` and `tests/arm32_fixed.py` compare ARMv7 and Thumb scalar
VFP arithmetic and fixed-point conversions against QEMU, including FPSCR
flags and 16- and 32-bit fixed-point values. Exception traps are unsupported.
`tests/arm32_soft_convert.py` checks all 18 ARM EABI soft-float conversions
between integers, single and double precision against armel libgcc in both modes.
`tests/arm32_gcc_pic.py` and `tests/arm64-pic.py` exercise statically linked
position-independent GCC and Clang inputs with global offset tables, external
data and indirect callbacks. `tests/arm64-color.py` compares color conversion
and packed RGB output, including unaligned buffers and reversed strides.
The SDK's `tests/asm-roundtrip/` checks reassembled exports on all four architectures.

For the NASM subset, begin an `.asm` file with `bits 64`, `section .text`,
`global`, `extern`, `default` or a `%` directive. A semicolon then starts a line comment, and each
non-local label gives following dot labels their own scope. GNU Intel input
starting with `.text` retains semicolon statement separators. The SDK expands `%define`, `%assign`,
conditionals and fixed-arity `%macro` definitions. Active `%include` directives
search beside the including file, then the project root and its `include/`
directory. For a source below `src/`, the root is its parent directory.
For a program split into NASM objects, supply all `.asm` inputs in a single
command. `check` and `encode` accept the same list. Each input has its own
private labels, macros and include directory. The compiler resolves exports
across the inputs and rejects repeated source paths and missing providers.

```sh
./ziran check src/main.asm src/draw.asm
./ziran build src/main.asm src/draw.asm --target zx -o program.zx
./ziran run program.zx
```

`ziran_asm_lower_file` accepts a reader callback for these includes. The
in-memory API does no file I/O. Pass a `ZiranNasmSource` array to
`ziran_asm_lower_nasm` to link multiple inputs. Macros and private symbols are
local to a source. Declare shared functions and data using `global` and `extern`,
with an exported `main` or `_start`. An exported `_start` takes precedence.
It receives the argument count, argv and environment on a 16-byte-aligned
stack and must exit explicitly. A top-level return traps. `tests/nasm_entry.py`
checks both single-source and linked programs. `tests/nasm_sections.py` checks
private sections and relocations across 65 files, including late link errors.
Unsupported external functions cause a link error.

`python3 -B tests/nasm_voyager_linux.py /path/to/voyager` checks the full
Linux browser input, links a NASM reference and verifies the saved ZX image.
After removing the generated C99, it compares version, help, the About page
and a local HTML file in isolated network namespaces. These checks require
unprivileged user namespaces. They do not exercise the graphical window.

For generated x86-64 bodies of at least 256 KiB, the frontend groups repeated
statements before C99 parsing. It emits one switch arm per statement shape,
with immutable, little-endian operands and resolved branch offsets. The
program dispatches through these arms at runtime, which adds work per executed
instruction. Small bodies retain straight-line lowering. Both paths use the
same ZX01 reader and instruction set. No host code or architecture decoder is
added to ZX. Source programs still depend on any host services they call.
`python3 -B tests/portable_share.py` checks large GNU and linked NASM inputs,
including indirect calls, both link orders and backward branches.

The C99 API `ziran_asm_lower_x86_64` returns a malloc-owned compiler input.
It reuses this module's BSD-3-Clause macro expander, parser, instruction checks,
register numbers, condition codes and local symbol resolution. The SDK lowers
that input in memory through its typed C99 frontend. No assembler, native object
loader or x86 interpreter is needed on the target. The portable subset covers
register and immediate integer arithmetic, comparisons, branches, shifts,
rotates with and without carry, register bit tests and updates, bit scans,
leading and trailing zero counts, population counts, 32/64-bit byte swaps,
address calculation, local calls, aligned 64-bit push/pop and a checked 32 KiB
stack. Calls to `putchar` and `getchar` use the SDK console and System V registers.
The `main` entry takes no parameters. Scalar loads and stores support base, index,
scale, displacement and RIP-relative symbols. `.data`, `.rodata` and `.bss`
share a checked address space with the stack. An invalid access or a write to
read-only data traps. The NASM input supports initialized and reserved storage,
`times`, `align`, `equ`, label differences, grouped index expressions and
complemented immediate masks. A `push qword [rsp]` reads the old stack slot
before decrementing the stack pointer. Reaching `ud2` traps the guest.
Arbitrary external functions are unsupported. String loads, stores, copies, scans and
comparisons honor direction, repeat counts and overlapping memory.
Unsupported forms produce a compile error. Native object support is described below.

NASM can place labelled byte strings and relative dispatch tables in `.text`.
The portable image maps those literals as read-only data. Table entries can
refer to code labels within the same local scope. Jumping to the bytes of a
literal is an error. Run `python3 -B tests/nasm_literal_zx.py /path/to/voyager`
to exercise the browser's 256-entry WebAssembly table and literal strings.

The x86-64 `syscall` instruction accepts the following Linux calls through
checked guest memory and SDK providers. RAX receives the result or a negative
Linux error number. RCX and R11 are clobbered. Unknown calls return `-ENOSYS`.

- `read` (0) from stdin, `write` (1) to stdout or stderr, `exit` (60) and
  `exit_group` (231). Console transfers are limited to 64 KiB. Writes flush
  the stream. Exits use the low byte of the status.
- `openat` (257) with `AT_FDCWD`, `read` (0), `write` (1), `close` (3),
  `stat` (4), `fstat` (5), `lseek` (8), `pread64` (17), `pwrite64` (18),
  `fsync` (74), `ftruncate` (77), `getdents64` (217), `mkdirat` (258), `unlinkat` (263) and
  `renameat` (264). Guest descriptors are independent of inherited host
  descriptors. File transfers return up to 16 KiB per call. SDK file positions
  must fit exactly in 53 bits for regular files. On little-endian Linux,
  directory reads retain raw filenames, record boundaries and 64-bit seek
  cookies. Stat results retain the provider's nanoseconds.
  `unlinkat` accepts `AT_REMOVEDIR` for empty directories. The host uses the
  same `*at` calls under the Voyager browser's seccomp policy.
- Private `mmap` (9) and `munmap` (11) use 4 KiB guest pages between 4 and
  8 GiB. Anonymous pages start zeroed. A regular file mapping accepts a
  page-aligned offset and reads pages on demand. Closing or reusing the
  descriptor preserves live mappings. Private writes stay in guest memory.
  An access to a whole page beyond the end of the file traps. Executable
  mappings are rejected.
- `memfd_create` (319) creates guest-owned memory files. `MAP_SHARED` is
  available for these files. Aliases observe writes and changes in file size,
  even after the original descriptor closes. `fcntl` supports `F_GET_SEALS`
  and `F_ADD_SEALS` with `F_SEAL_SEAL`, `F_SEAL_SHRINK` and `F_SEAL_GROW`.
  Sealing against both growth and shrinkage before mapping allows bounded,
  direct shared access across a fork without file I/O in the renderer.
  Direct views accept 1 byte through 64 MiB, up to 64 files at a time.
  `tests/portable_memfd.py` covers
  Voyager's shared framebuffer lifecycle and descriptor reuse.
- Unix stream and IPv4 TCP clients use `socket` (41), `connect` (42), `read`,
  `write`, `poll` (7) and `close`. IPv4 UDP datagrams use `sendto` (44) and
  `recvfrom` (45). Selected `setsockopt` (54) and `fcntl` (72) calls support
  TCP_NODELAY and nonblocking connections.
- `socketpair` (53) creates private Unix stream or sequenced-packet sockets.
  On these pairs, `sendmsg` (46) and `recvmsg` (47) support up to two buffers
  totaling 128 KiB and one guest memory file per message via `SCM_RIGHTS`.
  The guest can retain up to 64 pending file transfers. Host descriptors
  never cross this interface. `tests/portable_ipc.py` checks Voyager's IPC
  wrappers against Linux, including descriptor lifetime and truncated control data.
- `getpid` (39), `nanosleep` (35), `fork` (57), `wait4` (61) and `kill` (62)
  support Linux renderer children. Only a single-threaded runtime can fork.
  Each guest tracks up to 64 direct children. Signals require a positive,
  owned child PID. Waits return the Linux status word and optional resource
  usage. Inherited pairs carry bytes and packets between processes. Transfer
  memory files before forking and consume all queued rights first. Passing
  rights on an inherited pair returns `-EOPNOTSUPP`. `tests/portable_process.py`
  checks Voyager's message exchange, shared frame, private data and cleanup.
- Linux x86-64 renderers can restrict themselves with `prctl` (157) for
  `PR_SET_NO_NEW_PRIVS`, `seccomp` (317) for a kernel-verified filter, and
  Landlock (444–446) for ABI v1 filesystem rules. `openat` with `O_PATH`
  provides a path handle for these rules. `unshare` (272) accepts only a new
  user and network namespace together. `tests/portable_sandbox.py` verifies
  read-only access beneath an allowed directory, denial outside it and
  an additional filter denial in fresh processes on all three paths.
- `clock_gettime` (228) accepts `CLOCK_REALTIME` and `CLOCK_MONOTONIC`.
  `getrandom` (318) fills a checked writable guest buffer from the OS.

A nonempty buffer must fit entirely in the stack, a data section or an
accessible mapped range. Invalid spans and read-only input targets return
`-EFAULT` before I/O. Executing `hlt` or falling off the end after a returning
call traps. Run `tests/portable_syscall.py`, `tests/portable_files.py`,
`tests/portable_directory.py`, `tests/portable_output.py`, `tests/portable_mapping.py`, `tests/portable_file_mapping.py`,
`tests/portable_clock.py` and `tests/portable_random.py` with Python 3.
The socket tests are `tests/portable_stream.py`, `tests/portable_tcp.py` and
`tests/portable_udp.py`. `tests/portable_exports.py` compares Voyager exports
with Linux NASM.

Signed `idiv` and unsigned `div` accept 8-, 16-, 32- and 64-bit register divisors. They use
AX, DX:AX, EDX:EAX or RDX:RAX as the dividend and trap on zero divisors
and overflowing quotients. Scalar `cvtsi2ss` and `cvtsi2sd` convert signed
integers from registers. The inverse `cvt` and `cvtt` forms use default
rounding and truncation respectively. Invalid conversions produce the integer
indefinite value. Register `comiss`, `comisd`, `ucomiss` and `ucomisd` update
comparison flags, including the unordered result for NaNs.

The portable x87 subset stores up to eight values in a checked stack shared
by calls. Arithmetic uses binary64 with default rounding. A single-precision
store rounds to binary32. Underflow and overflow of the register stack trap.
Extended precision and changes to the x87 control word are unsupported.
`tests/portable_x87.py` compares these operations with native x86-64.

Selected MMX, SSE, VEX and EVEX operations use a fixed register file with
shared XMM, YMM and ZMM storage. The module lowers register arithmetic,
shuffles, shifts, conversions and mask operations to unsigned C99 lanes and
uses the SDK math functions for floating-point arithmetic. Packed comparisons,
sign masks, explicit rounding and byte shuffles accept the operand forms
covered by `tests/portable_simd_compare.py` and `tests/portable_shuffle.py`.
`tests/portable_crypto.py` checks legacy AES-NI and carry-less multiplication
against native instructions. Vector transfers use the same checked stack and
static memory as scalar instructions. Aligned moves require the appropriate
vector alignment. The model omits MXCSR exceptions and cache hints.
Masking is limited to explicitly supported operations such as compression,
expansion and blending.

The implementation reuses the BSD-3-Clause encoder's normalized operands and
checks. Intel's instruction reference and SIMDe 0.8.2 (MIT) were consulted for
lane semantics. No intrinsic headers or host SIMD libraries are linked. The
emitted code uses bounded arrays, so the same image can run without x86 SIMD.

In the SDK checkout, build `build/ziran-compile`, `build/ziran-run` and the
independent ZX reader, then run `python3 -B modules/asm/tests/portable.py`.
The test executes the same programs with the GNU toolchain as a reference.

## Scope

The default syntax is GNU AT&T. `.intel_syntax noprefix` selects Intel operand
order and bracketed addresses. `.att_syntax` switches back. Supported operations
include integer arithmetic, shifts, bit manipulation, control flow, string
instructions and subsets of x87, MMX, 3DNow!, SSE, AVX, AVX2, FMA3 and AVX-512.
The encoder handles IN/OUT and string I/O, system and descriptor instructions,
CMPccXADD, five-operand VPERMIL2 and AVX-512 FP16 arithmetic and conversions.
AMX tile operations use `tmm0` through `tmm7` in 64-bit mode. MPX bounds
instructions use `bnd0` through `bnd3`. Use `pmulhrwc` for the Cyrix form of
`pmulhrw`. Select duplicate x87 register opcodes with a dotted suffix such as
`fxch.ddc8` or `fstp.dfd8`. Environment and state saves accept `s` and `l`
suffixes for the 14/28-byte and 94/108-byte layouts respectively.

Use `lcall`, `ljmp`, `lret` and `iret` with `w`, `l` or `q` to choose the
transfer width. Intel syntax accepts `call far`, `jmp far` and `ret far`.
For instance, `call far fword ptr [rax]` uses a 32-bit offset and 16-bit selector.
Immediate far pointers require numeric operands in 16- or 32-bit code.

For binary round trips, `.store` selects reverse SIMD moves, `.rm64` selects
the GPR form of MOVQ and `.w1` requests a W bit on supported SIMD operations.
`mov.o16`, `mov.o32` and `mov.o64` distinguish segment-register memory encodings.
Use `test.alt` for group 3 digit 1 and `sal.alt` for shift digit 6. AT&T size
suffixes follow `.alt`. Reserved NOPs take the opcode after `reservednop_`,
for example `reservednop_0f1a %bx,(%rax)`. Alternate fences take a ModR/M
suffix such as `lfence_e9`.

In AT&T syntax a narrowing conversion can use `x`, `y` or `z` to select
128-, 256- or 512-bit source memory. For example, `vcvtpd2phy (%rax),%xmm2`
converts four packed doubles to half precision. EVEX instructions support
high vector registers, masks, zeroing and memory
broadcasts. For example, `vaddps (%rdi){1to16},%zmm26,%zmm31{%k1}{z}` broadcasts
one float to 16 lanes and clears masked-off lanes. Use the `{evex}` prefix to
select an EVEX encoding explicitly. Eligible scalar and 512-bit register forms
accept either embedded rounding (`{rn-sae}`, `{rd-sae}`, `{ru-sae}`, `{rz-sae}`)
or exception suppression alone (`{sae}`), according to the opcode. Use
`vaddps {rn-sae},%zmm3,%zmm2,%zmm1` in AT&T or `vaddps zmm1,zmm2,zmm3,{rn-sae}`
in Intel syntax. With an immediate, write `vcmpps $3,{sae},%zmm3,%zmm2,%k1`
or `vcmpps k1,zmm2,zmm3,{sae},3`. An AT&T integer source comes first, as in
`vcvtsi2sdq %rax,{rd-sae},%xmm2,%xmm1`. Memory operands cannot use these controls.

AVX2 gathers use an explicit vector mask, as in
`vgatherdps %ymm6,1(%rcx,%ymm4,4),%ymm2`. AVX-512 gathers, scatters and
vector prefetches require a nonzero opmask. For instance,
`vpgatherdq 8(%rcx,%ymm4,4),%zmm2{%k3}` reads 64-bit elements using 32-bit
indices. The assembler checks register widths and rejects overlapping gather
registers.

For Knights Corner instructions shared with AVX-512, use `{mvex}` to select
MVEX. For example, `{mvex} vgatherdps 4(%rcx,%zmm4,4),%zmm2{%k3}` uses a ZMM
index vector with scale 4. Intel syntax accepts the same operation as
`{mvex} vgatherdps zmm2{k3},[rcx+zmm4*4+4]`. ZMM address indices are checked
against the instruction's vector addressing mode. Unnamed KNC operations use
`vundoc_` plus the lowercase suffix after `_512_` in the iced-x86 Code name.
Use `.knc` on VEX prefetches, evictions and bit counts that share a mnemonic
with another encoding. For example, `vprefetch0.knc (%rax)` and
`{mvex} vprefetch0 (%rax)` select different instruction prefixes. KNC `jkzd`
and `jknzd` take a mask register and branch target in Intel order. A numeric
target uses the short form when it fits. The `short` keyword can force that
form for a label. MVEX swizzles and conversion decorators are unsupported.

`.code16`, `.code32` and `.code64` select instruction defaults within the same
ELF64 object. Code starts in 64-bit mode. The assembler derives address-size
and operand-size overrides from the registers and explicit data widths. Branch targets can be labels or numeric offsets from the section start.
Symbolic jumps use rel16 in 16-bit code and rel32 otherwise. Intel `short`,
`loop` and counter-zero branches use checked rel8 fixups. Numeric jumps use
the shortest fitting displacement. `data16`, `data32`, `addr16` and `addr32`
select branch operand or counter widths, subject to the current mode.
Cross-section and external references use explicit ELF RELA addends. Directives
cover macros, repetition, conditionals, integer and floating-point data, strings,
section stacks, alignment, COMDAT groups, symbol metadata and x86-64 call frame
information. The implementation caps expansion and emitted section data at
64 MiB each. It does not implement all GNU as syntax, other architectures
or Rust `global_asm!` argument substitution. Supply the caller's
syntax directive and resolved template constants before assembling.

Run `tests/run.sh` in an x86-64 Linux SDK checkout. It exercises instruction bytes,
macro expansion, errors, relocations and unwind records, then links and runs a
function that reads data, branches locally and calls a C function. Run
`sh tests/coff.sh` with MinGW binutils for COFF linker checks.

## Reuse decision

Ziran's SDK catalog and native compiler had no GNU source assembler. GNU
[binutils 2.44](https://sourceware.org/binutils/docs/as/) (GPL-3.0-or-later)
provides the reference syntax and object behavior. [TinyCC's x86 assembler](https://github.com/TinyCC/tinycc/tree/mob)
(mob branch, LGPL-2.1-or-later) depends on the compiler's tokens and global
state. This independent implementation uses per-call C99 storage and shares
Ziran's `bytes/ieee754.h` and `elf/ziran_elf.h`. It imports no external assembler
code and requires no assembler executable. Encoding tables follow the
[Intel instruction set reference](https://www.intel.com/content/www/us/en/developer/articles/technical/intel-sdm.html), volume 2.
