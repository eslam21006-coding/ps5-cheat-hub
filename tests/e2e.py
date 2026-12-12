"""End-to-end tests: the real service (Linux build) against a real process running machine code, and a local stand-in for GitHub.
usage: python3 -I tests/e2e.py <build dir> [kylin PPSA03974 json] [HEN-Cheats-Collection checkout]"""
import hashlib, http.client, http.server, io, json, os, shutil, subprocess, sys, tempfile, threading, time, urllib.parse, zipfile

BUILD = os.path.abspath(sys.argv[1])
PORT, MIRROR = 19797, 19798
ROOT = tempfile.mkdtemp(prefix="chub-root-")
DATA = tempfile.mkdtemp(prefix="chub-data-")
LIE = os.path.join(ROOT, "lie")
checks = 0


def ok(cond, what, info=""):
    global checks
    checks += 1
    print(("  ok   " if cond else "  FAIL ") + what + ("" if cond else f"  <- {info}"))
    if not cond:
        stop()
        sys.exit(1)


def call(method, path, body=None, headers=None, host="127.0.0.1", raw=False):
    c = http.client.HTTPConnection(host, PORT, timeout=60)
    h = {"X-CheatHub": "1"} if method == "POST" else {}
    h.update(headers or {})
    c.request(method, path, body if isinstance(body, (bytes, type(None))) else json.dumps(body), h)
    r = c.getresponse()
    d = r.read()
    if raw:
        return r, d
    return json.loads(d)


get = lambda p: call("GET", "/api/" + p)
post = lambda p, b=None: call("POST", "/api/" + p, b or {})


# ---- stand-in for GitHub
REPO = {}  # path -> bytes
HITS = []
sha = lambda b: hashlib.sha1(b"blob %d\0" % len(b) + b).hexdigest()
BROKEN = set()


class Mirror(http.server.BaseHTTPRequestHandler):
    def log_message(self, *a): pass

    def do_GET(self):
        HITS.append(self.path)
        p = self.path
        if "down" in BROKEN:
            return self.send_error(503)
        if p.startswith("/api.github.com/"):
            if "limit" in BROKEN:
                return self.send_error(403)
            if "/releases/latest" in p:
                d = json.dumps({"tag_name": "v9.9.0", "body": "notes", "html_url": "https://github.com/a/b"}).encode()
            else:
                d = json.dumps({"truncated": False, "tree": [{"path": k, "type": "blob", "sha": sha(v), "size": len(v)} for k, v in sorted(REPO.items())]}).encode()
        elif p.startswith("/codeload.github.com/"):
            b = io.BytesIO()
            with zipfile.ZipFile(b, "w", zipfile.ZIP_DEFLATED) as z:
                for k, v in sorted(REPO.items()):
                    z.writestr("repo-main/" + k, v)
            d = b.getvalue()
        else:
            k = urllib.parse.unquote(p.split("/", 5)[5])
            if k not in REPO:
                return self.send_error(404)
            d = REPO[k] + (b"x" if "tamper" in BROKEN else b"")
        self.send_response(200)
        self.send_header("Content-Length", str(len(d)))
        self.end_headers()
        self.wfile.write(d)


# ---- processes
hub = game = None


def start_hub(**env):
    global hub
    e = dict(os.environ, CH_ROOT=ROOT, CH_DATA=DATA, CH_PORT=str(PORT), CH_MIRROR=f"http://127.0.0.1:{MIRROR}", CH_LIE=LIE, **env)
    hub = subprocess.Popen([BUILD + "/cheathub-host"], env=e, stdout=open(DATA + "/stdout.txt", "a"), stderr=subprocess.STDOUT)
    for _ in range(100):
        try:
            return get("status")
        except OSError:
            time.sleep(0.1)
    ok(False, "service starts", open(DATA + "/stdout.txt").read()[-3000:])


def start_game(tid="PPSA00001", ver="01.000.000", spec=""):
    global game
    stop_game()
    open(ROOT + "/spec", "w").write(spec)
    game = subprocess.Popen([BUILD + "/fakegame", ROOT, tid, ver, ROOT + "/spec"])
    for _ in range(100):
        if os.path.exists(ROOT + "/running.json") and json.load(open(ROOT + "/running.json"))["pid"] == game.pid:
            return
        time.sleep(0.05)
    ok(False, "fake game starts")


def stop_game():
    global game
    if game:
        game.kill()
        game.wait()
        game = None


def stop():
    stop_game()
    if hub:
        hub.terminate()
        hub.wait()


def health():
    for _ in range(50):
        try:
            return int(open(ROOT + "/health").read())
        except (OSError, ValueError):
            time.sleep(0.01)


def losing():
    a = health()
    time.sleep(0.3)
    return health() < a


def mem(off, n):
    r = json.load(open(ROOT + "/running.json"))
    with open(f"/proc/{r['pid']}/mem", "rb") as f:
        f.seek(int(r["base"], 16) + off)
        return f.read(n).hex()


def write(path, data):
    p = ROOT + path
    os.makedirs(os.path.dirname(p), exist_ok=True)
    open(p, "wb").write(data if isinstance(data, bytes) else data.encode())


def ps5_param(tid, ver, name, cat=0, region="UP"):
    return json.dumps({"titleId": tid, "contentVersion": ver, "contentId": f"{region}0001-{tid}_00-GAME000000000000", "applicationCategoryType": cat,
                       "localizedParameters": {"defaultLanguage": "en-US", "en-US": {"titleName": name}}})


def sfo(**kv):
    import struct
    keys, vals, idx = b"", b"", b""
    for k, v in sorted(kv.items()):
        b = v.encode() + b"\0"
        idx += struct.pack("<HHIII", len(keys), 0x0204, len(b), len(b), len(vals))
        keys += k.encode() + b"\0"
        vals += b
    ko = 20 + len(idx)
    return struct.pack("<4sIIII", b"\0PSF", 0x101, ko, ko + len(keys), len(kv)) + idx + keys + vals


def mod(name, *entries, **kw):
    return dict(name=name, memory=[dict(zip(("offset", "on", "off"), e[:3]), **(e[3] if len(e) > 3 else {})) for e in entries], **kw)


HOOK = ("1000", "E9FB0F0000", "832F059090")
TRAINER = {"name": "Test Game", "id": "PPSA00001", "version": "01.000.000", "process": "eboot.bin", "credits": ["tester"], "mods": [
    # The jump is listed first on purpose: written in file order it would send the game into empty memory.
    mod("Mastercode (Must Be On)", HOOK, ("2000", "9090832F05E9FBEFFFFF", "00" * 10)),
    mod("Infinite Health", ("2000", "EB03", "9090")),
    mod("Direct no damage", ("1000", "9090909090", "832F059090")),
    mod("Wrong bytes", ("3000", "90909090", "11223344")),
    mod("Half wrong", ("4000", "9090", "0000"), ("3000", "90909090", "11223344")),
    mod("Set money", ("5000", "FFFF0000", "FFFF0000"), type="button"),
    mod("Module cheat", ("10", "9090", "0000", {"module_name": "missing.prx"})),
    mod("In a module", ("20", "CAFE", "0000", {"module_name": "game.prx"})),
    mod("No entries"),
    mod("Broken base (Must Be On)", ("8000", "E9AAAAAAAA", "832F059091"), ("9000", "9090AABBCCDDEEFF", "00" * 8)),
    mod("On a broken base", ("9000", "EB05", "9090")),
    mod("Max XP", ("6000", "90909090", "AABBCCDD")),
]}


def cheat(name, tid="PPSA00001"):
    for c in get("game?tid=" + tid)["cheats"]:
        if c["name"] == name:
            return c
    raise KeyError(name)


def toggle(name, on=True, tid="PPSA00001", **kw):
    return post("cheat", dict(tid=tid, id=cheat(name, tid)["id"], on=on, **kw))


def update(mode, tid=""):
    r = post("update", dict(mode=mode, tid=tid))
    if not r["ok"]:
        return r
    for _ in range(1200):
        s = get("status")["update"]
        if not s["running"]:
            return s
        time.sleep(0.05)
    ok(False, "update finishes")


# ---- tests
def test_games():
    print("game detection")
    write("/user/app/PPSA00001/app.pkg", "x")
    write("/user/appmeta/PPSA00001/param.json", ps5_param("PPSA00001", "01.000.000", "Test Game"))
    write("/user/appmeta/PPSA00001/icon0.png", b"\x89PNG")
    write("/mnt/ext1/user/app/PPSA00002/app.pkg", "x")
    write("/user/appmeta/PPSA00002/param.json", ps5_param("PPSA00002", "02.120.000", "M2 Game", region="EP"))
    write("/mnt/ext0/user/app/CUSA00003/app.pkg", "x")
    write("/user/app/CUSA00003/sce_sys/param.sfo", sfo(TITLE="Old Game", APP_VER="01.00", CATEGORY="gd", CONTENT_ID="JP0001-CUSA00003_00-A"))
    write("/user/patch/CUSA00003/sce_sys/param.sfo", sfo(TITLE="Old Game", APP_VER="01.07", CATEGORY="gp", CONTENT_ID="JP0001-CUSA00003_00-A"))
    write("/user/app/PPSA00004/mount.lnk", "/mnt/shadowmnt/x\n")
    write("/user/app/PPSA00004/mount_img.lnk", "/mnt/usb0/images/PPSA00004.ffpfsc\n")
    write("/user/appmeta/PPSA00004/param.json", ps5_param("PPSA00004", "01.003.000", "Mounted Game"))
    write("/user/app/PPSA00005/mount.lnk", "/data/homebrew/PPSA00005-app\n")
    write("/system_ex/app/PPSA00005/sce_sys/param.json", ps5_param("PPSA00005", "01.004.000", "Folder Game"))
    write("/user/app/TILE00001/sce_sys/param.json", ps5_param("TILE00001", "01.00", "Some tile", cat=65536))
    write("/mnt/usb1/homebrew/PPSA00006-app/sce_sys/param.json", ps5_param("PPSA00006", "01.000.000", "Loose Folder"))
    write("/mnt/usb1/PPSA00007.exfat", "x")
    write("/mnt/usb1/holiday.jpg", "x")
    before = {p: os.stat(p).st_mtime_ns for d, _, f in os.walk(ROOT) for p in (os.path.join(d, x) for x in f)}
    g = {x["id"]: x for x in get("games?refresh=1")}
    ok(set(g) == {"PPSA00001", "PPSA00002", "CUSA00003", "PPSA00004", "PPSA00005", "PPSA00006", "PPSA00007"}, "finds games in every storage, skips tiles and other files", set(g))
    ok((g["PPSA00001"]["location"], g["PPSA00001"]["format"], g["PPSA00001"]["name"]) == ("internal", "pkg", "Test Game"), "internal package")
    ok((g["PPSA00002"]["location"], g["PPSA00002"]["region"], g["PPSA00002"]["version"]) == ("m2", "EU", "02.120.000"), "M.2 package")
    ok((g["CUSA00003"]["location"], g["CUSA00003"]["platform"], g["CUSA00003"]["version"], g["CUSA00003"]["region"]) == ("usb", "PS4", "01.07", "JP"), "PS4 game on USB, update version wins", g["CUSA00003"])
    ok((g["PPSA00004"]["location"], g["PPSA00004"]["format"], g["PPSA00004"]["installed"]) == ("usb", "ffpfsc", True), "mounted compressed image")
    ok((g["PPSA00005"]["format"], g["PPSA00005"]["name"]) == ("folder", "Folder Game"), "mounted folder")
    ok((g["PPSA00006"]["installed"], g["PPSA00006"]["name"], g["PPSA00007"]["format"]) == (False, "Loose Folder", "exfat"), "games not yet mounted")
    after = {p: os.stat(p).st_mtime_ns for d, _, f in os.walk(ROOT) for p in (os.path.join(d, x) for x in f)}
    ok(before == after, "no file in any game folder was changed")
    r, _ = call("GET", "/api/cover?tid=PPSA00001", raw=True)
    ok(r.status == 200 and r.headers["Content-Type"] == "image/png", "cover")
    r, _ = call("GET", "/api/cover?tid=../../../etc", raw=True)
    ok(r.status == 404, "cover path cannot be steered")


def test_updates():
    print("database updates")
    t2 = dict(TRAINER, id="PPSA00002", version="02.120.000", name="M2 Game")
    REPO.clear()
    REPO.update({"cheats/json/PPSA00001_01.000.000.json": json.dumps(TRAINER).encode(), "cheats/json/PPSA00001_01.000.000.shn": b"duplicate twin",
                 "cheats/json/PPSA00002_02.120.000.json": json.dumps(t2).encode(), "cheats/json/PPSA09999_01.000.000.json": json.dumps(dict(TRAINER, id="PPSA09999", name="Not here")).encode(),
                 "cheats/PPSA00000_00.000.000.json": json.dumps(dict(TRAINER, id="PPSA00000")).encode(), "cheats/json/PPSA00001_99.json": b"not json",
                 "README.md": b"x", "other/PPSA00001_01.json": b"{}"})
    src = [dict(id="one", name="One", repo="a/one", branch="main", path="cheats/", enabled=True)]
    ok(post("sources", dict(list=src))["ok"], "custom source list accepted")
    for bad in (dict(id="../x"), dict(repo="a/../b"), dict(id="import"), dict(branch="")):
        ok(not post("sources", dict(list=[dict(src[0], **bad)]))["ok"], f"unsafe source refused: {bad}")
    s = update("title", "PPSA00001")
    ok(s["result"] == "ok" and s["count"].get("added") == 1 and s["added"][0]["info"] == "Test Game", "one title", s)
    ok([x["info"] for x in s["rejected"]] == ["bad_json"], "broken file is refused with a reason", s)
    s = update("installed")
    ok(s["count"].get("added") == 1 and not any("PPSA09999" in h for h in HITS), "installed games only: nothing else is downloaded", s)
    HITS.clear()
    s = update("installed")
    ok("count" not in s or not s["count"].get("added"), "second run has nothing to do")
    ok(len(HITS) == 1, "second run downloads only the listing", HITS)
    s = update("all")
    ok(s["count"]["added"] == 1, "everything", s)
    ok(get("status")["updated"]["any"] > 0, "date of the last successful update is kept")

    BROKEN.add("tamper")
    REPO["cheats/json/PPSA00001_01.000.000.json"] += b" "
    s = update("installed")
    ok(s["rejected"][0]["info"] == "checksum_mismatch", "altered download is refused", s)
    ok(cheat("Infinite Health")["name"], "and the old definition stays")
    BROKEN.clear()
    for b, why in (("down", "server_error"), ("limit", "rate_limited")):
        BROKEN.add(b)
        s = update("installed")
        ok(s["result"] == "failed" and s["sources"][0]["info"] == why, f"repository problem reported: {why}", s)
        BROKEN.clear()
    open(ROOT + "/dnsblocked", "w").close()
    ok(update("installed")["sources"][0]["info"] == "no_connection", "blocked connection is reported")
    post("settings", dict(compatDownloads=True))
    ok(update("installed")["result"] == "ok", "compatible downloads get past it")
    post("settings", dict(compatDownloads=False))
    os.remove(ROOT + "/dnsblocked")
    ok(get("status")["db"]["files"] == 3, "database unharmed by failed updates", get("status")["db"])

    for i in range(120):
        REPO[f"cheats/bulk/PPSA1{i:04d}_01.000.000.json"] = json.dumps(dict(TRAINER, id=f"PPSA1{i:04d}", name=f"Bulk {i}")).encode()
    HITS.clear()
    s = update("all")
    ok(s["count"]["added"] == 120 and len(HITS) <= 3, "large update uses one archive", (s["count"], len(HITS)))
    fav = cheat("Infinite Health")["id"]
    post("fav", dict(tid="PPSA00001", id=fav, on=True))
    slim = dict(TRAINER, mods=[m for m in TRAINER["mods"] if m["name"] != "Infinite Health"])
    REPO["cheats/json/PPSA00001_01.000.000.json"] = json.dumps(slim).encode()
    s = update("installed")
    ok(s["count"]["updated"] == 1 and cheat("Infinite Health")["fav"], "an update that drops a cheat in use keeps the old copy", s)
    REPO["cheats/json/PPSA00001_01.000.000.json"] = json.dumps(TRAINER).encode()
    update("installed")
    post("settings", dict(appRepo="a/b"))
    a = get("appupdate")
    ok(a["newer"] and a["available"] == "v9.9.0" and a["notes"] == "notes", "new app version is reported, not installed", a)


def test_engine():
    print("engine")
    spec = "6000 AABBCCDD\n5000 01000000\n"
    stop_game()
    r = toggle("Infinite Health")
    ok(r["reason"] == "game_not_running", "game not running", r)
    start_game(spec=spec)
    ok(losing(), "the game's own code runs and the player loses health")
    g = get("game?tid=PPSA00001")
    ok(g["live"] and g["version"] == "01.000.000", "live view")
    c = cheat("Infinite Health")
    ok(c["requires"] == ["Mastercode (Must Be On)"] and c["state"] == "off", "dependency found from the bytes", c)
    ok("Direct no damage" in cheat("Mastercode (Must Be On)")["conflicts"], "conflict found from the bytes")
    ok(cheat("Max XP")["compat"] == "verified" and cheat("Wrong bytes")["compat"] == "incompatible" and cheat("Wrong bytes")["why"] == "bytes_differ", "compatibility comes from the game's memory")
    c = cheat("On a broken base")
    ok(c["requires"] and c["compat"] == "incompatible", "a cheat is never rated better than the one it is built on", c)
    toggle("Direct no damage")
    r = toggle("Infinite Health")
    ok(r["reason"] == "conflict" and r["detail"] == "Direct no damage", "a conflict in the base cheat names the rival", r)
    toggle("Direct no damage", False)
    r = toggle("Infinite Health")
    ok(r["ok"] and r["also"] == ["Mastercode (Must Be On)"], "switching on also switches on what it needs", r)
    ok(not losing() and game.poll() is None, "health no longer drops and the game still runs")
    ok(mem(0x1000, 5) == "e9fb0f0000" and mem(0x2000, 2) == "eb03", "memory is as intended")
    r = toggle("Direct no damage")
    ok(r["reason"] == "conflict" and r["detail"] == "Mastercode (Must Be On)", "conflicting cheat refused by name", r)
    r = toggle("Mastercode (Must Be On)", False)
    ok(r["ok"] and r["also"] == ["Infinite Health"], "switching off the base switches off what depends on it", r)
    ok(mem(0x1000, 5) == "832f059090" and mem(0x2000, 10) == "00" * 10 and losing(), "every original byte is back")

    ok(toggle("Infinite Health")["ok"], "on again")
    ok(toggle("Infinite Health", False)["ok"] and mem(0x2000, 2) == "9090" and losing(), "only the dependent cheat off")
    toggle("Mastercode (Must Be On)", False)
    r = toggle("Half wrong")
    ok(r["reason"] == "bytes_differ" and mem(0x4000, 2) == "0000" and "patch 2/2" in r["detail"], "one wrong patch: nothing is written", r)
    ok(toggle("Module cheat")["reason"] == "module_not_loaded", "module not loaded")
    ok(toggle("In a module")["ok"] and mem(0x8000020, 2) == "cafe", "module-relative patch")
    ok(toggle("No entries")["reason"] == "invalid_definition", "invalid definition")
    ok(toggle("Set money")["ok"] and mem(0x5000, 4) == "ffff0000", "one-time value")
    ok(toggle("Set money", False)["ok"] and mem(0x5000, 4) == "01000000", "its previous value comes back")
    ok(post("cheat", dict(tid="PPSA00002", id="0" * 12, on=True))["reason"] == "other_game_running", "never touches another game's definitions")

    open(LIE, "w").close()
    r = toggle("Max XP")
    os.unlink(LIE)
    ok(r["reason"] == "verify_failed" and mem(0x6000, 4) == "aabbccdd", "a write that did not take effect is caught", r)
    ok(toggle("Max XP")["reason"] == "failed_before", "and not tried again in this session")

    toggle("Infinite Health")
    r = post("alloff")
    ok(r["ok"] and mem(0x1000, 5) == "832f059090" and mem(0x8000020, 2) == "0000" and losing(), "all off restores everything", r)

    toggle("Infinite Health")
    toggle("Set money")
    ok(post("preset", dict(tid="PPSA00001", name="My set", action="save"))["ok"], "preset saved")
    hub.kill()
    hub.wait()
    start_hub()
    ok(cheat("Infinite Health")["state"] == "on" and not losing(), "service restarted: cheats are still recognised")
    ok(toggle("Set money", False)["ok"] and mem(0x5000, 4) == "01000000", "originals survive a crash of the service")
    ok(post("alloff")["ok"] and losing(), "all off after the restart")
    ok(post("preset", dict(tid="PPSA00001", name="My set", action="apply"))["ok"] and not losing(), "preset applied")

    start_game(spec=spec)
    time.sleep(5)
    ok(losing() and cheat("Infinite Health")["state"] == "off", "game restarted: cheats are off until asked for")
    start_game(ver="01.001.000", spec=spec)
    time.sleep(3)
    c = cheat("Max XP")
    ok(c["compat"] == "incompatible" and c["why"] == "version_mismatch" and toggle("Max XP")["reason"] == "version_mismatch", "another version with too little evidence is refused", c)
    imp = dict(TRAINER, mods=[mod("Long match", ("7000", "90" * 12, "0102030405060708090A0B0C"))])
    r = call("POST", "/api/import?name=PPSA00001_01.000.000_long.json", json.dumps(imp).encode())
    ok(r["ok"] and r["added"] == 1, "manual import", r)
    start_game(ver="01.001.000", spec="7000 0102030405060708090A0B0C\n")
    time.sleep(3)
    ok(cheat("Long match")["compat"] == "potential" and toggle("Long match")["reason"] == "needs_confirmation", "another version whose bytes all match needs a confirmation")
    ok(toggle("Long match", confirm=True)["ok"] and mem(0x7000, 2) == "9090", "and works once confirmed")
    stop_game()
    time.sleep(8)
    start_game(ver="01.001.000", spec="7000 0102030405060708090A0B0C\n")
    time.sleep(3)
    ok(cheat("Long match")["suspect"], "cheats active right before the game died are marked")


def test_auto():
    print("automatic activation")
    start_game(spec="6000 AABBCCDD\n")
    time.sleep(3)
    ok(toggle("Infinite Health")["ok"], "on")
    time.sleep(64)
    ok(cheat("Infinite Health")["worked"] and not cheat("Infinite Health")["suspect"], "marked as working after a minute")
    start_game(spec="6000 AABBCCDD\n")
    time.sleep(25)
    ok(losing(), "off by default: nothing is applied on its own")
    post("settings", dict(auto=True))
    post("auto", dict(tid="PPSA00001", on=True))
    start_game(spec="6000 AABBCCDD\n")
    time.sleep(27)
    ok(not losing() and cheat("Max XP")["state"] == "off", "when enabled, cheats that worked here return by themselves and no others")
    post("settings", dict(auto=False))
    post("alloff")


def test_import():
    print("import")
    b = io.BytesIO()
    with zipfile.ZipFile(b, "w") as z:
        z.writestr("a/PPSA00008_01.000.000.json", json.dumps(dict(TRAINER, id="PPSA00008")))
        z.writestr("../../evil_PPSA00008_01.json", json.dumps(TRAINER))
        z.writestr("b/broken_PPSA00008_01.00.shn", "nothing")
        z.writestr("notes.txt", "x")
        z.writestr("PPSA00008/manifest.json", '{"files":[]}')
    r = call("POST", "/api/import?name=pack.zip", b.getvalue())
    ok(r["ok"] and r["added"] == 2 and [x["reason"] for x in r["rejected"]] == ["bad_xml"], "ZIP import", r)
    ok(not any("evil" in x for x in os.listdir(os.path.dirname(DATA))), "names cannot escape the database folder")
    ok(call("POST", "/api/import?name=x.exe", b"MZ")["reason"] == "unsupported_format", "unknown format refused")
    ok(call("POST", "/api/import?name=x.zip", b"PKnope")["reason"] == "bad_zip", "damaged ZIP refused")
    ok(post("importusb")["reason"] == "usb_nothing_found", "USB without files")
    write("/mnt/usb0/cheathub/CUSA00003_01.07.json", json.dumps(dict(TRAINER, id="CUSA00003", version="01.07")))
    ok(post("importusb")["added"] == 1, "USB import")


def test_icon():
    print("home screen icon on new firmware")
    log = lambda: open(DATA + "/stdout.txt").read()
    ok("open page http://127.0.0.1" in log(), "without an icon the page opens by itself")
    ok(post("tile", dict(all=True))["reason"] == "tile_none", "other titles are never registered again")
    ok("InstallAll(" not in open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "../src/plat_ps5.c")).read(), "the all-titles call is not in the program")
    page = call("GET", "/", raw=True)[1].decode()
    url = page.split('rel="icon" href="')[1].split('"')[0]
    r, pic = call("GET", url, raw=True)
    ok(pic[:4] == b"\x89PNG" and r.getheader("Cache-Control") == "no-cache", "a new picture shows right after an update")
    ok(page.count(url) == 2 and url in call("GET", "/cheathub.appcache", raw=True)[1].decode().split("\n"), "page and offline copy use the same picture address")


def test_access():
    print("access control")
    for h, want in (({"X-CheatHub": ""}, 403), ({"Host": "evil.example"}, 403)):
        r, _ = call("POST", "/api/alloff", {}, h, raw=True)
        ok(r.status == want, f"refused: {h}")
    r, _ = call("GET", "/api/status", headers={"Host": "evil.example:9797"}, raw=True)
    ok(r.status == 403, "foreign host name refused")
    r, d = call("GET", "/", raw=True)
    ok(r.status == 200 and b"<html" in d, "interface is served")
    ip = subprocess.run(["hostname", "-I"], capture_output=True, text=True).stdout.split()[0]
    time.sleep(1)
    try:
        call("GET", "/api/status", host=ip)
        ok(False, "network access is closed by default")
    except OSError:
        ok(True, "network access is closed by default")
    post("settings", dict(lan=True))
    time.sleep(2)
    r, _ = call("GET", "/api/status", host=ip, raw=True)
    ok(r.status == 401, "a new device must pair first")
    r, _ = call("POST", "/api/cheat", {}, host=ip, raw=True)
    ok(r.status == 401, "and cannot change anything")
    pin = get("status")["pin"]
    r, d = call("POST", "/api/pair", {"pin": pin}, host=ip, raw=True)
    cookie = r.headers["Set-Cookie"].split(";")[0]
    r, d = call("GET", "/api/status", headers={"Cookie": cookie}, host=ip, raw=True)
    ok(r.status == 200 and "pin" not in json.loads(d), "paired device gets in and never sees the next PIN")
    ok(get("status")["pin"] != pin, "a PIN works once")
    for _ in range(5):
        call("POST", "/api/pair", {"pin": "x"}, host=ip)
    r = call("POST", "/api/pair", {"pin": get("status")["pin"]}, host=ip)
    ok(r["reason"] == "pin_wait", "guessing is slowed down", r)
    r, _ = call("POST", "/api/quit", {}, {"Cookie": cookie}, host=ip, raw=True)
    ok(r.status == 400, "a paired device cannot stop the service")
    post("settings", dict(lan=False, forgetDevices=True))
    import socket
    for junk in (b"\r\n\r\n", b"GET", b"GET " + b"A" * 9000, b"POST /api/cheat HTTP/1.1\r\nHost: 127.0.0.1\r\nX-CheatHub: 1\r\nContent-Length: 99999999999\r\n\r\n"):
        s = socket.create_connection(("127.0.0.1", PORT))
        s.sendall(junk)
        s.shutdown(socket.SHUT_WR)
        try:
            s.recv(4096)
        except OSError:
            pass
        s.close()
    ok(get("status")["version"], "malformed requests do no harm")


def test_texts():
    """Every reason the service can give has an explanation in both languages, and both languages have the same keys."""
    import re
    here = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    ui = open(here + "/web/index.html", encoding="utf-8").read()
    en, ar = ui[ui.index("const EN="):ui.index("const AR=")], ui[ui.index("const AR="):ui.index("let W=EN")]
    keys = lambda s: set(re.findall(r"(?:^|[,{])([A-Za-z_]\w*):(?=[\['{])", s, re.M))
    ok(keys(en) == keys(ar), "English and Arabic have the same texts", keys(en) ^ keys(ar))
    src = "".join(open(f"{here}/src/{f}", encoding="utf-8").read() for f in ("engine.c", "api.c", "update.c", "db.c", "cheatfile.c", "plat_ps5.c"))
    codes = set(re.findall(r'(?:return|why =|\*err =|fail\(|->invalid =|\*why =|: ok \? 0 :|\?)\s*"([a-z]+(?:_[a-z0-9]+)+)"', src)) - {"no_module", "no_sources"}
    ok(len(codes) > 30 and codes <= keys(en), "every reason code is explained", codes - keys(en))


def test_cyberpunk(kylin, hen):
    print("Cyberpunk 2077 PPSA03974 02.120.000 with the published trainers")
    j = json.load(open(kylin, encoding="utf-8-sig"))
    es = [(int(e["offset"], 16), bytes.fromhex(e["on"].replace("-", "")), bytes.fromhex(e["off"].replace("-", ""))) for m in j["mods"] for e in m["memory"]]
    caves = [(o, o + len(on)) for o, on, off in es if not any(off)]
    d = os.path.join(hen, "cheats", "mc4")
    files = [kylin] + [os.path.join(d, f) for f in sorted(os.listdir(d)) if f.startswith("PPSA03974_02.120.000")]
    spec = [x.split() for x in subprocess.run([BUILD + "/unit", "--originals"] + files, capture_output=True, text=True, check=True).stdout.splitlines()]
    spec = [(int(o, 16), b) for o, b in spec if not any(a <= int(o, 16) < z for a, z in caves)]
    image = {}
    clash = [hex(o) for o, b in spec for i in range(len(b) // 2) if image.setdefault(o + i, b[2 * i:2 * i + 2]) != b[2 * i:2 * i + 2]]
    ok(not clash, "both trainers agree on the original game code", clash)
    spec = "".join(f"{o:x} {b}\n" for o, b in spec)
    call("POST", "/api/import?name=" + os.path.basename(kylin), open(kylin, "rb").read())
    for f in files[1:]:
        r = call("POST", "/api/import?name=" + os.path.basename(f), open(f, "rb").read())
        ok(r["ok"], "imported " + os.path.basename(f), r)
    start_game("PPSA03974", "02.120.000", spec)
    time.sleep(3)
    cs = get("game?tid=PPSA03974")["cheats"]
    hp = [c for c in cs if "health" in c["name"].lower() or "生命" in c["name"]]
    for c in hp:
        print("       ", c["name"], "| needs", c["requires"], "|", c["author"], "|", c["compat"], c["state"])
    c = next(c for c in hp if c["patches"] == 1 and c["requires"])
    r = post("cheat", dict(tid="PPSA03974", id=c["id"], on=True))
    ok(r["ok"] and r["also"], "Infinite Health turns its mastercode on by itself", r)
    ok(mem(0x6E13DB7, 2) == "7511", "the switch inside the injected code is set", mem(0x6E13DB7, 2))
    rival = next(c for c in get("game?tid=PPSA03974")["cheats"] if "Infi Health" in c["name"])
    r = post("cheat", dict(tid="PPSA03974", id=rival["id"], on=True))
    ok(r["reason"] == "conflict", "the other trainer's version is refused instead of corrupting the jump", r)
    ok(post("alloff")["ok"], "all off")
    r = post("cheat", dict(tid="PPSA03974", id=rival["id"], on=True))
    ok(r["ok"], "the other trainer's version works on its own", r)
    ok(post("alloff")["ok"], "all off")
    bad = []
    for c in cs:
        if c["compat"] == "unsupported":
            continue
        r = post("cheat", dict(tid="PPSA03974", id=c["id"], on=True))
        if not r["ok"]:
            bad.append((c["name"], r["reason"], r["detail"]))
        post("alloff")
    print(f"        {len(cs) - len(bad)} of {len(cs)} cheats switch on and off one by one; refused: {bad}")
    now = {o: mem(o, len(off)) for o, on, off in es if any(off) and not any(a <= o < b for a, b in caves)}
    ok(all(now[o] == off.hex() for o, on, off in es if o in now), "memory is back to the original after all of it")


threading.Thread(target=http.server.ThreadingHTTPServer(("127.0.0.1", MIRROR), Mirror).serve_forever, daemon=True).start()
try:
    start_hub()
    test_icon()
    test_games()
    test_updates()
    test_engine()
    test_import()
    test_access()
    test_texts()
    if len(sys.argv) > 3:
        test_cyberpunk(sys.argv[2], sys.argv[3])
    if not os.environ.get("QUICK"):
        test_auto()
    post("quit")
    ok(hub.wait(15) == 0, "clean shutdown", open(DATA + "/stdout.txt").read()[-3000:])
    print(f"all {checks} checks passed")
finally:
    stop()
    out = open(DATA + "/stdout.txt").read()
    if "Sanitizer" in out or "runtime error" in out:
        print(out[-6000:])
        sys.exit(1)
    shutil.rmtree(ROOT, True)
    shutil.rmtree(DATA, True)
