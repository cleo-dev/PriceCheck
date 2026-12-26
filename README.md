# Price Check

**English** | [Português](README.pt-BR.md)

A price check plugin for Path of Exile 2: press **Alt+E** with the cursor on an item and see what it is worth in a window over the game, with no other program open.

- **Gear, jewels and maps**: searches the trade site for what the item gives and shows the cheapest listings, with an estimate (the median of the first 10). Hold the cursor over a listing to see the item.
- **Totals**: elemental resistance, life, mana, energy shield and attributes are searched as sums, as buyers do.
- **Currency, gems and uniques**: shows the price known to the program that loads the plugin, the poe.ninja price and the last 7 days. For currency it also shows what sellers offer now, for uniques the listings.
- **Unidentified uniques**: recognised by their art when the item is in your inventory or in the open stash. Otherwise the window shows which uniques the base can be, with their pictures and prices.
- **The item card is the search**: click a line to take it into the search or out of it, and click the minimum or maximum beside it to type a number, or drag it. Tiers, prefixes, suffixes and rolls are shown at the left. Hidden mods (runes, what a total already counts, the required level) are one click away, or always shown if you turn that on in the settings.
- **Templates**: broad (-10%), crafting base, quick price and exact match. The settings choose which one uniques, rares, magic and normal items open with, and the margin.
- A click on a listing opens that seller's listings on the trade site.
- The window opens in the middle of the screen, beside the cursor or at coordinates of your choice. It can be locked there, so that the mouse does not drag it.
- Also searched, when you click them: empty prefixes and suffixes, what a waystone gives, fractured, sanctified, mirrored and twice corrupted.
- Pictures of the item and of currencies, from the game's own image server.
- Filter the listings by currency, kind of sale and age, or open the same search on the site.
- The X or a click outside closes the window. It also closes when the program that loads the plugin takes the mouse. The plugin never takes Esc, so what other programs do with it keeps working.

The game can be in English, Portuguese (Brazil), Russian, Spanish, Korean, German, French, Japanese or Thai: the plugin tells the language from the item itself, there is nothing to set. The search is the same in all of them, and the listings are in English. The window is in those same languages and follows the language of the program that loads the plugin. Chinese is not supported.

## How it works

The hotkey exists only while the game is in front. The plugin sends the game's own copy command (Ctrl+Alt+C), reads the item's text and puts back what was on your clipboard. While you type a number into the window, the number keys go to it and not to the game. Once you let go of the hotkey it tells the game again that its Alt is up, because the game keeps an item's tooltip on the screen while it believes that Alt is held.

The search uses the API of the official site, pathofexile2.com, without a login: the plugin never asks for one. The names of the leagues come from poe.ninja. The site limits searches per internet address: 5 in 10 s, 15 in 1 min, 30 in 5 min and 600 in 6 h. Going over blocks you for a while (30 min for the 5 min limit), so the plugin holds back well before that and says for how long: it sends at most 300 searches in 6 h, 18 in 5 min, 9 in 1 min and 3 in 10 s, and fewer in a row once half of the 300 are gone. That leaves room for other programs on the same address. When those bring the site's count near a limit, the plugin sends one search every 12 min or more until there is room again. After the site refuses a request (403) it sends nothing for 5 min. "Search at once" is off by default: the window opens with the item and searches when you click **Search**.

The site counts damage and defences as they would be at 20% quality, so the search does too ("Q20" in the window).

## Updates and repair

The plugin keeps its item data right by itself:

- Twice a day it gets the trade site's own lists of modifiers, items and currencies, so a patch's new ones work on its first day. This can be turned off in the settings. The rest of the item data comes with each version of the plugin; nothing is downloaded from this repository.
- Downloads are checked before use and at every start. A damaged file is deleted and replaced; until then the data that came with the plugin is used.
- If the site does not know a part of a search, the plugin leaves that part out, searches again and looks for new data.
- A league that ended gives way to the current one, a failed request is tried again, and a damaged settings file is set aside.
- **Repair**, in the settings, deletes everything downloaded and gets it again.

## Build

You only need this to change the plugin: the [releases](https://github.com/cleo-dev/PriceCheck/releases) have it ready.

### What to install

Windows 10 or 11 (64-bit) and one of these, both free:

- [Visual Studio 2022](https://visualstudio.microsoft.com/vs/older-downloads/) (Community is enough), or
- only its Build Tools, without the editor: "Build Tools for Visual Studio 2022", on the same page.

In the installer, tick **Desktop development with C++** and leave its default options on. Nothing else is needed to compile. Python 3 is only for the scripts in `tools/`.

### Step by step

1. Get the code: `git clone https://github.com/cleo-dev/PriceCheck.git`, or **Code > Download ZIP** on GitHub and extract it.
2. Compile it, in one of two ways:
   - **In Visual Studio**: open `PriceCheck.sln`, choose **Release** and **x64** at the top, then **Build > Build Solution**.
   - **In a terminal**: open **Developer Command Prompt for VS 2022** from the Start menu (a plain terminal usually does not find `msbuild`), go to the folder and run:

     ```
     cd C:\path\to\PriceCheck
     msbuild PriceCheck.sln -p:Configuration=Release -p:Platform=x64
     ```
3. The plugin is in `x64\Release\Plugins\PriceCheck`. `PriceCheck.dll` needs the `lang` and `data` folders beside it: copy the three together. The other files there are not needed.

### Without installing anything

GitHub can compile it for you:

1. **Fork** this repository. In your fork, open **Actions** and enable the workflows.
2. Choose **build > Run workflow**. Every push to `main` starts it too.
3. When it is done, open the run and download **PriceCheck** under **Artifacts**: a zip with the DLL and its folders.

### Common errors

| Message | What to do |
|---|---|
| `'msbuild' is not recognized` | Use the Developer Command Prompt for VS 2022, not a plain terminal. |
| `MSB8020`: the build tools for v143 cannot be found | In the installer, add "MSVC v143 - VS 2022 C++ x64/x86 build tools". A newer Visual Studio needs it as well. |
| `MSB8036`: the Windows SDK was not found | In the installer, add a Windows 10 or 11 SDK. |
| `LNK1104`: cannot open `PriceCheck.dll` | A program is using the DLL. Close it and compile again. |
| The window has no texts, or the plugin finds no item data | The `lang` and `data` folders are not beside the DLL. |

### Tests and tools

GitHub Actions compiles and tests every push. A tag `vX.Y.Z`, equal to the version in `PriceCheck.cpp`, publishes the release with the notes of `RELEASE_NOTES.md`. The commands below run in any terminal, in the project's folder; the two `.cmd` files find the compiler by themselves.

| Command | What for |
|---|---|
| `tests\run.cmd` | Tests, offline. With `--live` it also uses the trade site, poe.ninja and the image server; `--live-data` is the same without searches. |
| `tests\preview.cmd` | Builds a program that draws the window into images, without the game. |
| `python tools/build_data.py` | Updates `data/` from Exiled Exchange 2 (the `data` workflow does it every day, for the next version). |
| `python tools/plugin_i18n/gen.py Plugins/PriceCheck` | Remakes the text header after a change to `lang/en.json`. With `--gate` it checks that every language has every text, as GitHub does. |

## License

[MIT](LICENSE). The headers in `POEFixer/plugin_sdk` and `POEFixer/core` belong to their author and are here only to compile the plugin. The work of others in the plugin is listed in [THIRD_PARTY_NOTICES.txt](Plugins/PriceCheck/data/THIRD_PARTY_NOTICES.txt).

This project is not affiliated with Grinding Gear Games.
