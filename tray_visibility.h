#pragma once

// Windows 11 implementation detail. Only touch this executable's two UID entries.
namespace trayVisibility {
constexpr auto root=L"Control Panel\\NotifyIconSettings";
constexpr auto saved=L"Software\\CodexMeter\\TrayVisibility";
constexpr DWORD absent=2;
struct State {
    DWORD enabled=0;
    DWORD original[2]={absent,absent};
} state;
wchar_t path[MAX_PATH]{};
bool draftEnabled=false;
int retries=0;
struct Key {
    HKEY h=nullptr;
    ~Key(){if(h) RegCloseKey(h);}
};
void load(){
    DWORD n=GetModuleFileNameW(nullptr,path,MAX_PATH);
    if(!n || n>=MAX_PATH){path[0]=0;return;}
    State s;
    DWORD size=sizeof(s);
    if(!RegGetValueW(HKEY_CURRENT_USER,saved,path,RRF_RT_REG_BINARY,nullptr,&s,&size) &&
       size==sizeof(s) && s.enabled==1 && s.original[0]<=absent && s.original[1]<=absent) state=s;
}
bool find(Key (&keys)[2],DWORD (&values)[2]){
    Key parent;
    if(!path[0] || RegOpenKeyExW(HKEY_CURRENT_USER,root,0,KEY_READ,&parent.h)) return false;
    for(DWORD i=0;;i++){
        wchar_t name[256],exe[MAX_PATH]{};
        DWORD length=_countof(name);
        auto rc=RegEnumKeyExW(parent.h,i,name,&length,nullptr,nullptr,nullptr,nullptr);
        if(rc==ERROR_NO_MORE_ITEMS) break;
        if(rc) return false;
        DWORD bytes=sizeof(exe);
        if(RegGetValueW(parent.h,name,L"ExecutablePath",RRF_RT_REG_SZ|RRF_RT_REG_EXPAND_SZ,
                        nullptr,exe,&bytes) || _wcsicmp(exe,path)) continue;
        DWORD uid=0;bytes=sizeof(uid);
        if(RegGetValueW(parent.h,name,L"UID",RRF_RT_REG_DWORD,nullptr,&uid,&bytes) || uid<1 || uid>2) continue;
        auto& key=keys[uid-1];
        if(key.h || RegOpenKeyExW(parent.h,name,0,KEY_QUERY_VALUE|KEY_SET_VALUE,&key.h)) return false;
        bytes=sizeof(DWORD);
        rc=RegGetValueW(key.h,nullptr,L"IsPromoted",RRF_RT_REG_DWORD,nullptr,&values[uid-1],&bytes);
        if(rc==ERROR_FILE_NOT_FOUND) values[uid-1]=absent;
        else if(rc || values[uid-1]>1) return false;
    }
    return keys[0].h && keys[1].h;
}
bool write(HKEY key,DWORD v){
    if(v==absent){
        auto rc=RegDeleteValueW(key,L"IsPromoted");
        return rc==ERROR_SUCCESS || rc==ERROR_FILE_NOT_FOUND;
    }
    return !RegSetValueExW(key,L"IsPromoted",0,REG_DWORD,(const BYTE*)&v,sizeof(v));
}
bool apply(bool enable){
    if(!enable && !state.enabled) return true;
    Key keys[2];DWORD previous[2]{};
    if(!find(keys,previous)) return false;
    State next=state;
    if(enable && !state.enabled){
        next.enabled=1;
        for(int i=0;i<2;i++) next.original[i]=previous[i];
    }
    DWORD target[2]={1,1};
    if(!enable){
        for(int i=0;i<2;i++) target[i]=state.original[i];
        next=State{};
    }
    int i=0;
    for(;i<2;i++) if(previous[i]!=target[i] && !write(keys[i].h,target[i])) break;
    if(i==2 && (state.enabled==next.enabled ||
       !RegSetKeyValueW(HKEY_CURRENT_USER,saved,path,REG_BINARY,&next,sizeof(next)))){
        state=next;
        return true;
    }
    while(i>0){
        --i;
        if(previous[i]!=target[i]) write(keys[i].h,previous[i]);
    }
    return false;
}
void onStart(HWND window){
    KillTimer(window,5);
    if(!state.enabled) return;
    if(!apply(true) && retries++<4) SetTimer(window,5,1200,nullptr);
}
}
