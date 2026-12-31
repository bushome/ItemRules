# ItemRules (ASA)

An [AsaApi](https://github.com/bushome/AsaApi) plugin for ARK: Survival Ascended servers. It changes
the weight and the durability loss of item classes listed in `config.json`, by changing the class once
instead of touching every item as it moves.

## How it works

1. `config.json` lists item classes, each with any of `WeightMultiplier`, `DurabilityLossMultiplier`,
   `ArmorMultiplier` and `MaxDurabilityMultiplier`.
2. For each one the plugin loads the class and changes two values on it:
   - **weight:** `BaseItemWeight` on the class default object;
   - **durability loss:** `DurabilityDecreaseMultiplier` in the class's sparse class data.

   The value written is always the class's original value times the multiplier. Applying twice changes
   nothing, and `ItemRules.Reload` or unloading the plugin puts the original values back.

   The game copies only some values from a class to a new item: those that differ from the defaults in
   its C++ code. Stone and wood have the default weight (0.5), so after a change the plugin has the game
   build that list again. Items that already exist keep their weight until the next restart.
3. This happens when the game mode starts (a hook on `AShooterGameMode::InitGame`, before the game's own
   code runs), so the classes are changed before the world is set up. If the plugin is loaded later, or
   `General.ApplyBeforeWorldLoad` is false, the first second after the map is up does it instead.
4. Every `General.VerifySeconds` the classes are looked at again. A class the game unloaded and loaded again
   comes back with its own values; it gets its rule again and the log says so. Each value is always its first original
   times the multiplier, so a mod or another plugin that writes to the same class cannot make it add up.
5. Armor and maximum durability (`ArmorMultiplier`, `MaxDurabilityMultiplier`) scale the base value
   of the item's Armor / MaxDurability stat on the class. A changed rule reaches items, new and old, after
   a server restart; `ItemRules.Reload` alone isn't enough for these two. The client's item tooltip keeps showing the stock armor and durability (as with weight).
   `ItemRules.Status all` from the admin console shows, for each carried item with such a rule, the
   value the server uses and the stock value.
6. `EquipmentTypes` rules cover every item class of one equipment type, e.g. every saddle
   (`DinoSaddle`). Fifteen seconds after the map is up the plugin looks through the loaded classes once
   and applies the rule to each matching item class. A class loaded later (a saddle type nobody had in
   the save) gets it the first time one of its items is equipped, through a hook on
   `UPrimalItem::EquippedItem`. A class with its own `DurabilityLossMultiplier` under `Items` keeps that.
7. A dish or drink made from a player's own recipe weighs its class's base weight (0.1) plus something for every
   ingredient, which the game adds on the item when it is made or loaded. A `WeightMultiplier` on the
   recipe class (`PrimalItemCustomFoodRecipe_Type1` to `Type3`, `PrimalItemCustomDrinkRecipe_Type1` and `Type2`) covers
   both parts, through a hook on `UPrimalItem::CalcRecipeStats`. Changing it reaches items made or loaded afterwards.
8. Nothing hooks inventories or item moves; the equip hook only does a set lookup once a class is known.

A class that isn't on the map (a mod that isn't loaded there) is skipped and listed by `ItemRules.Status all`.

## What to check after installing

Turn off any other plugin's weight, armor and durability rules for the same items first: two plugins changing the same
item would both apply. Then:

1. **Start-up:** the log line `Applied N of M rule(s) at game mode start` and, with `General.Verbose` on, the list under it.
2. **Weight of new items:** spawn a listed resource; its weight in the inventory follows the multiplier.
   Check stone or wood (stock weight 0.5) and one with another stock weight, e.g. black pearls.
3. **Weight of saved items:** items of a listed class that were already in the save. `ItemRules.Status all` from
   the admin console compares each carried item with its class and marks any that differ.
4. **Inventory totals:** the character's and a storage box's total weight after a restart.
5. **Durability:** use a listed weapon, take hits in a listed armor piece; compare the wear with an unlisted
   one.
6. **Reload:** change a multiplier, `ItemRules.Reload`, check the item again.
7. **Reapplied count:** after an hour of play `ItemRules.Status` shows whether any class had to be redone.
8. **Saddles:** the log line `Equipment-type rules applied to N class(es)` about 15 s after start;
   ride a saddled creature into a fight and check the saddle's durability doesn't drop; equip a
   saddle type nobody had and check the log names it.

## Build

**Shared API checkout (optional):** the project builds against `extern\AsaApi` by default. To build several plugins against one shared AsaApi checkout instead, set the MSBuild property `AsaApiDir` to that folder, for example in a `Directory.Build.props` placed above the repo; the submodule then doesn't need to be checked out.

Requirements: Visual Studio 2026 with the "Desktop development with C++" workload (v145 toolset), and Git.

AsaApi is a git submodule at `extern\AsaApi`. After cloning the repository:

```
git submodule update --init --recursive
```

1. Build `extern\AsaApi\AsaApi.sln` (**Release / x64**) so `AsaApi.lib` lands in `extern\AsaApi\out_lib\`,
   or copy `AsaApi.lib` there from the `Lib` folder of the AsaApi release zip your servers run.
2. Open `ItemRules.sln`, select **Release / x64**, build.

`fmt` comes from vcpkg through the manifest in `vcpkg.json` (Visual Studio's bundled vcpkg; triplet
`x64-windows-static-md`).

The result is `out\ItemRules\`, containing `ItemRules.dll`, its `.pdb`, `PluginInfo.json`, `config.json`,
`config.commented.json` and `THIRD-PARTY-NOTICES.md`.

## Install

**VC++ runtime:** built with the v145 toolset (Visual Studio 2026) and `_DISABLE_CONSTEXPR_MUTEX_CONSTRUCTOR`, the same as AsaApi, so it also runs on servers with an older Visual C++ runtime. If the server crashes inside `std::mutex` or reports a missing `msvcp140.dll` entry point after installing, update the VC++ runtime DLLs in `ShooterGame\Binaries\Win64` (the latest files are in [ASABinaries](https://github.com/bushome/ASABinaries)) or install the current Visual C++ Redistributable (x64).

1. Copy the `out\ItemRules` folder to `ShooterGame\Binaries\Win64\ArkApi\Plugins\`. The folder and the DLL
   must keep the same name.
2. Edit `config.json`, then start the server.

## config.json

Comments are allowed. `configs\config.commented.json` has the same values with every setting explained.

| Setting | Default | Meaning |
|---|---|---|
| `General.ApplyBeforeWorldLoad` | true | Change the classes when the game mode starts. false = wait for the first second after the map is up. |
| `General.Verbose` | false | false: the log gets summaries, warnings and errors only. true: also every rule and class with its values, classes the game reloaded, and `ItemRules.Status` output. |
| `General.VerifySeconds` | 60 | 0 = off. Otherwise look at every listed class again on this interval and redo any the game reloaded. |
| `Items[].Item` | | The item's blueprint path, `Blueprint'/Game/.../Name.Name'`. The bare path and the `_C` class form work too. |
| `Items[].WeightMultiplier` | not set | 0 to 100. Multiplies the class's base weight, and for a custom recipe its ingredients' weight too. Leave out to keep the weight. |
| `Items[].DurabilityLossMultiplier` | not set | 0 to 100. Multiplies how fast the item loses durability; 0 = never wears. Leave out to keep the wear. |
| `Items[].ArmorMultiplier` | not set | 0 to 100. Multiplies the class's armor value (5 = five times). |
| `Items[].MaxDurabilityMultiplier` | not set | 0 to 100. Multiplies the class's maximum durability (2 = twice). |
| `EquipmentTypes[].Type` | | `Hat`, `Shirt`, `Pants`, `Boots`, `Gloves`, `DinoSaddle`, `Trophy`, `Costume`, `Shield`, `Weapon`, `Snapshot`, `Pet`, `Cart` or `Gear`. |
| `EquipmentTypes[].DurabilityLossMultiplier` | | 0 to 100, for every item class of that type. Shipped: `DinoSaddle` 0 (saddles never wear). |

An entry with a bad value, no multiplier, or a path listed twice is skipped with a warning in the log.

## Commands

Admin console commands (`cheat ItemRules.Status`); both also work over RCON.

| Command | What it does |
|---|---|
| `ItemRules.Status` | Applied and configured rule counts, when the rules were applied, and whether rules needed to be reapplied. |
| `ItemRules.Status all` | Lists missing classes and the original and current values for applied rules. From the admin console it also compares the weight of the items you carry with the weight on their classes. |
| `ItemRules.Reload` | Re-reads `config.json`, puts the old rules' classes back to their own values and applies the new rules. A broken file keeps the old settings and reports the error. Changed `ArmorMultiplier` and `MaxDurabilityMultiplier` values reach items only after a server restart; the reply says so when it applies. |

## Tests

`tests\logic_tests.cpp` covers config parsing, item path handling and the status text. It needs no game and
no Windows. From a Visual Studio developer prompt in this folder:

```
cl /std:c++20 /EHsc /I extern\AsaApi\AsaApi\Core\Public /I src tests\logic_tests.cpp
logic_tests.exe configs\config.json --shipped
logic_tests.exe configs\config.commented.json --shipped
```

## Files

| File | Purpose |
|---|---|
| `src\Main.cpp` | Loading the classes, applying and restoring rules, the game mode hook, timer, commands. |
| `src\RulesLogic.h` | Config parsing, item path handling, status formatting. No game dependencies. |
| `configs\config.json` | Default configuration. |
| `configs\config.commented.json` | The same configuration with every setting explained. Not read by the plugin. |
| `configs\PluginInfo.json` | Plugin metadata read by AsaApi. |
| `tests\logic_tests.cpp` | Stand-alone tests for `RulesLogic.h` and the shipped config. |
| `vcpkg.json` | vcpkg manifest (fmt). |
| `extern\AsaApi` | AsaApi submodule the plugin builds against. |
