# Changelog

## [Unreleased]
- Share size-sealed Linux memory files across renderer processes without per-pixel file I/O.
- Apply Linux x86-64 renderer restrictions with Landlock and seccomp from NASM and saved ZX.
- Run Linux NASM renderer children with shared framebuffers, paired sockets, wait status and signal cleanup.
- Start Linux NASM programs at `_start` with arguments, environment, console I/O, file reads, writes, append and truncation, anonymous and private file mappings, shared memory files, clocks, system randomness, paired Unix sockets with guest memory-file transfers, Unix streams and IPv4 TCP and UDP clients.
- Link multiple NASM files from the SDK command line with private sections, indexed symbols and checked indirect branches and returns.
- Read live x86 CPU features and XCR0 on Linux x86-64 and lower PAUSE to the ZX spin hint.
- Compile Clang x86-64 assembly with frame directives, symbol sizes and read-only constant pools to ZX.
- Build ARMv7 and Thumb DSP, NEON structured loads and stores, widening, narrowing and VFP fixed-point conversions. AArch64 supports scalar and vector half precision, widening fused arithmetic and rounding modes with exception flags.
- Expand NASM includes, macros and conditionals alongside text directives, comments and scoped labels in portable `.asm` files.
- Link NASM files with read-only text literals, relative dispatch tables, grouped indexes, immediate masks and qword pushes.
- Run checked x86 memory, string operations, division and UD2 traps in ZX.
- Run a checked binary64 x87 stack, scalar floating-point comparisons and signed integer conversions in portable ZX.
- Run SIMD arithmetic, conversions, shuffles, masks, rounding, AES-NI and carry-less multiplication through portable ZX.
- Execute register rotates, bit tests and updates, scans, counts and byte swaps in portable ZX.
- Preserve carry and borrow across `adc`, `sbb`, `stc`, `clc` and `cmc` in ZX programs.
- Honor GNU `{load}` integer opcodes and `rex.W nop` in AT&T and Intel syntax.
- Compile scalar x86-64 main routines in AT&T and Intel syntax to portable ZX through the SDK.
- Assemble EVEX embedded rounding and exception suppression in AT&T and Intel syntax.
- Assemble Knights Corner mask branches and prefetches, VIA and Cyrix opcodes, absolute moves, legacy integer and atomic update instructions.
- Encode far transfers, ENTER and interrupt returns, and choose alternate NOP, fence, shift and SIMD encodings.
- Move segment, control, debug and legacy test registers and push or pop segment selectors.
- Encode AMX tiles, MPX bounds, Key Locker, additional EVEX conversions and alternate x87 register forms.
- Select Knights Corner instructions with `{mvex}` and use vector indices for AVX2 and AVX-512 gathers, scatters and prefetches.
- Assemble GNU AT&T and Intel x86-64 source into relocatable ELF or Windows AMD64 COFF objects with unwind records from C99 and ZX.
- Encode port I/O, system instructions, CMPccXADD, five-operand VPERMIL2 and AVX-512 FP16 operations.
- Switch among 16-, 32- and 64-bit instruction modes and encode short jumps, counter loops and numeric section targets.
- Assemble x87 instructions and AVX-512 operations with masks, zeroing and broadcasts.
