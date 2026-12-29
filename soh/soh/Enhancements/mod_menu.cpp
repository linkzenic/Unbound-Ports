#include "soh/unbound/SceneDB.h"
#include <algorithm>
#include <cctype>
#include <map>
#include <set>
#include <vector>
#include <spdlog/spdlog.h>

#include <ship/utils/StringHelper.h>
#include <ship/Context.h>
#include <ship/resource/File.h>

#include "mod_menu.h"
#include "SharedGraphicsFolder.h"
#include "BundledMlGraphics.h"
#include "soh/Enhancements/audio/OotrsArchive.h"
#include "soh/ModApi/ModApi.h"
#include "soh/ModApi/ModStore/ModStore.h"
#include "soh/OTRGlobals.h"
#include "soh/util.h"
#include "soh/SohGui/MenuTypes.h"
#include "soh/SohGui/SohMenu.h"
#include "soh/SohGui/SohGui.hpp"
#include "soh/SohGui/UIWidgets.hpp"
#ifdef __ANDROID__
#include <SDL2/SDL.h>
#include <jni.h>

// Java owns the optional download and verifies the completed pack before returning it.
static std::string AndroidTexturePack(bool showDialog, bool reloaded) {
    auto* env = static_cast<JNIEnv*>(SDL_AndroidGetJNIEnv());
    auto activity = static_cast<jobject>(SDL_AndroidGetActivity());
    if (!env || !activity) return {};
    jclass cls = env->GetObjectClass(activity);
    std::string result;
    if (showDialog) {
        auto method = env->GetMethodID(cls, reloaded ? "showOotReloadedDownload" : "showMissingLinkHdDownload", "()V");
        if (method) env->CallVoidMethod(activity, method);
    } else {
        auto method = env->GetMethodID(cls, reloaded ? "getOotReloadedPack" : "getMissingLinkHdPack", "()Ljava/lang/String;");
        auto path = method ? static_cast<jstring>(env->CallObjectMethod(activity, method)) : nullptr;
        if (path && !env->ExceptionCheck()) {
            const char* utf = env->GetStringUTFChars(path, nullptr);
            if (utf) { result = utf; env->ReleaseStringUTFChars(path, utf); }
        }
        if (path) env->DeleteLocalRef(path);
    }
    if (env->ExceptionCheck()) { env->ExceptionClear(); result.clear(); }
    env->DeleteLocalRef(cls); env->DeleteLocalRef(activity);
    return result;
}
static std::string downloadedMlPack;
static std::string downloadedReloadedPack;
void ShowOotReloadedDownload() {
    AndroidTexturePack(true, true);
}
void ShowMissingLinkHdDownload() {
    AndroidTexturePack(true, false);
}
#endif

std::vector<std::string> enabledModFiles;
std::vector<std::string> disabledModFiles;
std::vector<std::string> unsupportedFiles;
std::map<std::string, std::filesystem::path> filePaths;
static std::set<std::filesystem::path> sharedGraphicsArchives;
#ifdef __IOS__
static std::set<std::string> unsupportedAppleMods;
#endif
static std::vector<BundledMlGraphics::Pack> bundledSupportPacks;
static std::vector<std::string> completeModOrder;
static int dragSourceIndex = -1;
static std::set<std::string> selectedEnabledModFiles;
static int lastSelectedModIndex = -1;
static bool boxSelectingMods = false;
static ImVec2 boxSelectStart;

struct ModRowBounds {
    std::string file;
    size_t index;
    ImVec2 min;
    ImVec2 max;
};

static std::vector<ModRowBounds> modRowBounds;

bool PointInRow(const ImVec2& point, const ModRowBounds& row) {
    return point.x >= row.min.x && point.x <= row.max.x && point.y >= row.min.y && point.y <= row.max.y;
}

bool RectIntersectsRow(const ImVec2& min, const ImVec2& max, const ModRowBounds& row) {
    return min.x <= row.max.x && max.x >= row.min.x && min.y <= row.max.y && max.y >= row.min.y;
}

namespace SohGui {
extern std::shared_ptr<SohMenu> mSohMenu;
}

static WidgetInfo enableModsWidget;
static WidgetInfo tabHotkeyWidget;

#define CVAR_SHARED_GRAPHICS_FOLDER CVAR_SETTING("SharedGraphicsFolder")

// Keep explicit opt-outs separate so newly installed store packs still enable on discovery.
#define CVAR_DISABLED_ARCHIVES CVAR_SETTING("DisabledArchives")
static std::set<std::string> disabledArchives;

#define CVAR_ENABLED_MODS_NAME CVAR_SETTING("EnabledMods")
#define CVAR_ENABLED_MODS_DEFAULT ""
#define CVAR_ENABLED_MODS_VALUE CVarGetString(CVAR_ENABLED_MODS_NAME, CVAR_ENABLED_MODS_DEFAULT)

// "|" was chosen as the separator due to
// it being an invalid character in NTFS
// and being rarely used in ext4
// it is also an ASCII character
// improving portability

// if being an ASCII character is not a requirement,
// other possible candidates include:
// - U+FFFF: non-character
// - any private use character
#define SEPARATOR "|"

void SetEnabledModsCVarValue() {
    std::string s = "";

    const auto order = BundledMlGraphics::MergeUserOrder(completeModOrder, enabledModFiles, bundledSupportPacks);
    for (const auto& modPath : order) {
        s += modPath + SEPARATOR;
    }

    // remove trailing separator if present
    if (s.length() != 0) {
        s.pop_back();
    }

    CVarSetString(CVAR_ENABLED_MODS_NAME, s.c_str());
    std::string disabled;
    for (const auto& name : disabledArchives) {
        if (!disabled.empty()) disabled += SEPARATOR;
        disabled += name;
    }
    CVarSetString(CVAR_DISABLED_ARCHIVES, disabled.c_str());
    Ship::Context::GetRawInstance()->GetWindow()->GetGui()->SaveConsoleVariablesNextFrame();
}

void AfterModChange() {
    // disabled mods are always sorted
    std::sort(disabledModFiles.begin(), disabledModFiles.end(), [](const std::string& a, const std::string& b) {
        return std::lexicographical_compare(a.begin(), a.end(), b.begin(), b.end(),
                                            [](char c1, char c2) { return std::tolower(c1) < std::tolower(c2); });
    });
}

void ClearSelectedMods() {
    selectedEnabledModFiles.clear();
    lastSelectedModIndex = -1;
}

void SelectOnlyMod(const std::string& file, int index) {
    selectedEnabledModFiles.clear();
    selectedEnabledModFiles.insert(file);
    lastSelectedModIndex = index;
}

void HandleModSelection(size_t index, const std::string& file) {
    const ImGuiIO& io = ImGui::GetIO();

    if (io.KeyShift && lastSelectedModIndex >= 0 && lastSelectedModIndex < static_cast<int>(enabledModFiles.size())) {
        const size_t lastIndex = static_cast<size_t>(lastSelectedModIndex);
        const size_t startIndex = std::min(lastIndex, index);
        const size_t endIndex = std::max(lastIndex, index);
        selectedEnabledModFiles.clear();
        for (size_t i = startIndex; i <= endIndex; i++)
            selectedEnabledModFiles.insert(enabledModFiles[i]);
    } else if (io.KeyCtrl) {
        if (selectedEnabledModFiles.erase(file) == 0)
            selectedEnabledModFiles.insert(file);
        lastSelectedModIndex = static_cast<int>(index);
    } else {
        SelectOnlyMod(file, static_cast<int>(index));
    }
}

void UpdateBoxSelection() {
    if (!ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) && !boxSelectingMods)
        return;

    ImGuiIO& io = ImGui::GetIO();
    if (!boxSelectingMods && ImGui::IsMouseClicked(ImGuiMouseButton_Left) &&
        !std::any_of(modRowBounds.begin(), modRowBounds.end(),
                     [&](const ModRowBounds& row) { return PointInRow(io.MousePos, row); })) {
        boxSelectingMods = true;
        boxSelectStart = io.MousePos;
        selectedEnabledModFiles.clear();
    }

    if (!boxSelectingMods)
        return;

    ImVec2 selectionMin(std::min(boxSelectStart.x, io.MousePos.x), std::min(boxSelectStart.y, io.MousePos.y));
    ImVec2 selectionMax(std::max(boxSelectStart.x, io.MousePos.x), std::max(boxSelectStart.y, io.MousePos.y));

    selectedEnabledModFiles.clear();
    for (const auto& row : modRowBounds)
        if (RectIntersectsRow(selectionMin, selectionMax, row)) {
            selectedEnabledModFiles.insert(row.file);
            lastSelectedModIndex = static_cast<int>(row.index);
        }

    ImGui::GetWindowDrawList()->AddRectFilled(selectionMin, selectionMax, IM_COL32(80, 145, 220, 35));
    ImGui::GetWindowDrawList()->AddRect(selectionMin, selectionMax, IM_COL32(80, 145, 220, 180));
    if (ImGui::IsMouseReleased(ImGuiMouseButton_Left))
        boxSelectingMods = false;
}

void MoveSelectedModsToInsertionIndex(size_t insertionIndex) {
    if (dragSourceIndex < 0 || dragSourceIndex >= static_cast<int>(enabledModFiles.size()))
        return;

    insertionIndex = std::min(insertionIndex, enabledModFiles.size());

    if (!selectedEnabledModFiles.contains(enabledModFiles[dragSourceIndex]))
        SelectOnlyMod(enabledModFiles[dragSourceIndex], dragSourceIndex);

    std::vector<std::string> movedFiles;
    for (size_t i = enabledModFiles.size(); i-- > 0;) {
        if (selectedEnabledModFiles.contains(enabledModFiles[i])) {
            movedFiles.push_back(enabledModFiles[i]);
            enabledModFiles.erase(enabledModFiles.begin() + i);
            insertionIndex -= i < insertionIndex;
        }
    }

    std::reverse(movedFiles.begin(), movedFiles.end());
    insertionIndex = std::min(insertionIndex, enabledModFiles.size());
    enabledModFiles.insert(enabledModFiles.begin() + insertionIndex, movedFiles.begin(), movedFiles.end());
    lastSelectedModIndex = -1;
}

std::vector<std::string> GetEnabledModsFromCVar() {
    std::string enabledModsCVarValue = CVAR_ENABLED_MODS_VALUE;
    if (enabledModsCVarValue.empty())
        return {};
    return StringHelper::Split(enabledModsCVarValue, SEPARATOR);
}

std::vector<std::string>& GetModFiles(bool enabled) {
    return enabled ? enabledModFiles : disabledModFiles;
}

std::shared_ptr<Ship::ArchiveManager> GetArchiveManager() {
    return Ship::Context::GetRawInstance()->GetResourceManager()->GetArchiveManager();
}

bool IsValidExtension(std::string extension) {
    if (
#ifdef INCLUDE_MPQ_SUPPORT
        // .mpq doesn't make sense to support because all tools to make such mods output OTR
        StringHelper::IEquals(extension, ".otr") /*|| StringHelper::IEquals(extension, ".mpq")*/ ||
#endif
        // .zip needs to be excluded because mods are most often distributed in zip archives
        // and thus could contain .otr/o2r files
        StringHelper::IEquals(extension, ".o2r") /*|| StringHelper::IEquals(extension, ".zip")*/) {
        return true;
    }
    return false;
}

bool IsOotrsExtension(std::string extension) {
    return StringHelper::IEquals(extension, ".ootrs");
}

static std::string ModsFolder() {
    std::string modsPath = Ship::Context::LocateFileAcrossAppDirs("mods", appShortName);
    return (modsPath.empty() || !std::filesystem::is_directory(modsPath)) ? "" : modsPath;
}

static bool ScanModsFolder(const std::string& modsPath, std::vector<std::filesystem::path>& ootrsFiles) {
    std::map<std::string, std::string> newMods;
    for (const std::filesystem::directory_entry& p : std::filesystem::recursive_directory_iterator(
             modsPath, std::filesystem::directory_options::follow_directory_symlink)) {
        if (p.is_directory()) {
            continue;
        }
        std::string filename =
            p.path().filename().generic_string().substr(0, p.path().filename().generic_string().rfind("."));
        std::string extension = p.path().extension().generic_string();
        if (IsOotrsExtension(extension)) {
            ootrsFiles.push_back(p.path());
            continue;
        }
        if (!IsValidExtension(extension)) {
            continue;
        }
        if (!SohUtils::Contains(filename, enabledModFiles)) {
            newMods.emplace(p.path().lexically_normal().generic_string(), filename);
        }
#ifdef __TVOS__
        filePaths.insert_or_assign(filename, p.path());
#else
        filePaths.emplace(filename, p.path());
#endif
    }
    for (auto& [path, name] : newMods) {
        enabledModFiles.push_back(name);
    }
    return !newMods.empty();
}

static bool PruneMissingMods() {
    return std::erase_if(enabledModFiles, [](const std::string& mod) { return !filePaths.contains(mod); }) > 0;
}

static bool ScanSharedGraphicsFolder(const std::string& ownFolder) {
    bool changed = false;
    const std::string folder = CVarGetString(CVAR_SHARED_GRAPHICS_FOLDER, "");
    for (const auto& path : SharedGraphicsFolder::ListFiles(folder, ownFolder)) {
        const std::string name = path.stem().string();
        // Local packages keep their identity and path if both folders have the same name.
        if (!filePaths.emplace(name, path).second) {
            continue;
        }
        sharedGraphicsArchives.insert(path);
        if (!SohUtils::Contains(name, enabledModFiles)) {
            enabledModFiles.push_back(name);
            changed = true;
        }
    }
    if (!folder.empty()) {
        SPDLOG_INFO("[Graphics] Referencing {} pack(s) in '{}'", sharedGraphicsArchives.size(), folder);
    }
    return changed;
}

static void LoadEnabledModArchives(std::vector<std::filesystem::path>& ootrsFiles) {
#ifdef __IOS__
    unsupportedAppleMods.clear();
#endif
    for (const std::string& mod : enabledModFiles) {
        if (filePaths.contains(mod)) {
            const auto& path = filePaths.at(mod);
            auto archive = GetArchiveManager()->AddArchive(path.generic_string());
#ifdef __IOS__
            if (archive != nullptr) {
                const auto resources = archive->ListFiles();
                bool hasCode = resources != nullptr && std::any_of(resources->begin(), resources->end(),
                    [](const auto& file) { return SharedGraphicsFolder::IsCodeResource(file.second); });
                auto manifest = archive->LoadFile("manifest.json");
                if (manifest != nullptr && manifest->IsLoaded && manifest->Buffer != nullptr) {
                    try {
                        const auto json = nlohmann::json::parse(manifest->Buffer->begin(), manifest->Buffer->end());
                        hasCode = hasCode || json.contains("binaries");
                    } catch (const std::exception&) {
                        hasCode = true;
                    }
                }
                if (hasCode) {
                    unsupportedAppleMods.insert(mod);
                    SPDLOG_WARN("[Mods] '{}' requires an external native plugin; excluded on Apple mobile", mod);
                    GetArchiveManager()->RemoveArchive(archive);
                    continue;
                }
            }
#endif
            if (archive != nullptr && sharedGraphicsArchives.contains(path)) {
                const auto resources = archive->ListFiles();
                const bool hasCode = resources != nullptr && std::any_of(resources->begin(), resources->end(),
                    [](const auto& file) { return SharedGraphicsFolder::IsCodeResource(file.second); });
                if (hasCode) {
                    SPDLOG_WARN("[Graphics] '{}' is a code package; install it in Unbound's own mods folder", mod);
                    GetArchiveManager()->RemoveArchive(archive);
                }
            }
        }
    }
    std::sort(ootrsFiles.begin(), ootrsFiles.end());
    SOH::MountOotrsArchives(ootrsFiles);
}

void UpdateModFiles(bool init = false, bool reset = false) {
    if (init || reset) {
        enabledModFiles = GetEnabledModsFromCVar();
        ClearSelectedMods();
    }
    disabledModFiles.clear();
    if (init || reset) {
        disabledArchives.clear();
        const std::string saved = CVarGetString(CVAR_DISABLED_ARCHIVES, "");
        if (!saved.empty()) {
            const auto names = StringHelper::Split(saved, SEPARATOR);
            disabledArchives.insert(names.begin(), names.end());
        }
    }
    unsupportedFiles.clear();
    filePaths.clear();
    sharedGraphicsArchives.clear();
    bundledSupportPacks.clear();
    bool changed = false;
    std::vector<std::filesystem::path> ootrsFiles;
#ifdef __TVOS__
    const auto protectedMods = Ship::Context::GetPathRelativeToAppBundle("BundledMods");
    if (std::filesystem::is_directory(protectedMods)) changed |= ScanModsFolder(protectedMods, ootrsFiles);
#endif
    std::string modsPath = ModsFolder();
    if (!modsPath.empty()) {
        if (init) {
            ModStore_ApplyPending(modsPath);
            UserFiles_ApplyPending(modsPath);
        }
        changed |= ScanModsFolder(modsPath, ootrsFiles);
    }
    changed |= ScanSharedGraphicsFolder(modsPath);
#if defined(__ANDROID__) || defined(__IOS__)
    const auto bundleIndex = Ship::Context::LocateFileAcrossAppDirs(".bundled-mods/installed.tsv", appShortName);
    auto bundled = BundledMlGraphics::Read(bundleIndex);
#ifdef __IOS__
    const auto embeddedIndex = std::filesystem::path(Ship::Context::GetAppBundlePath()) /
                               "ManagedSupport/.bundled-mods/installed.tsv";
    bundled = BundledMlGraphics::WithEmbedded(std::move(bundled), BundledMlGraphics::Read(embeddedIndex));
#ifdef __TVOS__
    const auto privateIndex = std::filesystem::path(Ship::Context::GetAppBundlePath()) / ".bundled-mods/installed.tsv";
    bundled = BundledMlGraphics::WithEmbedded(std::move(bundled), BundledMlGraphics::Read(privateIndex));
#endif
#endif
#ifdef __ANDROID__
    // Discover only at startup: a completed download takes effect on the next launch.
    if (init) {
        downloadedMlPack = AndroidTexturePack(false, false);
        downloadedReloadedPack = AndroidTexturePack(false, true);
    }
    // Give an existing shared or user-selected base pack priority over the downloaded copy.
    if (!downloadedReloadedPack.empty() &&
        std::none_of(enabledModFiles.begin(), enabledModFiles.end(), BundledMlGraphics::IsReloaded) &&
        std::none_of(bundled.begin(), bundled.end(), [](const auto& pack) { return BundledMlGraphics::IsReloaded(pack.name); })) {
        bundled.insert(bundled.begin(), {10, "graphics", "OoT-Reloaded-v11-HD", downloadedReloadedPack, "bundled"});
    }
    if (!downloadedMlPack.empty()) {
        bundled.push_back({45, "graphics", "MissingLink-Downloaded-HD", downloadedMlPack, "bundled"});
        std::stable_sort(bundled.begin(), bundled.end(), [](const auto& a, const auto& b) { return a.priority < b.priority; });
    }
#endif
    bundledSupportPacks = bundled;
    for (const auto& pack : bundled) filePaths[pack.name] = pack.path;
    const auto ordered = BundledMlGraphics::Order(enabledModFiles, bundled);
    changed |= ordered != enabledModFiles;
    enabledModFiles = ordered;
#endif
    // Keep unavailable folders' order so reconnecting storage restores their packs.
    const std::string sharedFolder = CVarGetString(CVAR_SHARED_GRAPHICS_FOLDER, "");
    std::error_code sharedError;
    const bool sharedUnavailable = !sharedFolder.empty() &&
        (!std::filesystem::is_directory(sharedFolder, sharedError) || sharedError);
    if (!modsPath.empty() && !sharedUnavailable) {
        changed |= PruneMissingMods();
    }
    // Apply exclusions after discovery (including the shared folder), before mounting.
    const auto userMods = BundledMlGraphics::UserEditable(enabledModFiles, bundledSupportPacks);
    for (const auto& name : userMods) {
        if (disabledArchives.contains(name) && filePaths.contains(name)) {
            disabledModFiles.push_back(name);
        }
    }
    std::erase_if(enabledModFiles, [](const auto& name) { return disabledArchives.contains(name) &&
        SohUtils::Contains(name, disabledModFiles); });
    AfterModChange();
    if (init) {
        LoadEnabledModArchives(ootrsFiles);
    }
    completeModOrder = enabledModFiles;
    if (changed) {
        SetEnabledModsCVarValue();
    }
    // Mounting uses the complete list above. Selection, arrows, drag/drop and
    // Clear List operate exclusively on user rows, never on managed support.
    enabledModFiles = BundledMlGraphics::UserEditable(enabledModFiles, bundledSupportPacks);
    disabledModFiles = BundledMlGraphics::UserEditable(disabledModFiles, bundledSupportPacks);
    if (init) {
        SceneDB::Instance->LoadCustomScenes();
    }
}

extern "C" void gfx_texture_cache_clear();

void EnableMod(std::string file) {
    disabledModFiles.erase(std::find(disabledModFiles.begin(), disabledModFiles.end(), file));
    disabledArchives.erase(file);
    enabledModFiles.push_back(file);

    // TODO: runtime changes
    // GetArchiveManager()->AddArchive(file);
    ClearSelectedMods();
    AfterModChange();
}

void DisableMod(std::string file) {
    enabledModFiles.erase(std::find(enabledModFiles.begin(), enabledModFiles.end(), file));
    disabledArchives.insert(file);
    disabledModFiles.insert(disabledModFiles.begin(), file);

    // TODO: runtime changes
    // GetArchiveManager()->RemoveArchive(file);
    ClearSelectedMods();
    AfterModChange();
}

static std::string ModDisplayName(const std::string& mod) {
    auto path = filePaths.find(mod);
    if (path == filePaths.end()) {
        return mod + " (missing)";
    }
#ifdef __IOS__
    if (unsupportedAppleMods.contains(mod)) {
        return path->second.filename().generic_string() + " (unsupported native plugin; not loaded)";
    }
#endif
    return path->second.filename().generic_string();
}

static void DrawModTrust(const std::string& mod) {
    auto path = filePaths.find(mod);
    if (path == filePaths.end()) {
        return;
    }
    const std::string trust = ModLoader_DescribeTrust(path->second.generic_string());
    if (trust.empty()) {
        return;
    }
    ImGui::SameLine();
    ImGui::TextDisabled("(%s)", trust.c_str());
}

void HandleModDropBoundaries() {
    const ImGuiPayload* payload = ImGui::GetDragDropPayload();
    if (modRowBounds.empty() || payload == nullptr || !payload->IsDataType("DragMove"))
        return;

    ImVec2 mousePos = ImGui::GetIO().MousePos;
    float hitPadding = std::max(4.0f, ImGui::GetTextLineHeightWithSpacing() * 0.35f);
    float lineStartX = ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMin().x;
    float lineEndX = ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x;
    int hoveredInsertionIndex = -1;
    float hoveredLineY = 0.0f;

    auto testBoundary = [&](size_t insertionIndex, float lineY) {
        if (mousePos.x < lineStartX || mousePos.x > lineEndX || mousePos.y < lineY - hitPadding ||
            mousePos.y > lineY + hitPadding) {
            return;
        }

        hoveredInsertionIndex = static_cast<int>(insertionIndex);
        hoveredLineY = lineY;
    };

    testBoundary(modRowBounds.front().index + 1, modRowBounds.front().min.y);
    for (size_t i = 0; i + 1 < modRowBounds.size(); i++)
        testBoundary(modRowBounds[i].index, (modRowBounds[i].max.y + modRowBounds[i + 1].min.y) * 0.5f);
    testBoundary(modRowBounds.back().index, modRowBounds.back().max.y);

    if (hoveredInsertionIndex == -1)
        return;

    ImGui::GetWindowDrawList()->AddLine(ImVec2(lineStartX, hoveredLineY), ImVec2(lineEndX, hoveredLineY),
                                        IM_COL32(255, 211, 96, 255), 2.0f);
    if (ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
        IM_ASSERT(payload->DataSize == sizeof(int));
        dragSourceIndex = *(const int*)payload->Data;
        MoveSelectedModsToInsertionIndex(static_cast<size_t>(hoveredInsertionIndex));
        dragSourceIndex = -1;
        AfterModChange();
    }
}

void DrawMods(bool enabled) {
    std::vector<std::string>& selectedModFiles = GetModFiles(enabled);
    if (selectedModFiles.empty()) {
        return;
    }

    bool madeAnyChange = false;
    int switchFromIndex = -1;
    int switchToIndex = -1;

    if (enabled) {
        UpdateBoxSelection();
        modRowBounds.clear();
    }

    for (size_t i = selectedModFiles.size() - 1; i != SIZE_MAX; i--) {
        std::string file = selectedModFiles[i];
        if (enabled) {
            ImGui::BeginGroup();
        }
        // if (UIWidgets::StateButton((file + "_left_right").c_str(), enabled ? ICON_FA_ARROW_RIGHT :
        // ICON_FA_ARROW_LEFT,
        //                            ImVec2(25, 25), UIWidgets::ButtonOptions().Color(THEME_COLOR))) {
        //     if (enabled) {
        //         DisableMod(file);
        //     } else {
        //         EnableMod(file);
        //     }
        // }

        // it's not relevant to reorder disabled mods
        if (enabled) {
            // ImGui::SameLine();
            if (i == selectedModFiles.size() - 1) {
                ImGui::BeginDisabled();
            }
            if (UIWidgets::StateButton((file + "_up").c_str(), ICON_FA_ARROW_UP, ImVec2(25, 25),
                                       UIWidgets::ButtonOptions().Color(THEME_COLOR))) {
                madeAnyChange = true;
                switchFromIndex = static_cast<int>(i);
                switchToIndex = static_cast<int>(i + 1);
            }
            if (i == selectedModFiles.size() - 1) {
                ImGui::EndDisabled();
            }

            ImGui::SameLine();
            if (i == 0) {
                ImGui::BeginDisabled();
            }
            if (UIWidgets::StateButton((file + "_down").c_str(), ICON_FA_ARROW_DOWN, ImVec2(25, 25),
                                       UIWidgets::ButtonOptions().Color(THEME_COLOR))) {
                madeAnyChange = true;
                switchFromIndex = static_cast<int>(i);
                switchToIndex = static_cast<int>(i - 1);
            }
            if (i == 0) {
                ImGui::EndDisabled();
            }
        }

        ImGui::SameLine();
        std::string displayName = ModDisplayName(file);
        if (enabled) {
            ImGui::PushID(file.c_str());
            float selectableWidth =
                ImGui::CalcTextSize(displayName.c_str()).x + ImGui::GetStyle().FramePadding.x * 2.0f;
            if (ImGui::Selectable(displayName.c_str(), selectedEnabledModFiles.contains(file), 0,
                                  ImVec2(selectableWidth, 0.0f)))
                HandleModSelection(i, file);
            ImGui::PopID();
        } else {
            ImGui::Text("%s", displayName.c_str());
        }
        DrawModTrust(file);

        if (enabled) {
            ImGui::EndGroup();
            modRowBounds.push_back({ file, i, ImGui::GetItemRectMin(), ImGui::GetItemRectMax() });
            if (ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceAllowNullID)) {
                int sourceIndex = static_cast<int>(i);
                if (!selectedEnabledModFiles.contains(file))
                    SelectOnlyMod(file, sourceIndex);
                ImGui::SetDragDropPayload("DragMove", &sourceIndex, sizeof(int));
                if (selectedEnabledModFiles.size() == 1) {
                    ImGui::Text("Move %s", file.c_str());
                } else {
                    ImGui::Text("Move %zu mods", selectedEnabledModFiles.size());
                }
                ImGui::EndDragDropSource();
            }
        }
    }

    if (enabled) {
        HandleModDropBoundaries();
    }

    if (madeAnyChange) {
        std::iter_swap(selectedModFiles.begin() + switchFromIndex, selectedModFiles.begin() + switchToIndex);
        ClearSelectedMods();
        AfterModChange();
    }
}

bool editing = false;

void DrawCustomMusicSummary() {
    size_t songCount = SOH::GetOotrsSongCount();
    const std::vector<std::string>& skipped = SOH::GetOotrsSkippedForCustomBank();

    if (songCount == 0 && skipped.empty()) {
        return;
    }

    if (skipped.empty()) {
        ImGui::Text("Custom Music: %zu song(s) loaded from .ootrs files", songCount);
        return;
    }

    ImGui::Text("Custom Music: %zu song(s) loaded from .ootrs files", songCount);
    ImGui::SameLine();
    ImGui::TextColored(UIWidgets::ColorValues.at(UIWidgets::Colors::Yellow), "(%zu skipped)", skipped.size());
    if (ImGui::IsItemHovered()) {
        ImGui::BeginTooltip();
        ImGui::Text("Custom soundbanks are not supported yet:");
        for (const std::string& file : skipped) {
            ImGui::BulletText("%s", file.c_str());
        }
        ImGui::EndTooltip();
    }
}

void ModMenuWindow::DrawElement() {
    SohGui::mSohMenu->MenuDrawItem(enableModsWidget, THEME_COLOR);
    ImGui::SameLine();
    SohGui::mSohMenu->MenuDrawItem(tabHotkeyWidget, THEME_COLOR);

    ImGui::TextColored(
        UIWidgets::ColorValues.at(UIWidgets::Colors::Yellow),
        "Mods are currently not reloaded at runtime. Close and re-open Ship for the changes to take effect.\n"
        "Drag ordering for the enabled list is available.\nMod priority is top to bottom. They override mods listed "
        "below them.");

    UIWidgets::CVarInputString("Shared graphics folder", CVAR_SHARED_GRAPHICS_FOLDER,
        UIWidgets::InputOptions().Color(THEME_COLOR).PlaceholderText("Optional existing graphics pack folder")
            .Tooltip("Read texture and model packs from an existing folder. Files stay in place. Restart after changing."));
    if (sharedGraphicsArchives.size() > 0) {
        ImGui::Text("%zu shared graphics pack(s) available", sharedGraphicsArchives.size());
    }
    if (std::any_of(bundledSupportPacks.begin(), bundledSupportPacks.end(), BundledMlGraphics::IsManaged)) {
        ImGui::TextWrapped("Game compatibility support is included and managed automatically by Unbound. "
                           "Only user mods are listed below.");
    }

    DrawCustomMusicSummary();

    // if (UIWidgets::Button(
    //         "Update", UIWidgets::ButtonOptions({ { .disabled = editing, .disabledTooltip = "Currently editing..." }
    //         })
    //                       .Size(UIWidgets::Sizes::Inline)
    //                       .Color(THEME_COLOR))) {
    //     UpdateModFiles();
    // }
    // ImGui::SameLine();
    if (UIWidgets::Button("Edit",
                          UIWidgets::ButtonOptions({ { .disabled = editing, .disabledTooltip = "Already editing..." } })
                              .Size(UIWidgets::Sizes::Inline)
                              .Color(THEME_COLOR))) {
        editing = true;
    }
    if (editing) {
        ImGui::SameLine();
        if (UIWidgets::Button("Cancel", UIWidgets::ButtonOptions().Size(UIWidgets::Sizes::Inline))) {
            editing = false;
            UpdateModFiles(false, true);
        }
        ImGui::SameLine();
        if (UIWidgets::Button("Clear List", UIWidgets::ButtonOptions().Size(UIWidgets::Sizes::Inline))) {
            SohGui::RegisterPopup("Clear List",
                                  "Clear the user mod list and rebuild it on next boot. "
                                  "Included game compatibility support stays enabled.\nClick Apply & Close "
                                  "to save this change.",
                                  "Clear", "Cancel", [&]() {
                                      enabledModFiles.clear();
                                      ClearSelectedMods();
                                      AfterModChange();
                                  });
        }
        ImGui::SameLine();
        if (UIWidgets::Button("Apply & Close",
                              UIWidgets::ButtonOptions().Size(UIWidgets::Sizes::Inline).Color(THEME_COLOR))) {
            SohGui::RegisterPopup("Apply & Close",
                                  "Application currently requires a restart. Save the mod info and close SoH?", "Close",
                                  "Cancel", [&]() {
                                      // TODO: runtime changes
                                      SetEnabledModsCVarValue();
                                      // TODO: runtime changes
                                      /*
                                      gfx_texture_cache_clear();
                                      SOH::SkeletonPatcher::ClearSkeletons();
                                      */
                                      Ship::Context::GetRawInstance()->GetConsoleVariables()->Save();
                                      Ship::Context::GetRawInstance()->GetWindow()->Close();
                                  });
        }
    }
    ImGui::BeginDisabled(!editing);
    if (ImGui::BeginTable("tableMods", 1, ImGuiTableFlags_BordersH | ImGuiTableFlags_BordersV)) {
        ImGui::TableSetupColumn("Enabled Mods", ImGuiTableColumnFlags_WidthStretch);
        ImGui::PushItemFlag(ImGuiItemFlags_Disabled, true);
        ImGui::TableHeadersRow();
        ImGui::PopItemFlag();
        ImGui::TableNextRow();
        ImGui::TableNextColumn();

        if (ImGui::BeginChild("Enabled Mods", ImVec2(0, -8))) {
            DrawMods(true);
        }
        // ImGui requires EndChild even when the list is clipped.
        ImGui::EndChild();
        ImGui::EndTable();
    }
    ImGui::EndDisabled();
}

void ModMenu_Refresh() {
    UpdateModFiles(false, false);
}

const std::vector<std::string>& ModMenu_GetEnabled() {
    return enabledModFiles;
}

const std::vector<std::string>& ModMenu_GetDisabled() {
    return disabledModFiles;
}

std::string ModMenu_DisplayName(const std::string& file) {
    return ModDisplayName(file);
}

std::string ModMenu_Source(const std::string& file) {
    const auto path = filePaths.find(file);
    return path != filePaths.end() && sharedGraphicsArchives.contains(path->second)
               ? "Shared graphics folder. " : "";
}

void ModMenu_SetEnabled(const std::string& file, bool enabled) {
    if (!SohUtils::Contains(file, GetModFiles(!enabled))) return;
    if (enabled) EnableMod(file);
    else DisableMod(file);
    SetEnabledModsCVarValue();
}

void ModMenu_MoveEnabled(const std::string& file, int delta) {
    auto it = std::find(enabledModFiles.begin(), enabledModFiles.end(), file);
    if (it == enabledModFiles.end()) return;
    const auto target = (it - enabledModFiles.begin()) + delta;
    if (target < 0 || target >= static_cast<ptrdiff_t>(enabledModFiles.size())) return;
    std::iter_swap(it, enabledModFiles.begin() + target);
    ClearSelectedMods();
    SetEnabledModsCVarValue();
}

void ModMenuWindow::InitElement() {
    UpdateModFiles(true);
}

void RegisterModMenuWidgets() {
    enableModsWidget = { .name = "Enable Mods", .type = WidgetType::WIDGET_CVAR_CHECKBOX };
    enableModsWidget.CVar(CVAR_SETTING("AltAssets"))
        .RaceDisable(false)
        .Options(UIWidgets::CheckboxOptions({ { .disabledTooltip = "Temporarily disabled while editing mods list." } })
                     .Color(THEME_COLOR)
                     .Tooltip("Toggle mods. For graphics mods, this means toggling between default and mod graphics.")
                     .DefaultValue(true))
        .PreFunc([&](WidgetInfo& info) {
            auto options = std::static_pointer_cast<UIWidgets::CheckboxOptions>(info.options);
            options->disabled = editing;
        });
    SohGui::mSohMenu->AddSearchWidget({ enableModsWidget, "Settings", "Mod Menu", "Top", "alternate assets" });

    tabHotkeyWidget = { .name = "Mods Tab Hotkey", .type = WidgetType::WIDGET_CVAR_CHECKBOX };
    tabHotkeyWidget.CVar(CVAR_SETTING("Mods.AlternateAssetsHotkey"))
        .RaceDisable(false)
        .Options(UIWidgets::CheckboxOptions()
                     .Color(THEME_COLOR)
                     .Tooltip("Allows pressing the Tab key to toggle mods")
                     .DefaultValue(true));
    SohGui::mSohMenu->AddSearchWidget(
        { tabHotkeyWidget, "Settings", "Mod Menu", "Top", "alternate assets tab hotkey" });
}

static RegisterMenuInitFunc menuInitFunc(RegisterModMenuWidgets);
