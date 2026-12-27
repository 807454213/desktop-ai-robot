// Integration fixture for OUR OWN child process, running on a noninteractive test desktop.
#include <windows.h>
#include "app/resource.h"
#include <string>
#include <vector>
#include <fstream>
#include <filesystem>
#include <iostream>
#include <stdexcept>
namespace fs=std::filesystem;
#define ASSERT_TRUE(q) if(!(q))throw std::runtime_error(std::to_string(__LINE__)+": "+#q+" err "+std::to_string(GetLastError()))
struct Probe {
    DWORD pid{};
    HWND host{}, box{}, voice{}, cloud{}, wifi{}, alert{};
    HANDLE hproc{};
    static BOOL CALLBACK windows(HWND w,LPARAM l) {
        auto self=(Probe*)l;
        DWORD pid{}; GetWindowThreadProcessId(w,&pid);
        if(pid!=self->pid)return true;
        wchar_t name[80]{};
        GetClassNameW(w,name,80);
        if(!wcscmp(name,L"RobotHost.M1.Window")) self->host=w;
        else if(!wcscmp(name,L"#32770") && GetDlgItem(w,IDC_TTS)) self->box=w;
        else if(!wcscmp(name,L"#32770") && GetDlgItem(w,IDC_VOICE_KEY)) self->voice=w;
        else if(!wcscmp(name,L"#32770") && GetDlgItem(w,IDC_PASSPHRASE)) self->wifi=w;
        else if(!wcscmp(name,L"#32770") && GetDlgItem(w,IDC_API)) self->cloud=w;
        else if(!wcscmp(name,L"#32770") && IsWindowVisible(w)) self->alert=w;
        return true;
    }
    void sync(bool dialog) {
        for(int i=0;i<150;++i) {
            host=box=nullptr;
            EnumDesktopWindows(GetThreadDesktop(GetCurrentThreadId()),windows,(LPARAM)this);
            if(host && (!!box==dialog) && (!box || IsWindowVisible(box))) { Sleep(80); return; }
            ASSERT_TRUE(WaitForSingleObject(hproc,30)==WAIT_TIMEOUT);
        }
        throw std::runtime_error("own test dialog not reached");
    }
    void command(int id) { ASSERT_TRUE(PostMessageW(host,WM_COMMAND,id,0)); }
    void open(bool on,bool enabled=true) {
        command(ID_SETTINGS);sync(true);
        HWND b=GetDlgItem(box,IDC_TTS);
        ASSERT_TRUE(b && !!IsWindowEnabled(b)==enabled);
        ASSERT_TRUE((SendMessageW(b,BM_GETCHECK,0,0)==BST_CHECKED)==on);
    }
    void toggle() {
        auto b=GetDlgItem(box,IDC_TTS);
        auto before=SendMessageW(b,BM_GETCHECK,0,0);
        SendMessageW(b,BM_CLICK,0,0);
        ASSERT_TRUE(SendMessageW(b,BM_GETCHECK,0,0)!=before);
    }
    void closebox(int id) { ASSERT_TRUE(PostMessageW(box,WM_COMMAND,id,0));sync(false); }
    void voice_sync(bool expected) {
        for(int i=0;i<140;++i) {
            voice=nullptr;
            EnumDesktopWindows(GetThreadDesktop(GetCurrentThreadId()),windows,(LPARAM)this);
            if(!!voice==expected && (!voice || IsWindowVisible(voice))) {Sleep(90);return;}
            ASSERT_TRUE(WaitForSingleObject(hproc,35)==WAIT_TIMEOUT);
        }
        if(voice && IsWindow(voice)) capture(voice,"cloud-unexpected.bmp");
        if(alert && IsWindow(alert)) capture(alert,"cloud-alert.bmp");
        throw std::runtime_error(expected?"speech dialog missing":"dialog did not close");
    }
    void speech(bool asr,bool tts,bool office=false) {
        ASSERT_TRUE(PostMessageW(box,WM_COMMAND,IDC_SPEECH,0));
        voice_sync(true);
        ASSERT_TRUE((SendDlgItemMessageW(voice,IDC_ASR_ON,BM_GETCHECK,0,0)==BST_CHECKED)==asr);
        ASSERT_TRUE((SendDlgItemMessageW(voice,IDC_VOICE_ON,BM_GETCHECK,0,0)==BST_CHECKED)==tts);
        ASSERT_TRUE(!!IsWindowEnabled(GetDlgItem(voice,IDC_VOICE_ON))!=office);
        ASSERT_TRUE(SendDlgItemMessageW(voice,IDC_VOICE_KEY,WM_GETTEXTLENGTH,0,0)==0);
        ASSERT_TRUE((GetWindowLongW(GetDlgItem(voice,IDC_VOICE_KEY),GWL_STYLE)&ES_PASSWORD)!=0);
    }
    void enter() {
        auto type=[&](int field,const std::wstring& text) {
            SendDlgItemMessageW(voice,field,EM_SETSEL,0,-1);
            for(auto c:text) SendDlgItemMessageW(voice,field,WM_CHAR,c,1);
            ASSERT_TRUE(SendDlgItemMessageW(voice,field,WM_GETTEXTLENGTH,0,0)==LRESULT(text.size()));
        };
        type(IDC_VOICE_KEY,L"TEST-ONLY-NEVER-A-KEY");
        type(IDC_WORKSPACE,L"llm-sim");
        type(IDC_VOICE_CAP,L"60");
        SendDlgItemMessageW(voice,IDC_ASR_ON,BM_CLICK,0,0);
        SendDlgItemMessageW(voice,IDC_VOICE_ON,BM_CLICK,0,0);
    }
    void close_voice(int command) {
        ASSERT_TRUE(PostMessageW(voice,WM_COMMAND,command,0));voice_sync(false);
    }
    void capture(HWND target,const char* name) {
        RECT r{}; GetWindowRect(target,&r);
        int w=r.right-r.left,h=r.bottom-r.top;
        ASSERT_TRUE(w>240 && h>180 && w<2000 && h<2000);
        HDC dc=GetDC(target),mem=CreateCompatibleDC(dc);
        BITMAPINFO info{};auto& b=info.bmiHeader;
        b.biSize=sizeof(b);b.biWidth=w;b.biHeight=h;b.biPlanes=1;b.biBitCount=32;
        void* bits{};
        auto bmp=CreateDIBSection(dc,&info,DIB_RGB_COLORS,&bits,nullptr,0);
        auto old=SelectObject(mem,bmp);
        ASSERT_TRUE(PrintWindow(target,mem,0));GdiFlush();
        BITMAPFILEHEADER f{}; f.bfType=0x4d42;f.bfOffBits=sizeof(f)+sizeof(b);f.bfSize=f.bfOffBits+w*h*4;
        std::ofstream stream(name,std::ios::binary);stream.write((char*)&f,sizeof(f));stream.write((char*)&b,sizeof(b));stream.write((char*)bits,w*h*4);stream.close();
        SelectObject(mem,old);DeleteObject(bmp);DeleteDC(mem);ReleaseDC(target,dc);
    }
    void scene(bool meeting) {
        HWND prev=box;
        ASSERT_TRUE(PostMessageW(prev,WM_COMMAND,IDC_SCENE,0));
        GUITHREADINFO info{sizeof(info)};
        for(int i=0;i<100;++i) {
            Sleep(20);
            ASSERT_TRUE(GetGUIThreadInfo(GetWindowThreadProcessId(prev,nullptr),&info));
            if(info.flags&GUI_INMENUMODE)break;
        }
        ASSERT_TRUE(info.flags&GUI_INMENUMODE);
        // GUI_INMENUMODE is set before Windows finishes creating the menu.
        // Only send the mnemonic while our popup is visible on the test desktop.
        int sent=0;
        for(int i=0;i<125 && IsWindow(prev);++i) {
            Sleep(25);
            if(!IsWindow(prev) || !GetGUIThreadInfo(GetWindowThreadProcessId(prev,nullptr),&info))break;
            auto menu=FindWindowW(L"#32768",nullptr);
            DWORD owner{};
            if(!(info.flags&GUI_POPUPMENUMODE) || !menu || !IsWindowVisible(menu) ||
               !GetWindowThreadProcessId(menu,&owner) || owner!=pid)continue;
            if(i%12==4 && sent<3) {
                ASSERT_TRUE(PostMessageW(prev,WM_CHAR,meeting?'m':'h',1));
                ++sent;
            }
        }
        ASSERT_TRUE(sent>0);
        if(IsWindow(prev)) {
            GetGUIThreadInfo(GetWindowThreadProcessId(prev,nullptr),&info);
            std::cerr<<"scene menu did not switch, flags="<<info.flags<<" meeting="<<meeting<<"\n";
            PostMessageW(prev,WM_CANCELMODE,0,0);
            EnumDesktopWindows(GetThreadDesktop(GetCurrentThreadId()),windows,(LPARAM)this);
            if(alert)capture(alert,"switch-alert.bmp");
        }
        ASSERT_TRUE(!IsWindow(prev));sync(true);
        ASSERT_TRUE(!!IsWindowEnabled(GetDlgItem(box,IDC_ENROLL))!=meeting);
        if(meeting)capture(box,"meeting.bmp");
    }
    void console_pages() {
        auto show=[&](int id){return IsWindowVisible(GetDlgItem(box,id))!=FALSE;};
        auto click=[&](int id){
            ASSERT_TRUE(show(id));SendDlgItemMessageW(box,id,BM_CLICK,0,0);
        };
        ASSERT_TRUE(show(IDC_TTS) && !show(IDC_COM) && !show(IDC_WEATHER));
        ASSERT_TRUE(show(ID_SPEAKER) && !IsWindowEnabled(GetDlgItem(box,ID_SPEAKER)) && show(ID_EXIT));
        capture(box,"overview.bmp");
        scene(true);scene(false);
        click(IDC_CONNECT);
        ASSERT_TRUE(show(IDC_COM) && show(IDC_PAIR) && show(IDC_PORT_LIST) && !show(IDC_TTS));
        capture(box,"connection.bmp");
        ASSERT_TRUE(show(IDC_WIFI));
        ASSERT_TRUE(PostMessageW(box,WM_COMMAND,IDC_WIFI,0));
        for(int i=0;i<100 && !IsWindowVisible(wifi);++i) {
            Sleep(40);EnumDesktopWindows(GetThreadDesktop(GetCurrentThreadId()),windows,(LPARAM)this);
        }
        ASSERT_TRUE(wifi && IsWindowVisible(wifi));
        ASSERT_TRUE((GetWindowLongW(GetDlgItem(wifi,IDC_PASSPHRASE),GWL_STYLE)&ES_PASSWORD)!=0);
        ASSERT_TRUE(SendDlgItemMessageW(wifi,IDC_SLOT,CB_GETCOUNT,0,0)==2);
        ASSERT_TRUE(SendDlgItemMessageW(wifi,IDC_PASSPHRASE,WM_GETTEXTLENGTH,0,0)==0);
        capture(wifi,"wifi.bmp");
        ASSERT_TRUE(PostMessageW(wifi,WM_COMMAND,IDCANCEL,0));
        for(int i=0;i<100 && IsWindow(wifi);++i)Sleep(30);
        ASSERT_TRUE(!IsWindow(wifi));
        ASSERT_TRUE(PostMessageW(box,WM_COMMAND,IDC_PORT_LIST,0));
        auto in_menu=[&](){
            GUITHREADINFO info{sizeof(info)};
            return GetGUIThreadInfo(GetWindowThreadProcessId(box,nullptr),&info) && (info.flags&GUI_INMENUMODE);
        };
        for(int i=0;i<100 && !in_menu();++i)Sleep(20);
        ASSERT_TRUE(in_menu());
        ASSERT_TRUE(PostMessageW(box,WM_CANCELMODE,0,0));
        for(int i=0;i<100 && in_menu();++i)Sleep(20);
        ASSERT_TRUE(!in_menu());
        ASSERT_TRUE(SendDlgItemMessageW(box,IDC_COM,WM_GETTEXTLENGTH,0,0)==0);
        SendDlgItemMessageW(box,IDC_COM,WM_CHAR,L'3',1);
        click(IDC_LOCAL);
        ASSERT_TRUE(show(IDC_ICS) && show(IDC_WEATHER) && !show(IDC_PORT));
        capture(box,"preferences.bmp");
        click(IDC_DEVICE);
        ASSERT_TRUE(SendDlgItemMessageW(box,IDC_COM,WM_GETTEXTLENGTH,0,0)==1);
        click(IDC_OVERVIEW);
        ASSERT_TRUE(SetWindowPos(box,nullptr,0,0,772,651,SWP_NOMOVE|SWP_NOZORDER|SWP_NOACTIVATE));
        Sleep(120);
        capture(box,"compact.bmp");
        click(IDC_DEVICE);capture(box,"compact-device.bmp");
        click(IDC_LOCAL);capture(box,"compact-local.bmp");
        click(IDC_OVERVIEW);
        ASSERT_TRUE(PostMessageW(box,WM_COMMAND,IDC_CLOUD,0));
        for(int i=0;i<100 && (!cloud || !IsWindowVisible(cloud));++i) {
            Sleep(40);EnumDesktopWindows(GetThreadDesktop(GetCurrentThreadId()),windows,(LPARAM)this);
        }
        ASSERT_TRUE(cloud && IsWindowVisible(cloud));
        ASSERT_TRUE((GetWindowLongW(GetDlgItem(cloud,IDC_API),GWL_STYLE)&ES_PASSWORD)!=0);
        ASSERT_TRUE(SendDlgItemMessageW(cloud,IDC_CLOUD_ON,BM_GETCHECK,0,0)==BST_UNCHECKED);
        capture(cloud,"questions.bmp");
        SendDlgItemMessageW(cloud,IDC_CLOUD_ON,BM_CLICK,0,0);
        ASSERT_TRUE(PostMessageW(cloud,WM_COMMAND,IDCANCEL,0));
        for(int i=0;i<100 && IsWindow(cloud);++i)Sleep(30);
        ASSERT_TRUE(!IsWindow(cloud));
    }
    void web(const fs::path& test,const wchar_t* app,STARTUPINFOW& si) {
        open(false);
        ASSERT_TRUE(IsWindowVisible(GetDlgItem(box,ID_WEB)));
        ASSERT_TRUE(SendMessageW(box,WM_GETICON,ICON_SMALL,0)!=0);
        ASSERT_TRUE(SendMessageW(box,WM_GETICON,ICON_BIG,0)!=0);
        capture(box,"native.bmp");
        SendDlgItemMessageW(box,ID_WEB,BM_CLICK,0,0);
        auto file=test/L"fixture.url";
        for(int i=0;i<125 && !fs::exists(file);++i)Sleep(30);
        Sleep(60);
        std::string url;std::ifstream(file)>>url;fs::remove(file);
        ASSERT_TRUE(url.starts_with("http://127.0.0.1:"));
        std::cout<<url<<std::endl;
        for(std::string op;std::getline(std::cin,op);) {
            if(op=="exit")break;
            if(op=="notify"||op=="codex"||op=="progress"){
                PROCESS_INFORMATION child{};
                std::wstring line=std::wstring(L"\"")+app+L"\""+
                    (op=="progress"?L" --task build 42":op=="notify"?L" --event waiting":LR"( --codex "{\"type\":\"agent-turn-complete\",\"last-assistant-message\":\"QA_PRIVATE\"}")");
                ASSERT_TRUE(CreateProcessW(app,line.data(),nullptr,nullptr,false,0,nullptr,test.c_str(),&si,&child));
                ASSERT_TRUE(WaitForSingleObject(child.hProcess,4000)==WAIT_OBJECT_0);
                DWORD code{};ASSERT_TRUE(GetExitCodeProcess(child.hProcess,&code)&&code==0);
                CloseHandle(child.hThread);CloseHandle(child.hProcess);
            }
            if(op=="office")ASSERT_TRUE(!IsWindowEnabled(GetDlgItem(box,IDC_TTS)));
            if(op=="enabled")ASSERT_TRUE(SendDlgItemMessageW(box,IDC_TTS,BM_GETCHECK,0,0)==BST_CHECKED);
            if(op=="dirty")toggle();
            if(op=="reopen"){closebox(IDCANCEL);open(true);}
            if(op=="device")ASSERT_TRUE(IsWindowVisible(GetDlgItem(box,IDC_COM)));
            if(op=="hide")closebox(IDCANCEL);
            if(op=="back"){sync(true);ASSERT_TRUE(IsWindowVisible(GetDlgItem(box,IDC_WEATHER)));}
            if(op=="revoke"){closebox(IDCANCEL);command(ID_WEB_CLOSE);Sleep(1000);}
            std::cout<<"OK"<<std::endl;
        }
        if(IsWindow(box))closebox(IDCANCEL);
        command(ID_EXIT);ASSERT_TRUE(WaitForSingleObject(hproc,7000)==WAIT_OBJECT_0);
    }
    void run(wchar_t* app,bool standalone,bool browser) {
        auto name=L"SpeakerQA-"+std::to_wstring(GetCurrentProcessId())+L"-"+std::to_wstring(GetTickCount64());
        auto test=fs::current_path()/name;
        ASSERT_TRUE(fs::create_directory(test));
        ASSERT_TRUE(SetEnvironmentVariableW(L"LOCALAPPDATA",test.c_str()));
        auto desktop=CreateDesktopW(name.c_str(),nullptr,nullptr,0,GENERIC_ALL,nullptr);
        ASSERT_TRUE(desktop && SetThreadDesktop(desktop));
        STARTUPINFOW si{};si.cb=sizeof(si);si.lpDesktop=name.data();
        si.dwFlags=STARTF_USESHOWWINDOW;si.wShowWindow=standalone?SW_SHOWNORMAL:SW_HIDE;
        PROCESS_INFORMATION pi{};
        std::wstring line=std::wstring(L"\"")+app+L"\"";
        ASSERT_TRUE(CreateProcessW(app,line.data(),nullptr,nullptr,false,0,nullptr,test.c_str(),&si,&pi));
        pid=pi.dwProcessId;hproc=pi.hProcess;CloseHandle(pi.hThread);
        if(browser){sync(false);web(test,app,si);return;}
        if(standalone) {
            sync(true);closebox(IDCANCEL);
            PROCESS_INFORMATION duplicate{};
            ASSERT_TRUE(CreateProcessW(app,line.data(),nullptr,nullptr,false,0,nullptr,test.c_str(),&si,&duplicate));
            ASSERT_TRUE(WaitForSingleObject(duplicate.hProcess,5000)==WAIT_OBJECT_0);
            DWORD code{};ASSERT_TRUE(GetExitCodeProcess(duplicate.hProcess,&code)&&code==10);
            CloseHandle(duplicate.hThread);CloseHandle(duplicate.hProcess);
            sync(true);closebox(IDCANCEL);
            std::cout<<"PASS standalone: double click shows console, second launch reopens same process\n";
        }
        sync(false);command(ID_HOME);
        open(false);console_pages();toggle();closebox(IDCANCEL);
        open(false);ASSERT_TRUE(SendDlgItemMessageW(box,IDC_COM,WM_GETTEXTLENGTH,0,0)==0);toggle();closebox(IDOK);
        open(true);
        speech(false,false);
        capture(voice,"cloud-disabled.bmp");
        enter();close_voice(IDCANCEL);
        speech(false,false);enter();close_voice(IDOK);closebox(IDCANCEL);
        open(true);speech(false,false);enter();close_voice(IDOK);closebox(IDOK);
        open(true);
        ASSERT_TRUE(IsWindowEnabled(GetDlgItem(box,ID_SPEAKER)));
        capture(box,"cloud-settings.bmp");
        speech(true,true);
        ASSERT_TRUE(IsWindowEnabled(GetDlgItem(voice,IDC_VOICE_DROP)));
        capture(voice,"cloud-enabled.bmp");
        close_voice(IDCANCEL);closebox(IDCANCEL);
        command(ID_OFFICE);open(false,false);speech(false,false,true);
        ASSERT_TRUE(!IsWindowEnabled(GetDlgItem(voice,IDC_VOICE_DROP)));
        capture(voice,"cloud-office.bmp");
        close_voice(IDCANCEL);closebox(IDCANCEL);
        command(ID_HOME);open(true);speech(true,true);
        SendDlgItemMessageW(voice,IDC_VOICE_DROP,BM_CLICK,0,0);
        close_voice(IDOK);toggle();closebox(IDOK);
        open(false);speech(false,false);
        ASSERT_TRUE(!IsWindowEnabled(GetDlgItem(voice,IDC_VOICE_DROP)));
        close_voice(IDCANCEL);closebox(IDCANCEL);
        open(false);ASSERT_TRUE(PostMessageW(box,WM_COMMAND,ID_EXIT,0));ASSERT_TRUE(WaitForSingleObject(hproc,8000)==WAIT_OBJECT_0);
        DWORD exitcode{};ASSERT_TRUE(GetExitCodeProcess(hproc,&exitcode)&&!exitcode);
        ASSERT_TRUE(fs::exists(test/L"RobotHost"/L"memory.db"));
        std::cout<<"PASS console: navigation, resize, serial menu, meeting and home, question cancel, default off, both cancels, opt-in, saved key not read back, isolated office, delete/revoke, exit\n";
    }
    ~Probe() {
        for(int i=0;hproc && i<6 && WaitForSingleObject(hproc,50)==WAIT_TIMEOUT;++i) {
            host=box=voice=alert=nullptr;
            EnumDesktopWindows(GetThreadDesktop(GetCurrentThreadId()),windows,(LPARAM)this);
            HWND h=alert?alert:IsWindow(cloud)?cloud:voice?voice:box?box:host;
            if(h) PostMessageW(h,WM_CLOSE,0,0);
            Sleep(110);
        }
        if(hproc)CloseHandle(hproc);
    }
};
int wmain(int argc,wchar_t** argv) try {
    bool webTest=argc==3 && std::wstring_view(argv[2])==L"--web";
    ASSERT_TRUE(webTest || argc==2 || (argc==3 && std::wstring_view(argv[2])==L"--single"));
    Probe q;q.run(argv[1],argc==3 && !webTest,webTest);return 0;
}catch(const std::exception& e) { std::cerr<<e.what()<<std::endl;return 1;}
