# Project status

Version 1.0.5, 2026-12-12.

## Done

Game detection, cheat collection with five sources, updates, import, compatibility checks, switching with verification and restore, dependencies and conflicts, favorites, presets, optional automatic activation, diagnostics, TV interface in English and Arabic, phone and PC access with PIN, home screen icon, install package, documents.

## Open

1. **First run on a real PS5** (steps in [TEST_REPORT.md](TEST_REPORT.md)). Everything else depends on it.
2. Compare the detected module addresses for PS4 games on a console.
3. Add the online source in Payload Manager once, see INSTALL.md.

## Decisions

| Decision | Why |
|---|---|
| One program plus a web icon, not a native app | A native app would take the place of the running game. (Concluded from how the system runs one big app at a time, not tested.) |
| The app never edits Autoload | You asked for no changes there without confirmation |
| No icon on firmware 12 and later | The only call there registers every title in `/user/app` again. On a 13.60 console it broke a game, see 1.0.3 |
| The system's game database is not read or written | Folders and parameter files are enough, and nothing can break |
| Cheats are identified by their bytes, not their names | The same cheat exists in many files and languages |
| Dependencies and conflicts are calculated from the bytes | No file format states them reliably |
| Original bytes are saved before each change | Cheats can be switched off even after the service crashed |
| Network access is off until switched on at the console | Safe by default |
| No menu on top of the game | Known methods have a history of crashes |

## Changes

**1.0.5**: The browser kept the picture inside the app for a day, so a new one did not show after an update. It is now checked every time.

**1.0.4**: New icon, a game controller. An icon that is already on the home screen gets the new picture too. The button "Update this game" is now called "Update cheats", because it only ever downloaded cheat files.

**1.0.3**: **Add icon** no longer registers all titles on firmware 12 and later. On a 13.60 console that call (1.0.1 and 1.0.2) pointed Hogwarts Legacy, installed on the M.2 drive, at a leftover folder of an earlier mount in `/user/app`. The game then failed with CE-105773-3, also after a restart. Restoring the entry in the console's game database and moving the leftover folder away fixed it. Icons that are already there stay.

**1.0.2**: On the same PS5 the page then opened (most likely 1.0.1, the version was not checked), but all five sources failed with "No connection". The update page now offers Compatible downloads with one button, the log records the exact error, and a blocked normal route is no longer tried again for every file.

**1.0.1**: On a PS5 with 13.60, 1.0.0 started but could not add its icon, and its message pointed to a browser the console does not show. The page now opens by itself, and the icon can be added from there.

## Blocked

Nothing, except the missing hardware test.
