/* Standalone C99 tests. With an argument, expand standard input for the
 * Voyager differential test in nasm_voyager.py. */
#include "../expand.inc"
#include "../nasm_expand.inc"
#include <assert.h>

static void check(const char *text, const char *expected) {
  char error[96], *out = NULL;
  int ok = ziran_nasm_expand(text, strlen(text), &out, error, sizeof error);
  if (expected && (!ok || strcmp(out, expected))) {
    fprintf(stderr, "%s\nexpected %s\ngot %s\n", text, expected, ok ? out : error);
    abort();
  }
  assert(expected ? (ok && !error[0]) : (!ok && !out && error[0]));
  free(out);
}

static const char *collect(void *context, char *line) {
  static const char *expected[] = {"global main", "ExTeRn helper", "global extra"};
  unsigned *count = context;
  assert(*count < 3 && !strcmp(line, expected[*count]));
  ++*count;
  line[0] = '!';
  return NULL;
}

static void check_runs(void) {
  const char text[] = "mov eax,1\ninc eax\nglobal main\nmain:\nmov ebx,2\nExTeRn helper\n"
                      "%define K 42\nmov ecx,K\n%macro emit 0\nglobal extra\nextra: nop\n"
                      "%endmacro\nmov edi,3\nemit\n%if 0\nskip\n%endif\nmov esi,4\nret";
  const char expected[] = "mov eax,1\0inc eax\0!lobal main\0main:\0mov ebx,2\0!xTeRn helper\0"
                          "mov ecx,42\0mov edi,3\0!lobal extra\0extra:\0nop\0mov esi,4\0ret\0";
  unsigned count = 0;
  NasmStatements list = {.context = &count, .declare = collect};
  char error[128], *out = NULL;
  assert(nasm_expand_headers(NULL, text, sizeof text - 1, NULL, NULL, &list, &out,
                             error, sizeof error));
  assert(!list.error && count == 3 && list.length == sizeof expected - 1);
  assert(!memcmp(out, expected, sizeof expected));
  free(out);
}

int main(int argc, char **argv) {
  (void)argv;
  for (unsigned i = 0; i < 256; ++i) {
    char pair[] = {(char)i, 0};
    int expected = gas_ident(pair[0]) || (i && strchr("$#@?", pair[0]));
    assert(nasm_token(pair) == pair + expected);
    char keyword[] = {(char)i, 'B', ' ', '1', 0};
    assert(nasm_keyword(keyword, "db") == (i == 'D' || i == 'd'));
    keyword[0] = 'd';
    keyword[1] = (char)i;
    assert(nasm_keyword(keyword, "db") == (i == 'B' || i == 'b'));
    keyword[1] = 'B';
    keyword[2] = (char)i;
    assert(nasm_keyword(keyword, "db") == (i == 0 || i == ' '));
    char line[] = {'a', (char)i, 'b', 0};
    char *end = nasm_lines(line);
    if (nasm_is_quote((char)i)) {
      assert(!end);
    } else if (!i || i == ';') {
      assert(end == line + 2 && !strcmp(line, "a"));
    } else {
      char middle = i == '\n' ? 0 : isspace(i) ? ' ' : (char)i;
      assert(end == line + 4 && line[0] == 'a' && line[1] == middle &&
             line[2] == 'b' && !line[3]);
    }
  }
  (void)asm_expand;
  if (argc > 1) {
    GasBuffer b = {0};
    char chunk[8192], error[256], *out = NULL;
    size_t n;
    while ((n = fread(chunk, 1, sizeof chunk, stdin))) {
      if (!gas_append(&b, chunk, n)) {
        free(b.data);
        return 1;
      }
    }
    int ok = ziran_nasm_expand(b.data ? b.data : "", b.len, &out, error, sizeof error);
    if (ok) {
      fputs(out, stdout);
    } else {
      fprintf(stderr, "%s\n", error);
    }
    free(b.data);
    free(out);
    return !ok;
  }
  check_runs();
  check("\v \t\f\r\n\t ; blank\r\n \r\tmov\f \v eax,\t \r1 \f; first\n"
        "\tdb \t' ;  ',\v`a  b`\r\n\v\t ",
        "mov eax, 1\ndb ' ;  ', `a  b`\n");
  check("", "");
  check(
      "  mov eax,1 ; plain\n%define K 42\n%macro emit 0\nmov ebx,K\n%endmacro\n"
      "emit\nlabel: emit\n%if 0\nmov eax,9\n%endif\nmov ecx,K\ndb 'K:%',`plain`\nret",
      "mov eax,1\nmov ebx,42\nlabel:\nmov ebx,42\nmov ecx,42\ndb 'K:%',`plain`\nret\n");
  check("%define _K 7\n%define K 9\nfoo_K:\nmov eax,foo_K\n"
        "db a_K,K,_K,`b_K`\n.L_K: db _K\nfoo_K: equ K\n",
        "foo_K:\nmov eax,foo_K\ndb a_K,9,7,`b_K`\n.L_K:\ndb 7\nfoo_K  equ 9\n");
  check("%define _x 8\n%macro emit 0\ndb _x\n%endmacro\n"
        "label_x: emit\nlabel_x2:\ndb 'a_x',`a_x`,@_x,#_x,?_x,$_x,_x",
        "label_x:\ndb 8\nlabel_x2:\ndb 'a_x',`a_x`,@_x,#_x,?_x,$_x,8\n");
  check("%define A 7\n%define B A+A\n%define _A 8\n"
        "db B,A+_A,plain_A,ABC,foo.A,'A',\"B\",`_A`,A\n"
        "%undef A\ndb B,A,_A\n",
        "db 7+7,7+8,plain_A,ABC,foo.A,'A',\"B\",`_A`,7\ndb A+A,A,8\n");
  check("%define MASK 0x08\nand al, ~MASK", "and al, ~0x08\n");
  check("%ifndef ABI\r\n%define ABI\n%define H (A + B)\n%define A 30\n%define B "
        "44\n%endif\n%ifndef ABI\n%error duplicate\n%endif\nmov eax, H ; H\n",
        "mov eax, (30 + 44)\n");
  check("%macro entry 2\n%1:\n%strlen len %2\ndb len, %2\n%endmacro\nentry st_1, "
        "':a,b;c'\nentry st_2, \"\"",
        "st_1:\ndb 6, ':a,b;c'\nst_2:\ndb 0, \"\"\n");
  check("%macro inner 0\njnz %%n\n%%n:\n%endmacro\n%macro cmp32 "
        "2\n.op_i32_%1:\ninner\n%2 al\n%endmacro\nroot: cmp32 eq, sete\ninner",
        "root:\n.op_i32_eq:\njnz ..@2.n\n..@2.n:\nsete al\njnz ..@3.n\n..@3.n:\n");
  check("%ifidn __OUTPUT_FORMAT__, elf64\n%assign N 1 + 2\n%if N == 4\nbad\n%elif N == "
        "3\ndb '\\', ';'\n%else\nbad\n%endif\n%endif\n%undef N\n%ifdef N\nbad\n%endif",
        "db '\\', ';'\n");
  check("%assign V 0644 - 0644o\n%if V == 0_E0h && 0Q644 == $1a4\n"
        "%macro emit 0b1\ndb %1, V\n%endmacro\nemit 08\n%endif",
        "db 08, 224\n");
  check("%ifidn 0644, 644\n%error spelling lost\n%endif\n%assign V "
        "0x1_0000_0000_0000_0001\ndb V, '0644o'",
        "db 1, '0644o'\n");
  check("%define A 42\n%define B A\ndb xA,A+B,'A',`B`,A2\n%undef A\ndb A,B\n"
        "%define A 5\ndb A,B\n",
        "db xA,42+42,'A',`B`,A2\ndb A,A\ndb 5,5\n");
  check("%macro paste 2\ndb prefix%{1},%2,'name%1'\n%endmacro\n%define prefixX 7\n"
        "paste X,8\n",
        "db 7,8,'name%1'\n");
  check("%if 0q8\n%endif", NULL);
  check("%assign V 0b102", NULL);
  check("%macro m 0x10000000000000001\n%endmacro", NULL);
  check("%if 0\n%if 1/0\n%error skipped\n%endif\n%endif", "");
  check("%macro loop 0\nloop\n%endmacro\nloop", NULL);
  check("%define A B\n%define B A\ndb A", NULL);
  check("%macro m 2\n%endmacro\nm 1", NULL);
  check("%include 'abi.inc'", NULL);
  check("%if 1", NULL);
  check("%endif", NULL);
  check("%macro m 0", NULL);
  check("db 'x", NULL);
  char *out = NULL, error[4];
  assert(!ziran_nasm_expand("a\0b", 3, &out, error, sizeof error) && !out && !error[3]);
  return 0;
}
