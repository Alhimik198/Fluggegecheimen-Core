#include "Config/Config.h"

#include "Config/SettingsTable.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <fstream>
#include <sstream>

namespace Fluggegecheimen
{
    namespace
    {
        std::string Trim(std::string_view sv)
        {
            std::size_t b = 0;
            while (b < sv.size() && std::isspace(static_cast<unsigned char>(sv[b]))) {
                ++b;
            }
            std::size_t e = sv.size();
            while (e > b && std::isspace(static_cast<unsigned char>(sv[e - 1]))) {
                --e;
            }
            return std::string{ sv.substr(b, e - b) };
        }

        std::string ToLower(std::string_view sv)
        {
            std::string out{ sv };
            for (char& ch : out) {
                ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
            }
            return out;
        }

        bool ParseBool(std::string_view sv, bool fallback)
        {
            const std::string low = ToLower(Trim(sv));
            if (low == "1" || low == "true" || low == "yes" || low == "on") {
                return true;
            }
            if (low == "0" || low == "false" || low == "no" || low == "off") {
                return false;
            }
            return fallback;
        }

        float ParseFloat(std::string_view sv, float fallback)
        {
            try {
                return std::stof(Trim(sv));
            } catch (...) {
                return fallback;
            }
        }

        Geom::DestructibleKind ParseKind(std::string_view sv)
        {
            const std::string low = ToLower(Trim(sv));
            if (low == "tree") return Geom::DestructibleKind::Tree;
            if (low == "bush") return Geom::DestructibleKind::Bush;
            if (low == "rock") return Geom::DestructibleKind::Rock;
            if (low == "furniture") return Geom::DestructibleKind::Furniture;
            if (low == "container") return Geom::DestructibleKind::Container;
            if (low == "pottery") return Geom::DestructibleKind::Pottery;
            if (low == "none") return Geom::DestructibleKind::None;
            return Geom::DestructibleKind::GenericProp;
        }

        void ClampSettings(Settings& s)
        {
            for (const auto& def : SettingsTable()) {
                def.Set(s, def.Get(s));
            }
            s.maxShards = std::max(s.maxShards, s.minShards);
        }

        void ParseIni(const std::string& text, Settings& s)
        {
            std::istringstream iss(text);
            std::string        line;
            while (std::getline(iss, line)) {
                if (const auto semi = line.find(';'); semi != std::string::npos) {
                    line.resize(semi);
                }
                const std::string t = Trim(line);
                const auto        eq = t.find('=');
                if (t.empty() || t.front() == '[' || eq == std::string::npos) {
                    continue;
                }
                const auto* def = FindSetting(Trim(std::string_view(t).substr(0, eq)));
                if (!def) {
                    continue;
                }
                const std::string val = Trim(std::string_view(t).substr(eq + 1));
                if (std::holds_alternative<bool Settings::*>(def->member)) {
                    def->Set(s, ParseBool(val, def->Get(s) != 0.0f) ? 1.0f : 0.0f);
                } else {
                    def->Set(s, ParseFloat(val, def->Get(s)));
                }
            }
            ClampSettings(s);
        }

        std::string UnescapeJsonString(std::string_view sv)
        {
            std::string out;
            out.reserve(sv.size());
            for (std::size_t i = 0; i < sv.size(); ++i) {
                if (sv[i] == '\\' && i + 1 < sv.size()) {
                    const char next = sv[i + 1];
                    if (next == '\\' || next == '"' || next == '/') {
                        out.push_back(next);
                        ++i;
                        continue;
                    }
                }
                out.push_back(sv[i]);
            }
            return out;
        }

        // Minimal clean-room string array extractor & override object extractor
        std::string ReadWholeFile(const std::filesystem::path& p)
        {
            std::ifstream in(p, std::ios::binary);
            if (!in) {
                return {};
            }
            std::ostringstream ss;
            ss << in.rdbuf();
            return ss.str();
        }
    }

    Config& Config::GetSingleton()
    {
        static Config instance;
        return instance;
    }

    void Config::InitializePaths(const std::filesystem::path& pluginDir, std::string_view baseName)
    {
        std::scoped_lock lock(mutex_);
        const std::string b(baseName);
        iniPath_ = pluginDir / (b + ".ini");
        overridesPath_ = pluginDir / (b + "_overrides.json");
        blacklistPath_ = pluginDir / (b + "_blacklist.txt");
    }

    bool Config::LoadFromDisk()
    {
        std::unique_lock lock(mutex_);  // unlocked below around the JSON/blacklist loaders (they lock themselves)
        bool ok = false;
        if (const std::string iniText = ReadWholeFile(iniPath_); !iniText.empty()) {
            Settings parsed{};  // a key missing from the ini means its default
            ParseIni(iniText, parsed);
            settings_ = parsed;
            changed_.clear();
            ok = true;
        }

        const std::string jsonText = ReadWholeFile(overridesPath_);
        const std::string blText = ReadWholeFile(blacklistPath_);
        lock.unlock();
        if (!jsonText.empty()) {
            LoadOverridesFromJsonString(jsonText);
        }
        LoadBlacklistFromString(blText);
        return ok;
    }

    bool Config::LoadFromIniString(const std::string& content)
    {
        if (content.empty()) {
            return false;
        }
        Settings backup{};
        {
            std::scoped_lock lock(mutex_);
            backup = settings_;
        }

        ParseIni(content, backup);
        std::scoped_lock lock(mutex_);
        settings_ = backup;
        return true;
    }

    bool Config::LoadOverridesFromJsonString(const std::string& content)
    {
        if (content.empty()) {
            return false;
        }
        OverrideDatabase db{};

        // Extract "protectedEditorIds": [ ... ]
        if (auto pKey = content.find("\"protectedEditorIds\""); pKey != std::string::npos) {
            auto lb = content.find('[', pKey);
            auto rb = content.find(']', lb);
            if (lb != std::string::npos && rb != std::string::npos && rb > lb) {
                std::size_t cur = lb + 1;
                while (cur < rb) {
                    auto q1 = content.find('"', cur);
                    if (q1 == std::string::npos || q1 >= rb) break;
                    auto q2 = content.find('"', q1 + 1);
                    if (q2 == std::string::npos || q2 >= rb) break;
                    std::string item = ToLower(UnescapeJsonString(std::string_view(content).substr(q1 + 1, q2 - q1 - 1)));
                    if (!item.empty()) {
                        db.protectedEditorIds.push_back(std::move(item));
                    }
                    cur = q2 + 1;
                }
            }
        }

        // Extract "overrides": [ { ... }, ... ]
        if (auto oKey = content.find("\"overrides\""); oKey != std::string::npos) {
            auto lb = content.find('[', oKey);
            auto rb = content.rfind(']');
            if (lb != std::string::npos && rb != std::string::npos && rb > lb) {
                std::size_t cur = lb + 1;
                while (cur < rb) {
                    auto ob = content.find('{', cur);
                    if (ob == std::string::npos || ob >= rb) break;
                    auto cb = content.find('}', ob);
                    if (cb == std::string::npos || cb > rb) break;
                    const std::string obj = content.substr(ob + 1, cb - ob - 1);

                    CategoryOverrideRule rule{};
                    auto extractStr = [&](std::string_view field) -> std::string {
                        auto fk = obj.find(field);
                        if (fk == std::string::npos) return {};
                        auto col = obj.find(':', fk);
                        auto q1 = obj.find('"', col);
                        auto q2 = (q1 != std::string::npos) ? obj.find('"', q1 + 1) : std::string::npos;
                        if (q1 != std::string::npos && q2 != std::string::npos) {
                            return UnescapeJsonString(std::string_view(obj).substr(q1 + 1, q2 - q1 - 1));
                        }
                        return {};
                    };

                    rule.pattern = ToLower(extractStr("\"pattern\""));
                    const std::string cat = extractStr("\"category\"");
                    if (!cat.empty()) {
                        rule.kind = ParseKind(cat);
                    }
                    if (auto hk = obj.find("\"healthScale\""); hk != std::string::npos) {
                        if (auto col = obj.find(':', hk); col != std::string::npos) {
                            rule.healthScale = ParseFloat(std::string_view(obj).substr(col + 1), 1.0f);
                        }
                    }
                    if (!rule.pattern.empty()) {
                        db.rules.push_back(std::move(rule));
                    }
                    cur = cb + 1;
                }
            }
        }

        std::scoped_lock lock(mutex_);
        db.blacklistedModels = blacklist_;
        overrides_ = std::move(db);
        return true;
    }

    std::string Config::UpdateIniText(const std::string& text, const Settings& s, const std::vector<std::string>& names)
    {
        std::vector<const SettingDef*> todo;
        for (const auto& n : names) {
            if (const auto* def = FindSetting(n); def && std::find(todo.begin(), todo.end(), def) == todo.end()) {
                todo.push_back(def);
            }
        }
        const std::string        eol = text.find("\r\n") != std::string::npos ? "\r\n" : "\n";
        std::vector<std::string> lines;
        for (std::size_t pos = 0; pos < text.size();) {
            const auto  nl = text.find('\n', pos);
            std::string line = text.substr(pos, nl == std::string::npos ? std::string::npos : nl - pos);
            if (!line.empty() && line.back() == '\r') {
                line.pop_back();
            }
            lines.push_back(std::move(line));
            pos = nl == std::string::npos ? text.size() : nl + 1;
        }

        std::vector<const SettingDef*> written;
        for (auto& line : lines) {
            const auto  semi = line.find(';');
            const auto  eq = line.substr(0, semi).find('=');
            if (eq == std::string::npos) {
                continue;
            }
            const auto* def = FindSetting(Trim(std::string_view(line).substr(0, eq)));
            if (def && std::find(todo.begin(), todo.end(), def) != todo.end()) {
                line = line.substr(0, eq + 1) + def->ToText(s) + (semi != std::string::npos ? "  " + line.substr(semi) : "");
                written.push_back(def);
            }
        }
        for (const auto* def : todo) {
            if (std::find(written.begin(), written.end(), def) != written.end()) {
                continue;
            }
            const std::string head = "[" + ToLower(def->section) + "]";
            std::size_t       at = lines.size();
            bool              inside = false;
            bool              found = false;
            for (std::size_t i = 0; i < lines.size(); ++i) {
                const std::string t = ToLower(Trim(lines[i]));
                if (!t.empty() && t.front() == '[') {
                    inside = t.rfind(head, 0) == 0;
                    if (inside) {
                        found = true;
                        at = i + 1;
                    }
                } else if (inside && !t.empty() && t.front() != ';') {
                    at = i + 1;  // after the section's last key
                }
            }
            if (!found) {
                if (!lines.empty() && !Trim(lines.back()).empty()) {
                    lines.emplace_back();
                }
                lines.push_back(std::string("[") + def->section + "]");
                at = lines.size();
            }
            lines.insert(lines.begin() + static_cast<std::ptrdiff_t>(at), std::string(def->name) + "=" + def->ToText(s));
        }

        std::string out;
        for (const auto& line : lines) {
            out += line;
            out += eol;
        }
        return out;
    }

    bool Config::SaveKeysLocked(const std::vector<std::string>& names) const
    {
        std::error_code ec;
        if (iniPath_.has_parent_path()) {
            std::filesystem::create_directories(iniPath_.parent_path(), ec);
        }
        const std::string old = ReadWholeFile(iniPath_);
        if (old.empty() && std::filesystem::exists(iniPath_, ec) && std::filesystem::file_size(iniPath_, ec) > 0) {
            return false;  // there, but not readable now: do not replace it with a few keys
        }
        const std::string text = UpdateIniText(old, settings_, names);
        if (text == old) {
            return true;
        }
        std::ofstream out(iniPath_, std::ios::binary | std::ios::trunc);
        if (!out) {
            return false;
        }
        out << text;
        out.flush();
        return out.good();
    }

    bool Config::SaveToDisk() const
    {
        std::vector<std::string> names;
        for (const auto& def : SettingsTable()) {
            names.emplace_back(def.name);
        }
        std::scoped_lock lock(mutex_);
        return SaveKeysLocked(names);
    }

    bool Config::SetValue(std::string_view name, float value)
    {
        const auto* def = FindSetting(name);
        if (!def || def->panelOnly || !std::isfinite(value)) {
            return false;
        }
        std::scoped_lock lock(mutex_);
        def->Set(settings_, value);
        const auto touch = [&](const char* n) {
            if (std::find(changed_.begin(), changed_.end(), n) == changed_.end()) {
                changed_.emplace_back(n);
            }
        };
        touch(def->name);
        // the two shard counts move together
        if (settings_.maxShards < settings_.minShards) {
            if (std::string_view(def->name) == "iMaxShards") {
                settings_.minShards = settings_.maxShards;
                touch("iMinShards");
            } else {
                settings_.maxShards = settings_.minShards;
                touch("iMaxShards");
            }
        }
        return true;
    }

    bool Config::SaveChanged()
    {
        std::scoped_lock lock(mutex_);
        if (changed_.empty()) {
            return true;
        }
        if (!SaveKeysLocked(changed_)) {
            return false;
        }
        changed_.clear();
        return true;
    }

    void Config::ResetValues()
    {
        const Settings   defaults{};
        std::scoped_lock lock(mutex_);
        changed_.clear();
        for (const auto& def : SettingsTable()) {
            if (!def.panelOnly && std::string_view(def.name) != "iLanguage") {
                def.Set(settings_, def.Get(defaults));
                changed_.emplace_back(def.name);
            }
        }
    }

    void Config::ResetToDefaults()
    {
        std::scoped_lock lock(mutex_);
        settings_ = Settings{};
    }

    Settings Config::GetSettings() const
    {
        std::scoped_lock lock(mutex_);
        return settings_;
    }

    void Config::SetSettings(const Settings& next)
    {
        Settings clamped = next;
        ClampSettings(clamped);
        std::scoped_lock lock(mutex_);
        settings_ = clamped;
    }

    OverrideDatabase Config::GetOverrides() const
    {
        std::scoped_lock lock(mutex_);
        return overrides_;
    }

    namespace
    {
        std::string NormalizeModelPath(std::string p)
        {
            p = ToLower(Trim(p));
            for (auto& c : p) {
                if (c == '/') c = '\\';
            }
            if (p.rfind("meshes\\", 0) == 0) {
                p.erase(0, 7);
            }
            return p;
        }
    }

    void Config::LoadBlacklistFromString(const std::string& content)
    {
        std::vector<std::string> list;
        std::size_t pos = 0;
        while (pos <= content.size()) {
            const auto nl = content.find('\n', pos);
            std::string line = content.substr(pos, nl == std::string::npos ? std::string::npos : nl - pos);
            pos = (nl == std::string::npos) ? content.size() + 1 : nl + 1;
            line = Trim(line);
            if (line.empty() || line[0] == '#' || line[0] == ';') {
                continue;
            }
            line = NormalizeModelPath(line);
            if (std::find(list.begin(), list.end(), line) == list.end()) {
                list.push_back(std::move(line));
            }
        }
        std::scoped_lock lock(mutex_);
        blacklist_ = list;
        overrides_.blacklistedModels = std::move(list);
    }

    bool Config::SaveBlacklistLocked() const
    {
        std::error_code ec;
        std::filesystem::create_directories(blacklistPath_.parent_path(), ec);
        std::ofstream out(blacklistPath_, std::ios::binary | std::ios::trunc);
        if (!out) {
            return false;
        }
        out << "# Fluggegecheimen exclusions: one model path per line (relative to Data\\Meshes).\n"
            << "# Objects using these models never break. Edit by hand or in the Fluggegecheimen Panel mod (Exclusions tab).\n";
        for (const auto& m : blacklist_) {
            out << m << "\n";
        }
        return static_cast<bool>(out);
    }

    bool Config::AddToBlacklist(const std::string& modelPath)
    {
        const std::string norm = NormalizeModelPath(modelPath);
        if (norm.empty()) {
            return false;
        }
        std::scoped_lock lock(mutex_);
        if (std::find(blacklist_.begin(), blacklist_.end(), norm) != blacklist_.end()) {
            return false;
        }
        blacklist_.push_back(norm);
        overrides_.blacklistedModels = blacklist_;
        SaveBlacklistLocked();
        return true;
    }

    bool Config::RemoveFromBlacklist(const std::string& modelPath)
    {
        const std::string norm = NormalizeModelPath(modelPath);
        std::scoped_lock lock(mutex_);
        const auto it = std::find(blacklist_.begin(), blacklist_.end(), norm);
        if (it == blacklist_.end()) {
            return false;
        }
        blacklist_.erase(it);
        overrides_.blacklistedModels = blacklist_;
        SaveBlacklistLocked();
        return true;
    }

    std::vector<std::string> Config::GetBlacklist() const
    {
        std::scoped_lock lock(mutex_);
        return blacklist_;
    }
}
