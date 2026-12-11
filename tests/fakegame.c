/* Stand-in for a game in the end-to-end tests: real machine code in its own process that loses 5 health per tick.
 * usage: fakegame <root> <title id> <version> <spec>   spec lines: "<hex offset> <hex bytes>" placed in memory first. */
#define _GNU_SOURCE
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <unistd.h>

int main(int c, char **v) {
  size_t size = 0x10000000;
  if (c < 5) return 2;
  prctl(PR_SET_PTRACER, PR_SET_PTRACER_ANY, 0, 0, 0);
  prctl(PR_SET_PDEATHSIG, SIGKILL);
  uint8_t *m = mmap(NULL, size, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
  if (m == MAP_FAILED) return 3;
  static const uint8_t hit[] = {0x83, 0x2F, 0x05, 0x90, 0x90, 0xC3}; /* sub dword [rdi],5; nop; nop; ret */
  memcpy(m + 0x1000, hit, sizeof hit);
  FILE *f = fopen(v[4], "r");
  static char line[300000];
  while (f && fgets(line, sizeof line, f)) {
    char *h;
    unsigned long o = strtoul(line, &h, 16);
    while (*h == ' ') h++;
    for (unsigned x; sscanf(h, "%2x", &x) == 1 && o < size; h += 2) m[o++] = (uint8_t)x;
  }
  if (f) fclose(f);
  char p[400], t[400];
  snprintf(p, sizeof p, "%s/running.json", v[1]);
  snprintf(t, sizeof t, "%s/running.new", v[1]);
  f = fopen(t, "w");
  fprintf(f, "{\"pid\":%d,\"tid\":\"%s\",\"ver\":\"%s\",\"base\":\"%lx\",\"module\":\"game.prx\",\"modbase\":\"%lx\"}", getpid(), v[2], v[3],
          (unsigned long)m, (unsigned long)(m + 0x8000000));
  fclose(f);
  rename(t, p);
  volatile int health = 1000000;
  snprintf(p, sizeof p, "%s/health", v[1]);
  snprintf(t, sizeof t, "%s/health.new", v[1]);
  for (;;) {
    ((void (*)(volatile int *))(uintptr_t)(m + 0x1000))(&health);
    f = fopen(t, "w");
    fprintf(f, "%d", health);
    fclose(f);
    rename(t, p);
    usleep(5000);
  }
}
