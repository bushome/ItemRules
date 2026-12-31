// Stand-alone tests for src/RulesLogic.h. No game, AsaApi DLL or Windows needed.
//
// Build and run from the project folder (any C++20 compiler):
//   cl /std:c++20 /EHsc /I extern\AsaApi\AsaApi\Core\Public /I src tests\logic_tests.cpp && logic_tests.exe configs\config.json
//   clang++ -std=c++20 -I extern/AsaApi/AsaApi/Core/Public -I src tests/logic_tests.cpp -o logic_tests && ./logic_tests configs/config.json
//
// The optional argument is a config.json to validate. Add --shipped after it to also check the file
// against the values of the shipped config.

#include <fstream>
#include <iostream>
#include <string>

#include "RulesLogic.h"

using namespace ItemRules;

static int g_failures = 0;
static int g_checks = 0;

#define CHECK(condition) \
	do { \
		++g_checks; \
		if (!(condition)) { \
			++g_failures; \
			std::cerr << "FAILED line " << __LINE__ << ": " #condition "\n"; \
		} \
	} while (false)

static Settings Parse(const char* text)
{
	return ParseSettings(nlohmann::json::parse(text, nullptr, true, true));
}

static void TestPaths()
{
	const std::string key = "/game/primalearth/coreblueprints/resources/primalitemresource_metal.primalitemresource_metal";
	CHECK(ItemKey("Blueprint'/Game/PrimalEarth/CoreBlueprints/Resources/PrimalItemResource_Metal.PrimalItemResource_Metal'") == key);
	CHECK(ItemKey("/Game/PrimalEarth/CoreBlueprints/Resources/PrimalItemResource_Metal.PrimalItemResource_Metal") == key);
	CHECK(ItemKey("  /Game/PrimalEarth/CoreBlueprints/Resources/PrimalItemResource_Metal.PrimalItemResource_Metal_C ") == key);
	CHECK(ItemKey("BlueprintGeneratedClass'/Game/PrimalEarth/CoreBlueprints/Resources/PrimalItemResource_Metal.PrimalItemResource_Metal_C'") == key);
	// A closing quote left out, as in some configs.
	CHECK(ItemKey("Blueprint'/Game/PrimalEarth/CoreBlueprints/Resources/PrimalItemResource_Metal.PrimalItemResource_Metal") == key);
	CHECK(ItemKey("PrimalItemResource_Metal").empty());
	CHECK(ItemKey("").empty());

	CHECK(LoadPath("/Game/A/B.B") == "Blueprint'/Game/A/B.B'");
	CHECK(LoadPath("/Game/A/B.B_C") == "Blueprint'/Game/A/B.B'");
	CHECK(LoadPath("Blueprint'/Game/A/B.B'") == "Blueprint'/Game/A/B.B'");

	CHECK(ShortName("Blueprint'/Game/A/PrimalItem_X.PrimalItem_X'") == "PrimalItem_X");
	CHECK(ShortName("/Game/A/PrimalItem_X.PrimalItem_X_C") == "PrimalItem_X");
	CHECK(ShortName("PrimalItem_X") == "PrimalItem_X");
}

static void TestParsing()
{
	bool threw = false;
	try { Parse("[]"); } catch (const std::exception&) { threw = true; }
	CHECK(threw);

	const Settings defaults = Parse("{}");
	CHECK(defaults.warnings.empty());
	CHECK(defaults.apply_before_world_load);
	CHECK(defaults.verify_seconds == 60);
	CHECK(!defaults.verbose);
	CHECK(defaults.rules.empty());

	const Settings good = Parse(R"({
		// comments are allowed
		"General": { "ApplyBeforeWorldLoad": false, "VerifySeconds": 0, "Verbose": true },
		"Items": [
			{ "Item": "Blueprint'/Game/A/Metal.Metal'", "WeightMultiplier": 0.2 },
			{ "Item": "/Game/A/Sniper.Sniper", "DurabilityLossMultiplier": 0.2, "WeightMultiplier": 1 },
			{ "Item": "/Game/A/Saddle.Saddle", "DurabilityLossMultiplier": 0 }
		] })");
	CHECK(good.warnings.empty());
	CHECK(!good.apply_before_world_load);
	CHECK(good.verify_seconds == 0);
	CHECK(good.verbose);
	CHECK(good.rules.size() == 3);
	if (good.rules.size() == 3)
	{
		CHECK(good.rules[0].key == "/game/a/metal.metal");
		CHECK(good.rules[0].weight && *good.rules[0].weight == 0.2);
		CHECK(!good.rules[0].durability_loss);
		CHECK(good.rules[1].weight && good.rules[1].durability_loss);
		CHECK(good.rules[2].durability_loss && *good.rules[2].durability_loss == 0.0);
	}

	const Settings bad = Parse(R"({
		"General": { "ApplyBeforeWorldLoad": "yes", "VerifySeconds": -5, "Verbose": 1 },
		"Items": [
			{ "Item": "/Game/A/Metal.Metal", "WeightMultiplier": -1 },
			{ "Item": "/Game/A/Wood.Wood", "WeightMultiplier": 0.5 },
			{ "Item": "Blueprint'/Game/A/Wood.Wood_C'", "WeightMultiplier": 0.1 },
			{ "Item": "NotAPath", "WeightMultiplier": 0.5 },
			{ "WeightMultiplier": 0.5 },
			{ "Item": "/Game/A/Stone.Stone" },
			{ "Item": "/Game/A/Oil.Oil", "WeightMultiplier": "half", "DurabilityLossMultiplier": 500 },
			7
		] })");
	CHECK(bad.apply_before_world_load);
	CHECK(bad.verify_seconds == 60);
	CHECK(!bad.verbose);
	CHECK(bad.rules.size() == 1);
	if (bad.rules.size() == 1)
	{
		CHECK(bad.rules[0].key == "/game/a/wood.wood");
		CHECK(*bad.rules[0].weight == 0.5);
	}
	// 3 general + metal (bad value, then no rule) 2 + duplicate + not a path + no item + no multiplier
	// + oil (two bad values, then no rule) 3 + not an object
	CHECK(bad.warnings.size() == 13);

	const Settings not_list = Parse(R"({ "Items": {} })");
	CHECK(not_list.rules.empty());
	CHECK(not_list.warnings.size() == 1);
}

static void TestStatMultipliers()
{
	const Settings good = Parse(R"({ "Items": [
		{ "Item": "/Game/A/Shirt.Shirt", "ArmorMultiplier": 5, "MaxDurabilityMultiplier": 2 },
		{ "Item": "/Game/A/Boots.Boots", "ArmorMultiplier": -1 }
	] })");
	CHECK(good.rules.size() == 1);
	CHECK(good.warnings.size() == 2); // bad value, then no multiplier left
	if (good.rules.size() == 1)
	{
		CHECK(*good.rules[0].armor == 5.0);
		CHECK(*good.rules[0].max_durability == 2.0);
		CHECK(!good.rules[0].weight && !good.rules[0].durability_loss);
		RuleState state;
		state.loaded = true;
		state.armor_original = 40;
		state.armor_now = 200;
		state.max_durability_original = 100;
		state.max_durability_now = 200;
		CHECK(FormatRule(good.rules[0], state) == "Shirt: armor base 40 -> 200 (x5), max durability base 100 -> 200 (x2)");
	}
}

static void TestEquipmentTypes()
{
	CHECK(EquipmentTypeIndex("DinoSaddle") == 5);
	CHECK(EquipmentTypeIndex(" dinosaddle ") == 5);
	CHECK(EquipmentTypeIndex("Hat") == 0);
	CHECK(EquipmentTypeIndex("Gear") == 13);
	CHECK(EquipmentTypeIndex("Saddle") == -1);

	const Settings good = Parse(R"({ "EquipmentTypes": [ { "Type": "DinoSaddle", "DurabilityLossMultiplier": 0 } ] })");
	CHECK(good.warnings.empty());
	CHECK(good.type_rules.size() == 1);
	if (good.type_rules.size() == 1)
	{
		CHECK(good.type_rules[0].type_index == 5);
		CHECK(good.type_rules[0].durability_loss && *good.type_rules[0].durability_loss == 0.0);
	}

	const Settings bad = Parse(R"({ "EquipmentTypes": [
		{ "Type": "Saddle", "DurabilityLossMultiplier": 0 },
		{ "Type": "DinoSaddle" },
		{ "Type": "Shield", "DurabilityLossMultiplier": 0.5 },
		{ "Type": "shield", "DurabilityLossMultiplier": 0.1 },
		{ "DurabilityLossMultiplier": 0 },
		3
	] })");
	CHECK(bad.type_rules.size() == 1);
	CHECK(bad.warnings.size() == 5);

	const Settings not_list = Parse(R"({ "EquipmentTypes": {} })");
	CHECK(not_list.type_rules.empty());
	CHECK(not_list.warnings.size() == 1);
}

static void TestFormat()
{
	CHECK(Near(0.2, 0.2 + 1e-9));
	CHECK(!Near(0.2, 0.21));
	CHECK(Near(0.0, 0.0));
	CHECK(Number(0.2) == "0.2");
	CHECK(Number(10) == "10");

	Rule rule;
	rule.item = "Blueprint'/Game/A/Metal.Metal'";
	rule.weight = 0.2;
	RuleState state;
	CHECK(FormatRule(rule, state) == "Metal: class not found on this map");
	state.is_item = false;
	CHECK(FormatRule(rule, state) == "Metal: not an item class");
	state.is_item = true;
	state.loaded = true;
	state.weight_original = 1;
	state.weight_now = 0.2;
	CHECK(FormatRule(rule, state) == "Metal: weight 1 -> 0.2 (x0.2)");
	// A dish of 3.7 with a class weight of 0.1, rule x0.1: the class part (0.01) stays, the ingredients shrink.
	CHECK(Near(RecipeWeight(0.01, 3.61, 0.1), 0.37));
	CHECK(Near(RecipeWeight(0.1, 3.7, 1), 3.7));
	CHECK(Near(RecipeWeight(0.01, 0.01, 0.1), 0.01));
	rule.durability_loss = 0.0;
	state.durability_original = 1;
	state.durability_now = 0;
	state.reapplied = 2;
	CHECK(FormatRule(rule, state) == "Metal: weight 1 -> 0.2 (x0.2), durability loss 1 -> 0 (x0), reapplied 2x");
}

static void TestConfigFile(const std::string& path, bool shipped)
{
	std::ifstream file(path);
	CHECK(file.is_open());
	if (!file.is_open())
		return;
	Settings settings;
	try
	{
		settings = ParseSettings(nlohmann::json::parse(file, nullptr, true, true));
	}
	catch (const std::exception& error)
	{
		++g_checks;
		++g_failures;
		std::cerr << "FAILED: " << path << " did not parse: " << error.what() << "\n";
		return;
	}
	for (const std::string& warning : settings.warnings)
		std::cerr << "warning: " << warning << "\n";
	CHECK(settings.warnings.empty());
	if (!shipped)
		return;
	CHECK(settings.apply_before_world_load);
	CHECK(settings.verify_seconds == 60);
	CHECK(settings.rules.size() == 38);
	size_t weights = 0, durabilities = 0;
	for (const Rule& rule : settings.rules)
	{
		weights += rule.weight ? 1 : 0;
		durabilities += rule.durability_loss ? 1 : 0;
	}
	CHECK(weights == 31);
	CHECK(durabilities == 7);
	size_t armors = 0, max_durabilities = 0;
	for (const Rule& rule : settings.rules)
	{
		armors += rule.armor && *rule.armor == 5.0 ? 1 : 0;
		max_durabilities += rule.max_durability && *rule.max_durability == 2.0 ? 1 : 0;
	}
	CHECK(armors == 5);
	CHECK(max_durabilities == 5);
	CHECK(settings.type_rules.size() == 1);
	if (settings.type_rules.size() == 1)
	{
		CHECK(settings.type_rules[0].type_index == 5);
		CHECK(*settings.type_rules[0].durability_loss == 0.0);
	}
}

static void TestApplyValue()
{
	float value = 40;
	bool have = false;
	double original = 0, now = 0;
	const auto apply = [&](double multiplier, bool restore = false) { return ApplyValue(value, multiplier, restore, have, original, now); };
	CHECK(!apply(5, true) && value == 40 && !have); // restoring what was never changed
	CHECK(!apply(5) && value == 200 && original == 40);
	for (int i = 0; i < 100; ++i)
		CHECK(!apply(5) && value == 200); // checked again and again
	value = 40; // the class was loaded again
	CHECK(apply(5) && value == 200 && original == 40);
	value = 201; // something else added to it: no growth on top of the multiplier
	CHECK(apply(5) && value == 200);
	CHECK(!apply(5, true) && value == 40);
	CHECK(apply(5, false) == false && value == 200);

	// Times 0 can be undone, also when it was applied twice.
	float loss = 1;
	bool have_loss = false;
	double loss_original = 0, loss_now = 0;
	ApplyValue(loss, 0, false, have_loss, loss_original, loss_now);
	ApplyValue(loss, 0, false, have_loss, loss_original, loss_now);
	CHECK(loss == 0);
	ApplyValue(loss, 0, true, have_loss, loss_original, loss_now);
	CHECK(loss == 1);
}

int main(int argc, char** argv)
{
	TestPaths();
	TestParsing();
	TestStatMultipliers();
	TestEquipmentTypes();
	TestFormat();
	TestApplyValue();
	if (argc > 1)
		TestConfigFile(argv[1], argc > 2 && std::string(argv[2]) == "--shipped");
	std::cout << (g_checks - g_failures) << "/" << g_checks << " checks passed\n";
	return g_failures == 0 ? 0 : 1;
}
