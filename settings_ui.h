// Dialog geometry uses the same dialog units as settings.rc.
namespace ui {
COLORREF mix(COLORREF a,COLORREF b,int amount){
    auto part=[=](int x,int y){return (x*(100-amount)+y*amount)/100;};
    return RGB(part(GetRValue(a),GetRValue(b)),part(GetGValue(a),GetGValue(b)),part(GetBValue(a),GetBValue(b)));
}
struct Theme {
    COLORREF bg=draft.settingsBg;
    bool dark=contrast(bg)==RGB(252,252,252);
    COLORREF card=dark?mix(bg,RGB(180,198,226),12):mix(bg,RGB(255,255,255),70);
    COLORREF ink=contrast(card);
    COLORREF secondary=mix(card,ink,79);
    COLORREF stroke=mix(card,ink,15);
    COLORREF field=dark?mix(card,ink,6):RGB(255,255,255);
    COLORREF accent=dark?RGB(101,229,199):RGB(0,104,89);
};
int dip(int v){return MulDiv(v,GetDpiForWindow(options),96);}
RECT box(int x,int y,int w,int h){
    RECT r{x,y,x+w,y+h};MapDialogRect(options,&r);return r;
}
void fill(HDC dc,RECT r,COLORREF c){
    SetDCBrushColor(dc,c);FillRect(dc,&r,(HBRUSH)GetStockObject(DC_BRUSH));
}
void rounded(HDC dc,RECT r,COLORREF c,COLORREF border,int radius=7){
    auto brush=SelectObject(dc,GetStockObject(DC_BRUSH));
    auto pen=SelectObject(dc,GetStockObject(DC_PEN));
    SetDCBrushColor(dc,c);SetDCPenColor(dc,border);
    RoundRect(dc,r.left,r.top,r.right,r.bottom,dip(radius*2),dip(radius*2));
    SelectObject(dc,pen);SelectObject(dc,brush);
}
void text(HDC dc,RECT r,const wchar_t* s,COLORREF c,int size=14,int weight=400,
          UINT align=DT_LEFT,const wchar_t* family=L"Segoe UI"){
    auto font=CreateFontW(-dip(size),0,0,0,weight,0,0,0,DEFAULT_CHARSET,0,0,CLEARTYPE_QUALITY,0,family);
    auto old=SelectObject(dc,font);
    SetBkMode(dc,TRANSPARENT);SetTextColor(dc,c);
    DrawTextW(dc,s,-1,&r,DT_SINGLELINE|DT_VCENTER|DT_NOPREFIX|DT_END_ELLIPSIS|align);
    SelectObject(dc,old);DeleteObject(font);
}
void background(HWND dlg,HDC dc){
    Theme t;
    RECT bounds;GetClientRect(dlg,&bounds);
    fill(dc,bounds,t.bg);
    auto title=contrast(t.bg);
    COLORREF brand=t.dark?RGB(101,229,199):RGB(0,104,89);
    RECT logo=box(14,12,20,19);
    rounded(dc,logo,brand,brand,9);
    for(int i=0;i<3;i++){
        int h=dip(8+i*5),x=(logo.left+logo.right)/2+dip(6*(i-1))-dip(2);
        RECT bar{x,logo.bottom-dip(9)-h,x+dip(4),logo.bottom-dip(9)};
        rounded(dc,bar,contrast(brand),contrast(brand),2);
    }
    text(dc,box(41,8,140,26),L"Настройки",title,23,650);
    text(dc,box(210,11,85,21),L"Обновление",mix(t.bg,title,76),14,400,DT_RIGHT);
    auto section=[&](int x,int y,int h,const wchar_t* icon,const wchar_t* label,int w){
        rounded(dc,box(x,y,205,h),t.card,mix(t.card,t.ink,8),14);
        text(dc,box(x+10,y+5,15,20),icon,t.accent,16,400,DT_CENTER,L"Segoe MDL2 Assets");
        text(dc,box(x+30,y+5,w,20),label,t.ink,16,600);
    };
    section(14,43,157,L"\uE8D2",L"Цифры в трее",164);
    section(231,43,157,L"\uE790",L"Цвета лимитов",164);
    section(14,204,82,L"\uE8A7",L"Карточка",90);
    section(231,204,82,L"\uE771",L"Интерфейс",164);
    auto label=[&](int x,int y,int w,const wchar_t* s){text(dc,box(x,y,w,20),s,t.secondary);};
    label(26,77,73,L"Шрифт");label(26,103,73,L"Размер");label(26,129,73,L"Жирность");
    const wchar_t* ranges[]={L"51–100 %",L"21–50 %",L"11–20 %",L"0–10 %",L"Нет свежих данных"};
    for(int i=0;i<5;i++) label(243,75+24*i,85,ranges[i]);
    label(26,233,84,L"Фон");label(26,258,84,L"Прозрачность");
    label(243,233,85,L"Окно настроек");label(243,258,85,L"Меню в трее");
}
void recolor(HWND dlg){
    Theme t;
    BOOL dark=t.dark;
    DwmSetWindowAttribute(dlg,20,&dark,sizeof(dark));
    DwmSetWindowAttribute(dlg,35,&t.bg,sizeof(t.bg));
    COLORREF caption=contrast(t.bg);
    DwmSetWindowAttribute(dlg,36,&caption,sizeof(caption));
}
HWND hover;
void drawChoice(DRAWITEMSTRUCT& item){
    Theme t;
    HDC dc=item.hDC;RECT r=item.rcItem;
    UINT id=item.CtlID;
    if(item.CtlType==ODT_COMBOBOX){
        if(item.itemID==(UINT)-1) return;
        bool selected=item.itemState&ODS_SELECTED;
        fill(dc,r,selected?mix(t.field,t.accent,25):t.field);
        wchar_t s[128]={};
        SendMessageW(item.hwndItem,CB_GETLBTEXT,item.itemID,(LPARAM)s);
        r.left+=dip(10);
        if(id==202 && (item.itemState&ODS_COMBOBOXEDIT)==0 && item.itemID<_countof(faces)){
            Preferences example=draft;
            example.face=item.itemID;
            auto icon=numberIcon(0,78,example);
            int n=GetSystemMetrics(SM_CXSMICON);
            int x=r.right-dip(46),y=(r.top+r.bottom-n)/2;
            RECT tile{x-dip(6),y-dip(3),x+n+dip(6),y+n+dip(3)};
            rounded(dc,tile,RGB(20,25,32),RGB(20,25,32),4);
            if(icon){
                DrawIconEx(dc,x,y,icon,n,n,0,nullptr,DI_NORMAL);
                DestroyIcon(icon);
            }
            r.right=x-dip(12);
        }
        text(dc,r,s,t.ink);
        return;
    }
    bool footer=id==220 || id==222 || id==IDOK || id==IDCANCEL;
    auto base=footer?t.bg:t.card;
    fill(dc,r,base);
    if(id==223){
        fill(dc,r,t.bg);
        bool on=GetWindowLongPtrW(item.hwndItem,GWLP_USERDATA)!=0;
        rounded(dc,r,t.card,hover==item.hwndItem || (item.itemState&ODS_FOCUS)?t.accent:t.stroke,12);
        r.left+=dip(20);
        text(dc,r,L"Показывать обе цифры рядом с часами при запуске",t.ink,14,500);
        int cy=r.bottom/2,x=r.right-dip(67);
        text(dc,{x-dip(184),0,x-dip(14),r.bottom},L"Экспериментально",t.secondary,12,400,DT_RIGHT);
        COLORREF bg=on?t.accent:t.stroke;
        rounded(dc,{x,cy-dip(11),x+dip(44),cy+dip(11)},bg,bg,11);
        int cx=x+dip(on?33:11);
        rounded(dc,{cx-dip(8),cy-dip(8),cx+dip(8),cy+dip(8)},contrast(bg),contrast(bg),8);
        return;
    }
    if(id==203){
        COLORREF bg=t.dark?mix(t.card,0,50):RGB(25,30,40);
        rounded(dc,r,bg,bg,9);
        int samples[]={100,75,38,14,8,-1};
        int n=GetSystemMetrics(SM_CXSMICON);
        for(int i=0;i<6;i++){
            HICON ico=numberIcon(i%2,samples[i],draft);
            DrawIconEx(dc,r.right*(2*i+1)/12-n/2,(r.bottom-n)/2,ico,n,n,0,nullptr,DI_NORMAL);
            DestroyIcon(ico);
        }
        return;
    }
    bool focused=item.itemState&ODS_FOCUS, disabled=item.itemState&ODS_DISABLED;
    bool hot=!disabled && hover==item.hwndItem;
    bool link=id==220 || id==221;
    auto bg=id==IDOK?t.accent:link?base:t.field;
    auto fg=link?(id==220?mix(base,contrast(base),80):t.accent):contrast(bg);
    if(disabled) fg=mix(bg,fg,42);
    if(hot || item.itemState&ODS_SELECTED) bg=mix(bg,fg,(item.itemState&ODS_SELECTED)?19:10);
    auto edge=focused?fg:hot?t.accent:(id==IDOK||link)?bg:t.stroke;
    rounded(dc,r,bg,edge);
    wchar_t s[128];
    if(id>=210 && id<=217){
        auto c=choiceColor(id);
        int cy=r.bottom/2,sz=dip(9);
        RECT swatch{dip(12),cy-sz,dip(12)+2*sz,cy+sz};
        rounded(dc,swatch,c,mix(c,fg,15),5);
        swprintf(s,128,L"#%02X%02X%02X",GetRValue(c),GetGValue(c),GetBValue(c));
        r.left=dip(41);
        text(dc,r,s,fg,14,400,DT_LEFT,L"Consolas");
        text(dc,{r.right-dip(30),0,r.right-dip(6),r.bottom},L"\uE70F",mix(bg,fg,63),12,400,DT_CENTER,L"Segoe MDL2 Assets");
    }else{
        GetWindowTextW(item.hwndItem,s,128);
        text(dc,r,s,fg,14,id==IDOK?650:500,DT_CENTER);
    }
}
LRESULT CALLBACK control(HWND hwnd,UINT msg,WPARAM wp,LPARAM lp,UINT_PTR id,DWORD_PTR){
    if(msg==WM_MOUSEMOVE && hover!=hwnd){
        TRACKMOUSEEVENT track{sizeof(track),TME_LEAVE,hwnd,0};TrackMouseEvent(&track);
        hover=hwnd;InvalidateRect(hwnd,nullptr,FALSE);
    }
    if(msg==WM_MOUSELEAVE || msg==WM_NCDESTROY){
        if(hover==hwnd) hover=nullptr;
        if(msg==WM_MOUSELEAVE) InvalidateRect(hwnd,nullptr,FALSE);
    }
    if(id>=201 && id<=206 && id!=203 && (msg==WM_PAINT || msg==WM_PRINTCLIENT)){
        PAINTSTRUCT ps{};
        HDC dc=msg==WM_PAINT?BeginPaint(hwnd,&ps):(HDC)wp;
        Theme t;RECT r;GetClientRect(hwnd,&r);
        fill(dc,r,id==201?t.bg:t.card);
        rounded(dc,r,t.field,GetFocus()==hwnd||hover==hwnd?t.accent:t.stroke);
        wchar_t s[128]={};
        int index=(int)SendMessageW(hwnd,CB_GETCURSEL,0,0);
        if(index>=0) SendMessageW(hwnd,CB_GETLBTEXT,index,(LPARAM)s);
        int end=r.right;
        r.left+=dip(12);r.right-=dip(29);
        text(dc,r,s,t.ink);
        text(dc,{end-dip(31),0,end-dip(5),r.bottom},L"\uE70D",t.secondary,12,400,DT_CENTER,L"Segoe MDL2 Assets");
        if(msg==WM_PAINT) EndPaint(hwnd,&ps);
        return 0;
    }
    auto result=DefSubclassProc(hwnd,msg,wp,lp);
    if(msg==WM_SETFOCUS || msg==WM_KILLFOCUS || msg==CB_SETCURSEL || msg==WM_LBUTTONUP)
        InvalidateRect(hwnd,nullptr,FALSE);
    return result;
}
void init(HWND dlg){
    for(HWND h=GetWindow(dlg,GW_CHILD);h;h=GetWindow(h,GW_HWNDNEXT)){
        int id=GetDlgCtrlID(h);
        SetWindowSubclass(h,control,id,0);
        if(id>=201 && id<=206 && id!=203){
            if(id==202) SendMessageW(h,CB_SETDROPPEDWIDTH,dip(269),0);
            SendMessageW(h,CB_SETITEMHEIGHT,0,dip(30));
            SendMessageW(h,CB_SETITEMHEIGHT,(WPARAM)-1,dip(31));
        }
    }
}
} // namespace ui

