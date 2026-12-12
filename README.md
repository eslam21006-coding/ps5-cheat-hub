# PS5 Cheat Hub

<img src="assets/icon0.png" width="160" alt="Cheat Hub icon: a game controller">

Finds the games on a jailbroken PS5, downloads cheats for them and switches them on while you play. Offline, single player only.

- Controller-friendly app with a home screen icon. English and Arabic.
- Cheats from five public collections. More can be added in the app.
- Every change is checked before and after it is made, and the original is put back when you switch a cheat off.
- When something does not work, it tells you why and what to do.
- Optional access from a phone or PC in your home network, protected by a PIN.

**Barely tried on a real PS5.** It starts and opens its page there; no cheat has been used there yet. Everything else was tested on a PC against a running test program. See [docs/TEST_REPORT.md](docs/TEST_REPORT.md).

| | |
|---|---|
| Install, update, remove, repair | [docs/INSTALL.md](docs/INSTALL.md) |
| Cyberpunk 2077 "Infinite Health" and "Free Purchases" | [docs/CYBERPUNK.md](docs/CYBERPUNK.md) |
| What was tested, firmware and game table | [docs/TEST_REPORT.md](docs/TEST_REPORT.md) |
| What it cannot do | [docs/LIMITATIONS.md](docs/LIMITATIONS.md) |
| Licences and credits | [docs/LICENSES.md](docs/LICENSES.md) |
| Project status and decisions | [docs/STATUS.md](docs/STATUS.md) |

## Build

You need Linux (or WSL) with `make`, `clang` 18 and `lld` 18, plus [ps5-payload-sdk](https://github.com/ps5-payload-dev/sdk) v0.50.

```sh
export PS5_PAYLOAD_SDK=/path/to/ps5-payload-sdk
make                 # build/cheathub.elf
make test            # tests; needs python3, curl and the address sanitizer
sh tools/package.sh  # dist/PS5-CheatHub-<version>.zip
```

The same source and SDK give a byte-identical `cheathub.elf`. To run the parser tests on real files: `make test CORPUS="/path/to/HEN-Cheats-Collection/cheats"`.

## Source map

| File | Job |
|---|---|
| `src/cheatfile.c` | reads JSON, SHN and MC4; finds dependencies and conflicts |
| `src/db.c`, `src/update.c` | cheat collection, import, downloads |
| `src/games.c` | finds games without changing them |
| `src/engine.c` | switches cheats on and off, checks, restores |
| `src/http.c`, `src/api.c` | web server, access control, settings |
| `src/plat_ps5.c`, `src/plat_host.c` | everything specific to the PS5 / to the Linux test build |
| `web/index.html` | the whole interface |

Licence: GPL-3.0-or-later.
