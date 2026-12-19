# Security

Fallout 4 Multiplexer Renewed changes files in your game and mod manager folders (Apply to Game, Switch Back), and ships F4SE plugins that run inside the game. A problem there can cost saves or a working setup, so please report it privately.

## Reporting

Use **GitHub → Security → Report a vulnerability** on this repository (a private advisory). Say what happens, how to make it happen, and the app version (at the bottom left of the app window, or `fo4mx version`). Please do not open a public issue for it first.

Examples of what counts:

- a file written or deleted outside the folders the app says it uses (the game's Data folder, the mod manager's mods or staging folder, the output folder, `%LOCALAPPDATA%\Fallout4`, Documents\My Games\Fallout4 and the app's own data folder);
- Switch Back not restoring what Apply to Game changed;
- a plugin, archive, log or save that makes the app or an F4SE plugin crash or run code (the readers are fuzzed in CI, but not every format);
- the support bundle including something it says it takes out (your user name, files that are not reports or logs).

## What the app sends

Only the update check connects to the internet: once a day at start-up (Settings → Updates; it can be turned off) it asks `api.github.com` for this project's releases, sending the app's name and version. Nothing else leaves your PC unless you send a support bundle yourself.

## Downloads

Download the app only from this repository's Releases page. Each release zip carries GitHub's signed build provenance: `gh attestation verify <zip> --repo LordRichardCL/Fallout_4_Multiplexer_Renewed`.
