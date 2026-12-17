// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <windows.h>
#include <shellscalingapi.h>
#pragma comment(lib,"Shcore.lib")
#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

namespace zapui {
inline int px(int dip,UINT dpi){return MulDiv(dip,static_cast<int>(dpi),96);}
inline RECT place(RECT anchor,RECT work,int width,int height,int gap){
    if(width>work.right-work.left||height>work.bottom-work.top)return {};
    LONG x=std::clamp(anchor.left,work.left,work.right-width);
    LONG y=anchor.bottom+gap;
    if(y+height>work.bottom)y=anchor.top-height-gap;
    if(y<work.top||y+height>work.bottom)return {};
    return {x,y,x+width,y+height};
}
struct DpiScope {
    DPI_AWARENESS_CONTEXT old=SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    ~DpiScope(){if(old)SetThreadDpiAwarenessContext(old);}
};
struct Palette {
    COLORREF bg,border,fg,number,accent,selected,hover,disabled;
};
inline Palette colors(bool dark){
    if(dark)return {RGB(45,45,48),RGB(77,78,84),RGB(245,245,247),RGB(184,193,209),
                    RGB(153,191,255),RGB(20,37,66),RGB(64,77,98),RGB(113,115,124)};
    return {RGB(255,255,255),RGB(211,218,230),RGB(37,43,54),RGB(98,112,132),
            RGB(35,102,203),RGB(255,255,255),RGB(230,240,255),RGB(188,197,211)};
}
inline bool darkMode(){
    DWORD light=1,bytes=sizeof(light);
    return RegGetValueW(HKEY_CURRENT_USER,L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
        L"AppsUseLightTheme",RRF_RT_REG_DWORD,nullptr,&light,&bytes)==ERROR_SUCCESS&&!light;
}
struct Page {
    size_t first=0;
    std::vector<RECT> items;
    int width=0;
};
inline std::vector<Page> paginate(const std::vector<int> &widths,int available,UINT dpi){
    std::vector<Page> pages;
    const int margin=px(6,dpi),limit=available-px(93,dpi)-margin;
    if(limit<margin+px(52,dpi))return pages;
    for(size_t i=0;i<widths.size();){
        Page p;p.first=i;int x=margin;
        while(i<widths.size()&&p.items.size()<5){
            const int w=std::min(widths[i]+px(41,dpi),limit-margin);
            if(x+w>limit)break;
            p.items.push_back({x,margin,x+w-px(2,dpi),px(46,dpi)-margin});
            x+=w;++i;
        }
        p.width=x+px(93,dpi);
        pages.push_back(std::move(p));
    }
    return pages;
}
struct Font {
    HFONT value=nullptr;
    ~Font(){if(value)DeleteObject(value);}
    void set(int size){
        if(value)DeleteObject(value);
        value=CreateFontW(-size,0,0,0,FW_NORMAL,FALSE,FALSE,FALSE,DEFAULT_CHARSET,
            OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,DEFAULT_PITCH,L"Microsoft YaHei UI");
    }
};

class CandidateBar {
public:
    using Pick=void (*)(void *,size_t,uint64_t,const std::wstring &);
    static constexpr int prev=5,next=6;
private:
    void *owner;
    Pick pick;
    HWND hwnd=nullptr,editor=nullptr;
    HINSTANCE instance=nullptr;
    std::wstring className;
    ATOM atom=0;
    Font word,number;
    UINT dpi=0;
    bool dark=false,layingOut=false;
    unsigned updating=0;
    int clipWidth=0,clipHeight=0;
    int hover=-1,pressed=-1;
    RECT anchor{},origin{},work{};
    std::wstring hint;
    ULONGLONG expiry=0;
    uint64_t generation=0;
    std::vector<std::wstring> words;
    std::vector<Page> pages;
    size_t page=0;
    int s(int n)const{return px(n,dpi);}
    static LRESULT CALLBACK proc(HWND w,UINT msg,WPARAM wp,LPARAM lp){
        auto self=reinterpret_cast<CandidateBar *>(GetWindowLongPtrW(w,GWLP_USERDATA));
        if(msg==WM_NCCREATE){
            self=static_cast<CandidateBar *>(reinterpret_cast<CREATESTRUCTW *>(lp)->lpCreateParams);
            SetWindowLongPtrW(w,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(self));
        }
        if(self&&self->hwnd==w){
            try{return self->handle(msg,wp,lp);}catch(...){self->hide();}
        }
        return DefWindowProcW(w,msg,wp,lp);
    }
    bool ensure(HINSTANCE dll){
        if(hwnd)return true;
        instance=dll;
        if(!atom){
            className=L"ZapIME.Candidates."+std::to_wstring(reinterpret_cast<uintptr_t>(this));
            WNDCLASSW wc{};wc.style=CS_DROPSHADOW;wc.lpfnWndProc=proc;wc.hInstance=dll;
            wc.hCursor=LoadCursorW(nullptr,IDC_ARROW);wc.lpszClassName=className.c_str();
            atom=RegisterClassW(&wc);if(!atom)return false;
        }
        hwnd=CreateWindowExW(WS_EX_NOACTIVATE|WS_EX_TOOLWINDOW|WS_EX_TOPMOST,
            className.c_str(),L"",WS_POPUP,anchor.left,anchor.bottom,1,1,nullptr,nullptr,dll,this);
        return hwnd!=nullptr;
    }
    RECT arrow(int id)const{
        int x=pages[page].width-s(id==prev?92:64);
        return {x,s(6),x+s(28),s(40)};
    }
    bool enabled(int id)const{return id==prev?page>0:page+1<pages.size();}
    int hit(POINT point)const{
        if(!hint.empty()||pages.empty())return -1;
        const auto &items=pages[page].items;
        for(size_t i=0;i<items.size();++i)if(PtInRect(&items[i],point))return static_cast<int>(i);
        for(int id:{prev,next}){auto r=arrow(id);if(enabled(id)&&PtInRect(&r,point))return id;}
        return -1;
    }
    static void rounded(HDC dc,RECT r,int diameter,COLORREF fill,COLORREF edge){
        auto brush=CreateSolidBrush(fill);auto pen=CreatePen(PS_SOLID,1,edge);
        auto b=SelectObject(dc,brush);auto p=SelectObject(dc,pen);
        RoundRect(dc,r.left,r.top,r.right,r.bottom,diameter,diameter);
        SelectObject(dc,p);SelectObject(dc,b);DeleteObject(brush);DeleteObject(pen);
    }
    static void text(HDC dc,RECT r,HFONT f,COLORREF color,const std::wstring &str){
        auto old=SelectObject(dc,f);SetTextColor(dc,color);
        DrawTextW(dc,str.c_str(),-1,&r,DT_NOPREFIX|DT_CENTER|DT_VCENTER|DT_SINGLELINE|DT_END_ELLIPSIS);
        SelectObject(dc,old);
    }
    void render(HDC dc,RECT r)const{
        const auto c=colors(dark);
        SetBkMode(dc,TRANSPARENT);
        rounded(dc,r,s(20),c.bg,c.border);
        if(!hint.empty()){text(dc,r,word.value,c.accent,hint);return;}
        if(pages.empty())return;
        const auto &p=pages[page];
        for(size_t i=0;i<p.items.size();++i){
            RECT box=p.items[i];
            if(!i||static_cast<int>(i)==hover){
                COLORREF bg=i?c.hover:c.accent;
                rounded(dc,box,s(13),bg,bg);
            }
            RECT digit=box;digit.left+=s(5);digit.right=box.left+s(24);
            text(dc,digit,number.value,i?c.number:c.selected,std::to_wstring(i+1));
            box.left+=s(26);box.right-=s(10);
            text(dc,box,word.value,i?c.fg:c.selected,words[p.first+i]);
        }
        for(int id:{prev,next}){
            RECT a=arrow(id);
            if(hover==id)rounded(dc,a,s(12),c.hover,c.hover);
            int x=(a.left+a.right)/2,y=r.bottom/2,d=id==prev?1:-1;
            auto pen=CreatePen(PS_SOLID,s(2),enabled(id)?c.fg:c.disabled);
            auto old=SelectObject(dc,pen);
            MoveToEx(dc,x-s(5),y+d*s(2),nullptr);LineTo(dc,x,y-d*s(3));LineTo(dc,x+s(5),y+d*s(2));
            SelectObject(dc,old);DeleteObject(pen);
        }
        RECT divider{r.right-s(33),s(13),r.right-s(33)+1,s(33)};
        auto brush=CreateSolidBrush(c.border);FillRect(dc,&divider,brush);DeleteObject(brush);
        const int x=r.right-s(17),y=r.bottom/2;
        POINT bolt[]={{x+s(4),y-s(10)},{x-s(6),y+s(1)},{x,y+s(1)},
                      {x-s(3),y+s(10)},{x+s(7),y-s(2)},{x+s(1),y-s(2)}};
        brush=CreateSolidBrush(c.accent);auto b=SelectObject(dc,brush);auto pen=SelectObject(dc,GetStockObject(NULL_PEN));
        Polygon(dc,bolt,6);SelectObject(dc,pen);SelectObject(dc,b);DeleteObject(brush);
    }
    void paint(){
        PAINTSTRUCT ps{};HDC target=BeginPaint(hwnd,&ps);
        RECT r{};GetClientRect(hwnd,&r);
        HDC dc=CreateCompatibleDC(target);auto bmp=CreateCompatibleBitmap(target,r.right,r.bottom);
        if(dc&&bmp){
            auto old=SelectObject(dc,bmp);
            render(dc,r);BitBlt(target,0,0,r.right,r.bottom,dc,0,0,SRCCOPY);
            SelectObject(dc,old);
        }
        if(bmp)DeleteObject(bmp);if(dc)DeleteDC(dc);
        EndPaint(hwnd,&ps);
    }
    void cancelPress(){
        hover=pressed=-1;
        if(hwnd&&GetCapture()==hwnd)ReleaseCapture();
    }
    void position(){
        cancelPress();
        if(hint.empty()&&pages.empty()){hide();return;}
        const int width=hint.empty()?pages[page].width:s(62);
        const int height=s(hint.empty()?46:38);
        auto r=place(anchor,work,width,height,s(5));
        if(IsRectEmpty(&r)){hide();return;}
        std::wstring label=hint;
        if(hint.empty()){
            const auto &p=pages[page];
            for(size_t i=0;i<p.items.size();++i)
                label+=std::to_wstring(i+1)+L" "+words[p.first+i]+L"  ";
        }
        SetWindowTextW(hwnd,label.c_str());
        layingOut=true;
        if(width!=clipWidth||height!=clipHeight){
            HRGN clip=CreateRoundRectRgn(0,0,width+1,height+1,s(20),s(20));
            if(clip){
                if(SetWindowRgn(hwnd,clip,FALSE)){clipWidth=width;clipHeight=height;}
                else DeleteObject(clip);
            }
        }
        RECT current{};
        bool visible=IsWindowVisible(hwnd)!=FALSE;
        if(!visible||!GetWindowRect(hwnd,&current)||!EqualRect(&r,&current))
            SetWindowPos(hwnd,HWND_TOPMOST,r.left,r.top,width,height,SWP_NOACTIVATE|(visible?0:SWP_SHOWWINDOW));
        layingOut=false;
        RedrawWindow(hwnd,nullptr,nullptr,RDW_INVALIDATE|RDW_UPDATENOW|RDW_NOERASE);
    }
    void layout(){
        MONITORINFO mi{sizeof(mi)};
        auto monitor=MonitorFromRect(&anchor,MONITOR_DEFAULTTONEAREST);
        if(!GetMonitorInfoW(monitor,&mi)){hide();return;}
        work=mi.rcWork;
        UINT x=0,y=0;
        if(FAILED(GetDpiForMonitor(monitor,MDT_EFFECTIVE_DPI,&x,&y))||!x)x=GetDpiForWindow(hwnd);
        if(!x)x=96;
        if(dpi!=x){dpi=x;word.set(s(18));number.set(s(14));}
        if(hint.empty()){
            size_t first=pages.empty()?0:pages[page].first;
            std::vector<int> widths; widths.reserve(words.size());
            HDC dc=GetDC(hwnd);if(!dc){hide();return;}
            auto old=SelectObject(dc,word.value);
            for(auto &str:words){
                SIZE z{};GetTextExtentPoint32W(dc,str.c_str(),static_cast<int>(str.size()),&z);
                widths.push_back(z.cx);
            }
            SelectObject(dc,old);ReleaseDC(hwnd,dc);
            pages=paginate(widths,work.right-work.left,dpi);
            page=0;while(page+1<pages.size()&&pages[page+1].first<=first)++page;
        }
        position();
    }
    void checkPosition(){
        if(!IsWindowVisible(hwnd))return;
        RECT now{};
        if(!editor||editor!=GetFocus()||!GetWindowRect(editor,&now)||
            GetAncestor(editor,GA_ROOT)!=GetForegroundWindow()||
            (!hint.empty()&&GetTickCount64()>=expiry)){hide();return;}
        if(!EqualRect(&origin,&now)){
            OffsetRect(&anchor,now.left-origin.left,now.top-origin.top);
            origin=now;layout();
        }
    }
    LRESULT handle(UINT msg,WPARAM wp,LPARAM lp){
        switch(msg){
        case WM_MOUSEACTIVATE:return MA_NOACTIVATE;
        case WM_APP+88:if(wp==static_cast<WPARAM>(expiry))dismissHint();return 0;
        case WM_NCHITTEST:if(!hint.empty())return HTTRANSPARENT;break;
        case WM_ERASEBKGND:return 1;
        case WM_PAINT:paint();return 0;
        case WM_TIMER:if(wp==1)checkPosition();return 0;
        case WM_SETTINGCHANGE:case WM_THEMECHANGED:case WM_DISPLAYCHANGE:case WM_DPICHANGED:
            if(!layingOut&&IsWindowVisible(hwnd)){
                dark=darkMode();layout();
            }
            return 0;
        case WM_CANCELMODE:case WM_CAPTURECHANGED:cancelPress();return 0;
        case WM_MOUSELEAVE:cancelPress();InvalidateRect(hwnd,nullptr,FALSE);return 0;
        case WM_MOUSEMOVE:case WM_LBUTTONDOWN:case WM_LBUTTONUP:{
            if(updating||!IsWindowVisible(hwnd))return 0;
            POINT pt{static_cast<short>(LOWORD(lp)),static_cast<short>(HIWORD(lp))};
            int id=hit(pt);
            if(msg==WM_MOUSEMOVE){
                TRACKMOUSEEVENT track{sizeof(track),TME_LEAVE,hwnd,0};TrackMouseEvent(&track);
                if(pressed!=id)pressed=-1;
                if(hover!=id){hover=id;InvalidateRect(hwnd,nullptr,FALSE);}
            }else if(msg==WM_LBUTTONDOWN){
                if(id>=0){SetCapture(hwnd);pressed=id;}
            }else{
                const bool valid=id>=0&&id==pressed&&GetCapture()==hwnd&&GetFocus()==editor&&
                    GetForegroundWindow()==GetAncestor(editor,GA_ROOT);
                cancelPress();
                if(!valid)return 0;
                if(id==prev||id==next)turn(id==next);
                else if(!pages.empty()){
                    const size_t index=pages[page].first+id;
                    auto label=words.at(index);
                    pick(owner,index,generation,label);
                }
            }
            return 0;
        }
        }
        return DefWindowProcW(hwnd,msg,wp,lp);
    }
public:
    CandidateBar(void *obj,Pick fn):owner(obj),pick(fn){}
    ~CandidateBar(){close();}
    // Keep the last frame visible during a synchronous TSF edit, never clickable.
    // Early returns and exceptions must retire it just like an empty result.
    struct Update {
        CandidateBar &bar;
        bool finished=false;
        explicit Update(CandidateBar &b):bar(b){++bar.updating;bar.cancelPress();}
        Update(const Update &)=delete;
        ~Update(){if(!finished)bar.hide();--bar.updating;}
    };
    void hide(){
        if(hwnd){KillTimer(hwnd,1);cancelPress();ShowWindow(hwnd,SW_HIDE);SetWindowTextW(hwnd,L"");}
        editor=nullptr;hint.clear();pages.clear();words.clear();page=0;
    }
    void close(){
        hide();
        clipWidth=clipHeight=0;
        if(hwnd){auto w=hwnd;hwnd=nullptr;DestroyWindow(w);}
        if(atom){UnregisterClassW(className.c_str(),instance);atom=0;}
    }
    void dismissHint(){if(!hint.empty())hide();}
    void queueDismissHint(){
        if(!hint.empty())PostMessageW(hwnd,WM_APP+88,static_cast<WPARAM>(expiry),0);
    }
    size_t index(size_t local) const{
        if(pages.empty())return local<5?local:SIZE_MAX;
        const auto &p=pages[page];
        return local<p.items.size()?p.first+local:SIZE_MAX;
    }
    void turn(bool forward){
        if(pages.empty()||!enabled(forward?next:prev))return;
        if(forward)++page;else --page;
        DpiScope scope;position();
    }
    void show(HINSTANCE dll,RECT rect,std::vector<std::wstring> entries,uint64_t version,std::wstring mode={}){
        HWND focus=GetFocus();
        if(!focus||rect.bottom<=rect.top||(entries.empty()&&mode.empty())){hide();return;}
        // TSF supplies screen coordinates in the host's DPI context.
        POINT a{rect.left,rect.top},b{rect.right,rect.bottom};
        LogicalToPhysicalPointForPerMonitorDPI(focus,&a);LogicalToPhysicalPointForPerMonitorDPI(focus,&b);
        DpiScope scope;
        anchor={a.x,a.y,b.x,b.y};
        if(!ensure(dll)||!GetWindowRect(focus,&origin)){hide();return;}
        editor=focus;generation=version;words=std::move(entries);hint=std::move(mode);
        pages.clear();page=0;dark=darkMode();expiry=GetTickCount64()+800;
        layout();
        if(editor)SetTimer(hwnd,1,80,nullptr);
    }
};
} // namespace zapui
