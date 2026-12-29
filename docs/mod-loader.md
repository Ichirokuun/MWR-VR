# Mod loader

Loads one single player mod made for [h1-mod](https://github.com/auroramod/h1-mod),
for example Loyalists' [GFL mod](https://github.com/Loyalists/gflh1). The code is in
`src/client/component/mod_loader/` and is ported from h1-mod (GPLv3).

## Use

1. Extract the mod's **release** archive into the game folder, so that
   `mods/<name>/` lies beside `h1_sp64_ship.exe`. A download of a mod's source
   code usually lacks `mod.ff` and `mod.pak`, which hold its models and images.
2. Start `overlord.exe -mod mods/<name>` from the game folder, for example with a
   shortcut whose target ends in `-mod mods/gfl`.

Without `-mod` the loader installs no hook and changes no memory layout. A name that
is not a folder in `mods` stops the start with a message.

`mod_status` in the console lists the selected mod, the zones and image files that
were requested, and how many scripts compiled or failed in the current level.

## What a mod can contain

| Files in `mods/<name>/` | Effect |
| --- | --- |
| `mod.ff`, `mod.pak` | Loaded after the game's common zones, so its assets replace theirs |
| `mod_pre_gfx.ff`, `mod_pre_gfx.pak` | Loaded before the renderer's zones |
| `<path>.gsc` | Compiled in place of the game script with that path |
| `<map>/<path>.gsc` | The same for one map only |
| `scripts/*.gsc`, `scripts/sp/*.gsc` | Added scripts; `main` runs before the level's structs load, `init` when the level starts |
| `ui_scripts/<module>/__init__.lua` | Menu scripts, after the VR ones |

A folder named after the game language (`mods/<name>/english/`) is searched first.
Zones can also lie in `mods/<name>/zone/`.

A script that does not compile is reported in the console and the game's own script
is used instead.

Not supported: custom maps, multiplayer, h1-mod's extra script functions, menus and
Lua engine functions, and choosing a mod in the launcher.

## Checkpoints

A checkpoint stores script state and only fits the scripts it was made with. With a
mod, `savegame.svg` and other `.svg` files are kept in
`overlord-mwr/profile/mods/<name>/`. Settings and mission progress stay shared.

## Native code

`native.hpp` lists the addresses. Before the first patch the loader checks that every
call it replaces is still a call instruction and stops with a message otherwise. An
unexpected call target is only noted in `mod_status`.

Compiled scripts live in 16 MB of the game's script memory, because the script machine
stores positions relative to it. `memory.cpp` therefore replaces the game's memory
setup; the additional address space is reserved, not committed.

Streamed images name a numbered image file. Number 96 stands for the `.pak` beside
the zone being loaded (`images.cpp`).
