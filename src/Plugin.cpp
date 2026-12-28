#include "Plugin.h"

#include "Config/Config.h"
#include "Destruction/DestructionController.h"
#include "Destruction/HitDetector.h"
#include "Destruction/GearDamage.h"
#include "Destruction/PersistenceStore.h"
#include "Engine/MeshExtractor.h"
#include "Engine/LandDecals.h"
#include "Engine/RenderHook.h"
#include "Physics/ShardManager.h"
#include "API/PapyrusAPI.h"
#ifdef FG_FULL
#    include "UI/SettingsOverlay.h"
#endif
#include "Version.h"

#include <spdlog/sinks/basic_file_sink.h>

#include <chrono>

namespace Fluggegecheimen
{
    bool s_inactive = false;
    bool IsPluginInactive() noexcept { return s_inactive; }

    // bDebugLog: every dent, gear hit and piece in the log
    void ApplyLogLevel()
    {
        const auto level = Config::GetSingleton().GetSettings().debugLog ? spdlog::level::debug : spdlog::level::info;
        spdlog::default_logger()->set_level(level);
        spdlog::default_logger()->flush_on(level);
    }

    namespace
    {

        struct MainUpdateHook
        {
            static void thunk()
            {
                orig();
                if (s_inactive) {
                    return;
                }

                static auto lastTick = std::chrono::steady_clock::now();
                const auto now = std::chrono::steady_clock::now();
                const float dt = std::clamp(std::chrono::duration<float>(now - lastTick).count(), 0.001f, 0.1f);
                lastTick = now;

                DestructionController::GetSingleton().TickMainUpdate(dt);
            }
            static inline REL::Relocation<decltype(thunk)> orig;
        };

        void OnSKSEMessage(SKSE::MessagingInterface::Message* msg)
        {
            if (!msg) {
                return;
            }
            switch (msg->type) {
            case SKSE::MessagingInterface::kDataLoaded:
                Config::GetSingleton().InitializePaths("Data/SKSE/Plugins", FG_BASE_NAME);
                Config::GetSingleton().LoadFromDisk();
                ApplyLogLevel();
                // Both builds installed: the full mod does the work, the framework stays idle (no double breaks)
#ifndef FG_FULL
                if (REX::W32::GetModuleHandleW(L"Fluggegecheimen.dll")) {
                    spdlog::warn("Fluggegecheimen.dll is also installed: FluggegecheimenCore stays inactive. Remove one of them.");
                    s_inactive = true;
                    break;
                }
#endif
                DestructionController::GetSingleton().OnDataLoaded();
                HitDetector::GetSingleton().RegisterSinks();
                GearDamage::GetSingleton().RegisterSinks();
                break;
            case SKSE::MessagingInterface::kPreLoadGame:
                if (s_inactive) break;
                DestructionController::GetSingleton().OnPreLoadGame();
                GearDamage::GetSingleton().Clear();
                break;
            case SKSE::MessagingInterface::kPostLoadGame:
            case SKSE::MessagingInterface::kNewGame:
                if (s_inactive) break;
                if (msg->type == SKSE::MessagingInterface::kNewGame) {
                    // no kPreLoadGame for a new game: drop what the previous session left
                    DestructionController::GetSingleton().OnPreLoadGame();
                    GearDamage::GetSingleton().Clear();
                }
                Config::GetSingleton().SaveChanged();  // edits made in a panel a moment ago
                Config::GetSingleton().LoadFromDisk();
                ApplyLogLevel();
                DestructionController::GetSingleton().OnPostLoadGame();
                break;
            default:
                break;
            }
        }
    }

    void InitializeLogging()
    {
        auto logPath = SKSE::log::log_directory();
        if (!logPath) {
            return;
        }
        *logPath /= FG_BASE_NAME ".log";
        auto sink = std::make_shared<spdlog::sinks::basic_file_sink_mt>(logPath->string(), true);
        auto logger = std::make_shared<spdlog::logger>("global", std::move(sink));
        logger->set_level(spdlog::level::info);
        logger->flush_on(spdlog::level::info);
        spdlog::set_default_logger(std::move(logger));
        spdlog::set_pattern("[%Y-%m-%d %H:%M:%S.%e] [%l] %v");
    }

    bool InstallHooks()
    {
        SKSE::AllocTrampoline(192);
        auto& trampoline = SKSE::GetTrampoline();

        REL::Relocation<std::uintptr_t> mainTarget{ RELOCATION_ID(35565, 36564) };
        const std::uintptr_t mainCallSite = mainTarget.address() + REL::Relocate(0x748, 0xC26);
        const auto opcode = *reinterpret_cast<const std::uint8_t*>(mainCallSite);
        if (opcode != 0xE8) {
            spdlog::error("InstallHooks: unexpected opcode 0x{:02X} at MainUpdate callsite 0x{:X}.", opcode, mainCallSite);
            return false;
        }
        MainUpdateHook::orig = trampoline.write_call<5>(mainCallSite, MainUpdateHook::thunk);
        spdlog::info("InstallHooks: hooked MainUpdate at 0x{:X}.", mainCallSite);
        Engine::LandDecals::Install();
#ifdef FG_FULL
        Engine::RenderHook::Install(&UI::SettingsOverlay::OnRendererEnd);
#else
        Engine::RenderHook::Install();
#endif

        return true;
    }
}

SKSEPluginLoad(const SKSE::LoadInterface* a_skse)
{
    SKSE::Init(a_skse);
    Fluggegecheimen::InitializeLogging();

    const auto runtimeVer = REL::Module::get().version();
    spdlog::info(
        "{} v{} loaded (runtime {}.{}.{}.{}).",
        FG_BASE_NAME,
        Version::STRING,
        runtimeVer.major(),
        runtimeVer.minor(),
        runtimeVer.patch(),
        runtimeVer.build());

    Fluggegecheimen::PersistenceStore::GetSingleton().RegisterSerializationCallbacks();

#ifdef FG_FULL
    if (const auto* papyrus = SKSE::GetPapyrusInterface()) {
#else
    // The full mod (loaded first) registers the same Papyrus natives and serves the API
    if (const auto* papyrus = REX::W32::GetModuleHandleW(L"Fluggegecheimen.dll") ? nullptr : SKSE::GetPapyrusInterface()) {
#endif
        papyrus->Register(Fluggegecheimen::API::RegisterPapyrus);
    }

    if (const auto* messaging = SKSE::GetMessagingInterface()) {
        messaging->RegisterListener(Fluggegecheimen::OnSKSEMessage);
    }

    return Fluggegecheimen::InstallHooks();
}
