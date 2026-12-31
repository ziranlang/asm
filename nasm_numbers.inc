/* NASM integer tokens, shared by preprocessing and assembly expressions. */
#ifndef ZIRAN_ASM_NASM_NUMBERS_INC
#define ZIRAN_ASM_NASM_NUMBERS_INC

#include <stddef.h>
#include <stdint.h>

typedef enum {
  NASM_NUMBER_INVALID,
  NASM_NUMBER_OK,
  NASM_NUMBER_OVERFLOW
} NasmNumberStatus;

static unsigned nasm_radix(char marker) {
  switch (marker) {
  case 'b':
  case 'B':
  case 'y':
  case 'Y':
    return 2;
  case 'o':
  case 'O':
  case 'q':
  case 'Q':
    return 8;
  case 'd':
  case 'D':
  case 't':
  case 'T':
    return 10;
  case 'h':
  case 'H':
  case 'x':
  case 'X':
    return 16;
  default:
    return 0;
  }
}

/* Parse a complete unsigned token. Signs and operators belong to the caller.
 * On overflow NASM warns and keeps the low 64 bits. Invalid input leaves the
 * output untouched, even if a valid prefix already overflowed. */
static NasmNumberStatus nasm_number(const char *text, size_t length, uint64_t *out) {
  if (!length || !text || !out) {
    return NASM_NUMBER_INVALID;
  }
  size_t i = text[0] == '$';
  if (i == length || text[i] < '0' || text[i] > '9') {
    return NASM_NUMBER_INVALID;
  }
  unsigned base = 16;
  if (!i) {
    /* B and D can be hex digits. The larger radix wins, leaving the other
     * marker to be validated as a digit (0badh, 0x10b). A bare 0x is the
     * digit zero with suffix x. A leading zero alone never selects octal. */
    unsigned prefix = length > 2 && text[0] == '0' ? nasm_radix(text[1]) : 0;
    unsigned suffix = nasm_radix(text[length - 1]);
    if (prefix > suffix) {
      base = prefix;
      i = 2;
    } else if (suffix) {
      base = suffix;
      --length;
    } else {
      base = 10;
    }
  }
  uint64_t value = 0;
  NasmNumberStatus status = NASM_NUMBER_OK;
  for (; i < length; ++i) {
    char c = text[i];
    unsigned digit;
    if (c == '_') {
      continue;
    }
    if (c >= '0' && c <= '9') {
      digit = (unsigned)(c - '0');
    } else if (c >= 'a' && c <= 'f') {
      digit = (unsigned)(c - 'a') + 10;
    } else if (c >= 'A' && c <= 'F') {
      digit = (unsigned)(c - 'A') + 10;
    } else {
      return NASM_NUMBER_INVALID;
    }
    if (digit >= base) {
      return NASM_NUMBER_INVALID;
    }
    if (value > (UINT64_MAX - digit) / base) {
      status = NASM_NUMBER_OVERFLOW;
    }
    value = value * base + digit;
  }
  *out = value;
  return status;
}

#endif
