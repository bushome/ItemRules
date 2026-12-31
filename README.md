```
 _____ _
|_   _| |
  | | | |_ ___ _ __ ___                 ___________
  | | | __/ _ \ '_ ` _ \                     |
 _| |_| ||  __/ | | | | |                ____|____
 \___/ \__\___|_| |_| |_|               /    |    \
______      _                          /     |     \
| ___ \    | |                      __/__    |    __\__
| |_/ /   _| | ___  ___             \___/    |    \___/
|    / | | | |/ _ \/ __|                     |
| |\ \ |_| | |  __/\__ \                  ___|___
\_| \_\__,_|_|\___||___/
```
Server plugin for ARK: Survival Ascended and ARK: Survival Evolved that changes how items behave per item class: how much they weigh
and how fast they lose durability.

Each rule is applied once, to the item class itself. Every item of that class then follows it, whether it was
just crafted, looted, or loaded from the save. Nothing runs when items move between inventories, so the rules
cost nothing during play.

- **Weight:** `WeightMultiplier` multiplies the class's base weight (0.2 = a fifth of the weight).
- **Durability loss:** `DurabilityLossMultiplier` multiplies how fast the item wears (0.25 = a quarter of the
  wear, 0 = never wears).

`ItemRules.Status` summarizes applied rules. `ItemRules.Status all` lists missing classes and rule values.
From the admin console, `Status all` also compares the weight of the items you carry with the weight on
their classes. `ItemRules.Reload` re-reads the config and puts changed or removed rules back to the game's own values.

- **Armor and maximum durability:** `ArmorMultiplier` and `MaxDurabilityMultiplier` multiply the item's own values.
- **Whole equipment types:** one rule for every saddle, for example.

**Status:** version 1.4, first release. [`ASA/README.md`](ASA/README.md) and [`ASE/README.md`](ASE/README.md) have a short list of what to check after installing.

**Last maintenance release before the server API's fmt/spdlog update.** Version 1.4 works on every API version and
fork that uses the old spdlog 0.16 / fmt 4.1, and stays available under Releases. The updated API is planned to keep
loading plugins built for the old one. Once the next version of this plugin is out, 1.4 is marked as deprecated and
gets no more patches.

| Folder | Game | Server API (submodule) |
|---|---|---|
| [`ASA`](ASA/README.md) | ARK: Survival Ascended | [AsaApi](https://github.com/bushome/AsaApi) at `ASA/extern/AsaApi` |
| [`ASE`](ASE/README.md) | ARK: Survival Evolved | [AseApi](https://github.com/bushome/AseApi-Aquatica) at `ASE/extern/AseApi` |

Clone with submodules:

```
git clone --recurse-submodules https://github.com/bushome/ItemRules.git
```

or, in an existing clone:

```
git submodule update --init --recursive
```

## Development

Developed with AI assistance (Claude Opus 5.5 and Codex GPT 6.2 Sol). Every change is reviewed and tested on a dedicated test server
before going live.
Work from 2026-12-21 onward uses Claude Opus 5.6 in place of Opus 5.5.
