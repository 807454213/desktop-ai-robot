#include "app/graphics.hpp"
#include <bit>

namespace robot::console {
namespace {
constexpr UINT_PTR surfaceId=831;

constexpr int fields[]={IDC_SSID,IDC_PASSPHRASE,IDC_COM,IDC_IP,IDC_PORT,IDC_ICS,IDC_WEATHER,IDC_ENDPOINT,IDC_MODEL,
    IDC_API,IDC_CAP,IDC_RESERVE,IDC_WORKSPACE,IDC_VOICE_KEY,IDC_VOICE_CAP};
constexpr int buttons[]={IDC_OVERVIEW,IDC_DEVICE,IDC_LOCAL,IDC_SPEECH,IDC_CLOUD,IDC_SCENE,ID_WEB,
    ID_EXIT,ID_SPEAKER,IDC_CONNECT,IDC_PAIR,IDC_WIFI,IDC_PORT_LIST,IDC_TTS,IDC_BROWSE,IDC_ENROLL,IDC_FORGET,IDC_CLOUD_ON,IDC_REMOVE,
    IDC_ASR_ON,IDC_VOICE_ON,IDC_VOICE_DROP,IDCANCEL,IDOK};
constexpr UINT refreshTimer=711;
constexpr wchar_t prop[]=L"RobotHost.Surface";

struct View {
    HWND w;
    int kind;
    const desktop::Settings& data;
    const std::wstring& status;
    Artwork art;
    std::wstring last;
    HFONT font{};
    HICON smallIcon{},largeIcon{};
    HWND hover{};
    int page=IDC_OVERVIEW;
    float z=1,W=0,H=0,rail=0;
    bool compact=false,dirty=false,owner=false;
    std::array<Box,ID_SPEAKER+1> positions{};
    View(HWND win,int id,const desktop::Settings& s,const std::wstring& t)
        :w(win),kind(id),data(s),status(t),art(id==IDD_SETTINGS),last(t) {
        owner=IsWindowEnabled(GetDlgItem(w,IDC_FORGET))!=FALSE;
    }
    ~View(){
        if(font)DeleteObject(font);
        if(smallIcon)DestroyIcon(smallIcon);
        if(largeIcon)DestroyIcon(largeIcon);
    }
    void refreshIcons(UINT dpi) {
        auto load=[&](HICON& owned,int slot,int metric) {
            HICON next{};
            int size=GetSystemMetricsForDpi(metric,dpi);
            if(FAILED(LoadIconWithScaleDown(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(IDI_ROBOTHOST),
                                           size,size,&next)))return;
            SendMessageW(w,WM_SETICON,slot,LPARAM(next));
            if(owned)DestroyIcon(owned);
            owned=next;
        };
        load(smallIcon,ICON_SMALL,SM_CXSMICON);
        load(largeIcon,ICON_BIG,SM_CXICON);
    }
    bool main()const{return kind==IDD_SETTINGS;}
    float scale()const {
        MONITORINFO m{sizeof(m)};
        GetMonitorInfoW(MonitorFromWindow(w,MONITOR_DEFAULTTONEAREST),&m);
        return std::min({float(GetDpiForWindow(w))/96.f,
            float(m.rcWork.bottom-m.rcWork.top-58)/(main()?602.f:626.f),
            float(m.rcWork.right-m.rcWork.left-32)/(main()?746.f:630.f)});
    }
    RECT frame(float width,float height) const {
        RECT r{0,0,px(width*z),px(height*z)};
        AdjustWindowRectExForDpi(&r,DWORD(GetWindowLongPtrW(w,GWL_STYLE)),FALSE,
            DWORD(GetWindowLongPtrW(w,GWL_EXSTYLE)),GetDpiForWindow(w));
        return r;
    }
    void resizeFont() {
        auto old=font;
        font=CreateFontW(-px(15*z),0,0,0,FW_NORMAL,0,0,0,DEFAULT_CHARSET,0,0,CLEARTYPE_QUALITY,0,L"Microsoft YaHei UI");
        for(int id:fields) if(HWND e=GetDlgItem(w,id))SendMessageW(e,WM_SETFONT,WPARAM(font),TRUE);
        if(kind==IDD_WIFI)SendDlgItemMessageW(w,IDC_SLOT,WM_SETFONT,WPARAM(font),TRUE);
        if(old)DeleteObject(old);
    }
    void start();
    void layout();
    void go(int dest) {
        page=dest;layout();
        SendMessageW(w,WM_NEXTDLGCTL,WPARAM(GetDlgItem(w,page)),TRUE);
    }

    void paintButton(Canvas& c,HWND control,float width,float height);
    void arrange(Canvas* pen);
    void field(Canvas* c,int id,Box b) {
        if(!c){positions[id]={b.x+12,b.y+(b.h-23)/2+1,b.w-24,23};return;}
        bool active=GetFocus()==GetDlgItem(w,id);
        c->fill(b,paper,9,active?accent:0xc5d3e6,active?1.6f:1.f);
    }
    void card(Canvas& c,Box b) {
        c.fill({b.x,b.y+2,b.w,b.h},0xeaf0f8,17);
        c.fill(b,paper,17,line);
    }
    const wchar_t* mode() const {
        return data.mode==Mode::Home?L"家庭模式":data.mode==Mode::Office?L"办公静音":L"会议模式";
    }
    void portList() {
        // Query Windows without opening any serial device. Selection only
        // edits the pending port, leaving pairing to the explicit action.
        std::array<ULONG,4096> ports{};
        ULONG n=0;
        // Older Windows installations can still use manual entry.
        auto module=GetModuleHandleW(L"kernelbase.dll");
        auto query=module?std::bit_cast<decltype(&GetCommPorts)>(GetProcAddress(module,"GetCommPorts")):nullptr;
        auto rc=query?query(ports.data(),ULONG(ports.size()),&n):ERROR_NOT_SUPPORTED;
        HMENU menu=CreatePopupMenu();
        if(!menu)return;
        if(rc==ERROR_SUCCESS && n<=ports.size()) {
            std::sort(ports.begin(),ports.begin()+n);
            auto current=GetDlgItemInt(w,IDC_COM,nullptr,FALSE);
            for(ULONG i=0;i<n;++i) {
                ULONG port=ports[i];
                if(!port || port>4096)continue;
                wchar_t name[20]{};
                swprintf_s(name,L"COM%lu",port);
                AppendMenuW(menu,MF_STRING|(port==current?MF_CHECKED:0),port,name);
            }
        }
        if(!GetMenuItemCount(menu))
            AppendMenuW(menu,MF_GRAYED,0,L"未发现可选串口，请检查 USB 或手动输入");
        RECT r{};GetWindowRect(GetDlgItem(w,IDC_PORT_LIST),&r);
        auto selected=TrackPopupMenuEx(menu,TPM_RIGHTALIGN|TPM_RETURNCMD|TPM_NONOTIFY,r.right,r.bottom+4,w,nullptr);
        DestroyMenu(menu);
        if(selected>0 && selected<=4096)SetDlgItemInt(w,IDC_COM,UINT(selected),FALSE);
    }
    void scene() {
        HMENU menu=CreatePopupMenu();
        if(!menu)return;
        AppendMenuW(menu,MF_STRING,ID_HOME,L"家庭模式(&H)");
        AppendMenuW(menu,MF_STRING,ID_OFFICE,L"办公静音(&O)");
        AppendMenuW(menu,MF_STRING,ID_MEETING,L"会议模式(&M)");
        CheckMenuRadioItem(menu,ID_HOME,ID_MEETING,ID_HOME+UINT(data.mode),MF_BYCOMMAND);
        RECT r{};GetWindowRect(GetDlgItem(w,IDC_SCENE),&r);
        int cmd=TrackPopupMenuEx(menu,TPM_RIGHTALIGN|TPM_RETURNCMD|TPM_NONOTIFY,r.right,r.bottom+4,w,nullptr);
        DestroyMenu(menu);
        if(cmd<ID_HOME || cmd>ID_MEETING || cmd==ID_HOME+int(data.mode))return;
        if(dirty && MessageBoxW(w,L"切换场景会放弃本次未保存的修改。仍要切换吗？",L"切换模式",
            MB_YESNO|MB_DEFBUTTON2|MB_ICONQUESTION)!=IDYES)return;
        EndDialog(w,cmd);
    }
};

void View::arrange(Canvas* c) {
    auto put=[&](int id,Box b){if(!c)positions[id]=b;};
    const float pad=std::max(compact?20.f:34.f,(W-rail-1060)/2);
    const float x=rail+pad, width=W-x-pad, end=x+width;
    float foot=H-74;
    put(IDOK,{end-114,foot+16,114,42});put(IDCANCEL,{end-211,foot+16,86,42});
    if(c) {
        c->g.Clear(color(bg));
        c->fill({main()?rail:0,foot,W-rail,1},line);
        c->icon(0,x,foot+27,muted);
        c->text(kind==IDD_WIFI?L"密码仅写入已配对的机器人":!main()?L"返回控制台保存后生效":dirty?L"有未保存的修改":L"设置保存在本机",
                {x+29,foot+16,width-245,42},14,dirty?accent:muted,dirty);
    }
    if(kind==IDD_WIFI) {
        if(c) {
            c->badge(IDC_IP,x,23);
            c->text(L"USB 配网",{x+54,16,width-55,33},23,ink,true);
            c->text(L"通过已配对的 USB 连接写入 2.4 GHz WPA2 网络。",{x+54,49,width-54,22},14,muted);
            c->text(L"保存位置",{x,91,105,38},15,ink,true);
            c->text(L"网络名称",{x,145,105,40},15,ink,true);
            c->text(L"网络密码",{x,201,105,40},15,ink,true);
            card(*c,{x,263,width,89});
            c->text(L"仅替换所选位置的网络，保留另一组网络和 USB 配对。",{x+18,274,width-36,30},14,ink,true);
            c->text(L"收到写入确认后重启机器人，单击机身按键查看 IP 地址。",{x+18,307,width-36,30},14,muted);
        }
        put(IDC_SLOT,{x+109,96,width-109,112});
        field(c,IDC_SSID,{x+109,145,width-109,40});
        field(c,IDC_PASSPHRASE,{x+109,201,width-109,40});
        return;
    }
    if(!main()) {
        bool speech=kind==IDD_SPEECH;
        if(c) {
            c->badge(speech?IDC_SPEECH:IDC_CLOUD,x,23);
            c->text(speech?L"云端语音":L"云端问答",{x+54,16,width-55,33},23,ink,true);
            c->text(speech?label(w,IDC_VOICE_INFO):data.office_profile?L"办公室  ·  独立的问答密钥":L"家庭  ·  独立的问答密钥",
                {x+54,49,width-54,22},13,muted);
            card(*c,{x,88,width,speech?176.f:103.f});
        }
        float a=x+20;
        auto permission=[&](int id,float y,const wchar_t* title,const wchar_t* detail){
            if(c) {
                c->text(title,{a,y,width-112,24},16,ink,true);
                c->text(detail,{a,y+24,width-112,24},14,muted);
            }
            put(id,{end-72,y+5,54,36});
        };
        auto input=[&](int id,float y,const wchar_t* text){
            if(c)c->text(text,{x,y,116,40},15,ink,true);
            field(c,id,{x+124,y,width-124,40});
        };
        if(speech) {
            permission(IDC_ASR_ON,99,L"云端识别",L"发送按键说话的录音，每次最长 15 秒。");
            permission(IDC_VOICE_ON,154,L"云端合成",L"发送播报文字，可能包含日程标题和问答回复。");
            if(c) {
                c->text(L"家庭需允许机身播报，办公室不外放，会议模式不采集。",{a,209,width-40,23},13,muted);
                c->text(label(w,IDC_VOICE_HELP),{a,231,width-40,22},13,muted);
            }
            input(IDC_WORKSPACE,285,L"业务空间 ID");
            input(IDC_VOICE_KEY,338,L"API 密钥");
            put(IDC_VOICE_DROP,{x+124,382,width-124,34});
            if(c) {
                c->text(L"月请求上限",{x,436,122,40},15,ink,true);
                c->text(label(w,IDC_USAGE),{x+283,436,width-283,40},14,accent,true);
                c->text(L"识别和合成各计一次，失败也计入。费用以服务商账单为准。",{x,487,width,27},14,muted);
            }
            field(c,IDC_VOICE_CAP,{x+124,436,134,40});
        } else {
            permission(IDC_CLOUD_ON,103,L"允许发送提问文本",L"短按后立即长按提问，松开发送。音频上传需另行授权。");
            if(c)c->text(L"问答服务与语音服务分别授权，费用由服务商收取。",{a,155,width-40,24},13,muted);
            input(IDC_ENDPOINT,211,L"HTTPS 接口");
            input(IDC_MODEL,264,L"模型名称");
            input(IDC_API,317,L"API 密钥");
            put(IDC_REMOVE,{x+124,362,width-124,34});
            if(c) {
                c->text(L"月上限（分）",{x,419,120,40},15,ink,true);
                c->text(L"单次预扣（分）",{x+284,419,149,40},15,ink,true);
                c->text(L"单位为人民币分。按单次最高费用预扣，失败也计入，以账单为准。",{x,480,width,28},14,muted);
            }
            field(c,IDC_CAP,{x+124,419,122,40});field(c,IDC_RESERVE,{x+428,419,width-428,40});
        }
        return;
    }

    const float nx=compact?9.f:16.f, nw=rail-2*nx;
    put(IDC_OVERVIEW,{nx,123,nw,46});put(IDC_DEVICE,{nx,177,nw,46});put(IDC_LOCAL,{nx,231,nw,46});
    put(IDC_SPEECH,{nx,341,nw,46});put(IDC_CLOUD,{nx,395,nw,46});
    put(ID_WEB,{end-298,24,144,40});
    put(IDC_SCENE,{end-142,24,142,40});
    put(ID_EXIT,{nx,H-58,nw,40});
    if(c) {
        c->fill({0,0,rail,H},paper);c->fill({rail-1,0,1,H},line);
        art.logo(*c,compact?(rail-44)/2:21,23);
        if(!compact) {
            c->text(L"RobotHost",{73,23,rail-75,42},22,ink,true,StringAlignmentNear,true);
            c->text(L"工作区",{30,86,130,27},13,muted,true);
            c->text(L"云服务",{30,304,130,27},13,muted,true);
            c->fill({22,H-94,rail-44,1},line);
            c->text(L"RobotHost   /   1.5.0",{28,H-77,rail-34,24},14,muted,true,StringAlignmentNear,true);
            
        } else {
            c->fill({18,307,rail-36,1},line);
        }
        c->text(label(w,page),{x,17,width-300,54},26,ink,true);
    }
    float y=88,h=std::min(606.f,foot-y-22);
    if(page==IDC_OVERVIEW) {
        float hero=std::min({h*.545f,330.f,width*.49f});
        float gap=compact?14.f:20.f;
        float a=x+(width<640?22.f:32.f), mid=y+hero/2;
        float tw=width*.52f;
        if(c) {
            art.banner(*c,{x,y,width,hero});
            bool connected=status.starts_with(L"已连接");
            auto state=data.mode==Mode::Meeting?L"会议模式已暂停采集和动作。":
                status==L"设备未连接"?L"首次连接请用 USB 数据线配对。":
                connected?L"设备已就绪，可调整本机偏好。":
                status==L"隐私保护已开启"?L"请检查机身隐私开关。":L"请检查本机配置并重启上位机。";
            c->dot(a+6,mid-76,5,connected?accent:0xd67e37);
            c->text(L"F2R    /    桌面机器人",{a+21,mid-90,tw-20,28},14,0x2d5489,true);
            c->text(status,{a-1,mid-58,tw,54},width<670?30.f:36.f,ink,true);
            c->text(state,{a,mid-1,tw,28},15,0x364f72);
        }
        put(IDC_CONNECT,{a,mid+48,139,42});
        float row=y+hero+gap, ch=h-hero-gap, cw=(width-gap)/2;
        float inset=width<680?17.f:23.f, l=x+inset, r=x+cw+gap+inset, iw=cw-2*inset;
        float by=row+ch-56;
        if(c) {
            card(*c,{x,row,cw,ch});card(*c,{x+cw+gap,row,cw,ch});
            c->badge(IDC_SPEECH,l,row+19);c->badge(IDC_ENROLL,r,row+19);
            c->text(L"机身播报",{l+52,row+18,iw-103,41},18,ink,true);
            c->text(L"主人识别",{r+52,row+18,iw-52,41},18,ink,true);
            float ty=row+std::min(86.f,(ch-35)*.54f);
            bool pending=owner && !IsWindowEnabled(GetDlgItem(w,IDC_FORGET));
            c->text(data.mode==Mode::Meeting?L"会议模式暂停采集和播报":data.office_profile?L"办公室不通过机身外放":label(w,IDC_VOICE_MODE),
                {l,ty,iw,27},14,muted);
            c->text(pending?L"保存后删除本场景的特征":owner?L"已登记，特征加密保存在本机":L"尚未登记主人特征",
                {r,ty,iw,27},14,muted);
            c->fill({l,by-12,iw,1},line);
            c->text(data.cloud.enabled?L"问答已开启":L"问答已关闭",{l+113,by,iw-113,36},14,data.cloud.enabled?accent:muted,true,StringAlignmentFar);
        }
        put(ID_SPEAKER,{l,by,102,36});
        put(IDC_TTS,{l+iw-51,row+20,51,38});
        put(IDC_ENROLL,{r,by,102,36});put(IDC_FORGET,{r+111,by,100,36});
    } else {
        bool usb=page==IDC_DEVICE;
        float gap=18, ch=std::min(222.f,(h-gap)/2);
        for(int i=0;i<2;++i) {
            float top=y+(ch+gap)*i, a=x+25, iw=width-50;
            if(c && i && top+ch+42<foot){
                c->text(usb?L"配对会保存本次设置。更换已绑定的设备前会再次确认。":
                    L"日历和天气按场景保存，家庭与办公室可以使用不同的设置。",
                    {x+3,top+ch+13,width-6,27},14,muted);
            }
            const wchar_t* title=usb?(i?L"Wi-Fi 连接":L"USB 配对"):(i?L"天气服务":L"本地日历");
            const wchar_t* desc=usb?(i?L"先通过 USB 配网，重启后填写机身状态页的 IPv4 地址。":
                L"切至 RUN 档并连接 USB，核对两端短码后按设备确认键。"):
                (i?L"填写返回 current.temperature_2m 的 HTTPS 地址。留空关闭天气服务。":
                L"选择本机磁盘上的 .ics 文件，最大 2 MiB。清空路径即可停用。");
            if(c) {
                card(*c,{x,top,width,ch});
                c->badge(usb?(i?IDC_IP:IDC_PAIR):(i?IDC_WEATHER:IDC_ICS),a,top+21);
                c->text(title,{a+54,top+20,iw-55,42},19,ink,true);
                c->text(desc,{a,top+67,iw,29},14,muted);
            }
            float fy=top+ch-70;
            if(usb) {
                if(c)c->text(i?L"IPv4 地址":L"串口编号",{a,fy,88,42},15,ink,true);
                if(i) {
                    put(IDC_WIFI,{end-155,top+19,130,40});
                    field(c,IDC_IP,{a+90,fy,iw-285,42});
                    if(c)c->text(L"端口",{end-201,fy,57,42},15,ink,true);
                    field(c,IDC_PORT,{end-142,fy,117,42});
                } else {
                    field(c,IDC_COM,{a+90,fy,iw-368,42});
                    put(IDC_PORT_LIST,{end-286,fy,104,42});
                    put(IDC_PAIR,{end-171,fy,146,42});
                }
            } else if(!i) {
                field(c,IDC_ICS,{a,fy,iw-134,42});put(IDC_BROWSE,{end-144,fy,119,42});
            } else field(c,IDC_WEATHER,{a,fy,iw,42});
        }
    }
}


void View::paintButton(Canvas& c,HWND control,float width,float height) {
    int id=GetDlgCtrlID(control);
    bool hot=hover==control, enabled=IsWindowEnabled(control)!=FALSE;
    bool down=(SendMessageW(control,BM_GETSTATE,0,0)&BST_PUSHED)!=0;
    bool focus=GetFocus()==control && !(SendMessageW(control,WM_QUERYUISTATE,0,0)&UISF_HIDEFOCUS);
    float m=height/2;
    Box bounds{1,1,width-2,height-2};
    auto s=label(w,id);
    bool nav=id==IDC_CLOUD || id==IDC_SPEECH || (id>=IDC_OVERVIEW && id<=IDC_LOCAL);
    bool toggle=id==IDC_TTS || id==IDC_ASR_ON || id==IDC_VOICE_ON || id==IDC_CLOUD_ON;
    bool remove=id==IDC_REMOVE || id==IDC_VOICE_DROP;
    bool on=(toggle||remove) && IsDlgButtonChecked(w,id)==BST_CHECKED;
    c.g.Clear(color(nav || toggle || id==ID_SPEAKER || id==IDC_ENROLL || id==IDC_FORGET || id==IDC_BROWSE || id==IDC_PORT_LIST || id==IDC_WIFI || id==IDC_PAIR?paper:bg));
    if(id==ID_EXIT) {
        c.g.Clear(color(paper));c.fill(bounds,hot?0xffefec:paper,10);
        auto fg=hot?0xa33c39:muted;
        float left=compact?9.f:16.f;
        Pen p(color(fg),1.7f);c.g.DrawArc(&p,left+2,m-8,16.f,16.f,-58.f,296.f);
        c.stroke(left+10,m-10,left+10,m,fg);
        c.text(s,{left+32,0,width-left-33,height},15,fg);
    } else if(nav) {
        Ink fg=id==page?paper:hot?accent:muted;
        c.fill(bounds,id==page?0x163e87:hot?tint:paper,11);
        float left=compact?9.f:16.f;
        c.icon(id,left,m-10,id==page?sky:fg);
        c.text(s,{left+32,0,width-left-33,height},15,fg,id==page);
        if(!compact && (id==IDC_SPEECH || id==IDC_CLOUD)) {
            c.stroke(width-30,m+4,width-22,m-4,quiet);c.stroke(width-29,m-4,width-22,m-4,quiet);
            c.stroke(width-22,m-4,width-22,m+3,quiet);
        }
    } else if(toggle) {
        float x=width-47;
        c.fill({x,m-12,44,24},!enabled?0xe0e7f0:on?hot?accentHot:accent:hot?quiet:0xaebed3,12);
        c.dot(x+(on?32:12),m,9,paper);
    } else if(remove) {
        Ink fg=enabled?0xa33c39:quiet;
        c.fill({2,m-8,16,16},on?fg:paper,4,on||hot?fg:0xc5d3e6);
        if(on){c.stroke(5,m,9,m+4,paper);c.stroke(9,m+4,15,m-4,paper);}
        c.text(s,{27,0,width-27,height},14,fg);
    } else if(id==ID_WEB) {
        c.fill(bounds,hot?accentHot:accent,11);
        c.text(s,{14,0,width-42,height},15,paper,true);
        c.stroke(width-31,m+5,width-21,m-5,paper);
        c.stroke(width-30,m-5,width-21,m-5,paper);c.stroke(width-21,m-5,width-21,m+4,paper);
    } else if(id==IDC_SCENE) {
        c.fill(bounds,hot?tint:paper,12,line);
        c.icon(data.mode==Mode::Home?IDC_SCENE:IDC_DEVICE,13,m-10,accent);
        c.text(mode(),{42,0,78,height},15,ink,true);
        c.stroke(width-26,m-2,width-22,m+2,muted);c.stroke(width-22,m+2,width-18,m-2,muted);
    } else if(id==IDC_CONNECT) {
        c.g.Clear(color(bannerTint));
        c.fill(bounds,down?0x0f2652:hot?0x1c509a:0x163e87,11);
        c.text(s,{18,0,width-50,height},15,paper,true);
        c.icon(id,width-37,m-10,sky);
    } else {
        bool primary=id==IDOK || id==IDC_PAIR;
        Ink base=primary?down?accentDown:hot?accentHot:accent:!enabled?pale:hot?tint:paper;
        c.fill(bounds,base,10,primary?base:hot&&enabled?accent:line);
        c.text(s,bounds,15,!enabled?quiet:primary?paper:id==IDC_FORGET?0xa33c39:ink,
            primary || id==IDC_ENROLL,StringAlignmentCenter);
    }
    if(focus) {
        GraphicsPath path;rounded(path,{2,2,width-4,height-4},9);
        Pen ring(color(id==page || id==IDOK || id==IDC_CONNECT || id==IDC_PAIR || id==ID_WEB?sky:accent),1.5f);
        ring.SetDashStyle(DashStyleDot);c.g.DrawPath(&ring,&path);
    }
}

void View::layout() {
    RECT r{};GetClientRect(w,&r);
    if(!r.right || !r.bottom)return;
    W=r.right/z;H=r.bottom/z;
    compact=main() && W<940;
    rail=main()?(compact?138.f:210.f):0;
    positions={};arrange(nullptr);
    auto place=[&](int id) {
        HWND item=GetDlgItem(w,id);
        if(!item)return;
        auto b=positions[id];
        if(!b.w) {ShowWindow(item,SW_HIDE);return;}
        SetWindowPos(item,nullptr,px(b.x*z),px(b.y*z),px(b.w*z),px(b.h*z),
            SWP_NOZORDER|SWP_NOACTIVATE|SWP_SHOWWINDOW);
    };
    if(kind==IDD_WIFI)place(IDC_SLOT);
    for(int id:fields)place(id);
    for(int id:buttons)place(id);
    RedrawWindow(w,nullptr,nullptr,RDW_INVALIDATE|RDW_ALLCHILDREN);
}

void draw(HWND window,HDC dc,View& view) {
    RECT r{};GetClientRect(window,&r);
    if(!r.right||!r.bottom)return;
    HDC mem=CreateCompatibleDC(dc);
    HBITMAP bitmap=CreateCompatibleBitmap(dc,r.right,r.bottom);
    auto prev=SelectObject(mem,bitmap);
    {
        Canvas canvas(mem,view.z);
        if(window==view.w)view.arrange(&canvas);
        else view.paintButton(canvas,window,r.right/view.z,r.bottom/view.z);
    }
    BitBlt(dc,0,0,r.right,r.bottom,mem,0,0,SRCCOPY);
    SelectObject(mem,prev);DeleteObject(bitmap);DeleteDC(mem);
}
LRESULT CALLBACK surface(HWND window,UINT msg,WPARAM wp,LPARAM lp,UINT_PTR,DWORD_PTR ref) {
    auto& v=*reinterpret_cast<View*>(ref);
    bool parent=window==v.w;
    if(msg==WM_NCDESTROY) {
        RemoveWindowSubclass(window,surface,surfaceId);
        if(parent){RemovePropW(window,prop);delete &v;}
        return DefSubclassProc(window,msg,wp,lp);
    }
    if(msg==WM_ERASEBKGND)return TRUE;
    if(msg==WM_PAINT) {
        PAINTSTRUCT ps{};auto dc=BeginPaint(window,&ps);
        draw(window,dc,v);EndPaint(window,&ps);return 0;
    }
    if(msg==WM_PRINTCLIENT || (!parent && msg==WM_PRINT)) {
        draw(window,HDC(wp),v);return 0;
    }
    if(!parent) {
        if(msg==WM_SETCURSOR && IsWindowEnabled(window)){SetCursor(LoadCursorW(nullptr,IDC_HAND));return TRUE;}
        if(msg==WM_MOUSEMOVE && v.hover!=window) {
            TRACKMOUSEEVENT t{sizeof(t),TME_LEAVE,window,0};TrackMouseEvent(&t);
            v.hover=window;InvalidateRect(window,nullptr,FALSE);
        }
        if(msg==WM_MOUSELEAVE){if(v.hover==window)v.hover=nullptr;InvalidateRect(window,nullptr,FALSE);}
        if(msg==WM_ENABLE || msg==BM_SETCHECK || msg==BM_SETSTATE || msg==WM_SETFOCUS ||
           msg==WM_KILLFOCUS || msg==WM_UPDATEUISTATE || msg==BM_SETSTYLE)
            InvalidateRect(window,nullptr,FALSE);
        return DefSubclassProc(window,msg,wp,lp);
    }
    switch(msg) {
    case WM_GETMINMAXINFO: {
        if(!v.main())break;
        auto r=v.frame(746,602);
        reinterpret_cast<MINMAXINFO*>(lp)->ptMinTrackSize={r.right-r.left,r.bottom-r.top};
        return 0;
    }
    case WM_SIZE:v.layout();return 0;
    case WM_DPICHANGED:{
        auto r=*reinterpret_cast<RECT*>(lp);
        v.z=v.scale();v.resizeFont();v.refreshIcons(LOWORD(wp));
        SetWindowPos(window,nullptr,r.left,r.top,r.right-r.left,r.bottom-r.top,SWP_NOACTIVATE|SWP_NOZORDER);
        v.layout();return 0;
    }
    case WM_CTLCOLOREDIT:
        SetTextColor(HDC(wp),RGB(18,40,73));SetBkColor(HDC(wp),RGB(255,255,255));
        return LRESULT(GetStockObject(WHITE_BRUSH));
    case WM_TIMER:
        if(wp==refreshTimer && v.status!=v.last){
            v.last=v.status;SetDlgItemTextW(window,IDC_PROFILE,v.last.c_str());
            InvalidateRect(window,nullptr,FALSE);
        }
        break;
    case WM_COMMAND: {
        int id=LOWORD(wp);
        if(HIWORD(wp)==EN_CHANGE || id==IDC_TTS)changed(window);
        if(HIWORD(wp)==EN_SETFOCUS || HIWORD(wp)==EN_KILLFOCUS)
            InvalidateRect(window,nullptr,FALSE);
        if(id==ID_EXIT) {
            if(!v.dirty || MessageBoxW(window,L"放弃未保存的修改并退出 RobotHost？",L"退出程序",
                MB_YESNO|MB_ICONQUESTION|MB_DEFBUTTON2)==IDYES)EndDialog(window,ID_EXIT);
            return 0;
        }
        if(id==IDC_PORT_LIST){v.portList();return 0;}
        if(id==IDC_SCENE){v.scene();return 0;}
        if(id>=IDC_OVERVIEW && id<=IDC_CONNECT){
            v.go(id==IDC_CONNECT?IDC_DEVICE:id);
            if(id==IDC_CONNECT)SetFocus(GetDlgItem(window,IDC_COM));
            return 0;
        }
        break;
    }
    }
    return DefSubclassProc(window,msg,wp,lp);
}
void View::start() {
    z=scale();
    refreshIcons(GetDpiForWindow(w));
    if(main())SetDlgItemTextW(w,IDC_SCENE,mode());
    SetDialogDpiChangeBehavior(w,DDC_DISABLE_ALL,DDC_DISABLE_ALL);
    for(int id:fields)if(auto e=GetDlgItem(w,id)) {
        SetWindowLongPtrW(e,GWL_EXSTYLE,GetWindowLongPtrW(e,GWL_EXSTYLE)&~LONG_PTR(WS_EX_CLIENTEDGE));
        SetWindowLongPtrW(e,GWL_STYLE,GetWindowLongPtrW(e,GWL_STYLE)&~LONG_PTR(WS_BORDER));
        SetWindowPos(e,nullptr,0,0,0,0,SWP_NOSIZE|SWP_NOMOVE|SWP_NOZORDER|SWP_NOACTIVATE|SWP_FRAMECHANGED);
    }
    resizeFont();
    for(int id:buttons)if(auto b=GetDlgItem(w,id))
        SetWindowSubclass(b,surface,surfaceId,DWORD_PTR(this));
    MONITORINFO m{sizeof(m)};
    GetMonitorInfoW(MonitorFromWindow(w,MONITOR_DEFAULTTONEAREST),&m);
    RECT area=m.rcWork;
    auto r=frame(main()?1080.f:646.f,main()?706.f:kind==IDD_WIFI?450.f:626.f);
    int width=std::min(r.right-r.left,area.right-area.left-16L),height=std::min(r.bottom-r.top,area.bottom-area.top-16L);
    RECT center=area;
    if(!main())GetWindowRect(GetParent(w),&center);
    int x=std::clamp((center.left+center.right-width)/2,area.left,area.right-width);
    int y=std::clamp((center.top+center.bottom-height)/2,area.top,area.bottom-height);
    SetWindowPos(w,nullptr,x,y,width,height,SWP_NOACTIVATE|SWP_NOZORDER);
    if(main())SetTimer(w,refreshTimer,750,nullptr);
    layout();
}
} // namespace

void attach(HWND w,int kind,const desktop::Settings& settings,const std::wstring& status) {
    auto view=std::make_unique<View>(w,kind,settings,status);
    if(!SetWindowSubclass(w,surface,surfaceId,DWORD_PTR(view.get())))throw std::runtime_error("console");
    SetPropW(w,prop,view.get());view.release()->start();
}
void reveal(HWND w,int id) {
    auto v=static_cast<View*>(GetPropW(w,prop));
    if(!v)return;
    v->go(id==IDC_ICS || id==IDC_WEATHER?IDC_LOCAL:IDC_DEVICE);
    SetFocus(GetDlgItem(w,id));
}
bool dirty(HWND w) {
    auto v=static_cast<View*>(GetPropW(w,prop));
    return !v || v->dirty || !IsWindowEnabled(w);
}
void synced(HWND w) {
    auto v=static_cast<View*>(GetPropW(w,prop));
    if(!v)return;
    v->dirty=false;
    v->owner=IsWindowEnabled(GetDlgItem(w,IDC_FORGET))!=FALSE;
    SetDlgItemTextW(w,IDC_SCENE,v->mode());
    RedrawWindow(w,nullptr,nullptr,RDW_INVALIDATE|RDW_ALLCHILDREN);
}
void changed(HWND w) {
    auto v=static_cast<View*>(GetPropW(w,prop));
    if(v && v->main()){v->dirty=true;InvalidateRect(w,nullptr,FALSE);}
}
}
