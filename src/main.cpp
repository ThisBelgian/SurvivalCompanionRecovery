#include "pch.h"

// Survival Companion Recovery
// ---------------------------
// On Survival, companions in bleedout don't get back up after combat: you have to
// use a stimpak on them, and if you walk away they are sent home.
//
// That is done in Papyrus, by Hardcore:HC_ManagerScript:
//   * the global HC_Rule_CompanionNoHeal is set to 1 when Survival starts
//     (SetHardcoreMode sets every global in the HC_Rules form list)
//   * while it is 1, every companion gets Actor.SetNoBleedoutRecovery(true)
//     (CompanionSetNoBleedoutRecovery, on startup and on every companion change)
//   * and OnEnterBleedout marks the companion as "in need of healing"
//     (actor value HC_IsCompanionInNeedOfHealing) and registers a distance event
//     that dismisses them when you get too far away
//
// This plugin never edits the script. It keeps HC_Rule_CompanionNoHeal at 0, which
// the script itself already treats as "companions heal normally", and clears the
// leftovers on the current companions (the no-recovery flag and the actor value)
// from older saves or from the moment Survival switches on.

namespace
{
	struct Config
	{
		bool enabled = true;
		bool watchCompanions = true;
		bool robotsOnly = false;
	};
	Config g_config;

	RE::TESGlobal*      g_rule = nullptr;          // HC_Rule_CompanionNoHeal
	RE::TESQuest*       g_followers = nullptr;     // Followers
	RE::ActorValueInfo* g_needHealing = nullptr;   // HC_IsCompanionInNeedOfHealing
	RE::BGSKeyword*     g_robotKeyword = nullptr;  // ActorTypeRobot
	std::vector<std::uint32_t> g_companionAliasIDs;  // "Companion", "DogmeatCompanion"

	std::atomic<bool> g_gameLoaded{ false };

	std::string Trim(std::string a_s)
	{
		const auto b = a_s.find_first_not_of(" \t\r\n");
		if (b == std::string::npos) {
			return {};
		}
		const auto e = a_s.find_last_not_of(" \t\r\n");
		return a_s.substr(b, e - b + 1);
	}

	void LoadSettings()
	{
		std::filesystem::path path = L"Data/F4SE/Plugins/SurvivalCompanionRecovery.ini";
		{
			std::wstring buf(1024, L'\0');
			const auto   len = REX::W32::GetModuleFileNameW(REX::W32::GetCurrentModule(), buf.data(), static_cast<std::uint32_t>(buf.size()));
			if (len > 0 && len < buf.size()) {
				buf.resize(len);
				path = std::filesystem::path(buf).replace_extension(L".ini");
			}
		}
		std::ifstream in(path);
		if (!in) {
			REX::INFO("No ini found, using defaults");
			return;
		}
		std::string line;
		while (std::getline(in, line)) {
			if (const auto c = line.find(';'); c != std::string::npos) {
				line.resize(c);
			}
			const auto eq = line.find('=');
			if (eq == std::string::npos) {
				continue;
			}
			auto key = Trim(line.substr(0, eq));
			std::transform(key.begin(), key.end(), key.begin(), [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
			const auto value = Trim(line.substr(eq + 1));
			const bool on = !(value == "0" || value == "false" || value == "False");
			if (key == "benabled") {
				g_config.enabled = on;
			} else if (key == "bwatchcompanions") {
				g_config.watchCompanions = on;
			} else if (key == "brobotsonly") {
				g_config.robotsOnly = on;
			}
		}
		REX::INFO("Settings: bEnabled {}, bWatchCompanions {}, bRobotsOnly {}", g_config.enabled, g_config.watchCompanions, g_config.robotsOnly);
	}

	std::int32_t GetDifficulty()
	{
		using func_t = std::int32_t (*)(RE::PlayerCharacter*);
		static REL::Relocation<func_t> func{ RE::ID::PlayerCharacter::GetDifficultyLevel };
		auto player = RE::PlayerCharacter::GetSingleton();
		return player ? func(player) : -1;
	}

	constexpr std::int32_t kSurvival = 6;

	void FindForms()
	{
		g_rule = RE::TESForm::GetFormByEditorID<RE::TESGlobal>("HC_Rule_CompanionNoHeal");
		g_followers = RE::TESForm::GetFormByEditorID<RE::TESQuest>("Followers");
		g_needHealing = RE::TESForm::GetFormByEditorID<RE::ActorValueInfo>("HC_IsCompanionInNeedOfHealing");
		g_robotKeyword = RE::TESForm::GetFormByEditorID<RE::BGSKeyword>("ActorTypeRobot");

		REX::INFO("HC_Rule_CompanionNoHeal: {}", g_rule ? std::format("{:08X}", g_rule->GetFormID()) : "NOT FOUND"s);
		REX::INFO("Followers quest: {}", g_followers ? std::format("{:08X}", g_followers->GetFormID()) : "NOT FOUND"s);
		REX::INFO("HC_IsCompanionInNeedOfHealing: {}", g_needHealing ? std::format("{:08X}", g_needHealing->GetFormID()) : "NOT FOUND"s);
		REX::INFO("ActorTypeRobot: {}", g_robotKeyword ? std::format("{:08X}", g_robotKeyword->GetFormID()) : "NOT FOUND"s);
		if (g_config.robotsOnly && !g_robotKeyword) {
			REX::WARN("bRobotsOnly is on but ActorTypeRobot was not found: no companion will be treated as a robot");
		}

		if (g_followers) {
			for (const auto alias : g_followers->aliases) {
				if (alias && (alias->aliasName == "Companion"sv || alias->aliasName == "DogmeatCompanion"sv)) {
					g_companionAliasIDs.push_back(alias->aliasID);
					REX::INFO("  alias {} = ID {}", alias->aliasName.c_str(), alias->aliasID);
				}
			}
		}
	}

	// At most two companions: the human companion and Dogmeat
	struct Companions
	{
		std::array<RE::NiPointer<RE::Actor>, 2> actors;
		std::size_t                             count = 0;
	};

	Companions GetCompanions()
	{
		Companions result;
		if (!g_followers) {
			return result;
		}
		for (const auto id : g_companionAliasIDs) {
			if (result.count == result.actors.size()) {
				break;
			}
			RE::ObjectRefHandle handle;
			g_followers->GetAliasedRef(&handle, id);
			if (auto ref = handle.get(); ref) {
				if (auto actor = ref->As<RE::Actor>(); actor) {
					result.actors[result.count++] = RE::NiPointer<RE::Actor>(actor);
				}
			}
		}
		return result;
	}

	const char* NameOf(RE::Actor* a_actor)
	{
		const char* name = a_actor->GetDisplayFullName();
		return name && *name ? name : "companion";
	}

	bool IsRobot(RE::Actor* a_actor)
	{
		return g_robotKeyword && a_actor->HasKeywordHelper(g_robotKeyword, nullptr);
	}

	// bRobotsOnly: humanoid companions (and Dogmeat) keep the vanilla Survival rule.
	// Only needed when the rule was just switched back on, because the script only
	// applies it when someone joins or Survival starts.
	void RestoreHumanoidRule(const char* a_why)
	{
		auto companions = GetCompanions();
		for (std::size_t i = 0; i < companions.count; ++i) {
			auto actor = companions.actors[i].get();
			if (!IsRobot(actor) && !actor->boolFlags.any(RE::Actor::BOOL_FLAGS::kNoBleedoutRecovery)) {
				actor->boolFlags.set(RE::Actor::BOOL_FLAGS::kNoBleedoutRecovery);
				REX::INFO("{}: {} needs a stimpak again (not a robot)", a_why, NameOf(actor));
			}
		}
	}

	// Undo what the Survival script did to the current companions.
	// Only reads two flags per companion unless something actually needs fixing.
	void FixCompanions(const char* a_why)
	{
		auto companions = GetCompanions();
		for (std::size_t i = 0; i < companions.count; ++i) {
			auto actor = companions.actors[i].get();
			if (g_config.robotsOnly && !IsRobot(actor)) {
				continue;
			}
			if (actor->boolFlags.any(RE::Actor::BOOL_FLAGS::kNoBleedoutRecovery)) {
				actor->boolFlags.reset(RE::Actor::BOOL_FLAGS::kNoBleedoutRecovery);
				REX::INFO("{}: {} can recover from bleedout again", a_why, NameOf(actor));
			}
			if (g_needHealing && actor->GetActorValue(*g_needHealing) != 0.0F) {
				actor->SetBaseActorValue(*g_needHealing, 0.0F);
				REX::INFO("{}: {} no longer marked as needing a stimpak", a_why, NameOf(actor));
			}
		}
	}

	// Runs on the main thread
	void Enforce(const char* a_why, bool a_forceFix)
	{
		if (!g_config.enabled || !g_rule) {
			return;
		}
		bool       fix = a_forceFix;
		const bool survival = GetDifficulty() == kSurvival;
		if (g_config.robotsOnly) {
			// Survival's own rule stays on for everyone, and robots are let off.
			// A save made with bRobotsOnly off has the rule at 0: switch it back on.
			if (survival && g_rule->value == 0.0F) {
				REX::INFO("{}: bRobotsOnly, HC_Rule_CompanionNoHeal set back to 1", a_why);
				g_rule->value = 1.0F;
				RestoreHumanoidRule(a_why);
				fix = true;
			}
		} else if (g_rule->value != 0.0F) {
			REX::INFO("{}: HC_Rule_CompanionNoHeal was {}, set back to 0", a_why, g_rule->value);
			g_rule->value = 0.0F;
			fix = true;
		}
		if (fix || ((g_config.watchCompanions || g_config.robotsOnly) && survival)) {
			FixCompanions(a_why);
		}
	}

	// One tiny task per second on the main thread, and only once a game is loaded.
	// Nothing is hooked and nothing runs per frame.
	void StartWatchdog()
	{
		if (!g_config.enabled || !g_rule) {
			REX::INFO("Watchdog not started ({})", g_config.enabled ? "global not found" : "disabled in ini");
			return;
		}
		std::thread([]() {
			for (;;) {
				std::this_thread::sleep_for(1s);
				if (g_gameLoaded.load(std::memory_order_relaxed)) {
					F4SE::GetTaskInterface()->AddTask([]() { Enforce("Check", false); });
				}
			}
		}).detach();
	}

	void MessageHandler(F4SE::MessagingInterface::Message* a_msg)
	{
		switch (a_msg->type) {
		case F4SE::MessagingInterface::kGameDataReady:
			FindForms();
			Enforce("Game data loaded", false);
			StartWatchdog();
			break;
		case F4SE::MessagingInterface::kPostLoadGame:
			REX::INFO("== Save loaded (difficulty {}) ==", GetDifficulty());
			g_gameLoaded = true;
			Enforce("Save loaded", true);
			break;
		case F4SE::MessagingInterface::kNewGame:
			g_gameLoaded = true;
			Enforce("New game", true);
			break;
		default:
			break;
		}
	}
}

F4SE_PLUGIN_LOAD(const F4SE::LoadInterface* a_f4se)
{
	F4SE::Init(a_f4se);
	LoadSettings();
	F4SE::GetMessagingInterface()->RegisterListener(MessageHandler);
	REX::INFO("SurvivalCompanionRecovery loaded on Fallout 4 {}", a_f4se->RuntimeVersion().string());
	return true;
}
