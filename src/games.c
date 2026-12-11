/* PS5 Cheat Hub - finds installed, mounted and loose games. Reads metadata only, never writes to a game.
 * SPDX-License-Identifier: GPL-3.0-or-later */
#include "common.h"
#include <dirent.h>
#include <sys/stat.h>

static cJSON *g_games;
static long long g_at;
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;

/* Where the system keeps a title's param file and icon. Mounted folders appear under /system_ex/app. */
static const char *const META[] = {
    "/user/appmeta/%s", "/user/appmeta/%s/sce_sys", "/user/appmeta/external/%s", "/system_data/priv/appmeta/%s",
    "/system_data/priv/appmeta/external/%s", "/system_ex/app/%s/sce_sys", "/user/patch/%s/sce_sys", "/user/app/%s/sce_sys",
    "/mnt/ext0/user/appmeta/%s", "/mnt/ext1/user/appmeta/%s", "/mnt/ext0/user/patch/%s/sce_sys", "/mnt/ext1/user/patch/%s/sce_sys",
    "/mnt/ext0/user/app/%s/sce_sys", "/mnt/ext1/user/app/%s/sce_sys"};
#define NMETA (sizeof META / sizeof *META)

static bool sfo_get(const uint8_t *b, size_t n, const char *key, char *out, size_t on) {
  if (n < 20 || memcmp(b, "\0PSF", 4)) return false;
#define U32(o) ((uint32_t)b[o] | (uint32_t)b[(o) + 1] << 8 | (uint32_t)b[(o) + 2] << 16 | (uint32_t)b[(o) + 3] << 24)
  uint64_t keys = U32(8), vals = U32(12), cnt = U32(16);
  for (uint64_t i = 0; i < cnt && 20 + 16 * (i + 1) <= n; i++) {
    size_t o = 20 + 16 * i;
    uint64_t k = keys + (b[o] | b[o + 1] << 8), len = U32(o + 4), v = vals + U32(o + 12);
    if (k >= n || v > n || len > n - v || !memchr(b + k, 0, n - k) || strcmp((const char *)b + k, key)) continue;
    if (b[o + 2] == 4 && b[o + 3] == 4) return false; /* integer, not text */
    snprintf(out, on, "%.*s", (int)len, (const char *)b + v);
    return *out != 0;
  }
#undef U32
  return false;
}

/* key: titleName, contentVersion, contentId or category */
bool param_read(const char *dir, const char *key, char *out, size_t n) {
  char p[512], *b = NULL;
  size_t len;
  bool ok = false;
  *out = 0;
  snprintf(p, sizeof p, "%s/param.json", dir);
  if (read_file(p, 1u << 20, &b, &len) == 0) {
    cJSON *j = cJSON_Parse(len >= 3 && !memcmp(b, "\xEF\xBB\xBF", 3) ? b + 3 : b);
    if (!strcmp(key, "category")) {
      const cJSON *c = cJSON_GetObjectItemCaseSensitive(j, "applicationCategoryType");
      snprintf(out, n, "%d", cJSON_IsNumber(c) ? c->valueint : 0);
    } else if (!strcmp(key, "titleName")) {
      const cJSON *l = cJSON_GetObjectItemCaseSensitive(j, "localizedParameters");
      const char *s = jstr(cJSON_GetObjectItemCaseSensitive(l, "en-US"), key);
      if (!*s) s = jstr(cJSON_GetObjectItemCaseSensitive(l, jstr(l, "defaultLanguage")), key);
      snprintf(out, n, "%s", s);
    } else snprintf(out, n, "%s", jstr(j, key));
    ok = *out != 0;
    cJSON_Delete(j);
  }
  free(b);
  if (ok) return true;
  snprintf(p, sizeof p, "%s/param.sfo", dir);
  if (read_file(p, 1u << 20, &b, &len)) return false;
  const uint8_t *u = (const uint8_t *)b;
  if (!strcmp(key, "titleName")) ok = sfo_get(u, len, "TITLE", out, n);
  else if (!strcmp(key, "contentVersion")) ok = sfo_get(u, len, "APP_VER", out, n) || sfo_get(u, len, "VERSION", out, n);
  else if (!strcmp(key, "contentId")) ok = sfo_get(u, len, "CONTENT_ID", out, n);
  else ok = sfo_get(u, len, "CATEGORY", out, n);
  free(b);
  return ok;
}

static void meta(const char *tid, const char *key, char *out, size_t n) {
  char d[200], v[200];
  *out = 0;
  for (size_t i = 0; i < NMETA; i++) {
    snprintf(d, sizeof d, "%s", g_root);
    snprintf(d + strlen(d), sizeof d - strlen(d), META[i], tid);
    if (!param_read(d, key, v, sizeof v)) continue;
    /* Update and base game can both be present: the higher version is the one that runs. */
    if (strcmp(key, "contentVersion")) {
      snprintf(out, n, "%s", v);
      return;
    }
    if (!*out || ver_cmp(v, out) > 0) snprintf(out, n, "%s", v);
  }
}

bool game_cover(const char *tid, char *out, size_t n) {
  for (size_t i = 0; i < NMETA; i++) {
    snprintf(out, n, "%s", g_root);
    snprintf(out + strlen(out), n - strlen(out), META[i], tid);
    snprintf(out + strlen(out), n - strlen(out), "/icon0.png");
    if (path_exists(out)) return true;
  }
  pthread_mutex_lock(&g_lock);
  const cJSON *g;
  bool ok = false;
  cJSON_ArrayForEach(g, g_games)
    if (!strcmp(jstr(g, "id"), tid) && !strcmp(jstr(g, "format"), "folder")) {
      snprintf(out, n, "%s%s/sce_sys/icon0.png", g_root, jstr(g, "path"));
      ok = path_exists(out);
    }
  pthread_mutex_unlock(&g_lock);
  return ok;
}

static const char *region(const char *content_id) {
  switch (*content_id) {
    case 'U': return "US";
    case 'E': return "EU";
    case 'J': return "JP";
    case 'H': return "Asia";
    case 'K': return "KR";
    default: return "";
  }
}

static const char *place(const char *path) {
  return !strncmp(path, "/mnt/usb", 8) || !strncmp(path, "/mnt/ext0", 9) ? "usb" : !strncmp(path, "/mnt/ext1", 9) ? "m2" : "internal";
}

/* Only ids and extensions are looked at: image contents are the mounting service's business. */
static const char *image_format(const char *name) {
  static const char *const x[] = {"ffpfsc", "ffpfs", "ffpkg", "exfat", "pkg", "lz4", "zst", "zstd"};
  const char *dot = strrchr(name, '.');
  for (size_t i = 0; dot && i < sizeof x / sizeof *x; i++)
    if (!strcasecmp(dot + 1, x[i])) return x[i];
  return NULL;
}

static void add(const char *tid, const char *path, const char *format, bool installed, const char *param_dir) {
  cJSON *g;
  cJSON_ArrayForEach(g, g_games)
    if (!strcmp(jstr(g, "id"), tid)) return; /* installed entries are added first and win */
  char name[200] = "", ver[32] = "", cid[64] = "", cat[16] = "";
  if (param_dir) {
    param_read(param_dir, "titleName", name, sizeof name);
    param_read(param_dir, "contentVersion", ver, sizeof ver);
    param_read(param_dir, "contentId", cid, sizeof cid);
    param_read(param_dir, "category", cat, sizeof cat);
  } else if (installed) {
    meta(tid, "titleName", name, sizeof name);
    meta(tid, "contentVersion", ver, sizeof ver);
    meta(tid, "contentId", cid, sizeof cid);
    meta(tid, "category", cat, sizeof cat);
  }
  if (*cat && *cat != '0' && *cat != 'g') return; /* web tiles, media apps */
  if (!*name) db_name(tid, name, sizeof name);
  g = cJSON_CreateObject();
  cJSON_AddStringToObject(g, "id", tid);
  cJSON_AddStringToObject(g, "name", *name ? name : tid);
  cJSON_AddStringToObject(g, "version", ver);
  cJSON_AddStringToObject(g, "platform", !strncmp(tid, "PPSA", 4) ? "PS5" : !strncmp(tid, "CUSA", 4) ? "PS4" : "other");
  cJSON_AddStringToObject(g, "region", region(cid));
  cJSON_AddStringToObject(g, "contentId", cid);
  cJSON_AddStringToObject(g, "location", place(path));
  cJSON_AddStringToObject(g, "path", path);
  cJSON_AddStringToObject(g, "format", format);
  cJSON_AddBoolToObject(g, "installed", installed);
  cJSON_AddItemToArray(g_games, g);
}

static void read_link(const char *dir, const char *name, char *out, size_t n) {
  char p[400], *b = NULL;
  *out = 0;
  snprintf(p, sizeof p, "%s/%s", dir, name);
  if (read_file(p, 8192, &b, NULL) == 0) snprintf(out, n, "%.*s", (int)strcspn(b, "\r\n"), b);
  free(b);
}

/* leftovers: titles without a package or mount record. Done after all storages, so the real location wins. */
static void scan_installed(const char *root, bool leftovers) {
  char dir[300], p[600], src[400];
  snprintf(dir, sizeof dir, "%s%s", g_root, root);
  DIR *d = opendir(dir);
  struct dirent *e;
  while (d && (e = readdir(d))) {
    if (strlen(e->d_name) != 9 || !title_id_at(e->d_name) || !strcmp(e->d_name, TILE_ID)) continue;
    snprintf(p, sizeof p, "%s/%s", dir, e->d_name);
    /* ShadowMount leaves the source of a mounted game in these files; a package install has neither. */
    read_link(p, "mount_img.lnk", src, sizeof src);
    if (!*src) read_link(p, "mount.lnk", src, sizeof src);
    if (*src) {
      const char *f = image_format(src);
      add(e->d_name, src, f ? f : "folder", true, NULL);
      continue;
    }
    snprintf(src, sizeof src, "%s/%s", root, e->d_name);
    snprintf(p + strlen(p), sizeof p - strlen(p), "/app.pkg");
    if (path_exists(p)) add(e->d_name, src, "pkg", true, NULL);
    else if (leftovers) {
      snprintf(p, sizeof p, "%s/%s/sce_sys", dir, e->d_name);
      if (path_exists(p)) add(e->d_name, src, "folder", true, NULL);
    }
  }
  if (d) closedir(d);
}

static void scan_loose(const char *root) {
  char dir[300], p[600], tid[10];
  snprintf(dir, sizeof dir, "%s%s", g_root, root);
  DIR *d = opendir(dir);
  struct dirent *e;
  int seen = 0;
  while (d && (e = readdir(d)) && seen++ < 2000) {
    if (e->d_name[0] == '.') continue;
    const char *f = image_format(e->d_name);
    snprintf(p, sizeof p, "%s/%s", root, e->d_name);
    if (f) {
      if (find_title_id(e->d_name, tid)) add(tid, p, f, false, NULL);
      continue;
    }
    char sys[700], cid[64];
    snprintf(sys, sizeof sys, "%s%s/sce_sys", g_root, p);
    if (!path_exists(sys)) continue;
    if (find_title_id(e->d_name, tid) || (param_read(sys, "contentId", cid, sizeof cid) && find_title_id(cid, tid)))
      add(tid, p, "folder", false, sys);
  }
  if (d) closedir(d);
}

static void rescan(void) {
  static const char *const inst[] = {"/user/app", "/mnt/ext0/user/app", "/mnt/ext1/user/app"};
  static const char *const base[] = {"/mnt/ext0", "/mnt/ext1", "/mnt/usb0", "/mnt/usb1", "/mnt/usb2", "/mnt/usb3",
                                     "/mnt/usb4", "/mnt/usb5", "/mnt/usb6", "/mnt/usb7"};
  static const char *const sub[] = {"", "/homebrew", "/etaHEN/games", "/games", "/images"};
  cJSON_Delete(g_games);
  g_games = cJSON_CreateArray();
  for (size_t i = 0; i < 2 * (sizeof inst / sizeof *inst); i++) scan_installed(inst[i % 3], i >= 3);
  scan_loose("/data/homebrew");
  scan_loose("/data/etaHEN/games");
  for (size_t i = 0; i < sizeof base / sizeof *base; i++)
    for (size_t k = 0; k < sizeof sub / sizeof *sub; k++) {
      char p[64];
      snprintf(p, sizeof p, "%s%s", base[i], sub[k]);
      scan_loose(p);
    }
  g_at = now_ms();
}

cJSON *games_list(bool refresh) {
  pthread_mutex_lock(&g_lock);
  if (!g_games || refresh || now_ms() - g_at > 60000) rescan();
  cJSON *a = cJSON_Duplicate(g_games, 1), *g;
  pthread_mutex_unlock(&g_lock);
  cJSON_ArrayForEach(g, a) {
    int exact, n = db_count(jstr(g, "id"), jstr(g, "version"), &exact);
    cJSON_AddNumberToObject(g, "files", n);
    cJSON_AddNumberToObject(g, "exact", exact);
  }
  return a;
}

cJSON *game_info(const char *tid) {
  cJSON *g, *r = NULL;
  pthread_mutex_lock(&g_lock);
  if (!g_games) rescan();
  cJSON_ArrayForEach(g, g_games)
    if (!strcmp(jstr(g, "id"), tid)) r = cJSON_Duplicate(g, 1);
  pthread_mutex_unlock(&g_lock);
  return r;
}
