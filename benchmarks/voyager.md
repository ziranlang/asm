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
