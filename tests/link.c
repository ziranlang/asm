#include <assert.h>
extern int answer(void);
extern int scaled(const int *, long);
extern int (*ptr_to_answer)(void);

int increment(void) {
  return 1;
}

int main(void) {
  const int data[] = {11, 23, 41};
  assert(answer() == 42 && ptr_to_answer == answer && scaled(data, 2) == 23);
  return 0;
}
