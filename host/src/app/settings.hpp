#pragma once
#include "app/controller.hpp"

namespace robot {
void settings_dialog(HWND parent,HICON icon,desktop::Store& db,Controller& control,const std::wstring& status);
}
