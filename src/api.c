/* PS5 Cheat Hub - HTTP API, access control and user data. SPDX-License-Identifier: GPL-3.0-or-later */
#include "common.h"
#include <arpa/inet.h>
#include <dirent.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <unistd.h>

pthread_mutex_t g_user_lock = PTHREAD_MUTEX_INITIALIZER;
cJSON *g_user; /* {settings, titles:{TID:{fav,selected,verified,suspect,presets,auto,last}}, updated, tokens} */
volatile bool g_quit;

static char g_pin[7];
static int  g_pin_fails;
static long long g_pin_wait;

extern const char web_index[];
extern const size_t web_index_size;
extern const char web_icon[];
extern const size_t web_icon_size;

/* ---------------------------------------------------------------- user data */
void user_save(void) {
  char p[300];
  snprintf(p, sizeof p, "%s/user.json", g_data);
  write_json(p, g_user);
}

cJSON *user_title(const char *tid) { return jchild(jchild(g_user, "titles"), tid); }

static void random_hex(char *out, size_t bytes) {
  uint8_t b[32];
  FILE *f = fopen("/dev/urandom", "rb");
  if (!f || fread(b, 1, bytes, f) != bytes) abort(); /* never hand out a guessable token */
  fclose(f);
  to_hex(b, bytes, out);
}

static void new_pin(void) {
  char h[17];
  random_hex(h, 8);
  snprintf(g_pin, sizeof g_pin, "%06llu", strtoull(h, NULL, 16) % 1000000);
}

void api_init(void) {
  char p[300];
  snprintf(p, sizeof p, "%s/user.json", g_data);
  g_user = read_json(p);
  jchild(g_user, "settings");
  jchild(g_user, "titles");
  jchild(g_user, "tokens");
  new_pin();
}

static bool setting(const char *key) {
  pthread_mutex_lock(&g_user_lock);
  bool b = jbool(cJSON_GetObjectItem(g_user, "settings"), key);
  pthread_mutex_unlock(&g_user_lock);
  return b;
}

bool api_lan_enabled(void) { return setting("lan"); }

int http_port(void) {
  static int port;
  const char *e = port ? NULL : getenv("CH_PORT"); /* only set by the tests */
  if (!port) port = e ? atoi(e) : CH_PORT;
  return port;
}

/* ---------------------------------------------------------------- access */
static bool token_ok(const Req *r) {
  const char *c = strstr(r->cookie, "chub=");
  char t[33];
  if (!c || strlen(c += 5) < 32) return false;
  memcpy(t, c, 32);
  t[32] = 0;
  pthread_mutex_lock(&g_user_lock);
  bool ok = cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItem(g_user, "tokens"), t) != NULL;
  pthread_mutex_unlock(&g_user_lock);
  return ok;
}

/* Only literal addresses: a web page that points its own name at this console is turned away. */
static bool host_ok(const Req *r) {
  char h[128];
  struct in_addr a;
  snprintf(h, sizeof h, "%s", r->host);
  h[strcspn(h, ":")] = 0;
  return !strcmp(h, "localhost") || inet_pton(AF_INET, h, &a) == 1;
}

static bool allowed(const Req *r) { return r->loopback || token_ok(r); }

static cJSON *fail(const char *why) {
  cJSON *o = cJSON_CreateObject();
  cJSON_AddBoolToObject(o, "ok", false);
  cJSON_AddStringToObject(o, "reason", why);
  return o;
}

static cJSON *okay(void) {
  cJSON *o = cJSON_CreateObject();
  cJSON_AddBoolToObject(o, "ok", true);
  return o;
}

/* The custom header cannot be sent by a foreign web page without a permission this server never gives. */
bool api_may_post(Req *r) {
  if (!host_ok(r) || !r->header_ok) {
    http_json(r, 403, fail("forbidden"));
    return false;
  }
  if (!allowed(r) && strcmp(r->path, "/api/pair")) {
    http_json(r, 401, fail("pair"));
    return false;
  }
  return true;
}

static void pair(Req *r, const cJSON *b) {
  pthread_mutex_lock(&g_user_lock);
  bool wait = now_ms() < g_pin_wait, ok = !wait && !strcmp(jstr(b, "pin"), g_pin);
  char tok[33], extra[160];
  if (ok) {
    random_hex(tok, 16);
    cJSON *t = jchild(g_user, "tokens");
    while (cJSON_GetArraySize(t) >= 8) cJSON_DeleteItemFromArray(t, 0);
    jset(t, tok, cJSON_CreateNumber((double)time(NULL)));
    user_save();
    new_pin(); /* single use */
    g_pin_fails = 0;
  } else if (!wait && ++g_pin_fails >= 5) {
    g_pin_fails = 0;
    g_pin_wait = now_ms() + 60000;
    new_pin();
  }
  pthread_mutex_unlock(&g_user_lock);
  if (!ok) {
    http_json(r, 401, fail(wait ? "pin_wait" : "pin_wrong"));
    return;
  }
  snprintf(extra, sizeof extra, "Cache-Control: no-store\r\nSet-Cookie: chub=%s; Path=/; Max-Age=31536000; HttpOnly; SameSite=Strict\r\n", tok);
  http_send(r, 200, "application/json", "{\"ok\":true}", 11, extra);
}

/* ---------------------------------------------------------------- status and diagnostics */
static void lan_ip(char *out, size_t n) {
  struct ifaddrs *l, *i;
  *out = 0;
  if (getifaddrs(&l)) return;
  for (i = l; i; i = i->ifa_next)
    if (i->ifa_addr && i->ifa_addr->sa_family == AF_INET && !(i->ifa_flags & IFF_LOOPBACK) && !*out)
      inet_ntop(AF_INET, &((struct sockaddr_in *)i->ifa_addr)->sin_addr, out, (socklen_t)n);
  freeifaddrs(l);
}

static cJSON *status(const Req *r) {
  cJSON *o = cJSON_CreateObject();
  char ip[40];
  cJSON_AddStringToObject(o, "version", CH_VERSION);
  cJSON_AddItemToObject(o, "playing", engine_playing());
  cJSON_AddItemToObject(o, "db", db_summary());
  cJSON_AddItemToObject(o, "update", update_status());
  const char *b = plat_blocked();
  cJSON_AddStringToObject(o, "blocked", b ? b : "");
  cJSON_AddBoolToObject(o, "local", r->loopback);
  cJSON_AddBoolToObject(o, "tile", plat_tile_ok());
  pthread_mutex_lock(&g_user_lock);
  cJSON_AddItemToObject(o, "settings", cJSON_Duplicate(cJSON_GetObjectItem(g_user, "settings"), 1));
  cJSON_AddItemToObject(o, "updated", cJSON_Duplicate(cJSON_GetObjectItem(g_user, "updated"), 1));
  cJSON *last = cJSON_AddObjectToObject(o, "last"), *favs = cJSON_AddObjectToObject(o, "favs"), *t;
  int worked = 0;
  cJSON_ArrayForEach(t, cJSON_GetObjectItem(g_user, "titles")) {
    const cJSON *l = cJSON_GetObjectItem(t, "last");
    int f = cJSON_GetArraySize(cJSON_GetObjectItem(t, "fav"));
    worked += cJSON_GetArraySize(cJSON_GetObjectItem(t, "verified"));
    if (cJSON_IsNumber(l)) cJSON_AddNumberToObject(last, t->string, l->valuedouble);
    if (f) cJSON_AddNumberToObject(favs, t->string, f);
  }
  cJSON_AddNumberToObject(o, "worked", worked);
  if (r->loopback) cJSON_AddStringToObject(o, "pin", g_pin); /* shown on the TV only */
  pthread_mutex_unlock(&g_user_lock);
  lan_ip(ip, sizeof ip);
  cJSON_AddStringToObject(o, "ip", ip);
  cJSON_AddNumberToObject(o, "port", http_port());
  return o;
}

/* Programs that also change game memory. They are reported, never stopped. */
static void spot(const char *name, int pid, void *ud) {
  static const struct { const char *part, *label; } k[] = {
      {"CheatRunner", "CheatRunner"}, {"etaHEN", "etaHEN"}, {"OnionHEN", "OnionHEN"}, {"kylin", "Kylin Core"}, {"ps5debug", "ps5debug"},
      {"PSXS5", "PSXS5"}, {"shadowmount", "ShadowMount+"}, {"pldmgr", "Payload Manager"}, {"websrv", "websrv"}, {"kstuff", "Kstuff"},
      {"elfldr", "ELF loader"}};
  for (size_t i = 0; i < sizeof k / sizeof *k; i++)
    if (strcasestr(name, k[i].part)) {
      cJSON *o = cJSON_CreateObject();
      cJSON_AddStringToObject(o, "name", k[i].label);
      cJSON_AddStringToObject(o, "process", name);
      cJSON_AddNumberToObject(o, "pid", pid);
      cJSON_AddBoolToObject(o, "cheats", i < 6);
      cJSON_AddItemToArray(ud, o);
      return;
    }
}

static cJSON *diagnostics(void) {
  cJSON *o = cJSON_CreateObject();
  cJSON_AddStringToObject(o, "version", CH_VERSION);
  plat_info(o);
  const char *b = plat_blocked();
  cJSON_AddStringToObject(o, "blocked", b ? b : "");
  plat_processes(spot, cJSON_AddArrayToObject(o, "programs"));
  cJSON_AddItemToObject(o, "playing", engine_playing());
  cJSON_AddItemToObject(o, "db", db_summary());
  char p[300];
  snprintf(p, sizeof p, "%s/write.tmp", g_data);
  cJSON_AddBoolToObject(o, "storage", write_file_atomic(p, "x", 1) == 0);
  unlink(p);
  cJSON_AddItemToObject(o, "log", log_json());
  return o;
}

/* ---------------------------------------------------------------- actions */
static cJSON *import_usb(void) {
  cJSON *res = okay();
  int found = 0;
  for (int i = 0; i < 8; i++) {
    char dir[200], p[600];
    const char *err;
    snprintf(dir, sizeof dir, "%s/mnt/usb%d/cheathub", g_root, i);
    DIR *d = opendir(dir);
    struct dirent *e;
    while (d && (e = readdir(d))) {
      size_t n = strlen(e->d_name);
      if (e->d_name[0] == '.' || (!cheat_ext(e->d_name) && (n < 5 || strcasecmp(e->d_name + n - 4, ".zip")))) continue;
      found++;
      snprintf(p, sizeof p, "%s/%s", dir, e->d_name);
      if (db_import(p, e->d_name, res, &err) && !strcmp(err, "bad_zip")) {
        cJSON *a = cJSON_GetObjectItem(res, "rejected"), *o = cJSON_CreateObject();
        if (!a) a = cJSON_AddArrayToObject(res, "rejected");
        cJSON_AddStringToObject(o, "file", e->d_name);
        cJSON_AddStringToObject(o, "reason", err);
        cJSON_AddItemToArray(a, o);
      }
    }
    if (d) closedir(d);
  }
  if (found) return res;
  cJSON_Delete(res);
  return fail("usb_nothing_found");
}

static cJSON *set_settings(const cJSON *b, bool local) {
  static const char *const flags[] = {"auto", "compatDownloads", "checkApp"};
  static const char *const texts[] = {"lang", "appRepo"};
  pthread_mutex_lock(&g_user_lock);
  cJSON *s = jchild(g_user, "settings");
  const cJSON *v;
  for (size_t i = 0; i < 3; i++)
    if (cJSON_IsBool(v = cJSON_GetObjectItemCaseSensitive(b, flags[i]))) jset(s, flags[i], cJSON_CreateBool(cJSON_IsTrue(v)));
  for (size_t i = 0; i < 2; i++)
    if (cJSON_IsString(v = cJSON_GetObjectItemCaseSensitive(b, texts[i])) && strlen(v->valuestring) < 120)
      jset(s, texts[i], cJSON_CreateString(v->valuestring));
  /* Network access is opened from the console itself, not from the network. */
  if (local && cJSON_IsBool(v = cJSON_GetObjectItemCaseSensitive(b, "lan"))) jset(s, "lan", cJSON_CreateBool(cJSON_IsTrue(v)));
  if (local && jbool(b, "forgetDevices")) jset(g_user, "tokens", cJSON_CreateObject());
  user_save();
  pthread_mutex_unlock(&g_user_lock);
  return okay();
}

static cJSON *preset(const char *tid, const cJSON *b) {
  const char *name = jstr(b, "name"), *act = jstr(b, "action");
  cJSON *o = NULL, *i, *list;
  if (!*name || strlen(name) > 60) return fail("bad_request");
  pthread_mutex_lock(&g_user_lock);
  cJSON *ps = jchild(user_title(tid), "presets");
  if (!strcmp(act, "save")) { /* what is switched on now */
    cJSON *ids = cJSON_CreateArray();
    cJSON_ArrayForEach(i, cJSON_GetObjectItem(user_title(tid), "selected")) cJSON_AddItemToArray(ids, cJSON_CreateString(i->string));
    jset(ps, name, ids);
    user_save();
    o = okay();
  } else if (!strcmp(act, "delete")) {
    cJSON_DeleteItemFromObjectCaseSensitive(ps, name);
    user_save();
    o = okay();
  }
  list = cJSON_Duplicate(cJSON_GetObjectItemCaseSensitive(ps, name), 1);
  pthread_mutex_unlock(&g_user_lock);
  if (!o && !strcmp(act, "apply") && list) {
    cJSON *res;
    o = okay();
    res = cJSON_AddArrayToObject(o, "results");
    cJSON_ArrayForEach(i, list) {
      cJSON *a = engine_set(tid, i->valuestring ? i->valuestring : "", true, false);
      cJSON_AddStringToObject(a, "id", i->valuestring ? i->valuestring : "");
      if (!jbool(a, "ok")) jset(o, "ok", cJSON_CreateFalse());
      cJSON_AddItemToArray(res, a);
    }
    if (!jbool(o, "ok")) cJSON_AddStringToObject(o, "reason", "preset_partly");
  }
  cJSON_Delete(list);
  return o ? o : fail("bad_request");
}

static cJSON *title_info(const char *tid) {
  cJSON *o = engine_title(tid), *g = game_info(tid);
  pthread_mutex_lock(&g_user_lock);
  cJSON *u = user_title(tid);
  cJSON_AddBoolToObject(o, "auto", jbool(u, "auto"));
  cJSON *pr = cJSON_Duplicate(cJSON_GetObjectItem(u, "presets"), 1);
  cJSON_AddItemToObject(o, "presets", pr ? pr : cJSON_CreateObject());
  pthread_mutex_unlock(&g_user_lock);
  if (!g) {
    char name[160];
    db_name(tid, name, sizeof name);
    g = cJSON_CreateObject();
    cJSON_AddStringToObject(g, "id", tid);
    cJSON_AddStringToObject(g, "name", *name ? name : tid);
    cJSON_AddStringToObject(g, "version", jstr(o, "version"));
    cJSON_AddStringToObject(g, "platform", !strncmp(tid, "PPSA", 4) ? "PS5" : !strncmp(tid, "CUSA", 4) ? "PS4" : "other");
  }
  cJSON_AddItemToObject(o, "game", g);
  return o;
}

/* ---------------------------------------------------------------- routes */
static void get(Req *r, const char *p) {
  char tid[16];
  bool t = query_get(r, "tid", tid, sizeof tid) && strlen(tid) == 9 && title_id_at(tid);
  if (!strcmp(p, "status")) http_json(r, 200, status(r));
  else if (!strcmp(p, "playing")) http_json(r, 200, engine_playing());
  else if (!strcmp(p, "games")) {
    char f[4];
    http_json(r, 200, games_list(query_get(r, "refresh", f, sizeof f)));
  } else if (!strcmp(p, "titles")) http_json(r, 200, db_titles());
  else if (!strcmp(p, "game") && t) http_json(r, 200, title_info(tid));
  else if (!strcmp(p, "cover") && t) {
    char path[400];
    if (game_cover(tid, path, sizeof path)) http_file(r, path, "image/png");
    else http_send(r, 404, "text/plain", "", 0, NULL);
  } else if (!strcmp(p, "sources")) http_json(r, 200, sources_get());
  else if (!strcmp(p, "diagnostics")) http_json(r, 200, diagnostics());
  else if (!strcmp(p, "appupdate")) http_json(r, 200, app_update_check());
  else http_json(r, 404, fail("not_found"));
}

static void post(Req *r, const char *p) {
  const char *err = "bad_request";
  cJSON *out = NULL;
  if (!strcmp(p, "import")) {
    char name[160];
    out = okay();
    query_get(r, "name", name, sizeof name);
    if (!*r->body_file || db_import(r->body_file, name, out, &err)) {
      jset(out, "ok", cJSON_CreateFalse());
      cJSON_AddStringToObject(out, "reason", err);
    }
    http_json(r, 200, out);
    return;
  }
  cJSON *b = cJSON_Parse(r->body ? r->body : "{}");
  const char *tid = jstr(b, "tid"), *id = jstr(b, "id");
  bool t = strlen(tid) == 9 && title_id_at(tid), on = jbool(b, "on");
  if (!strcmp(p, "pair")) {
    pair(r, b);
    cJSON_Delete(b);
    return;
  }
  if (!strcmp(p, "cheat") && t && strlen(id) == 12) out = engine_set(tid, id, on, jbool(b, "confirm"));
  else if (!strcmp(p, "alloff")) out = engine_all_off();
  else if (!strcmp(p, "fav") && t && strlen(id) == 12) {
    pthread_mutex_lock(&g_user_lock);
    cJSON *f = jchild(user_title(tid), "fav");
    if (on) jset(f, id, cJSON_CreateTrue());
    else cJSON_DeleteItemFromObjectCaseSensitive(f, id);
    user_save();
    pthread_mutex_unlock(&g_user_lock);
    out = okay();
  } else if (!strcmp(p, "auto") && t) {
    pthread_mutex_lock(&g_user_lock);
    jset(user_title(tid), "auto", cJSON_CreateBool(on));
    user_save();
    pthread_mutex_unlock(&g_user_lock);
    out = okay();
  } else if (!strcmp(p, "preset") && t) out = preset(tid, b);
  else if (!strcmp(p, "settings")) out = set_settings(b, r->loopback);
  else if (!strcmp(p, "update")) out = update_start(jstr(b, "mode"), tid, &err) ? fail(err) : okay();
  else if (!strcmp(p, "update/cancel")) update_cancel(), out = okay();
  else if (!strcmp(p, "sources")) out = sources_set(cJSON_DetachItemFromObject(b, "list"), &err) ? fail(err) : okay();
  else if (!strcmp(p, "sources/clear")) out = db_remove_source(id) ? fail(err) : okay();
  else if (!strcmp(p, "importusb")) out = import_usb();
  else if (!strcmp(p, "tile")) {
    int rc = plat_install_tile(true, jbool(b, "all"));
    out = !rc ? okay() : fail(rc > 0 ? "tile_all" : "tile_failed");
  }
  else if (!strcmp(p, "quit") && r->loopback) g_quit = true, out = okay();
  http_json(r, out ? 200 : 400, out ? out : fail("bad_request"));
  cJSON_Delete(b);
}

void api_handle(Req *r) {
  bool is_get = !strcmp(r->method, "GET"), is_post = !strcmp(r->method, "POST");
  if (!host_ok(r)) {
    http_json(r, 403, fail("forbidden"));
    return;
  }
  if (is_get && (!strcmp(r->path, "/") || !strcmp(r->path, "/index.html"))) {
    http_send(r, 200, "text/html; charset=utf-8", web_index, web_index_size,
              "Cache-Control: no-cache\r\nContent-Security-Policy: default-src 'self'; style-src 'self' 'unsafe-inline'; "
              "script-src 'self' 'unsafe-inline'; img-src 'self' data:\r\n");
    return;
  }
  if (is_get && !strcmp(r->path, "/icon.png")) {
    http_send(r, 200, "image/png", web_icon, web_icon_size, "Cache-Control: max-age=86400\r\n");
    return;
  }
  if (is_get && !strcmp(r->path, "/cheathub.appcache")) {
    /* Keeps the interface on the console, so it can explain how to start the service when it is not running. */
    char m[200], sha[41];
    git_blob_sha(web_index, web_index_size, sha);
    int n = snprintf(m, sizeof m, "CACHE MANIFEST\n# %s %s\nCACHE:\n/\n/icon.png\nNETWORK:\n*\n", CH_VERSION, sha);
    http_send(r, 200, "text/cache-manifest", m, (size_t)n, "Cache-Control: no-cache\r\n");
    return;
  }
  if (is_get && !strncmp(r->path, "/formats/", 9) && name_ok(r->path + 9) && allowed(r)) { /* converters the owner put there */
    char p[400];
    snprintf(p, sizeof p, "%s%s", g_data, r->path);
    http_file(r, p, "text/javascript");
    return;
  }
  if (strncmp(r->path, "/api/", 5) || (!is_get && !is_post)) {
    http_send(r, 404, "text/plain", "Not found", 9, NULL);
    return;
  }
  if (is_post) {
    if (api_may_post(r)) post(r, r->path + 5);
  } else if (!allowed(r)) http_json(r, 401, fail("pair"));
  else get(r, r->path + 5);
}
