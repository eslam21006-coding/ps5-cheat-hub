# Cyberpunk 2077 (PPSA03974, 02.120.000)

You reported that "Infinite Health" and "Free Purchases" do not switch on. This is what the published cheat files show. It was found by reading the files and replaying them against a test program. It has **not** been confirmed on your console.

## Infinite Health

Two authors published cheats for this version, and they get mixed in most collections.

| | Celogamez | Yharnam |
|---|---|---|
| Name | Infinite Health | Infi Health & Stamina |
| Works alone | **No.** It only flips a switch (`6E13DB7`) inside code that "Infinite Health/Stamina/Medkits/Grenades (Mastercode/Must Be On)" first puts into memory | Yes |
| Place it hooks in the game | `41A3144` (through the mastercode) | `41A3144` |

This gives three ways to fail:

1. **The mastercode is off.** The cheat then finds empty memory. Other managers report an error or do nothing.
2. **Cheats from both authors are on.** They change the same place, so the second one does not fit.
3. **Nothing can be written at all.** CheatRunner up to 0.17.1 blocked every write on firmware 13.60; [its 0.17.2 fixed that](https://github.com/notmaj0r/CheatRunner/pull/26).

Cheat Hub switches the mastercode on by itself, refuses the second author's cheat by name, and tells you when a write fails.

## Free Purchases

**None of the collections I checked has a cheat with this name for this version.** The closest are:

- Celogamez: **Max/Infinite Money**
- Yharnam: **Max Money**

Use one of them, not both. If you have a file that contains "Free Purchases", import it under **Cheat Updates > Import**. If it fails, the app names the reason.

## Try it

1. Close other cheat programs and restart the game. Their changes stay in memory until then.
2. Load a save and walk around.
3. Cheat Hub > Open cheats > **Infinite Health**. It should say "Also switched on: ... (Mastercode/Must Be On)".
4. If not, the message tells you why. Please keep its "Details" line: it contains the address and the bytes found.

## What was tested

All 17 cheats of both authors were switched on and off one by one in a test program that had the original bytes of both at the right addresses. All 17 worked and the memory was the same as before. This shows the files are read and applied correctly. It does not show that the cheat has the promised effect in the real game.
