/* PS5 Cheat Hub - Linux backend for the tests: same engine, database, server and interface against a real process.
 * CH_ROOT holds a console-like file tree and running.json {pid, tid, ver, base, module, modbase}. SPDX-License-Identifier: GPL-3.0-or-later */
#include "common.h"
#include <fcntl.h>
#include <signal.h>
#include <sys/uio.h>
#include <sys/wait.h>
#include <unistd.h>

char g_root[128];
static const char *env(const char *k) { const char *v = getenv(k); return v ? v : ""; }

int plat_init(void) {
  snprintf(g_root, sizeof g_root, "%s", env("CH_ROOT"));
  return 0;
}

static cJSON *state(void) {
  char p[300];
  snprintf(p, sizeof p, "%s/running.json", g_root);
  return read_json(p);
}

bool plat_running(Running *r) {
  cJSON *j = state();
  const cJSON *pid = cJSON_GetObjectItem(j, "pid");
  memset(r, 0, sizeof *r);
  if (cJSON_IsNumber(pid) && !kill(pid->valueint, 0)) {
    r->pid = pid->valueint;
    snprintf(r->tid, sizeof r->tid, "%s", jstr(j, "tid"));
    snprintf(r->ver, sizeof r->ver, "%s", jstr(j, "ver"));
    r->base = strtoull(jstr(j, "base"), NULL, 16);
  }
  cJSON_Delete(j);
  return r->pid != 0;
}

bool plat_same_game(const Running *r) { return !kill(r->pid, 0); }

int plat_read(int pid, uint64_t addr, void *buf, size_t len) {
  struct iovec l = {buf, len}, r = {(void *)(uintptr_t)addr, len};
  return process_vm_readv(pid, &l, 1, &r, 1, 0) == (ssize_t)len ? 0 : -1;
}

int plat_write(int pid, uint64_t addr, const void *buf, size_t len) {
  struct iovec l = {(void *)(uintptr_t)buf, len}, r = {(void *)(uintptr_t)addr, len};
  const char *lie = env("CH_LIE"); /* "file": while it exists, writes claim success and do nothing */
  if (*lie && path_exists(lie)) return 0;
  return process_vm_writev(pid, &l, 1, &r, 1, 0) == (ssize_t)len ? 0 : -1;
}

int plat_regions(int pid, Region **out) {
  char p[64], line[512];
  int n = 0;
  *out = NULL;
  snprintf(p, sizeof p, "/proc/%d/maps", pid);
  FILE *f = fopen(p, "r");
  while (f && fgets(line, sizeof line, f)) {
    unsigned long long a, b;
    if (sscanf(line, "%llx-%llx", &a, &b) != 2) continue;
    if (!(*out = realloc(*out, (size_t)(n + 1) * sizeof(Region)))) abort();
    (*out)[n++] = (Region){.start = a, .end = b};
  }
  if (f) fclose(f);
  return n;
}

uint64_t plat_module_base(int pid, const char *name) {
  cJSON *j = state();
  (void)pid;
  uint64_t b = !strcmp(jstr(j, "module"), name) ? strtoull(jstr(j, "modbase"), NULL, 16) : 0;
  cJSON_Delete(j);
  return b;
}

uint64_t plat_handle_base(int pid, int handle) { (void)pid, (void)handle; return 0; }
const char *plat_blocked(void) { return *env("CH_BLOCKED") ? env("CH_BLOCKED") : NULL; }
bool plat_resumed(void) { return false; }
void plat_info(cJSON *o) { cJSON_AddStringToObject(o, "firmware", "host"); }
void plat_processes(void (*cb)(const char *, int, void *), void *ud) { cb("CheatRunner.elf", 1, ud); }
static bool g_tile;
bool plat_tile_ok(void) { return g_tile; }
int  plat_install_tile(bool force, bool all) { /* CH_OLDTILE: behave like a firmware that can register a single title */
  (void)force;
  g_tile |= all || getenv("CH_OLDTILE");
  return g_tile ? 0 : 1;
}
void plat_open_page(const char *url, bool during_game) { (void)during_game; ch_log("info", "open page %s", url); }

void plat_notify(const char *fmt, ...) {
  char m[300];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(m, sizeof m, fmt, ap);
  va_end(ap);
  ch_log("info", "notification: %s", m);
}

/* curl, with github.com addresses redirected to CH_MIRROR when the tests run their own server. */
int plat_fetch(const char *url, const char *path, size_t max, bool allow_unverified, void (*progress)(size_t, size_t), int *status) {
  char u[1500], lim[32], code[16] = "";
  const char *mirror = env("CH_MIRROR");
  int fd[2];
  snprintf(u, sizeof u, "%s%s", *mirror ? mirror : "", *mirror ? url + strlen("https:/") : url);
  snprintf(lim, sizeof lim, "%zu", max);
  *status = 0;
  char block[600]; /* while this file exists, only compatible downloads get through */
  snprintf(block, sizeof block, "%s/dnsblocked", g_root);
  if (!allow_unverified && path_exists(block)) return -1;
  if (pipe(fd)) return -1;
  pid_t pid = fork();
  if (!pid) {
    dup2(fd[1], 1);
    close(fd[0]);
    execlp("curl", "curl", "-sL", "--max-time", "120", "--max-filesize", lim, "-A", "CheatHub", "-o", path, "-w", "%{http_code}", u, (char *)NULL);
    _exit(127);
  }
  close(fd[1]);
  ssize_t n = read(fd[0], code, sizeof code - 1);
  close(fd[0]);
  int st = 1;
  waitpid(pid, &st, 0);
  if (n > 0) *status = atoi(code);
  if (progress) progress(1, 1);
  return st ? -1 : 0;
}
