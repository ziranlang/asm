/* Native-only contention check. Guest code uses static data and no guest stack. */
#define _POSIX_C_SOURCE 200809L
#include <pthread.h>
#include <stdlib.h>

extern int guest(void);

enum { workers = 4, calls = 512 };

static pthread_barrier_t start;
static int results[workers][calls];

static void *collect(void *data) {
  int *out = data;
  int status = pthread_barrier_wait(&start);
  if (status && status != PTHREAD_BARRIER_SERIAL_THREAD) {
    abort();
  }
  for (int i = 0; i < calls; ++i) {
    out[i] = guest();
  }
  return NULL;
}

int main(void) {
  pthread_t threads[workers];
  if (pthread_barrier_init(&start, NULL, workers)) {
    return 1;
  }
  for (int i = 0; i < workers; ++i) {
    if (pthread_create(&threads[i], NULL, collect, results[i])) {
      return 2;
    }
  }
  unsigned char seen[workers * calls] = {0};
  for (int i = 0; i < workers; ++i) {
    if (pthread_join(threads[i], NULL)) {
      return 3;
    }
    for (int j = 0; j < calls; ++j) {
      unsigned ticket = (unsigned)results[i][j];
      if (ticket >= workers * calls || seen[ticket]++) {
        return 4;
      }
    }
  }
  return pthread_barrier_destroy(&start) || guest() != workers * calls;
}
