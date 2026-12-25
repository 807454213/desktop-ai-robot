#pragma once
#include "desktop/store.hpp"

namespace robot::console {
// Dialog and its child buttons share one presentation object until WM_NCDESTROY.
void attach(HWND dialog,int kind,const desktop::Settings& settings,const std::wstring& status);
void reveal(HWND dialog,int field);
void changed(HWND dialog);
bool dirty(HWND dialog);
void synced(HWND dialog);
}
