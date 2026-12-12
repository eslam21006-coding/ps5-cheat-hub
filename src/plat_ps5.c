/* PS5 Cheat Hub - console backend.
 * Memory access, process lookup and the DNS fallback follow CheatRunner (GPL-3.0, (c) maj0r and contributors); the tile installer
 * follows ftpsrv / Payload Manager (GPL-3.0, (c) John Tornblom, itsPLK). SPDX-License-Identifier: GPL-3.0-or-later */
#include "common.h"
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <ps5/kernel.h>
#include <ps5/mdbg.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/sysctl.h>
#include <sys/time.h>
#include <unistd.h>

char g_root[128] = "";

typedef struct { uint32_t app_id; uint64_t unknown1; char title_id[14]; char unknown2[0x3c]; } AppInfo;
typedef struct { char head[45]; char message[3075]; } Notify;

int sceSystemServiceGetAppIdOfRunningBigApp(void);
int sceSystemServiceGetAppTitleId(int app_id, char *out);
int sceKernelGetAppInfo(pid_t pid, AppInfo *info);
int sceKernelSendNotificationRequest(int, Notify *, size_t, int);
int sceAppInstUtilInitialize(void);
int sceAppInstUtilTerminate(void);
int sceUserServiceInitialize(void *);
int sceSystemServiceLaunchWebBrowser(const char *uri, void *);

/* ---------------------------------------------------------------- start */
static volatile sig_atomic_t g_resumed;
static void on_cont(int s) { (void)s; g_resumed = 1; }

bool plat_resumed(void) {
  if (!g_resumed) return false;
  g_resumed = 0;
  ch_log("info", "console woke up");
  return true;
}

int plat_init(void) {
  pid_t me = getpid();
  uint8_t caps[16], attrs[32];
  signal(SIGCONT, on_cont);
  if (!kernel_get_proc(me)) return -1;
  kernel_set_ucred_uid(me, 0);
  kernel_set_ucred_ruid(me, 0);
  kernel_set_ucred_svuid(me, 0);
  kernel_set_ucred_rgid(me, 0);
  kernel_set_ucred_svgid(me, 0);
  intptr_t root = kernel_get_root_vnode();
  if (root) {
    kernel_set_proc_rootdir(me, root);
    kernel_set_proc_jaildir(me, root);
  }
  kernel_set_ucred_authid(me, 0x4801000000000013ull);
  memset(caps, 0xff, sizeof caps);
  kernel_set_ucred_caps(me, caps);
  if (!kernel_get_ucred_attrs(me, attrs)) {
    attrs[3] |= 0x80;
    kernel_set_ucred_attrs(me, attrs);
  }
  return 0;
}

const char *plat_blocked(void) {
  if (!KERNEL_OFFSET_VMSPACE_VM_PMAP) return "firmware_unsupported";
  return kernel_get_proc(getpid()) ? NULL : "no_kernel_access";
}

void plat_info(cJSON *o) {
  uint32_t fw = kernel_get_fw_version() >> 16;
  char s[16];
  snprintf(s, sizeof s, "%x.%02x", fw >> 8, fw & 0xff);
  cJSON_AddStringToObject(o, "firmware", s);
  cJSON_AddBoolToObject(o, "kernel", kernel_get_proc(getpid()) != 0);
  cJSON_AddBoolToObject(o, "root", getuid() == 0);
}

static void *notify_thread(void *a) { /* the call can stall when several arrive at once */
  sceKernelSendNotificationRequest(0, a, sizeof(Notify), 0);
  free(a);
  return NULL;
}

void plat_notify(const char *fmt, ...) {
  Notify *n = xcalloc(1, sizeof *n);
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(n->message, sizeof n->message, fmt, ap);
  va_end(ap);
  pthread_t t;
  if (ch_thread(&t, notify_thread, n)) free(n);
  else pthread_detach(t);
}

/* ---------------------------------------------------------------- processes */
static void each_proc(bool (*cb)(const uint8_t *k, int size, void *ud), void *ud) {
  int mib[4] = {1, 14, 8, 0};
  size_t n = 0;
  if (sysctl(mib, 4, NULL, &n, NULL, 0) || !n) return;
  n += 16384;
  uint8_t *b = xcalloc(n, 1);
  if (!sysctl(mib, 4, b, &n, NULL, 0))
    for (uint8_t *p = b; p + 4 <= b + n;) {
      int sz;
      memcpy(&sz, p, sizeof sz);
      if (sz < 467 || (size_t)sz > (size_t)(b + n - p)) break;
      if (cb(p, sz, ud)) break;
      p += sz;
    }
  free(b);
}

typedef struct { uint32_t app_id; int pid; } Find;

static bool match_app(const uint8_t *k, int size, void *ud) {
  Find *f = ud;
  AppInfo i = {0};
  int pid;
  (void)size;
  memcpy(&pid, k + 72, sizeof pid);
  if (sceKernelGetAppInfo(pid, &i) || i.app_id != f->app_id) return false;
  f->pid = pid;
  return true;
}

typedef struct { void (*cb)(const char *, int, void *); void *ud; } List;

static bool list_one(const uint8_t *k, int size, void *ud) {
  List *l = ud;
  char name[21] = "";
  int pid;
  (void)size;
  memcpy(&pid, k + 72, sizeof pid);
  memcpy(name, k + 447, 20);
  l->cb(name, pid, l->ud);
  return false;
}

void plat_processes(void (*cb)(const char *name, int pid, void *ud), void *ud) {
  List l = {cb, ud};
  each_proc(list_one, &l);
}

int plat_regions(int pid, Region **out) {
  int mib[4] = {CTL_KERN, KERN_PROC, 32 /* KERN_PROC_VMMAP */, pid}, n = 0;
  size_t len = 0;
  *out = NULL;
  if (sysctl(mib, 4, NULL, &len, NULL, 0) || !len) return 0;
  len += 8192;
  uint8_t *b = xcalloc(len, 1);
  if (sysctl(mib, 4, b, &len, NULL, 0)) len = 0;
  for (uint8_t *p = b; p + 4 <= b + len;) {
    int sz;
    memcpy(&sz, p, sizeof sz);
    if (sz <= 136 || (size_t)sz > (size_t)(b + len - p)) break;
    if (!(n & 255) && !(*out = realloc(*out, (size_t)(n + 256) * sizeof(Region)))) abort();
    Region *r = &(*out)[n++];
    memset(r, 0, sizeof *r);
    memcpy(&r->start, p + 8, 8);
    memcpy(&r->end, p + 16, 8);
    memcpy(&r->prot, p + 56, 4);
    snprintf(r->path, sizeof r->path, "%.*s", sz - 136, (const char *)p + 136);
    p += sz;
  }
  free(b);
  return n;
}

/* The module list has no base for some PS4 titles; the memory map does. */
static uint64_t base_from_map(int pid) {
  Region *r;
  int n = plat_regions(pid, &r);
  uint64_t named = 0, low = 0;
  for (int i = 0; i < n; i++) {
    if (!(r[i].prot & 4) || !r[i].start) continue;
    size_t l = strlen(r[i].path);
    if (l >= 9 && !strcmp(r[i].path + l - 9, "eboot.bin") && (!named || r[i].start < named)) named = r[i].start;
    if (!low || r[i].start < low) low = r[i].start;
  }
  free(r);
  return named ? named : low < 0x100000000ull ? low : 0;
}

bool plat_running(Running *r) {
  static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
  static Running c; /* one lookup per process: reading the files of a suspended game can block */
  static long long tried;
  memset(r, 0, sizeof *r);
  int app = sceSystemServiceGetAppIdOfRunningBigApp();
  if (app <= 0) return false;
  Find f = {(uint32_t)app, 0};
  pthread_mutex_lock(&lock);
  if (c.app_id == (uint32_t)app && c.pid && !kill(c.pid, 0)) f.pid = c.pid;
  else each_proc(match_app, &f);
  if (!f.pid) {
    memset(&c, 0, sizeof c);
    pthread_mutex_unlock(&lock);
    return false;
  }
  if (c.pid != f.pid || c.app_id != f.app_id) {
    char t[32] = "";
    memset(&c, 0, sizeof c);
    tried = 0;
    if (sceSystemServiceGetAppTitleId(app, t) || !*t) {
      AppInfo i = {0};
      if (!sceKernelGetAppInfo(f.pid, &i)) memcpy(t, i.title_id, 13);
    }
    if (strlen(t) != 9 || !title_id_at(t) || !strcmp(t, TILE_ID)) {
      pthread_mutex_unlock(&lock);
      return false;
    }
    c.pid = f.pid;
    c.app_id = f.app_id;
    memcpy(c.tid, t, 10);
  }
  if ((!c.base || !*c.ver) && now_ms() - tried > 3000) {
    tried = now_ms();
    if (!c.base) c.base = plat_handle_base(c.pid, 0);
    if (!c.base) c.base = base_from_map(c.pid);
    static const char *const sub[] = {"patch0", "app0"};
    for (int i = 0; i < 2 && !*c.ver; i++) {
      char d[80];
      snprintf(d, sizeof d, "/proc/%d/root/%s/sce_sys", c.pid, sub[i]);
      param_read(d, "contentVersion", c.ver, sizeof c.ver);
    }
    if (!*c.ver) {
      cJSON *g = game_info(c.tid);
      snprintf(c.ver, sizeof c.ver, "%s", jstr(g, "version"));
      cJSON_Delete(g);
    }
  }
  *r = c;
  pthread_mutex_unlock(&lock);
  return true;
}

bool plat_same_game(const Running *r) {
  return sceSystemServiceGetAppIdOfRunningBigApp() == (int)r->app_id && !kill(r->pid, 0);
}

uint64_t plat_handle_base(int pid, int handle) {
  intptr_t b = kernel_dynlib_mapbase_addr(pid, (uint32_t)handle);
  return b > 0 ? (uint64_t)b : 0;
}

uint64_t plat_module_base(int pid, const char *name) {
  uint32_t h = 0;
  return kernel_dynlib_handle(pid, name, &h) ? 0 : plat_handle_base(pid, (int)h);
}

/* ---------------------------------------------------------------- memory */
static pthread_mutex_t g_mem = PTHREAD_MUTEX_INITIALIZER; /* mdbg calls switch this process's credentials for a moment */

int plat_read(int pid, uint64_t addr, void *buf, size_t len) {
  pthread_mutex_lock(&g_mem);
  int rc = mdbg_copyout(pid, (intptr_t)addr, buf, len);
  pthread_mutex_unlock(&g_mem);
  return rc ? -1 : 0;
}

/* Virtual to physical through the game's own page tables. Page protections are never changed. */
static int phys_write(int pid, uint64_t va, const uint8_t *p, size_t len) {
  uint64_t d[2];
  intptr_t proc = kernel_get_proc(pid);
  uint64_t vm = proc ? kernel_getlong(proc + KERNEL_OFFSET_PROC_P_VMSPACE) : 0;
  if (!vm || !KERNEL_OFFSET_VMSPACE_VM_PMAP || kernel_copyout((intptr_t)(vm + (uint64_t)KERNEL_OFFSET_VMSPACE_VM_PMAP + 32), d, sizeof d)) return -1;
  uint64_t dmap = d[0] - d[1]; /* pm_pml4 (kernel address) - pm_cr3 (physical) */
  while (len) {
    uint64_t pte = d[1], phys = 0, left = 0;
    for (int bit = 39; bit >= 12; bit -= 9) {
      pte = kernel_getlong((intptr_t)(dmap + (pte & 0xffffffffff000ull) + ((va >> bit) & 511) * 8));
      if (!(pte & 1)) return -1; /* not in memory */
      if ((pte & 0x80) || bit == 12) {
        uint64_t mask = (1ull << bit) - 1;
        phys = (pte & ((1ull << 52) - 1) & ~mask) | (va & mask);
        left = mask + 1 - (va & mask);
        break;
      }
    }
    size_t n = left < len ? (size_t)left : len;
    if (!n || kernel_copyin(p, (intptr_t)(dmap + phys), n)) return -1;
    va += n, p += n, len -= n;
  }
  return 0;
}

int plat_write(int pid, uint64_t addr, const void *buf, size_t len) {
  pthread_mutex_lock(&g_mem);
  /* The debug call stopped working for writes after 8.20. */
  int rc = (kernel_get_fw_version() >> 16) <= 0x820 ? mdbg_copyin(pid, buf, (intptr_t)addr, len) : phys_write(pid, addr, buf, len);
  pthread_mutex_unlock(&g_mem);
  return rc ? -1 : 0;
}

/* ---------------------------------------------------------------- downloads */
int sceNetInit(void);
int sceNetPoolCreate(const char *name, int size, int flags);
int sceNetPoolDestroy(int id);
int sceSslInit(size_t pool);
int sceSslTerm(int id);
int sceHttpInit(int net, int ssl, size_t pool);
int sceHttpTerm(int id);
int sceHttpCreateTemplate(int id, const char *agent, int ver, int proxy);
int sceHttpsSetSslCallback(int id, void *cb, void *arg);
int sceHttpSetResponseHeaderMaxSize(int id, size_t size);
int sceHttpDeleteTemplate(int id);
int sceHttpCreateConnectionWithURL(int tmpl, const char *url, int keep);
int sceHttpDeleteConnection(int id);
int sceHttpCreateRequestWithURL(int conn, int method, const char *url, uint64_t len);
int sceHttpDeleteRequest(int id);
int sceHttpSendRequest(int req, const void *data, size_t size);
int sceHttpSetConnectTimeOut(int id, unsigned int us);
int sceHttpSetResolveTimeOut(int id, unsigned int us);
int sceHttpSetSendTimeOut(int id, unsigned int us);
int sceHttpSetRecvTimeOut(int id, unsigned int us);
int sceHttpGetResponseContentLength(int req, int *known, uint64_t *len);
int sceHttpGetStatusCode(int req, int *status);
int sceHttpReadData(int req, void *data, size_t size);
int sceHttpAddRequestHeader(int req, const char *name, const char *value, unsigned int mode);
int sceHttpSetAutoRedirect(int id, int on);
int sceHttpGetAllResponseHeaders(int req, char **h, size_t *n);

static int accept_any_certificate(void) { return 0; }

/* Asks a public resolver directly, for this one lookup. The console's own network settings are not touched. */
static int resolve(const char *host, char ip[16]) {
  static const char *const servers[] = {"8.8.8.8", "1.1.1.1"};
  uint8_t q[300] = {0}, a[1500];
  uint16_t id = (uint16_t)arc4random();
  size_t n = 12;
  q[0] = (uint8_t)(id >> 8), q[1] = (uint8_t)id, q[2] = 1, q[5] = 1;
  for (const char *p = host; *p;) {
    size_t l = strcspn(p, ".");
    if (!l || l > 63 || n + l + 6 > sizeof q) return -1;
    q[n++] = (uint8_t)l;
    memcpy(q + n, p, l);
    n += l, p += l + (p[l] == '.');
  }
  n++, q[n + 1] = 1, q[n + 3] = 1, n += 4;
  for (int s = 0; s < 2; s++) {
    struct sockaddr_in sa = {.sin_family = AF_INET, .sin_port = htons(53)};
    struct timeval tv = {.tv_sec = 4};
    inet_pton(AF_INET, servers[s], &sa.sin_addr);
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) return -1;
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    ssize_t r = connect(fd, (struct sockaddr *)&sa, sizeof sa) || send(fd, q, n, 0) != (ssize_t)n ? -1 : recv(fd, a, sizeof a, 0);
    close(fd);
    if (r < 12 || a[0] != q[0] || a[1] != q[1] || !(a[2] & 0x80)) continue;
    size_t len = (size_t)r, at = n;
    for (int k = a[6] << 8 | a[7]; k > 0 && at + 12 <= len; k--) {
      while (at < len && a[at] && (a[at] & 0xC0) != 0xC0) at += a[at] + 1u;
      at += at < len && a[at] ? 2 : 1;
      if (at + 10 > len) break;
      size_t rl = (size_t)(a[at + 8] << 8 | a[at + 9]);
      if (a[at + 1] == 1 && rl == 4 && at + 14 <= len) {
        snprintf(ip, 16, "%u.%u.%u.%u", a[at + 10], a[at + 11], a[at + 12], a[at + 13]);
        return 0;
      }
      at += 10 + rl;
    }
  }
  return -1;
}

/* Copies the Location header; false when there is none. */
static bool location(int req, char *out, size_t n) {
  char *h = NULL;
  size_t len = 0;
  if (sceHttpGetAllResponseHeaders(req, &h, &len) < 0 || !h) return false;
  for (size_t i = 0; i + 9 < len; i++) {
    if ((i && h[i - 1] != '\n') || strncasecmp(h + i, "Location:", 9)) continue;
    i += 9;
    while (i < len && h[i] == ' ') i++;
    size_t k = i;
    while (k < len && h[k] != '\r' && h[k] != '\n') k++;
    if (k - i >= n) return false;
    snprintf(out, n, "%.*s", (int)(k - i), h + i);
    return true;
  }
  return false;
}

static int fetch_once(const char *first, const char *path, size_t max, bool verify, void (*progress)(size_t, size_t), int *status) {
  static bool net;
  char url[2048], next[2048], direct[2200], host[200], ip[16];
  int rc = -1, pool = -1, ssl = -1, http = -1, tmpl = -1, e = 0;
  const char *step = NULL;
  *status = 0;
  if (!net) net = sceNetInit() >= 0;
  snprintf(url, sizeof url, "%s", first);
  if ((pool = sceNetPoolCreate("cheathub", 512 * 1024, 0)) < 0 || (ssl = sceSslInit(384 * 1024)) < 0 ||
      (http = sceHttpInit(pool, ssl, 256 * 1024)) < 0 || (tmpl = sceHttpCreateTemplate(http, "CheatHub/" CH_VERSION, 2, 1)) < 0) {
    step = "prepare", e = pool < 0 ? pool : ssl < 0 ? ssl : http < 0 ? http : tmpl;
    goto out;
  }
  sceHttpSetResponseHeaderMaxSize(tmpl, 0x4000);
  sceHttpSetConnectTimeOut(tmpl, 15000000);
  sceHttpSetResolveTimeOut(tmpl, 10000000);
  sceHttpSetSendTimeOut(tmpl, 15000000);
  sceHttpSetRecvTimeOut(tmpl, 30000000);
  if (!verify) sceHttpsSetSslCallback(tmpl, (void *)accept_any_certificate, NULL);
  for (int hop = 0; hop < 5; hop++) {
    if (strncmp(url, "https://", 8)) break;
    const char *use = url, *h = url + 8;
    size_t hl = strcspn(h, "/:?");
    *host = 0;
    /* The system resolver is tried first (verify == true); this path is for consoles whose DNS blocks everything. */
    if (!verify && hl < sizeof host) {
      snprintf(host, sizeof host, "%.*s", (int)hl, h);
      if (!resolve(host, ip)) snprintf(direct, sizeof direct, "https://%s%s", ip, h + hl), use = direct;
      else {
        ch_log("warn", "no answer from 8.8.8.8 or 1.1.1.1 for %s", host);
        *host = 0;
      }
    }
    int conn = sceHttpCreateConnectionWithURL(tmpl, use, 0), req = conn < 0 ? -1 : sceHttpCreateRequestWithURL(conn, 0, use, 0);
    bool again = false;
    if (req < 0) step = "open", e = conn < 0 ? conn : req;
    else {
      if (*host) sceHttpAddRequestHeader(req, "Host", host, 0);
      sceHttpSetAutoRedirect(req, 0);
      if ((e = sceHttpSendRequest(req, NULL, 0)) < 0 || (e = sceHttpGetStatusCode(req, status)) < 0) step = "connect";
      else {
        if (*status >= 300 && *status < 400 && location(req, next, sizeof next)) {
          snprintf(url, sizeof url, "%s", next);
          *status = 0;
          again = true;
        } else if (*status == 200) {
          int known = 1, fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644), n = -1;
          uint64_t total = 0;
          size_t got = 0, cap = 128 * 1024;
          char *b = xcalloc(cap, 1);
          sceHttpGetResponseContentLength(req, &known, &total);
          if (known) total = 0; /* 0 means the length is valid */
          while (fd >= 0 && (n = sceHttpReadData(req, b, cap)) > 0) {
            if ((got += (size_t)n) > max || write(fd, b, (size_t)n) != n) {
              n = -1;
              break;
            }
            if (progress) progress(got, (size_t)total);
          }
          if (fd >= 0) close(fd);
          free(b);
          rc = fd >= 0 && n == 0 && (!total || got == total) ? 0 : -1;
        } else rc = 0;
      }
      sceHttpDeleteRequest(req);
    }
    if (conn >= 0) sceHttpDeleteConnection(conn);
    if (!again) break;
  }
out:
  if (step) ch_log("warn", "%s download, %s failed: 0x%08x %.60s", verify ? "normal" : "compatible", step, (unsigned)e, url);
  if (tmpl >= 0) sceHttpDeleteTemplate(tmpl);
  if (http >= 0) sceHttpTerm(http);
  if (ssl >= 0) sceSslTerm(ssl);
  if (pool >= 0) sceNetPoolDestroy(pool);
  return rc;
}

int plat_fetch(const char *url, const char *path, size_t max, bool allow_unverified, void (*progress)(size_t, size_t), int *status) {
  static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
  pthread_mutex_lock(&lock);
  static bool blocked; /* the normal way failed and the other worked: do not wait for it again on every file */
  int rc = -1;
  *status = 0;
  if (!allow_unverified || !blocked) rc = fetch_once(url, path, max, true, progress, status);
  if (rc && !*status && allow_unverified) {
    rc = fetch_once(url, path, max, false, progress, status);
    blocked = *status > 0;
  }
  pthread_mutex_unlock(&lock);
  return rc;
}

/* ---------------------------------------------------------------- home screen tile */
extern const char tile_param[], web_icon[];
extern const size_t tile_param_size, web_icon_size;

static bool same_file(const char *path, const char *data, size_t n) {
  char *b;
  size_t len;
  bool same = read_file(path, 4u << 20, &b, &len) == 0 && len == n && !memcmp(b, data, n);
  free(b);
  return same;
}

#define TILE_DIR "/user/app/" TILE_ID "/sce_sys"

int plat_install_tile(bool force) {
  const char *param = TILE_DIR "/param.json", *icon = TILE_DIR "/icon0.png";
  if (!force && same_file(param, tile_param, tile_param_size) && same_file(icon, web_icon, web_icon_size)) return 0;
  int (*install)(const char *, const char *, void *) = NULL;
  uint32_t h;
  int rc = sceAppInstUtilInitialize();
  if (rc) {
    ch_log("error", "home screen icon: installer not available (0x%08x)", (unsigned)rc);
    return -1;
  }
  if (!kernel_dynlib_handle(-1, "libSceAppInstUtil.sprx", &h)) install = (void *)kernel_dynlib_resolve(-1, h, "Wudg3Xe3heE");
  if (!install) {
    /* Firmware 12 and later only has sceAppInstUtilAppInstallAll. Never call it: on a 13.60 console it pointed a game on the M.2
     * drive at a leftover folder in /user/app, and the game stopped starting (CE-105773-3). */
    sceAppInstUtilTerminate();
    ch_log("info", "home screen icon: this firmware has no call for a single title");
    if (!path_exists(param)) return 1;
    /* An icon from an earlier version stays. The home screen reads this file directly, so a new picture needs no registration. */
    if (!same_file(icon, web_icon, web_icon_size)) write_file_atomic(icon, web_icon, web_icon_size);
    return 0;
  }
  rc = -1;
  if (!mkdir_p(TILE_DIR) && !write_file_atomic(param, tile_param, tile_param_size) && !write_file_atomic(icon, web_icon, web_icon_size))
    rc = install(TILE_ID, "/user/app/", NULL);
  sceAppInstUtilTerminate();
  bool ok = !rc || (unsigned)rc == 0x80990002u; /* already registered */
  ch_log(ok ? "info" : "error", "home screen icon: 0x%08x", (unsigned)rc);
  if (!ok) unlink(param); /* so the next start tries again */
  return ok ? 0 : -1;
}

void plat_open_page(const char *url, bool during_game) {
  if (!during_game && sceSystemServiceGetAppIdOfRunningBigApp() > 0) return; /* autoload must not interrupt a game */
  sceUserServiceInitialize(NULL); /* the browser call needs it; a second call does no harm */
  int rc = sceSystemServiceLaunchWebBrowser(url, NULL);
  ch_log(rc ? "warn" : "info", "open %s: 0x%08x", url, (unsigned)rc);
}
