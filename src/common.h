/* PS5 Cheat Hub - shared types and helpers. SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once
#include <pthread.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/types.h>
#include <time.h>
#include "../third_party/cJSON.h"

#ifndef CH_VERSION
#define CH_VERSION "0.0.0"
#endif
#define CH_PORT 9797
#define TILE_ID "CHUB00001"

/* ---- util.c ---- */
extern char g_data[256]; /* data directory, /data/cheathub on the console */
int   ch_thread(pthread_t *t, void *(*fn)(void *), void *arg);
void  ch_log(const char *level, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
cJSON *log_json(void);
void *xcalloc(size_t n, size_t sz); /* aborts on OOM: every caller would have to anyway */
char *xstrndup(const char *s, size_t n);
int   read_file(const char *path, size_t max, char **out, size_t *len); /* NUL-terminated */
int   write_file_atomic(const char *path, const void *data, size_t len);
int   mkdir_p(const char *path);
bool  path_exists(const char *path);
cJSON *read_json(const char *path);            /* never NULL: {} on missing or corrupt file */
int   write_json(const char *path, const cJSON *j);
const char *jstr(const cJSON *o, const char *key); /* "" when absent or not a string */
bool  jbool(const cJSON *o, const char *key);
void  jset(cJSON *o, const char *key, cJSON *v); /* add or replace */
cJSON *jchild(cJSON *o, const char *key);       /* get or create object */
int   hex_bytes(const char *s, uint8_t **out, uint32_t *len);
void  to_hex(const uint8_t *b, size_t n, char *out); /* out: 2n+1 */
uint8_t *b64_decode(const char *s, size_t n, size_t *out_len);
typedef struct { uint32_t h[5]; uint64_t n; uint8_t b[64]; } Sha1;
void  sha1_init(Sha1 *s);
void  sha1_add(Sha1 *s, const void *p, size_t n);
void  sha1_hex(Sha1 *s, char out[41]);
void  git_blob_sha(const void *data, size_t n, char out[41]);
bool  title_id_at(const char *s);              /* AAAA00000 at s */
bool  find_title_id(const char *s, char out[10]);
int   ver_cmp(const char *a, const char *b);   /* 01.02 == 1.2.0 */
bool  ver_from_name(const char *name, char out[24]);
long long now_ms(void);

/* ---- cheatfile.c ---- */
typedef struct {
  uint64_t off, logical;      /* logical: offset from the named module, when the file gives one */
  uint8_t *on, *orig, *expect; /* orig = the file's "off" bytes */
  uint32_t on_len, orig_len, expect_len;
  int      section;
  char     module[64];
  bool     absolute, has_logical;
} Entry;

typedef struct {
  char  id[13];               /* content hash: stable across sources and file formats */
  char *name, *desc;
  bool  button;
  Entry *e;
  int   n;
  const char *invalid;        /* reason code when the definition cannot be used */
} Mod;

typedef struct {
  char  tid[10], ver[24], process[64];
  char *game, *author;
  Mod  *mods;
  int   n;
} Trainer;

/* Returns 0, or -1 with *err set to a reason code (bad_json, mc4_decrypt, bad_xml, no_cheats, unsupported_format). */
int  trainer_parse(const char *data, size_t len, const char *ext, Trainer *t, const char **err);
void trainer_free(Trainer *t);
const char *cheat_ext(const char *name);       /* "json" / "shn" / "mc4" or NULL */
bool entry_is_cave(const Entry *e);            /* original bytes are all zero */
bool mod_requires(const Mod *a, const Mod *b); /* a edits bytes that b writes first */
bool mod_conflicts(const Mod *a, const Mod *b);
const char *mod_category(const Mod *m);

/* ---- plat_*.c ---- */
typedef struct { uint64_t start, end; int prot; char path[64]; } Region; /* prot: 1 r, 2 w, 4 x */
typedef struct { int pid; uint32_t app_id; char tid[10]; uint64_t base; char ver[24]; } Running;
extern char g_root[128];                       /* filesystem prefix, "" on the console */
int  plat_init(void);
bool plat_running(Running *r);                 /* base is 0 while the game is still loading */
bool plat_same_game(const Running *r);         /* pid still belongs to the same running title */
int  plat_read(int pid, uint64_t addr, void *buf, size_t len);
int  plat_write(int pid, uint64_t addr, const void *buf, size_t len);
int  plat_regions(int pid, Region **out);      /* malloc'd, sorted as the kernel reports them */
uint64_t plat_module_base(int pid, const char *name);
uint64_t plat_handle_base(int pid, int handle);
const char *plat_blocked(void);                /* reason code when game memory cannot be patched, else NULL */
bool plat_resumed(void);                       /* true once after the console woke from rest mode */
void plat_info(cJSON *o);
void plat_processes(void (*cb)(const char *name, int pid, void *ud), void *ud);
void plat_notify(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
int  plat_fetch(const char *url, const char *path, size_t max, bool allow_unverified,
                void (*progress)(size_t got, size_t total), int *status);
/* 0 = in place, 1 = this firmware only has the call that goes through every installed title (pass all = true), -1 = failed */
int  plat_install_tile(bool force, bool all);
bool plat_tile_ok(void);
void plat_open_page(const char *url, bool during_game);

/* ---- db.c ---- */
typedef struct { Trainer t; char source[32], file[128], ver[24]; } DbTrainer;
void db_init(void);                            /* (re)scan the files on disk */
unsigned db_gen(void);                         /* changes whenever the content does */
bool name_ok(const char *s);                   /* safe as one path component */
/* Validates and stores one definition file. Returns 0, or -1 with *err set. */
int  db_put(const char *source, const char *name, const char *data, size_t len, bool *is_new, char tid_out[10], const char **err);
int  db_load(const char *tid, DbTrainer **out); /* every version, installed sources in order */
void db_free(DbTrainer *t, int n);
int  db_count(const char *tid, const char *ver, int *exact); /* definition files for a title */
void db_name(const char *tid, char *out, size_t n);          /* title name known from trainers, or "" */
cJSON *db_summary(void);                       /* {files, titles, sources:{name:count}} */
cJSON *db_titles(void);                        /* [{id,name,files}] */
int  db_remove_source(const char *source);
void db_names_save(void);
/* path may be a definition or a ZIP of them. result gets {added, updated, rejected:[{file,reason}]}. */
int  db_import(const char *path, const char *name, cJSON *result, const char **err);

/* ---- update.c ---- */
int  update_start(const char *mode, const char *tid, const char **err); /* mode: all, installed, title */
void update_cancel(void);
cJSON *update_status(void);
cJSON *sources_get(void);
int  sources_set(cJSON *list, const char **err); /* takes ownership of list */
cJSON *app_update_check(void);

/* ---- games.c ---- */
cJSON *games_list(bool refresh);               /* caller frees */
cJSON *game_info(const char *tid);             /* caller frees; NULL when not installed */
bool  game_cover(const char *tid, char *out, size_t n);
bool  param_read(const char *dir, const char *key, char *out, size_t n);

/* ---- engine.c ---- */
cJSON *engine_title(const char *tid);          /* cheats with compatibility, live state, dependencies */
/* All return {ok, reason, detail, also:[names]}; the interface explains the reason codes. */
cJSON *engine_set(const char *tid, const char *id, bool on, bool confirmed);
cJSON *engine_all_off(void);
cJSON *engine_playing(void);                   /* {running:false} or the current game */
void  *engine_monitor(void *arg);
void   engine_stop(void);

/* ---- user data (api.c) ---- */
extern pthread_mutex_t g_user_lock;
extern cJSON *g_user;                          /* guarded by g_user_lock */
void user_save(void);
cJSON *user_title(const char *tid);            /* lock held */

/* ---- http.c / api.c ---- */
typedef struct {
  int  fd;
  char method[8], path[256], query[1024], cookie[256], host[128], header_ok;
  bool loopback;
  char *body; size_t body_len;                 /* small bodies; large ones stay in body_file */
  char body_file[300];
} Req;
void http_send(Req *r, int code, const char *type, const void *data, size_t len, const char *extra);
void http_json(Req *r, int code, cJSON *j);    /* frees j */
void http_file(Req *r, const char *path, const char *type);
bool query_get(const Req *r, const char *key, char *out, size_t n);
void *http_thread(void *arg);
void http_stop(void);
void api_init(void);
bool api_lan_enabled(void);
bool api_may_post(Req *r);                     /* answers the request itself when it returns false */
int  http_port(void);
extern volatile bool g_quit;
void api_handle(Req *r);
