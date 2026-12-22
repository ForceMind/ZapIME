// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <windows.h>
#include <shellscalingapi.h>
#pragma comment(lib,"Shcore.lib")
#include <algorithm>
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <string>
#include <utility>
#include <vector>
#include "CandidateFrame.h"

namespace zapui {
// Both indices refer to immutable engine order. Undo the previous rotation
// before applying a new leader, including a return to the original first row.
template<class T> void changeLeader(std::vector<T>& items,size_t previous,size_t index){
    if(previous)std::rotate(items.begin(),items.begin()+1,items.begin()+previous+1);
    if(index)std::rotate(items.begin(),items.begin()+index,items.begin()+index+1);
}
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
    COLORREF bg,border,fg,number,accent,selected,hover,disabled,button,inactive,arrow,hot;
};
inline Palette colors(bool dark){
    if(dark)return {RGB(45,46,51),RGB(85,87,95),RGB(246,247,250),RGB(186,194,207),
                    RGB(153,191,255),RGB(20,37,66),RGB(64,77,98),RGB(118,123,134),
                    RGB(57,78,107),RGB(55,57,64),RGB(178,210,255),RGB(70,95,130)};
    return {RGB(255,255,255),RGB(208,215,226),RGB(32,39,51),RGB(99,113,134),
            RGB(35,102,203),RGB(255,255,255),RGB(230,240,255),RGB(176,186,201),
            RGB(234,242,255),RGB(246,247,250),RGB(39,95,176),RGB(207,227,255)};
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
inline std::vector<Page> paginate(const std::vector<int> &widths,int available,UINT dpi,
                                  int count=5,int height=46){
    std::vector<Page> pages;
    count=std::clamp(count,1,9);
    const int margin=px(6,dpi),limit=available-px(93,dpi)-margin;
    if(limit<margin+px(52,dpi))return pages;
    for(size_t i=0;i<widths.size();){
        Page p;p.first=i;int x=margin;
        while(i<widths.size()&&p.items.size()<static_cast<size_t>(count)){
            const int w=std::min(widths[i]+px(41,dpi),limit-margin);
            if(x+w>limit)break;
            p.items.push_back({x,margin,x+w-px(2,dpi),px(height,dpi)-margin});
            x+=w;++i;
        }
        p.width=x+px(93,dpi);
        pages.push_back(std::move(p));
    }
    return pages;
}
inline std::vector<Page> paginateVertical(const std::vector<int> &widths,int width,int height,
                                          UINT dpi,int count,int rowHeight){
    std::vector<Page> pages;
    const int margin=px(6,dpi),row=px(rowHeight,dpi);
    if(row<1)return pages;
    const int perPage=std::min(std::clamp(count,1,9),(height-margin*2)/row);
    if(perPage<1||width<px(84,dpi)||widths.empty())return pages;
    const int measured=*std::max_element(widths.begin(),widths.end());
    const int fitted=std::min(width,std::max(px(140,dpi),measured+px(65,dpi)));
    for(size_t first=0;first<widths.size();first+=perPage){
        Page p;p.first=first;p.width=fitted;
        const auto size=std::min<size_t>(perPage,widths.size()-first);
        for(size_t i=0;i<size;++i){
            const int top=margin+static_cast<int>(i)*row;
            p.items.push_back({margin,top,fitted-margin,top+row-px(2,dpi)});
        }
        pages.push_back(std::move(p));
    }
    return pages;
}
// Offsets are relative to this page. Extra rows can wrap early for wide words.
struct NumberRow {
    size_t first,count;
    size_t index(size_t digit)const{return digit<count?first+digit:SIZE_MAX;}
    size_t number(size_t offset)const{return offset>=first&&offset-first<count?offset-first+1:0;}
};
inline NumberRow numberRow(size_t top,const std::vector<RECT> &more,size_t highlight){
    if(highlight<top||highlight-top>=more.size())return {0,top};
    size_t begin=highlight-top,end=begin+1;
    const auto y=more[begin].top;
    while(begin&&more[begin-1].top==y)--begin;
    while(end<more.size()&&more[end].top==y)++end;
    return {top+begin,end-begin};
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
    // Candidate numbers 1–9 occupy hit IDs 0–8.
    static constexpr int collapse=9,expand=10,extra=11;
private:
    void *owner;
    Pick pick;
    HWND hwnd=nullptr,editor=nullptr;
    HINSTANCE instance=nullptr;
    std::wstring className;
    ATOM atom=0;
    Font word,number,menuWord,menuNumber;
    UINT dpi=0;
    int theme=0,font=20,count=5,scaledWord=0,scaledNumber=0;
    bool vertical=false;
    bool dark=false,layingOut=false;
    unsigned updating=0;
    RECT panel{};
    int hover=-1,pressed=-1;
    bool interacted=false;
    RECT anchor{},origin{},work{};
    std::wstring hint;
    ULONGLONG expiry=0;
    uint64_t generation=0;
    std::vector<std::wstring> words;
    std::vector<Page> pages;
    std::vector<int> widths;
    std::vector<RECT> more;
    bool expanded=false;
    int rows=0;
    size_t page=0,highlight=0;
    enum class MenuView { closed, actions, result };
    HWND menuWindow=nullptr;
    RECT menuPanel{};
    MenuView menuView=MenuView::closed;
    std::function<void(std::string,size_t)> onMenu;
    std::vector<unsigned> menuFlags;
    size_t menuIndex=0;
    int menuCandidate=-1,menuHover=-1,menuPress=-1,rightPress=-1;
    uint64_t menuGeneration=0;
    std::wstring resultText;
    ULONGLONG resultExpiry=0;
    bool resultCanUndo=false;
    int s(int n)const{return px(n,dpi);}
    bool useDark()const{return theme==2||(theme==0&&darkMode());}
    int lineGrowth()const{return std::max(0,font-20);}
    int firstHeight()const{return 46+lineGrowth();}
    int expandedTop()const{return 50+lineGrowth();}
    int expandedRow()const{return 40+lineGrowth();}
    int verticalRow()const{return std::max(30,font+14);}
    RECT workAnchor()const{
        return {anchor.left,std::clamp(anchor.top,work.top,work.bottom),
                anchor.right,std::clamp(anchor.bottom,work.top,work.bottom)};
    }
    int sideSpace()const{
        const auto r=workAnchor();
        return std::max(work.bottom-r.bottom,r.top-work.top)-s(5);
    }
    void sizeFonts(UINT nextDpi){
        if(dpi!=nextDpi||!menuWord.value||!menuNumber.value){
            dpi=nextDpi;
            menuWord.set(s(18));menuNumber.set(s(14));
        }
        // Keep the established default glyph size for the 20 setting.
        const int target=s(font-2),digit=s(std::max(12,14+(font-20)/2));
        if(scaledWord!=target||scaledNumber!=digit||!word.value||!number.value){
            scaledWord=target;scaledNumber=digit;
            word.set(target);number.set(digit);
        }
    }
    bool focused()const{
        GUITHREADINFO state{sizeof(state)};
        return editor&&GetGUIThreadInfo(0,&state)&&state.hwndFocus==editor&&
               GetAncestor(editor,GA_ROOT)==GetForegroundWindow();
    }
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
            WNDCLASSW wc{};wc.lpfnWndProc=proc;wc.hInstance=dll;
            wc.hCursor=LoadCursorW(nullptr,IDC_ARROW);wc.lpszClassName=className.c_str();
            atom=RegisterClassW(&wc);if(!atom)return false;
        }
        hwnd=CreateWindowExW(WS_EX_NOACTIVATE|WS_EX_TOOLWINDOW|WS_EX_TOPMOST|WS_EX_LAYERED,
            className.c_str(),L"",WS_POPUP,anchor.left,anchor.bottom,1,1,nullptr,nullptr,dll,this);
        return hwnd!=nullptr;
    }
    RECT arrow(int id)const{
        int x=pages[page].width-s(id==collapse?92:64);
        return {x,s(6+lineGrowth()/2),x+s(28),s(40+lineGrowth()/2)};
    }
    bool canExpand=false;
    bool enabled(int id)const{return id==collapse?expanded:(!expanded&&canExpand);}
    // Measure only visible rows on the typing path. Offscreen glyphs can
    // trigger slow font fallback on a freshly provisioned desktop.
    bool measureThrough(size_t end){
        end=std::min(end,words.size());
        if(widths.size()>=end)return true;
        HDC dc=GetDC(hwnd);if(!dc)return false;
        auto old=SelectObject(dc,word.value);
        // Microsoft YaHei UI uses full-width cells for standard Han ideographs.
        // Measure one cell at the current DPI. Mixed text still needs GDI shaping.
        SIZE cell{};
        GetTextExtentPoint32W(dc,L"中",1,&cell);
        while(widths.size()<end){
            const auto &str=words[widths.size()];
            SIZE z{};
            if(cell.cx>0&&std::all_of(str.begin(),str.end(),[](wchar_t c){return c>=0x4e00&&c<=0x9fff;}))
                z.cx=cell.cx*static_cast<LONG>(str.size());
            else if(!GetTextExtentPoint32W(dc,str.c_str(),static_cast<int>(str.size()),&z))break;
            widths.push_back(z.cx);
        }
        SelectObject(dc,old);ReleaseDC(hwnd,dc);
        return widths.size()==end;
    }
    void paginateMeasured(){
        const int available=work.right-work.left;
        if(vertical)pages=paginateVertical(widths,available,sideSpace(),dpi,count,verticalRow());
        else pages=paginate(widths,available,dpi,count,firstHeight());
    }
    void arrangeRows(int width){
        rows=0;more.clear();canExpand=false;
        if(vertical||pages.empty()){expanded=false;return;}
        const auto &p=pages[page];
        size_t index=p.first+p.items.size();
        const int space=sideSpace();
        canExpand=index<words.size()&&s(expandedTop())+s(expandedRow())<=space;
        if(!expanded||!canExpand||!measureThrough(index+2*count)){expanded=false;return;}
        const int left=s(6),limit=width-s(93),cell=(limit-left)/count;
        while(index<words.size()&&rows<2&&s(expandedTop())+(rows+1)*s(expandedRow())<=space){
            int x=left,top=s(expandedTop())+rows*s(expandedRow());
            for(int col=0;col<count&&index<words.size();++col){
                int w=std::clamp(widths[index]+s(41),cell,limit-left);
                if(x+w>limit)break;
                more.push_back({x,top,x+w-s(3),top+s(expandedRow()-6)});
                x+=w;++index;
            }
            ++rows;
        }
        if(more.empty())expanded=false;
    }
    int hit(POINT point)const{
        if(!hint.empty()||pages.empty())return -1;
        const auto &items=pages[page].items;
        for(size_t i=0;i<items.size();++i)if(PtInRect(&items[i],point))return static_cast<int>(i);
        if(!vertical)for(int id:{collapse,expand}){
            auto r=arrow(id);if(enabled(id)&&PtInRect(&r,point))return id;
        }
        if(expanded)for(size_t i=0;i<more.size();++i)
            if(PtInRect(&more[i],point))return extra+static_cast<int>(i);
        return -1;
    }
    size_t candidateAt(int item)const{
        if(item<0||pages.empty()||item==collapse||item==expand)return SIZE_MAX;
        const auto &current=pages[page];
        const auto index=item>=extra
            ? current.first+current.items.size()+static_cast<size_t>(item-extra)
            : current.first+static_cast<size_t>(item);
        return index<words.size()?index:SIZE_MAX;
    }
    static void rounded(HDC dc,RECT r,int diameter,COLORREF fill,COLORREF edge){
        auto brush=CreateSolidBrush(fill);auto pen=CreatePen(PS_SOLID,1,edge);
        auto b=SelectObject(dc,brush);auto p=SelectObject(dc,pen);
        RoundRect(dc,r.left,r.top,r.right,r.bottom,diameter,diameter);
        SelectObject(dc,p);SelectObject(dc,b);DeleteObject(brush);DeleteObject(pen);
    }
    static void text(HDC dc,RECT r,HFONT f,COLORREF color,const std::wstring &str,
                     UINT alignment=DT_CENTER){
        auto old=SelectObject(dc,f);SetTextColor(dc,color);
        DrawTextW(dc,str.c_str(),-1,&r,DT_NOPREFIX|alignment|DT_VCENTER|DT_SINGLELINE|DT_END_ELLIPSIS);
        SelectObject(dc,old);
    }
    void renderBolt(HDC dc,int x,int y,COLORREF tint)const{
        POINT bolt[]={{x+s(4),y-s(10)},{x-s(6),y+s(1)},{x,y+s(1)},
                      {x-s(3),y+s(10)},{x+s(7),y-s(2)},{x+s(1),y-s(2)}};
        auto brush=CreateSolidBrush(tint);
        auto b=SelectObject(dc,brush);auto pen=SelectObject(dc,GetStockObject(NULL_PEN));
        Polygon(dc,bolt,6);
        SelectObject(dc,pen);SelectObject(dc,b);DeleteObject(brush);
    }
    void render(HDC dc,RECT r)const{
        const auto c=colors(dark);
        SetBkMode(dc,TRANSPARENT);
        auto surface=CreateSolidBrush(c.bg);FillRect(dc,&r,surface);DeleteObject(surface);
        if(!hint.empty()){text(dc,r,menuWord.value,c.accent,hint);return;}
        if(pages.empty())return;
        const auto &p=pages[page];
        const auto numbered=numberRow(p.items.size(),more,highlight);
        auto drawNumber=[&](RECT &box,size_t offset,bool selected){
            if(auto n=numbered.number(offset)){
                RECT digit=box;digit.left+=s(5);digit.right=box.left+s(24);
                text(dc,digit,number.value,selected?c.selected:c.number,std::to_wstring(n));
            }
            box.left+=s(26);box.right-=s(vertical?24:10);
        };
        for(size_t i=0;i<p.items.size();++i){
            RECT box=p.items[i];
            const bool selected=i==highlight;
            if(selected||static_cast<int>(i)==hover||static_cast<int>(i)==menuCandidate){
                COLORREF bg=selected?c.accent:c.hover;
                rounded(dc,box,s(13),bg,bg);
            }
            drawNumber(box,i,selected);
            text(dc,box,word.value,selected?c.selected:c.fg,words[p.first+i],
                 vertical?DT_LEFT:DT_CENTER);
        }
        if(vertical){
            const auto top=p.items.front();
            renderBolt(dc,r.right-s(17),(top.top+top.bottom)/2,highlight==0?c.selected:c.accent);
            return;
        }
        if(expanded){
            RECT separator{s(12),s(firstHeight()),r.right-s(12),s(firstHeight())+1};
            auto rule=CreateSolidBrush(c.border);FillRect(dc,&separator,rule);DeleteObject(rule);
            for(size_t i=0;i<more.size();++i){
                auto box=more[i];
                const bool selected=highlight==p.items.size()+i;
                if(selected||hover==extra+static_cast<int>(i)||menuCandidate==extra+static_cast<int>(i)){
                    auto bg=selected?c.accent:c.hover;
                    rounded(dc,box,s(13),bg,bg);
                }
                drawNumber(box,p.items.size()+i,selected);
                text(dc,box,word.value,selected?c.selected:c.fg,words[p.first+p.items.size()+i]);
            }
        }
        for(int id:{collapse,expand}){
            RECT a=arrow(id);
            int x=(a.left+a.right)/2,y=(a.top+a.bottom)/2,d=id==collapse?1:-1;
            auto bg=!enabled(id)?c.inactive:hover==id?c.hot:c.button;
            rounded(dc,{x-s(13),y-s(13),x+s(13),y+s(13)},s(14),bg,bg);
            auto pen=CreatePen(PS_SOLID,s(2),enabled(id)?c.arrow:c.disabled);
            auto old=SelectObject(dc,pen);
            MoveToEx(dc,x-s(5),y+d*s(2),nullptr);LineTo(dc,x,y-d*s(3));LineTo(dc,x+s(5),y+d*s(2));
            SelectObject(dc,old);DeleteObject(pen);
        }
        const int center=firstHeight()/2;
        RECT divider{r.right-s(33),s(center-10),r.right-s(33)+1,s(center+10)};
        auto brush=CreateSolidBrush(c.border);FillRect(dc,&divider,brush);DeleteObject(brush);
        renderBolt(dc,r.right-s(17),s(center),c.accent);
    }
    bool present(){
        DpiScope scope;
        int w=panel.right-panel.left,h=panel.bottom-panel.top,pad=s(16);
        CandidateFrame frame(w,h,pad);
        auto dc=frame.canvas();if(!dc)return false;
        render(dc,{0,0,w,h});
        auto c=colors(dark);
        frame.finish(w,h,pad,static_cast<float>(s(11)),dpi/120.f,c.border,c.bg,dark);
        SetViewportOrgEx(dc,0,0,nullptr);
        POINT dst{panel.left-pad,panel.top-pad},src{};
        SIZE size{w+pad*2,h+pad*2};
        BLENDFUNCTION blend{AC_SRC_OVER,0,255,AC_SRC_ALPHA};
        return UpdateLayeredWindow(hwnd,nullptr,&dst,&size,dc,&src,0,&blend,ULW_ALPHA)!=FALSE;
    }
    static constexpr wchar_t menuClass[]=L"ZapIME.CandidateMenu";
    static LRESULT CALLBACK menuProc(HWND w,UINT msg,WPARAM wp,LPARAM lp){
        auto self=reinterpret_cast<CandidateBar*>(GetWindowLongPtrW(w,GWLP_USERDATA));
        if(msg==WM_NCCREATE){
            self=static_cast<CandidateBar*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
            SetWindowLongPtrW(w,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(self));
        }
        if(self&&self->menuWindow==w){
            try{return self->handleMenu(msg,wp,lp);}
            catch(...){try{self->closeMenu(true,false);}catch(...){}}
        }
        return DefWindowProcW(w,msg,wp,lp);
    }
    bool ensureMenu(){
        if(menuWindow)return true;
        WNDCLASSW wc{};
        wc.lpfnWndProc=menuProc;
        wc.hInstance=instance;
        wc.hCursor=LoadCursorW(nullptr,IDC_ARROW);
        wc.lpszClassName=menuClass;
        if(!RegisterClassW(&wc)){
            if(GetLastError()!=ERROR_CLASS_ALREADY_EXISTS||
               !GetClassInfoW(instance,menuClass,&wc)||wc.lpfnWndProc!=menuProc)return false;
        }
        menuWindow=CreateWindowExW(WS_EX_NOACTIVATE|WS_EX_TOOLWINDOW|WS_EX_TOPMOST|WS_EX_LAYERED,
            menuClass,L"",WS_POPUP,0,0,1,1,nullptr,nullptr,instance,this);
        return menuWindow!=nullptr;
    }
    RECT menuRow(int i,int width)const{
        constexpr int tops[]={37,73,114};
        return {s(5),s(tops[i]),width-s(5),s(tops[i]+36)};
    }
    RECT undoRow(int width)const{
        return {width-s(73),s(4),width-s(5),s(40)};
    }
    bool menuEnabled(int row)const{
        if(menuView==MenuView::result)return resultCanUndo&&row==0;
        if(menuView!=MenuView::actions||menuIndex>=menuFlags.size())return false;
        const unsigned flags=menuFlags[menuIndex];
        return (row==0&&(flags&5)!=0)||(row==1&&(flags&2)!=0)||row==2;
    }
    void menuLabel(HDC dc,RECT r,const std::wstring &label,COLORREF color,bool compact=false)const{
        auto old=SelectObject(dc,compact?menuNumber.value:menuWord.value);
        SetTextColor(dc,color);
        DrawTextW(dc,label.c_str(),-1,&r,DT_NOPREFIX|DT_LEFT|DT_VCENTER|DT_SINGLELINE|DT_END_ELLIPSIS);
        SelectObject(dc,old);
    }
    void menuIcon(HDC dc,int kind,int x,int y,COLORREF color)const{
        const auto pen=CreatePen(PS_SOLID,std::max(1,s(1)),color);
        auto old=SelectObject(dc,pen);
        auto trace=[&](std::initializer_list<POINT> points){
            auto first=points.begin();
            MoveToEx(dc,x+s(first->x),y+s(first->y),nullptr);
            for(auto point=first+1;point!=points.end();++point)
                LineTo(dc,x+s(point->x),y+s(point->y));
        };
        if(kind==0){
            trace({{-5,-8},{5,-8},{5,-6},{3,-4},{3,0},{6,3},{-6,3},{-3,0},{-3,-4},{-5,-6},{-5,-8}});
            trace({{0,3},{0,9}});
        }else if(kind==1){
            trace({{-8,-5},{8,-5}});
            trace({{-3,-5},{-3,-8},{3,-8},{3,-5}});
            trace({{-6,-4},{-5,8},{5,8},{6,-4}});
            trace({{-2,-2},{-2,5}});
            trace({{2,-2},{2,5}});
        }else if(kind==2){
            trace({{0,-6},{-4,-8},{-8,-8},{-8,7},{-4,7},{0,9},{4,7},{8,7},{8,-8},{4,-8},{0,-6},{0,9}});
        }else if(resultCanUndo){
            trace({{-7,0},{-2,5},{7,-5}});
        }else{
            trace({{0,-7},{0,2}});
            trace({{0,5},{0,7}});
        }
        SelectObject(dc,old);DeleteObject(pen);
    }
    bool paintMenu(){
        DpiScope scope;
        const int width=menuPanel.right-menuPanel.left,height=menuPanel.bottom-menuPanel.top,pad=s(16);
        CandidateFrame frame(width,height,pad);
        const auto dc=frame.canvas();
        if(!dc)return false;
        const auto palette=colors(dark);
        auto brush=CreateSolidBrush(palette.bg);
        const RECT bounds{0,0,width,height};
        FillRect(dc,&bounds,brush);DeleteObject(brush);
        SetBkMode(dc,TRANSPARENT);
        if(menuView==MenuView::actions){
            if(menuIndex>=words.size()||menuIndex>=menuFlags.size())return false;
            menuLabel(dc,{s(16),s(4),width-s(12),s(34)},words[menuIndex],palette.number,true);
            const wchar_t *labels[]={(menuFlags[menuIndex]&1)?L"取消置顶":L"置顶候选词",
                                      L"删除学习记录",L"管理个人词库"};
            for(int i=0;i<3;++i){
                auto row=menuRow(i,width);
                const bool enabled=menuEnabled(i);
                const bool active=enabled&&(menuHover==i||(menuHover<0&&i==0));
                if(active)rounded(dc,row,s(11),palette.hover,palette.hover);
                const auto tint=!enabled?palette.disabled:active?palette.accent:palette.fg;
                menuIcon(dc,i,s(26),(row.top+row.bottom)/2,tint);
                row.left=s(47);row.right-=s(7);
                menuLabel(dc,row,labels[i],tint);
            }
            const RECT divider{s(12),s(112),width-s(12),s(112)+1};
            brush=CreateSolidBrush(palette.border);FillRect(dc,&divider,brush);DeleteObject(brush);
        }else{
            menuIcon(dc,3,s(22),height/2,palette.accent);
            menuLabel(dc,{s(38),0,width-s(resultCanUndo?79:12),height},resultText,palette.fg,true);
            if(resultCanUndo){
                const auto row=undoRow(width);
                if(menuHover==0)rounded(dc,row,s(10),palette.hover,palette.hover);
                text(dc,row,menuNumber.value,palette.accent,L"撤销");
            }
        }
        frame.finish(width,height,pad,static_cast<float>(s(11)),dpi/120.f,palette.border,palette.bg,dark);
        SetViewportOrgEx(dc,0,0,nullptr);
        POINT dst{menuPanel.left-pad,menuPanel.top-pad},src{};
        SIZE size{width+pad*2,height+pad*2};
        BLENDFUNCTION blend{AC_SRC_OVER,0,0xff,AC_SRC_ALPHA};
        return UpdateLayeredWindow(menuWindow,nullptr,&dst,&size,dc,&src,0,&blend,ULW_ALPHA)!=FALSE;
    }
    void cancelMenuPress(){
        menuPress=-1;
        if(menuWindow&&GetCapture()==menuWindow)ReleaseCapture();
    }
    void closeMenu(bool notify,bool repaint){
        const bool wasOpen=menuView==MenuView::actions;
        const size_t index=menuIndex;
        menuView=MenuView::closed;
        menuHover=menuCandidate=-1;
        resultText.clear();resultCanUndo=false;
        cancelMenuPress();
        if(menuWindow&&IsWindowVisible(menuWindow))ShowWindow(menuWindow,SW_HIDE);
        if(wasOpen&&repaint&&!updating&&IsWindowVisible(hwnd))present();
        if(wasOpen&&notify&&onMenu)onMenu("close",index);
    }
    bool placeMenu(int left,int width,int height){
        // Anchor to the row in X but keep every candidate row unobstructed in Y.
        RECT target{left,panel.top,left,panel.bottom};
        menuPanel=place(target,work,width,height,s(4));
        if(IsRectEmpty(&menuPanel)&&width<=work.right-work.left&&height<=work.bottom-work.top){
            // A short work area can fit the menu only by covering part of the candidate list.
            const LONG x=std::clamp(static_cast<LONG>(left),work.left,work.right-width);
            const LONG y=std::clamp(panel.bottom+s(4),work.top,work.bottom-height);
            menuPanel={x,y,x+width,y+height};
        }
        if(IsRectEmpty(&menuPanel)||!ensureMenu())return false;
        SetPropW(menuWindow,L"ZapIME.EditorPID",GetPropW(hwnd,L"ZapIME.EditorPID"));
        SetPropW(menuWindow,L"ZapIME.MenuMode",reinterpret_cast<HANDLE>(
            static_cast<uintptr_t>(menuView==MenuView::actions?1:2)));
        return paintMenu()&&SetWindowPos(menuWindow,HWND_TOPMOST,0,0,0,0,
            SWP_NOACTIVATE|SWP_NOMOVE|SWP_NOSIZE|SWP_SHOWWINDOW|SWP_NOOWNERZORDER);
    }
    void openMenu(int item,size_t index){
        if(!onMenu||index>=menuFlags.size()||!focused())return;
        closeMenu(true,false);
        const auto &current=pages[page];
        const LONG left=item>=extra?more[item-extra].left:current.items[item].left;
        menuView=MenuView::actions;
        menuCandidate=item;
        menuIndex=index;
        menuGeneration=generation;
        if(!placeMenu(panel.left+left,s(216),s(155))){
            closeMenu(false,false);
            return;
        }
        present();
        onMenu("open",menuIndex);
    }
    int menuHit(POINT pt)const{
        const int width=menuPanel.right-menuPanel.left;
        if(menuView==MenuView::actions){
            for(int i=0;i<3;++i)
                if(auto row=menuRow(i,width);PtInRect(&row,pt)&&menuEnabled(i))return i;
        }else if(menuView==MenuView::result){
            if(auto row=undoRow(width);PtInRect(&row,pt)&&menuEnabled(0))return 0;
        }
        return -1;
    }
    LRESULT handleMenu(UINT msg,WPARAM wp,LPARAM lp){
        switch(msg){
        case WM_MOUSEACTIVATE:return MA_NOACTIVATE;
        case WM_NCHITTEST:{
            POINT pt{static_cast<short>(LOWORD(lp)),static_cast<short>(HIWORD(lp))};
            return PtInRect(&menuPanel,pt)?HTCLIENT:HTTRANSPARENT;
        }
        case WM_PAINT:ValidateRect(menuWindow,nullptr);return 0;
        case WM_ERASEBKGND:return 1;
        case WM_CANCELMODE:closeMenu(true,true);return 0;
        case WM_CAPTURECHANGED:menuPress=-1;return 0;
        case WM_MOUSELEAVE:
            menuHover=-1;
            menuPress=-1;
            if(menuView!=MenuView::closed&&!paintMenu())closeMenu(true,true);
            return 0;
        case WM_MOUSEMOVE:case WM_LBUTTONDOWN:case WM_LBUTTONUP:{
            if(updating||menuGeneration!=generation||!focused()||
               (menuView==MenuView::result&&GetTickCount64()>=resultExpiry)){
                closeMenu(true,true);return 0;
            }
            if(menuView==MenuView::closed)return 0;
            POINT pt{static_cast<short>(LOWORD(lp))-s(16),static_cast<short>(HIWORD(lp))-s(16)};
            const int row=menuHit(pt);
            if(msg==WM_MOUSEMOVE){
                TRACKMOUSEEVENT track{sizeof(track),TME_LEAVE,menuWindow,0};
                TrackMouseEvent(&track);
                if(row!=menuPress)menuPress=-1;
                if(row!=menuHover){
                    menuHover=row;
                    if(!paintMenu())closeMenu(true,true);
                }
            }else if(msg==WM_LBUTTONDOWN){
                if(row>=0){SetCapture(menuWindow);menuPress=row;}
            }else{
                const bool current=row>=0&&row==menuPress&&GetCapture()==menuWindow;
                cancelMenuPress();
                if(current&&onMenu){
                    const size_t index=menuView==MenuView::result?0:menuIndex;
                    const char *action=menuView==MenuView::result?"undo"
                        :row==0?(menuFlags[index]&1?"unpin":"pin"):row==1?"delete":"manage";
                    closeMenu(false,true);
                    onMenu(action,index);
                }
            }
            return 0;
        }
        }
        return DefWindowProcW(menuWindow,msg,wp,lp);
    }
    void cancelPress(){
        hover=pressed=rightPress=-1;
        if(hwnd&&GetCapture()==hwnd)ReleaseCapture();
    }
    void publishLayout(){
        auto put=[this](const wchar_t *name,uintptr_t value){
            if(value)SetPropW(hwnd,name,reinterpret_cast<HANDLE>(value));
            else RemovePropW(hwnd,name);
        };
        const bool candidate=hint.empty()&&!pages.empty();
        put(L"ZapIME.CandidateGeneration",candidate?generation:0);
        put(L"ZapIME.CandidateVertical",candidate&&vertical);
        put(L"ZapIME.CandidateDark",dark);
        put(L"ZapIME.CandidateFont",candidate?font:0);
        put(L"ZapIME.CandidateFontPixels",candidate?scaledWord:0);
        put(L"ZapIME.CandidatePageSize",candidate?pages[page].items.size():0);
        put(L"ZapIME.CandidatePage",candidate?page+1:0);
        put(L"ZapIME.CandidateDPI",dpi);
        put(L"ZapIME.CandidateHighlight",candidate?highlight+1:0);
    }
    void position(){
        closeMenu(true,false);
        cancelPress();
        if(hint.empty()&&pages.empty()){hide();return;}
        const int width=hint.empty()?pages[page].width:s(62);
        arrangeRows(width);
        if(!pages.empty()&&highlight>=pages[page].items.size()+(expanded?more.size():0))highlight=0;
        int height=s(38);
        if(hint.empty()){
            if(vertical)height=s(6)*2+static_cast<int>(pages[page].items.size())*s(verticalRow());
            else height=expanded?s(expandedTop())+rows*s(expandedRow()):s(firstHeight());
        }
        auto r=place(workAnchor(),work,width,height,s(5));
        if(IsRectEmpty(&r)){hide();return;}
        std::wstring label=hint;
        if(hint.empty()){
            const auto &p=pages[page];
            const auto numbered=numberRow(p.items.size(),more,highlight);
            auto append=[&](size_t offset){
                if(auto n=numbered.number(offset))label+=std::to_wstring(n)+L" ";
                label+=words[p.first+offset];
            };
            for(size_t i=0;i<p.items.size();++i){
                if(vertical&&i)label+=L"\n";
                append(i);label+=L"  ";
            }
            if(expanded)for(size_t i=0;i<more.size();++i){
                label+=(i==0||more[i-1].top!=more[i].top)?L"\n":L"  ";
                append(p.items.size()+i);
            }
        }
        SetWindowTextW(hwnd,label.c_str());
        publishLayout();
        layingOut=true;
        panel=r;
        if(!present())hide();
        else if(!IsWindowVisible(hwnd))ShowWindow(hwnd,SW_SHOWNOACTIVATE);
        layingOut=false;
    }
    void layout(){
        MONITORINFO mi{sizeof(mi)};
        auto monitor=MonitorFromRect(&anchor,MONITOR_DEFAULTTONEAREST);
        if(!GetMonitorInfoW(monitor,&mi)){hide();return;}
        work=mi.rcWork;
        UINT x=0,y=0;
        if(FAILED(GetDpiForMonitor(monitor,MDT_EFFECTIVE_DPI,&x,&y))||!x)x=GetDpiForWindow(hwnd);
        if(!x)x=96;
        sizeFonts(x);
        // Keep the frame and its shadow inside the monitor's work area.
        // On very small work areas, reserve the space for the candidates.
        if(work.right-work.left>=s(200)){
            work.left+=s(16);work.right-=s(16);
        }
        if(work.bottom-work.top>=s(140)){
            work.top+=s(16);work.bottom-=s(16);
        }
        if(hint.empty()){
            size_t first=pages.empty()?0:pages[page].first;
            widths.clear();widths.reserve(words.size());
            if(!measureThrough(first+count)){hide();return;}
            paginateMeasured();
            page=0;while(page+1<pages.size()&&pages[page+1].first<=first)++page;
        }
        position();
    }
    void checkPosition(){
        if(!IsWindowVisible(hwnd))return;
        RECT now{};
        if(!focused()||!GetWindowRect(editor,&now)||
            (!hint.empty()&&GetTickCount64()>=expiry)){hide();return;}
        if(menuView==MenuView::result&&GetTickCount64()>=resultExpiry)closeMenu(false,false);
        if(!EqualRect(&origin,&now)){
            OffsetRect(&anchor,now.left-origin.left,now.top-origin.top);
            origin=now;layout();
        }
    }
    LRESULT handle(UINT msg,WPARAM wp,LPARAM lp){
        switch(msg){
        case WM_MOUSEACTIVATE:return MA_NOACTIVATE;
        case WM_APP+88:if(wp==static_cast<WPARAM>(expiry))dismissHint();return 0;
        case WM_NCHITTEST:{
            POINT pt{static_cast<short>(LOWORD(lp)),static_cast<short>(HIWORD(lp))};
            return !hint.empty()||!PtInRect(&panel,pt)?HTTRANSPARENT:HTCLIENT;
        }
        case WM_ERASEBKGND:return 1;
        case WM_PAINT:ValidateRect(hwnd,nullptr);return 0;
        case WM_TIMER:if(wp==1)checkPosition();return 0;
        case WM_SETTINGCHANGE:case WM_THEMECHANGED:case WM_DISPLAYCHANGE:case WM_DPICHANGED:
            if(!layingOut&&IsWindowVisible(hwnd)){
                dark=useDark();layout();
            }
            return 0;
        case WM_CANCELMODE:dismissMenu();cancelPress();return 0;
        case WM_CAPTURECHANGED:cancelPress();return 0;
        case WM_MOUSELEAVE:
            cancelPress();if(IsWindowVisible(hwnd)&&!updating)present();return 0;
        case WM_MOUSEWHEEL:
            interacted=true;
            if(vertical&&hint.empty()&&focused())turn(GET_WHEEL_DELTA_WPARAM(wp)<0);
            return 0;
        case WM_MOUSEMOVE:case WM_LBUTTONDOWN:case WM_LBUTTONUP:
        case WM_RBUTTONDOWN:case WM_RBUTTONUP:{
            if(updating||!IsWindowVisible(hwnd))return 0;
            POINT pt{static_cast<short>(LOWORD(lp)),static_cast<short>(HIWORD(lp))};
            pt.x-=s(16);pt.y-=s(16);
            int id=hit(pt);
            if(id>=0||msg!=WM_MOUSEMOVE)interacted=true;
            if(msg==WM_MOUSEMOVE){
                TRACKMOUSEEVENT track{sizeof(track),TME_LEAVE,hwnd,0};TrackMouseEvent(&track);
                if(pressed!=id)pressed=-1;
                if(rightPress!=id)rightPress=-1;
                if(hover!=id){hover=id;present();}
            }else if(msg==WM_LBUTTONDOWN){
                dismissMenu();
                if(id>=0){SetCapture(hwnd);pressed=id;}
            }else if(msg==WM_LBUTTONUP){
                const bool valid=id>=0&&id==pressed&&GetCapture()==hwnd&&focused();
                cancelPress();
                if(!valid)return 0;
                if(id==collapse||id==expand){expanded=id==expand;highlight=0;DpiScope scope;position();}
                else if(const auto index=candidateAt(id);index!=SIZE_MAX){
                    const auto label=words[index];
                    pick(owner,index,generation,label);
                }
            }else if(msg==WM_RBUTTONDOWN){
                const auto index=candidateAt(id);
                dismissMenu();
                cancelPress();
                if(index<menuFlags.size()&&focused()){
                    SetCapture(hwnd);
                    rightPress=id;
                }
            }else{
                const bool valid=id>=0&&id==rightPress&&GetCapture()==hwnd&&focused();
                cancelPress();
                if(valid)openMenu(id,candidateAt(id));
            }
            return 0;
        }
        }
        return DefWindowProcW(hwnd,msg,wp,lp);
    }
public:
    CandidateBar(void *obj,Pick fn):owner(obj),pick(fn){}
    ~CandidateBar(){close();}
    void configure(int nextTheme,int nextFont,int nextCount,bool nextVertical){
        theme=std::clamp(nextTheme,0,2);
        font=std::clamp(nextFont,14,32);
        count=std::clamp(nextCount,3,9);
        vertical=nextVertical;
    }
    void setMenu(std::function<void(std::string,size_t)> callback,std::vector<unsigned> flags){
        if(flags.size()!=words.size()||words.empty()){
            closeMenu(true,true);
            menuFlags.clear();
            onMenu={};
            return;
        }
        onMenu=std::move(callback);
        menuFlags=std::move(flags);
    }
    void dismissMenu(){closeMenu(true,true);}
    void menuResult(std::wstring message,bool undo){
        if(!onMenu||!focused()||menuFlags.empty()||updating||!IsWindowVisible(hwnd))return;
        closeMenu(true,true);
        menuView=MenuView::result;
        menuGeneration=generation;
        resultText=std::move(message);
        resultCanUndo=undo;
        resultExpiry=GetTickCount64()+6000;
        const int width=std::min(s(348),static_cast<int>(work.right-work.left));
        if(width<s(150)||!placeMenu(panel.left,width,s(44)))closeMenu(false,false);
    }
    bool prepare(HINSTANCE instanceHandle){
        DpiScope scope;
        if(!ensure(instanceHandle))return false;
        const auto initialDpi=GetDpiForWindow(hwnd);
        sizeFonts(initialDpi?initialDpi:96);
        auto dc=GetDC(hwnd);if(!dc)return false;
        auto prior=SelectObject(dc,word.value);
        SIZE size{};
        bool ready=GetTextExtentPoint32W(dc,L"中",1,&size)!=FALSE;
        SelectObject(dc,prior);ReleaseDC(hwnd,dc);
        if(!ready)return false;
        // Exercise font fallback, the layered bitmap and
        // the compositor before accepting keys. The popup stays hidden.
        // Warm both fonts and the full candidate path (numbers, rounded
        // selection and controls), not only the small language badge.
        words={L"中",L"文",L"拼",L"音",L"字"};
        pages=paginate(std::vector<int>(words.size(),s(18)),s(640),dpi);
        if(pages.empty())return false;
        panel={0,0,pages.front().width,s(46)};
        ready=present();
        words.clear();pages.clear();
        return ready&&!IsWindowVisible(hwnd);
    }
    // Keep the last frame visible during a synchronous TSF edit, never clickable.
    // Early returns and exceptions must retire it just like an empty result.
    struct Update {
        CandidateBar &bar;
        bool finished=false;
        explicit Update(CandidateBar &b):bar(b){
            ++bar.updating;
            bar.closeMenu(true,false);
            bar.cancelPress();
        }
        Update(const Update &)=delete;
        ~Update(){if(!finished)bar.hide();--bar.updating;}
    };
    void hide(){
        closeMenu(true,false);
        menuFlags.clear();onMenu={};
        if(hwnd){KillTimer(hwnd,1);cancelPress();ShowWindow(hwnd,SW_HIDE);SetWindowTextW(hwnd,L"");}
        editor=nullptr;hint.clear();pages.clear();words.clear();more.clear();expanded=false;page=0;highlight=0;
    }
    void close(){
        closeMenu(false,false);
        if(menuWindow){auto w=menuWindow;menuWindow=nullptr;DestroyWindow(w);}
        onMenu={};
        hide();
        if(hwnd){auto w=hwnd;hwnd=nullptr;DestroyWindow(w);}
        if(atom){UnregisterClassW(className.c_str(),instance);atom=0;}
    }
    void dismissHint(){if(!hint.empty())hide();}
    void queueDismissHint(){
        if(!hint.empty())PostMessageW(hwnd,WM_APP+88,static_cast<WPARAM>(expiry),0);
    }
    size_t index(size_t local) const{
        if(pages.empty())return local<static_cast<size_t>(count)?local:SIZE_MAX;
        const auto &p=pages[page];
        const auto offset=numberRow(p.items.size(),more,highlight).index(local);
        return offset==SIZE_MAX?SIZE_MAX:p.first+offset;
    }
    size_t highlighted()const{return pages.empty()?0:pages[page].first+highlight;}
    bool promote(size_t index,size_t previous){
        if(index==previous||index>=words.size()||previous>=words.size()||interacted||updating||!hint.empty()||
           !editor||!focused()||!IsWindowVisible(hwnd)||pages.empty()||page||highlight||
           expanded||menuView!=MenuView::closed||GetCapture()==hwnd)return false;
        DpiScope scope;
        changeLeader(words,previous,index);
        if(menuFlags.size()==words.size())changeLeader(menuFlags,previous,index);
        layout();
        return true;
    }
    void navigate(bool down){
        interacted=true;
        if(menuView==MenuView::actions)dismissMenu();
        if(updating||pages.empty()||!focused())return;
        DpiScope scope;
        if(down&&!vertical&&!expanded&&canExpand)expanded=true;
        else if(down){
            if(highlight+1<pages[page].items.size()+(expanded?more.size():0))++highlight;
        }else if(highlight)--highlight;
        else expanded=false;
        position();
    }
    void turn(bool forward){
        interacted=true;
        if(menuView==MenuView::actions)dismissMenu();
        if(updating||pages.empty()||(!forward&&page==0))return;
        DpiScope scope;
        if(forward){
            const auto next=pages[page].first+pages[page].items.size();
            if(next>=words.size()||!measureThrough(next+count))return;
            paginateMeasured();
            if(page+1>=pages.size())return;
            ++page;
        }else --page;
        highlight=0;
        position();
    }
    void show(HINSTANCE dll,HWND focus,RECT rect,std::vector<std::wstring> entries,uint64_t version,std::wstring mode={}){
        if(!focus||rect.bottom<=rect.top||(entries.empty()&&mode.empty())){hide();return;}
        closeMenu(true,false);
        menuFlags.clear();onMenu={};
        DpiScope scope;
        anchor=rect;
        if(!ensure(dll)||!GetWindowRect(focus,&origin)){hide();return;}
        editor=focus;generation=version;words=std::move(entries);hint=std::move(mode);
        interacted=false;
        if(!focused()){hide();return;}
        DWORD pid=0;GetWindowThreadProcessId(editor,&pid);
        SetPropW(hwnd,L"ZapIME.EditorPID",reinterpret_cast<HANDLE>(static_cast<uintptr_t>(pid)));
        pages.clear();page=0;highlight=0;expanded=false;dark=useDark();expiry=GetTickCount64()+800;
        layout();
        if(editor)SetTimer(hwnd,1,80,nullptr);
    }
};
} // namespace zapui
