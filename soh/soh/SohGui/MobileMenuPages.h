#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <string>
#include <vector>

namespace Ship {
// The registry owns the widgets. Only stable page names survive frame changes.
struct MobileMenuPages {
    enum Tab { System, Video, Audio, Input, Gameplay, Modes, Cheats, Editor, Rando, Unbound, Count };
    struct Page {
        std::string header, section, title;
    };
    std::array<std::vector<Page>, Count> pages;
    std::array<std::size_t, Count> selected{};
    int tab = System;
    std::vector<Page> modPages;
    std::size_t currentMod = 0;
    std::vector<Page> randoPoolPages;
    std::size_t currentRandoPool = 0;
    std::vector<Page> randoToolPages;
    std::size_t sidebarCount = 0;

    template <typename Registry>
    static std::size_t countSidebars(Registry& menu) {
        std::size_t count = 0;
        for (const auto& header : menu.GetMenuOrder()) {
            count += menu.GetMenuEntries().at(header).sidebarOrder.size();
        }
        return count;
    }

    static Tab category(const std::string& header, const std::string& section) {
        if (header == "Randomizer") return Rando;
        if (header == "Settings") {
            if (section == "Presets") return Modes;
            if (section == "Audio") return Audio;
            if (section == "Graphics" || section == "Dual Screen" || section == "Notifications") return Video;
            if (section == "Controls" || section == "Touch Controls" || section == "Controller HUD" ||
                section == "Input Viewer") return Input;
        }
        if (header == "Enhancements") {
            if (section == "Graphics" || section == "Timers") return Video;
            if (section == "Audio Editor") return Audio;
            if (section == "Cosmetics Editor") return Video;
            if (section == "Cheats") return Cheats;
            if (section == "Difficulty" || section == "Extra Modes" || section == "Minigames" ||
                section == "Presets") return Modes;
            return Gameplay;
        }
        return System;
    }

    // Mod API registration can happen after the menu opens. Widget values and
    // callbacks stay in the registry, so only new sidebars need a new catalog.
    template <typename Registry, typename Editors>
    void refresh(Registry& menu, const Editors& editorTabs) {
        const auto count = countSidebars(menu);
        if (!pages[System].empty() && sidebarCount == count) return;
        for (auto& group : pages) group.clear();
        modPages.clear();
        randoPoolPages.clear();
        randoToolPages.clear();
        bool hasRandoWorld = false;
        bool hasRandoShuffles = false;
        sidebarCount = count;
        for (const auto& header : menu.GetMenuOrder()) {
            auto& entry = menu.GetMenuEntries().at(header);
            for (const auto& section : entry.sidebarOrder) {
                if (section == "Search") continue;
                // Preserve Unbound pages with custom renderers and their original widget paths.
                if (header == "Network" && section == "NEI-Store") {
                    pages[Unbound].push_back({header, section, section});
                    continue;
                }
                if (header == "Settings" && section == "ROM Hacks") {
                    pages[Unbound].push_back({header, section, section});
                    continue;
                }
                if (entry.sidebars.at(section).registeredByMod) {
                    modPages.push_back({header, section, section});
                    continue;
                }
                if (header == "Randomizer") {
                    if (section == "General") {
                        pages[Rando].push_back({header, section, "Play & Seed"});
                        continue;
                    }
                    if (section == "Logic/Access" || section == "Dungeons") {
                        hasRandoWorld = true;
                        continue;
                    }
                    if (section == "Shuffles" || section == "Hints/Traps") {
                        hasRandoShuffles = true;
                        continue;
                    }
                    if (section == "Starting Items" || section == "Check Locations" ||
                        section == "Tricks/Glitches" || section == "Enemy Pools") {
                        randoPoolPages.push_back({header, section, section});
                        continue;
                    }
                    if (section == "Item Tracker" || section == "Entrance Tracker" ||
                        section == "Check Tracker" || section == "Hint Tracker" ||
                        section == "Plandomizer") {
                        randoToolPages.push_back({header, section, section});
                        continue;
                    }
                }
                auto& group = pages[category(header, section)];
                std::string title = section == "Mod Menu" ? "Mods" : section;
                if (section == "Graphics") title = header == "Settings" ? "Display" : "Visuals";
                if (section == "Controls") title = "Bindings";
                if (section == "Audio") title = "Volumes";
                if (section == "Notifications") title = "HUD & Alerts";
                if (section == "Skips & Speed-ups") title = "Skips & Speed";
                if (section == "Cheats") {
                    for (auto label : {"Resources", "World & Glitches", "Time & States"})
                        group.push_back({header, section, label});
                    title = "All Cheats";
                }
                if (header == "Dev Tools" && section != "General") continue;
                if (header == "Network" && !group.empty() && group.back().header == header) continue;
                if (header == "Dev Tools" || header == "Network") title = header;
                if (header == "Settings" && section == "General")
                    group.insert(group.begin(), {header, section, title});
                else
                    group.push_back({header, section, title});
                if (section == "Controls") group.push_back({header, section, "Sticks & Gyro"});
            }
        }
        // Match the tvOS default page order, retaining platform-specific controls after shared pages.
        auto prioritize = [&](Tab category, const std::vector<std::string>& order) {
            auto& group = pages[category];
            auto rank = [&](const Page& page) { return std::find(order.begin(),order.end(),page.title); };
            std::stable_sort(group.begin(),group.end(),[&](const Page& a, const Page& b){ return rank(a)<rank(b); });
        };
        for (const auto& sub : editorTabs)
            pages[Editor].push_back({"Editor", "Save Editor", sub.title});
        if (hasRandoWorld) pages[Rando].push_back({"Randomizer", "World & Logic", "World & Logic"});
        if (hasRandoShuffles) pages[Rando].push_back({"Randomizer", "Shuffles & Hints", "Shuffles & Hints"});
        if (!randoPoolPages.empty()) {
            if (currentRandoPool >= randoPoolPages.size()) currentRandoPool = 0;
            pages[Rando].push_back({"Randomizer", "Pools & Filters", "Pools & Filters"});
        }
        if (!randoToolPages.empty()) {
            pages[Rando].push_back({"Randomizer", "Trackers & Tools", "Trackers & Tools"});
        }
        if (!modPages.empty()) {
            if (currentMod >= modPages.size()) currentMod = 0;
            pages[Unbound].push_back({"Mods", "Mod Settings", "Mod Settings"});
        }
        prioritize(Unbound, {"NEI-Store", "Mod Settings", "ROM Hacks"});
        prioritize(Rando, {"Play & Seed", "World & Logic", "Shuffles & Hints", "Pools & Filters", "Trackers & Tools"});
        prioritize(System, {"General", "Mods"});
        prioritize(Video, {"Display", "Dual Screen", "Visuals", "HUD & Alerts"});
        prioritize(Gameplay, {"Quality of Life","Items","Fixes","Skips & Speed"});
        prioritize(Modes, {"Difficulty","Minigames","Extra Modes","Presets"});
        if (pages[tab].empty()) tab = System;
        for (int i = 0; i < Count; i++)
            if (selected[i] >= pages[i].size()) selected[i] = 0;
    }

    void advance(int delta) {
        for (int i = 0; i < Count; i++) {
            tab = (tab + delta + Count) % Count;
            if (!pages[tab].empty()) break;
        }
    }
};
} // namespace Ship
