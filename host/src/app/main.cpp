#include "app/settings.hpp"
#include "app/console.hpp"
#include "app/web.hpp"
#include "app/desk.hpp"
#include "audio/audio.hpp"
#ifdef ROBOT_WEB_FIXTURE
#include <fstream>
#endif
#include "app/resource.h"
#include "desktop/speech.hpp"
#include <shellapi.h>
#include <wtsapi32.h>
#include <commctrl.h>
#include <cstdio>

namespace robot {
namespace {
constexpr wchar_t app_class[]=L"RobotHost.M1.Window";
constexpr UINT wm_focus_editor=WM_APP+73;
#ifdef ROBOT_WEB_FIXTURE
constexpr wchar_t mutex_name[]=L"Local\\RobotHost.WebUI.Tests";
#else
constexpr wchar_t mutex_name[]=L"Local\\RobotHost.M1.8D95C840-4CF8-43F1-90EA-3DF87B6CBF2C";
#endif
constexpr UINT wm_tray=WM_APP+10;
constexpr UINT_PTR tray_retry=17;

bool locked_desktop() {
    LPWSTR data=nullptr; DWORD size=0;
    if(!WTSQuerySessionInformationW(WTS_CURRENT_SERVER_HANDLE,WTS_CURRENT_SESSION,WTSSessionInfoEx,&data,&size)) {
        HDESK desk=OpenInputDesktop(0,FALSE,DESKTOP_READOBJECTS);
        if(!desk) return true;
        CloseDesktop(desk); return false;
    }
    auto info=reinterpret_cast<WTSINFOEXW*>(data);
    bool locked=size<sizeof(*info) || info->Level!=1 ||
        info->Data.WTSInfoExLevel1.SessionFlags!=WTS_SESSIONSTATE_UNLOCK;
    WTSFreeMemory(data); return locked;
}
const wchar_t* mode_name(Mode m) {
    switch(m) {
    case Mode::Office:return L"办公静音";
    case Mode::Meeting:return L"会议模式";
    default:return L"家庭模式";
    }
}
class Tray {
    HWND hwnd_{};
    HICON icon_{};
    desktop::Store store_{data_dir()};
    vision::Runtime runtime_;
    std::unique_ptr<Controller> controller_;
    std::wstring status_=L"设备未连接";
    web::Server web_;
    UINT shell_=RegisterWindowMessageW(L"SHELLHOOK");
    UINT taskbar_=RegisterWindowMessageW(L"TaskbarCreated");
    bool installed_{},dialog_{},registered_{},hotkey_{};
    NOTIFYICONDATAW details() const {
        NOTIFYICONDATAW n{};
        n.cbSize=sizeof(n);n.hWnd=hwnd_;n.uID=1;n.hIcon=icon_;n.uCallbackMessage=wm_tray;
        n.uFlags=NIF_MESSAGE|NIF_ICON|NIF_TIP|NIF_SHOWTIP;
        auto text=std::wstring(L"RobotHost · ")+mode_name(store_.settings().mode)+L"\n"+status_;
        wcsncpy_s(n.szTip,text.c_str(),_TRUNCATE);
        return n;
    }
    void add() {
        auto n=details();
        installed_=Shell_NotifyIconW(NIM_ADD,&n)!=FALSE;
        if(installed_) {
            n.uVersion=NOTIFYICON_VERSION_4;Shell_NotifyIconW(NIM_SETVERSION,&n);KillTimer(hwnd_,tray_retry);
        } else SetTimer(hwnd_,tray_retry,2000,nullptr);
    }
    void refresh(const wchar_t* toast=nullptr) {
        auto n=details();
        if(toast) {
            n.uFlags|=NIF_INFO;n.dwInfoFlags=NIIF_INFO|NIIF_NOSOUND|NIIF_RESPECT_QUIET_TIME;
            wcscpy_s(n.szInfoTitle,L"RobotHost");wcsncpy_s(n.szInfo,toast,_TRUNCATE);
        }
        if(installed_ && !Shell_NotifyIconW(NIM_MODIFY,&n)) add();
    }
    void menu() {
        if(dialog_) return;
        HMENU m=CreatePopupMenu();
        if(!m) return;
        auto mode=store_.settings().mode;
        AppendMenuW(m,MF_STRING|MF_DISABLED|MF_GRAYED,0,status_.c_str());
        if(auto summary=desk::hub().tray_summary();!summary.empty())
            AppendMenuW(m,MF_STRING|MF_DISABLED|MF_GRAYED,0,summary.c_str());
        AppendMenuW(m,MF_SEPARATOR,0,nullptr);
        AppendMenuW(m,MF_STRING,ID_HOME,L"家庭模式(&H)");
        AppendMenuW(m,MF_STRING,ID_OFFICE,L"办公静音(&O)");
        AppendMenuW(m,MF_STRING,ID_MEETING,L"会议模式(&M)");
        CheckMenuRadioItem(m,ID_HOME,ID_MEETING,ID_HOME+UINT(mode),MF_BYCOMMAND);
        AppendMenuW(m,MF_SEPARATOR,0,nullptr);
        AppendMenuW(m,MF_STRING | (mode==Mode::Home && store_.settings().tts ? 0 : MF_GRAYED),
                    ID_SPEAKER,L"机身试播(&P)");
        AppendMenuW(m,MF_STRING,ID_WEB,L"网页控制台(&W)…");
        if(web_.running())AppendMenuW(m,MF_STRING,ID_WEB_CLOSE,L"关闭网页服务");
        AppendMenuW(m,MF_STRING|(desk::hub().can_upgrade()?0:MF_GRAYED),ID_UPGRADE,L"USB 固件升级…");
        AppendMenuW(m,MF_STRING|(hotkey_?MF_CHECKED:0),ID_HOTKEY,L"本次启用 Ctrl + Alt + R 打开控制台");
        AppendMenuW(m,MF_STRING,ID_SETTINGS,L"原生控制台(&S)…");
        AppendMenuW(m,MF_STRING,ID_EXIT,L"退出(&X)");
        POINT pt{};GetCursorPos(&pt);
        SetForegroundWindow(hwnd_);
        auto cmd=TrackPopupMenuEx(m,TPM_RETURNCMD|TPM_NONOTIFY|TPM_RIGHTBUTTON,pt.x,pt.y,hwnd_,nullptr);
        DestroyMenu(m); PostMessageW(hwnd_,WM_NULL,0,0);
        if(cmd) PostMessageW(hwnd_,WM_COMMAND,cmd,0);
    }
    void open_web() {
        try {
            auto url=web_.start(hwnd_);
#ifdef ROBOT_WEB_FIXTURE
            std::ofstream("fixture.url")<<narrow(url);
#else
            if(INT_PTR(ShellExecuteW(hwnd_,L"open",url.c_str(),nullptr,nullptr,SW_SHOWNORMAL))<=32)
                throw std::runtime_error("browser");
#endif
        } catch(...) {
            MessageBoxW(editor_window(hwnd_),L"无法打开网页控制台，请检查默认浏览器和本机回环网络。",L"RobotHost",MB_ICONWARNING);
        }
    }
    LRESULT on_web(web::Call call) {
        using enum web::Call;
        if(!controller_ || !web_.running() || call>=Count)return 503;
        HWND edit=editor_window(hwnd_);
        bool editing=dialog_ && (!edit || console::dirty(edit));
        if(call>=Native) {
            int target=call==Connect?IDC_DEVICE:call==Speech?IDC_SPEECH:call==Local?IDC_LOCAL:IDC_OVERVIEW;
            if(!dialog_)PostMessageW(hwnd_,WM_COMMAND,ID_SETTINGS,0);
            PostMessageW(hwnd_,wm_focus_editor,target,0);
        } else if(call!=State) {
            if(editing)return 409;
            auto prefs=store_.settings();
            if(call==Test) {
                if(!prefs.tts || prefs.mode!=Mode::Home || !status_.starts_with(L"已连接"))return 412;
                controller_->post(Action::TestSpeaker);
            } else {
                if(call==Enable || call==Mute) {
                    if(prefs.mode!=Mode::Home)return 412;
                    prefs.tts=call==Enable;store_.save(prefs);
                } else store_.set_mode(call==Home?Mode::Home:call==Office?Mode::Office:Mode::Meeting);
                controller_->post(Action::Reload);
                if(edit)sync_editor(edit);
                refresh();
            }
        }
        auto p=store_.settings();
        web::State state;
        state.mode=p.mode;state.office=p.office_profile;state.tts=p.tts;
        state.asr=p.speech.recognize;state.synthesis=p.speech.synthesize;
        state.questions=p.cloud.enabled;state.calendar=!p.calendar.empty();state.weather=!p.weather_url.empty();
        state.owner=store_.has(p.scope(),"owner");state.paired=store_.has(0,"peer");state.editing=editing;
        state.localAsr=audio::local_recognizer();state.link=narrow(status_);
        state.used=store_.speech_used(p.scope());state.limit=p.speech.monthly_requests;
        web_.publish(std::move(state));
        return 200;
    }
    void command(UINT id) {
        if(id==ID_UPGRADE&&!dialog_){desk::hub().choose(hwnd_);return;}
        if(id==ID_WEB){open_web();return;}
        if(id==ID_HOTKEY){
            if(hotkey_){UnregisterHotKey(hwnd_,ID_HOTKEY);hotkey_=false;}
            else if(RegisterHotKey(hwnd_,ID_HOTKEY,MOD_CONTROL|MOD_ALT|MOD_NOREPEAT,'R'))hotkey_=true;
            else MessageBoxW(hwnd_,L"快捷键不可用，可能已被其他程序占用。",L"RobotHost",MB_ICONINFORMATION);
            return;
        }
        if(id==ID_WEB_CLOSE){web_.close();return;}
        if(dialog_) {
            if(id==ID_SETTINGS)SetForegroundWindow(GetLastActivePopup(hwnd_));
            if(id==ID_SPEAKER && store_.settings().mode==Mode::Home && store_.settings().tts)
                controller_->post(Action::TestSpeaker);
            return;
        }
        if(id>=ID_HOME && id<=ID_MEETING) {
            store_.set_mode(Mode(id-ID_HOME));controller_->post(Action::Reload);refresh();
        } else if(id==ID_SPEAKER) {
            controller_->post(Action::TestSpeaker);
        } else if(id==ID_SETTINGS) {
            dialog_=true;
            try {settings_dialog(hwnd_,store_,*controller_,status_);}
            catch(...) {dialog_=false;throw;}
            dialog_=false;refresh();
        } else if(id==ID_EXIT) PostMessageW(hwnd_,WM_CLOSE,0,0);
    }
    void notice(Notice what,unsigned value) {
        const wchar_t* toast=nullptr;
        switch(what) {
        case Notice::Discovered:
            if(auto w=editor_window(hwnd_);w&&!console::dirty(w))sync_editor(w);
            toast=L"已从配对 USB 设备读取 Wi-Fi 地址";break;
        case Notice::Offline:status_=L"设备未连接";break;
        case Notice::Wifi:status_=L"已连接 · Wi-Fi";break;
        case Notice::Usb:status_=L"已连接 · USB";break;
        case Notice::Privacy:status_=L"隐私保护已开启";break;
        case Notice::WifiSaved:case Notice::WifiFailed: {
            const auto msg=what==Notice::WifiSaved?
                L"设备已保存网络。请重启机器人，单击机身按键查看状态页的 IPv4 地址，再填入控制台。":
                L"未收到写入确认。请检查是否已配对、通过 USB 连接并使用支持配网的固件。";
            if(auto edit=editor_window(hwnd_)) MessageBoxW(edit,msg,L"USB 配网",MB_OK|MB_ICONINFORMATION);
            else toast=msg;
            break;
        }
        case Notice::Muted:
            if(auto edit=editor_window(hwnd_); edit && IsWindowEnabled(edit))sync_editor(edit);
            toast=L"已切换至办公静音";break;
        case Notice::Failure:status_=L"后台服务异常";toast=L"请检查本机密钥和配置，退出后重试。";break;
        case Notice::PairCode: {
            wchar_t message[256]{};
            swprintf_s(message,L"请核对机器人显示的短码  %06u\n\n一致时按设备确认键，再选择“是”。如不一致，请选择“否”。",value);
            int result=MessageBoxW(hwnd_,message,L"USB 配对",MB_YESNO|MB_ICONQUESTION|MB_DEFBUTTON2|MB_SETFOREGROUND);
            if(controller_) controller_->post(result==IDYES?Action::Approve:Action::CancelPair,value);
            return;
        }
        case Notice::Paired:toast=L"已保存配对指纹，正在重新连接。";break;
        case Notice::PairFailed:toast=L"配对未完成。请检查串口、RUN 档和确认键。首板 BL 为 0 时无法确认短码。";break;
        case Notice::Enrolled:toast=L"已加密保存主人特征。";break;
        case Notice::EnrollFailed:toast=L"登记未完成。请在家庭模式下连接设备，保持单人正对镜头。";break;
        case Notice::Degraded:toast=L"系统正在省电或资源占用偏高，已降低后台负载。";break;
        case Notice::SpeakerUnavailable:toast=L"无法试播。请确认机身已连接、有电、未静音，并启用家庭模式机身播报。";break;
        case Notice::CloudSpeech:
            switch(desktop::VoiceStatus(value)) {
            case desktop::VoiceStatus::Limit:toast=L"已达到当前场景的本月云语音次数上限。请在设置中查看。";break;
            case desktop::VoiceStatus::Key:toast=L"云语音鉴权失败，请检查百炼北京地域密钥、业务空间及模型权限。";break;
            case desktop::VoiceStatus::Throttled:toast=L"云语音请求受限。本次已停止，稍后可手动重试。";break;
            case desktop::VoiceStatus::BadResponse:toast=L"云语音返回内容不完整或格式不符，已丢弃。";break;
            case desktop::VoiceStatus::Disabled:toast=L"请在设置中启用云端语音识别，或使用带离线模型的完整包。";break;
            default:toast=L"云语音暂不可用。请检查网络和服务配置，本次不会自动重发。";break;
            }
            break;
        case Notice::ModelError:toast=L"推理失败，请检查帧格式和 models 目录。";break;
        }
        refresh(toast);
    }
    void shutdown() {
        if(hotkey_)UnregisterHotKey(hwnd_,ID_HOTKEY);
        KillTimer(hwnd_,desk::timer);DeregisterShellHookWindow(hwnd_);
        KillTimer(hwnd_,tray_retry);
        if(registered_) {WTSUnRegisterSessionNotification(hwnd_);registered_=false;}
        if(installed_) {
            NOTIFYICONDATAW n{};n.cbSize=sizeof(n);n.hWnd=hwnd_;n.uID=1;
            Shell_NotifyIconW(NIM_DELETE,&n);installed_=false;
        }
        web_.close();controller_.reset(); store_.log("host.exit");
    }
    LRESULT message(UINT msg,WPARAM wp,LPARAM lp) {
        if(msg==shell_&&shell_&&wp==HSHELL_FLASH){desk::hub().shell(HWND(lp));return 0;}
        if(msg==taskbar_ && taskbar_) {add();return 0;}
        switch(msg) {
        case WM_COPYDATA:{
            auto data=reinterpret_cast<const COPYDATASTRUCT*>(lp);
            if(!data||data->dwData!=0x5232544b||data->cbData>40||!data->lpData)return FALSE;
            return desk::hub().task({static_cast<const char*>(data->lpData),data->cbData})?TRUE:FALSE;
        }
        case WM_HOTKEY:if(wp==ID_HOTKEY)command(ID_SETTINGS);return 0;
        case WM_TIMER:
            if(wp==tray_retry) add();
            if(wp==desk::timer)desk::hub().schedule();
            return 0;
        case desk::signal:if(wp<=desk::Message)desk::hub().event(unsigned(wp));return 0;
        case desk::folder:desk::hub().choose_folder(hwnd_,unsigned(wp));return 0;
        case desk::refresh:
            if(desk::hub().wants_shell())RegisterShellHookWindow(hwnd_);
            else DeregisterShellHookWindow(hwnd_);
            if(desk::hub().timer_needed())SetTimer(hwnd_,desk::timer,5000,nullptr);
            else KillTimer(hwnd_,desk::timer);
            return 0;
        case desk::announce: {
            auto s=desk::hub().toast();if(!s.empty())refresh(s.c_str());return 0;
        }
        case desk::restrict_mode:
            if(controller_ && wp>=1 && wp<=2 && unsigned(store_.settings().mode)<wp){
                store_.set_mode(Mode(wp));controller_->post(Action::Reload);
                if(auto w=editor_window(hwnd_);w && !console::dirty(w))sync_editor(w);
                refresh(wp==2?L"已按演示规则切换至会议模式":L"已自动切换至办公静音");
            }
            return 0;
        case wm_tray:
            if(LOWORD(lp)==WM_CONTEXTMENU || LOWORD(lp)==WM_RBUTTONUP || LOWORD(lp)==NIN_KEYSELECT) menu();
            else if(LOWORD(lp)==NIN_SELECT || LOWORD(lp)==WM_LBUTTONDBLCLK) command(ID_SETTINGS);
            return 0;
        case web::request:return on_web(web::Call(wp));
        case wm_focus_editor: {
            if(auto edit=editor_window(hwnd_)) {
                SetForegroundWindow(GetLastActivePopup(hwnd_));
                if(IsWindowEnabled(edit) && !console::dirty(edit) &&
                   (wp==IDC_LOCAL || wp==IDC_DEVICE || wp==IDC_SPEECH || wp==IDC_OVERVIEW))
                    PostMessageW(edit,WM_COMMAND,wp,0);
            }
            return 0;
        }
        case WM_COMMAND:command(LOWORD(wp));return 0;
        case wm_notice:notice(Notice(wp),unsigned(lp));return 0;
        case WM_WTSSESSION_CHANGE:
            if(controller_) {
                if(wp==WTS_SESSION_LOCK || wp==WTS_CONSOLE_DISCONNECT || wp==WTS_REMOTE_DISCONNECT)
                    {web_.close();controller_->post(Action::Lock);}
                if(wp==WTS_SESSION_UNLOCK || ((wp==WTS_CONSOLE_CONNECT || wp==WTS_REMOTE_CONNECT) && !locked_desktop()))
                    controller_->post(Action::Unlock);
            }
            return 0;
        case WM_POWERBROADCAST:
            if(controller_) {
                if(wp==PBT_APMSUSPEND){web_.close();controller_->post(Action::Suspend);}
                else if(wp==PBT_APMRESUMEAUTOMATIC || wp==PBT_APMRESUMESUSPEND)
                    controller_->post(Action::Wake);
            }
            return TRUE;
        case WM_QUERYENDSESSION:return TRUE;
        case WM_ENDSESSION:if(wp) shutdown();return 0;
        case WM_CLOSE:
            if(dialog_) {
                auto popup=GetLastActivePopup(hwnd_);
                if(popup && popup!=hwnd_) PostMessageW(popup,WM_COMMAND,IDCANCEL,0);
                return 0;
            }
            DestroyWindow(hwnd_);return 0;
        case WM_DESTROY:shutdown();PostQuitMessage(0);return 0;
        }
        return DefWindowProcW(hwnd_,msg,wp,lp);
    }
    static LRESULT CALLBACK proc(HWND hwnd,UINT msg,WPARAM wp,LPARAM lp) {
        auto self=reinterpret_cast<Tray*>(GetWindowLongPtrW(hwnd,GWLP_USERDATA));
        if(!self) return DefWindowProcW(hwnd,msg,wp,lp);
        try {return self->message(msg,wp,lp);}
        catch(...) {self->store_.log("ui.error");return 0;}
    }
public:
    ~Tray() {
        if(hwnd_ && IsWindow(hwnd_)) DestroyWindow(hwnd_);
        if(icon_) DestroyIcon(icon_);
    }
    int run(HINSTANCE instance,bool open) {
        auto paths=runtime_paths();
        if(paths.size()!=1 || !fs::equivalent(paths.front(),executable_dir()/"onnxruntime.dll"))
            throw std::runtime_error("unexpected ONNX Runtime path");
        if(FAILED(LoadIconMetric(instance,MAKEINTRESOURCEW(IDI_ROBOTHOST),LIM_SMALL,&icon_)))
            throw std::runtime_error("tray icon unavailable");
        WNDCLASSW wc{};wc.hInstance=instance;wc.lpszClassName=app_class;wc.lpfnWndProc=proc;wc.hIcon=LoadIconW(instance,MAKEINTRESOURCEW(IDI_ROBOTHOST));
        if(!wc.hIcon || !RegisterClassW(&wc)) throw std::runtime_error("cannot register tray");
        // A hidden top-level window receives power broadcasts; HWND_MESSAGE does not.
        hwnd_=CreateWindowExW(WS_EX_TOOLWINDOW,app_class,L"RobotHost",WS_OVERLAPPED,0,0,0,0,
                              nullptr,nullptr,instance,nullptr);
        if(!hwnd_) throw std::runtime_error("tray window unavailable");
        SetWindowLongPtrW(hwnd_,GWLP_USERDATA,LONG_PTR(this));
        registered_=WTSRegisterSessionNotification(hwnd_,NOTIFY_FOR_THIS_SESSION)!=FALSE;
        if(!registered_) throw std::runtime_error("WTS registration failed");
        add();store_.log("host.start");store_.log("ort.global.1x1");
        const auto locked=locked_desktop();
        desk::hub().init(hwnd_,store_,locked);
        controller_=std::make_unique<Controller>(hwnd_,store_,runtime_,locked);
        if(open)PostMessageW(hwnd_,WM_COMMAND,ID_SETTINGS,0);
        eco(true);
        MSG msg{};
        for(;;) {
            int n=GetMessageW(&msg,nullptr,0,0);
            if(n<=0) return n==0?int(msg.wParam):1;
            bool active=msg.message==WM_COMMAND || msg.message==wm_tray;
            if(active) eco(false);
            TranslateMessage(&msg);DispatchMessageW(&msg);
            if(active) eco(true);
        }
    }
};
}
}
int WINAPI wWinMain(HINSTANCE instance,HINSTANCE,PWSTR args,int show) {
    using namespace robot;
    if(std::wstring_view(args).starts_with(L"--codex ")){
        int n=0;auto argv=CommandLineToArgvW(GetCommandLineW(),&n);
        bool done=argv&&n==3&&desk::codex_done(argv[2]);
        if(argv)LocalFree(argv);
        if(done)if(HWND target=FindWindowW(app_class,L"RobotHost"))
            PostMessageW(target,desk::signal,desk::Done,0);
        return 0; // Never launch the host, log a task, or interrupt the calling tool.
    }
    if(std::wstring_view(args).starts_with(L"--task ")){
        std::wstring_view raw(args+7);
        if(raw.empty()||raw.size()>40||raw.find_first_not_of(L" ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_-")!=raw.npos)return 2;
        auto packet=narrow(raw);
        COPYDATASTRUCT data{0x5232544b,DWORD(packet.size()),packet.data()};
        DWORD_PTR result{};
        auto hwnd=FindWindowW(app_class,L"RobotHost");
        return hwnd && SendMessageTimeoutW(hwnd,WM_COPYDATA,0,reinterpret_cast<LPARAM>(&data),
            SMTO_ABORTIFHUNG|SMTO_BLOCK,1000,&result) && result?0:3;
    }
    if(std::wstring_view(args).starts_with(L"--event ")) {
        std::wstring_view id(args+8);
        for(unsigned i=0;i<=desk::Message;i++)if(id==desk::names[i]){
            HWND target=FindWindowW(app_class,L"RobotHost");
            return target && PostMessageW(target,desk::signal,i,0)?0:3;
        }
        return 2;
    }
    bool open=wcscmp(args,L"--tray")!=0 && (show!=SW_HIDE || wcscmp(args,L"--settings")==0);
    HANDLE mutex=CreateMutexW(nullptr,FALSE,mutex_name);
    if(!mutex) return 11;
    if(GetLastError()==ERROR_ALREADY_EXISTS) {
        if(open)if(HWND w=FindWindowW(app_class,L"RobotHost")) {
            DWORD owner{};GetWindowThreadProcessId(w,&owner);
            if(owner)AllowSetForegroundWindow(owner);
            PostMessageW(w,WM_COMMAND,ID_SETTINGS,0);
        }
        CloseHandle(mutex);return 10;
    }
    int code=1;
    try {
        SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_APPLICATION_DIR|LOAD_LIBRARY_SEARCH_SYSTEM32);
#ifdef ROBOT_SINGLE
        prepare_embedded_runtime();
#endif
        ComInit com(COINIT_APARTMENTTHREADED);
        INITCOMMONCONTROLSEX controls{sizeof(controls),ICC_STANDARD_CLASSES};
        InitCommonControlsEx(&controls);
        Tray app;
        code=app.run(instance,open);
    } catch(const std::exception& e) {
        OutputDebugStringA(e.what());
        MessageBoxW(nullptr,L"启动失败，请检查便携目录、当前用户的数据目录和 Windows 会话服务。",
                    L"RobotHost",MB_OK|MB_ICONERROR);
    }
    CloseHandle(mutex);return code;
}
