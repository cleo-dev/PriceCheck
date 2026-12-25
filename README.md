# Price Check

**English** | [Português](README.pt-BR.md)

A price check plugin for Path of Exile 2: press **Alt+E** with the cursor on an item and see what it is worth in a window over the game, with no other program open.

- **Gear, jewels and maps**: searches the trade site for what the item gives and shows the cheapest listings, with an estimate (the median of the first 10). Hold the cursor over a listing to see the item.
- **Totals**: elemental resistance, life, mana, energy shield and attributes are searched as sums, as buyers do.
- **Currency, gems and uniques**: shows the poe2scout and poe.ninja prices and the last 7 days. For currency it also shows what sellers offer now, for uniques the listings.
- **Unidentified uniques**: recognised by their art when the item is in your inventory or in the open stash. Otherwise the window shows which uniques the base can be, with their pictures and prices.
- **The item card is the search**: click a line to take it into the search or out of it, and click the minimum or maximum beside it to type a number, or drag it. Tiers, prefixes, suffixes and rolls are shown at the left. Hidden mods (runes, what a total already counts, the required level) are one click away, or always shown if you turn that on in the settings.
- **Templates**: broad (-10%), crafting base, quick price and exact match. The settings choose which one uniques, rares, magic and normal items open with, and the margin.
- **Go to the seller**: a click on a listing opens it on the trade site, or takes your character to the seller's hideout (off by default, see below).
- The window opens in the middle of the screen, beside the cursor or at coordinates of your choice. It can be locked there, so that the mouse does not drag it.
- Also searched, when you click them: empty prefixes and suffixes, what a waystone gives, fractured, sanctified, mirrored and twice corrupted.
- Pictures of the item and of currencies, from the game's own image server.
- Filter the listings by currency, kind of sale and age, or open the same search on the site.
- Esc or a click outside closes the window.

The game must be in English. The window is in English or Portuguese.

## How it works

The hotkey exists only while the game is in front. The plugin sends the game's own copy command (Ctrl+Alt+C), reads the item's text and puts back what was on your clipboard. While you type a number into the window, the number keys go to it and not to the game. Once you let go of the hotkey it tells the game again that its Alt is up, because the game keeps an item's tooltip on the screen while it believes that Alt is held.

The search uses the official site's API, without a login (but for the travel below). The site limits searches per internet address: 5 in 10 s, 15 in 1 min, 30 in 5 min and 600 in 6 h. Going over blocks you for a while (30 min for the 5 min limit), so the plugin stops before that and says how long to wait. Other price tools on the same network use up the same limit.

The site counts damage and defences as they would be at 20% quality, so the search does too ("Q20" in the window).

## Travel to the seller

With "Travel on a click" on, a click on an instant buyout listing does what the site's own "Travel to Hideout" button does. You buy the item there yourself. The game must be running with your character logged in.

- It needs your login to the trade site, the `POESESSID` cookie, which gives access to your account there. It is stored encrypted for your Windows user, sent only to pathofexile.com, and only when you click a listing. **Delete the login** removes it. Never give this value to anyone.
- One click sends one travel request; nothing is repeated by itself.
- **Risk**: Grinding Gear Games does not document this part of its site, and its rules do not allow tools to use it without permission. That is why it is off by default. You use it at your own risk.

## Updates and repair

The plugin keeps its item data right by itself:

- Twice a day it gets the trade site's own lists of modifiers, items and currencies, so a patch's new ones work on its first day, and the tables of this repository, which a workflow remakes every day. This can be turned off in the settings.
- Downloads are checked before use and at every start. A damaged file is deleted and replaced; until then the tables that came with the plugin are used.
- If the site does not know a part of a search, the plugin leaves that part out, searches again and looks for new data.
- A league that ended gives way to the current one, a failed request is tried again, and a damaged settings file is set aside.
- **Repair**, in the settings, deletes everything downloaded and gets it again. The settings also tell when there is a new version of the plugin.

## Build

With Visual Studio 2022 (or its Build Tools) and the C++ tools:

```
msbuild PriceCheck.sln -p:Configuration=Release -p:Platform=x64
```

The result is in `x64\Release\Plugins\PriceCheck`. GitHub Actions does the same on every push. A tag `vX.Y.Z`, equal to the version in `PriceCheck.cpp`, publishes the release with the notes of `RELEASE_NOTES.md`.

| Command | What for |
|---|---|
| `tests\run.cmd` | Tests, offline. With `--live` it also uses the trade site, poe.ninja and the image server. |
| `tests\preview.cmd` | Builds a program that draws the window into images, without the game. |
| `python tools/build_data.py` | Updates `data/` from Exiled Exchange 2 (the `data` workflow does it every day). |
| `python tools/plugin_i18n/gen.py Plugins/PriceCheck` | Remakes the text header after a change to `lang/en.json`. |

This project is not affiliated with Grinding Gear Games.
