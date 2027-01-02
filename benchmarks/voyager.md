# Voyager assembly builds on Linux

Run `python3 benchmarks/voyager.py` from `modules/asm` in the SDK checkout.
It uses Voyager's `make all` with all 63 Linux source files and the local
Ziran SDK. Each invocation compiles and links the application. The script
reports the warm-up separately and checks five builds for identical output.
Linux `wait4` reports the largest process peak in the build, in KiB.
The clock includes the Make and SDK driver overhead. These are build times,
not browser performance measurements.

Voyager `cedf349` was unchanged. The original assembly module was `39a62a4`.
The optimized run used `9e7f20a`. The table shows the five-run medians and the
saved ZX01 file size. The original measurements preceded the optimization.

| Build | Seconds | Peak KiB | Image bytes |
| --- | ---: | ---: | ---: |
| Original | 6.882 | 1,795,300 | 38,603,688 |
| Shared statements | 0.690 | 114,792 | 5,657,424 |

The optimized warm-up rebuilt the SDK compiler and reached 1,254,876 KiB.
The five following peaks were 114,792, 113,544, 114,952, 114,664 and 114,848 KiB.
All six images had SHA-256 prefix `71d62555e2cc6051`. Peak memory fell 93.6%
and file size fell 85.3% for this application. Other source frontends do not
use the assembly module's statement sharing. ZX01 and its readers are unchanged.

## Paired binary data, narrow operands and shared vector operations

With C99 frontend `8c47981` and the same Voyager sources, pairing binary
initializers reduced the image to 3,717,924 bytes. Using 16-, 32- or 64-bit
immediates and sharing vector operations across register indices reduced it
further to 2,384,796 bytes. This is 57.8% smaller than the first shared build
and 93.8% smaller than the original. The wire format remains ZX01 revision 2.

Five builds with an unchanged SDK took 0.653, 0.647, 0.639, 0.640 and 0.660 s.
Peak memory was 86,864, 87,824, 86,532, 86,088 and 86,492 KiB respectively.
The medians were 0.647 s and 86,532 KiB. All five images and the warm-up had
SHA-256 prefix `c0c212ab8a92f8da`. A separate run that rebuilt the SDK during
measurement was excluded by the benchmark.

## Compact operation IDs, registers and branch tables

The same 63-source build now occupies 1,976,920 bytes (1.89 MiB), 17.1%
smaller than the preceding 2,384,796-byte image. No unpacking phase is
required. All six runs produced SHA-256 prefix `bb7747b2fb2e112b` without
rebuilding the SDK. After warm-up the five builds took 0.701, 0.658, 0.643,
0.641 and 0.658 s and peaked at 82,804, 83,840, 84,476, 83,980 and 84,192 KiB.
The medians were 0.658 s and 83,980 KiB.

On this Linux host, seven timed invocations after one warm-up of
`build/ziran-run` with the saved image and `--version` had median elapsed
time 17.48 ms, previously 16.51 ms. With `--headless --text voyager://about`
the median was 49.03 ms, previously 45.90 ms. Each sample used a temporary
home and XDG directories with captured output. These small, separately timed
samples include process startup and exit and do not establish rendering speed.

## Shared SSA builder and assembly fragment processing

Voyager `cedf349` used the same 63 Linux sources. The initial assembly
revision was `9e60db7`. The final batches used `9494a8d` with compiler
changes through `7f7525d0`. Other SDK development continued during these
measurements, including C99 alignment changes. The script excludes batches
that rebuilt the compiler during measurement. Busy-host variation and other
SDK changes prevent isolating the speedup of any individual commit.

| Batch | Elapsed milliseconds | Largest process peak in KiB |
| --- | --- | --- |
| Before | 625, 626, 625, 622, 614 | 80296, 80204, 79476, 79792, 79652 |
| After 1 | 589, 531, 506, 555, 534 | 80460, 79852, 78652, 77712, 76512 |
| After 2 | 546, 525, 522, 519, 533 | 76096, 77332, 77264, 76056, 77472 |
| After 3 | 759, 638, 665, 680, 711 | 78488, 77640, 78112, 79028, 76792 |

The median of the three after-batch medians was 534 ms and 78,112 KiB.
The initial batch medians were 625 ms and 79,792 KiB. The slowest final
batch had a 680 ms median. The complete build remains above 62.5 ms.
The production assembly path still uses generated C. The direct scalar
producer is tested separately and contributed no speedup to this build.

The image stayed at 1,976,920 bytes, 177 functions and 86,899 instructions.
Its SHA-256 was `bb7747b2fb2e112b9dce04e646f7dfca75c1afaff0733ac564b154768886680f`.
The independent image checker and Voyager Linux reference checks passed.
Seven launches after warm-up with isolated home and XDG directories gave
medians of 19.93 ms for `--version` and 49.26 ms for `--headless --text
voyager://about`. No paired launch baseline was collected in this run.

## Direct scalar image verification and NASM parsing

The ASM tree through `36e3f1d` includes the in-place NASM parser change in
`4c283b7`. The compiler through `fa26cf75` links typed bodies with register
producers and validates scalar operands before folding. Voyager still uses
its generated C path. The separate direct tests cover 68 scalar programs
in GNU and NASM syntax, each with a direct and a mixed wrapper.

| Batch | Full builds in milliseconds | Largest process peak in KiB |
| --- | --- | --- |
| 1 | 775, 596, 566, 568, 591 | 79900, 79180, 80240, 79252, 80032 |
| 2 | 606, 562, 609, 540, 527 | 80892, 81400, 80188, 80980, 81440 |
| 3 | 623, 572, 590, 529, 524 | 79948, 79908, 80808, 82056, 81880 |

An intervening batch rebuilt the SDK during measurement and was excluded.
The shared checkout changed between batches. The medians of batch medians
were 572 ms and 80,808 KiB, versus the 625 ms and 79,792 KiB baseline.
This is an observed 1.09× ratio with a 1.3% higher peak. It does not isolate
an individual change. All accepted images retained the 1,976,920-byte size
and `bb7747b2fb2e112b` digest prefix. All 63 units reached linkage in the
strict Linux integration test. The complete saved image passed its checks.

## Guest stack tests and verification after SSA compaction

ASM `eed01c5` and compiler `b718f358` cover 73 programs in both dialects
through both direct and mixed image writers. Six more images check failures
for invalid addresses and stack operations. The direct path remains separate
from Voyager. Compiler `81f2a815` checks the compacted graph again before
packing. These consecutive batches used a shared checkout with other work
ongoing, so the difference cannot isolate the cost of verification.

| Compiler stage | Full builds in milliseconds | Largest process peak in KiB |
| --- | --- | --- |
| Before second check | 567, 569, 603, 580, 552 | 73656, 75528, 74136, 73908, 75128 |
| Second check | 533, 558, 530, 518, 525 | 75284, 75236, 75512, 76312, 75888 |
| Second check after Linux integration | 527, 534, 537, 531, 569 | 79456, 78764, 79168, 79328, 77792 |

The final batch medians were 534 ms and 79,168 KiB. Against the 625 ms and
79,792 KiB baseline this is 1.17× throughput and 0.8% lower peak memory.
No measured run rebuilt the compiler. Each produced 1,976,920 bytes with
SHA-256 prefix `bb7747b2fb2e112b`. All 63 units reached linkage. The saved
image passed the independent checker and the Linux reference cases for
version, help, about, local files and exports.

## Linked direct IR tests and NASM declaration indexing

The independent direct producer now covers 84 GNU/NASM pairs, two orders of
a three-source link and twelve trap cases. The normal Voyager build still
uses generated C. The following batches use Voyager `cedf349` in the shared
checkout. They include unrelated concurrent compiler activity. One additional
batch rebuilt the SDK during measurement and was rejected.

| ASM stage | Full builds in milliseconds | Largest process peak in KiB |
| --- | --- | --- |
| Linked units `1dd48ce` | 660, 672, 619, 688, 612 | 78620, 79060, 78908, 78368, 78092 |
| Compound operands `287f4f4` | 691, 632, 608, 705, 710 | 78832, 79384, 79184, 79188, 77916 |
| Indexed declarations `b821600` | 603, 601, 609, 568, 597 | 76228, 76088, 75280, 76528, 76084 |

The latest medians were 601 ms and 76,088 KiB, compared with the original
625 ms and 79,792 KiB. The two preceding medians exceeded the baseline.
These unpaired times do not establish a sustained speedup. The image stayed
at 1,976,920 bytes with digest prefix `bb7747b2fb2e112b`. All 63 units
passed the production Linux integration check after indexing. A separate
compiler profile reported 434.4 ms of discovery self-time, 18.8 ms lexing,
8.1 ms preprocessing, 18.4 ms parsing, 45.0 ms lowering C, 12.2 ms cleaning
SSA and 15.0 ms verifying the image.

## NASM expansion and shared checkout variance

In a six-run `-pg` probe of the 63 inputs before `099a853`, gprof counted
24,163,800 token scans, 6,152,340 macro lookups and 31,881,252 buffer appends.
The assembly module emitted 3,664,755 bytes of C per run. The next change
batches unchanged text and skips impossible lookups. Preprocessing matched
NASM for 78 files under both elf64 and win64. Full production measurements
on the busy shared machine varied substantially.

| Batch | Full builds in milliseconds | Largest process peak in KiB |
| --- | --- | --- |
| 1 | 1561, 1611, 1438, 1274, 1097 | 76448, 76952, 76436, 76416, 76068 |
| 2 | 1044, 1561, 1227, 1687, 891 | 75732, 76436, 75560, 76388, 76472 |
| 3 | 640, 698, 568, 838, 762 | 76944, 76488, 77248, 76424, 76104 |
| 4 | 3298, 3583, 3524, 2608, 3507 | 75308, 75904, 74860, 75676, 75572 |
| 5 | 582, 611, 575, 671, 663 | 79912, 80184, 79708, 80120, 79804 |

Batches 1–3 retained `bb7747b2fb2e112b`. The SDK rebuilt during batch 4's
warm-up. Batches 4 and 5 produced SHA-256
`7a3cba3e9cd798f0ea1fcfa5c3bf6f4f49df5e7008eed95df2b1b77cb9ec4e25`.
The exact reason for the digest change remains unresolved. Concurrent
changes in the shared compiler prevent attribution. The new image retained
1,976,920 bytes, 177 functions and 86,899 instructions and passed version,
help, about, file and export comparisons with native Linux. Final medians
were 611 ms wall, 611 ms child CPU and 79,912 KiB. The spread across all
five batches prevents a reliable speedup claim against the 625 ms baseline.

## Compact IR development checkpoint

Voyager `cedf349` still uses generated C. With the shared SDK checkout during
compact IR development, the warm-up took 6.782 s. The next five complete
builds took 469, 489, 485, 476 and 460 ms. Their largest process peaks were
82,368, 81,072, 81,672, 82,308 and 82,212 KiB. The medians were 476 ms and
82,212 KiB. The 10× target for the 625 ms baseline is 62.5 ms. Other SDK
changes landed concurrently, so this batch cannot measure the effect of
compact IR on Voyager.

All six images were 1,979,264 bytes with SHA-256
`f209af32580374151128169e90f26693467b4016cd68e3661c0f45341b885dda`.
The independent checker counted 179 functions and 87,195 instructions.
Version, help, about, file and exports matched native Linux. The image
changed since the preceding batch. The reason has not been isolated.

The separate compiler test `src/compiler/tests/asm_ir_image.py` exercises
both direct layouts. For 1,024 groups of four arithmetic operations with a
stack-derived input, compiler `60ce61c9` produced 26,665 IR values and
171,480 image bytes in the plain layout versus 159 values and 13,408 bytes
in compact mode. Five alternating writer runs after warm-up, including
image reload and excluding execution, had medians of 7.31 and 4.44 ms.
Both reported 12,580 KiB via wait4, which can include the launcher peak.
With a constant initial register instead, the plain optimizer reduced the
whole program to a 248-byte image. The compact image took 13,172 bytes.
Instruction count alone cannot predict which layout gives the smaller file.

With compiler 49472321 and ASM 6100e2f, two five-build batches on the
production C path had medians of 666 ms / 77,340 KiB and 650 ms / 76,012 KiB.
The first batch ranged from 594 to 2,720 ms, the second from 633 to 698 ms.
Only the first warm-up rebuilt the SDK. All measured images retained digest
prefix f209af3258037415, 1,979,264 bytes, 179 functions and 87,195 instructions.
Both passed the independent checker. The second passed the Linux version,
help, about, file and exports comparisons. These runs do not measure direct IR.

## Direct NASM unit timing

`python3 -B benchmarks/voyager_unit.py` builds the assembler with `cc -O2`
and reads the 63 sources before timing. Each sample includes the Python
include callbacks, expansion, parsing, linking and validation of the entry,
branch targets and section layout. It stops before the compiler builds IR.
The unit contains 271,364 steps and 110 sections, with 149,921 initialized
bytes and 2,318,163 zero-filled bytes.

The five measured runs at 4aeb925 took 257.36, 235.43, 255.79, 236.40 and
273.25 ms. At 663aff5 they took 245.66, 321.51, 252.87, 245.04 and 262.43 ms.
The median change from 255.79 to 252.87 ms is smaller than run variability.
The two production build batches around these probes measured 493 ms /
77,364 KiB and 609 ms / 81,392 KiB. Neither batch rebuilt the SDK during
the warm-up or measured builds. Both passed the checker and all five Linux
comparisons with the same 1,979,264-byte image, digest prefix f209af3258037415.
These production timings cannot isolate the register lookup change.

After routing validated integer pairs directly to the scalar encoder,
the same unit check measured 249.07, 229.23, 212.53, 208.83 and 239.41 ms
(median 229.23 ms). This includes the same step and section checks.

A fresh run at 7b75ae5 measured 246.00, 207.10, 206.86, 230.98 and
206.83 ms (median 207.10). With ASCII token lookup, direct quote tests and
bounded diagnostic prefix copies, the next run measured 174.95, 183.72,
175.83, 181.86 and 199.66 ms (median 181.86, 12.2% lower). Both produced
271,364 steps and 110 sections. All 78 Voyager preprocessing inputs matched
NASM for both elf64 and win64. This measures assembly through linking only.

The production build with f533099 measured 1,032, 437, 394, 421 and 413 ms
(median 421 ms, median peak 81,316 KiB). The SDK did not rebuild during
warm-up or measurement. Each image was 1,979,264 bytes with digest prefix
f209af3258037415. The independent checker counted 179 functions and 87,195
instructions. Version, help, about, file and exports matched native Linux.
The production path still uses generated C. The spread of these samples
precludes attributing the full change from the 625 ms baseline to token lookup.
