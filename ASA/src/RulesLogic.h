#pragma once

// Pure logic for ItemRules: config parsing, item path handling and report formatting.
//
// No dependency on the game or on server API types (only on the nlohmann json.hpp that ships with
// AsaApi), so it compiles and unit-tests on any machine. See tests/logic_tests.cpp.

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

#include "json.hpp"

namespace ItemRules
{
	constexpr double kMaxMultiplier = 100.0;

	inline std::string ToLower(std::string_view text)
	{
		std::string out(text);
		for (char& c : out)
			c = static_cast<char>((c >= 'A' && c <= 'Z') ? c - 'A' + 'a' : c);
		return out;
	}

	inline std::string Trim(std::string_view text)
	{
		size_t begin = 0;
		size_t end = text.size();
		while (begin < end && (text[begin] == ' ' || text[begin] == '\t' || text[begin] == '\r' || text[begin] == '\n'))
			++begin;
		while (end > begin && (text[end - 1] == ' ' || text[end - 1] == '\t' || text[end - 1] == '\r' || text[end - 1] == '\n'))
			--end;
		return std::string(text.substr(begin, end - begin));
	}

	// One form for every way an item class is written, for comparing:
	//   Blueprint'/Game/A/B.B'   /Game/A/B.B   /Game/A/B.B_C   BlueprintGeneratedClass'/Game/A/B.B_C'
	// all become "/game/a/b.b". Empty when the text is not a path.
	inline std::string ItemKey(std::string_view text)
	{
		std::string path = Trim(text);
		const size_t open = path.find('\'');
		if (open != std::string::npos)
		{
			const size_t close = path.find('\'', open + 1);
			path = path.substr(open + 1, close == std::string::npos ? std::string::npos : close - open - 1);
		}
		path = ToLower(Trim(path));
		if (path.size() > 2 && path.compare(path.size() - 2, 2, "_c") == 0)
			path.resize(path.size() - 2);
		if (path.empty() || path[0] != '/')
			return {};
		return path;
	}

	// The path in the form the game's class loader takes: Blueprint'/Game/A/B.B'.
	inline std::string LoadPath(std::string_view text)
	{
		std::string path = Trim(text);
		if (path.find('\'') != std::string::npos)
			return path;
		if (path.size() > 2 && path.compare(path.size() - 2, 2, "_C") == 0)
			path.resize(path.size() - 2);
		return "Blueprint'" + path + "'";
	}

	// "PrimalItemResource_Metal" from any of the forms above.
	inline std::string ShortName(std::string_view text)
	{
		std::string path = Trim(text);
		const size_t open = path.find('\'');
		if (open != std::string::npos)
		{
			const size_t close = path.find('\'', open + 1);
			path = path.substr(open + 1, close == std::string::npos ? std::string::npos : close - open - 1);
		}
		const size_t dot = path.find_last_of("./");
		std::string name = dot == std::string::npos ? path : path.substr(dot + 1);
		if (name.size() > 2 && name.compare(name.size() - 2, 2, "_C") == 0)
			name.resize(name.size() - 2);
		return name;
	}

	struct Rule
	{
		std::string item;                             // as written in the config
		std::string key;                              // ItemKey(item)
		std::optional<double> weight;                 // multiplier on the class's base weight
		std::optional<double> durability_loss;        // multiplier on the class's durability loss
		std::optional<double> armor;                  // multiplier on the class's armor value
		std::optional<double> max_durability;         // multiplier on the class's maximum durability
	};

	// Equipment types as the game numbers them (EPrimalEquipmentType).
	inline constexpr const char* kEquipmentTypes[] = {
		"Hat", "Shirt", "Pants", "Boots", "Gloves", "DinoSaddle", "Trophy", "Costume", "Shield", "Weapon",
		"Snapshot", "Pet", "Cart", "Gear",
	};
	constexpr int kEquipmentTypeCount = static_cast<int>(sizeof(kEquipmentTypes) / sizeof(kEquipmentTypes[0]));

	// -1 when the name is not an equipment type (case-insensitive).
	inline int EquipmentTypeIndex(std::string_view name)
	{
		const std::string wanted = ToLower(Trim(name));
		for (int i = 0; i < kEquipmentTypeCount; ++i)
			if (ToLower(kEquipmentTypes[i]) == wanted)
				return i;
		return -1;
	}

	// A rule for every item class of one equipment type (e.g. every saddle). A class with its own entry
	// under Items keeps that entry's value for the setting it sets.
	struct TypeRule
	{
		std::string type;                             // as written
		int type_index = -1;
		std::optional<double> durability_loss;
	};

	struct Settings
	{
		bool apply_before_world_load = true;  // apply when the game mode starts, before the save is read
		int verify_seconds = 60;              // 0 = off; otherwise re-check the classes on this interval
		bool verbose = false;                 // log every rule and class, not just the summaries
		std::vector<Rule> rules;
		std::vector<TypeRule> type_rules;
		std::vector<std::string> warnings;
	};

	namespace detail
	{
		inline std::optional<double> ReadMultiplier(const nlohmann::json& object, const char* key, const std::string& where,
			std::vector<std::string>& warnings)
		{
			if (!object.contains(key))
				return std::nullopt;
			const nlohmann::json& value = object[key];
			if (!value.is_number() || !std::isfinite(value.get<double>()) || value.get<double>() < 0.0 ||
				value.get<double>() > kMaxMultiplier)
			{
				warnings.push_back(where + ": " + key + " must be a number from 0 to 100, ignored");
				return std::nullopt;
			}
			return value.get<double>();
		}
	}

	inline Settings ParseSettings(const nlohmann::json& root)
	{
		if (!root.is_object())
			throw std::runtime_error("config.json must be a JSON object");

		Settings settings;
		const nlohmann::json general = root.value("General", nlohmann::json::object());
		if (general.is_object())
		{
			if (general.contains("ApplyBeforeWorldLoad"))
			{
				if (general["ApplyBeforeWorldLoad"].is_boolean())
					settings.apply_before_world_load = general["ApplyBeforeWorldLoad"].get<bool>();
				else
					settings.warnings.push_back("General.ApplyBeforeWorldLoad must be true or false, using true");
			}
			if (general.contains("Verbose"))
			{
				if (general["Verbose"].is_boolean())
					settings.verbose = general["Verbose"].get<bool>();
				else
					settings.warnings.push_back("General.Verbose must be true or false, using false");
			}
			if (general.contains("VerifySeconds"))
			{
				const nlohmann::json& value = general["VerifySeconds"];
				if (value.is_number_integer() && value.get<long long>() >= 0 && value.get<long long>() <= 86400)
					settings.verify_seconds = value.get<int>();
				else
					settings.warnings.push_back("General.VerifySeconds must be a whole number from 0 to 86400, using 60");
			}
		}
		else
			settings.warnings.push_back("General must be an object, using defaults");

		if (root.contains("EquipmentTypes"))
		{
			const nlohmann::json& types = root["EquipmentTypes"];
			if (!types.is_array())
				settings.warnings.push_back("EquipmentTypes must be a list, ignored");
			else
			{
				std::unordered_set<int> seen_types;
				for (size_t i = 0; i < types.size(); ++i)
				{
					const nlohmann::json& entry = types[i];
					const std::string where = "EquipmentTypes[" + std::to_string(i) + "]";
					if (!entry.is_object() || !entry.contains("Type") || !entry["Type"].is_string())
					{
						settings.warnings.push_back(where + ": needs a \"Type\" (e.g. DinoSaddle), skipped");
						continue;
					}
					TypeRule rule;
					rule.type = Trim(entry["Type"].get<std::string>());
					rule.type_index = EquipmentTypeIndex(rule.type);
					if (rule.type_index < 0)
					{
						settings.warnings.push_back(where + ": \"" + rule.type + "\" is not an equipment type, skipped");
						continue;
					}
					if (!seen_types.insert(rule.type_index).second)
					{
						settings.warnings.push_back(where + ": " + rule.type + " is listed twice, second entry skipped");
						continue;
					}
					rule.durability_loss = detail::ReadMultiplier(entry, "DurabilityLossMultiplier", where, settings.warnings);
					if (!rule.durability_loss)
					{
						settings.warnings.push_back(where + ": " + rule.type + " has no DurabilityLossMultiplier, skipped");
						continue;
					}
					settings.type_rules.push_back(std::move(rule));
				}
			}
		}

		if (!root.contains("Items"))
			return settings;
		const nlohmann::json& items = root["Items"];
		if (!items.is_array())
		{
			settings.warnings.push_back("Items must be a list, no rules loaded");
			return settings;
		}

		std::unordered_set<std::string> seen;
		for (size_t i = 0; i < items.size(); ++i)
		{
			const nlohmann::json& entry = items[i];
			const std::string where = "Items[" + std::to_string(i) + "]";
			if (!entry.is_object() || !entry.contains("Item") || !entry["Item"].is_string())
			{
				settings.warnings.push_back(where + ": needs an \"Item\" path, skipped");
				continue;
			}
			Rule rule;
			rule.item = Trim(entry["Item"].get<std::string>());
			rule.key = ItemKey(rule.item);
			if (rule.key.empty())
			{
				settings.warnings.push_back(where + ": \"" + rule.item + "\" is not an item path, skipped");
				continue;
			}
			if (!seen.insert(rule.key).second)
			{
				settings.warnings.push_back(where + ": " + ShortName(rule.item) + " is listed twice, second entry skipped");
				continue;
			}
			rule.weight = detail::ReadMultiplier(entry, "WeightMultiplier", where, settings.warnings);
			rule.durability_loss = detail::ReadMultiplier(entry, "DurabilityLossMultiplier", where, settings.warnings);
			rule.armor = detail::ReadMultiplier(entry, "ArmorMultiplier", where, settings.warnings);
			rule.max_durability = detail::ReadMultiplier(entry, "MaxDurabilityMultiplier", where, settings.warnings);
			if (!rule.weight && !rule.durability_loss && !rule.armor && !rule.max_durability)
			{
				settings.warnings.push_back(where + ": " + ShortName(rule.item) + " has no multiplier, skipped");
				continue;
			}
			settings.rules.push_back(std::move(rule));
		}
		return settings;
	}

	// What the plugin knows about one rule's class.
	struct RuleState
	{
		bool loaded = false;          // the class was found on this map
		bool is_item = true;          // false: the path is not an item class
		// Per value: its original was read. Only the first one counts, see ApplyValue.
		bool have_weight = false;
		bool have_durability = false;
		bool have_armor = false;
		bool have_max_durability = false;
		double weight_original = 0;
		double weight_now = 0;
		double durability_original = 0;
		double durability_now = 0;
		double armor_original = 0;
		double armor_now = 0;
		double max_durability_original = 0;
		double max_durability_now = 0;
		int reapplied = 0;            // times the class came back with its original values
	};

	inline bool Near(double a, double b)
	{
		return std::fabs(a - b) <= 1e-6 * (std::max)(1.0, (std::max)(std::fabs(a), std::fabs(b)));
	}
	// Writes original * multiplier to one value of an item class, or the original when restoring. The original
	// is what the value was the first time; it is never read again, because by then the value may already hold
	// the multiplier. Returns true when something had changed the value since it was last written: the game
	// loaded the class again, or a mod or another plugin wrote to it.
	inline bool ApplyValue(float& value, double multiplier, bool restore, bool& have_original, double& original, double& now)
	{
		if (!have_original)
		{
			if (restore)
				return false; // never changed
			original = value;
			now = value;
			have_original = true;
		}
		const bool changed = !restore && !Near(value, now);
		value = static_cast<float>(restore ? original : original * multiplier);
		now = value;
		return changed;
	}

	inline std::string Number(double value)
	{
		char buffer[48];
		std::snprintf(buffer, sizeof(buffer), "%.4g", value);
		return buffer;
	}

	// A custom recipe's item starts with its class's weight (already multiplied) and the game adds its
	// ingredients' weight. Multiplies the added part only.
	inline double RecipeWeight(double before, double after, double multiplier)
	{
		return before + (after - before) * multiplier;
	}

	inline std::string FormatRule(const Rule& rule, const RuleState& state)
	{
		std::string out = ShortName(rule.item) + ": ";
		if (!state.loaded)
			return out + (state.is_item ? "class not found on this map" : "not an item class");
		std::string parts;
		if (rule.weight)
			parts += "weight " + Number(state.weight_original) + " -> " + Number(state.weight_now) + " (x" + Number(*rule.weight) + ")";
		if (rule.durability_loss)
			parts += std::string(parts.empty() ? "" : ", ") + "durability loss " + Number(state.durability_original) + " -> " +
				Number(state.durability_now) + " (x" + Number(*rule.durability_loss) + ")";
		if (rule.armor)
			parts += std::string(parts.empty() ? "" : ", ") + "armor base " + Number(state.armor_original) + " -> " +
				Number(state.armor_now) + " (x" + Number(*rule.armor) + ")";
		if (rule.max_durability)
			parts += std::string(parts.empty() ? "" : ", ") + "max durability base " + Number(state.max_durability_original) + " -> " +
				Number(state.max_durability_now) + " (x" + Number(*rule.max_durability) + ")";
		if (state.reapplied > 0)
			parts += ", reapplied " + std::to_string(state.reapplied) + "x";
		return out + parts;
	}
}
