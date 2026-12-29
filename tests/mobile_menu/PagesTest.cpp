#include "soh/SohGui/MobileMenuPages.h"
#include <cassert>
#include <map>

using Catalog = Ship::MobileMenuPages;

struct Registry {
    struct Sidebar {
        bool registeredByMod = false;
    };
    struct Entry {
        std::vector<std::string> sidebarOrder;
        std::map<std::string, Sidebar> sidebars;
    };
    std::vector<std::string> order;
    std::map<std::string, Entry> entries;
    auto& GetMenuEntries() { return entries; }
    const auto& GetMenuOrder() const { return order; }

    void add(std::string header, std::string section, bool mod = false) {
        if (!entries.count(header)) order.push_back(header);
        entries[header].sidebarOrder.push_back(section);
        entries[header].sidebars[section].registeredByMod = mod;
    }
};

int main() {
    Registry menu;
    menu.add("Settings", "Search");
    menu.add("Settings", "General");
    menu.add("Settings", "Touch Controls");
    menu.add("Settings", "Mod Menu");
    menu.add("Settings", "Dual Screen");
    menu.add("Settings", "Graphics");
    menu.add("Settings", "ROM Hacks");
    menu.add("Network", "Sail");
    menu.add("Network", "NEI-Store");

    Catalog catalog;
    std::vector<Catalog::Page> editors;
    catalog.refresh(menu, editors);
    const auto& system = catalog.pages[Catalog::System];
    const auto& unbound = catalog.pages[Catalog::Unbound];
    assert(system[0].title == "General" && system[1].title == "Mods" && system[1].section == "Mod Menu");
    assert(unbound.size() == 2 && unbound.front().section == "NEI-Store");
    assert(catalog.pages[Catalog::Input].front().section == "Touch Controls");
    const auto& video = catalog.pages[Catalog::Video];
    assert(video.size() == 2 && video[0].title == "Display" && video[1].title == "Dual Screen");
    assert(system.size() == 3);
    catalog.tab = Catalog::Unbound;
    menu.add("Mods", "PAK Loader", true);
    menu.add("Enhancements", "Graphics");
    menu.add("Enhancements", "Missing Link", true);
    catalog.refresh(menu, editors);
    assert(video.size() == 3 && video[1].title == "Dual Screen" && video[2].title == "Visuals");
    assert(unbound.size() == 3 && unbound.front().section == "NEI-Store");
    assert(unbound[1].title == "Mod Settings" && unbound[2].section == "ROM Hacks");
    assert(catalog.modPages.size() == 2 && catalog.modPages.front().section == "PAK Loader");
    assert(catalog.modPages.back().header == "Enhancements");
    catalog.currentMod = 1;
    catalog.refresh(menu, editors);
    assert(catalog.currentMod == 1 && catalog.modPages.size() == 2);
    catalog.advance(1);
    assert(catalog.tab == Catalog::System);
    catalog.advance(-1);
    assert(catalog.tab == Catalog::Unbound);

    Registry apple;
    apple.add("Settings", "General");
    apple.add("Settings", "Mod Menu");
    catalog.refresh(apple, editors);
    assert(unbound.empty() && system.size() == 2 && system[1].title == "Mods");
    assert(catalog.modPages.empty());

    // Verify all 14 Randomizer sidebars consolidate into 5 focused touch sub-tabs.
    Registry rando;
    rando.add("Settings", "General");
    for (const char* section : {
             "General", "Logic/Access", "Dungeons", "Shuffles", "Hints/Traps",
             "Starting Items", "Check Locations", "Tricks/Glitches", "Enemy Pools",
             "Plandomizer", "Item Tracker", "Entrance Tracker", "Check Tracker", "Hint Tracker",
         }) {
        rando.add("Randomizer", section);
    }
    rando.add("Randomizer", "Custom Mod Rando", true);
    catalog.refresh(rando, editors);
    const auto& randoTabs = catalog.pages[Catalog::Rando];
    assert(randoTabs.size() == 5);
    assert(randoTabs[0].title == "Play & Seed" && randoTabs[0].section == "General");
    assert(randoTabs[1].title == "World & Logic");
    assert(randoTabs[2].title == "Shuffles & Hints");
    assert(randoTabs[3].title == "Pools & Filters");
    assert(randoTabs[4].title == "Trackers & Tools");
    assert(catalog.randoPoolPages.size() == 4);
    assert(catalog.randoPoolPages[0].section == "Starting Items");
    assert(catalog.randoPoolPages[3].section == "Enemy Pools");
    assert(catalog.randoToolPages.size() == 5);
    assert(catalog.modPages.size() == 1 && catalog.modPages.front().section == "Custom Mod Rando");
    // Unknown non-mod Randomizer sidebars must remain accessible rather than silently dropped.
    rando.add("Randomizer", "Future Section");
    catalog.refresh(rando, editors);
    assert(randoTabs.size() == 6 && randoTabs.back().section == "Future Section");
}
