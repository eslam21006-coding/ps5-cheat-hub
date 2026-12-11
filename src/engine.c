/* PS5 Cheat Hub - applies definitions to the running game.
 * Rules: read and compare before writing, write injected code before the jump that reaches it, read back, undo on any failure.
 * SPDX-License-Identifier: GPL-3.0-or-later */
#include "common.h"
#include <unistd.h>

#define MAX_LEN 65536
#define VERIFY_AFTER_S 60 /* game still alive this long after activation = verified on this console */
#define CRASH_WITHIN_S 30

typedef struct {
  Mod     *m;
  const DbTrainer *t;       /* first file that has it */
  uint32_t srcs[4];         /* bitmap over the loaded files */
  bool     exact;           /* definition version equals the game version */
  int     *req, *con;       /* indexes of other mods */
  int      nreq, ncon;
} M;

/* Definitions of one title, prepared once per database change. */
static struct {
  char tid[10], ver[24];
  unsigned gen;
  DbTrainer *t;
  int nt;
  M *m;
  int n;
} C;

/* What was overwritten, so it can be restored. Saved to disk because the service can restart while the game runs. */
typedef struct { char id[13]; int e; uint64_t addr; uint8_t *was; uint32_t len; } Undo;
static Undo *g_undo;
static int   g_nundo;
static int   g_undo_pid;
static char  g_undo_tid[10];

typedef struct { char id[13]; time_t at; } Act;
static Act   g_act[256];
static int   g_nact;
static char  g_failed[64][13]; /* failed verification in this game session: not retried */
static int   g_nfailed;
static pthread_mutex_t g_engine = PTHREAD_MUTEX_INITIALIZER;
static volatile bool g_stop;

enum { ST_OFF, ST_ON, ST_PARTIAL, ST_MISMATCH, ST_UNREADABLE, ST_NOMODULE, ST_BLIND };

/* ---------------------------------------------------------------- undo records */
static void undo_path(char *p, size_t n) { snprintf(p, n, "%s/active.json", g_data); }

static void undo_save(void) {
  char p[512];
  undo_path(p, sizeof p);
  if (!g_nundo) {
    unlink(p);
    return;
  }
  cJSON *j = cJSON_CreateObject();
  cJSON_AddNumberToObject(j, "pid", g_undo_pid);
  cJSON_AddStringToObject(j, "tid", g_undo_tid);
  cJSON *a = cJSON_AddArrayToObject(j, "items");
  for (int i = 0; i < g_nundo; i++) {
    cJSON *o = cJSON_CreateObject();
    char *h = xcalloc(2 * (size_t)g_undo[i].len + 1, 1), ad[20];
    to_hex(g_undo[i].was, g_undo[i].len, h);
    snprintf(ad, sizeof ad, "%llx", (unsigned long long)g_undo[i].addr);
    cJSON_AddStringToObject(o, "id", g_undo[i].id);
    cJSON_AddNumberToObject(o, "e", g_undo[i].e);
    cJSON_AddStringToObject(o, "addr", ad);
    cJSON_AddStringToObject(o, "was", h);
    cJSON_AddItemToArray(a, o);
    free(h);
  }
  write_json(p, j);
  cJSON_Delete(j);
}

static void undo_clear(void) {
  for (int i = 0; i < g_nundo; i++) free(g_undo[i].was);
  g_nundo = 0;
}

static void undo_add(const char *id, int e, uint64_t addr, const uint8_t *was, uint32_t len) {
  if (!(g_undo = realloc(g_undo, (size_t)(g_nundo + 1) * sizeof *g_undo))) abort();
  Undo *u = &g_undo[g_nundo++];
  snprintf(u->id, sizeof u->id, "%s", id);
  u->e = e, u->addr = addr, u->len = len;
  memcpy(u->was = xcalloc(len, 1), was, len);
}

static Undo *undo_find(const char *id, int e) {
  for (int i = 0; i < g_nundo; i++)
    if ((e < 0 || g_undo[i].e == e) && !strcmp(g_undo[i].id, id)) return &g_undo[i];
  return NULL;
}

static void undo_drop(const char *id) {
  for (int i = g_nundo - 1; i >= 0; i--)
    if (!strcmp(g_undo[i].id, id)) {
      free(g_undo[i].was);
      g_undo[i] = g_undo[--g_nundo];
    }
}

/* New game process: earlier records describe memory that no longer exists. */
static void session_sync(const Running *r) {
  if (g_undo_pid == r->pid && !strcmp(g_undo_tid, r->tid)) return;
  bool first = g_undo_pid == 0;
  undo_clear();
  g_nact = g_nfailed = 0;
  g_undo_pid = r->pid;
  snprintf(g_undo_tid, sizeof g_undo_tid, "%s", r->tid);
  if (!first) {
    undo_save();
    return;
  }
  char p[512]; /* service restart: pick up where the previous instance stopped */
  undo_path(p, sizeof p);
  cJSON *j = read_json(p), *o;
  const cJSON *pid = cJSON_GetObjectItem(j, "pid");
  if (cJSON_IsNumber(pid) && pid->valueint == r->pid && !strcmp(jstr(j, "tid"), r->tid))
    cJSON_ArrayForEach(o, cJSON_GetObjectItem(j, "items")) {
      uint8_t *b;
      uint32_t n;
      const cJSON *e = cJSON_GetObjectItem(o, "e");
      if (!cJSON_IsNumber(e) || hex_bytes(jstr(o, "was"), &b, &n)) continue;
      undo_add(jstr(o, "id"), e->valueint, strtoull(jstr(o, "addr"), NULL, 16), b, n);
      free(b);
    }
  cJSON_Delete(j);
  if (!g_nundo) undo_save();
}

/* ---------------------------------------------------------------- definitions */
static void cache_drop(void) {
  for (int i = 0; i < C.n; i++) free(C.m[i].req), free(C.m[i].con);
  free(C.m);
  db_free(C.t, C.nt);
  memset(&C, 0, sizeof C);
}

static void push(int **a, int *n, int v) {
  if (!(*a = realloc(*a, (size_t)(*n + 1) * sizeof(int)))) abort();
  (*a)[(*n)++] = v;
}

static void cache_load(const char *tid, const char *ver) {
  unsigned gen = db_gen();
  if (!strcmp(C.tid, tid) && !strcmp(C.ver, ver) && C.gen == gen) return;
  cache_drop();
  snprintf(C.tid, sizeof C.tid, "%s", tid);
  snprintf(C.ver, sizeof C.ver, "%s", ver);
  C.gen = gen;
  C.nt = db_load(tid, &C.t);
  size_t cap = 0;
  for (int i = 0; i < C.nt; i++) cap += (size_t)C.t[i].t.n;
  C.m = xcalloc(cap, sizeof(M));
  for (int i = 0; i < C.nt; i++) {
    bool exact = *ver && *C.t[i].ver && !ver_cmp(ver, C.t[i].ver);
    for (int k = 0; k < C.t[i].t.n; k++) {
      Mod *mod = &C.t[i].t.mods[k];
      int j = 0;
      while (j < C.n && strcmp(C.m[j].m->id, mod->id)) j++;
      if (j == C.n) {
        C.m[j].m = mod;
        C.m[j].t = &C.t[i];
        C.n++;
      }
      M *m = &C.m[j];
      /* The same cheat under several names: the one most people here can read. */
      if (exact == m->exact && (uint8_t)*m->m->name >= 0x80 && (uint8_t)*mod->name < 0x80) m->t = &C.t[i], m->m = mod;
      if (exact && !m->exact) m->t = &C.t[i], m->m = mod, m->exact = true;
      if (i < 128) m->srcs[i / 32] |= 1u << (i % 32);
    }
  }
  /* Relations only matter between definitions for the same version. */
  for (int a = 0; a < C.n; a++)
    for (int b = 0; b < C.n; b++) {
      M *x = &C.m[a], *y = &C.m[b];
      if (a == b || ver_cmp(x->t->ver, y->t->ver)) continue;
      if (mod_requires(x->m, y->m)) push(&x->req, &x->nreq, b);
      else if (mod_conflicts(x->m, y->m)) push(&x->con, &x->ncon, b);
    }
}

/* One entry of a cheat, dressed as a cheat of its own for the mod_* helpers. */
static Mod one_entry(const Mod *m, int i) {
  Mod one = *m;
  one.e = &m->e[i];
  one.n = 1;
  return one;
}

/* Several files can provide the code a cheat edits: one is enough, preferably from the same file. */
static int pick_dep(const M *m, int *out, int max) {
  int n = 0;
  for (int i = 0; i < m->m->n && m->nreq; i++) {
    int best = -1;
    Mod one = one_entry(m->m, i);
    for (int k = 0; k < m->nreq; k++) {
      M *d = &C.m[m->req[k]];
      if (mod_requires(&one, d->m) && (best < 0 || (d->t == m->t && C.m[best].t != m->t))) best = m->req[k];
    }
    bool have = best < 0;
    for (int k = 0; k < n; k++) have |= out[k] == best;
    if (!have && n < max) out[n++] = best;
  }
  return n;
}

static M *find_mod(const char *id) {
  for (int i = 0; i < C.n; i++)
    if (!strcmp(C.m[i].m->id, id)) return &C.m[i];
  return NULL;
}

/* ---------------------------------------------------------------- addresses */
static Region *g_reg;
static int     g_nreg, g_reg_pid;
static long long g_reg_at;

static void cand(uint64_t out[4], int *n, uint64_t v, uint32_t len) {
  for (int i = 0; i < *n; i++)
    if (out[i] == v) return;
  if (*n < 4 && v >= 0x10000 && v < 0x800000000000ull - MAX_LEN && len <= MAX_LEN) out[(*n)++] = v;
}

/* Candidate addresses in order of trust. Files disagree on what "section" counts, so the original bytes decide. */
static int candidates(const Running *r, const Entry *e, uint64_t out[4], bool *nomod) {
  int n = 0;
  *nomod = false;
  if (e->absolute) {
    cand(out, &n, e->off, e->on_len);
    return n;
  }
  uint64_t mb = r->base;
  if (*e->module && strcasecmp(e->module, "eboot.bin") && strcasecmp(e->module, "executable")) {
    mb = plat_module_base(r->pid, e->module);
    if (!mb) {
      *nomod = true;
      return 0;
    }
    if (e->has_logical) cand(out, &n, mb + e->logical, e->on_len);
  }
  if (e->section > 0) {
    uint64_t hb = plat_handle_base(r->pid, e->section);
    if (hb) cand(out, &n, hb + e->off, e->on_len);
    if (g_reg_pid != r->pid || now_ms() - g_reg_at > 2000) {
      free(g_reg);
      g_reg = NULL;
      g_nreg = plat_regions(r->pid, &g_reg);
      g_reg_pid = r->pid, g_reg_at = now_ms();
    }
    if (e->section < g_nreg && e->off < g_reg[e->section].end - g_reg[e->section].start)
      cand(out, &n, g_reg[e->section].start + e->off, e->on_len);
  }
  cand(out, &n, mb + e->off, e->on_len);
  return n;
}

typedef struct { uint64_t addr; uint8_t *live; int st; } Probe;

static bool eq(const uint8_t *live, const uint8_t *b, uint32_t n) { return b && n && !memcmp(live, b, n); }

/* Reads one entry. ST_OFF: original bytes present. ST_BLIND: the file does not say what the original is. */
static Probe probe(const Running *r, const Entry *e) {
  Probe p = {0, NULL, ST_UNREADABLE};
  uint64_t c[4];
  bool nomod;
  int n = candidates(r, e, c, &nomod);
  uint32_t len = e->on_len;
  if (e->orig_len > len) len = e->orig_len;
  if (e->expect_len > len) len = e->expect_len;
  if (nomod) p.st = ST_NOMODULE;
  if (!len || len > MAX_LEN) return p;
  uint8_t *b = xcalloc(len, 1);
  for (int i = 0; i < n; i++) {
    if (plat_read(r->pid, c[i], b, len)) continue;
    int st = eq(b, e->on, e->on_len) ? ST_ON
             : eq(b, e->expect, e->expect_len) || eq(b, e->orig, e->orig_len) ? ST_OFF
             : e->orig_len || e->expect_len ? ST_MISMATCH : ST_BLIND;
    bool hit = st == ST_ON || st == ST_OFF;
    if (!p.live || hit) {
      if (!p.live) p.live = xcalloc(len, 1);
      memcpy(p.live, b, len);
      p.addr = c[i], p.st = st;
    }
    if (hit) break;
  }
  free(b);
  return p;
}

static bool provided(const M *m, int i) {
  Mod one = one_entry(m->m, i);
  for (int k = 0; k < m->nreq; k++)
    if (mod_requires(&one, C.m[m->req[k]].m)) return true;
  return false;
}

/* Is this entry applied, apart from bytes that cheats building on it changed afterwards? */
static bool on_but_edited(const M *m, int i, const uint8_t *live) {
  const Entry *e = &m->m->e[i];
  uint8_t *want = xcalloc(e->on_len, 1);
  Mod base = one_entry(m->m, i);
  memcpy(want, e->on, e->on_len);
  for (int d = 0; d < C.n; d++)
    for (int q = 0; q < C.m[d].nreq; q++) {
      if (&C.m[C.m[d].req[q]] != m) continue;
      for (int k = 0; k < C.m[d].m->n; k++) {
        const Entry *x = &C.m[d].m->e[k];
        Mod one = one_entry(C.m[d].m, k);
        if (!mod_requires(&one, &base) || x->off - e->off + x->on_len > e->on_len) continue;
        if (!memcmp(live + (x->off - e->off), x->on, x->on_len)) memcpy(want + (x->off - e->off), x->on, x->on_len);
      }
    }
  bool same = !memcmp(want, live, e->on_len);
  free(want);
  return same;
}

/* Live state of a whole cheat. Edits inside code another cheat injects count as "off" until that code is there. */
static int mod_state(const Running *r, const M *m, int *bad) {
  int on = 0, off = 0, blind = 0, hooks_on = 0;
  if (bad) *bad = -1;
  for (int i = 0; i < m->m->n; i++) {
    const Entry *e = &m->m->e[i];
    Probe p = probe(r, e);
    if (p.st == ST_MISMATCH && on_but_edited(m, i, p.live)) p.st = ST_ON;
    else if (p.st == ST_MISMATCH && provided(m, i)) p.st = ST_OFF;
    free(p.live);
    if (p.st == ST_MISMATCH || p.st == ST_UNREADABLE || p.st == ST_NOMODULE) {
      if (bad) *bad = i;
      return p.st;
    }
    /* Without original bytes, "on" could simply be the game's own value: only trust it if this app wrote it. */
    if (p.st == ST_ON && !e->orig_len && !e->expect_len && !undo_find(m->m->id, i)) blind++;
    else if (p.st == ST_ON) on++, hooks_on += !entry_is_cave(e);
    else if (p.st == ST_OFF) off++;
    else blind++;
  }
  if (on && !off && !blind) return ST_ON;
  if (on) return hooks_on || blind ? ST_PARTIAL : ST_OFF; /* injected code without its jump does nothing */
  return blind && !off ? ST_BLIND : ST_OFF;
}

/* Enough real code to recognise the game by? Two bytes match by accident, eight do not. */
static int signature(const Mod *m) {
  int n = 0;
  for (int i = 0; i < m->n; i++)
    for (uint32_t k = 0; k < m->e[i].orig_len; k++) n += m->e[i].orig[k] != 0;
  return n;
}

/* Per-version marks: "it worked on 02.12" says nothing about 02.13. */
static bool user_has(const char *tid, const char *key, const char *id) {
  pthread_mutex_lock(&g_user_lock);
  const cJSON *v = cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(user_title(tid), key), id);
  bool r = v && (!cJSON_IsString(v) || !ver_cmp(v->valuestring, C.ver));
  pthread_mutex_unlock(&g_user_lock);
  return r;
}

static void user_mark(const char *tid, const char *key, const char *id, bool set) {
  pthread_mutex_lock(&g_user_lock);
  cJSON *o = jchild(user_title(tid), key);
  bool had = cJSON_GetObjectItemCaseSensitive(o, id) != NULL;
  if (set) jset(o, id, cJSON_CreateString(C.ver));
  else cJSON_DeleteItemFromObjectCaseSensitive(o, id);
  if (set || had) user_save();
  pthread_mutex_unlock(&g_user_lock);
}

static bool is_failed(const char *id) {
  for (int i = 0; i < g_nfailed; i++)
    if (!strcmp(g_failed[i], id)) return true;
  return false;
}

/* ---------------------------------------------------------------- applying */
static int write_checked(const Running *r, uint64_t addr, const uint8_t *data, uint32_t len) {
  uint8_t *b = xcalloc(len, 1);
  int rc = !plat_same_game(r) ? -2 : plat_write(r->pid, addr, data, len) ? -1
           : plat_read(r->pid, addr, b, len) || memcmp(b, data, len) ? -3 : 0;
  free(b);
  return rc;
}

static const char *rc_reason(int rc) { return rc == -2 ? "game_closed" : rc == -1 ? "write_failed" : "verify_failed"; }

static const char *state_reason(int st) {
  return st == ST_NOMODULE ? "module_not_loaded" : st == ST_UNREADABLE ? "read_failed" : "bytes_differ";
}

static void where(char *detail, size_t dn, const Mod *m, int i) {
  snprintf(detail, dn, "patch %d/%d, offset %llx", i + 1, m->n, (unsigned long long)m->e[i].off);
}

/* Writes one cheat. Nothing is written unless every entry was readable and matched. */
static const char *apply(const Running *r, M *m, char *detail, size_t dn) {
  int n = m->m->n, done = 0;
  const char *why = NULL;
  Probe *p = xcalloc((size_t)n, sizeof *p);
  int *order = xcalloc((size_t)n, sizeof *order);
  for (int i = 0; i < n && !why; i++) {
    const Entry *e = &m->m->e[i];
    p[i] = probe(r, e);
    if (p[i].st == ST_OFF || p[i].st == ST_ON || p[i].st == ST_BLIND) continue;
    char live[33] = "";
    if (p[i].live) to_hex(p[i].live, e->orig_len < 16 ? e->orig_len : 16, live);
    where(detail, dn, m->m, i);
    size_t l = strlen(detail);
    if (*live) snprintf(detail + l, dn - l, ", found %s", live);
    why = state_reason(p[i].st);
  }
  /* Injected code (original bytes all zero) goes first, jumps into it last. */
  for (int pass = 0, k = 0; pass < 2; pass++)
    for (int i = 0; i < n; i++)
      if (entry_is_cave(&m->m->e[i]) == (pass == 0)) order[k++] = i;
  while (done < n && !why) {
    int i = order[done++];
    const Entry *e = &m->m->e[i];
    if (p[i].st == ST_ON) {
      if (e->orig_len >= e->on_len && !undo_find(m->m->id, i)) undo_add(m->m->id, i, p[i].addr, e->orig, e->on_len);
      continue;
    }
    if (!undo_find(m->m->id, i)) undo_add(m->m->id, i, p[i].addr, p[i].live, e->on_len);
    undo_save(); /* before the write, so a crash of this service cannot lose the original */
    int rc = write_checked(r, p[i].addr, e->on, e->on_len);
    if (!rc) continue;
    why = rc_reason(rc);
    where(detail, dn, m->m, i);
  }
  if (why && done > 0) {
    bool gone = !strcmp(why, "game_closed");
    while (done-- > 0 && !gone) {
      int i = order[done];
      if (p[i].st != ST_ON && p[i].live && write_checked(r, p[i].addr, p[i].live, m->m->e[i].on_len))
        ch_log("error", "could not restore offset %llx of %s", (unsigned long long)m->m->e[i].off, m->m->name);
    }
    undo_drop(m->m->id);
    undo_save();
    if (!gone && g_nfailed < 64) snprintf(g_failed[g_nfailed++], 13, "%s", m->m->id);
  }
  for (int i = 0; i < n; i++) free(p[i].live);
  free(p), free(order);
  if (why) ch_log("warn", "%s: %s (%s)", m->m->name, why, detail);
  return why;
}

static const char *revert(const Running *r, M *m, char *detail, size_t dn) {
  int n = m->m->n;
  const char *why = NULL;
  Probe *p = xcalloc((size_t)n, sizeof *p);
  /* Check that everything can be restored before touching anything. */
  for (int i = 0; i < n && !why; i++) {
    const Entry *e = &m->m->e[i];
    p[i] = probe(r, e);
    if (p[i].st == ST_UNREADABLE || p[i].st == ST_NOMODULE) why = state_reason(p[i].st);
    else if (p[i].st == ST_ON && !undo_find(m->m->id, i) && e->orig_len < e->on_len) why = "original_unknown";
    if (why) where(detail, dn, m->m, i);
  }
  for (int pass = 0; pass < 2 && !why; pass++) {
    bool wrote = false;
    for (int i = n - 1; i >= 0 && !why; i--) {
      const Entry *e = &m->m->e[i];
      if (entry_is_cave(e) != (pass == 1) || p[i].st != ST_ON) continue;
      const Undo *u = undo_find(m->m->id, i);
      int rc = write_checked(r, u ? u->addr : p[i].addr, u ? u->was : e->orig, u ? u->len : e->on_len);
      wrote = true;
      if (!rc) continue;
      why = rc_reason(rc);
      where(detail, dn, m->m, i);
    }
    if (!pass && wrote) usleep(100000); /* let threads leave the injected code before it is erased */
  }
  for (int i = 0; i < n; i++) free(p[i].live);
  free(p);
  if (why) {
    ch_log("warn", "switching off %s: %s (%s)", m->m->name, why, detail);
    return why;
  }
  undo_drop(m->m->id);
  undo_save();
  return NULL;
}

static void act_set(const char *id, bool on) {
  for (int i = 0; i < g_nact; i++)
    if (!strcmp(g_act[i].id, id)) {
      if (!on) g_act[i] = g_act[--g_nact];
      return;
    }
  if (on && g_nact < 256) {
    snprintf(g_act[g_nact].id, 13, "%s", id);
    g_act[g_nact++].at = time(NULL);
  }
}

static void also_add(cJSON *also, const M *m) { cJSON_AddItemToArray(also, cJSON_CreateString(m->m->name)); }

static const char *turn_off(const Running *r, M *m, cJSON *also, char *detail, size_t dn, int depth) {
  if (depth > 8) return "dependency_loop";
  /* Cheats that edit this one's injected code must go first, or they would be left half applied. */
  for (int i = 0; i < C.n; i++) {
    M *d = &C.m[i];
    bool uses = false;
    for (int k = 0; k < d->nreq; k++) uses |= &C.m[d->req[k]] == m;
    if (!uses || mod_state(r, d, NULL) != ST_ON) continue;
    const char *why = turn_off(r, d, also, detail, dn, depth + 1);
    if (why) return why;
    also_add(also, d);
  }
  int st = mod_state(r, m, NULL);
  if (st == ST_ON || st == ST_PARTIAL || undo_find(m->m->id, -1)) {
    const char *why = revert(r, m, detail, dn);
    if (why) return why;
  }
  act_set(m->m->id, false);
  user_mark(r->tid, "selected", m->m->id, false);
  ch_log("info", "off: %s", m->m->name);
  return NULL;
}

static const char *turn_on(const Running *r, M *m, cJSON *also, char *detail, size_t dn, int depth, bool confirmed) {
  if (depth > 8) return "dependency_loop";
  if (m->m->invalid) {
    snprintf(detail, dn, "%s", m->m->invalid);
    return "invalid_definition";
  }
  if (is_failed(m->m->id)) return "failed_before";
  int st = mod_state(r, m, NULL);
  if (st == ST_ON) return NULL;
  if (!m->exact) {
    snprintf(detail, dn, "%s / %s", m->t->ver, *r->ver ? r->ver : "?");
    if (st != ST_OFF || signature(m->m) < 8) return "version_mismatch";
    if (!confirmed) return "needs_confirmation";
    *detail = 0;
  }
  /* Something else already changed these bytes. Name it when it is one of ours. */
  for (int i = 0; i < m->ncon; i++) {
    M *c = &C.m[m->con[i]];
    int cs = mod_state(r, c, NULL);
    if (cs != ST_ON && !(cs == ST_PARTIAL && undo_find(c->m->id, -1))) continue;
    snprintf(detail, dn, "%s", c->m->name);
    return "conflict";
  }
  int deps[16], nd = pick_dep(m, deps, 16), turned = 0;
  const char *why = NULL;
  for (int i = 0; i < nd && !why; i++) {
    M *d = &C.m[deps[i]];
    if (mod_state(r, d, NULL) == ST_ON) continue;
    char dd[120] = "";
    why = turn_on(r, d, also, dd, sizeof dd, depth + 1, confirmed);
    if (why && !strcmp(why, "needs_confirmation")) return why;
    /* The user needs the real cause; for a conflict that is the name of the rival cheat. */
    if (why && !strcmp(why, "conflict")) snprintf(detail, dn, "%s", dd);
    else if (why) snprintf(detail, dn, "%s%s%s", d->m->name, *dd ? ", " : "", dd);
    else turned |= 1 << i, also_add(also, d);
  }
  if (!why) why = apply(r, m, detail, dn);
  if (why) { /* leave nothing behind that the user did not ask for */
    char junk[120];
    cJSON *skip = cJSON_CreateArray();
    for (int i = nd - 1; i >= 0; i--)
      if (turned & (1 << i)) {
        turn_off(r, &C.m[deps[i]], skip, junk, sizeof junk, depth + 1);
        cJSON_DeleteItemFromArray(also, cJSON_GetArraySize(also) - 1);
      }
    cJSON_Delete(skip);
    return why;
  }
  act_set(m->m->id, true);
  user_mark(r->tid, "selected", m->m->id, true);
  ch_log("info", "on: %s", m->m->name);
  return NULL;
}

/* Why nothing can be done right now, or NULL. Fills r. */
static const char *ready(const char *tid, Running *r) {
  if (!plat_running(r)) return "game_not_running";
  if (tid && strcmp(tid, r->tid)) return "other_game_running";
  const char *b = plat_blocked();
  if (b) return b;
  if (!r->base) return "game_not_ready";
  session_sync(r);
  cache_load(r->tid, r->ver);
  return NULL;
}

static cJSON *answer(const char *why, const char *detail, cJSON *also) {
  cJSON *o = cJSON_CreateObject();
  cJSON_AddBoolToObject(o, "ok", !why);
  cJSON_AddStringToObject(o, "reason", why ? why : "");
  cJSON_AddStringToObject(o, "detail", detail);
  cJSON_AddItemToObject(o, "also", also);
  return o;
}

cJSON *engine_set(const char *tid, const char *id, bool on, bool confirmed) {
  Running r;
  char detail[200] = "";
  cJSON *also = cJSON_CreateArray();
  pthread_mutex_lock(&g_engine);
  const char *why = ready(tid, &r);
  M *m = why ? NULL : find_mod(id);
  if (!why && !m) why = "unknown_cheat";
  if (!why) why = on ? turn_on(&r, m, also, detail, sizeof detail, 0, confirmed) : turn_off(&r, m, also, detail, sizeof detail, 0);
  pthread_mutex_unlock(&g_engine);
  return answer(why, detail, also);
}

cJSON *engine_all_off(void) {
  Running r;
  char detail[200] = "", d1[160];
  cJSON *also = cJSON_CreateArray();
  pthread_mutex_lock(&g_engine);
  const char *why = ready(NULL, &r);
  for (int i = 0; !why && i < C.n; i++) {
    M *m = &C.m[i];
    /* For definitions of other versions, only touch what this app applied. */
    if (m->m->invalid || !(undo_find(m->m->id, -1) || (m->exact && mod_state(&r, m, NULL) == ST_ON))) continue;
    const char *w = turn_off(&r, m, also, d1, sizeof d1, 0);
    if (w) snprintf(detail, sizeof detail, "%s: %s", m->m->name, w);
    else also_add(also, m);
  }
  pthread_mutex_unlock(&g_engine);
  return answer(why ? why : *detail ? "partly_restored" : NULL, detail, also);
}

/* ---------------------------------------------------------------- reporting */
static void add_names(cJSON *o, const char *key, const int *idx, int n) {
  cJSON *a = cJSON_AddArrayToObject(o, key);
  for (int i = 0; i < n && i < 12; i++) cJSON_AddItemToArray(a, cJSON_CreateString(C.m[idx[i]].m->name));
}

static const char *compat_of(const Running *r, const char *tid, const M *m, int st, const char **why) {
  bool match = st == ST_OFF || st == ST_ON || st == ST_PARTIAL;
  int sig = signature(m->m);
  *why = "";
  if (m->m->invalid) return *why = m->m->invalid, "unsupported";
  if (!*C.ver) return *why = "version_unknown", "unknown";
  if (st == ST_MISMATCH)
    for (int k = 0; k < m->ncon; k++)
      if (mod_state(r, &C.m[m->con[k]], NULL) == ST_ON) return *why = "conflict_active", m->exact ? "exact" : "incompatible";
  if (st == ST_MISMATCH || st == ST_UNREADABLE || st == ST_NOMODULE)
    return *why = state_reason(st), st == ST_NOMODULE && m->exact ? "exact" : "incompatible";
  if (m->exact) return user_has(tid, "verified", m->m->id) || (match && sig) ? "verified" : "exact";
  if (match && sig >= 8) return *why = "other_version", "potential";
  return *why = "version_mismatch", "incompatible";
}

cJSON *engine_title(const char *tid) {
  static const char *const st_name[] = {"off", "on", "partial", "mismatch", "unreadable", "no_module", "unknown"};
  Running r;
  cJSON *o = cJSON_CreateObject(), *list = cJSON_AddArrayToObject(o, "cheats"), *vers = cJSON_AddObjectToObject(o, "versions");
  cJSON *g = game_info(tid);
  pthread_mutex_lock(&g_engine);
  bool live = !ready(tid, &r);
  if (!live) cache_load(tid, jstr(g, "version"));
  cJSON_Delete(g);
  bool any_exact = false;
  for (int i = 0; i < C.n; i++) any_exact |= C.m[i].exact;
  for (int i = 0; i < C.nt; i++) {
    cJSON *v = cJSON_GetObjectItemCaseSensitive(vers, C.t[i].ver);
    if (!v) v = cJSON_AddNumberToObject(vers, C.t[i].ver, 0);
    cJSON_SetNumberValue(v, v->valuedouble + 1);
  }
  for (int i = 0; i < C.n; i++) {
    M *m = &C.m[i];
    const char *id = m->m->id, *why;
    int bad = -1, st = -1, deps[16], nd = pick_dep(m, deps, 16);
    /* Reading memory for other versions is only worth it when there is nothing for this one. */
    if (live && !m->m->invalid && (m->exact || !any_exact)) st = mod_state(&r, m, &bad);
    const char *compat = compat_of(&r, tid, m, st, &why);
    for (int k = 0; live && st >= 0 && k < nd && strcmp(compat, "unsupported") && strcmp(compat, "incompatible"); k++) {
      /* A cheat is no better than the one it is built on. */
      const M *d = &C.m[deps[k]];
      const char *dwhy, *dc = compat_of(&r, tid, d, d->m->invalid ? -1 : mod_state(&r, d, NULL), &dwhy);
      if (!strcmp(dc, "unsupported") || !strcmp(dc, "incompatible") || !strcmp(dwhy, "conflict_active")) compat = dc, why = dwhy;
    }
    cJSON *c = cJSON_CreateObject();
    cJSON_AddStringToObject(c, "id", id);
    cJSON_AddStringToObject(c, "name", m->m->name);
    cJSON_AddStringToObject(c, "desc", m->m->desc);
    cJSON_AddStringToObject(c, "cat", mod_category(m->m));
    cJSON_AddStringToObject(c, "ver", m->t->ver);
    cJSON_AddBoolToObject(c, "exact", m->exact);
    cJSON_AddStringToObject(c, "compat", compat);
    cJSON_AddStringToObject(c, "why", why);
    cJSON_AddStringToObject(c, "state", st < 0 ? "" : st_name[st]);
    cJSON_AddBoolToObject(c, "button", m->m->button);
    cJSON_AddNumberToObject(c, "patches", m->m->n);
    cJSON_AddStringToObject(c, "author", m->t->t.author ? m->t->t.author : "");
    cJSON *src = cJSON_AddArrayToObject(c, "sources");
    for (int k = 0; k < C.nt && k < 128; k++)
      if (m->srcs[k / 32] >> (k % 32) & 1) {
        char s[170];
        snprintf(s, sizeof s, "%s: %s", C.t[k].source, C.t[k].file);
        cJSON_AddItemToArray(src, cJSON_CreateString(s));
      }
    add_names(c, "requires", deps, nd);
    add_names(c, "conflicts", m->con, m->ncon);
    cJSON_AddBoolToObject(c, "fav", user_has(tid, "fav", id));
    cJSON_AddBoolToObject(c, "worked", user_has(tid, "verified", id));
    cJSON_AddBoolToObject(c, "suspect", user_has(tid, "suspect", id));
    cJSON_AddBoolToObject(c, "failed", live && is_failed(id));
    if (bad >= 0) cJSON_AddNumberToObject(c, "badPatch", bad + 1);
    cJSON_AddItemToArray(list, c);
  }
  cJSON_AddStringToObject(o, "version", C.ver);
  cJSON_AddBoolToObject(o, "live", live);
  pthread_mutex_unlock(&g_engine);
  return o;
}

cJSON *engine_playing(void) {
  Running r;
  cJSON *o = cJSON_CreateObject();
  bool on = plat_running(&r);
  cJSON_AddBoolToObject(o, "running", on);
  if (!on) return o;
  char name[160];
  cJSON *g = game_info(r.tid);
  snprintf(name, sizeof name, "%s", jstr(g, "name"));
  cJSON_Delete(g);
  if (!*name) db_name(r.tid, name, sizeof name);
  int exact, files = db_count(r.tid, r.ver, &exact);
  cJSON_AddStringToObject(o, "id", r.tid);
  cJSON_AddStringToObject(o, "name", *name ? name : r.tid);
  cJSON_AddStringToObject(o, "version", r.ver);
  cJSON_AddNumberToObject(o, "pid", r.pid);
  cJSON_AddNumberToObject(o, "files", files);
  cJSON_AddNumberToObject(o, "exact", exact);
  cJSON_AddBoolToObject(o, "ready", r.base != 0);
  pthread_mutex_lock(&g_engine);
  cJSON_AddNumberToObject(o, "active", g_undo_pid == r.pid ? g_nact : 0);
  pthread_mutex_unlock(&g_engine);
  return o;
}

/* ---------------------------------------------------------------- monitor */
void engine_stop(void) { g_stop = true; }

static bool auto_wanted(const char *tid) {
  pthread_mutex_lock(&g_user_lock);
  bool on = jbool(cJSON_GetObjectItem(g_user, "settings"), "auto") && jbool(user_title(tid), "auto");
  pthread_mutex_unlock(&g_user_lock);
  return on;
}

/* Only cheats the user left on last time, that already worked here on this exact version. */
static void auto_apply(const Running *r) {
  char ids[64][13];
  int n = 0, ok = 0;
  cJSON *i;
  pthread_mutex_lock(&g_user_lock);
  cJSON_ArrayForEach(i, cJSON_GetObjectItem(user_title(r->tid), "selected"))
    if (n < 64 && strlen(i->string) == 12) memcpy(ids[n++], i->string, 13);
  pthread_mutex_unlock(&g_user_lock);
  for (int k = 0; k < n; k++) {
    pthread_mutex_lock(&g_engine);
    cache_load(r->tid, r->ver);
    M *m = find_mod(ids[k]);
    bool fit = m && m->exact && user_has(r->tid, "verified", ids[k]) && !user_has(r->tid, "suspect", ids[k]);
    pthread_mutex_unlock(&g_engine);
    if (!fit) continue;
    cJSON *a = engine_set(r->tid, ids[k], true, false);
    ok += jbool(a, "ok");
    cJSON_Delete(a);
  }
  if (ok) plat_notify("Cheat Hub: %d cheats restored", ok);
}

void *engine_monitor(void *arg) {
  (void)arg;
  Running cur = {0}, r;
  long long since = 0;
  bool autodone = false;
  int missing = 0;
  while (!g_stop) {
    sleep(2);
    bool on = plat_running(&r);
    if (cur.pid && (!on || r.pid != cur.pid)) {
      if (!on && ++missing < 3) continue; /* the system can report no game for a moment, e.g. around rest mode */
      pthread_mutex_lock(&g_engine);
      time_t now = time(NULL);
      for (int i = 0; i < g_nact; i++)
        if (now - g_act[i].at < CRASH_WITHIN_S + 6) user_mark(cur.tid, "suspect", g_act[i].id, true);
      g_nact = g_nfailed = 0;
      undo_clear();
      undo_save();
      pthread_mutex_unlock(&g_engine);
      ch_log("info", "game closed: %s", cur.tid);
      memset(&cur, 0, sizeof cur);
    }
    missing = 0;
    if (on && !cur.pid) {
      cur = r;
      since = now_ms();
      autodone = false;
      pthread_mutex_lock(&g_engine);
      session_sync(&r);
      pthread_mutex_unlock(&g_engine);
      pthread_mutex_lock(&g_user_lock);
      jset(user_title(r.tid), "last", cJSON_CreateNumber((double)time(NULL)));
      user_save();
      pthread_mutex_unlock(&g_user_lock);
      ch_log("info", "game running: %s %s pid %d", r.tid, r.ver, r.pid);
    }
    if (!on) continue;
    if (!autodone && r.base && now_ms() - since > 20000) {
      autodone = true;
      if (auto_wanted(r.tid)) auto_apply(&r);
    }
    pthread_mutex_lock(&g_engine);
    for (int i = 0; i < g_nact; i++) {
      M *m = time(NULL) - g_act[i].at >= VERIFY_AFTER_S ? find_mod(g_act[i].id) : NULL;
      if (!m || !m->exact || user_has(r.tid, "verified", m->m->id) || mod_state(&r, m, NULL) != ST_ON) continue;
      user_mark(r.tid, "verified", m->m->id, true);
      user_mark(r.tid, "suspect", m->m->id, false);
    }
    pthread_mutex_unlock(&g_engine);
  }
  return NULL;
}
