# Price Check

**English** | [Português](README.pt-BR.md)

A price check plugin for Path of Exile 2: press **Alt+E** with the cursor on an item and see what it is worth in a window over the game, with no other program open.

- **Gear, jewels and maps**: searches the trade site for the item's modifiers and shows the 10 cheapest listings, with an estimate (their median).
- **Currency, gems and uniques**: shows the poe2scout price. For uniques it also searches the trade site.
- **The item card is the search**: click a line to take it into the search or out of it, and drag the minimum and maximum beside it. Tiers, prefixes, suffixes and rolls are shown at the left.
- **Four ready-made searches**: crafting base, quick, exact and broad.
- Filter the listings by currency, kind of sale and age, or open the same search on the site.
- Esc or a click outside closes the window.

The game must be in English. The window is in English or Portuguese.

## How it works

The hotkey exists only while the game is in front. The plugin sends the game's own copy command (Ctrl+Alt+C), reads the item's text and puts back what was on your clipboard.

The search uses the official site's API, without a login. The site limits searches per internet address: 5 in 10 s, 15 in 1 min, 30 in 5 min and 600 in 6 h. Going over blocks you for a while (30 min for the 5 min limit), so the plugin stops before that and says how long to wait. Other price tools on the same network use up the same limit.

## Build

With Visual Studio 2022 (or its Build Tools) and the C++ tools:

```
msbuild PriceCheck.sln -p:Configuration=Release -p:Platform=x64
```

The result is in `x64\Release\Plugins\PriceCheck`. GitHub Actions does the same on every push. A tag `vX.Y.Z`, equal to the version in `PriceCheck.cpp`, publishes the release with the notes of `RELEASE_NOTES.md`.

| Command | What for |
|---|---|
| `tests\run.cmd` | Tests, offline. With `--live` it also makes six searches on the site. |
| `tests\preview.cmd` | Builds a program that draws the window into images, without the game. |
| `python tools/build_data.py` | Updates `data/` from Exiled Exchange 2 (after a patch with new modifiers or items). |
| `python tools/plugin_i18n/gen.py Plugins/PriceCheck` | Remakes the text header after a change to `lang/en.json`. |

This project is not affiliated with Grinding Gear Games.
