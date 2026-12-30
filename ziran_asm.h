#ifndef ZIRAN_ASM_H
#define ZIRAN_ASM_H

#include <stddef.h>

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

/* Lower a scalar x86-64 main routine to owned C99 compiler input. Free the
 * returned string with free(). Unsupported instructions fail during parsing. */
ZIRAN_ASM_API int ziran_asm_lower_x86_64(const char *source, size_t length, int intel,
                                         char **program, char *error, size_t capacity);

#endif
