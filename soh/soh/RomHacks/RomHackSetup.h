#pragma once
void RomHackSetup_Draw();

#ifdef __TVOS__
#include <string>
#include <vector>
struct RomHackChoice {
    std::string title;
    bool installed;
};
std::vector<RomHackChoice> RomHackSetup_Choices();
bool RomHackSetup_Busy();
std::string RomHackSetup_Status();
void RomHackSetup_Start(const std::string& title);
void RomHackSetup_Tick();
#endif
