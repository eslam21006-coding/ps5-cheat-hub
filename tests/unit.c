/* Parser and analysis tests. Arguments: directories with real definition files; each must parse or be refused, never crash. */
#include "../src/common.h"
#include <assert.h>
#include <dirent.h>
#include <sys/stat.h>

static int nfile, nbad, nmod, ninvalid, ndep, ncon;

static void one(const char *path) {
  const char *ext = cheat_ext(path), *err;
  char *b;
  size_t n;
  Trainer t;
  if (!ext || strstr(path, "manifest.json") || strstr(path, "title.json") || read_file(path, 8u << 20, &b, &n)) return;
  nfile++;
  if (trainer_parse(b, n, ext, &t, &err)) {
    nbad++;
    printf("  refused %-12s %s\n", err, strrchr(path, '/') + 1);
  } else {
    for (int i = 0; i < t.n; i++) {
      nmod++;
      if (t.mods[i].invalid) ninvalid++;
      for (int k = 0; k < t.n && t.n < 120; k++) ndep += mod_requires(&t.mods[i], &t.mods[k]), ncon += mod_conflicts(&t.mods[i], &t.mods[k]);
    }
    trainer_free(&t);
  }
  for (size_t cut = 0; cut < n; cut += n / 7 + 1) { /* damaged copies */
    char *d = xstrndup(b, cut);
    if (!trainer_parse(d, cut, ext, &t, &err)) trainer_free(&t);
    free(d);
  }
  free(b);
}

static void walk(const char *dir) {
  DIR *d = opendir(dir);
  struct dirent *e;
  while (d && (e = readdir(d))) {
    char p[1024];
    struct stat st;
    snprintf(p, sizeof p, "%s/%s", dir, e->d_name);
    if (e->d_name[0] == '.' || stat(p, &st)) continue;
    if (S_ISDIR(st.st_mode)) walk(p);
    else one(p);
  }
  if (d) closedir(d);
}

static Trainer parse(const char *s, const char *ext) {
  Trainer t;
  const char *err;
  int rc = trainer_parse(s, strlen(s), ext, &t, &err);
  assert(rc == 0);
  return t;
}

/* unit --originals <files>: prints "<offset> <original bytes>" of every non-cave entry, to lay out a fake game's memory */
static int originals(int c, char **v) {
  for (int i = 2; i < c; i++) {
    char *b;
    size_t n;
    const char *err;
    Trainer t;
    if (read_file(v[i], 4u << 20, &b, &n) || trainer_parse(b, n, cheat_ext(v[i]), &t, &err)) return 1;
    for (int m = 0; m < t.n; m++)
      for (int k = 0; k < t.mods[m].n; k++) {
        const Entry *e = &t.mods[m].e[k];
        if (!e->orig_len || entry_is_cave(e)) continue;
        printf("%llx ", (unsigned long long)e->off);
        for (int x = 0; x < (int)e->orig_len; x++) printf("%02x", e->orig[x]);
        puts("");
      }
    trainer_free(&t);
    free(b);
  }
  return 0;
}

int main(int c, char **v) {
  if (c > 1 && !strcmp(v[1], "--originals")) return originals(c, v);
  char h[41], ver[24], tid[10];
  git_blob_sha("hello\n", 6, h);
  assert(!strcmp(h, "ce013625030ba8dba906f756967f9e9ca394464a")); /* git hash-object */
  assert(!ver_cmp("01.07", "1.7") && !ver_cmp("02.120.000", "2.120") && ver_cmp("02.12", "02.120") < 0 && ver_cmp("1.1", "1.0.9") > 0);
  assert(ver_from_name("PPSA03974_02.120.000_02112590.mc4", ver) && !strcmp(ver, "02.120.000"));
  assert(!ver_from_name("PPSA03974.mc4", ver) && find_title_id("xx-CUSA00004_1", tid) && !strcmp(tid, "CUSA00004"));

  /* Stray quotes, raw &, names with >, Arabic text, missing attributes. */
  Trainer t = parse("?<?xml version=\"1.0\"?><Trainer Game=\"A & B\" Moder=\"me\" Cusa=\"PPSA00001\" Version=\"01.000.000\" Process=\"eboot.bin\">"
                    "<Cheat Text=\"HP > 50 & \"more\" &amp; ok\" Description=\"\"><Cheatline><Offset>1000</Offset><Section>0</Section>"
                    "<ValueOn>E9-FB-0F-00-00</ValueOn><ValueOff>83-2F-05-90-90</ValueOff></Cheatline></Cheat>"
                    "<Cheat Text=\"broken\"><Cheatline><Offset>zz</Offset><ValueOn>90</ValueOn></Cheatline></Cheat>"
                    "<Cheat Text=\"unclosed\"><Cheatline><Offset>10</Offset><ValueOn>90</ValueOn>"
                    "<Cheat Text=\"last\"><Cheatline><Offset>20</Offset><ValueOn>90</ValueOn><ValueOff>91</ValueOff></Cheatline></Cheat></Trainer>", "shn");
  assert(t.n == 4 && !strcmp(t.mods[0].name, "HP > 50 & \"more\" & ok") && !strcmp(t.game, "A & B"));
  assert(!t.mods[0].invalid && t.mods[0].e[0].off == 0x1000 && t.mods[0].e[0].on_len == 5);
  assert(t.mods[1].invalid && t.mods[2].invalid && !t.mods[3].invalid);
  trainer_free(&t);

  const char *u8 = "<Trainer Cusa=\"CUSA00001\"><Cheat Text=\"caf\xC3\xA9\"><Cheatline><Offset>1</Offset><ValueOn>90</ValueOn></Cheatline></Cheat></Trainer>";
  char u16[600] = "\xFF\xFE";
  size_t un = 2;
  for (const char *q = u8; *q; un += 2)
    if ((uint8_t)*q == 0xC3) u16[un] = (char)0xE9, q += 2;
    else u16[un] = *q++;
  const char *e16;
  assert(trainer_parse(u16, un, "shn", &t, &e16) == 0 && !strcmp(t.mods[0].name, "caf\xC3\xA9"));
  trainer_free(&t);
  for (size_t i = 0; i < 12; i++) assert(trainer_parse(u16, i, "shn", &t, &e16));

  /* Dependency and conflict from bytes alone: the Cyberpunk 2077 02.120.000 situation. */
  t = parse("{\"id\":\"PPSA00001\",\"version\":\"1.0\",\"mods\":["
            "{\"name\":\"Mastercode\",\"memory\":[{\"offset\":\"1000\",\"on\":\"E9FB0F0000\",\"off\":\"832F059090\"},{\"offset\":\"2000\",\"on\":\"9090832F05E9FBEFFFFF\",\"off\":\"00000000000000000000\"}]},"
            "{\"name\":\"Infinite Health\",\"memory\":[{\"offset\":\"2000\",\"on\":\"EB03\",\"off\":\"9090\"}]},"
            "{\"name\":\"Other trainer health\",\"memory\":[{\"offset\":\"1000\",\"on\":\"E9FB1F0000\",\"off\":\"832F059090\"}]},"
            "{\"name\":\"Unrelated\",\"memory\":[{\"offset\":\"5000\",\"section\":\"3\",\"on\":\"90\",\"off\":\"90\"}]}]}", "json");
  Mod *m = t.mods;
  assert(mod_requires(&m[1], &m[0]) && !mod_requires(&m[0], &m[1]) && !mod_conflicts(&m[0], &m[1]));
  assert(mod_conflicts(&m[0], &m[2]) && mod_conflicts(&m[2], &m[0]) && !mod_conflicts(&m[0], &m[3]));
  assert(entry_is_cave(&m[0].e[1]) && !entry_is_cave(&m[0].e[0]) && m[3].e[0].orig_len == 0 && m[3].e[0].section == 3);
  assert(!strcmp(mod_category(&m[0]), "master") && !strcmp(mod_category(&m[1]), "health"));
  trainer_free(&t);

  const char *err, *bad[] = {"", "{", "[]", "{\"mods\":[]}", "{\"mods\":[1,null]}", "{\"mods\":[{\"memory\":[{\"offset\":5}]}]}"};
  for (int i = 0; i < 6; i++)
    if (!trainer_parse(bad[i], strlen(bad[i]), "json", &t, &err)) {
      for (int k = 0; k < t.n; k++) assert(t.mods[k].invalid);
      trainer_free(&t);
    }
  assert(trainer_parse("AAAA", 4, "mc4", &t, &err) && !strcmp(err, "mc4_decrypt"));
  assert(trainer_parse("x", 1, NULL, &t, &err) && !strcmp(err, "unsupported_format"));

  for (int i = 1; i < c; i++) walk(v[i]);
  printf("unit tests passed; real files: %d, refused: %d, cheats: %d, unusable: %d, dependencies: %d, conflicts: %d\n", nfile, nbad, nmod, ninvalid, ndep, ncon);
  return 0;
}
