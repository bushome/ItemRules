// ItemRules - per-item-class rules for ARK: Survival Ascended, applied to the class instead of to
// every item as it moves.
//
// How it works:
//   - config.json lists item classes with WeightMultiplier, DurabilityLossMultiplier, ArmorMultiplier and/or
//     MaxDurabilityMultiplier.
//   - For each one the plugin loads the class and changes these values on it, once:
//       weight           UPrimalItem::BaseItemWeight on the class default object
//       durability loss  DurabilityDecreaseMultiplier in the class's sparse class data
//       armor, max durability  InitialValueConstant of the Armor / MaxDurability item stat (CDO)
//     The value written is always the class's original value times the multiplier, so applying twice
//     changes nothing and a reload or unload puts the originals back.
//   - After changing a class default object the class's list of values to copy is built again
//     (RebuildCopyList), so new items really get the value.
//   - When: at game mode start (a hook on AShooterGameMode::InitGame, before the original runs), so
//     the classes are changed before the world is set up. If the plugin was loaded later, or
//     General.ApplyBeforeWorldLoad is false, the first one-second timer tick does it instead.
//   - Every General.VerifySeconds the classes are looked at again; one that came back with its
//     original values (the game unloaded and reloaded it) gets the rule again, and the log says so.
//   - EquipmentTypes rules (e.g. every DinoSaddle) apply to every item class of that type: one scan of
//     the loaded classes some seconds after the map is up, then a hook on UPrimalItem::EquippedItem
//     for classes loaded later (one set lookup per equip once a class has been seen).
//   - A dish or drink made from a player's own recipe adds up its ingredients' weight on the item itself
//     (UPrimalItem::CalcRecipeStats, once when the item is made or loaded). A hook after it applies the
//     recipe class's WeightMultiplier to that part too.
//   - Nothing hooks inventories or item moves. ItemRules.Status shows what was applied; from the admin
//     console it also checks the items you carry against their class.
//
// Everything runs on the game thread (the InitGame hook, AsaApi's one-second timer and the commands).

#include "API/ARK/Ark.h"

#include <array>
#include <chrono>
#include <fstream>
#include <sstream>
#include <map>
#include <string>
#include <unordered_map>
#include <vector>

#include "RulesLogic.h"
#include "PluginGuards.h"

#ifndef PROJECT_NAME
#define PROJECT_NAME "ItemRules"
#endif

namespace
{
	using namespace ItemRules;
	using Clock = std::chrono::steady_clock;

	const char* const kCmdReload = "ItemRules.Reload";
	const char* const kCmdStatus = "ItemRules.Status";
	const char* const kTimerId = "ItemRules.Timer";
	const char* const kHookInitGame = "AShooterGameMode.InitGame(FString&,FString&,FString&)";
	const char* const kHookEquipped = "UPrimalItem.EquippedItem()";
	const char* const kHookRecipe = "UPrimalItem.CalcRecipeStats()";
	constexpr int kTypeScanDelaySeconds = 15;  // after the map is up, so the save's item classes are loaded
	constexpr size_t kMaxInventoryLines = 20;

	Settings g_settings;
	bool g_settings_loaded = false;
	std::vector<RuleState> g_states;                      // one per g_settings.rules entry
	std::unordered_map<std::string, size_t> g_rule_index; // ItemKey -> rule

	bool g_applied = false;       // the rules have been applied at least once since load
	std::string g_applied_when;   // "game mode start" / "first timer tick" / "reload"
	double g_last_pass_ms = 0;
	int g_seconds_to_verify = 0;

	// Equipment-type rules (e.g. every saddle): one Rule per class found, with its state.
	std::vector<Rule> g_type_found;
	std::vector<RuleState> g_type_states;
	std::vector<int> g_type_of_found;             // equipment type of each found class
	// Classes already looked at, matching or not. The weak pointer tells whether the address still holds that class.
	std::unordered_map<UClass*, TWeakObjectPtr<UClass>> g_type_checked;
	bool g_type_scan_done = false;
	int g_seconds_to_type_scan = kTypeScanDelaySeconds;
	double g_type_scan_ms = 0;

	std::string ToUtf8(const FString& text)
	{
		return AsaApi::Tools::Utf8Encode(std::wstring(*text));
	}

	UWorld* World()
	{
		return AsaApi::GetApiUtils().GetWorld();
	}

	// ------------------------------------------------------------------------------------------
	// Applying rules
	// ------------------------------------------------------------------------------------------

	// The class default object of a rule's item class, or nullptr (state says why).
	UPrimalItem* DefaultItem(const Rule& rule, RuleState& state)
	{
		state.loaded = false;
		state.is_item = true;
		UClass* cls = UVictoryCore::BPLoadClass(FString(LoadPath(rule.item)));
		if (cls == nullptr)
			return nullptr;
		UClass* item_class = UPrimalItem::GetPrivateStaticClass();
		if (item_class == nullptr || !cls->IsChildOf(item_class))
		{
			state.is_item = false;
			return nullptr;
		}
		auto* item = static_cast<UPrimalItem*>(cls->GetDefaultObject(true));
		if (item == nullptr)
			return nullptr;
		state.loaded = true;
		return item;
	}

	// A new item starts with the values of the C++ constructor and then gets only the values on its
	// class's copy list: those that differed from the constructor's when the class was loaded. Stone and
	// wood weigh 0.5, which is also the constructor's weight, so weight is not on their list and a changed
	// weight on the class default object would never reach an item. The game's own function builds the list
	// again from the values the class has now.
	void RebuildCopyList(UPrimalItem* defaults)
	{
		UClass* cls = defaults->ClassPrivateField();
		UClass* blueprint_class = UBlueprintGeneratedClass::GetPrivateStaticClass();
		if (cls == nullptr || blueprint_class == nullptr || cls->ClassPrivateField() == nullptr
			|| !cls->ClassPrivateField()->IsChildOf(blueprint_class))
			return; // a C++ class has no such list
		static_cast<UBlueprintGeneratedClass*>(cls)->UpdateCustomPropertyListForPostConstruction();
	}

	// Writes original * multiplier (or the original, when restoring) to one rule's class.
	// Returns true when the class had come back with other values and was changed again.
	bool ApplyRule(const Rule& rule, RuleState& state, bool restore)
	{
		UPrimalItem* item = DefaultItem(rule, state);
		if (item == nullptr)
			return false;

		float& weight = item->BaseItemWeightField();
		FPrimalItemSparseClassData* sparse = rule.durability_loss ? item->GetMutablePrimalItemSparseClassData() : nullptr;
		float* durability = sparse != nullptr ? &sparse->DurabilityDecreaseMultiplierField() : nullptr;
		// Armor and maximum durability: the base value (InitialValueConstant) of their item stat. Every
		// item copies its class's stat infos when it is created or loaded, so this reaches items made
		// or loaded after the change (a restart for items already in the save).
		FItemStatInfo* stats = (rule.armor || rule.max_durability) ? item->ItemStatInfosField()() : nullptr;
		float* armor = (stats != nullptr && rule.armor) ? &stats[EPrimalItemStat::Armor].InitialValueConstantField() : nullptr;
		float* max_durability = (stats != nullptr && rule.max_durability) ? &stats[EPrimalItemStat::MaxDurability].InitialValueConstantField() : nullptr;

		// The values on the class default object before and after: only a real change needs a new copy list.
		const auto object_values = [&]
		{
			return std::array<float, 3>{ weight, armor != nullptr ? *armor : 0.0f, max_durability != nullptr ? *max_durability : 0.0f };
		};
		const std::array<float, 3> before = object_values();

		bool came_back = false;
		if (rule.weight)
			came_back |= ApplyValue(weight, *rule.weight, restore, state.have_weight, state.weight_original, state.weight_now);
		if (durability != nullptr)
			came_back |= ApplyValue(*durability, *rule.durability_loss, restore, state.have_durability, state.durability_original, state.durability_now);
		if (armor != nullptr)
			came_back |= ApplyValue(*armor, *rule.armor, restore, state.have_armor, state.armor_original, state.armor_now);
		if (max_durability != nullptr)
			came_back |= ApplyValue(*max_durability, *rule.max_durability, restore, state.have_max_durability, state.max_durability_original,
				state.max_durability_now);
		if (object_values() != before)
			RebuildCopyList(item);
		if (came_back)
			++state.reapplied;
		return came_back;
	}

	struct PassResult
	{
		size_t applied = 0;
		size_t missing = 0;
		size_t came_back = 0;
	};

	PassResult ApplyAll(bool restore)
	{
		const auto started = Clock::now();
		PassResult result;
		for (size_t i = 0; i < g_settings.rules.size(); ++i)
		{
			const Rule& rule = g_settings.rules[i];
			RuleState& state = g_states[i];
			const bool came_back = ApplyRule(rule, state, restore);
			if (!state.loaded)
			{
				++result.missing;
				continue;
			}
			++result.applied;
			if (came_back)
			{
				++result.came_back;
				if (g_settings.verbose)
					Log::GetLog()->info("{} was reloaded by the game; rule applied again ({})", ShortName(rule.item), FormatRule(rule, state));
			}
		}
		for (size_t i = 0; i < g_type_found.size(); ++i)
		{
			const bool came_back = ApplyRule(g_type_found[i], g_type_states[i], restore);
			if (g_type_states[i].loaded && came_back && g_settings.verbose)
				Log::GetLog()->info("{} was reloaded by the game; rule applied again ({})", ShortName(g_type_found[i].item),
					FormatRule(g_type_found[i], g_type_states[i]));
		}
		g_last_pass_ms = std::chrono::duration<double, std::milli>(Clock::now() - started).count();
		return result;
	}

	// ------------------------------------------------------------------------------------------
	// Equipment-type rules
	// ------------------------------------------------------------------------------------------

	bool StartsWith(const std::string& text, const char* prefix)
	{
		return text.rfind(prefix, 0) == 0;
	}

	// Looks at one class once. An item class of a listed equipment type gets that type's rule, unless
	// its own Items entry already sets the same thing. True when a rule was applied.
	bool ConsiderClassForTypes(UClass* cls)
	{
		if (g_settings.type_rules.empty() || cls == nullptr)
			return false;
		TWeakObjectPtr<UClass>& checked = g_type_checked[cls];
		if (checked.Get() == cls)
			return false;
		checked = GetWeakReference(cls);
		UClass* item_class = UPrimalItem::GetPrivateStaticClass();
		if (item_class == nullptr || cls == item_class || !cls->IsChildOf(item_class))
			return false;
		// Editor/loader leftovers, never real item classes.
		const std::string name = cls->NameField().ToString().ToString();
		if (StartsWith(name, "SKEL_") || StartsWith(name, "REINST_") || StartsWith(name, "TRASHCLASS_") || StartsWith(name, "PLACEHOLDER"))
			return false;
		auto* defaults = static_cast<UPrimalItem*>(cls->ClassDefaultObjectField());
		if (defaults == nullptr)
			return false;
		const int type = *reinterpret_cast<const unsigned char*>(&defaults->MyEquipmentTypeField());
		const TypeRule* type_rule = nullptr;
		for (const TypeRule& candidate : g_settings.type_rules)
			if (candidate.type_index == type)
				type_rule = &candidate;
		if (type_rule == nullptr)
			return false;

		Rule rule;
		rule.item = ToUtf8(AsaApi::IApiUtils::GetClassBlueprint(cls));
		rule.key = ItemKey(rule.item);
		if (rule.key.empty())
			return false;
		const auto own = g_rule_index.find(rule.key);
		if (own != g_rule_index.end() && g_settings.rules[own->second].durability_loss)
			return false;  // its own entry decides
		// The game loaded a class again that already has its rule: that rule goes on with the original it knows.
		for (size_t i = 0; i < g_type_found.size(); ++i)
		{
			if (g_type_found[i].key == rule.key)
			{
				ApplyRule(g_type_found[i], g_type_states[i], false);
				return false;
			}
		}
		rule.durability_loss = type_rule->durability_loss;

		RuleState state;
		ApplyRule(rule, state, false);
		if (!state.loaded)
			return false;
		if (g_settings.verbose)
			Log::GetLog()->info("  {} ({}): {}", ShortName(rule.item), type_rule->type, FormatRule(rule, state));
		g_type_found.push_back(std::move(rule));
		g_type_states.push_back(state);
		g_type_of_found.push_back(type);
		return true;
	}

	// Every item class loaded right now. Runs once, some seconds after the map is up; classes loaded
	// later are picked up when one of their items is equipped (the EquippedItem hook).
	void ScanTypes()
	{
		g_type_scan_done = true;
		if (g_settings.type_rules.empty())
			return;
		const auto started = Clock::now();
		TArray<UObject*, TSizedDefaultAllocator<32>> classes;
		Globals::GetObjectsOfClass(UClass::StaticClass(), classes, true, EObjectFlags::RF_ClassDefaultObject, EInternalObjectFlags::Garbage);
		if (g_settings.verbose)
			Log::GetLog()->info("Equipment-type rules: looking at {} loaded classes", classes.Num());
		size_t found = 0;
		for (UObject* object : classes)
			if (ConsiderClassForTypes(static_cast<UClass*>(object)))
				++found;
		g_type_scan_ms = std::chrono::duration<double, std::milli>(Clock::now() - started).count();
		Log::GetLog()->info("Equipment-type rules applied to {} class(es) in {:.1f} ms", found, g_type_scan_ms);
	}

	void ApplyFirst(const char* when)
	{
		const PassResult result = ApplyAll(false);
		g_applied = true;
		g_applied_when = when;
		g_seconds_to_verify = g_settings.verify_seconds;
		Log::GetLog()->info("Applied {} of {} rule(s) at {} in {:.2f} ms; {} class(es) not found",
			result.applied, g_settings.rules.size(), when, g_last_pass_ms, result.missing);
		if (g_settings.verbose)
			for (size_t i = 0; i < g_settings.rules.size(); ++i)
				Log::GetLog()->info("  {}", FormatRule(g_settings.rules[i], g_states[i]));
	}

	void RestoreAll()
	{
		if (!g_applied)
			return;
		ApplyAll(true);
	}

	void ForgetTypeClasses()
	{
		g_type_found.clear();
		g_type_states.clear();
		g_type_of_found.clear();
		g_type_checked.clear();
		g_type_scan_done = false;
		g_seconds_to_type_scan = kTypeScanDelaySeconds;
	}

	// ------------------------------------------------------------------------------------------
	// Config
	// ------------------------------------------------------------------------------------------

	bool ReloadSettings(std::string& error)
	{
		try
		{
			const std::string path = AsaApi::Tools::GetCurrentDir() + "/ArkApi/Plugins/" PROJECT_NAME "/config.json";
			std::ifstream file(path);
			if (!file.is_open())
				throw std::runtime_error("cannot open " + path);

			nlohmann::json root;
			try
			{
				// Last argument: allow // and /* */ comments in config.json.
				root = nlohmann::json::parse(file, nullptr, true, true);
			}
			catch (const nlohmann::json::exception& json_error)
			{
				throw std::runtime_error(std::string("config.json is not valid JSON: ") + json_error.what());
			}

			Settings settings = ParseSettings(root);
			for (const std::string& warning : settings.warnings)
				Log::GetLog()->warn("Config: {}", warning);

			// The new file is good: put the old rules' classes back, then switch over.
			const bool reapply = g_applied;
			RestoreAll();
			ForgetTypeClasses();
			g_settings = std::move(settings);
			g_settings_loaded = true;
			g_states.assign(g_settings.rules.size(), RuleState{});
			g_rule_index.clear();
			for (size_t i = 0; i < g_settings.rules.size(); ++i)
				g_rule_index.emplace(g_settings.rules[i].key, i);
			g_applied = false;
			if (reapply && World() != nullptr)
				ApplyFirst("reload");
			return true;
		}
		catch (const std::exception& exception)
		{
			error = exception.what();
			return false;
		}
	}

	// ------------------------------------------------------------------------------------------
	// Timer
	// ------------------------------------------------------------------------------------------

	void SafeTimer()
	{
		try
		{
			if (!g_settings_loaded || World() == nullptr)
				return;
			if (!g_applied)
			{
				ApplyFirst("first timer tick");
				return;
			}
			if (!g_type_scan_done && --g_seconds_to_type_scan <= 0)
				ScanTypes();
			if (g_settings.verify_seconds > 0 && --g_seconds_to_verify <= 0)
			{
				g_seconds_to_verify = g_settings.verify_seconds;
				ApplyAll(false);
			}
		}
		catch (const std::exception& exception)
		{
			Log::GetLog()->error("Timer: {}", exception.what());
		}
	}

	// ------------------------------------------------------------------------------------------
	// Commands
	// ------------------------------------------------------------------------------------------

	std::string CommandArgument(const FString* command)
	{
		if (command == nullptr)
			return {};
		std::istringstream words(command->ToString());
		std::string word;
		words >> word; // the command itself
		std::string rest;
		std::getline(words, rest);
		return Trim(rest);
	}

	std::string StatusText(bool all)
	{
		if (!g_settings_loaded)
			return "ItemRules: config not loaded; fix config.json and run ItemRules.Reload";
		if (!g_applied)
			return "ItemRules: " + std::to_string(g_settings.rules.size()) + " rule(s) loaded, not applied yet (the map is still loading)";

		size_t applied = 0, reapplied = 0;
		std::string missing;
		for (size_t i = 0; i < g_settings.rules.size(); ++i)
		{
			if (g_states[i].loaded)
				++applied;
			else if (all)
				missing += "\n  " + FormatRule(g_settings.rules[i], g_states[i]);
			reapplied += static_cast<size_t>(g_states[i].reapplied);
		}
		std::ostringstream out;
		out << "ItemRules: " << applied << " of " << g_settings.rules.size() << " rule(s) applied at " << g_applied_when
			<< "; last pass " << Number(g_last_pass_ms) << " ms; reapplied " << reapplied << "x";
		out << missing;
		if (all)
		{
			for (size_t i = 0; i < g_settings.rules.size(); ++i)
				if (g_states[i].loaded)
					out << "\n  " << FormatRule(g_settings.rules[i], g_states[i]);
		}
		for (const TypeRule& type_rule : g_settings.type_rules)
		{
			size_t classes = 0, type_reapplied = 0;
			for (size_t i = 0; i < g_type_found.size(); ++i)
				if (g_type_of_found[i] == type_rule.type_index)
				{
					++classes;
					type_reapplied += static_cast<size_t>(g_type_states[i].reapplied);
				}
			out << "\nEvery " << type_rule.type << ": durability loss x" << Number(*type_rule.durability_loss) << ", ";
			if (!g_type_scan_done)
				out << "waiting for the class scan";
			else
				out << classes << " class(es) (scan " << Number(g_type_scan_ms) << " ms), reapplied " << type_reapplied << "x";
		}
		if (all)
		{
			for (size_t i = 0; i < g_type_found.size(); ++i)
				out << "\n  " << FormatRule(g_type_found[i], g_type_states[i]);
		}
		else if (!g_settings.rules.empty() || !g_type_found.empty())
			out << "\n" << kCmdStatus << " all shows rule details";
		return out.str();
	}

	// The admin's own items that have a rule: the value on the item against the value on its class.
	std::string InventoryText(AShooterPlayerController* player)
	{
		AShooterCharacter* character = player->GetPlayerCharacter();
		UPrimalInventoryComponent* inventory = character != nullptr ? character->MyInventoryComponentField() : nullptr;
		if (inventory == nullptr)
			return "Your items: no character";

		std::ostringstream out;
		std::unordered_set<size_t> shown;
		size_t mismatches = 0;
		for (auto* list : { &inventory->InventoryItemsField(), &inventory->EquippedItemsField() })
		{
			for (UPrimalItem* item : *list)
			{
				if (item == nullptr)
					continue;
				const auto found = g_rule_index.find(ItemKey(ToUtf8(AsaApi::IApiUtils::GetItemBlueprint(item))));
				if (found == g_rule_index.end() || !shown.insert(found->second).second)
					continue;
				const Rule& rule = g_settings.rules[found->second];
				const RuleState& state = g_states[found->second];
				const double on_item = item->BaseItemWeightField();
				// A custom recipe's item weight is its class's plus its ingredients', so the two always differ.
				const bool recipe = item->bIsCustomRecipe()();
				bool mismatch = rule.weight && state.loaded && !recipe && !Near(on_item, state.weight_now);
				std::string stat_text;
				FItemStatInfo* stats = item->ItemStatInfosField()();
				// The value the server uses now, and the same item's value with its class's stock base.
				auto stat_line = [&](const char* label, EPrimalItemStat::Type stat, double class_now, double class_original)
				{
					float& base = stats[stat].InitialValueConstantField();
					const float kept = base;
					if (state.loaded && !Near(kept, class_now))
						mismatch = true;
					const double now = item->GetItemStatModifier(stat);
					base = static_cast<float>(class_original);
					const double stock = item->GetItemStatModifier(stat);
					base = kept;
					stat_text += std::string("; ") + label + " " + Number(now) + " (stock " + Number(stock) +
						(stock != 0 ? ", x" + Number(now / stock) : std::string()) + ")";
				};
				if (stats != nullptr && rule.armor)
					stat_line("armor", EPrimalItemStat::Armor, state.armor_now, state.armor_original);
				if (stats != nullptr && rule.max_durability)
					stat_line("max durability", EPrimalItemStat::MaxDurability, state.max_durability_now, state.max_durability_original);
				if (mismatch)
					++mismatches;
				if (shown.size() > kMaxInventoryLines)
					continue;
				out << "\n  " << ShortName(rule.item) << " x" << item->ItemQuantityField();
				if (rule.weight)
					out << ": base weight on the item " << Number(on_item) << (recipe ? " (with its ingredients)" : "")
						<< ", on its class " << Number(state.weight_now)
						<< "; one weighs " << Number(item->GetItemWeight(true, false));
				else
					out << ":";
				out << stat_text << (mismatch ? " (DIFFERS FROM ITS CLASS: made before the change, or an armor/durability rule changed since the server started)" : "");
			}
		}
		if (shown.empty())
			return "Your items: none of them has a rule";
		std::string text = "Your items with a rule: " + std::to_string(shown.size()) + " class(es), " +
			std::to_string(mismatches) + " that differ from their class" + out.str();
		if (shown.size() > kMaxInventoryLines)
			text += "\n  ...and " + std::to_string(shown.size() - kMaxInventoryLines) + " more";
		return text;
	}

	// Every armor and maximum durability multiplier in the rules, to see whether a reload changed one.
	std::map<std::string, std::pair<double, double>> StatRules()
	{
		std::map<std::string, std::pair<double, double>> rules;
		for (const Rule& rule : g_settings.rules)
			if (rule.armor || rule.max_durability)
				rules[rule.key] = { rule.armor ? static_cast<double>(*rule.armor) : 1.0, rule.max_durability ? static_cast<double>(*rule.max_durability) : 1.0 };
		return rules;
	}

	std::string ReloadCommandText()
	{
		const auto stat_rules_before = StatRules();
		std::string error;
		if (!ReloadSettings(error))
		{
			Log::GetLog()->error("Config reload failed: {}", error);
			return "ItemRules reload failed, old settings kept: " + error;
		}
		std::string text = "ItemRules reloaded: " + std::to_string(g_settings.rules.size()) + " rule(s)";
		if (!g_settings.warnings.empty())
			text += "; " + std::to_string(g_settings.warnings.size()) + " warning(s) in the log";
		// The class changes at once and a new item starts with its values, but the finished item has the old ones
		// again (seen 2026-12-27). Native code doesn't write them after that, so it is most likely a Blueprint
		// calling SetItemStatInfo with values it knew from before. After a restart they are right.
		if (StatRules() != stat_rules_before)
		{
			Log::GetLog()->info("Armor or maximum durability rules changed: items get the new values after a restart");
			text += "; armor and maximum durability changes need a server restart to reach items";
		}
		return text;
	}

	void SendAdmin(AShooterPlayerController* player, const std::string& text, bool ok = true)
	{
		std::istringstream lines(text);
		std::string line;
		while (std::getline(lines, line))
		{
			const std::wstring wide = AsaApi::Tools::Utf8Decode(line);
			AsaApi::GetApiUtils().SendServerMessage(player, ok ? FColorList::Green : FColorList::Red, L"{}", wide.c_str());
		}
	}

	AShooterPlayerController* AdminFrom(APlayerController* controller)
	{
		auto* player = static_cast<AShooterPlayerController*>(controller);
		if (player == nullptr || !player->bIsAdmin()())
			return nullptr;
		return player;
	}

	void ConsoleStatus(APlayerController* controller, FString* command, bool)
	{
		AShooterPlayerController* admin = AdminFrom(controller);
		if (admin == nullptr)
			return;
		try
		{
			const bool all = ToLower(CommandArgument(command)) == "all";
			std::string text = StatusText(all);
			if (all && g_applied)
				text += "\n" + InventoryText(admin);
			if (g_settings.verbose)
				Log::GetLog()->info("{}", text);
			SendAdmin(admin, text);
		}
		catch (const std::exception& exception)
		{
			SendAdmin(admin, std::string("ItemRules.Status failed: ") + exception.what(), false);
		}
	}

	void ConsoleReload(APlayerController* controller, FString*, bool)
	{
		if (AShooterPlayerController* admin = AdminFrom(controller))
		{
			const std::string text = ReloadCommandText();
			SendAdmin(admin, text, text.find("failed") == std::string::npos);
		}
	}

	void RconReply(RCONClientConnection* connection, RCONPacket* packet, const std::string& text)
	{
		FString reply(text);
		connection->SendMessageW(packet->Id, 0, &reply);
	}

	void RconStatus(RCONClientConnection* connection, RCONPacket* packet, UWorld*)
	{
		RconReply(connection, packet, StatusText(ToLower(CommandArgument(&packet->Body)) == "all"));
	}

	void RconReload(RCONClientConnection* connection, RCONPacket* packet, UWorld*)
	{
		RconReply(connection, packet, ReloadCommandText());
	}
} // namespace

// Game mode start: change the classes before the world is set up.
DECLARE_HOOK(AShooterGameMode_InitGame, void, AShooterGameMode*, const FString&, const FString&, FString&);

void Hook_AShooterGameMode_InitGame(AShooterGameMode* game_mode, const FString& map_name, const FString& options, FString& error_message)
{
	try
	{
		if (g_settings_loaded && g_settings.apply_before_world_load && !g_applied)
			ApplyFirst("game mode start");
	}
	catch (const std::exception& exception)
	{
		Log::GetLog()->error("Applying at game mode start failed: {}", exception.what());
	}
	catch (...)
	{
		Log::GetLog()->error("Applying at game mode start failed: {}", "unknown exception");
	}
	AShooterGameMode_InitGame_original(game_mode, map_name, options, error_message);
}

// An item is equipped: an item class loaded after the scan gets its equipment-type rule here.
DECLARE_HOOK(UPrimalItem_EquippedItem, void, UPrimalItem*);

void Hook_UPrimalItem_EquippedItem(UPrimalItem* item)
{
	try
	{
		if (item != nullptr && g_applied && g_type_scan_done && !g_settings.type_rules.empty())
			ConsiderClassForTypes(item->ClassPrivateField());
	}
	catch (const std::exception& exception)
	{
		Log::GetLog()->error("EquippedItem: {}", exception.what());
	}
	catch (...)
	{
		Log::GetLog()->error("EquippedItem: {}", "unknown exception");
	}
	UPrimalItem_EquippedItem_original(item);
}

// Adds the ingredients' weight to a custom recipe's item, once per item object. Does nothing for other items.
DECLARE_HOOK(UPrimalItem_CalcRecipeStats, void, UPrimalItem*);

void Hook_UPrimalItem_CalcRecipeStats(UPrimalItem* item)
{
	const float before = item != nullptr ? item->BaseItemWeightField() : 0.0f;
	UPrimalItem_CalcRecipeStats_original(item);
	try
	{
		if (item == nullptr || !g_settings_loaded || item->BaseItemWeightField() == before)
			return;
		const auto found = g_rule_index.find(ItemKey(ToUtf8(AsaApi::IApiUtils::GetItemBlueprint(item))));
		if (found == g_rule_index.end() || !g_settings.rules[found->second].weight)
			return;
		float& weight = item->BaseItemWeightField();
		weight = static_cast<float>(RecipeWeight(before, weight, *g_settings.rules[found->second].weight));
	}
	catch (const std::exception& exception)
	{
		Log::GetLog()->error("CalcRecipeStats: {}", exception.what());
	}
	catch (...)
	{
		Log::GetLog()->error("CalcRecipeStats: {}", "unknown exception");
	}
}

namespace
{
	// Everything registered with the API (PluginGuards.h). Destroying it removes the commands and
	// the timer first, then disables the hooks (members are destroyed in reverse order).
	struct Registrations
	{
		std::vector<PluginGuards::HookGuard> hooks;
		std::vector<PluginGuards::Registration> commands; // status/reload commands and the timer
	};
	std::unique_ptr<Registrations> g_registrations; // created in Plugin_Init, destroyed in Plugin_Unload

	// Installs a hook the plugin can run without: returns an empty guard if SetHook fails.
	template <class Detour, class Original>
	PluginGuards::HookGuard TryHook(const char* name, Detour detour, Original** original)
	{
		try
		{
			return PluginGuards::HookGuard(name, detour, original);
		}
		catch (const std::exception&)
		{
			return {};
		}
	}
} // namespace

// Called by AsaApi when the plugin is loaded.
extern "C" __declspec(dllexport) void Plugin_Init()
{
	Log::Get().Init(PROJECT_NAME);

	std::string error;
	if (!ReloadSettings(error))
		Log::GetLog()->error("Config not loaded: {}; fix config.json and run {}", error, kCmdReload);

	g_registrations = std::make_unique<Registrations>();
	auto& hooks = g_registrations->hooks;
	hooks.push_back(TryHook(kHookInitGame, &Hook_AShooterGameMode_InitGame, &AShooterGameMode_InitGame_original));
	if (!hooks.back().Installed())
		Log::GetLog()->error("Could not hook {}", kHookInitGame);
	hooks.push_back(TryHook(kHookEquipped, &Hook_UPrimalItem_EquippedItem, &UPrimalItem_EquippedItem_original));
	if (!hooks.back().Installed())
		Log::GetLog()->error("Could not hook {}; equip rules are off", kHookEquipped);
	hooks.push_back(TryHook(kHookRecipe, &Hook_UPrimalItem_CalcRecipeStats, &UPrimalItem_CalcRecipeStats_original));
	if (!hooks.back().Installed())
		Log::GetLog()->error("Could not hook {}; weight rules don't reach the ingredients of custom recipes", kHookRecipe);

	auto& commands = g_registrations->commands;
	commands.push_back(PluginGuards::ConsoleCommand(kCmdStatus, &ConsoleStatus));
	commands.push_back(PluginGuards::ConsoleCommand(kCmdReload, &ConsoleReload));
	commands.push_back(PluginGuards::RconCommand(kCmdStatus, &RconStatus));
	commands.push_back(PluginGuards::RconCommand(kCmdReload, &RconReload));
	commands.push_back(PluginGuards::TimerCallback(kTimerId, &SafeTimer));
}

// Called by AsaApi when the plugin is unloaded.
extern "C" __declspec(dllexport) void Plugin_Unload()
{
	g_registrations.reset(); // removes the commands and the timer, then disables the hooks
	try
	{
		RestoreAll(); // the classes get their own values back
	}
	catch (const std::exception&)
	{
	}
}
