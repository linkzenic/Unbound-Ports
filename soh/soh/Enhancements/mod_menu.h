#pragma once

#include <ship/window/gui/GuiWindow.h>

#ifdef __cplusplus
void ModMenu_Refresh();
const std::vector<std::string>& ModMenu_GetEnabled();
const std::vector<std::string>& ModMenu_GetDisabled();
void ModMenu_SetEnabled(const std::string& file, bool enabled);
void ModMenu_MoveEnabled(const std::string& file, int delta);
std::string ModMenu_DisplayName(const std::string& file);
std::string ModMenu_Source(const std::string& file);
#ifdef __ANDROID__
void ShowMissingLinkHdDownload();
void ShowOotReloadedDownload();
#endif
class ModMenuWindow : public Ship::GuiWindow {
  public:
    using GuiWindow::GuiWindow;

    void InitElement() override;
    void DrawElement() override;
    void UpdateElement() override{};
};
#endif
