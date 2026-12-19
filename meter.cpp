#define WIN32_LEAN_AND_MEAN

#include <windows.h>
#include <commdlg.h>
#include <commctrl.h>
#include <shellapi.h>
#include <dwmapi.h>
#include <stdio.h>
#include <time.h>
#include <stdlib.h>
#include <string.h>

struct Window { int left=-1; time_t reset=0; };
struct Snapshot { Window quota[2]; time_t updated=0; } data;
HWND panel;
HANDLE quitEvent, refreshEvent;
constexpr UINT trayMsg=WM_APP+1, resultMsg=WM_APP+2;
UINT restartMsg;
bool failed=false;
// Keep the first seven indices stable for existing registry values.
constexpr int periods[]={15,30,60,120,300,600,900,60,1};
constexpr DWORD smart=7;
constexpr DWORD menuOrder[]={smart,8,0,1,2,3,4,5,6};
// Indices are stored in PreferencesV3. Append new families after the originals.
const wchar_t* faces[]={
    L"Пиксельный",L"Segoe UI",L"Arial",L"Calibri",L"Consolas",L"Tahoma",L"Verdana",
    L"Arial Black",L"Arial Narrow",L"Bahnschrift",L"Cambria",L"Candara",L"Century Gothic",
    L"Constantia",L"Corbel",L"Courier New",L"Franklin Gothic Medium",L"Georgia",
    L"Impact",L"Lucida Console",L"Segoe UI Black",L"Trebuchet MS",L"Times New Roman",
    L"Comic Sans MS"
};
struct Preferences {
    DWORD interval=smart,face=0;
    COLORREF colors[5]={RGB(27,198,134),RGB(235,185,24),RGB(255,145,54),RGB(255,87,98),RGB(150,160,175)};
    DWORD sizeIndex=3,weight=1,transparency=2;
    COLORREF background=RGB(25,30,40);
    COLORREF settingsBg=RGB(240,240,240),menuBg=RGB(249,249,249);
} prefs,draft;
constexpr int scales[]={70,80,90,100,110,120,125,133};
constexpr int weights[]={400,600,800};
constexpr auto configKey=L"Software\\CodexMeter";
volatile LONG mode=smart;
void loadSettings(){
    Preferences temp;
    DWORD size=sizeof(temp);
    const wchar_t* names[]={L"PreferencesV3",L"PreferencesV2",L"PreferencesV1"};
    const DWORD lengths[]={sizeof(temp),11*sizeof(DWORD),7*sizeof(DWORD)};
    for(int i=0;i<3;i++){
        size=sizeof(temp);
        auto status=RegGetValueW(HKEY_CURRENT_USER,configKey,names[i],RRF_RT_REG_BINARY,nullptr,&temp,&size);
        if(status==ERROR_FILE_NOT_FOUND) continue;
        if(status || size!=lengths[i]) return;
        break;
    }
    if(temp.sizeIndex>=_countof(scales) || temp.weight>=_countof(weights) || temp.transparency>12
        || temp.interval>=_countof(periods) || temp.face>=_countof(faces)) return;
    prefs=temp;
    InterlockedExchange(&mode,prefs.interval);
}

// Parse only the two known quota durations. Never infer an unavailable limit.
bool parse(char* line, Snapshot& out) {
    auto root=strstr(line,"\"rateLimits\":{");
    if(!root) return false;
    bool event=strstr(line,"\"method\":\"account/rateLimits/updated\"")!=nullptr;
    if(!event && !strstr(line,"\"result\":")) return false;
    if(event && strstr(root,"\"limitId\":\"") && !strstr(root,"\"limitId\":\"codex\"")) return false;
    auto end=strstr(root,"\"rateLimitsByLimitId\"");
    if(end) *end=0;
    const char* keys[]={"\"primary\":{","\"secondary\":{"};
    for(auto key: keys) {
        auto p=strstr(root,key);
        if(!p) continue;
        auto e=strchr(p,'}');
        if(!e) continue;
        auto number=[&](const char* name)->long long {
            auto f=strstr(p,name);
            if(!f || f>=e) return -1;
            f+=strlen(name);
            return *f>='0' && *f<='9'?strtoll(f,nullptr,10):-1;
        };
        auto used=number("\"usedPercent\":");
        auto mins=number("\"windowDurationMins\":");
        auto reset=number("\"resetsAt\":");
        int idx=mins==300?0:mins==10080?1:-1;
        if(idx>=0 && used<=100 && used>=0 && reset>0)
            out.quota[idx]={(int)(100-used),reset};
    }
    if(out.quota[0].left<0 && out.quota[1].left<0) return false;
    out.updated=time(nullptr);
    return true;
}

bool findCli(wchar_t* path) {
    // Resolve the installed Store version again after package updates.
    HMODULE k=GetModuleHandleW(L"kernel32.dll");
    using Families=LONG(WINAPI*)(PCWSTR,UINT32*,PWSTR*,UINT32*,PWSTR);
    using PackagePath=LONG(WINAPI*)(PCWSTR,UINT32*,PWSTR);
    auto list=(Families)GetProcAddress(k,"GetPackagesByPackageFamily");
    auto folder=(PackagePath)GetProcAddress(k,"GetPackagePathByFullName");
    UINT32 count=16,len=4096;
    wchar_t* names[16],buf[4096];
    if(list && folder && !list(L"OpenAI.Codex_2p2nqsd0c76g0",&count,names,&len,buf)){
        for(UINT32 i=0;i<count;i++){
            UINT32 size=MAX_PATH;
            if(!folder(names[i],&size,path) && size<MAX_PATH-30){
                wcscat(path,L"\\app\\resources\\codex.exe");
                if(GetFileAttributesW(path)!=INVALID_FILE_ATTRIBUTES) return true;
            }
        }
    }
    ExpandEnvironmentStringsW(L"%LOCALAPPDATA%\\Microsoft\\WindowsApps\\codex.exe",path,MAX_PATH);
    if(GetFileAttributesW(path)!=INVALID_FILE_ATTRIBUTES) return true;
    wchar_t env[32768];
    DWORD n=GetEnvironmentVariableW(L"PATH",env,32768);
    if(!n || n>=32768) return false;
    n=SearchPathW(env,L"codex.exe",nullptr,MAX_PATH,path,nullptr);
    return n && n<MAX_PATH;
}

void release(HANDLE& h) {
    if(h && h!=INVALID_HANDLE_VALUE) CloseHandle(h);
    h=nullptr;
}
struct Server {
    HANDLE process=nullptr,input=nullptr,output=nullptr;
    OVERLAPPED readOp{};
    bool reading=false;
    char line[262144],buf[8192];
    DWORD pos=0,bytes=0;
    size_t used=0;
    // Only the child inherits the write end. The read event can be waited on
    // alongside the refresh and shutdown events, without polling stdout.
    bool openOutput(HANDLE* writer,SECURITY_ATTRIBUTES* sa){
        wchar_t name[128];
        LARGE_INTEGER tick;QueryPerformanceCounter(&tick);
        swprintf(name,128,L"\\\\.\\pipe\\CodexMeter-%lu-%lld",GetCurrentProcessId(),tick.QuadPart);
        readOp={};
        readOp.hEvent=CreateEventW(nullptr,TRUE,FALSE,nullptr);
        if(!readOp.hEvent) return false;
        output=CreateNamedPipeW(name,PIPE_ACCESS_INBOUND|FILE_FLAG_OVERLAPPED|FILE_FLAG_FIRST_PIPE_INSTANCE,
            PIPE_TYPE_BYTE|PIPE_READMODE_BYTE|PIPE_WAIT|PIPE_REJECT_REMOTE_CLIENTS,1,8192,8192,0,nullptr);
        if(output==INVALID_HANDLE_VALUE) return false;
        *writer=CreateFileW(name,GENERIC_WRITE,0,sa,OPEN_EXISTING,SECURITY_SQOS_PRESENT|SECURITY_ANONYMOUS,nullptr);
        return *writer!=INVALID_HANDLE_VALUE;
    }
    void stop(){
        if(reading){
            CancelIoEx(output,&readOp);
            GetOverlappedResult(output,&readOp,&bytes,TRUE);
            reading=false;
        }
        release(readOp.hEvent);
        pos=bytes=0;used=0;
        release(input);
        if(process && WaitForSingleObject(process,1500)==WAIT_TIMEOUT)
            TerminateProcess(process,1);
        release(output); release(process);
    }
    ~Server(){stop();}
    bool send(const char* s){
        DWORD n;
        return WriteFile(input,s,(DWORD)strlen(s),&n,nullptr) && n==strlen(s);
    }
    // Keep partial lines and any messages following a response in the same read.
    int nextLine(){
        while(true){
            if(pos==bytes){
                if(!reading){
                    ResetEvent(readOp.hEvent);
                    if(!ReadFile(output,buf,sizeof(buf),nullptr,&readOp) && GetLastError()!=ERROR_IO_PENDING) return -1;
                    reading=true;
                }
                DWORD count=0;
                if(!GetOverlappedResult(output,&readOp,&count,FALSE)){
                    if(GetLastError()==ERROR_IO_INCOMPLETE) return 0;
                    reading=false;return -1;
                }
                reading=false;
                if(!count) return -1;
                pos=0;bytes=count;
            }
            char ch=buf[pos++];
            if(ch=='\n'){line[used]=0;used=0;return 1;}
            if(used>=sizeof(line)-1) return -1;
            line[used++]=ch;
        }
    }
    void notification(){
        if(!panel || InterlockedCompareExchange(&mode,0,0)!=smart ||
            !strstr(line,"\"method\":\"account/rateLimits/updated\"")) return;
        Snapshot s;
        if(parse(line,s)) SendMessageW(panel,resultMsg,2,(LPARAM)&s);
    }
    bool receive(int id,Snapshot* snap){
        ULONGLONG start=GetTickCount64();
        while(GetTickCount64()-start<20000 && WaitForSingleObject(quitEvent,0)!=WAIT_OBJECT_0){
            int state=nextLine();
            if(state<0) return false;
            if(!state){
                HANDLE events[]={quitEvent,readOp.hEvent};
                auto elapsed=GetTickCount64()-start;
                if(elapsed>=20000 || WaitForMultipleObjects(2,events,FALSE,20000-(DWORD)elapsed)!=WAIT_OBJECT_0+1) return false;
                continue;
            }
            if(strstr(line,"\"method\":")){notification();continue;}
            auto field=strstr(line,"\"id\":");
            if(!field || atoi(field+5)!=id) continue;
            return snap?parse(line,*snap):strstr(line,"\"result\":")!=nullptr;
        }
        return false;
    }
    bool start(){
        wchar_t exe[MAX_PATH],cmd[512];
        if(!findCli(exe)) return false;
        swprintf(cmd,512,L"\"%ls\" app-server --listen stdio://",exe);
        SECURITY_ATTRIBUTES sa{sizeof(sa),nullptr,TRUE};
        STARTUPINFOW si{};si.cb=sizeof(si);si.dwFlags=STARTF_USESTDHANDLES;
        PROCESS_INFORMATION pi{};
        si.hStdError=CreateFileW(L"NUL",GENERIC_WRITE,FILE_SHARE_READ|FILE_SHARE_WRITE,&sa,OPEN_EXISTING,0,nullptr);
        bool ok=CreatePipe(&si.hStdInput,&input,&sa,0) &&
            openOutput(&si.hStdOutput,&sa) &&
            SetHandleInformation(input,HANDLE_FLAG_INHERIT,0) &&
            SetHandleInformation(output,HANDLE_FLAG_INHERIT,0) &&
            CreateProcessW(exe,cmd,nullptr,nullptr,TRUE,CREATE_NO_WINDOW,nullptr,nullptr,&si,&pi);
        release(si.hStdInput);release(si.hStdOutput);release(si.hStdError);
        if(!ok) return false;
        process=pi.hProcess;release(pi.hThread);
        return send(R"({"id":1,"method":"initialize","params":{"clientInfo":{"name":"codex_meter","version":"1.0"}}})" "\n")
            && receive(1,nullptr) && send("{\"method\":\"initialized\"}\n");
    }
    bool read(Snapshot& s){
        return (process || start()) && send("{\"id\":2,\"method\":\"account/rateLimits/read\",\"params\":{}}\n") && receive(2,&s);
    }
};
static Server server;
// Exercise the actual pipe reader without a network request.
bool checkStream(){
    if(!server.openOutput(&server.input,nullptr)) return false;
    Snapshot response,event;
    bool ok=server.send(R"({"id":2,"result":{"rateLimits":{"primary":{"usedPercent":12,"windowDurationMins":300,"resetsAt":2000000000}}}})" "\n"
        R"({"method":"account/rateLimits/updated","params":{"rateLimits":)")
        && server.receive(2,&response) && response.quota[0].left==88
        && server.nextLine()==0
        && server.send(R"({"limitId":"codex","secondary":{"usedPercent":94,"windowDurationMins":10080,"resetsAt":2000000000}}}})" "\n")
        && WaitForSingleObject(server.readOp.hEvent,1000)==WAIT_OBJECT_0
        && server.nextLine()==1 && parse(server.line,event)
        && event.quota[1].left==6 && event.quota[0].left==-1
        && server.nextLine()==0 && server.reading;
    server.stop();
    return ok;
}
DWORD WINAPI worker(void*){
    DWORD retry=5000;
    while(WaitForSingleObject(quitEvent,0)!=WAIT_OBJECT_0){
        auto start=GetTickCount64();
        Snapshot s;
        bool ok=server.read(s);
        if(!ok) server.stop();
        if(WaitForSingleObject(quitEvent,0)==WAIT_OBJECT_0) break;
        SendMessageW(panel,resultMsg,ok,(LPARAM)&s);
        DWORD selected=InterlockedCompareExchange(&mode,0,0);
        DWORD interval=periods[selected]*1000;
        // Never overlap requests. Slow responses and failures must not trigger bursts.
        ULONGLONG due=start+interval,now=GetTickCount64();
        if(!ok){
            due=now+(interval>retry?interval:retry);
            retry=retry<30000?retry*2:60000;
        }else{
            retry=5000;
            if(due<=now) due=now+interval;
        }
        HANDLE waits[]={quitEvent,refreshEvent,server.readOp.hEvent};
        while((now=GetTickCount64())<due){
            if(ok){
                int state=server.nextLine();
                if(state<0){server.stop();break;}
                if(state>0){
                    server.notification();
                    if(WaitForMultipleObjects(2,waits,FALSE,0)!=WAIT_TIMEOUT) break;
                    continue;
                }
            }
            if(WaitForMultipleObjects(ok?3:2,waits,FALSE,(DWORD)(due-now))!=WAIT_OBJECT_0+2) break;
        }
    }
    server.stop();
    return 0;
}

int value(int i){
    return data.quota[i].reset>time(nullptr)?data.quota[i].left:-1;
}
COLORREF tint(int v,const Preferences& style=prefs){
    return style.colors[v<0 || (&style==&prefs && failed)?4:v<=10?3:v<=20?2:v<=50?1:0];
}
HICON numberIcon(int i,int v,const Preferences& style=prefs){
    int n=GetSystemMetrics(SM_CXSMICON);
    BITMAPINFO b{};auto& h=b.bmiHeader;
    h.biSize=sizeof(h);h.biWidth=n;h.biHeight=-n;h.biPlanes=1;h.biBitCount=32;
    DWORD* bits=nullptr;
    auto bmp=CreateDIBSection(nullptr,&b,DIB_RGB_COLORS,(void**)&bits,nullptr,0);
    if(!bmp) return nullptr;
    memset(bits,0,n*n*4);
    COLORREF c=tint(v,style);
    DWORD color=0xff000000|(GetRValue(c)<<16)|(GetGValue(c)<<8)|GetBValue(c);
    // Compact bitmap numerals keep 100 readable in a 16px tray slot.
    static const BYTE glyph[][7]={
        {14,17,17,17,17,17,14},{4,12,4,4,4,4,14},{14,17,1,2,4,8,31},
        {30,1,1,14,1,1,30},{2,6,10,18,31,2,2},{31,16,16,30,1,1,30},
        {14,16,16,30,17,17,14},{31,1,2,4,8,8,8},{14,17,17,14,17,17,14},
        {14,17,17,15,1,1,14},{0,0,0,31,0,0,0}};
    char str[8]="--";
    if(v>=0) snprintf(str,sizeof str,"%d",v);
    int len=(int)strlen(str),span=len==3?16:6*len-1;
    int scale=scales[style.sizeIndex];
    // At 16 px the new sizes use 14, 15 and 16 rows respectively.
    bool marked=scale<=120;
    int lineStart=scale==120?15*n/16:14*n/16;
    int lineEnd=scale==120?n:15*n/16;
    int available=marked?lineStart:n;
    int height=scale==133?n:MulDiv(n,12*scale,1600);
    if(height>available) height=available;
    int width=MulDiv(n,len==1?7:len==2?15:16,16);
    width=MulDiv(width,scale,100);
    if(width>n) width=n;
    int top=(available-height)/2,left=(n-width)/2;
    // Render larger than the tray slot and fit the ink bounds, including "100".
    if(style.face){
        BITMAPINFO src=b;src.bmiHeader.biWidth=128;src.bmiHeader.biHeight=-64;
        DWORD* pixels=nullptr;
        HBITMAP image=CreateDIBSection(nullptr,&src,DIB_RGB_COLORS,(void**)&pixels,nullptr,0);
        if(!image){DeleteObject(bmp);return nullptr;}
        memset(pixels,0,128*64*4);
        HDC dc=CreateCompatibleDC(nullptr);
        auto prev=SelectObject(dc,image);
        auto font=CreateFontW(-48,0,0,0,weights[style.weight],0,0,0,DEFAULT_CHARSET,0,0,ANTIALIASED_QUALITY,0,faces[style.face]);
        auto old=SelectObject(dc,font);
        SetBkColor(dc,0);SetTextColor(dc,RGB(255,255,255));
        TextOutA(dc,2,1,str,len);GdiFlush();
        SelectObject(dc,old);DeleteObject(font);SelectObject(dc,prev);DeleteDC(dc);
        int l=128,t=64,r=-1,bot=-1;
        for(int y=0;y<64;y++) for(int x=0;x<128;x++) if(pixels[y*128+x]&255){
            if(x<l) l=x;
            if(x>r) r=x;
            if(y<t) t=y;
            if(y>bot) bot=y;
        }
        if(v<0){height=height/6+1;top=(available-height)/2;}
        if(r>=l) for(int y=0;y<height;y++) for(int x=0;x<width;x++){
            DWORD a=0;
            for(int j=0;j<4;j++) for(int k=0;k<4;k++){
                int sx=l+(8*x+2*k+1)*(r-l+1)/(8*width);
                int sy=t+(8*y+2*j+1)*(bot-t+1)/(8*height);
                a+=pixels[128*sy+sx]&255;
            }
            a/=16;
            bits[(y+top)*n+x+left]=(a<<24)|((GetRValue(c)*a/255)<<16)|((GetGValue(c)*a/255)<<8)|(GetBValue(c)*a/255);
        }
        DeleteObject(image);
    }
    for(int y=0;y<n;y++) for(int x=0;x<n;x++){
        if(!style.face && x>=left && x<left+width && y>=top && y<top+height){
            int row=(y-top)*7/height;
            DWORD a=0;
            for(int sample=0;sample<8;sample++){
                int pos=((x-left)*8+sample)*span/width+(len==3?8:0);
                int col=pos/8;
                char d=str[col/6];
                int mask=glyph[d=='-'?10:d-'0'][row];
                int bit=16>>(col%6);
                bool on=(mask&bit)!=0;
                if(style.weight==0 && pos%8>=6 && !(mask&(bit>>1))) on=false;
                if(style.weight==2 && pos%8<3 && col%6>0 && (mask&(bit<<1))) on=true;
                if(on) a++;
            }
            if(a){
                a=a*255/8;
                bits[y*n+x]=(a<<24)|((GetRValue(c)*a/255)<<16)|((GetGValue(c)*a/255)<<8)|(GetBValue(c)*a/255);
            }
        }
        if(marked && y>=lineStart && y<lineEnd && x>=n/8 && x<n*7/8 &&
            (!i || x<n*7/16 || x>=n*9/16)) bits[y*n+x]=color;
    }
    HBITMAP mask=CreateBitmap(n,n,1,1,nullptr);
    ICONINFO info{TRUE,0,0,mask,bmp};
    auto icon=CreateIconIndirect(&info);
    DeleteObject(mask);DeleteObject(bmp);
    return icon;
}
bool icons(DWORD action){
    struct Key{
        int percent,pixels;
        DWORD face,size,weight;
        COLORREF color;
        bool operator==(const Key&) const = default;
    };
    struct Slot{Key key{};HICON icon=nullptr;bool published=false;};
    static Slot slots[2];
    bool ok=true;
    for(int i=0;i<2;i++){
        auto& slot=slots[i];
        NOTIFYICONDATAW t{};t.cbSize=sizeof(t);t.hWnd=panel;t.uID=i+1;
        t.uFlags=NIF_ICON|NIF_MESSAGE|NIF_TIP;t.uCallbackMessage=trayMsg;
        wcscpy(t.szTip,i?L"Codex · Неделя":L"Codex · 5 часов");
        if(action==NIM_DELETE){
            Shell_NotifyIconW(action,&t);
            if(slot.icon) DestroyIcon(slot.icon);
            slot={};continue;
        }
        int v=value(i);
        Key key{v,GetSystemMetrics(SM_CXSMICON),prefs.face,prefs.sizeIndex,prefs.weight,tint(v)};
        if(!slot.icon || !(key==slot.key)){
            auto icon=numberIcon(i,v);
            if(!icon){ok=false;continue;}
            if(slot.icon) DestroyIcon(slot.icon);
            slot={key,icon,false};
        }
        if(action==NIM_MODIFY && slot.published) continue;
        t.hIcon=slot.icon;
        slot.published=Shell_NotifyIconW(action,&t) ||
            (action==NIM_MODIFY && Shell_NotifyIconW(NIM_ADD,&t));
        if(!slot.published) ok=false;
    }
    return ok;
}

int dpi=96;
void scheduleHealthCheck();
HWND options;
bool preview=false;
void hide();
void previewPanel();
void applyOpacity(const Preferences& style){
    SetLayeredWindowAttributes(panel,0,(BYTE)MulDiv(255,100-style.transparency*5,100),LWA_ALPHA);
}
COLORREF contrast(COLORREF bg){
    return 299*GetRValue(bg)+587*GetGValue(bg)+114*GetBValue(bg)>135000
        ?RGB(18,21,26):RGB(252,252,252);
}
COLORREF& choiceColor(UINT id){
    if(id==217) return draft.menuBg;
    if(id==216) return draft.settingsBg;
    if(id==215) return draft.background;
    return draft.colors[id-210];
}
#include "tray_visibility.h"
void updateApply(HWND dlg){
    HWND button=GetDlgItem(dlg,222);
    bool dirty=memcmp(&prefs,&draft,sizeof(prefs))!=0 ||
        trayVisibility::draftEnabled!=bool(trayVisibility::state.enabled);
    if(!dirty && GetFocus()==button) SendMessageW(dlg,WM_NEXTDLGCTL,(WPARAM)GetDlgItem(dlg,IDOK),TRUE);
    EnableWindow(button,dirty);
}
#include "settings_ui.h"
void showDraft(HWND dlg){
    ui::recolor(dlg);
    auto toggle=GetDlgItem(dlg,223);
    SetWindowLongPtrW(toggle,GWLP_USERDATA,trayVisibility::draftEnabled);
    SetWindowTextW(toggle,trayVisibility::draftEnabled?
        L"Показывать обе цифры рядом с часами при запуске, включено":
        L"Показывать обе цифры рядом с часами при запуске, выключено");
    for(int i=0;i<(int)_countof(menuOrder);i++)
        if(menuOrder[i]==draft.interval) SendDlgItemMessageW(dlg,201,CB_SETCURSEL,i,0);
    SendDlgItemMessageW(dlg,202,CB_SETCURSEL,draft.face,0);
    SendDlgItemMessageW(dlg,204,CB_SETCURSEL,draft.sizeIndex,0);
    SendDlgItemMessageW(dlg,205,CB_SETCURSEL,draft.weight,0);
    SendDlgItemMessageW(dlg,206,CB_SETCURSEL,draft.transparency,0);
    if(preview) previewPanel();
    updateApply(dlg);
    RedrawWindow(dlg,nullptr,nullptr,RDW_ERASE|RDW_INVALIDATE|RDW_ALLCHILDREN);
}
INT_PTR CALLBACK settingsProc(HWND dlg,UINT msg,WPARAM wp,LPARAM lp){
    if(msg==WM_INITDIALOG){
        trayVisibility::draftEnabled=trayVisibility::state.enabled!=0;
        options=dlg;draft=prefs;ui::init(dlg);
        const wchar_t* labels[]={L"15 секунд",L"30 секунд",L"1 минута",L"2 минуты",L"5 минут",L"10 минут",L"15 минут",L"Интеллектуальный",L"1 секунда"};
        static_assert(_countof(labels)==_countof(periods));
        for(auto idx:menuOrder) SendDlgItemMessageW(dlg,201,CB_ADDSTRING,0,(LPARAM)labels[idx]);
        for(auto s:faces) SendDlgItemMessageW(dlg,202,CB_ADDSTRING,0,(LPARAM)s);
        wchar_t text[40];
        for(auto scale:scales){
            swprintf(text,40,scale>120?L"%d %%  ·  без линий":L"%d %%",scale);
            SendDlgItemMessageW(dlg,204,CB_ADDSTRING,0,(LPARAM)text);
        }
        const wchar_t* names[]={L"Обычный",L"Полужирный",L"Жирный"};
        for(auto name:names) SendDlgItemMessageW(dlg,205,CB_ADDSTRING,0,(LPARAM)name);
        for(int i=0;i<=60;i+=5){
            swprintf(text,16,L"%d %%",i);
            SendDlgItemMessageW(dlg,206,CB_ADDSTRING,0,(LPARAM)text);
        }
        showDraft(dlg);return TRUE;
    }
    if(msg==WM_ERASEBKGND) return TRUE;
    if(msg==WM_PAINT || msg==WM_PRINTCLIENT){
        PAINTSTRUCT ps{};
        HDC dc=msg==WM_PAINT?BeginPaint(dlg,&ps):(HDC)wp;
        ui::background(dlg,dc);
        if(msg==WM_PAINT) EndPaint(dlg,&ps);
        return TRUE;
    }
    if(msg==WM_CTLCOLORLISTBOX){
        HDC dc=(HDC)wp;
        ui::Theme t;
        SetDCBrushColor(dc,t.field);SetBkColor(dc,t.field);SetTextColor(dc,t.ink);
        return (INT_PTR)GetStockObject(DC_BRUSH);
    }
    if(msg==WM_DRAWITEM && wp){ui::drawChoice(*(DRAWITEMSTRUCT*)lp);return TRUE;}
    if(msg==WM_DESTROY){if(preview) hide();options=nullptr;}
    if(msg==WM_CLOSE){DestroyWindow(dlg);return TRUE;}
    if(msg!=WM_COMMAND) return FALSE;
    int id=LOWORD(wp);
    if(id==IDCANCEL){DestroyWindow(dlg);return TRUE;}
    if(id==223){
        trayVisibility::draftEnabled=!trayVisibility::draftEnabled;
        showDraft(dlg);return TRUE;
    }
    if(id==221){if(preview) hide();else previewPanel();return TRUE;}
    if(id>=201 && id<=206 && id!=203 && HIWORD(wp)==CBN_SELCHANGE){
        int index=(int)SendDlgItemMessageW(dlg,id,CB_GETCURSEL,0,0);
        if(index<0) return TRUE;
        InvalidateRect((HWND)lp,nullptr,FALSE);
        if(id==201 && index<(int)_countof(menuOrder)) draft.interval=menuOrder[index];
        if(id==202) draft.face=index;
        if(id==204) draft.sizeIndex=index;
        if(id==205) draft.weight=index;
        if(id==206) draft.transparency=index;
        updateApply(dlg);
        if(preview) previewPanel();
        InvalidateRect(GetDlgItem(dlg,203),nullptr,FALSE);
        return TRUE;
    }
    if(id>=210 && id<=217){
        auto& selected=choiceColor(id);
        static COLORREF custom[16]{};
        CHOOSECOLORW picker{};picker.lStructSize=sizeof(picker);picker.hwndOwner=dlg;
        picker.rgbResult=selected;picker.lpCustColors=custom;
        picker.Flags=CC_FULLOPEN|CC_RGBINIT;
        if(ChooseColorW(&picker)){
            selected=picker.rgbResult;
            showDraft(dlg);
        }
        return TRUE;
    }
    if(id==220){draft=Preferences{};trayVisibility::draftEnabled=false;showDraft(dlg);return TRUE;}
    if(id==IDOK || id==222){
        if(RegSetKeyValueW(HKEY_CURRENT_USER,configKey,L"PreferencesV3",REG_BINARY,&draft,sizeof(draft))){
            MessageBoxW(dlg,L"Не удалось сохранить настройки.",L"Codex Meter",MB_ICONWARNING);
            return TRUE;
        }
        bool changed=prefs.interval!=draft.interval;
        bool toggle=trayVisibility::draftEnabled!=bool(trayVisibility::state.enabled);
        prefs=draft;
        applyOpacity(prefs);
        InterlockedExchange(&mode,prefs.interval);
        if(changed){SetEvent(refreshEvent);scheduleHealthCheck();}
        icons(NIM_MODIFY);InvalidateRect(panel,nullptr,FALSE);
        if(toggle && !trayVisibility::apply(trayVisibility::draftEnabled)){
            MessageBoxW(dlg,L"Windows не позволила изменить видимость значков. Откройте параметры панели задач и выберите значки вручную. Остальные настройки сохранены.",L"Codex Meter",MB_ICONWARNING);
            return TRUE;
        }
        if(id==IDOK) DestroyWindow(dlg);
        else updateApply(dlg);
        return TRUE;
    }
    return FALSE;
}
void openSettings(){
    if(!options) CreateDialogParamW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(101),nullptr,settingsProc,0);
    if(!options){MessageBoxW(nullptr,L"Не удалось открыть настройки.",L"Codex Meter",MB_ICONERROR);return;}
    ShowWindow(options,SW_RESTORE);SetForegroundWindow(options);
}
int px(int n){return MulDiv(n,dpi,96);}
constexpr int width=316,height=254;
// Resources belong to the UI thread and only live while the card is visible.
struct CardCache {
    HDC dc{};
    HBITMAP image{};
    HGDIOBJ original{};
    HFONT fonts[20]{};
    int scale=0,percent[2]{-2,-2};
    COLORREF colors[2]{};
    Preferences style{};
    wchar_t lines[3][128]{};
    void clear(){
        if(dc){SelectObject(dc,original);DeleteDC(dc);}
        if(image) DeleteObject(image);
        for(auto f:fonts) if(f) DeleteObject(f);
        *this=CardCache{};
    }
    bool prepare(HDC target,const Preferences& current){
        if(dc && scale==dpi && !memcmp(&style,&current,sizeof(style))) return true;
        clear();
        scale=dpi;style=current;
        dc=CreateCompatibleDC(target);
        image=CreateCompatibleBitmap(target,px(width),px(height));
        if(!dc || !image){clear();return false;}
        original=SelectObject(dc,image);
        return true;
    }
} card;
void invalidateBand(int y,int h){
    RECT r{0,px(y),px(width),px(y+h)};
    InvalidateRect(panel,&r,FALSE);
}
void draw(HDC dc){
    const auto& style=preview?draft:prefs;
    auto rect=[&](int x,int y,int w,int h,COLORREF color){
        RECT r{px(x),px(y),px(x+w),px(y+h)};
        SetDCBrushColor(dc,color);FillRect(dc,&r,(HBRUSH)GetStockObject(DC_BRUSH));
    };
    SetBkMode(dc,TRANSPARENT);
    auto label=[&](int y,const wchar_t* str,int size,int weight,COLORREF color,bool right=false){
        // Each of the six card text styles has a distinct size.
        auto& font=card.fonts[size];
        if(!font) font=CreateFontW(-px(size),0,0,0,weight,0,0,0,DEFAULT_CHARSET,0,0,CLEARTYPE_QUALITY,0,
            right && size==18 && style.face?faces[style.face]:L"Segoe UI");
        auto old=SelectObject(dc,font);
        RECT r{px(19),px(y),px(width-19),px(y+size+7)};
        SetTextColor(dc,color);
        DrawTextW(dc,str,-1,&r,DT_SINGLELINE|DT_VCENTER|DT_NOPREFIX|(right?DT_RIGHT:0));
        SelectObject(dc,old);
    };
    COLORREF bg=style.background;
    bool light=299*GetRValue(bg)+587*GetGValue(bg)+114*GetBValue(bg)>145000;
    COLORREF white=light?RGB(18,24,32):RGB(243,246,251);
    COLORREF grey=light?RGB(44,52,65):RGB(205,212,224);
    COLORREF track=light?RGB(165,174,183):RGB(65,75,91);
    if(card.percent[0]==-2){
        rect(0,0,width,height,bg);
        label(10,L"Codex",19,650,white);
        label(14,L"ОСТАТОК",11,600,grey,true);
        rect(19,46,278,1,track);
        rect(19,212,278,1,track);
    }
    wchar_t s[128];
    auto line=[&](int i,int y,int size){
        if(!wcscmp(card.lines[i],s)) return;
        wcscpy(card.lines[i],s);
        rect(19,y,278,size+7,bg);
        label(y,s,size,400,grey);
    };
    for(int i=0;i<2;i++){
        int y=56+i*81,v=value(i);
        auto color=tint(v,style);
        if(card.percent[i]!=v || card.colors[i]!=color){
            card.percent[i]=v;card.colors[i]=color;
            rect(19,y-2,278,25,bg);
            label(y,i?L"Неделя":L"5 часов",15,600,white);
            if(v>=0) swprintf(s,128,L"%d%%",v);else wcscpy(s,L"—");
            label(y-2,s,18,700,color,true);
            rect(19,y+30,278,5,track);
            if(v>0) rect(19,y+30,MulDiv(278,v,100),5,color);
        }
        auto reset=data.quota[i].reset;
        if(v>=0){
            tm local{};localtime_s(&local,&reset);
            int sec=(int)(reset-time(nullptr));
            if(sec<0) sec=0;
            wchar_t days[24]={};
            if(sec>=86400) swprintf(days,24,L"%d д ",sec/86400);
            swprintf(s,128,L"Сброс через %ls%02d:%02d:%02d  ·  %02d.%02d в %02d:%02d",
                days,sec/3600%24,sec/60%60,sec%60,local.tm_mday,local.tm_mon+1,local.tm_hour,local.tm_min);
        } else wcscpy(s,data.updated?L"Нет актуальных данных":failed?L"Нет данных":L"Получаю данные…");
        line(i,y+41,13);
    }
    if(data.updated){
        tm local{};localtime_s(&local,&data.updated);
        swprintf(s,128,L"%ls %02d:%02d:%02d",failed?L"Нет связи · Данные на":L"Обновлено в",local.tm_hour,local.tm_min,local.tm_sec);
    }else wcscpy(s,failed?L"Проверьте вход в Codex и подключение":L"Подключение к Codex…");
    line(2,222,12);
}

bool startup(bool toggle){
    const auto key=L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
    const auto name=L"CodexMeter";
    DWORD bytes=0;
    bool enabled=RegGetValueW(HKEY_CURRENT_USER,key,name,RRF_RT_REG_SZ,nullptr,nullptr,&bytes)==0;
    if(!toggle) return enabled;
    wchar_t cmd[MAX_PATH+4]=L"\"";
    GetModuleFileNameW(nullptr,cmd+1,MAX_PATH);wcscat(cmd,L"\"");
    LONG err=enabled?RegDeleteKeyValueW(HKEY_CURRENT_USER,key,name):
        RegSetKeyValueW(HKEY_CURRENT_USER,key,name,REG_SZ,cmd,(DWORD)(wcslen(cmd)+1)*sizeof(wchar_t));
    if(err) MessageBoxW(nullptr,L"Не удалось изменить автозапуск",L"Codex Meter",MB_ICONWARNING);
    return !err;
}
RECT anchor;
bool pinned=false, pending=false;
void hide(){
    KillTimer(panel,4);
    preview=false;
    applyOpacity(prefs);
    pinned=pending=false;KillTimer(panel,1);KillTimer(panel,2);ShowWindow(panel,SW_HIDE);
    card.clear();
}
void previewPanel(){
    preview=pinned=true;
    pending=false;KillTimer(panel,1);KillTimer(panel,2);
    RECT r;GetWindowRect(options,&r);
    MONITORINFO mon{sizeof(mon)};GetMonitorInfoW(MonitorFromWindow(options,MONITOR_DEFAULTTONEAREST),&mon);
    auto a=mon.rcWork;
    int x=r.right+px(8),y=(r.top+r.bottom-px(height))/2;
    if(x+px(width)>a.right) x=r.left-px(width+8);
    if(x<a.left) x=a.left;
    if(y+px(height)>a.bottom) y=a.bottom-px(height);
    if(y<a.top) y=a.top;
    applyOpacity(draft);
    SetWindowPos(panel,HWND_TOPMOST,x,y,px(width),px(height),SWP_NOACTIVATE|SWP_SHOWWINDOW);
    SetTimer(panel,4,1000,nullptr);
    InvalidateRect(panel,nullptr,FALSE);
}
void popup(){
    pending=false;
    KillTimer(panel,1);
    MONITORINFO m{sizeof(m)};
    GetMonitorInfoW(MonitorFromRect(&anchor,MONITOR_DEFAULTTONEAREST),&m);
    auto a=m.rcWork;
    int x=(anchor.left+anchor.right-px(width))/2,y=anchor.top-px(height+9);
    if(x+px(width+6)>a.right) x=a.right-px(width+6);
    if(x<a.left) x=a.left+px(6);
    if(y<a.top) y=anchor.bottom+px(9);
    SetWindowPos(panel,HWND_TOPMOST,x,y,px(width),px(height),SWP_NOACTIVATE|SWP_SHOWWINDOW);
    SetTimer(panel,4,1000,nullptr);
    if(!pinned) SetTimer(panel,2,100,nullptr);
    else KillTimer(panel,2);
    InvalidateRect(panel,nullptr,FALSE);
}
const wchar_t* menuLabels[]={L"",L"Обновить сейчас",L"Запускать вместе с Windows",L"Выход",L"Настройки…"};
void drawMenuRow(const DRAWITEMSTRUCT& row){
    HDC dc=row.hDC;
    RECT r=row.rcItem;
    int saved=SaveDC(dc);
    auto bg=prefs.menuBg;
    bool selected=row.itemState&ODS_SELECTED;
    if(selected){
        auto fg=contrast(bg);
        bg=RGB((4*GetRValue(bg)+GetRValue(fg))/5,(4*GetGValue(bg)+GetGValue(fg))/5,
               (4*GetBValue(bg)+GetBValue(fg))/5);
    }
    SetDCBrushColor(dc,bg);FillRect(dc,&r,(HBRUSH)GetStockObject(DC_BRUSH));
    SetTextColor(dc,contrast(bg));SetBkMode(dc,TRANSPARENT);
    if(row.itemState&ODS_CHECKED){
        RECT check=r;check.right=r.left+px(28);
        DrawTextW(dc,L"✓",1,&check,DT_SINGLELINE|DT_CENTER|DT_VCENTER);
    }
    r.left+=px(28);
    DrawTextW(dc,menuLabels[row.itemID],-1,&r,DT_SINGLELINE|DT_VCENTER|DT_NOPREFIX);
    RestoreDC(dc,saved);
}
int trayMenu(HWND hwnd,POINT p){
    HMENU menu=CreatePopupMenu();
    HBRUSH bg=CreateSolidBrush(prefs.menuBg);
    MENUINFO style{};style.cbSize=sizeof(style);style.fMask=MIM_BACKGROUND;style.hbrBack=bg;
    SetMenuInfo(menu,&style);
    const UINT order[]={1,4,2,0,3};
    for(UINT id:order){
        if(!id){AppendMenuW(menu,MF_SEPARATOR,0,nullptr);continue;}
        MENUITEMINFOW item{};item.cbSize=sizeof(item);
        item.fMask=MIIM_FTYPE|MIIM_STRING|MIIM_ID|MIIM_STATE;
        item.fType=MFT_OWNERDRAW;item.wID=id;
        item.dwTypeData=const_cast<wchar_t*>(menuLabels[id]);
        if(id==2 && startup(false)) item.fState=MFS_CHECKED;
        InsertMenuItemW(menu,GetMenuItemCount(menu),TRUE,&item);
    }
    SetForegroundWindow(hwnd);
    int choice=TrackPopupMenu(menu,TPM_RETURNCMD|TPM_RIGHTBUTTON,p.x,p.y,0,hwnd,nullptr);
    DestroyMenu(menu);DeleteObject(bg);PostMessageW(hwnd,WM_NULL,0,0);
    return choice;
}
// Arm one deadline for the next reset or overdue refresh, even while hidden.
void scheduleHealthCheck(){
    KillTimer(panel,3);
    time_t due=0;
    if(data.updated && !failed) due=data.updated+periods[prefs.interval]+41;
    for(auto& q:data.quota) if(q.reset && (!due || q.reset<due)) due=q.reset;
    if(!due) return;
    auto seconds=due-time(nullptr);
    SetTimer(panel,3,seconds<=0?1000:seconds>86400?86400000:(UINT)seconds*1000,nullptr);
}
void checkDeadlines(){
    auto now=time(nullptr);
    bool expired=false,changed=false;
    if(data.updated && now-data.updated>periods[prefs.interval]+40 && !failed){
        failed=true;changed=true;
    }
    for(auto& q:data.quota) if(q.reset && now>=q.reset){
        q={};expired=changed=true;
    }
    if(changed){icons(NIM_MODIFY);InvalidateRect(panel,nullptr,FALSE);}
    if(expired) SetEvent(refreshEvent);
    scheduleHealthCheck();
}
LRESULT CALLBACK proc(HWND hwnd,UINT msg,WPARAM wp,LPARAM lp){
    if(msg==restartMsg && restartMsg){
        icons(NIM_ADD);trayVisibility::retries=0;trayVisibility::onStart(hwnd);return 0;
    }
    switch(msg){
    case WM_MEASUREITEM:{
        auto& item=*(MEASUREITEMSTRUCT*)lp;
        if(item.CtlType!=ODT_MENU) break;
        item.itemWidth=px(254);item.itemHeight=px(34);
        return TRUE;
    }
    case WM_DRAWITEM:{
        auto& row=*(DRAWITEMSTRUCT*)lp;
        if(row.CtlType!=ODT_MENU || row.itemID>=_countof(menuLabels)) break;
        drawMenuRow(row);return TRUE;
    }
    case resultMsg:{
        bool statusChanged=failed!=(!wp);
        auto previous=data;
        failed=!wp;
        if(wp){
            Snapshot fresh=*(Snapshot*)lp;
            if(wp==2) for(int i=0;i<2;i++) if(fresh.quota[i].left<0) fresh.quota[i]=data.quota[i];
            // An already expired reply must not schedule an immediate retry loop.
            for(auto& q:fresh.quota) if(q.reset && q.reset<=fresh.updated) q={};
            data=fresh;
        }
        scheduleHealthCheck();
        icons(NIM_MODIFY);
        if(IsWindowVisible(hwnd)){
            for(int i=0;i<2;i++){
                auto& q=data.quota[i];
                if(statusChanged || previous.quota[i].left!=q.left ||
                   previous.quota[i].reset!=q.reset || !previous.updated)
                    invalidateBand(54+i*81,64);
            }
            if(statusChanged || previous.updated!=data.updated) invalidateBand(222,19);
        }
        return 0;
    }
    case WM_TIMECHANGE:checkDeadlines();InvalidateRect(hwnd,nullptr,FALSE);return 0;
    case WM_POWERBROADCAST:
        if(wp==PBT_APMRESUMEAUTOMATIC){checkDeadlines();SetEvent(refreshEvent);}
        return TRUE;
    case trayMsg:{
        POINT p;GetCursorPos(&p);
        if(lp==WM_RBUTTONUP){
            hide();
            int choice=trayMenu(hwnd,p);
            if(choice==1) SetEvent(refreshEvent);
            if(choice==2) startup(true);
            if(choice==3) DestroyWindow(hwnd);
            if(choice==4) openSettings();
        } else if(lp==WM_MOUSEMOVE || lp==WM_LBUTTONUP){
            NOTIFYICONIDENTIFIER id{};id.cbSize=sizeof(id);id.hWnd=hwnd;id.uID=(UINT)wp;
            if(FAILED(Shell_NotifyIconGetRect(&id,&anchor))) anchor={p.x-10,p.y-10,p.x+10,p.y+10};
            if(lp==WM_LBUTTONUP){
                if(pinned) hide();else{pinned=true;popup();}
            }else if(!IsWindowVisible(hwnd)){
                if(!pending) pending=SetTimer(hwnd,1,250,nullptr)!=0;
            }
        }
        return 0;
    }
    case WM_TIMER:{
        if(wp==5){trayVisibility::onStart(hwnd);return 0;}
        POINT p{};
        if(wp==1 || wp==2) GetCursorPos(&p);
        if(wp==1){
            pending=false;
            if(PtInRect(&anchor,p)) popup();else KillTimer(hwnd,1);
        } else if(wp==2 && !pinned){
            RECT r;GetWindowRect(hwnd,&r);InflateRect(&r,5,px(12));
            if(!PtInRect(&anchor,p) && !PtInRect(&r,p)) hide();
        } else if(wp==3) checkDeadlines();
        else if(wp==4 && IsWindowVisible(hwnd)){
            for(int i=0;i<2;i++) if(data.quota[i].reset) invalidateBand(97+81*i,20);
        }
        return 0;
    }
    case WM_LBUTTONUP:hide();return 0;
    case WM_DPICHANGED:dpi=LOWORD(wp);icons(NIM_MODIFY);if(preview) previewPanel();else if(IsWindowVisible(hwnd))popup();return 0;
    case WM_PAINT:{
        PAINTSTRUCT ps;auto dc=BeginPaint(hwnd,&ps);
        if(card.prepare(dc,preview?draft:prefs)){
            draw(card.dc);
            // BeginPaint clips the copy to the union of invalidated bands.
            BitBlt(dc,0,0,px(width),px(height),card.dc,0,0,SRCCOPY);
        }else{draw(dc);card.clear();}
        EndPaint(hwnd,&ps);return 0;
    }
    case WM_DESTROY:SetEvent(quitEvent);card.clear();icons(NIM_DELETE);PostQuitMessage(0);return 0;
    }
    return DefWindowProcW(hwnd,msg,wp,lp);
}

int WINAPI wWinMain(HINSTANCE app,HINSTANCE,LPWSTR args,int){
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    dpi=GetDpiForSystem();
    loadSettings();
    quitEvent=CreateEventW(nullptr,TRUE,FALSE,nullptr);
    refreshEvent=CreateEventW(nullptr,FALSE,FALSE,nullptr);
    if(!wcscmp(args,L"--check")){
        if(!checkStream()) return 15;
        if(!server.start()) return 11;
        if(!server.read(data)) return 12;
        if(!server.read(data)) return 13;
        return value(0)>=0 && value(1)>=0?0:14;
    }
    HANDLE mutex=CreateMutexW(nullptr,FALSE,L"Local\\CodexMeter_v1");
    if(!mutex || GetLastError()==ERROR_ALREADY_EXISTS) return 1;
    WNDCLASSW cls{};cls.hInstance=app;cls.lpszClassName=L"CodexMeterPanel";
    cls.lpfnWndProc=proc;cls.hCursor=LoadCursorW(nullptr,IDC_ARROW);
    RegisterClassW(&cls);restartMsg=RegisterWindowMessageW(L"TaskbarCreated");
    panel=CreateWindowExW(WS_EX_LAYERED|WS_EX_TOOLWINDOW|WS_EX_TOPMOST|WS_EX_NOACTIVATE,cls.lpszClassName,L"Codex Meter",
        WS_POPUP,0,0,px(width),px(height),nullptr,nullptr,app,nullptr);
    if(!panel) return 2;
    applyOpacity(prefs);
    DWORD round=2;DwmSetWindowAttribute(panel,33,&round,sizeof(round));
    trayVisibility::load();
    if(trayVisibility::state.enabled) trayVisibility::apply(true);
    if(!icons(NIM_ADD)){icons(NIM_DELETE);return 3;}
    trayVisibility::onStart(panel);
    HANDLE thread=CreateThread(nullptr,0,worker,nullptr,0,nullptr);
    if(!thread){icons(NIM_DELETE);return 4;}
    if(!wcscmp(args,L"--settings")) openSettings();
    MSG msg;
    while(GetMessageW(&msg,nullptr,0,0)>0){
        if(options && IsDialogMessageW(options,&msg)) continue;
        TranslateMessage(&msg);DispatchMessageW(&msg);
    }
    WaitForSingleObject(thread,3000);release(thread);release(mutex);
    return 0;
}

