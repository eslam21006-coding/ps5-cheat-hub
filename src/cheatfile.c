/* PS5 Cheat Hub - JSON / SHN / MC4 parsers and static analysis of cheat definitions.
 * Everything here treats its input as untrusted. SPDX-License-Identifier: GPL-3.0-or-later */
#include "common.h"
#include <ctype.h>
#include "../third_party/aes.h"

#define MAX_MODS    2048
#define MAX_ENTRIES 1024

/* The fixed key every public MC4 trainer uses (published in GPL etaHEN and CheatRunner). */
static const uint8_t MC4_KEY[] = "304c6528f659c766110239a51cl5dd9c";
static const uint8_t MC4_IV[]  = "u@}kzW2u[u(8DWar";

const char *cheat_ext(const char *name) {
  static const char *const x[] = {"json", "shn", "mc4"};
  const char *dot = strrchr(name, '.');
  for (int i = 0; dot && i < 3; i++)
    if (!strcasecmp(dot + 1, x[i])) return x[i];
  return NULL;
}

void trainer_free(Trainer *t) {
  for (int i = 0; i < t->n; i++) {
    Mod *m = &t->mods[i];
    for (int k = 0; k < m->n; k++) free(m->e[k].on), free(m->e[k].orig), free(m->e[k].expect);
    free(m->e), free(m->name), free(m->desc);
  }
  free(t->mods), free(t->game), free(t->author);
  memset(t, 0, sizeof *t);
}

/* ---------------------------------------------------------------- building blocks */
static Mod *add_mod(Trainer *t) {
  if (t->n >= MAX_MODS) return NULL;
  if (!(t->n & 15) && !(t->mods = realloc(t->mods, (size_t)(t->n + 16) * sizeof(Mod)))) abort();
  memset(&t->mods[t->n], 0, sizeof(Mod));
  return &t->mods[t->n++];
}

static Entry *add_entry(Mod *m) {
  if (m->n >= MAX_ENTRIES) {
    m->invalid = "too_many_entries";
    return NULL;
  }
  if (!(m->n & 7) && !(m->e = realloc(m->e, (size_t)(m->n + 8) * sizeof(Entry)))) abort();
  memset(&m->e[m->n], 0, sizeof(Entry));
  return &m->e[m->n++];
}

static bool parse_off(const char *s, uint64_t *out) {
  while (isspace((unsigned char)*s)) s++;
  if (s[0] == '0' && (s[1] | 32) == 'x') s += 2;
  char *end;
  size_t n = strspn(s, "0123456789abcdefABCDEF");
  if (!n || n > 16) return false;
  *out = strtoull(s, &end, 16);
  while (isspace((unsigned char)*end)) end++;
  return !*end;
}

static void set_entry(Mod *m, Entry *e, const char *off, const char *on, const char *orig, const char *expect) {
  if (!parse_off(off, &e->off)) m->invalid = "bad_offset";
  if (hex_bytes(on, &e->on, &e->on_len)) m->invalid = "bad_bytes";
  if (*orig && hex_bytes(orig, &e->orig, &e->orig_len)) m->invalid = "bad_bytes";
  if (*expect && hex_bytes(expect, &e->expect, &e->expect_len)) m->invalid = "bad_bytes";
}

static void finish(Trainer *t) {
  for (int i = 0; i < t->n; i++) {
    Mod *m = &t->mods[i];
    Sha1 s;
    char hex[41];
    if (!m->n && !m->invalid) m->invalid = "no_entries";
    sha1_init(&s);
    for (int k = 0; k < m->n; k++) {
      Entry *e = &m->e[k];
      /* "off" equal to "on" tells nothing about the original bytes: the file only knows the value to set. */
      if (e->orig_len && e->orig_len == e->on_len && !memcmp(e->orig, e->on, e->on_len)) {
        free(e->orig);
        e->orig = NULL, e->orig_len = 0;
      }
      uint64_t key[4] = {e->off, (uint64_t)e->section, e->absolute, e->on_len};
      sha1_add(&s, key, sizeof key);
      sha1_add(&s, e->module, strlen(e->module));
      sha1_add(&s, e->on, e->on ? e->on_len : 0);
      sha1_add(&s, e->orig, e->orig ? e->orig_len : 0);
    }
    if (!m->n || m->invalid) sha1_add(&s, m->name, strlen(m->name)); /* keep broken mods distinct */
    sha1_hex(&s, hex);
    memcpy(m->id, hex, 12);
    m->id[12] = 0;
  }
}

/* ---------------------------------------------------------------- JSON */
static const char *scalar(const cJSON *o, const char *key, char *tmp, size_t n) {
  const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, key);
  if (cJSON_IsNumber(v)) {
    snprintf(tmp, n, "%.0f", v->valuedouble);
    return tmp;
  }
  return jstr(o, key);
}

static bool ends_with(const char *s, const char *suf) {
  size_t a = strlen(s), b = strlen(suf);
  return a >= b && !strcasecmp(s + a - b, suf);
}

static int parse_json(const char *txt, Trainer *t, const char **err) {
  cJSON *j = cJSON_Parse(txt), *m, *e;
  const cJSON *mods = cJSON_GetObjectItemCaseSensitive(j, "mods");
  if (!cJSON_IsArray(mods)) {
    cJSON_Delete(j);
    *err = "bad_json";
    return -1;
  }
  char tmp[32];
  find_title_id(jstr(j, "id"), t->tid);
  snprintf(t->ver, sizeof t->ver, "%s", jstr(j, "version"));
  snprintf(t->process, sizeof t->process, "%s", jstr(j, "process"));
  t->game = strdup(jstr(j, "name"));
  const cJSON *credits = cJSON_GetObjectItemCaseSensitive(j, "credits");
  const cJSON *c0 = cJSON_IsArray(credits) ? cJSON_GetArrayItem(credits, 0) : credits;
  t->author = strdup(cJSON_IsString(c0) ? c0->valuestring : jstr(j, "author"));
  cJSON_ArrayForEach(m, mods) {
    Mod *d = add_mod(t);
    if (!d) break;
    const char *desc = jstr(m, "description");
    d->name = strdup(jstr(m, "name"));
    d->desc = strdup(*desc ? desc : jstr(m, "hint"));
    d->button = !strcmp(jstr(m, "type"), "button");
    const cJSON *mem = cJSON_GetObjectItemCaseSensitive(m, "memory");
    cJSON_ArrayForEach(e, mem) {
      Entry *x = add_entry(d);
      if (!x) break;
      set_entry(d, x, jstr(e, "offset"), jstr(e, "on"), jstr(e, "off"), jstr(e, "expected"));
      x->absolute = jbool(e, "absolute");
      x->section = atoi(scalar(e, "section", tmp, sizeof tmp));
      const char *mod = jstr(e, "module_name"), *sec = jstr(e, "sectionName");
      if (!*mod) mod = jstr(m, "module_name");
      if (!*mod && ends_with(sec, ".prx")) mod = sec;
      snprintf(x->module, sizeof x->module, "%s", mod);
      x->has_logical = *mod && parse_off(jstr(e, "logicalOffset"), &x->logical);
    }
  }
  cJSON_Delete(j);
  return 0;
}

/* ---------------------------------------------------------------- XML (SHN, MC4) */
static void unescape(char *s) {
  static const struct { const char *from; char to; } r[] = {
      {"&lt;", '<'}, {"&gt;", '>'}, {"&quot;", '"'}, {"&apos;", '\''}, {"&#39;", '\''}, {"&amp;", '&'}};
  char *w = s;
  while (*s) {
    size_t i = 0;
    if (*s == '&')
      for (; i < 6; i++)
        if (!strncmp(s, r[i].from, strlen(r[i].from))) break;
    if (*s == '&' && i < 6) *w++ = r[i].to, s += strlen(r[i].from);
    else *w++ = *s++;
  }
  *w = 0;
}

/* A tag ends at the first '>' that follows a quote, slash or bare name: cheat names may contain '>' themselves. */
static const char *tag_end(const char *p, const char *lim) {
  bool attrs = false;
  for (; p < lim; p++) {
    if (*p == '=') attrs = true;
    if (*p != '>') continue;
    const char *q = p - 1;
    while (isspace((unsigned char)*q)) q--;
    if (!attrs || *q == '"' || *q == '\'' || (*q == '/' && (q[-1] == '"' || isspace((unsigned char)q[-1])))) return p;
  }
  return NULL;
}

/* Attribute values in real files contain stray quotes, so the closing one must be followed by another attribute or the tag's end. */
static char *attr(const char *tag, const char *end, const char *name) {
  size_t nl = strlen(name);
  for (const char *p = tag; p + nl + 2 < end; p++) {
    if (!isspace((unsigned char)*p) || strncmp(p + 1, name, nl) || p[nl + 1] != '=') continue;
    char q = p[nl + 2];
    if (q != '"' && q != '\'') continue;
    const char *v = p + nl + 3;
    for (const char *c = v; c < end; c++) {
      if (*c != q) continue;
      const char *n = c + 1;
      while (n < end && isspace((unsigned char)*n)) n++;
      const char *a = n;
      while (a < end && (isalnum((unsigned char)*a) || *a == ':' || *a == '_')) a++;
      if (n >= end || *n == '/' || *n == '?' || (a > n && n > c + 1 && a + 1 < end && *a == '=' && (a[1] == '"' || a[1] == '\''))) {
        char *s = xstrndup(v, (size_t)(c - v));
        unescape(s);
        return s;
      }
    }
  }
  return strdup("");
}

static const char *find_in(const char *p, const char *lim, const char *s) {
  size_t n = strlen(s);
  for (; p + n <= lim; p++)
    if (*p == *s && !memcmp(p, s, n)) return p;
  return NULL;
}

static char *child(const char *p, const char *lim, const char *tag) {
  char open[32], close[32];
  snprintf(open, sizeof open, "<%s>", tag);
  snprintf(close, sizeof close, "</%s>", tag);
  const char *a = find_in(p, lim, open);
  const char *b = a ? find_in(a, lim, close) : NULL;
  if (!b) return strdup("");
  a += strlen(open);
  char *s = xstrndup(a, (size_t)(b - a));
  char *e = s + strlen(s);
  while (e > s && isspace((unsigned char)e[-1])) *--e = 0;
  memmove(s, s + strspn(s, " \t\r\n"), strlen(s + strspn(s, " \t\r\n")) + 1);
  return s;
}

static int parse_xml(const char *x, Trainer *t, const char **err) {
  const char *lim = x + strlen(x);
  const char *tr = strstr(x, "<Trainer"), *te = tr ? tag_end(tr, lim) : NULL;
  if (!te) {
    *err = "bad_xml";
    return -1;
  }
  char *cusa = attr(tr, te, "Cusa"), *ver = attr(tr, te, "Version"), *proc = attr(tr, te, "Process");
  t->game = attr(tr, te, "Game");
  t->author = attr(tr, te, "Moder");
  find_title_id(cusa, t->tid);
  snprintf(t->ver, sizeof t->ver, "%s", ver);
  snprintf(t->process, sizeof t->process, "%s", proc);
  free(cusa), free(ver), free(proc);

  for (const char *p = te; (p = strstr(p, "<Cheat ")) != NULL;) {
    const char *e = tag_end(p, lim);
    if (!e) break;
    bool self = e[-1] == '/';
    /* An unclosed cheat must not swallow the next one. */
    const char *next = strstr(e, "<Cheat "), *close = self ? e : strstr(e, "</Cheat>");
    const char *body_end = close && (!next || close < next) ? close : next ? next : lim;
    Mod *m = add_mod(t);
    if (!m) break;
    m->name = attr(p, e, "Text");
    m->desc = attr(p, e, "Description");
    for (const char *l = e; !self && (l = find_in(l, body_end, "<Cheatline")) != NULL;) {
      const char *le = find_in(l, body_end, "</Cheatline>");
      const char *nl = find_in(l + 10, body_end, "<Cheatline");
      if (!le || (nl && nl < le)) {
        m->invalid = "bad_xml"; /* a missing line would leave the patch incomplete */
        break;
      }
      Entry *x1 = add_entry(m);
      if (!x1) break;
      char *off = child(l, le, "Offset"), *on = child(l, le, "ValueOn"), *orig = child(l, le, "ValueOff");
      char *exp = child(l, le, "Expected"), *sec = child(l, le, "Section"), *ab = child(l, le, "Absolute");
      char *mod = child(l, le, "ModuleName");
      set_entry(m, x1, off, on, orig, exp);
      x1->section = atoi(sec);
      x1->absolute = !strcasecmp(ab, "true") || !strcmp(ab, "1");
      snprintf(x1->module, sizeof x1->module, "%s", mod);
      free(off), free(on), free(orig), free(exp), free(sec), free(ab), free(mod);
      l = le;
    }
    p = body_end;
  }
  return 0;
}

static char *mc4_plain(const char *data, size_t len) {
  size_t n = 0;
  uint8_t *b = b64_decode(data, len, &n);
  if (!b || n < 16 || n % 16) {
    free(b);
    return NULL;
  }
  struct AES_ctx ctx;
  AES_init_ctx_iv(&ctx, MC4_KEY, MC4_IV);
  AES_CBC_decrypt_buffer(&ctx, b, n);
  uint8_t pad = b[n - 1];
  if (pad >= 1 && pad <= 16) n -= pad;
  char *s = xstrndup((char *)b, n);
  free(b);
  return s;
}

/* Some PS4 trainers are UTF-16 with a byte order mark. */
static char *from_utf16(const char *d, size_t len) {
  const uint8_t *p = (const uint8_t *)d + 2;
  bool be = (uint8_t)d[0] == 0xFE;
  char *out = xcalloc(len / 2 * 3 + 4, 1), *o = out;
  for (size_t i = 0; i + 1 < len - 2; i += 2) {
    uint32_t c = be ? (uint32_t)p[i] << 8 | p[i + 1] : (uint32_t)p[i + 1] << 8 | p[i];
    if (c >= 0xD800 && c < 0xE000) c = '?'; /* shortcut: no characters outside the basic plane, add pairs if a trainer needs them */
    if (c < 0x80) *o++ = (char)c;
    else if (c < 0x800) *o++ = (char)(0xC0 | c >> 6), *o++ = (char)(0x80 | (c & 63));
    else *o++ = (char)(0xE0 | c >> 12), *o++ = (char)(0x80 | (c >> 6 & 63)), *o++ = (char)(0x80 | (c & 63));
  }
  return out;
}

int trainer_parse(const char *data, size_t len, const char *ext, Trainer *t, const char **err) {
  memset(t, 0, sizeof *t);
  *err = "unsupported_format";
  if (!ext) return -1;
  int rc = -1;
  if (len >= 3 && !memcmp(data, "\xEF\xBB\xBF", 3)) data += 3, len -= 3;
  bool wide = len >= 4 && (!memcmp(data, "\xFF\xFE", 2) || !memcmp(data, "\xFE\xFF", 2));
  char *plain = wide ? from_utf16(data, len) : xstrndup(data, len); /* callers need not terminate their buffer */
  if (!strcmp(ext, "json")) {
    rc = parse_json(plain, t, err);
  } else {
    bool mc4 = !strcmp(ext, "mc4") && plain[strspn(plain, " \t\r\n?")] != '<';
    if (mc4) {
      char *d = mc4_plain(plain, len);
      free(plain);
      plain = d;
    }
    const char *x = plain;
    if (x && !strncmp(x, "\xEF\xBB\xBF", 3)) x += 3;
    if (x) x += strspn(x, " \t\r\n?"); /* some published files carry a byte order mark turned into "?" */
    if (x && !strncmp(x, "&lt;", 4)) unescape((char *)x); /* some trainers escape the whole document */
    if (!x || *x != '<') *err = mc4 ? "mc4_decrypt" : "bad_xml";
    else rc = parse_xml(x, t, err);
  }
  free(plain);
  if (rc == 0 && !t->n) *err = "no_cheats", rc = -1;
  if (rc) trainer_free(t);
  else finish(t);
  return rc;
}

/* ---------------------------------------------------------------- static analysis */
bool entry_is_cave(const Entry *e) {
  for (uint32_t i = 0; i < e->orig_len; i++)
    if (e->orig[i]) return false;
  return e->orig_len >= 4;
}

static bool same_space(const Entry *a, const Entry *b) {
  return a->section == b->section && a->absolute == b->absolute && !strcmp(a->module, b->module);
}

static uint64_t span(const Entry *e) { return e->on_len > e->orig_len ? e->on_len : e->orig_len; }

static bool overlap(const Entry *a, const Entry *b) {
  return same_space(a, b) && a->off < b->off + span(b) && b->off < a->off + span(a);
}

/* a's original bytes exist only after b was written: they equal what b puts there and not what the game has there. */
static bool entry_needs(const Entry *a, const Entry *b) {
  if (!a->orig_len || !same_space(a, b) || a->off < b->off || a->off + a->orig_len > b->off + b->on_len) return false;
  uint64_t d = a->off - b->off;
  if (memcmp(a->orig, b->on + d, a->orig_len)) return false;
  return d + a->orig_len > b->orig_len || memcmp(a->orig, b->orig + d, a->orig_len) != 0;
}

bool mod_requires(const Mod *a, const Mod *b) {
  if (a == b || a->invalid || b->invalid) return false;
  for (int i = 0; i < a->n; i++)
    for (int k = 0; k < b->n; k++)
      if (entry_needs(&a->e[i], &b->e[k])) return true;
  return false;
}

bool mod_conflicts(const Mod *a, const Mod *b) {
  if (a == b || !strcmp(a->id, b->id) || a->invalid || b->invalid) return false;
  for (int i = 0; i < a->n; i++)
    for (int k = 0; k < b->n; k++)
      if (overlap(&a->e[i], &b->e[k]) && !entry_needs(&a->e[i], &b->e[k]) && !entry_needs(&b->e[k], &a->e[i])) return true;
  return false;
}

const char *mod_category(const Mod *m) {
  /* First match wins, so the specific words come before the general ones. */
  static const struct { const char *cat, *words; } c[] = {
      {"master", "master code|mastercode|master|must be on|主代码"},
      {"damage", "one hit|one-hit|1 hit|1-hit|damage|ohk|kill|一击|伤害"},
      {"health", "health|hp|god mode|godmode|invinc|no damage|life|lives|生命|无敌"},
      {"stamina", "stamina|energy|耐力"},
      {"mana", "mana|magic| mp|魔"},
      {"ammo", "ammo|reload|bullet|grenade|clip|弹"},
      {"money", "money|gold|cash|credit|currency|coin|gil|purchase|shop|price|金钱|货币"},
      {"xp", "xp|exp|level|skill|perk|attribute|point|ability|经验|点数|等级"},
      {"cooldown", "cooldown|cool down|recharge|timer|冷却"},
      {"items", "item|resource|craft|material|consumable|medkit|potion|inventory|weight|物品|材料"},
      {"movement", "speed|jump|stealth|fly|walk|速度|跳"}};
  char low[256];
  size_t n = 0;
  for (const char *p = m->name; *p && n < sizeof low - 1; p++) low[n++] = (char)tolower((unsigned char)*p);
  low[n] = 0;
  for (size_t i = 0; i < sizeof c / sizeof *c; i++) {
    char w[160], *save = NULL;
    snprintf(w, sizeof w, "%s", c[i].words);
    for (char *k = strtok_r(w, "|", &save); k; k = strtok_r(NULL, "|", &save)) {
      const char *hit = strstr(low, k);
      /* Short words must start on a word boundary ("hp", "xp", "exp"). */
      if (hit && (strlen(k) > 3 || (unsigned char)k[0] > 127 || hit == low || !isalpha((unsigned char)hit[-1]))) return c[i].cat;
    }
  }
  return "other";
}
