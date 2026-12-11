/* PS5 Cheat Hub - downloads definitions from GitHub repositories. Every file is checked against the id git gave it.
 * SPDX-License-Identifier: GPL-3.0-or-later */
#include "common.h"
#include <ctype.h>
#include <unistd.h>
#include "../third_party/miniz.h"

#define ZIP_FROM 80 /* changed files from which one archive is cheaper than single downloads */

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static bool g_running;
static volatile bool g_cancel;
static cJSON *g_job; /* what the interface shows */
static pthread_mutex_t g_src_lock = PTHREAD_MUTEX_INITIALIZER;

static const char DEFAULT_SOURCES[] =
    "[{\"id\":\"hen-collection\",\"name\":\"HEN Cheats Collection\",\"repo\":\"TeeKay87/HEN-Cheats-Collection\",\"branch\":\"master\",\"path\":\"cheats/\",\"enabled\":true},"
    "{\"id\":\"kylin\",\"name\":\"Kylin Core Cheats\",\"repo\":\"kylin-core/kylin-core-cheats\",\"branch\":\"main\",\"path\":\"titles/\",\"enabled\":true},"
    "{\"id\":\"dabing\",\"name\":\"DaBing PS5 Cheats\",\"repo\":\"DaBingOG/PS5-Cheats\",\"branch\":\"main\",\"path\":\"cheats/\",\"enabled\":true},"
    "{\"id\":\"shambhala\",\"name\":\"Shambhala PS5 Cheats\",\"repo\":\"Shambhala222/PS5_Cheats\",\"branch\":\"main\",\"path\":\"\",\"enabled\":true},"
    "{\"id\":\"goldhen\",\"name\":\"GoldHEN Cheat Repository (PS4)\",\"repo\":\"GoldHEN/GoldHEN_Cheat_Repository\",\"branch\":\"main\",\"path\":\"\",\"enabled\":true}]";

/* ---------------------------------------------------------------- sources */
static void data_path(char *p, size_t n, const char *name) { snprintf(p, n, "%s/%s", g_data, name); }

cJSON *sources_get(void) {
  char p[300];
  data_path(p, sizeof p, "sources.json");
  pthread_mutex_lock(&g_src_lock);
  cJSON *j = read_json(p);
  if (!cJSON_IsArray(j)) {
    cJSON_Delete(j);
    j = cJSON_Parse(DEFAULT_SOURCES);
    write_json(p, j);
  }
  pthread_mutex_unlock(&g_src_lock);
  return j;
}

static bool plain(const char *s, const char *extra, size_t max) {
  size_t n = strlen(s);
  for (; *s; s++)
    if (!isalnum((unsigned char)*s) && !strchr(extra, *s)) return false;
  return n <= max;
}

static bool source_ok(const cJSON *s) {
  const char *id = jstr(s, "id"), *repo = jstr(s, "repo"), *br = jstr(s, "branch"), *path = jstr(s, "path");
  const char *slash = strchr(repo, '/');
  return name_ok(id) && plain(id, "-_", 31) && strcmp(id, "import") && slash && slash != repo && slash[1] && !strchr(slash + 1, '/') &&
         plain(repo, "-_./", 120) && !strstr(repo, "..") && *br && plain(br, "-_./", 80) && plain(path, "-_./ ", 120) && !strstr(path, "..");
}

int sources_set(cJSON *list, const char **err) {
  const cJSON *s, *o;
  char p[300];
  int rc = -1;
  *err = "bad_source";
  if (!cJSON_IsArray(list) || cJSON_GetArraySize(list) > 40) goto out;
  cJSON_ArrayForEach(s, list) {
    if (!source_ok(s)) goto out;
    cJSON_ArrayForEach(o, list)
      if (o != s && !strcmp(jstr(o, "id"), jstr(s, "id"))) goto out;
  }
  data_path(p, sizeof p, "sources.json");
  pthread_mutex_lock(&g_src_lock);
  rc = write_json(p, list);
  pthread_mutex_unlock(&g_src_lock);
  *err = "write_failed";
out:
  cJSON_Delete(list);
  return rc;
}

/* ---------------------------------------------------------------- job status */
static void job_set(const char *k, cJSON *v) {
  pthread_mutex_lock(&g_lock);
  jset(g_job, k, v);
  pthread_mutex_unlock(&g_lock);
}
static void job_num(const char *k, double v) { job_set(k, cJSON_CreateNumber(v)); }

static void job_item(const char *list, const char *a, const char *b, int cap) {
  cJSON *o = cJSON_CreateObject();
  cJSON_AddStringToObject(o, "name", a);
  cJSON_AddStringToObject(o, "info", b);
  pthread_mutex_lock(&g_lock);
  cJSON *l = cJSON_GetObjectItemCaseSensitive(g_job, list), *n = cJSON_GetObjectItemCaseSensitive(g_job, "count");
  if (!l) l = cJSON_AddArrayToObject(g_job, list);
  if (!n) n = cJSON_AddObjectToObject(g_job, "count");
  cJSON *c = cJSON_GetObjectItemCaseSensitive(n, list);
  if (!c) c = cJSON_AddNumberToObject(n, list, 0);
  cJSON_SetNumberValue(c, c->valuedouble + 1);
  if (cJSON_GetArraySize(l) < cap) cJSON_AddItemToArray(l, o);
  else cJSON_Delete(o);
  pthread_mutex_unlock(&g_lock);
}

cJSON *update_status(void) {
  pthread_mutex_lock(&g_lock);
  cJSON *j = g_job ? cJSON_Duplicate(g_job, 1) : cJSON_CreateObject();
  cJSON_AddBoolToObject(j, "running", g_running);
  pthread_mutex_unlock(&g_lock);
  return j;
}

void update_cancel(void) { g_cancel = true; }

static bool unverified_ok(void) {
  pthread_mutex_lock(&g_user_lock);
  bool b = jbool(cJSON_GetObjectItem(g_user, "settings"), "compatDownloads");
  pthread_mutex_unlock(&g_user_lock);
  return b;
}

static void progress(size_t got, size_t total) {
  job_num("bytes", (double)got);
  job_num("bytesTotal", (double)total);
}

/* Returns NULL or a reason code. */
static const char *fetch(const char *url, const char *path, size_t max, bool show) {
  int st = 0;
  for (int i = 0; i < 2; i++) {
    if (g_cancel) return "cancelled";
    int rc = plat_fetch(url, path, max, unverified_ok(), show ? progress : NULL, &st);
    if (rc == 0 && st == 200) return NULL;
    unlink(path);
    if (st == 403 || st == 429) return "rate_limited";
    if (st == 404) return "not_found";
    if (st >= 400 && st < 500) break;
    if (!i) sleep(1);
  }
  ch_log("warn", "download failed (HTTP %d): %s", st, url);
  return st > 0 ? "server_error" : unverified_ok() ? "no_connection_compat" : "no_connection";
}

/* ---------------------------------------------------------------- one source */
typedef struct { const char *path, *name, *sha; bool done; } Want;

static void url_path(const char *s, char *out, size_t n) {
  size_t w = 0;
  for (; *s && w + 4 < n; s++) {
    if (isalnum((unsigned char)*s) || strchr("-_.~/", *s)) out[w++] = *s;
    else w += (size_t)snprintf(out + w, n - w, "%%%02X", (unsigned char)*s);
  }
  out[w] = 0;
}

/* Stores one downloaded file if it is what the repository listing promised and it parses. */
static void accept(const char *src, Want *w, const char *data, size_t len, cJSON *man) {
  char sha[41], tid[10], title[120];
  bool is_new = false;
  const char *err = "checksum_mismatch";
  git_blob_sha(data, len, sha);
  w->done = true;
  int rc = strcmp(sha, w->sha) ? -1 : db_put(src, w->name, data, len, &is_new, tid, &err);
  if (rc < 0) job_item("rejected", w->name, err, 100);
  if (rc < 0 && (!strcmp(err, "write_failed") || !strcmp(err, "checksum_mismatch"))) return;
  jset(man, w->path, cJSON_CreateString(w->sha)); /* also for files that do not parse: no point in fetching them again */
  if (rc) return;
  db_name(tid, title, sizeof title);
  job_item(is_new ? "added" : "updated", w->name, *title ? title : tid, 200);
}

static const char *get_zip(const cJSON *s, Want *w, int n, cJSON *man, const char *tmp) {
  char url[400];
  snprintf(url, sizeof url, "https://codeload.github.com/%s/zip/refs/heads/%s", jstr(s, "repo"), jstr(s, "branch"));
  const char *why = fetch(url, tmp, 400u << 20, true);
  if (why) return why;
  mz_zip_archive z;
  memset(&z, 0, sizeof z);
  if (!mz_zip_reader_init_file(&z, tmp, 0)) return "bad_zip";
  /* Entries sit below one top folder, "<repo>-<branch>/". */
  char top[300] = "", name[700];
  mz_zip_reader_get_filename(&z, 0, top, sizeof top);
  if (strchr(top, '/')) strchr(top, '/')[1] = 0;
  for (int i = 0; i < n && !g_cancel; i++) {
    size_t len = 0;
    mz_zip_archive_file_stat st;
    snprintf(name, sizeof name, "%s%s", top, w[i].path);
    int k = mz_zip_reader_locate_file(&z, name, NULL, MZ_ZIP_FLAG_CASE_SENSITIVE);
    if (k < 0 || !mz_zip_reader_file_stat(&z, (mz_uint)k, &st) || st.m_uncomp_size > (8u << 20)) continue;
    char *b = mz_zip_reader_extract_to_heap(&z, (mz_uint)k, &len, 0);
    if (b) accept(jstr(s, "id"), &w[i], b, len, man);
    mz_free(b);
    if (i % 20 == 0) job_num("done", i);
  }
  mz_zip_reader_end(&z);
  unlink(tmp);
  return NULL;
}

static const char *run_source(const cJSON *s, const char *mode, const cJSON *titles) {
  const char *id = jstr(s, "id"), *pre = jstr(s, "path");
  char url[600], tmp[300], mp[300];
  snprintf(tmp, sizeof tmp, "%s/download.tmp", g_data);
  snprintf(url, sizeof url, "https://api.github.com/repos/%s/git/trees/%s?recursive=1", jstr(s, "repo"), jstr(s, "branch"));
  if (!source_ok(s)) return "bad_source";
  const char *why = fetch(url, tmp, 40u << 20, false);
  if (why) return why;
  cJSON *tree = read_json(tmp), *man, *f;
  unlink(tmp);
  const cJSON *list = cJSON_GetObjectItemCaseSensitive(tree, "tree");
  if (!cJSON_IsArray(list)) {
    cJSON_Delete(tree);
    return "bad_listing";
  }
  if (jbool(tree, "truncated")) ch_log("warn", "%s: GitHub shortened the file list", id);
  snprintf(mp, sizeof mp, "%s/db/%s", g_data, id);
  mkdir_p(mp);
  snprintf(mp, sizeof mp, "%s/db/%s/manifest.json", g_data, id);
  man = read_json(mp);
  Want *w = xcalloc((size_t)cJSON_GetArraySize(list), sizeof *w);
  int n = 0;
  char last_json[200] = "";
  cJSON_ArrayForEach(f, list) {
    const char *path = jstr(f, "path"), *sha = jstr(f, "sha"), *name = strrchr(path, '/');
    char tid[10];
    name = name ? name + 1 : path;
    if (strcmp(jstr(f, "type"), "blob") || strncmp(path, pre, strlen(pre)) || !cheat_ext(name) || !find_title_id(name, tid) || strlen(sha) != 40) continue;
    /* The same trainer saved as .json, .mc4 and .shn side by side: one copy is enough. */
    size_t stem = strlen(path) - strlen(strrchr(path, '.'));
    if (!strcmp(cheat_ext(name), "json")) snprintf(last_json, sizeof last_json, "%.*s", (int)stem, path);
    else if (strlen(last_json) == stem && !strncmp(last_json, path, stem)) continue;
    if (strcmp(mode, "all") && !cJSON_GetObjectItemCaseSensitive(titles, tid)) continue;
    if (!strcmp(jstr(man, path), sha)) continue;
    w[n++] = (Want){path, name, sha, false};
  }
  job_num("total", n);
  job_num("done", 0);
  ch_log("info", "%s: %d changed files", id, n);
  if (n >= ZIP_FROM) why = get_zip(s, w, n, man, tmp);
  if (why) ch_log("warn", "%s: archive not usable (%s), fetching single files", id, why);
  why = NULL;
  int fails = 0;
  for (int i = 0; i < n && !g_cancel && fails < 3; i++) {
    if (w[i].done) continue;
    char enc[600], *b = NULL;
    size_t len;
    url_path(w[i].path, enc, sizeof enc);
    snprintf(url, sizeof url, "https://raw.githubusercontent.com/%s/%s/%s", jstr(s, "repo"), jstr(s, "branch"), enc);
    const char *e = fetch(url, tmp, 8u << 20, false);
    if (!e && read_file(tmp, 8u << 20, &b, &len)) e = "read_failed";
    if (e) {
      job_item("rejected", w[i].name, e, 100);
      why = e;
      fails = strcmp(e, "not_found") ? fails + 1 : fails;
    } else {
      accept(id, &w[i], b, len, man);
      fails = 0;
    }
    free(b);
    unlink(tmp);
    job_num("done", i + 1);
  }
  job_num("done", n);
  write_json(mp, man);
  db_names_save();
  free(w);
  cJSON_Delete(man);
  cJSON_Delete(tree);
  return g_cancel ? "cancelled" : why;
}

static void *job(void *arg) {
  cJSON *a = arg, *list = sources_get(), *s, *titles = cJSON_CreateObject(), *g;
  const char *mode = jstr(a, "mode");
  if (!strcmp(mode, "title")) cJSON_AddBoolToObject(titles, jstr(a, "tid"), true);
  if (!strcmp(mode, "installed")) {
    cJSON *games = games_list(true);
    cJSON_ArrayForEach(g, games) jset(titles, jstr(g, "id"), cJSON_CreateTrue());
    cJSON_Delete(games);
  }
  int ok = 0, tried = 0;
  cJSON_ArrayForEach(s, list) {
    if (!jbool(s, "enabled")) continue;
    if (g_cancel) break;
    tried++;
    job_set("source", cJSON_CreateString(jstr(s, "name")));
    job_num("total", 0);
    job_num("bytes", 0);
    const char *why = run_source(s, mode, titles);
    job_item("sources", jstr(s, "name"), why ? why : "ok", 40);
    ok += !why;
  }
  if (ok) { /* shown as "last successful update" */
    pthread_mutex_lock(&g_user_lock);
    cJSON *u = jchild(g_user, "updated");
    jset(u, mode, cJSON_CreateNumber((double)time(NULL)));
    jset(u, "any", cJSON_CreateNumber((double)time(NULL)));
    user_save();
    pthread_mutex_unlock(&g_user_lock);
  }
  job_set("result", cJSON_CreateString(g_cancel ? "cancelled" : !tried ? "no_sources" : !ok ? "failed" : ok < tried ? "partial" : "ok"));
  cJSON_Delete(list);
  cJSON_Delete(titles);
  cJSON_Delete(a);
  pthread_mutex_lock(&g_lock);
  g_running = false;
  pthread_mutex_unlock(&g_lock);
  return NULL;
}

int update_start(const char *mode, const char *tid, const char **err) {
  *err = "bad_request";
  bool one = !strcmp(mode, "title");
  if (!(one || !strcmp(mode, "all") || !strcmp(mode, "installed")) || (one && (strlen(tid) != 9 || !title_id_at(tid)))) return -1;
  pthread_mutex_lock(&g_lock);
  if (g_running) {
    pthread_mutex_unlock(&g_lock);
    *err = "already_running";
    return -1;
  }
  cJSON_Delete(g_job);
  g_job = cJSON_CreateObject();
  cJSON_AddStringToObject(g_job, "mode", mode);
  cJSON_AddStringToObject(g_job, "title", tid);
  g_running = true;
  g_cancel = false;
  cJSON *a = cJSON_CreateObject();
  cJSON_AddStringToObject(a, "mode", mode);
  cJSON_AddStringToObject(a, "tid", tid);
  pthread_t t;
  int rc = ch_thread(&t, job, a);
  if (rc) {
    g_running = false;
    cJSON_Delete(a);
    *err = "no_thread";
  } else pthread_detach(t);
  pthread_mutex_unlock(&g_lock);
  return rc ? -1 : 0;
}

/* ---------------------------------------------------------------- application version */
/* Only reports. Installing a new ELF stays a manual step, see docs/INSTALL.md. */
cJSON *app_update_check(void) {
  char repo[130], url[300], tmp[300];
  cJSON *o = cJSON_CreateObject();
  cJSON_AddStringToObject(o, "current", CH_VERSION);
  pthread_mutex_lock(&g_user_lock);
  snprintf(repo, sizeof repo, "%s", jstr(cJSON_GetObjectItem(g_user, "settings"), "appRepo"));
  pthread_mutex_unlock(&g_user_lock);
  const char *why = !*repo || !strchr(repo, '/') || !plain(repo, "-_./", 120) || strstr(repo, "..") ? "no_channel" : NULL;
  if (!why) {
    snprintf(url, sizeof url, "https://api.github.com/repos/%s/releases/latest", repo);
    snprintf(tmp, sizeof tmp, "%s/release.tmp", g_data);
    g_cancel = g_running ? g_cancel : false;
    why = fetch(url, tmp, 4u << 20, false);
  }
  if (!why) {
    cJSON *j = read_json(tmp);
    unlink(tmp);
    cJSON_AddStringToObject(o, "available", jstr(j, "tag_name"));
    cJSON_AddStringToObject(o, "notes", jstr(j, "body"));
    cJSON_AddStringToObject(o, "url", jstr(j, "html_url"));
    cJSON_AddBoolToObject(o, "newer", ver_cmp(jstr(j, "tag_name"), CH_VERSION) > 0);
    cJSON_Delete(j);
  }
  cJSON_AddStringToObject(o, "reason", why ? why : "");
  return o;
}
