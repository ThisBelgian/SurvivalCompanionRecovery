#include "pch.h"

// TEST BUILD
// ----------
// Logs every distinct place in the game that asks PlayerCharacter::GetDifficultyLevel,
// the first time each one does, with the value it got back. Callers listed in the ini
// ([Test] sCallers) are told the difficulty is iReportAs (default 4 = Very Hard)
// instead of Survival. Nothing else is changed.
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

	// Callers to lie to: return address -> label
	struct Override
	{
		std::uintptr_t ret;
		std::string    label;
		std::uint64_t  count;
	};
	std::vector<Override> g_overrides;
	std::int32_t          g_reportAs = 4;  // Very Hard

	std::string Trim(std::string a_s)
	{
		const auto b = a_s.find_first_not_of(" \t\r\n");
		if (b == std::string::npos) {
			return {};
		}
		const auto e = a_s.find_last_not_of(" \t\r\n");
		return a_s.substr(b, e - b + 1);
	}

	// [Test]
	// sCallers = 2228087+0x5C, 2228059+0x54B
	// iReportAs = 4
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
			REX::WARN("SurvivalCompanionRecovery.ini not found, nothing overridden");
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
			if (key == "ireportas") {
				try {
					g_reportAs = std::stoi(value);
				} catch (...) {
					REX::WARN("Could not read iReportAs '{}', using 4", value);
				}
			} else if (key == "scallers") {
				std::size_t pos = 0;
				while (pos <= value.size()) {
					auto next = value.find(',', pos);
					if (next == std::string::npos) {
						next = value.size();
					}
					const auto item = Trim(value.substr(pos, next - pos));
					pos = next + 1;
					if (item.empty()) {
						continue;
					}
					const auto plus = item.find('+');
					try {
						const std::uint64_t id = std::stoull(item.substr(0, plus));
						const std::uint64_t off = plus == std::string::npos ? 0 : std::stoull(item.substr(plus + 1), nullptr, 0);
						const auto addr = REL::ID(id).address();
						if (addr == 0) {
							REX::WARN("ID {} not found in the address library, skipped", id);
							continue;
						}
						g_overrides.push_back({ addr + off, item, 0 });
						REX::INFO("Override: {} (RVA {:X}) will be told difficulty {}", item, addr + off - g_base, g_reportAs);
					} catch (...) {
						REX::WARN("Could not read caller '{}', skipped", item);
					}
				}
			}
		}
	}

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
		auto value = g_original(a_player);

		std::scoped_lock lock(g_lock);
		++g_totalCalls;
		for (auto& o : g_overrides) {
			if (o.ret == ret) {
				if (++o.count <= 50) {
					REX::INFO("OVERRIDE #{}: {} asked, real difficulty {}, told {}", o.count, o.label, value, g_reportAs);
				}
				value = g_reportAs;
				break;
			}
		}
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
		for (const auto& o : g_overrides) {
			if (o.count) {
				REX::INFO("   override {}: {} calls", o.label, o.count);
			}
		}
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
		LoadSettings();

		if (MH_Initialize() != MH_OK ||
			MH_CreateHook(reinterpret_cast<void*>(target), reinterpret_cast<void*>(&Hook), reinterpret_cast<void**>(&g_original)) != MH_OK ||
			MH_EnableHook(reinterpret_cast<void*>(target)) != MH_OK) {
			REX::WARN("Failed to hook GetDifficultyLevel");
			return;
		}
		REX::INFO("Hook installed.");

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
	REX::INFO("SurvivalCompanionRecovery TEST BUILD loaded on Fallout 4 {}", a_f4se->RuntimeVersion().string());
	return true;
}
