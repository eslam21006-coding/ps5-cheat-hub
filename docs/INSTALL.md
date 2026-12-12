# Install, update, remove, repair

## Before you start

- A jailbroken PS5 with [Payload Manager](https://github.com/itsPLK/ps5-payload-manager).
- Close other cheat programs (CheatRunner, etaHEN cheats). Two of them changing one game undo each other's work.

## Install (once)

`cheathub.elf` is not a PKG and must not be converted to one. You start it with Payload Manager.

**Online, without a USB drive (recommended).** In Payload Manager, open **Settings > Manage Sources**. It shows an address; open that on a phone or PC in the same network, choose **Add Source** and paste:

```
https://raw.githubusercontent.com/eslam21006-coding/ps5-cheat-hub/main/payloads.json
```

Then install Cheat Hub from **Get Payloads** and continue with step 4. If you had installed it from USB before, remove that copy; it cannot update online.

**With a USB drive:**

1. On a PC, make a folder named `pldmgr` on a USB drive (exFAT or FAT32) and copy `cheathub.elf` into it. Payload Manager always searches this folder. It searches the top folder of the drive only if its setting **Scan USB Payloads** is on.
2. Plug the drive into the PS5, run your jailbreak as usual and open **Payload Manager**.
3. Open **Get Payloads** and find `cheathub.elf` under **USB Storage**. Choose **Move to Internal**, then **Copy to Internal**.
4. Open **Dashboard** and select `cheathub.elf` to start it.
5. A message says "Cheat Hub is ready". On firmware 12 and later its page opens by itself, and there is no icon: to open the page again, start `cheathub.elf` again. On older firmware an icon appears on the home screen under **Media**, not under Games.
6. In Payload Manager, open **Autoload**, choose **Enable Autoload** if it is off, then **Add Item to Sequence** and pick `cheathub.elf`. Place it **after** kstuff and your mounting tools.

From then on, Cheat Hub starts together with Payload Manager and you only open the icon. Cheat Hub never edits the Autoload list itself.

A jailbreak ends when the console is fully switched off or restarted. After that, run the jailbreak again; Autoload does the rest.

## First use

1. Open **Cheat Hub** and choose **Get cheats for my games**. This needs internet, but no PSN and no system update.
2. Start a game, load your save, and wait until you can move.
3. Press the PS button, open **Cheat Hub**, then **Open cheats**.

If the download says "No connection" although your internet works, your DNS settings may block GitHub. Choose **Switch on and try again** under the message, or **Settings > Compatible downloads**. It affects only Cheat Hub. The connection is then not checked for authenticity, so leave it off if you do not need it.

**Without internet on the PS5:** download the repository ZIP files on a PC, put them in a folder named `cheathub` on a USB drive, then choose **Cheat Updates > Import from USB**. The limit is 64 MB per file.

## Phone or PC (optional)

1. On the console: **Settings > Phone and PC access**.
2. Open the address shown there on the other device and enter the PIN.

Only devices in your home network can connect. Do not forward port 9797 in your router.

## Update Cheat Hub

- Installed online: choose **Update** for Cheat Hub in Payload Manager, then start it.
- Installed from USB: import the new `cheathub.elf` in Payload Manager, choose **Replace** and start it.

Until you start it, the old version keeps running. The new one then replaces it.

Cheats, favorites and settings stay. To go back, import an older file from the [releases](https://github.com/eslam21006-coding/ps5-cheat-hub/releases).

## Remove

1. Switch all cheats off, then choose **Settings > Stop Cheat Hub**.
2. Remove `cheathub.elf` from Autoload and from Payload Manager.
3. Delete the icon on the home screen (Options > Delete).
4. Delete the folder `/data/cheathub` with an FTP program or file manager.

Nothing else on the console was changed.

## Repair

| Problem | What to do |
|---|---|
| The icon says "Cheat Hub is not running" | Open Payload Manager and start `cheathub.elf`. The page continues by itself. |
| The icon shows a connection error instead | The same. The page can only explain itself after it was opened once. |
| The icon is missing | Look under **Media**, next to Games at the top of the home screen. If it is not there, start `cheathub.elf` in Payload Manager again: this always opens the page. Firmware 12 and later has no safe way to add the icon. |
| The game crashes after a cheat | Start the game again; no cheat is on. The cheat is now marked "Game closed after use". |
| "The game code here is not what this cheat expects" | Close other cheat programs and restart the game. If it stays, use the same cheat by another author. |
| A cheat cannot be switched off | Restart the game. Cheats only change memory, never game files. |
| Cheat Hub itself behaves strangely | Stop it, rename `/data/cheathub` to keep a copy, start it again. |
| You want to report a problem | **Diagnostics** shows the log. It is kept until Cheat Hub stops, so copy it first. A phone is the easiest way. |
