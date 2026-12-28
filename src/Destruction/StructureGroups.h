// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <initializer_list>
#include <string>
#include <string_view>

namespace Fluggegecheimen
{
    // Things that lie in the folders of buildings and dungeons but are no part of a building. Everything else there
    // stays protected, so the words are exact and were checked against the full list of the game's models.
    enum class StructureGroup : std::uint8_t
    {
        None,
        Street,       // lamp and sign posts, shutters, trellises, chains, nests, hanging garlic
        WoodenPart,   // beams, ladders, partitions, stable doors and stalls
        Walkway,      // boardwalks and docks
        StoneFence    // low stone walls of farms
    };

    inline StructureGroup ClassifyStructure(std::string_view modelPath)
    {
        std::string m(modelPath);
        std::ranges::transform(m, m.begin(), [](unsigned char c) { return c == '/' ? '\\' : static_cast<char>(std::tolower(c)); });
        const auto             slash = m.rfind('\\');
        const std::string_view file = std::string_view(m).substr(slash == std::string::npos ? 0 : slash + 1);
        const auto             Has = [](std::string_view s, std::initializer_list<std::string_view> words) {
            return std::ranges::any_of(words, [&](auto w) { return s.find(w) != std::string_view::npos; });
        };
        // Quest things, pictures of the building menu, distant versions, spell effects
        if (Has(m, { "\\quest", "\\inventory\\", "\\interface\\", "\\tempassets\\", "\\prototype\\", "lod\\", "effects\\", "magic\\", "critters\\" })) {
            return StructureGroup::None;
        }
        if (Has(file, { "lamppost", "lightpost", "ighpost", "bannerpost", "hitchpost", "anchorchain", "birdsnest", "chickennest", "garlicbraid", "hangingelvesear",
                        "horsetrough", "bigplanter", "splanter0", "strellis", "trellislattice", "wrshutter" })) {
            return StructureGroup::Street;
        }
        if ((Has(file, { "ladder" }) && !Has(file, { "trapdoor", "ladderdoor", "bladder", "laddertall" })) ||
            Has(file, { "woodbeam", "implsupport", "farmbdivider", "loftwalldivider", "walldividershort", "stabledoor", "stablegate", "marketstall" }) ||
            (file.starts_with("impstable") && !Has(file, { "roof" }))) {
            return StructureGroup::WoodenPart;
        }
        if (Has(m, { "architecture\\farmhouse\\stonewall\\" }) && !Has(file, { "terrace" })) {
            return StructureGroup::StoneFence;  // terrace walls hold up the ground behind them
        }
        if (file.starts_with("walkway") || Has(file, { "rtdockramp", "whdockramp" }) ||
            (Has(m, { "architecture\\docks\\dock", "\\riften\\docks\\", "\\ravenrock\\docks\\" }) && !Has(file, { "dockbld" }))) {
            return StructureGroup::Walkway;  // "dockbld" carries the houses of Riften
        }
        return StructureGroup::None;
    }

    // Models one walks on like on the ground: streets and squares of the cities, roads. They never break, but blows
    // leave craters in them (only in what faces up). Checked against the full list of the game's models.
    inline bool IsPaving(std::string_view modelPath)
    {
        std::string m(modelPath);
        std::ranges::transform(m, m.begin(), [](unsigned char c) { return c == '/' ? '\\' : static_cast<char>(std::tolower(c)); });
        const auto             slash = m.rfind('\\');
        const std::string_view file = std::string_view(m).substr(slash == std::string::npos ? 0 : slash + 1);
        const auto             Has = [](std::string_view text, std::initializer_list<std::string_view> words) {
            return std::ranges::any_of(words, [&](auto w) { return text.find(w) != std::string_view::npos; });
        };
        if (Has(m, { "\\interior", "wrinteriors", "effects\\", "\\signage\\", "\\quest", "\\inventory\\", "\\interface\\", "magic\\", "mps\\" }) ||
            Has(file, { "lod", "water", "river", "sign", "lamp", "post", "wall", "broad", "marker", "fx", "door", "gate", "stall", "inner01", "lower0" })) {
            return false;
        }
        if (Has(m, { "landscape\\roads\\", "dwemer\\roads\\", "whiterun\\wrterrain\\" })) {
            return true;
        }
        for (const std::string_view start :
             { "solitudebase", "sninedivinecourt", "rtplaza0", "rttempleplaza", "rtcanalsplaza", "rtland", "whcenter", "whgrayquarter", "whvalunstrad",
               "whstonequarter", "whland", "whgqground", "whgroundpiece", "windhelmhighground", "mrkdwemerruinsground", "mrkdocksideland", "mrkkeepland",
               "mrkkeepwalk", "mrkvendorsq0", "mrktemplecragwalkway", "mrkhousingwalkway", "winterholdextcenter" }) {
            if (file.starts_with(start)) {
                return true;
            }
        }
        return Has(file, { "road", "pavement", "paving", "street", "cobble", "plaza", "courtyard", "sidewalk" });
    }
}
