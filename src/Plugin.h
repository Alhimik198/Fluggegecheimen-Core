#pragma once

namespace Fluggegecheimen
{
    void InitializeLogging();
    bool InstallHooks();
    // Loaded next to the full Fluggegecheimen mod: it stays idle
    bool IsPluginInactive() noexcept;
    void ApplyLogLevel();  // from bDebugLog
}
