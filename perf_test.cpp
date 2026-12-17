// Build with -DBASELINE to compare against .cache/baseline.cpp.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>
#include <time.h>
#include <stdio.h>
static time_t clockNow=1800000000;
static time_t simulatedTime(time_t*){return clockNow;}
static unsigned sends,labels,paints;
static unsigned long long fingerprint;
static BOOL shellStub(DWORD act,NOTIFYICONDATAW* t){
    if(act!=NIM_DELETE && !t->hIcon) ExitProcess(32);
    ++sends;
    return TRUE;
}
static int countLabel(HDC d,LPCWSTR s,int n,LPRECT r,UINT f){
    ++labels;return DrawTextW(d,s,n,r,f);
}
static bool capture=false;
static BOOL copyFrame(HDC dst,int x,int y,int w,int h,HDC src,int sx,int sy,DWORD op){
    ++paints;
    if(capture){
        // Hash every pixel of a few complete frames, after flushing GDI.
        GdiFlush();
        BITMAPINFO b{};auto& m=b.bmiHeader;m.biSize=sizeof(m);
        m.biWidth=316;m.biHeight=-254;m.biPlanes=1;m.biBitCount=32;
        void* bits=nullptr;
        auto map=CreateDIBSection(nullptr,&b,DIB_RGB_COLORS,&bits,nullptr,0);
        auto dc=CreateCompatibleDC(src);auto old=SelectObject(dc,map);
        BitBlt(dc,0,0,316,254,src,0,0,SRCCOPY);GdiFlush();
        for(int i=0;i<316*254;i++) fingerprint=(fingerprint^(((DWORD*)bits)[i]&0xffffff))*1099511628211ULL;
        SelectObject(dc,old);DeleteDC(dc);DeleteObject(map);
    }
    return BitBlt(dst,x,y,w,h,src,sx,sy,op);
}
#define time simulatedTime
#define Shell_NotifyIconW shellStub
#define DrawTextW countLabel
#define BitBlt copyFrame
#define wWinMain meterEntry
#ifdef BASELINE
#include ".cache/baseline.cpp"
#else
#include "meter.cpp"
#endif
#undef wWinMain
#undef time
#undef Shell_NotifyIconW
#undef DrawTextW
#undef BitBlt

int WINAPI wWinMain(HINSTANCE app,HINSTANCE,LPWSTR,int){
    auto f=fopen(".cache/perf.txt","w");
    if(!f)return 2;
    dpi=96;loadSettings();
    prefs.face=9;prefs.sizeIndex=7;prefs.weight=2;
    prefs.interval=smart;mode=smart;
    WNDCLASSW cls{};cls.hInstance=app;cls.lpszClassName=L"BenchMeter";cls.lpfnWndProc=proc;
    RegisterClassW(&cls);
    restartMsg=RegisterWindowMessageW(L"TaskbarCreated");
    panel=CreateWindowExW(WS_EX_TOOLWINDOW,cls.lpszClassName,L"",WS_POPUP,-30000,-30000,316,254,nullptr,nullptr,app,nullptr);
    if(!panel)return 3;
    quitEvent=CreateEventW(nullptr,TRUE,FALSE,nullptr);
    refreshEvent=CreateEventW(nullptr,FALSE,FALSE,nullptr);
    LARGE_INTEGER freq,a,b;QueryPerformanceFrequency(&freq);
    for(int test=0;test<3;test++){
        ShowWindow(panel,test?SW_SHOWNOACTIVATE:SW_HIDE);
        for(int trial=0;trial<5;trial++){
            sends=labels=paints=0;
            QueryPerformanceCounter(&a);
            for(int j=0;j<8;j++){
                clockNow=1800000000;
                Snapshot s;
                s.quota[0]={61,clockNow+12450};
                s.quota[1]={12,clockNow+240500};
                for(int t=0;t<60;t++,clockNow++){
                    if(t==30 && test!=2) s.quota[0].left--;
                    if(test!=2 || t==0){
                        s.updated=clockNow;
                        SendMessageW(panel,resultMsg,1,(LPARAM)&s);
                    }
                    if(test){
                        SendMessageW(panel,WM_TIMER,4,0);
                        UpdateWindow(panel);
                    }
                }
            }
            GdiFlush();QueryPerformanceCounter(&b);
            fprintf(f,"%d %d %.3f %u %u %u %lu\n",test,trial,
                1000.*(b.QuadPart-a.QuadPart)/freq.QuadPart/8,sends,labels,paints,GetGuiResources(GetCurrentProcess(),GR_GDIOBJECTS));
        }
    }
    capture=true;
    for(int i=0;i<10;i++){
        Snapshot s=data;s.updated=++clockNow;
        if(i==2)s.quota[0].left=9;
        if(i==5)s.quota[1].left=90;
        if(i==7) s.quota[0].reset=0;
        SendMessageW(panel,resultMsg,i!=4,(LPARAM)&s);
        SendMessageW(panel,WM_TIMER,4,0);
        UpdateWindow(panel);
    }
    fprintf(f,"hash %llu\n",fingerprint);
#ifndef BASELINE
    capture=false;
    sends=0;
    SendMessageW(panel,restartMsg,0,0);
    if(sends!=2)return 40;
    icons(NIM_MODIFY);
    if(sends!=2)return 41;
    Snapshot fresh=data;
    fresh.quota[0]={33,clockNow+5};
    SendMessageW(panel,resultMsg,1,(LPARAM)&fresh);
    if(sends!=3)return 42;
    clockNow+=5;
    checkDeadlines();
    if(value(0)!=-1 || value(1)!=90 || WaitForSingleObject(refreshEvent,0)!=WAIT_OBJECT_0)return 43;
    clockNow+=120;checkDeadlines();
    if(!failed)return 44;
    fresh.updated=clockNow;fresh.quota[0]={100,clockNow+18000};
    SendMessageW(panel,resultMsg,1,(LPARAM)&fresh);
    if(failed || value(0)!=100)return 45;
    Snapshot partial;partial.updated=clockNow;partial.quota[1]={89,clockNow+72000};
    SendMessageW(panel,resultMsg,2,(LPARAM)&partial);
    if(value(0)!=100 || value(1)!=89)return 46;
    hide();
    auto objects=GetGuiResources(GetCurrentProcess(),GR_GDIOBJECTS);
    for(int k=0;k<100;k++){
        ShowWindow(panel,SW_SHOWNOACTIVATE);
        InvalidateRect(panel,nullptr,FALSE);UpdateWindow(panel);
        if(!card.dc)return 47;
        hide();
        if(card.dc)return 48;
    }
    if(GetGuiResources(GetCurrentProcess(),GR_GDIOBJECTS)>objects)return 49;
    fprintf(f,"restart, cache, reset, stale, recovery, partial, 100 open/close cycles OK\n");
#endif
    fclose(f);DestroyWindow(panel);return 0;
}
