#include "pch.h"

// DIAGNOSTIC BUILD
// ----------------
// Logs every distinct place in the game that asks PlayerCharacter::GetDifficultyLevel,
// the first time each one does, with the value it got back. Changes nothing.
//
// Used to find the native Survival check that stops companions in bleedout from
// recovering when combat ends: play a bit, get a companion downed, end combat,
// walk away. The caller that first shows up at that moment is the one.

#pragma intrinsic(_ReturnAddress)

namespace
{
	using GetDifficulty_t = std::int32_t (*)(RE::PlayerCharacter*);
	GetDifficulty_t g_original = nullptr;
	std::uintptr_t  g_base = 0;

	struct Caller
	{
		std::uintptr_t ret;
		std::uint64_t  count;
	};
	std::mutex          g_lock;
	std::vector<Caller> g_callers;
	std::uint64_t       g_totalCalls = 0;

	std::pair<std::uint64_t, std::uint64_t> NearestID(std::uintptr_t a_rva)
	{
		const auto& db = *REL::Offset2ID::GetSingleton();
		if (db.size() == 0) {
			return { 0, a_rva };
		}
		auto it = std::upper_bound(db.begin(), db.end(), a_rva, [](std::uintptr_t a_value, const auto& a_elem) {
			return a_value < a_elem.offset;
		});
		if (it == db.begin()) {
			return { 0, a_rva };
		}
		--it;
		return { it->id, a_rva - it->offset };
	}

	std::int32_t Hook(RE::PlayerCharacter* a_player)
	{
		const auto ret = reinterpret_cast<std::uintptr_t>(_ReturnAddress());
		const auto value = g_original(a_player);

		std::scoped_lock lock(g_lock);
		++g_totalCalls;
		for (auto& c : g_callers) {
			if (c.ret == ret) {
				++c.count;
				return value;
			}
		}
		g_callers.push_back({ ret, 1 });
		const auto [id, delta] = NearestID(ret - g_base);
		REX::INFO("NEW caller #{}: return RVA {:X} = ID {} + 0x{:X} (difficulty {})",
			g_callers.size(), ret - g_base, id, delta, value);
		return value;
	}

	// Every 30 s, a summary so quiet periods are visible in the log
	void Summary()
	{
		std::scoped_lock lock(g_lock);
		REX::INFO("-- {} distinct callers, {} calls so far --", g_callers.size(), g_totalCalls);
	}

	void Install()
	{
		g_base = REX::FModule::GetExecutingModule().GetBaseAddress();

		auto o2i = REL::Offset2ID::GetSingleton();
		o2i->load_v2();
		if (o2i->size() == 0) {
			o2i->load_v5();
		}

		const auto target = REL::Relocation<std::uintptr_t>{ RE::ID::PlayerCharacter::GetDifficultyLevel }.address();
		REX::INFO("GetDifficultyLevel at RVA {:X}", target - g_base);

		if (MH_Initialize() != MH_OK ||
			MH_CreateHook(reinterpret_cast<void*>(target), reinterpret_cast<void*>(&Hook), reinterpret_cast<void**>(&g_original)) != MH_OK ||
			MH_EnableHook(reinterpret_cast<void*>(target)) != MH_OK) {
			REX::WARN("Failed to hook GetDifficultyLevel");
			return;
		}
		REX::INFO("Diagnostic hook installed.");

		std::thread([]() {
			for (;;) {
				std::this_thread::sleep_for(std::chrono::seconds(30));
				Summary();
			}
		}).detach();
	}

	void MessageHandler(F4SE::MessagingInterface::Message* a_msg)
	{
		switch (a_msg->type) {
		case F4SE::MessagingInterface::kGameDataReady:
			Install();
			break;
		case F4SE::MessagingInterface::kPostLoadGame:
			REX::INFO("== Save loaded ==");
			break;
		default:
			break;
		}
	}
}

F4SE_PLUGIN_LOAD(const F4SE::LoadInterface* a_f4se)
{
	F4SE::Init(a_f4se);
	F4SE::GetMessagingInterface()->RegisterListener(MessageHandler);
	REX::INFO("SurvivalCompanionRecovery DIAGNOSTIC loaded on Fallout 4 {}", a_f4se->RuntimeVersion().string());
	return true;
}
