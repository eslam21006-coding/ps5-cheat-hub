/* PS5 Cheat Hub - small HTTP/1.1 server (one request per connection). SPDX-License-Identifier: GPL-3.0-or-later */
#include "common.h"
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>

#define MAX_BODY (64u << 20)
#define MAX_CLIENTS 16

static volatile bool g_stop;
static int g_clients;
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;

static int send_all(int fd, const void *p, size_t n) {
  const char *c = p;
  while (n) {
    ssize_t r = send(fd, c, n, MSG_NOSIGNAL);
    if (r <= 0) return -1;
    c += r, n -= (size_t)r;
  }
  return 0;
}

void http_send(Req *r, int code, const char *type, const void *data, size_t len, const char *extra) {
  char h[900];
  const char *t = code == 200 ? "OK" : code == 400 ? "Bad Request" : code == 401 ? "Unauthorized" : code == 403 ? "Forbidden"
                  : code == 404 ? "Not Found" : code == 413 ? "Too Large" : "Error";
  int n = snprintf(h, sizeof h,
                   "HTTP/1.1 %d %s\r\nContent-Type: %s\r\nContent-Length: %zu\r\nConnection: close\r\n"
                   "X-Content-Type-Options: nosniff\r\nX-Frame-Options: DENY\r\nReferrer-Policy: no-referrer\r\n%s\r\n",
                   code, t, type, len, extra ? extra : "Cache-Control: no-store\r\n");
  if (!send_all(r->fd, h, (size_t)n)) send_all(r->fd, data, len);
}

void http_json(Req *r, int code, cJSON *j) {
  char *s = cJSON_PrintUnformatted(j);
  http_send(r, code, "application/json; charset=utf-8", s ? s : "{}", s ? strlen(s) : 2, NULL);
  free(s);
  cJSON_Delete(j);
}

void http_file(Req *r, const char *path, const char *type) {
  char *b;
  size_t n;
  if (read_file(path, 16u << 20, &b, &n)) http_send(r, 404, "text/plain", "", 0, NULL);
  else http_send(r, 200, type, b, n, "Cache-Control: private, max-age=86400\r\n");
  free(b);
}

static int hexv(int c) { return c >= '0' && c <= '9' ? c - '0' : (c |= 32) >= 'a' && c <= 'f' ? c - 'a' + 10 : -1; }

bool query_get(const Req *r, const char *key, char *out, size_t n) {
  size_t kl = strlen(key), w = 0;
  *out = 0;
  for (const char *p = r->query; *p; p += strcspn(p, "&"), p += *p == '&') {
    if (strncmp(p, key, kl) || p[kl] != '=') continue;
    for (p += kl + 1; *p && *p != '&' && w + 1 < n; p++) {
      if (*p == '%' && hexv(p[1]) >= 0 && hexv(p[2]) >= 0) {
        int c = hexv(p[1]) << 4 | hexv(p[2]);
        if (c) out[w++] = (char)c;
        p += 2;
      } else out[w++] = *p == '+' ? ' ' : *p;
    }
    out[w] = 0;
    return true;
  }
  return false;
}

static void header(const char *h, const char *name, char *out, size_t n) {
  size_t l = strlen(name);
  *out = 0;
  while ((h = strstr(h, "\r\n"))) {
    h += 2;
    if (strncasecmp(h, name, l) || h[l] != ':') continue;
    h += l + 1;
    h += strspn(h, " \t");
    snprintf(out, n, "%.*s", (int)strcspn(h, "\r\n"), h);
    return;
  }
}

/* Home networks only: RFC 1918, link-local, loopback. */
static bool private_ip(uint32_t a) {
  return a >> 24 == 10 || a >> 24 == 127 || a >> 20 == 0xAC1 || a >> 16 == 0xC0A8 || a >> 16 == 0xA9FE;
}

typedef struct { int fd; uint32_t ip; } Conn;

static void serve(int fd, uint32_t ip) {
  static int serial;
  char buf[8192], v[300];
  size_t n = 0;
  char *end = NULL;
  Req r = {.fd = fd, .loopback = ip >> 24 == 127};
  while (n < sizeof buf - 1) {
    ssize_t k = recv(fd, buf + n, sizeof buf - 1 - n, 0);
    if (k <= 0) return;
    n += (size_t)k;
    buf[n] = 0;
    if ((end = strstr(buf, "\r\n\r\n"))) break;
  }
  char target[1280];
  if (!end || sscanf(buf, "%7s %1279s HTTP/1.", r.method, target) != 2 || target[0] != '/') {
    http_send(&r, 400, "text/plain", "", 0, NULL);
    return;
  }
  size_t body_at = (size_t)(end + 4 - buf);
  end[2] = 0;
  char *q = strchr(target, '?');
  if (q) *q++ = 0;
  snprintf(r.path, sizeof r.path, "%s", target);
  snprintf(r.query, sizeof r.query, "%s", q ? q : "");
  header(buf, "Cookie", r.cookie, sizeof r.cookie);
  header(buf, "Host", r.host, sizeof r.host);
  header(buf, "X-CheatHub", v, sizeof v);
  r.header_ok = *v != 0;
  header(buf, "Content-Length", v, sizeof v);
  unsigned long long want = strtoull(v, NULL, 10);
  if (want > MAX_BODY) {
    http_send(&r, 413, "text/plain", "", 0, NULL);
    return;
  }
  bool big = !strcmp(r.path, "/api/import");
  if (want && !api_may_post(&r)) return; /* do not store anything for strangers */
  if (want) {
    int out = -1;
    if (big) {
      pthread_mutex_lock(&g_lock);
      snprintf(r.body_file, sizeof r.body_file, "%s/upload%d.tmp", g_data, serial++ % 64);
      pthread_mutex_unlock(&g_lock);
      out = open(r.body_file, O_WRONLY | O_CREAT | O_TRUNC, 0600);
      if (out < 0) want = 0;
    } else if (want > 1u << 20) {
      http_send(&r, 413, "text/plain", "", 0, NULL);
      return;
    } else r.body = xcalloc((size_t)want + 1, 1);
    size_t have = n - body_at, got = 0;
    if (have > want) have = (size_t)want;
    char chunk[16384];
    memcpy(chunk, buf + body_at, have);
    while (got < want) {
      if (!have) {
        size_t ask = (size_t)want - got < sizeof chunk ? (size_t)want - got : sizeof chunk;
        ssize_t k = recv(fd, chunk, ask, 0);
        if (k <= 0) break;
        have = (size_t)k;
      }
      if (big ? write(out, chunk, have) != (ssize_t)have : (memcpy(r.body + got, chunk, have), false)) break;
      got += have;
      have = 0;
    }
    if (out >= 0) close(out);
    r.body_len = got;
    if (got == want) api_handle(&r);
  } else api_handle(&r);
  free(r.body);
  if (*r.body_file) unlink(r.body_file);
}

static void *client(void *arg) {
  Conn c = *(Conn *)arg;
  free(arg);
  serve(c.fd, c.ip);
  shutdown(c.fd, SHUT_RDWR);
  close(c.fd);
  pthread_mutex_lock(&g_lock);
  g_clients--;
  pthread_mutex_unlock(&g_lock);
  return NULL;
}

static int open_listener(bool lan) {
  int fd = socket(AF_INET, SOCK_STREAM, 0), one = 1;
  if (fd < 0) return -1;
  setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
  struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons((uint16_t)http_port())};
  a.sin_addr.s_addr = htonl(lan ? INADDR_ANY : INADDR_LOOPBACK);
  if (bind(fd, (struct sockaddr *)&a, sizeof a) || listen(fd, 16)) {
    close(fd);
    return -1;
  }
  return fd;
}

void http_stop(void) { g_stop = true; }

void *http_thread(void *arg) {
  (void)arg;
  int fd = -1, fails = 0;
  bool lan = false;
  while (!g_stop) {
    bool want = api_lan_enabled();
    /* The network stack drops listeners in rest mode without an error: open a fresh one after waking. */
    if (fd >= 0 && (want != lan || plat_resumed())) {
      close(fd);
      fd = -1;
    }
    if (fd < 0) {
      fd = open_listener(lan = want);
      if (fd < 0) {
        if (fails++ % 20 == 0) ch_log("error", "cannot open port %d: %s", http_port(), strerror(errno));
        usleep(500000);
        continue;
      }
      fails = 0;
      ch_log("info", "listening on %s:%d", lan ? "all local interfaces" : "127.0.0.1", http_port());
    }
    struct pollfd p = {.fd = fd, .events = POLLIN};
    int rc = poll(&p, 1, 1000);
    if (rc == 0) continue;
    struct sockaddr_in a;
    socklen_t al = sizeof a;
    int c = rc > 0 && (p.revents & POLLIN) ? accept(fd, (struct sockaddr *)&a, &al) : -1;
    if (c < 0) {
      if (errno == EINTR || errno == EAGAIN || errno == ECONNABORTED) continue;
      close(fd);
      fd = -1;
      usleep(200000);
      continue;
    }
    uint32_t ip = ntohl(a.sin_addr.s_addr);
    struct timeval tv = {.tv_sec = 15};
    setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    setsockopt(c, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
    pthread_mutex_lock(&g_lock);
    bool ok = private_ip(ip) && g_clients < MAX_CLIENTS;
    if (ok) g_clients++;
    pthread_mutex_unlock(&g_lock);
    Conn *cn = xcalloc(1, sizeof *cn);
    *cn = (Conn){c, ip};
    pthread_t t;
    if (ok && !ch_thread(&t, client, cn)) {
      pthread_detach(t);
      continue;
    }
    if (ok) {
      pthread_mutex_lock(&g_lock);
      g_clients--;
      pthread_mutex_unlock(&g_lock);
    }
    free(cn);
    close(c);
  }
  if (fd >= 0) close(fd);
  return NULL;
}
