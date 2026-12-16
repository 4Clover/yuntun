#pragma once
// Lightweight native popup UI: allocated only while a menu/dialog is open.
constexpr COLORREF UI_BG = RGB(40, 40, 40), UI_TEXT = RGB(238, 238, 238);
constexpr COLORREF UI_MUTED = RGB(172, 172, 172), UI_HOVER = RGB(62, 62, 62);
constexpr COLORREF UI_INPUT = RGB(58, 58, 58), UI_LINE = RGB(74, 74, 74);

void UIRound(HDC dc, RECT r, int radius, COLORREF fill, COLORREF border = CLR_INVALID) {
    auto oldBrush = SelectObject(dc, GetStockObject(DC_BRUSH));
    SetDCBrushColor(dc, fill);
    HPEN pen = border == CLR_INVALID ? nullptr : CreatePen(PS_SOLID, 1, border);
    auto oldPen = SelectObject(dc, pen ? pen : GetStockObject(NULL_PEN));
    RoundRect(dc, r.left, r.top, r.right, r.bottom, radius * 2, radius * 2);
    SelectObject(dc, oldPen); SelectObject(dc, oldBrush); if (pen) DeleteObject(pen);
}
HFONT UIFont(int pixels, bool strong = false) {
    return CreateFontW(-pixels, 0, 0, 0, strong ? FW_SEMIBOLD : FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Microsoft YaHei");
}
void UIText(HDC dc, HFONT font, const std::wstring& text, RECT r, COLORREF color, UINT align = DT_LEFT) {
    auto previous = SelectObject(dc, font); SetBkMode(dc, TRANSPARENT); SetTextColor(dc, color);
    DrawTextW(dc, text.c_str(), -1, &r, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | align);
    SelectObject(dc, previous);
}
void UIRoundedWindow(HWND h, int radius) {
    RECT r{}; GetWindowRect(h, &r);
    auto region = CreateRoundRectRgn(0, 0, r.right-r.left+1, r.bottom-r.top+1, radius*2, radius*2);
    if (region && !SetWindowRgn(h, region, TRUE)) DeleteObject(region);
    int corner = 2; DwmSetWindowAttribute(h, 33, &corner, sizeof(corner));
}
struct UIMenuItem {
    int command;
    std::wstring text, detail;
    bool checked = false;
    int icon = 0;
};
struct UIMenuState {
    std::vector<UIMenuItem> items;
    HFONT font = nullptr, detailFont = nullptr;
    HMENU menu = nullptr;
    HBRUSH backgroundBrush = nullptr;
    int dpi = 96;
    int D(int n) const { return MulDiv(n, dpi, 96); }
    ~UIMenuState() {
        if(menu)DestroyMenu(menu);
        if(backgroundBrush)DeleteObject(backgroundBrush);
        if(font)DeleteObject(font);
        if(detailFont)DeleteObject(detailFont);
    }
    void Icon(HDC target, int icon, int x, int y, COLORREF background) {
        if(!icon)return;
        // Supersample these small native vector paths only while the menu paints.
        // Explicit curves avoid Arc's direction-dependent, truncated symbols.
        int size=D(18),edge=size*4;
        Surface glyph(edge,edge);HDC dc=glyph.dc;Fill(dc,{0,0,edge,edge},background);
        auto p=[&](double n){return int(std::lround(n*edge/18.0));};
        LOGBRUSH brush{BS_SOLID,UI_TEXT,0};
        HPEN pen=ExtCreatePen(PS_GEOMETRIC|PS_SOLID|PS_ENDCAP_ROUND|PS_JOIN_ROUND,p(1.35),&brush,0,nullptr);
        auto oldPen=SelectObject(dc,pen);auto oldBrush=SelectObject(dc,GetStockObject(NULL_BRUSH));
        auto move=[&](double a,double b){MoveToEx(dc,p(a),p(b),nullptr);};
        auto line=[&](double a,double b){LineTo(dc,p(a),p(b));};
        auto curve=[&](double a,double b,double c,double d,double e,double f){POINT pts[]={{p(a),p(b)},{p(c),p(d)},{p(e),p(f)}};PolyBezierTo(dc,pts,3);};
        auto box=[&](double left,double top,double right,double bottom,double radius){
            double k=radius*.55228475;
            move(left+radius,top);line(right-radius,top);curve(right-radius+k,top,right,top+radius-k,right,top+radius);
            line(right,bottom-radius);curve(right,bottom-radius+k,right-radius+k,bottom,right-radius,bottom);
            line(left+radius,bottom);curve(left+radius-k,bottom,left,bottom-radius+k,left,bottom-radius);
            line(left,top+radius);curve(left,top+radius-k,left+radius-k,top,left+radius,top);CloseFigure(dc);
        };
        auto circle=[&]{move(9,2);curve(12.866,2,16,5.134,16,9);curve(16,12.866,12.866,16,9,16);curve(5.134,16,2,12.866,2,9);curve(2,5.134,5.134,2,9,2);CloseFigure(dc);};
        BeginPath(dc);
        switch(icon){
        case 1: // Move to the screen center.
            move(6,2);line(2,2);line(2,6);move(12,2);line(16,2);line(16,6);
            move(2,12);line(2,16);line(6,16);move(12,16);line(16,16);line(16,12);
            move(6,9);line(12,9);move(9,6);line(9,12);break;
        case 2: // Horizontal and vertical alignment guides.
            move(9,1.5);line(9,4);move(9,6);line(9,12);move(9,14);line(9,16.5);
            move(1.5,9);line(4,9);move(6,9);line(12,9);move(14,9);line(16.5,9);break;
        case 3: // Pin above other windows.
            move(5,2);line(13,2);move(6,2);line(6,7);line(3.5,10.5);line(14.5,10.5);line(12,7);line(12,2);
            move(9,10.5);line(9,16.5);break;
        case 4: box(2,2,16,16,4);break;
        case 5: // Half-filled circle for opacity.
            circle();move(9,2);line(9,16);break;
        case 6: // Refresh: two complete opposing arrows.
            move(3.2,6);curve(4.1,3.1,7,1.5,10,2.1);curve(12.5,2.5,14.3,4,15,6.5);
            move(15,2.7);line(15,6.5);line(11.2,6.5);
            move(14.8,12);curve(13.9,14.9,11,16.5,8,15.9);curve(5.5,15.5,3.7,14,3,11.5);
            move(3,15.3);line(3,11.5);line(6.8,11.5);break;
        case 7: // Restore the square's position and dimensions.
            box(6,6,16,16,1.5);move(6,2);line(2,2);line(2,6);move(2,2);line(7,7);break;
        case 8: // Help: question mark enclosed in a circle.
            circle();move(6.8,6.1);curve(6.8,3.9,11.5,3.9,11.5,6.3);
            curve(11.5,8.2,9,8.1,9,10.3);move(9,12.9);line(9,13.05);break;
        case 9: // Exit through a door.
            move(7,2);line(2,2);line(2,16);line(7,16);move(7,9);line(16,9);move(12.5,5.5);line(16,9);line(12.5,12.5);break;
        case 10: // Startup: power symbol with a deliberate gap at the top.
            move(4.8,3.5);curve(.2,7.1,2.6,16,9,16);curve(15.4,16,17.8,7.1,13.2,3.5);
            move(9,1.5);line(9,8);break;
        case 11: case 12: // Closed and open padlocks share the same body.
            box(3.3,8,14.7,16,1.7);move(5.5,8);line(5.5,5.5);
            curve(5.5,.9,12.5,.9,12.5,5.5);if(icon==11)line(12.5,8);
            move(9,10.8);line(9,13.2);break;
        case 13: // A small highlight on a tilted card.
            move(3,5);line(12,2);line(16,13);line(7,16);CloseFigure(dc);
            move(5,1);line(5,5);move(3,3);line(7,3);break;
        }
        EndPath(dc);StrokePath(dc);
        if(icon==5){
            BeginPath(dc);move(9,2);curve(5.134,2,2,5.134,2,9);curve(2,12.866,5.134,16,9,16);CloseFigure(dc);EndPath(dc);
            auto fill=CreateSolidBrush(UI_TEXT);auto previous=SelectObject(dc,fill);FillPath(dc);SelectObject(dc,previous);DeleteObject(fill);
        }
        SelectObject(dc,oldBrush);SelectObject(dc,oldPen);DeleteObject(pen);
        int previousMode=SetStretchBltMode(target,HALFTONE);POINT previousOrigin{};SetBrushOrgEx(target,0,0,&previousOrigin);
        StretchBlt(target,x,y,size,size,dc,0,0,edge,edge,SRCCOPY);
        SetStretchBltMode(target,previousMode);SetBrushOrgEx(target,previousOrigin.x,previousOrigin.y,nullptr);
    }
    void Draw(const DRAWITEMSTRUCT& draw) {
        auto& item=*reinterpret_cast<const UIMenuItem*>(draw.itemData);
        auto r=draw.rcItem;HDC dc=draw.hDC;
        int saved=SaveDC(dc);IntersectClipRect(dc,r.left,r.top,r.right,r.bottom);
        Fill(dc,r,UI_BG);
        if(!item.command){
            int y=(r.top+r.bottom)/2;
            Fill(dc,{r.left+D(13),y,r.right-D(13),y+1},RGB(68,68,68));
        }else{
            bool selected=(draw.itemState&ODS_SELECTED)!=0;
            RECT hover{r.left+D(4),r.top+D(1),r.right-D(4),r.bottom-D(1)};
            if(selected)UIRound(dc,hover,D(7),UI_HOVER);
            Icon(dc,item.icon,r.left+D(15),r.top+(r.bottom-r.top-D(18))/2,selected?UI_HOVER:UI_BG);
            UIText(dc,font,item.text,{r.left+D(44),r.top,r.right-D(56),r.bottom},UI_TEXT);
            if(!item.detail.empty())UIText(dc,detailFont,item.detail,{r.right-D(68),r.top,r.right-D(14),r.bottom},UI_MUTED,DT_RIGHT);
            if(item.checked){
                auto pen=CreatePen(PS_SOLID,D(2),UI_TEXT);auto old=SelectObject(dc,pen);
                int y=(r.top+r.bottom)/2;MoveToEx(dc,r.right-D(26),y,nullptr);LineTo(dc,r.right-D(22),y+D(4));LineTo(dc,r.right-D(15),y-D(4));SelectObject(dc,old);DeleteObject(pen);
            }
        }
        RestoreDC(dc,saved);
    }
};
LRESULT CALLBACK UIMenuOwnerProc(HWND h,UINT m,WPARAM w,LPARAM l) {
    auto s=reinterpret_cast<UIMenuState*>(GetWindowLongPtrW(h,GWLP_USERDATA));
    if(m==WM_NCCREATE){s=static_cast<UIMenuState*>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams);SetWindowLongPtrW(h,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(s));}
    if(!s)return DefWindowProcW(h,m,w,l);
    if(m==WM_MEASUREITEM){
        auto measure=reinterpret_cast<MEASUREITEMSTRUCT*>(l);
        if(measure->CtlType==ODT_MENU && measure->itemData){
            auto item=reinterpret_cast<const UIMenuItem*>(measure->itemData);
            measure->itemWidth=s->D(254);measure->itemHeight=s->D(item->command?40:13);return TRUE;
        }
    }else if(m==WM_DRAWITEM){
        auto draw=reinterpret_cast<DRAWITEMSTRUCT*>(l);
        if(draw->CtlType==ODT_MENU && draw->itemData){s->Draw(*draw);return TRUE;}
    }
    return DefWindowProcW(h,m,w,l);
}
LRESULT CALLBACK UINativeMenuAppearance(int code,WPARAM w,LPARAM l) {
    if(code>=0){
        auto message=reinterpret_cast<CWPSTRUCT*>(l);
        if(message->message==WM_WINDOWPOSCHANGED){
            wchar_t name[32]{};GetClassNameW(message->hwnd,name,32);
            if(wcscmp(name,L"#32768")==0){
                RECT r{};GetWindowRect(message->hwnd,&r);
                auto size=ULONG_PTR(MAKELONG(r.right-r.left,r.bottom-r.top));
                if(size && reinterpret_cast<ULONG_PTR>(GetPropW(message->hwnd,L"Yuntun.MenuSize"))!=size){
                    SetPropW(message->hwnd,L"Yuntun.MenuSize",reinterpret_cast<HANDLE>(size));
                    UIRoundedWindow(message->hwnd,MulDiv(10,GetDpiForWindow(message->hwnd),96));
                    BOOL dark=TRUE;DwmSetWindowAttribute(message->hwnd,20,&dark,sizeof(dark));
                }
            }
        }
    }
    return CallNextHookEx(nullptr,code,w,l);
}
int ShowModernMenu(HWND owner,POINT anchor,std::vector<UIMenuItem> items) {
    static thread_local bool active=false;
    if(active)return 0;
    struct Guard{bool& flag;Guard(bool& f):flag(f){flag=true;}~Guard(){flag=false;}} guard(active);
    UIMenuState s;s.items=std::move(items);
    WNDCLASSW cls{};cls.lpfnWndProc=UIMenuOwnerProc;cls.hInstance=GetModuleHandleW(nullptr);cls.lpszClassName=L"Yuntun.NativeMenuOwner";RegisterClassW(&cls);
    // A hidden, unowned command sink keeps foreground handling away from the album.
    // The visible menu and its input loop are created and managed by Windows.
    HWND sink=CreateWindowExW(WS_EX_TOOLWINDOW,cls.lpszClassName,L"",WS_POPUP,anchor.x,anchor.y,1,1,nullptr,nullptr,cls.hInstance,&s);
    if(!sink)return 0;
    struct WindowGuard{HWND hwnd;~WindowGuard(){if(IsWindow(hwnd))DestroyWindow(hwnd);}} windowGuard{sink};
    s.dpi=GetDpiForWindow(sink);if(!s.dpi)s.dpi=GetDpiForWindow(owner);
    s.font=UIFont(s.D(15));s.detailFont=UIFont(s.D(14));
    s.menu=CreatePopupMenu();if(!s.menu)return 0;
    s.backgroundBrush=CreateSolidBrush(UI_BG);
    MENUINFO info{sizeof(info)};info.fMask=MIM_BACKGROUND|MIM_STYLE;info.hbrBack=s.backgroundBrush;info.dwStyle=MNS_NOCHECK;SetMenuInfo(s.menu,&info);
    for(auto& item:s.items){
        MENUITEMINFOW entry{sizeof(entry)};entry.fMask=MIIM_FTYPE|MIIM_DATA|MIIM_ID|MIIM_STATE|MIIM_STRING;
        entry.fType=MFT_OWNERDRAW|(item.command?0:MFT_SEPARATOR);entry.wID=UINT(item.command);
        entry.dwTypeData=item.text.data();entry.dwItemData=reinterpret_cast<ULONG_PTR>(&item);
        entry.fState=item.checked?MFS_CHECKED:MFS_UNCHECKED;
        if(!InsertMenuItemW(s.menu,UINT(-1),TRUE,&entry))return 0;
    }
    SetForegroundWindow(sink);
    // This thread-local hook only clips the native menu's corners; Windows still
    // owns hit testing, focus, keyboard navigation, capture and dismissal.
    struct HookGuard{HHOOK hook;~HookGuard(){if(hook)UnhookWindowsHookEx(hook);}} appearance{
        SetWindowsHookExW(WH_CALLWNDPROC,UINativeMenuAppearance,nullptr,GetCurrentThreadId())};
    UINT flags=TPM_RETURNCMD|TPM_RIGHTBUTTON|(GetSystemMetrics(SM_MENUDROPALIGNMENT)?TPM_RIGHTALIGN:TPM_LEFTALIGN);
    int command=TrackPopupMenuEx(s.menu,flags,anchor.x,anchor.y,sink,nullptr);
    PostMessageW(sink,WM_NULL,0,0);
    return command;
}

INT_PTR DarkDialogStyle(HWND h,UINT m,WPARAM w,LPARAM l) {
    int dpi=int(GetDpiForWindow(h));auto d=[&](int n){return MulDiv(n,dpi,96);};
    if(m==WM_INITDIALOG){
        LONG_PTR style=GetWindowLongPtrW(h,GWL_STYLE);
        SetWindowLongPtrW(h,GWL_STYLE,style & ~(WS_CAPTION|WS_BORDER|WS_THICKFRAME|DS_MODALFRAME));
        SetWindowLongPtrW(h,GWL_EXSTYLE,GetWindowLongPtrW(h,GWL_EXSTYLE) & ~WS_EX_DLGMODALFRAME);
        SetWindowPos(h,nullptr,0,0,0,0,SWP_FRAMECHANGED|SWP_NOMOVE|SWP_NOSIZE|SWP_NOZORDER|SWP_NOACTIVATE);
        DWMNCRENDERINGPOLICY policy=DWMNCRP_DISABLED;DwmSetWindowAttribute(h,DWMWA_NCRENDERING_POLICY,&policy,sizeof(policy));
        bool opacity=GetDlgItem(h,202)!=nullptr;
        RECT old{};GetWindowRect(h,&old);
        int width=d(opacity?340:420),height=d(opacity?248:480);
        SetWindowPos(h,nullptr,old.left+(old.right-old.left-width)/2,old.top+(old.bottom-old.top-height)/2,width,height,SWP_NOZORDER|SWP_NOACTIVATE);
        UIRoundedWindow(h,d(15));
        auto body=UIFont(d(14));SetPropW(h,L"Yuntun.BodyFont",body);
        EnumChildWindows(h,[](HWND child,LPARAM font)->BOOL{SendMessageW(child,WM_SETFONT,static_cast<WPARAM>(font),TRUE);return TRUE;},reinterpret_cast<LPARAM>(body));
        auto heading=UIFont(d(22),true);SetPropW(h,L"Yuntun.TitleFont",heading);
        SendDlgItemMessageW(h,203,WM_SETFONT,reinterpret_cast<WPARAM>(heading),TRUE);
        auto place=[&](int id,int x,int y,int cx,int cy){if(auto child=GetDlgItem(h,id))SetWindowPos(child,nullptr,d(x),d(y),d(cx),d(cy),SWP_NOZORDER|SWP_NOACTIVATE);};
        place(203,24,21,opacity?292:372,33);
        place(204,24,62,opacity?292:372,25);
        if(opacity){
            auto number=UIFont(d(18));SetPropW(h,L"Yuntun.NumberFont",number);
            SendDlgItemMessageW(h,202,WM_SETFONT,reinterpret_cast<WPARAM>(number),TRUE);
            SendDlgItemMessageW(h,205,WM_SETFONT,reinterpret_cast<WPARAM>(number),TRUE);
            HDC dc=GetDC(h);auto previous=SelectObject(dc,number);TEXTMETRICW metrics{};GetTextMetricsW(dc,&metrics);SelectObject(dc,previous);ReleaseDC(h,dc);
            int lineHeight=metrics.tmHeight+d(2);
            SetWindowPos(GetDlgItem(h,202),nullptr,d(39),d(102)+(d(52)-lineHeight)/2,d(225),lineHeight,SWP_NOZORDER|SWP_NOACTIVATE);
            SetWindowPos(GetDlgItem(h,205),nullptr,d(280),d(102)+(d(52)-lineHeight)/2,d(22),lineHeight,SWP_NOZORDER|SWP_NOACTIVATE);
            auto suffix=GetDlgItem(h,205);SetWindowLongPtrW(suffix,GWL_STYLE,GetWindowLongPtrW(suffix,GWL_STYLE)|SS_CENTERIMAGE);
            place(IDCANCEL,24,182,140,42);place(IDOK,176,182,140,42);
        }else{
            place(207,24,99,372,25);place(206,24,148,372,212);
            place(208,24,376,372,23);place(IDOK,24,414,372,42);
        }
        return FALSE;
    }
    if(m==WM_NCDESTROY){for(auto key:{L"Yuntun.TitleFont",L"Yuntun.BodyFont",L"Yuntun.NumberFont"}){auto font=reinterpret_cast<HFONT>(RemovePropW(h,key));if(font)DeleteObject(font);}}
    if(m==WM_CTLCOLORDLG||m==WM_CTLCOLORSTATIC||m==WM_CTLCOLOREDIT){
        HDC dc=reinterpret_cast<HDC>(w);COLORREF bg=(m==WM_CTLCOLOREDIT||GetDlgCtrlID(reinterpret_cast<HWND>(l))==205)?UI_INPUT:UI_BG;
        int id=GetDlgCtrlID(reinterpret_cast<HWND>(l));
        SetBkColor(dc,bg);SetTextColor(dc,(id==204||id==208)?UI_MUTED:UI_TEXT);SetDCBrushColor(dc,bg);
        return reinterpret_cast<INT_PTR>(GetStockObject(DC_BRUSH));
    }
    if(m==WM_ERASEBKGND){RECT r{};GetClientRect(h,&r);Fill(reinterpret_cast<HDC>(w),r,UI_BG);return TRUE;}
    if(m==WM_PAINT){
        PAINTSTRUCT ps{};auto dc=BeginPaint(h,&ps);RECT r{};GetClientRect(h,&r);UIRound(dc,r,d(15),UI_BG,UI_LINE);
        if(GetDlgItem(h,202)){RECT input{d(24),d(102),r.right-d(24),d(154)};UIRound(dc,input,d(8),UI_INPUT,RGB(83,83,83));}
        else if(IsWindowVisible(GetDlgItem(h,207))){Fill(dc,{d(24),d(134),r.right-d(24),d(134)+1},UI_LINE);}
        EndPaint(h,&ps);return TRUE;
    }
    if(m==WM_DRAWITEM){
        auto item=reinterpret_cast<DRAWITEMSTRUCT*>(l);if(item->CtlType!=ODT_BUTTON)return FALSE;
        bool primary=item->CtlID==IDOK;COLORREF bg=primary?RGB(236,236,236):RGB(62,62,62);
        if(item->itemState&ODS_SELECTED)bg=primary?RGB(206,206,206):RGB(78,78,78);
        Fill(item->hDC,item->rcItem,UI_BG);
        UIRound(item->hDC,item->rcItem,d(8),bg);
        wchar_t text[40]{};GetWindowTextW(item->hwndItem,text,40);auto font=UIFont(d(16),primary);
        UIText(item->hDC,font,text,item->rcItem,primary?RGB(32,32,32):UI_TEXT,DT_CENTER);DeleteObject(font);return TRUE;
    }
    if(m==WM_NCHITTEST){POINT p{GET_X_LPARAM(l),GET_Y_LPARAM(l)};ScreenToClient(h,&p);if(p.y<d(45)){SetWindowLongPtrW(h,DWLP_MSGRESULT,HTCAPTION);return TRUE;}}
    if(m==WM_NCACTIVATE){SetWindowLongPtrW(h,DWLP_MSGRESULT,TRUE);return TRUE;}
    if(m==WM_NCPAINT)return TRUE;
    return FALSE;
}
INT_PTR CALLBACK ModernHelpDialog(HWND h,UINT m,WPARAM w,LPARAM l) {
    if(m==WM_INITDIALOG && l==0){
        SetDlgItemTextW(h,207,L"版本 " YUNTUN_WIDE_LITERAL(YUNTUN_VERSION_TEXT) L"  ·  作者 " YUNTUN_WIDE_LITERAL(YUNTUN_AUTHOR));
        SetDlgItemTextW(h,208,YUNTUN_WIDE_LITERAL(YUNTUN_COPYRIGHT) L"  ·  Windows 10 / 11");
    }
    if(m==WM_INITDIALOG && l==1){SetDlgItemTextW(h,203,L"开机启动");SetDlgItemTextW(h,204,L"设置暂时未能保存");SetDlgItemTextW(h,206,L"Windows 未能更新开机启动设置。\n\n可以稍后再次尝试，其他功能不受影响。");ShowWindow(GetDlgItem(h,207),SW_HIDE);ShowWindow(GetDlgItem(h,208),SW_HIDE);}
    if(m==WM_INITDIALOG && l==2){SetDlgItemTextW(h,203,L"SMTC 设置说明");SetDlgItemTextW(h,204,L"云吞通过 SMTC 获取封面和控制播放。");SetDlgItemTextW(h,206,L"1. 打开播放器的设置。\n\n2. 找到 SMTC，开启后播放一首歌。\n\n3. 回到云吞，点击下方的“重新检测”。\n\n如果封面放大后变模糊，可能是播放器提供的图片分辨率较低。");ShowWindow(GetDlgItem(h,207),SW_HIDE);ShowWindow(GetDlgItem(h,208),SW_HIDE);SetDlgItemTextW(h,IDOK,L"重新检测");}
    if(m==WM_COMMAND&&(LOWORD(w)==IDOK||LOWORD(w)==IDCANCEL)){EndDialog(h,IDOK);return TRUE;}
    if(m==WM_CLOSE){EndDialog(h,IDCANCEL);return TRUE;}
    auto result=DarkDialogStyle(h,m,w,l);
    if(m==WM_INITDIALOG && l==2){int dpi=int(GetDpiForWindow(h));SetWindowPos(GetDlgItem(h,206),nullptr,MulDiv(24,dpi,96),MulDiv(110,dpi,96),MulDiv(372,dpi,96),MulDiv(275,dpi,96),SWP_NOZORDER|SWP_NOACTIVATE);}
    return result;
}

