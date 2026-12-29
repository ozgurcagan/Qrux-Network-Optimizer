#ifndef GUI_H
#define GUI_H

#include <windows.h>

#include <string>

std::wstring Wide(const std::string& utf8);
int RunWindow(HINSTANCE instance, int show);

#endif
