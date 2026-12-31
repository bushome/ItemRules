# ItemRules (ASE)

An [AseApi](https://github.com/bushome/AseApi-Aquatica) plugin for ARK: Survival Evolved servers. It changes
the weight and the durability loss of item classes listed in `config.json`, by changing the class once
instead of touching every item as it moves.

## How it works

1. `config.json` lists item classes, each with any of `WeightMultiplier`, `DurabilityLossMultiplier`,
   `ArmorMultiplier` and `MaxDurabilityMultiplier`.
2. For each one the plugin loads the class and changes two values on it:
   - **weight:** `BaseItemWeight` on the class default object;
   - **durability loss:** `DurabilityDecreaseMultiplier` on the class default object.

   The value written is always the class's original value times the multiplier. Applying twice changes
   nothing, and `ItemRules.Reload` or unloading the plugin puts the original values back.
3. This happens when the game mode starts (a hook on `AShooterGameMode::InitGame`, before the game's own
   code runs). The game loads the save inside that call, so the classes are changed before any saved item is. If the plugin is loaded later, or
   `General.ApplyBeforeWorldLoad` is false, the first second after the map is up does it instead.
4. Every `General.VerifySeconds` the classes are looked at again. A class the game unloaded and loaded again
   comes back with its own values; it gets its rule again and the log says so. Each value is always its first original
   times the multiplier, so a mod or another plugin that writes to the same class cannot make it add up.
5. Armor and maximum durability (`ArmorMultiplier`, `MaxDurabilityMultiplier`) scale the base value
   of the item's Armor / MaxDurability stat on the class. Items copy their class's stat values when
   they are created or loaded, so new items get the change at once and items already in the save after
   a restart. The client's item tooltip keeps showing the stock armor and durability (as with weight).
   `ItemRules.Status all` from the admin console shows, for each carried item with such a rule, the
   value the server uses and the stock value.
6. Every item carries its own copy of its class's durability loss, so the plugin also sets it on the item right
   before the item wears (a hook on `UPrimalItem::AddItemDurability`). Items made before an `ItemRules.Reload`
   follow the new rule from their next wear on.
7. `EquipmentTypes` rules cover every item class of one equipment type, e.g. every weapon
   (`Weapon`). Fifteen seconds after the map is up the plugin looks through the loaded classes once
   and applies the rule to each matching item class. A class loaded later gets it the first time one of its
   items wears. A class with its own `DurabilityLossMultiplier` under `Items` keeps that.
8. A dish or drink made from a player's own recipe weighs its class's base weight plus something for every
   ingredient, which the game adds on the item. A `WeightMultiplier` on the recipe class covers both parts,
   through a hook on `UPrimalItem::CalcRecipeStats`. Changing it reaches items made or loaded afterwards.
9. Nothing hooks inventories or item moves; the durability hook does a few lookups each time an item wears.

A class that isn't on the map (a mod that isn't loaded there) is skipped and listed by `ItemRules.Status all`.

## What to check after installing

Turn off any other plugin's weight, armor and durability rules for the same items first: two plugins changing the same
item would both apply. Then:

1. **Start-up:** the log line `Applied N of M rule(s) at game mode start` and, with `General.Verbose` on, the list under it.
2. **Weight of new items:** spawn a listed resource; its weight in the inventory follows the multiplier.
3. **Weight of saved items:** items of a listed class that were already in the save. `ItemRules.Status all` from
   the admin console compares each carried item with its class and marks any that differ.
4. **Inventory totals:** the character's and a storage box's total weight after a restart.
5. **Durability:** add a `DurabilityLossMultiplier` rule for a weapon or armor piece (none is shipped), use it
   and compare the wear with an unlisted one. Check one that was already in the save too.
6. **Reload:** change a multiplier, `ItemRules.Reload`, check the item again: wear changes at once, weight on
   newly made items and on saved ones after a restart.
7. **Reapplied count:** after an hour of play `ItemRules.Status` shows whether any class had to be redone.
8. **Equipment types:** with `{ "Type": "Weapon", "DurabilityLossMultiplier": 0.2 }`, the log line
   `Equipment-type rules applied to N class(es)` about 15 s after start; fire a gun
   24 times and check that it loses about a fifth of the durability it loses without the rule.

## Build

**Shared API checkout (optional):** the project builds against `extern\AseApi` by default. To build several plugins against one shared AseApi checkout instead, set the MSBuild property `AseApiDir` to that folder, for example in a `Directory.Build.props` placed above the repo; the submodule then doesn't need to be checked out.

Requirements: Visual Studio 2026 with the "Desktop development with C++" workload (v145 toolset), and Git.

AseApi is a git submodule at `extern\AseApi`. After cloning the repository:

```
git submodule update --init --recursive
```

Then open `ItemRules.sln`, select **Release / x64**, build. `ArkApi.lib` ships inside the AseApi repo
(`extern\AseApi\out_lib\`), so there is nothing to build or copy first.

No vcpkg packages are needed: ArkServerApi bundles the fmt copy its headers use.

The result is `out\ItemRules\`, containing `ItemRules.dll`, its `.pdb`, `PluginInfo.json`, `config.json`,
`config.commented.json` and `THIRD-PARTY-NOTICES.md`.

## Differences from the ASA build

- Durability loss is an ordinary item property here instead of shared class data, so it is also set on the item
  when the item wears. The ASA build hooks `EquippedItem` instead, to find classes loaded late.
- The equipment types `Pet`, `Cart` and `Gear` don't exist; an entry for one is skipped with a warning.
- The shipped config has the weight rules only, for items that exist in ASE.
- Hook names have no parameter list (ArkServerApi reads them from the server's PDB).
- Hot reload uses the `.ArkApi` file extension.
- `src\RulesLogic.h` and `src\PluginGuards.h` are the same as the ASA build; keep them in sync.

## Install

**VC++ runtime:** built with the v145 toolset (Visual Studio 2026) and `_DISABLE_CONSTEXPR_MUTEX_CONSTRUCTOR`, so it also runs on servers with an older Visual C++ runtime. If the server crashes inside `std::mutex` or reports a missing `msvcp140.dll` entry point after installing, install the current Visual C++ Redistributable (x64).

1. Copy the `out\ItemRules` folder to `ShooterGame\Binaries\Win64\ArkApi\Plugins\`. The folder and the DLL
   must keep the same name.
2. Edit `config.json`, then start the server.

To update a running server, drop the new build in as `ItemRules.dll.ArkApi` (the build produces that copy
too). If automatic plugin reloading is enabled in ArkApi's own `config.json`, ArkApi swaps it in.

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
| `EquipmentTypes[].Type` | | `Hat`, `Shirt`, `Pants`, `Boots`, `Gloves`, `DinoSaddle`, `Trophy`, `Costume`, `Shield`, `Weapon` or `Snapshot`. |
| `EquipmentTypes[].DurabilityLossMultiplier` | | 0 to 100, for every item class of that type. None shipped; e.g. `Weapon` with 0.2 for a fifth of the wear. Saddles have no durability in ARK: Survival Evolved, so a `DinoSaddle` rule changes nothing. |

An entry with a bad value, no multiplier, or a path listed twice is skipped with a warning in the log.

## Commands

Admin console commands (`cheat ItemRules.Status`); both also work over RCON.

| Command | What it does |
|---|---|
| `ItemRules.Status` | Applied and configured rule counts, when the rules were applied, and whether rules needed to be reapplied. |
| `ItemRules.Status all` | Lists missing classes and the original and current values for applied rules. From the admin console it also compares the weight of the items you carry with the weight on their classes. |
| `ItemRules.Reload` | Re-reads `config.json`, puts the old rules' classes back to their own values and applies the new rules. A broken file keeps the old settings and reports the error. |

## Tests

`tests\logic_tests.cpp` covers config parsing, item path handling and the status text. It needs no game and
no Windows. From a Visual Studio developer prompt in this folder:

```
cl /std:c++20 /EHsc /I extern\AseApi\version\Core\Public /I src tests\logic_tests.cpp
logic_tests.exe configs\config.json --shipped
logic_tests.exe configs\config.commented.json --shipped
```

## Files

| File | Purpose |
|---|---|
| `src\Main.cpp` | Loading the classes, applying and restoring rules, the game mode and durability hooks, timer, commands. |
| `src\RulesLogic.h` | Config parsing, item path handling, status formatting. No game dependencies. |
| `configs\config.json` | Default configuration. |
| `configs\config.commented.json` | The same configuration with every setting explained. Not read by the plugin. |
| `configs\PluginInfo.json` | Plugin metadata read by ArkApi. |
| `tests\logic_tests.cpp` | Stand-alone tests for `RulesLogic.h` and the shipped config. |
| `extern\AseApi` | AseApi submodule the plugin builds against. |
