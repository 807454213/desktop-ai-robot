#include "app/platform.hpp"
#include <algorithm>
#include <array>
#include <fstream>
#include <stdexcept>
#include <cstring>

namespace robot {
namespace {
struct Entry {int id; const wchar_t* path;};
constexpr Entry files[]={
#include "bundle.inc"
};

bool identical(const fs::path& path,const char* src,DWORD length) {
    if(!fs::is_regular_file(path) || fs::file_size(path)!=length)return false;
    std::ifstream input(path,std::ios::binary);
    std::array<char,65536> block;
    while(length) {
        DWORD n=std::min(length,DWORD(block.size()));
        if(!input.read(block.data(),n) || memcmp(src,block.data(),n))return false;
        length-=n;
        src+=n;
    }
    return true;
}

void install(const fs::path& root,const Entry& item) {
    auto module=GetModuleHandleW(nullptr);
    auto res=FindResourceW(module,MAKEINTRESOURCEW(item.id),RT_RCDATA);
    if(!res)throw std::runtime_error("missing runtime resource");
    auto bytes=static_cast<const char*>(LockResource(LoadResource(module,res)));
    DWORD size=SizeofResource(module,res);
    if(!bytes || !size)throw std::runtime_error("empty runtime resource");
    auto path=root/item.path;
    if(identical(path,bytes,size))return;
    fs::create_directories(path.parent_path());
    fs::path temp=path;
    temp+=L"."+std::to_wstring(GetCurrentProcessId())+L"."+std::to_wstring(GetTickCount64())+L".part";
    HANDLE f=CreateFileW(temp.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
    if(f==INVALID_HANDLE_VALUE)throw std::runtime_error("cannot stage runtime");
    DWORD written{};
    bool complete=WriteFile(f,bytes,size,&written,nullptr) && written==size;
    CloseHandle(f);
    if(!complete || !MoveFileExW(temp.c_str(),path.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(temp.c_str());
        throw std::runtime_error("cannot publish runtime");
    }
}
}

fs::path embedded_runtime() {
    static const fs::path root=data_dir()/L"runtime"/RUNTIME_TAG;
    return root;
}
void prepare_embedded_runtime() {
    auto root=embedded_runtime();
    for(const auto& file:files)install(root,file);
    // Keep both imports loaded until process exit. Only search the verified
    // runtime directory and Windows for their transitive dependencies.
    SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32);
    for(auto name:{L"onnxruntime.dll",L"turbojpeg.dll"}) {
        auto path=root/name;
        if(!LoadLibraryExW(path.c_str(),nullptr,LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR|LOAD_LIBRARY_SEARCH_SYSTEM32))
            throw std::runtime_error("cannot load embedded runtime");
    }
}
}
