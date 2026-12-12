# What it cannot do

**Not verified on a console**

- Seen on a real PS5 (13.60): starting the program, opening its page, and the icon (added by 1.0.2). Normal downloads failed there. Not yet seen: writing to game memory on 13.60 and the controller in the PS5's browser.
- Whether opening the app leaves your game running. It is a web icon, like Payload Manager's, so it should.
- The explanation page when the service is not running relies on an old browser feature that the PS5 browser may not have.
- Whether the PS5 checks download certificates correctly by default.

**By design**

- No home screen icon on firmware 12 and later. The only call there registers every installed title again, which can stop a game on the M.2 drive from starting.
- The service must be started after each jailbreak. Autoload does it; the icon cannot start it.
- No menu on top of the game. The known method hooks the system's own interface and has a history of crashes.
- No editable values such as "set money to...". None of the supported file types describes them.
- The game is not paused while a cheat is written. Injected code is written first and connected last, which keeps the risky moment very short, but not zero.
- "Verified compatible" means: the game code in memory is exactly what the cheat expects, or the cheat ran for a minute without the game closing. It does not prove the cheat has the promised effect.
- Cheat Hub does not update itself; Payload Manager does, see INSTALL.md.
- Cheat files are not part of the package, because most collections have no licence that allows it.
- A loose, not yet mounted game is only recognised by a title ID in its file or folder name.

**File types**

- Supported: JSON, SHN, MC4, and ZIP files of them. Patches in GoldHEN's XML format are not supported.
- Others can be added without a new build: put a converter at `/data/cheathub/formats/<extension>.js` that sets `CheatHubFormats["<extension>"] = (arrayBuffer, name) => ({...})` and returns an object in the JSON cheat format. It is used for "Choose a file", not for downloads. Converters run inside the app, so only use ones you trust.

**Safety of downloads**

- Each file is compared with the fingerprint in the repository listing. That catches damaged files. It does not help if the repository itself is changed by someone malicious.
- With "Compatible downloads" on, somebody controlling your network could alter both. Cheats still have to match the game's code before they are used.
