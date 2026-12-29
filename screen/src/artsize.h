// The pictures' sizes and files on this screen's card: the small screens', or the 10" one's (screen10/, SCREEN10).
#pragma once
#ifdef SCREEN10
constexpr int ART_ICON_W = 72, ART_ICON_H = 96, ART_C64_W = 480, ART_C64_H = 380;
constexpr const char *ART_ICONS = ".ich", *ART_SHOT = ".sch", *ART_ICON_FILE = "icon-l.565", *ART_SHOT_FILE = "shot-l.jpg";
#else
constexpr int ART_ICON_W = 36, ART_ICON_H = 48, ART_C64_W = 240, ART_C64_H = 190;
constexpr const char *ART_ICONS = ".icp", *ART_SHOT = ".scr", *ART_ICON_FILE = "icon-s.565", *ART_SHOT_FILE = "shot-s.jpg";
#endif
