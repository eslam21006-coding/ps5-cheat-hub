# Test report, version 1.0.5

Date: 2026-12-12. Run on a PC (Ubuntu in WSL).

## What has been shown, and what has not

| Level | Status |
|---|---|
| Compiles for PS5 without warnings in its own code | yes, ps5-payload-sdk v0.50; builds are byte-identical |
| Automated tests | 109 of 109 checks passed, with memory error checking on |
| Real cheat files | 13,156 files read: 13,151 usable, 5 refused (3 contain no cheats, 2 are leftovers) |
| Real downloads | all five collections, 13,632 files, 8 refused (4 of those were UTF-16 files, supported since) |
| Real trainers applied to a test program | Cyberpunk 2077 02.120.000, 17 of 17 cheats |
| Interface in a desktop browser | keyboard in place of the D-pad, TV size, phone size, Arabic |
| **Run on a real PS5** | 1.0.0 started on firmware 13.60 and showed its message, but could not add the icon. Later the page opened (most likely 1.0.1, the version was not checked); normal downloads failed with "No connection". Compatible downloads then worked in 1.0.2. Its **Add icon** stopped an installed game from starting, see STATUS.md; that step is gone in 1.0.3, which was installed there and starts. 1.0.4 and 1.0.5 have not run on a console yet |
| **Verified on any firmware** | **no** |
| **Verified with any real game** | **no** |

The test program is a real process whose machine code takes health away in a loop. Tests check that the code really changes, that the health stops dropping, and that every original byte is back afterwards. All code except `src/plat_ps5.c` is the same on the PS5. That file (memory access, running game, icon, downloads on the console) has only been compiled and reviewed.

## Covered by the automated tests

- **Games:** internal, M.2, USB, mounted image and folder, not yet mounted, PS4 and PS5, updates. No game file is changed.
- **Updates:** one title, installed, everything; nothing new; damaged file; server down; rate limit; unsafe sources; a cheat in use that disappears upstream.
- **Cheats:** on, off, all off, mastercode switched on by itself, conflict, wrong version, confirmation, wrong bytes, missing module, broken definition, one-time values, presets.
- **Failures:** a write that silently does nothing, service killed while cheats are on, game restarted, game closed right after a cheat.
- **Automatic activation:** off by default; when on, only cheats that worked before.
- **Import:** file, ZIP, USB, damaged and malicious names.
- **Access:** closed to the network by default, PIN, guessing, foreign web pages, malformed requests.
- **Texts:** every reason has an explanation in English and Arabic.

## Firmware

| Firmware | Status |
|---|---|
| 1.00 to 14.23 (as listed in the SDK, including 13.60) | the SDK knows the memory layout; **not tested** |
| Any other | the app refuses to write and says so |

Up to 8.20 the system's debug call is used for writing. Above that, the app uses the method CheatRunner uses on newer firmware.

## Games from the request

"Cheats for" is what the five collections offered on 2026-12-12.

| Game | Title ID | Cheats for | Tested |
|---|---|---|---|
| Cyberpunk 2077 | PPSA03974, PPSA04028, PPSA04029 | 02.120.000 | PPSA03974 with the test program |
| Final Fantasy XVI | PPSA10664, PPSA10665 | 01.003.004 | files read only |
| Stellar Blade | PPSA13195 | 01.014.001 | files read only |
| Hogwarts Legacy | PPSA01593 | 01.000.010, 01.000.013 | files read only |
| Ghost of Yōtei | PPSA26344 | 01.008.000, 01.512.000, 02.002.000 | files read only |
| Tekken 8 | | none found | |

If your version is not in the table, the app says the cheats are for another version. It offers one only if the game code at that place is identical.

## First test on your console

Please try these in order and stop at the first one that fails.

1. Start `cheathub.elf`: does the message appear, and then the icon?
2. Open the icon, move with the D-pad, open **Diagnostics**: is "Game memory access" available, and is the firmware right?
3. **Cheat Updates > Installed games**: does it finish?
4. Start a game, return to Cheat Hub: is the game still running, with the right version?
5. Switch on one simple cheat, check it, switch it off again.
