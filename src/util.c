/* PS5 Cheat Hub - helpers. SPDX-License-Identifier: GPL-3.0-or-later */
#include "common.h"
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

char g_data[256] = "/data/cheathub";

/* ---------------------------------------------------------------- log ring */
#define LOG_LINES 400
static char g_lines[LOG_LINES][240];
static unsigned g_line_n;
static pthread_mutex_t g_log_lock = PTHREAD_MUTEX_INITIALIZER;

/* The console's default thread stack size is not documented, so it is never relied on. */
int ch_thread(pthread_t *t, void *(*fn)(void *), void *arg) {
  pthread_attr_t a;
  pthread_attr_init(&a);
  pthread_attr_setstacksize(&a, 1 << 20);
  int rc = pthread_create(t, &a, fn, arg);
  pthread_attr_destroy(&a);
  return rc;
}

void ch_log(const char *level, const char *fmt, ...) {
  char msg[200], ts[16];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(msg, sizeof msg, fmt, ap);
  va_end(ap);
  time_t t = time(NULL);
  struct tm tm;
  localtime_r(&t, &tm);
  strftime(ts, sizeof ts, "%H:%M:%S", &tm);
  pthread_mutex_lock(&g_log_lock);
  snprintf(g_lines[g_line_n++ % LOG_LINES], sizeof g_lines[0], "%s %s %s", ts, level, msg);
  pthread_mutex_unlock(&g_log_lock);
  printf("[cheathub] %s %s\n", level, msg);
  fflush(stdout);
}

cJSON *log_json(void) {
  cJSON *a = cJSON_CreateArray();
  pthread_mutex_lock(&g_log_lock);
  for (unsigned i = g_line_n > LOG_LINES ? g_line_n - LOG_LINES : 0; i < g_line_n; i++)
    cJSON_AddItemToArray(a, cJSON_CreateString(g_lines[i % LOG_LINES]));
  pthread_mutex_unlock(&g_log_lock);
  return a;
}

/* ---------------------------------------------------------------- memory and files */
void *xcalloc(size_t n, size_t sz) {
  void *p = calloc(n ? n : 1, sz ? sz : 1);
  if (!p) abort();
  return p;
}

char *xstrndup(const char *s, size_t n) {
  char *p = xcalloc(n + 1, 1);
  memcpy(p, s, n);
  return p;
}

int read_file(const char *path, size_t max, char **out, size_t *len) {
  *out = NULL;
  int fd = open(path, O_RDONLY);
  if (fd < 0) return -1;
  struct stat st;
  if (fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_size < 0 || (size_t)st.st_size > max) {
    close(fd);
    return -1;
  }
  size_t n = 0, want = (size_t)st.st_size;
  char *b = xcalloc(want + 1, 1);
  while (n < want) {
    ssize_t r = read(fd, b + n, want - n);
    if (r <= 0) break;
    n += (size_t)r;
  }
  close(fd);
  if (n != want) {
    free(b);
    return -1;
  }
  *out = b;
  if (len) *len = n;
  return 0;
}

int write_file_atomic(const char *path, const void *data, size_t len) {
  char tmp[512];
  /* Unique per thread so two writers never share a temp file. */
  snprintf(tmp, sizeof tmp, "%s.%lx.tmp", path, (unsigned long)(uintptr_t)pthread_self());
  int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0644);
  if (fd < 0) return -1;
  size_t n = 0;
  while (n < len) {
    ssize_t r = write(fd, (const char *)data + n, len - n);
    if (r <= 0) break;
    n += (size_t)r;
  }
  bool ok = n == len && fsync(fd) == 0;
  if (close(fd) != 0 || !ok || rename(tmp, path) != 0) {
    unlink(tmp);
    return -1;
  }
  return 0;
}

int mkdir_p(const char *path) {
  char b[512];
  snprintf(b, sizeof b, "%s", path);
  for (char *p = b + 1; *p; p++)
    if (*p == '/') {
      *p = 0;
      mkdir(b, 0755);
      *p = '/';
    }
  return mkdir(b, 0755) == 0 || errno == EEXIST ? 0 : -1;
}

bool path_exists(const char *path) {
  struct stat st;
  return stat(path, &st) == 0;
}

/* ---------------------------------------------------------------- JSON */
cJSON *read_json(const char *path) {
  char *txt = NULL;
  cJSON *j = NULL;
  if (read_file(path, 32u << 20, &txt, NULL) == 0) {
    j = cJSON_Parse(txt);
    if (!j) ch_log("warn", "ignoring unreadable file %s", path);
  }
  free(txt);
  return j ? j : cJSON_CreateObject();
}

int write_json(const char *path, const cJSON *j) {
  char *s = cJSON_PrintUnformatted(j);
  if (!s) return -1;
  int rc = write_file_atomic(path, s, strlen(s));
  if (rc) ch_log("error", "cannot save %s", path);
  free(s);
  return rc;
}

const char *jstr(const cJSON *o, const char *key) {
  const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, key);
  return cJSON_IsString(v) && v->valuestring ? v->valuestring : "";
}

bool jbool(const cJSON *o, const char *key) {
  return cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(o, key));
}

void jset(cJSON *o, const char *key, cJSON *v) {
  if (cJSON_GetObjectItemCaseSensitive(o, key)) cJSON_ReplaceItemInObjectCaseSensitive(o, key, v);
  else cJSON_AddItemToObject(o, key, v);
}

cJSON *jchild(cJSON *o, const char *key) {
  cJSON *c = cJSON_GetObjectItemCaseSensitive(o, key);
  if (cJSON_IsObject(c)) return c;
  c = cJSON_CreateObject();
  jset(o, key, c);
  return c;
}

/* ---------------------------------------------------------------- hex and base64 */
static int nib(int c) {
  if (c >= '0' && c <= '9') return c - '0';
  c |= 32;
  return c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
}

int hex_bytes(const char *s, uint8_t **out, uint32_t *len) {
  size_t n = 0;
  *out = NULL;
  *len = 0;
  for (const char *p = s; *p; p++) {
    if (strchr(" \t\r\n-,:", *p)) continue;
    if (nib(*p) < 0) return -1;
    n++;
  }
  if (!n || n > 2 * 65536) return -1;
  uint8_t *b = xcalloc((n + 1) / 2, 1);
  size_t i = n & 1; /* some files drop the leading zero */
  for (const char *p = s; *p; p++) {
    int v = nib(*p);
    if (v < 0) continue;
    b[i / 2] |= (uint8_t)(i & 1 ? v : v << 4);
    i++;
  }
  *out = b;
  *len = (uint32_t)((n + 1) / 2);
  return 0;
}

void to_hex(const uint8_t *b, size_t n, char *out) {
  static const char d[] = "0123456789abcdef";
  for (size_t i = 0; i < n; i++) {
    out[2 * i] = d[b[i] >> 4];
    out[2 * i + 1] = d[b[i] & 15];
  }
  out[2 * n] = 0;
}

uint8_t *b64_decode(const char *s, size_t n, size_t *out_len) {
  uint8_t *o = xcalloc(n / 4 * 3 + 4, 1);
  uint32_t acc = 0;
  int bits = 0;
  size_t w = 0;
  for (size_t i = 0; i < n; i++) {
    int c = (unsigned char)s[i], v;
    if (c >= 'A' && c <= 'Z') v = c - 'A';
    else if (c >= 'a' && c <= 'z') v = c - 'a' + 26;
    else if (c >= '0' && c <= '9') v = c - '0' + 52;
    else if (c == '+') v = 62;
    else if (c == '/') v = 63;
    else if (c == '=') break;
    else if (isspace(c)) continue;
    else {
      free(o);
      return NULL;
    }
    acc = acc << 6 | (uint32_t)v;
    if ((bits += 6) >= 8) o[w++] = (uint8_t)(acc >> (bits -= 8));
  }
  *out_len = w;
  return o;
}

/* ---------------------------------------------------------------- SHA-1 (git blob ids) */
static void sha1_block(Sha1 *s, const uint8_t *p) {
  uint32_t w[80], a = s->h[0], b = s->h[1], c = s->h[2], d = s->h[3], e = s->h[4];
#define ROL(x, k) ((x) << (k) | (x) >> (32 - (k)))
  for (int i = 0; i < 16; i++)
    w[i] = (uint32_t)p[4 * i] << 24 | (uint32_t)p[4 * i + 1] << 16 | (uint32_t)p[4 * i + 2] << 8 | p[4 * i + 3];
  for (int i = 16; i < 80; i++) w[i] = ROL(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
  for (int i = 0; i < 80; i++) {
    uint32_t f, k;
    if (i < 20) f = (b & c) | (~b & d), k = 0x5A827999;
    else if (i < 40) f = b ^ c ^ d, k = 0x6ED9EBA1;
    else if (i < 60) f = (b & c) | (b & d) | (c & d), k = 0x8F1BBCDC;
    else f = b ^ c ^ d, k = 0xCA62C1D6;
    uint32_t t = ROL(a, 5) + f + e + k + w[i];
    e = d, d = c, c = ROL(b, 30), b = a, a = t;
  }
  s->h[0] += a, s->h[1] += b, s->h[2] += c, s->h[3] += d, s->h[4] += e;
}

void sha1_init(Sha1 *s) {
  static const uint32_t iv[5] = {0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476, 0xC3D2E1F0};
  memcpy(s->h, iv, sizeof iv);
  s->n = 0;
}

void sha1_add(Sha1 *s, const void *p, size_t n) {
  const uint8_t *d = p;
  while (n--) {
    s->b[s->n++ & 63] = *d++;
    if (!(s->n & 63)) sha1_block(s, s->b);
  }
}

void sha1_hex(Sha1 *s, char out[41]) {
  uint64_t bits = s->n * 8;
  uint8_t l[8], dig[20];
  sha1_add(s, "\x80", 1);
  while ((s->n & 63) != 56) sha1_add(s, "", 1);
  for (int i = 0; i < 8; i++) l[i] = (uint8_t)(bits >> (56 - 8 * i));
  sha1_add(s, l, 8);
  for (int i = 0; i < 20; i++) dig[i] = (uint8_t)(s->h[i / 4] >> (24 - 8 * (i % 4)));
  to_hex(dig, 20, out);
}

void git_blob_sha(const void *data, size_t n, char out[41]) {
  char h[40];
  Sha1 s;
  sha1_init(&s);
  sha1_add(&s, h, (size_t)snprintf(h, sizeof h, "blob %zu", n) + 1); /* includes the NUL */
  sha1_add(&s, data, n);
  sha1_hex(&s, out);
}

/* ---------------------------------------------------------------- title ids and versions */
bool title_id_at(const char *s) {
  for (int i = 0; i < 4; i++)
    if (s[i] < 'A' || s[i] > 'Z') return false;
  for (int i = 4; i < 9; i++)
    if (s[i] < '0' || s[i] > '9') return false;
  return true;
}

bool find_title_id(const char *s, char out[10]) {
  for (size_t n = strlen(s); n >= 9; s++, n--)
    if (title_id_at(s)) {
      memcpy(out, s, 9);
      out[9] = 0;
      return true;
    }
  return false;
}

int ver_cmp(const char *a, const char *b) {
  for (;;) {
    while (*a && !isdigit((unsigned char)*a)) a++;
    while (*b && !isdigit((unsigned char)*b)) b++;
    if (!*a && !*b) return 0;
    unsigned long x = *a ? strtoul(a, (char **)&a, 10) : 0, y = *b ? strtoul(b, (char **)&b, 10) : 0;
    if (x != y) return x < y ? -1 : 1;
  }
}

/* First digits(.digits)+ run: "PPSA03974_02.120.000_02112590.mc4" -> "02.120.000". */
bool ver_from_name(const char *name, char out[24]) {
  char tid[10];
  const char *p = find_title_id(name, tid) ? strstr(name, tid) + 9 : name;
  for (; *p; p++) {
    if (!isdigit((unsigned char)*p) || isalnum((unsigned char)p[-(p > name)])) continue;
    size_t n = strspn(p, "0123456789.");
    while (n && p[n - 1] == '.') n--;
    if (memchr(p, '.', n) && n < 24) {
      memcpy(out, p, n);
      out[n] = 0;
      return true;
    }
    p += n ? n - 1 : 0;
  }
  return false;
}

long long now_ms(void) {
  struct timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return (long long)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}
