/* PS5 Cheat Hub - definition store: db/<source>/<TITLEID>/<file>, indexed in memory. SPDX-License-Identifier: GPL-3.0-or-later */
#include "common.h"
#include <ctype.h>
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>
#include "../third_party/miniz.h"

typedef struct { char tid[10], source[32], file[128], ver[24]; } Row;
static Row     *g_rows;
static int      g_n, g_cap;
static unsigned g_gen;
static cJSON   *g_names; /* title id -> game name */
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;

#define MAX_FILE (8u << 20)

bool name_ok(const char *s) {
  size_t n = strlen(s);
  if (!n || n > 100 || s[0] == '.') return false;
  for (; *s; s++)
    if (!isalnum((unsigned char)*s) && !strchr("._- +()[]", *s)) return false;
  return true;
}

static void row_add(const char *source, const char *tid, const char *file) {
  if (g_n == g_cap && !(g_rows = realloc(g_rows, (size_t)(g_cap = g_cap ? g_cap * 2 : 1024) * sizeof(Row)))) abort();
  Row *r = &g_rows[g_n++];
  memset(r, 0, sizeof *r);
  snprintf(r->tid, sizeof r->tid, "%s", tid);
  snprintf(r->source, sizeof r->source, "%s", source);
  snprintf(r->file, sizeof r->file, "%s", file);
  ver_from_name(file, r->ver);
}

static void each_dir(const char *path, void (*cb)(const char *path, const char *name, void *ud), void *ud) {
  DIR *d = opendir(path);
  struct dirent *e;
  while (d && (e = readdir(d)))
    if (e->d_name[0] != '.') cb(path, e->d_name, ud);
  if (d) closedir(d);
}

static void scan_file(const char *path, const char *name, void *ud) {
  (void)ud;
  const char *tid = strrchr(path, '/') + 1, *s = tid - 1;
  while (s > path && s[-1] != '/') s--;
  char source[32];
  snprintf(source, sizeof source, "%.*s", (int)(tid - 1 - s), s);
  if (cheat_ext(name) && strlen(name) < sizeof ((Row *)0)->file) row_add(source, tid, name);
}

static void scan_title(const char *path, const char *name, void *ud) {
  char p[512];
  if (strlen(name) != 9 || !title_id_at(name)) return;
  snprintf(p, sizeof p, "%s/%s", path, name);
  each_dir(p, scan_file, ud);
}

static void scan_source(const char *path, const char *name, void *ud) {
  char p[512];
  if (!name_ok(name) || strlen(name) > 31) return;
  snprintf(p, sizeof p, "%s/%s", path, name);
  each_dir(p, scan_title, ud);
}

void db_init(void) {
  char p[512];
  pthread_mutex_lock(&g_lock);
  g_n = 0;
  snprintf(p, sizeof p, "%s/db", g_data);
  mkdir_p(p);
  each_dir(p, scan_source, NULL);
  if (!g_names) {
    snprintf(p, sizeof p, "%s/names.json", g_data);
    g_names = read_json(p);
  }
  g_gen++;
  int n = g_n;
  pthread_mutex_unlock(&g_lock);
  ch_log("info", "database: %d definition files", n);
}

unsigned db_gen(void) {
  pthread_mutex_lock(&g_lock);
  unsigned g = g_gen;
  pthread_mutex_unlock(&g_lock);
  return g;
}

void db_names_save(void) {
  char p[512];
  snprintf(p, sizeof p, "%s/names.json", g_data);
  pthread_mutex_lock(&g_lock);
  write_json(p, g_names);
  pthread_mutex_unlock(&g_lock);
}

/* True when the user relies on a cheat (verified or favorite) that the replacement no longer contains. */
static bool loses_used_cheat(const char *tid, const Trainer *old, const Trainer *new) {
  bool lost = false;
  pthread_mutex_lock(&g_user_lock);
  cJSON *u = user_title(tid);
  const cJSON *ver = cJSON_GetObjectItem(u, "verified"), *fav = cJSON_GetObjectItem(u, "fav");
  for (int i = 0; i < old->n && !lost; i++) {
    const char *id = old->mods[i].id;
    if (!cJSON_HasObjectItem(ver, id) && !cJSON_HasObjectItem(fav, id)) continue;
    lost = true;
    for (int k = 0; k < new->n; k++)
      if (!strcmp(id, new->mods[k].id)) lost = false;
  }
  pthread_mutex_unlock(&g_user_lock);
  return lost;
}

int db_put(const char *source, const char *name, const char *data, size_t len, bool *is_new, char tid_out[10], const char **err) {
  Trainer t, old;
  char file[128], dir[400], path[560], tid[10], ver[24], *prev = NULL;
  size_t plen;
  const char *e2, *ext = cheat_ext(name);
  *err = "unsafe_name";
  if (!name_ok(source) || strlen(source) > 31 || !name_ok(name)) return -1;
  if (trainer_parse(data, len, ext, &t, err)) return -1;
  if (!find_title_id(name, tid)) snprintf(tid, sizeof tid, "%s", t.tid);
  if (!title_id_at(tid) || !strcmp(tid, "PPSA00000")) { /* the all-zero id is a template file */
    *err = "no_title_id";
    trainer_free(&t);
    return -1;
  }
  bool has_tid = strstr(name, tid) != NULL, has_ver = ver_from_name(name, ver), tv = name_ok(t.ver) && strlen(t.ver) < 20;
  snprintf(file, sizeof file, "%s%s%s%s%s", has_tid && has_ver ? "" : tid, has_tid && has_ver ? "" : "_",
           has_ver || !tv ? "" : t.ver, has_ver || !tv ? "" : "_", name);
  snprintf(dir, sizeof dir, "%s/db/%s/%s", g_data, source, tid);
  snprintf(path, sizeof path, "%s/%s", dir, file);
  mkdir_p(dir);
  bool had = read_file(path, MAX_FILE, &prev, &plen) == 0;
  bool keep = false;
  if (had && plen == len && !memcmp(prev, data, len)) {
    free(prev);
    trainer_free(&t);
    *is_new = false;
    if (tid_out) memcpy(tid_out, tid, 10);
    return 1; /* unchanged */
  }
  if (had && trainer_parse(prev, plen, ext, &old, &e2) == 0) {
    keep = loses_used_cheat(tid, &old, &t);
    trainer_free(&old);
  }
  int rc = 0;
  char kept[128];
  if (keep) {
    char kp[560];
    snprintf(kept, sizeof kept, "%s_%.*s_kept.%s", tid, 80, strstr(file, tid) + 10, ext);
    snprintf(kp, sizeof kp, "%s/%s", dir, kept);
    keep = write_file_atomic(kp, prev, plen) == 0;
  }
  if (write_file_atomic(path, data, len)) {
    *err = "write_failed";
    rc = -1;
  } else {
    pthread_mutex_lock(&g_lock);
    if (!had) row_add(source, tid, file);
    if (keep) {
      bool have = false;
      for (int i = 0; i < g_n; i++) have |= !strcmp(g_rows[i].file, kept) && !strcmp(g_rows[i].source, source);
      if (!have) row_add(source, tid, kept);
    }
    if (t.game && *t.game && !*jstr(g_names, tid)) jset(g_names, tid, cJSON_CreateString(t.game));
    g_gen++;
    pthread_mutex_unlock(&g_lock);
    *is_new = !had;
    if (tid_out) memcpy(tid_out, tid, 10);
  }
  free(prev);
  trainer_free(&t);
  return rc;
}

static int row_cmp(const void *a, const void *b) {
  const Row *x = a, *y = b;
  int c = strcmp(x->source, y->source);
  return c ? c : strcmp(x->file, y->file);
}

int db_load(const char *tid, DbTrainer **out) {
  Row *r = NULL;
  int n = 0, k = 0;
  pthread_mutex_lock(&g_lock);
  for (int i = 0; i < g_n; i++)
    if (!strcmp(g_rows[i].tid, tid)) {
      if (!(n & 31) && !(r = realloc(r, (size_t)(n + 32) * sizeof *r))) abort();
      r[n++] = g_rows[i];
    }
  pthread_mutex_unlock(&g_lock);
  if (n) qsort(r, (size_t)n, sizeof *r, row_cmp); /* stable order, so names do not change between reads */
  *out = xcalloc((size_t)n + 1, sizeof **out);
  for (int i = 0; i < n; i++) {
    DbTrainer *d = &(*out)[k];
    char path[560], *txt;
    size_t len;
    const char *err = "read_failed";
    snprintf(path, sizeof path, "%s/db/%s/%s/%s", g_data, r[i].source, tid, r[i].file);
    if (read_file(path, MAX_FILE, &txt, &len) || trainer_parse(txt, len, cheat_ext(r[i].file), &d->t, &err)) {
      ch_log("warn", "%s: %s", r[i].file, err);
      free(txt);
      continue;
    }
    free(txt);
    snprintf(d->source, sizeof d->source, "%s", r[i].source);
    snprintf(d->file, sizeof d->file, "%s", r[i].file);
    snprintf(d->ver, sizeof d->ver, "%s", *r[i].ver ? r[i].ver : d->t.ver);
    k++;
  }
  free(r);
  return k;
}

void db_free(DbTrainer *t, int n) {
  for (int i = 0; i < n; i++) trainer_free(&t[i].t);
  free(t);
}

int db_count(const char *tid, const char *ver, int *exact) {
  int n = 0;
  *exact = 0;
  pthread_mutex_lock(&g_lock);
  for (int i = 0; i < g_n; i++)
    if (!strcmp(g_rows[i].tid, tid)) {
      n++;
      if (*ver && *g_rows[i].ver && !ver_cmp(ver, g_rows[i].ver)) ++*exact;
    }
  pthread_mutex_unlock(&g_lock);
  return n;
}

void db_name(const char *tid, char *out, size_t n) {
  pthread_mutex_lock(&g_lock);
  snprintf(out, n, "%s", jstr(g_names, tid));
  pthread_mutex_unlock(&g_lock);
}

cJSON *db_titles(void) {
  cJSON *by = cJSON_CreateObject(), *a = cJSON_CreateArray(), *it;
  pthread_mutex_lock(&g_lock);
  /* Rows of one title are adjacent within a source, so this stays close to linear. */
  char last[10] = "";
  cJSON *o = NULL;
  for (int i = 0; i < g_n; i++) {
    if (strcmp(last, g_rows[i].tid)) {
      memcpy(last, g_rows[i].tid, 10);
      if (!(o = cJSON_GetObjectItemCaseSensitive(by, last))) {
        o = cJSON_AddObjectToObject(by, last);
        cJSON_AddStringToObject(o, "id", last);
        cJSON_AddStringToObject(o, "name", jstr(g_names, last));
        cJSON_AddNumberToObject(o, "files", 0);
      }
    }
    cJSON *f = cJSON_GetObjectItemCaseSensitive(o, "files");
    cJSON_SetNumberValue(f, f->valuedouble + 1);
  }
  pthread_mutex_unlock(&g_lock);
  while ((it = cJSON_DetachItemFromArray(by, 0))) {
    free(it->string);
    it->string = NULL;
    cJSON_AddItemToArray(a, it);
  }
  cJSON_Delete(by);
  return a;
}

cJSON *db_summary(void) {
  cJSON *o = cJSON_CreateObject(), *s = cJSON_AddObjectToObject(o, "sources");
  pthread_mutex_lock(&g_lock);
  cJSON_AddNumberToObject(o, "files", g_n);
  for (int i = 0; i < g_n; i++) {
    cJSON *c = cJSON_GetObjectItemCaseSensitive(s, g_rows[i].source);
    if (!c) c = cJSON_AddNumberToObject(s, g_rows[i].source, 0);
    cJSON_SetNumberValue(c, c->valuedouble + 1);
  }
  pthread_mutex_unlock(&g_lock);
  return o;
}

/* Deletes only files this app stored for that source. */
int db_remove_source(const char *source) {
  char p[560];
  if (!name_ok(source)) return -1;
  pthread_mutex_lock(&g_lock);
  for (int i = 0; i < g_n; i++)
    if (!strcmp(g_rows[i].source, source)) {
      snprintf(p, sizeof p, "%s/db/%s/%s/%s", g_data, source, g_rows[i].tid, g_rows[i].file);
      unlink(p);
      *strrchr(p, '/') = 0;
      rmdir(p);
    }
  snprintf(p, sizeof p, "%s/db/%s/manifest.json", g_data, source);
  unlink(p);
  *strrchr(p, '/') = 0;
  rmdir(p);
  pthread_mutex_unlock(&g_lock);
  db_init();
  return 0;
}

/* ---------------------------------------------------------------- manual import */
static void tally(cJSON *result, const char *name, int rc, bool is_new, const char *err) {
  const char *key = rc == 1 ? "unchanged" : is_new ? "added" : "updated";
  if (rc >= 0) {
    cJSON *c = cJSON_GetObjectItemCaseSensitive(result, key);
    if (!c) c = cJSON_AddNumberToObject(result, key, 0);
    cJSON_SetNumberValue(c, c->valuedouble + 1);
    return;
  }
  cJSON *a = cJSON_GetObjectItemCaseSensitive(result, "rejected");
  if (!a) a = cJSON_AddArrayToObject(result, "rejected");
  if (cJSON_GetArraySize(a) >= 100) return;
  cJSON *o = cJSON_CreateObject();
  cJSON_AddStringToObject(o, "file", name);
  cJSON_AddStringToObject(o, "reason", err);
  cJSON_AddItemToArray(a, o);
}

int db_import(const char *path, const char *name, cJSON *result, const char **err) {
  bool is_new = false;
  int good = 0, rc;
  size_t nl = strlen(name);
  *err = "unsupported_format";
  if (nl > 4 && !strcasecmp(name + nl - 4, ".zip")) {
    mz_zip_archive z;
    memset(&z, 0, sizeof z);
    if (!mz_zip_reader_init_file(&z, path, 0)) {
      *err = "bad_zip";
      return -1;
    }
    mz_uint n = mz_zip_reader_get_num_files(&z);
    for (mz_uint i = 0; i < n && i < 50000; i++) {
      mz_zip_archive_file_stat st;
      if (!mz_zip_reader_file_stat(&z, i, &st) || st.m_is_directory || !cheat_ext(st.m_filename)) continue;
      const char *base = strrchr(st.m_filename, '/');
      base = base ? base + 1 : st.m_filename;
      if (st.m_uncomp_size > MAX_FILE) {
        tally(result, base, -1, false, "too_large");
        continue;
      }
      char *b = xcalloc((size_t)st.m_uncomp_size + 1, 1);
      rc = -1;
      *err = "bad_zip";
      if (mz_zip_reader_extract_to_mem(&z, i, b, (size_t)st.m_uncomp_size, 0))
        rc = db_put("import", base, b, (size_t)st.m_uncomp_size, &is_new, NULL, err);
      free(b);
      char tid[10];
      if (rc < 0 && !strcmp(cheat_ext(base), "json") && !find_title_id(base, tid)) continue; /* repository index, not a cheat */
      tally(result, base, rc, is_new, *err);
      good += rc >= 0;
    }
    mz_zip_reader_end(&z);
  } else {
    if (!cheat_ext(name)) return -1;
    char *b;
    size_t len;
    if (read_file(path, MAX_FILE, &b, &len)) {
      *err = "read_failed";
      return -1;
    }
    rc = db_put("import", name, b, len, &is_new, NULL, err);
    tally(result, name, rc, is_new, *err);
    good += rc >= 0;
    free(b);
  }
  db_names_save();
  if (!good) return -1;
  ch_log("info", "imported %s: %d usable files", name, good);
  return 0;
}
