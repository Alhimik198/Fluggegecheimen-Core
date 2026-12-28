#pragma once

#include "Config/Config.h"

#include <span>
#include <string_view>
#include <variant>

namespace Fluggegecheimen
{
    // One row per ini key: used to read and save the ini, to clamp values and to serve the settings through the API.
    struct SettingDef
    {
        using Member = std::variant<bool Settings::*, int Settings::*, float Settings::*>;

        const char* section;
        const char* name;  // ini key
        Member      member;
        float       minValue{ 0.0f };
        float       maxValue{ 1.0f };
        bool        panelOnly{ false };  // keys of the old built-in panel: read and saved, not served through the API

        [[nodiscard]] float Get(const Settings& s) const;
        void                Set(Settings& s, float value) const;  // clamps; a value that is not finite is ignored
        [[nodiscard]] std::string ToText(const Settings& s) const;
    };

    [[nodiscard]] std::span<const SettingDef> SettingsTable();
    [[nodiscard]] const SettingDef*           FindSetting(std::string_view name);  // case-insensitive, null if unknown
}
