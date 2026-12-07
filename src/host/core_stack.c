// Device-sized core stack for the simulator. See core_stack.h.
//
// Layout of the one mapping (stack grows down):
//
//   map ──► [ guard page(s), PROT_NONE ][ base … base+size: the core's stack ][ slack: thread start-up frames ]
//                                         ▲ painted 0xA5                       ▲ pthread starts here (top)
//
// pthreads can't be smaller than 16 KB on macOS/arm64 (and 10240 isn't a page multiple), so the thread gets the
// whole region and its entry function alloca()s away everything above base+size: the job loop then has ~size
// bytes left before it touches the guard. A SIGSEGV/SIGBUS handler on an alternate stack names the overflow.
#include "host/core_stack.h"

#include <alloca.h>
#include <errno.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#include "core/log.h"

static const char* TAG = "core_stack";

#define PAINT 0xA5
#define SLACK (32 * 1024)  // room for the thread's start-up frames above the core stack

static struct {
  bool enabled;
  size_t size, page, map_len;
  uint8_t *map, *base;   // base = first usable byte (just above the guard)
  uint8_t* top;          // the job loop's stack pointer after trimming (≈ base + size)
  pthread_t th;
  pthread_mutex_t mu;
  pthread_cond_t cv_job, cv_done;
  core_job_fn fn;
  void* arg;
  bool has_job, done;
  uint32_t jobs;
} cs = {.mu = PTHREAD_MUTEX_INITIALIZER, .cv_job = PTHREAD_COND_INITIALIZER, .cv_done = PTHREAD_COND_INITIALIZER};

static size_t round_up(size_t n, size_t to) { return (n + to - 1) / to * to; }

static void on_fault(int sig, siginfo_t* si, void* uc) {
  (void)uc;
  uint8_t* a = (uint8_t*)si->si_addr;
  if (cs.map && a >= cs.map && a < cs.base + 64) {
    char msg[200];
    int n = snprintf(msg, sizeof(msg),
                     "\nE core_stack: CORE STACK OVERFLOW: a core call needed more than the device's %zu-byte shell "
                     "stack (fault at guard%+ld). The device would crash here too: shrink locals on this path.\n",
                     cs.size, (long)(a - cs.base));
    if (n > 0) (void)!write(STDERR_FILENO, msg, (size_t)n);
  }
  signal(sig, SIG_DFL);  // re-fault with the default action: the process dies (non-zero, core/crash report)
}

static size_t free_bytes(void) {  // untouched bytes above the guard: scan up from base for the first non-paint byte
  const uint8_t* p = cs.base;
  while (p < cs.top && *p == PAINT) p++;
  return (size_t)(p - cs.base);
}

__attribute__((noinline)) static void job_loop(void) {
  for (;;) {
    pthread_mutex_lock(&cs.mu);
    while (!cs.has_job) pthread_cond_wait(&cs.cv_job, &cs.mu);
    core_job_fn fn = cs.fn;
    void* arg = cs.arg;
    pthread_mutex_unlock(&cs.mu);
    fn(arg);
    pthread_mutex_lock(&cs.mu);
    cs.jobs++;
    cs.has_job = false;
    cs.done = true;
    pthread_cond_signal(&cs.cv_done);
    pthread_mutex_unlock(&cs.mu);
  }
}

static void* worker(void* unused) {
  (void)unused;
  // Our own alternate signal stack, so the overflow handler can run when this thread's stack is exhausted.
  stack_t alt = {.ss_size = 64 * 1024, .ss_flags = 0};
  alt.ss_sp = malloc(alt.ss_size);
  if (!alt.ss_sp || sigaltstack(&alt, NULL)) LOG_W(TAG, "no alternate signal stack: an overflow will crash silently");
  // Trim: give the job loop exactly the device's stack. Everything between here and base+size is skipped.
  char here;
  uint8_t* want = cs.base + cs.size;
  size_t skip = (uint8_t*)&here > want ? (size_t)((uint8_t*)&here - want) : 0;
  volatile uint8_t* gap = alloca(skip + 1);
  gap[0] = 0;
  cs.top = (uint8_t*)gap;
  LOG_I(TAG, "core thread up: %zu bytes usable below its frame (asked %zu; guard page under it)",
        (size_t)(cs.top - cs.base), cs.size);
  job_loop();
  return NULL;
}

int core_stack_start(size_t bytes) {
  if (!bytes) {
    LOG_I(TAG, "core stack: disabled (core runs on the main thread, 8 MB stack)");
    return 0;
  }
  cs.page = (size_t)getpagesize();
  cs.size = bytes;
  size_t region = round_up(bytes + SLACK, cs.page);
  cs.map_len = cs.page + region;
  void* m = mmap(NULL, cs.map_len, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
  if (m == MAP_FAILED) {
    LOG_E(TAG, "mmap %zu: %s — running the core on the main thread", cs.map_len, strerror(errno));
    return -1;
  }
  cs.map = m;
  cs.base = cs.map + cs.page;
  if (mprotect(cs.map, cs.page, PROT_NONE)) {
    LOG_E(TAG, "guard page: %s", strerror(errno));
    munmap(m, cs.map_len);
    cs.map = NULL;
    return -1;
  }
  memset(cs.base, PAINT, region);
  struct sigaction sa = {.sa_flags = SA_SIGINFO | SA_ONSTACK | SA_NODEFER};
  sa.sa_sigaction = on_fault;
  sigemptyset(&sa.sa_mask);
  sigaction(SIGSEGV, &sa, NULL);
  sigaction(SIGBUS, &sa, NULL);
  pthread_attr_t at;
  pthread_attr_init(&at);
  int e = pthread_attr_setstack(&at, cs.base, region);
  if (!e) e = pthread_create(&cs.th, &at, worker, NULL);
  pthread_attr_destroy(&at);
  if (e) {
    LOG_E(TAG, "core thread: %s — running the core on the main thread", strerror(e));
    munmap(m, cs.map_len);
    cs.map = NULL;
    return -1;
  }
  cs.enabled = true;
  LOG_I(TAG, "core stack: %zu bytes (device shell task), guard page %zu bytes, page-aligned region %zu", bytes, cs.page,
        region);
  return 0;
}

void core_stack_run(core_job_fn fn, void* arg) {
  if (!cs.enabled || pthread_equal(pthread_self(), cs.th)) {
    fn(arg);
    return;
  }
  pthread_mutex_lock(&cs.mu);
  cs.fn = fn;
  cs.arg = arg;
  cs.done = false;
  cs.has_job = true;
  pthread_cond_signal(&cs.cv_job);
  while (!cs.done) pthread_cond_wait(&cs.cv_done, &cs.mu);
  pthread_mutex_unlock(&cs.mu);
}

void core_stack_stats(core_stack_stats_t* out) {
  memset(out, 0, sizeof(*out));
  out->enabled = cs.enabled;
  out->jobs = cs.jobs;
  if (!cs.enabled || !cs.top) return;
  out->size = cs.size;
  out->avail = (size_t)(cs.top - cs.base);
  out->free_min = free_bytes();
  out->used_max = out->avail > out->free_min ? out->avail - out->free_min : 0;
}

__attribute__((noinline)) static size_t burn(size_t left) {
  volatile uint8_t frame[240];
  frame[0] = (uint8_t)left;
  frame[sizeof(frame) - 1] = (uint8_t)left;
  if (left <= sizeof(frame)) return frame[0];
  return burn(left - sizeof(frame) - 16) + frame[sizeof(frame) - 1];
}

void core_stack_burn(size_t bytes) {
  LOG_I(TAG, "self-test: burning ~%zu bytes of core stack", bytes);
  size_t r = burn(bytes);
  LOG_I(TAG, "self-test: survived (%zu)", r & 1);
}
