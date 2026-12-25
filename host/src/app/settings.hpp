#pragma once
#include "app/controller.hpp"

namespace robot {
HWND editor_window(HWND parent);
void sync_editor(HWND dialog);
void settings_dialog(HWND parent,HICON icon,desktop::Store& db,Controller& control,const std::wstring& status);
}
