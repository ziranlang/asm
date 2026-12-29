#ifndef ZIRAN_ASM_H
#define ZIRAN_ASM_H

#include <stddef.h>

/* Assemble preprocessed GNU x86-64 source. Returns 1 and an owned ELF64
 * relocatable object (release with free), or 0 with cleared outputs and a
 * diagnostic in error, if supplied. No source or object file I/O. */
int ziran_asm_x86_64(const char *source, size_t length, unsigned char **object,
                     size_t *size, char *error, size_t capacity);

#endif
