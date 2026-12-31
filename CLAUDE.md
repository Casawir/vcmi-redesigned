@AGENTS.md

# This fork

`vcmi-redesigned` is a private line of VCMI 1.8. Where this file and `AGENTS.md` differ, this file wins.

## Git

- Work goes only to the fork. No pull requests or issues upstream, no merge commits, no release unless asked.
- Commit with the identity configured in the repository. Push only when asked.
- Merging means fast-forwarding `main`; push only `main`.
- `main` is the 1.8 line. A feature that does not build on unfinished work gets its own branch and worktree.
- `commander-specializations` is parked. Do not merge, cherry-pick or push it unless asked.
- Fork features already in the engine: flanking and backstab, opportunity attacks, alliances changed during a game, picking on level-up the primary skill and any secondary skill of the class, picking a hero's starting skills, hero specializations every N levels (settings `heroes.specializations`), hero strike, battle orders and a counterspell (setting `combat.heroOrders`, spells in `config/spells/heroOrders.json`), bonuses for spellcasting heroes (spell echo, a change of spell school, focus, imbued arrows). The submod `antagarich-reforged.hero-growth` of the mods repository turns the picks and the specializations on.

## The players

- Hot seat, mouse only: every feature needs a clickable control. A console command or a key alone is not enough.
- The interface is Polish. A new text goes into `english.json` and `polish.json` in `Mods/vcmi/Content/config/translations/`.
- Look at a screenshot of every window you changed before you report it or show it. Check for elements drawn over frames baked into the window picture.
- Take those screenshots at the players' video scaling (`config/vcmi/settings.json` of the installed game, 160% now). Text that fits at 100% can overflow at 160%.
- New icons must look like Heroes III: use game pictures or real objects, not flat shapes drawn in code.
- Never commit pictures taken from game data or from mods. Only free-licensed ones, with the source in the commit message.
- Bots have to use every new mechanic. Check it in full games of 8 bots too: unit tests passed while no bot took the skill that gives the rune spells.

## Build and test

    cmake --build build -j4
    cd build/bin && XDG_DATA_HOME=<tmp>/data XDG_CONFIG_HOME=<tmp>/config XDG_CACHE_HOME=<tmp>/cache ./vcmitest

`<tmp>/data/vcmi/Data` links to the Heroes III data. Creature and spell names come from that data in its language, so a test builds an expected text from text IDs (`MetaString`) instead of writing the English sentence.

For ownership, lifetime or index changes, also run the tests in `build-asan`: `CMAKE_BUILD_TYPE=Debug`, `-O1 -g1 -fsanitize=address -fno-omit-frame-pointer`, client, launcher and editor off, `ASAN_OPTIONS=detect_leaks=0`.

## The installed game

The players run a copy in `~/.local/share/vcmi-1.8`; building does not change it.

- `app/` holds `libvcmi.so`, `vcmiclient`, `vcmiserver`, `vcmilauncher`, `config/`, `Mods/`, `scripts/`. Copy everything the change touches. A changed header in `lib/` usually means all the binaries.
- Before copying, check that the game is not running: compare `/proc/<pid>/exe` with `app/`. Other sessions run headless games, so never kill a process by name.
- Take screenshots on a copy of `app/`, the data and the settings, under `Xvfb` with `xdotool`. Never on the real directories. Start a game from the menu: with `--testmap` the client is a spectator and crashes in the battle window.
- Back up the files you replace to a `backup-przed-<date>` directory beside `app/`. Then run a short headless game from `app/`: `timeout -k 5 60 ./vcmiclient --headless --testmap Maps/<map>`, with XDG directories of a scratch copy whose `data/vcmi` links the installed `Data` and `Mods`. Expect exit code 124 and no `Disaster` in the client log.
- One session deploys. With several sessions at work, ask who owns which files and build directory first.

## Traps

- Loading a save loads the save's mod list. Settings from a mod added later do not apply to it; `config/gameConfig.json` does.
- A mod that ships `config/commanders.json` replaces the core file.
- `CBonusSystemNode::accumulateBonus` merges bonuses by type, subtype and value type. A propagated bonus merged with a plain one loses its propagator.
- Cheats are off in the players' saves.
- Mod errors are logged when a mod is first checked, and a used settings directory stays silent. To see them, run with a new one that holds only a copy of `modSettings.json`.
- A window that answers a server question calls `showingDialog->setBusy()` while open. Without it `CPlayerInterface` drops all mouse and key input.
