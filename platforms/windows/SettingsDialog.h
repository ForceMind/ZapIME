// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "Settings.h"
#include <commctrl.h>
#include <dwmapi.h>
#include <algorithm>
#include <array>
#include <string>
#pragma comment(lib,"comctl32.lib")
#pragma comment(lib,"dwmapi.lib")

namespace zapset {
namespace option_dialog {

enum class Field { fuzzy, shift, marks, clip };
constexpr int fuzzyFirst = 460;
constexpr int fuzzyCount = 466;
constexpr int shiftFirst = 470;
constexpr int recorder = 480;
constexpr int feedback = 481;
constexpr int recordAgain = 482;
constexpr int oldBinding = 483;
constexpr int introduction = 484;
constexpr int firstLabel = 485;
constexpr int secondLabel = 486;
constexpr std::array<const wchar_t *,6> readings{
    L"z / zh", L"c / ch", L"s / sh", L"an / ang", L"en / eng", L"in / ing"
};
constexpr std::array<const wchar_t *,3> shifts{
    L"任一侧 Shift", L"仅左 Shift", L"仅右 Shift"
};

struct Dialog {
    Field field;
    int original;
    int other;
    bool dark;
    bool highContrast = false;
    bool accepted = false;
    int proposed = 0;
    UINT dpi = 96;
    HWND hwnd = nullptr;
    HFONT font = nullptr;
    HBRUSH brush = nullptr;
    enum class Check { empty, reserved, conflict, occupied, valid };
    Check check = Check::empty;

    Dialog(Field option,int old,int conflicting,bool night)
        :field(option),original(old),other(conflicting),dark(night) {}

    ~Dialog() {
        if(font) DeleteObject(font);
        if(brush) DeleteObject(brush);
    }

    bool isRecorder() const {
        return field == Field::marks || field == Field::clip;
    }

    int scale(int dip) const {
        return MulDiv(dip,static_cast<int>(dpi),96);
    }

    COLORREF background() const {
        if(highContrast) return GetSysColor(COLOR_WINDOW);
        return dark ? RGB(38,42,49) : RGB(255,255,255);
    }

    COLORREF ink() const {
        if(highContrast) return GetSysColor(COLOR_WINDOWTEXT);
        return dark ? RGB(243,247,255) : RGB(19,38,65);
    }

    COLORREF accent() const {
        if(highContrast) return GetSysColor(COLOR_HIGHLIGHT);
        return dark ? RGB(162,199,255) : RGB(18,85,214);
    }

    COLORREF subtle() const {
        if(highContrast) return GetSysColor(COLOR_GRAYTEXT);
        return dark ? RGB(182,197,218) : RGB(82,99,122);
    }

    COLORREF issue() const {
        if(highContrast) return GetSysColor(COLOR_WINDOWTEXT);
        return dark ? RGB(248,170,164) : RGB(168,43,52);
    }

    COLORREF outline() const {
        if(highContrast) return GetSysColor(COLOR_WINDOWTEXT);
        return dark ? RGB(98,108,126) : RGB(158,180,210);
    }

    void position(int id,int x,int y,int w,int h) const {
        MoveWindow(GetDlgItem(hwnd,id),scale(x),scale(y),scale(w),scale(h),TRUE);
    }

    void layout() const {
        position(introduction,22,16,468,27);
        if(field == Field::fuzzy) {
            for(int i=0;i<static_cast<int>(readings.size());++i)
                position(fuzzyFirst+i,22+157*(i%3),61+39*(i/3),147,28);
            position(fuzzyCount,22,151,180,35);
            position(IDCANCEL,299,151,86,35);
            position(IDOK,396,151,93,35);
        } else if(field == Field::shift) {
            for(int i=0;i<static_cast<int>(shifts.size());++i)
                position(shiftFirst+i,22,51+i*36,470,27);
            position(IDCANCEL,299,165,86,35);
            position(IDOK,396,165,93,35);
        } else {
            position(firstLabel,22,53,140,29);
            position(oldBinding,174,53,315,29);
            position(secondLabel,22,95,140,37);
            position(recorder,174,95,315,37);
            position(feedback,22,143,468,38);
            position(IDCANCEL,207,196,80,35);
            position(recordAgain,297,196,93,35);
            position(IDOK,400,196,89,35);
        }
    }

    void setFont() {
        auto fresh = CreateFontW(-scale(15),0,0,0,FW_NORMAL,FALSE,FALSE,FALSE,
                                 DEFAULT_CHARSET,OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,
                                 CLEARTYPE_QUALITY,DEFAULT_PITCH,L"Microsoft YaHei UI");
        if(!fresh) return;
        for(HWND child=GetWindow(hwnd,GW_CHILD);child;child=GetWindow(child,GW_HWNDNEXT))
            SendMessageW(child,WM_SETFONT,reinterpret_cast<WPARAM>(fresh),TRUE);
        if(font) DeleteObject(font);
        font = fresh;
    }

    HWND control(const wchar_t *className,const wchar_t *label,int id,DWORD style) const {
        auto child = CreateWindowExW(0,className,label,WS_CHILD|WS_VISIBLE|style,0,0,0,0,
            hwnd,reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),GetModuleHandleW(nullptr),nullptr);
        if(!child ||
           !SetPropW(child,L"ZapIME.PrivateEdit",reinterpret_cast<HANDLE>(1)) ||
           (isRecorder() && !SetPropW(child,L"ZapIME.RecordShortcut",reinterpret_cast<HANDLE>(1))))
            throw std::runtime_error("option dialog control");
        return child;
    }

    void label(int id,const wchar_t *value) const {
        control(L"STATIC",value,id,SS_NOPREFIX);
    }

    HWND button(int id,const wchar_t *value,DWORD style=BS_OWNERDRAW) const {
        return control(L"BUTTON",value,id,WS_TABSTOP|style);
    }

    static LRESULT CALLBACK checkProc(HWND child,UINT msg,WPARAM arg,LPARAM data,
                                      UINT_PTR,DWORD_PTR payload) {
        auto &dialog = *reinterpret_cast<Dialog *>(payload);
        if(msg == WM_NCDESTROY) RemoveWindowSubclass(child,checkProc,1);
        if(msg != WM_PAINT) return DefSubclassProc(child,msg,arg,data);

        PAINTSTRUCT paint{};
        auto dc = BeginPaint(child,&paint);
        RECT client{};
        GetClientRect(child,&client);
        FillRect(dc,&client,dialog.brush ? dialog.brush : GetSysColorBrush(COLOR_WINDOW));
        const bool checked = SendMessageW(child,BM_GETCHECK,0,0) == BST_CHECKED;
        const bool radio = (GetWindowLongPtrW(child,GWL_STYLE) & BS_TYPEMASK) == BS_AUTORADIOBUTTON;
        const int width = dialog.scale(16);
        const int top = (client.bottom-width)/2;
        const int left = dialog.scale(2);
        const auto frame = checked ? dialog.accent() : dialog.outline();
        const auto marker = RGB(18,32,51);
        auto pen = CreatePen(PS_SOLID,dialog.scale(1),frame);
        auto solid = CreateSolidBrush(checked ? frame : dialog.background());
        auto oldPen = SelectObject(dc,pen);
        auto oldBrush = SelectObject(dc,solid);
        if(radio) Ellipse(dc,left,top,left+width,top+width);
        else RoundRect(dc,left,top,left+width,top+width,dialog.scale(4),dialog.scale(4));
        if(checked) {
            auto markPen = CreatePen(PS_SOLID,dialog.scale(2),marker);
            SelectObject(dc,markPen);
            if(radio) {
                auto markBrush = CreateSolidBrush(marker);
                SelectObject(dc,markBrush);
                const auto inset = dialog.scale(5);
                Ellipse(dc,left+inset,top+inset,left+width-inset,top+width-inset);
                SelectObject(dc,solid);
                DeleteObject(markBrush);
            } else {
                MoveToEx(dc,left+dialog.scale(3),top+dialog.scale(8),nullptr);
                LineTo(dc,left+dialog.scale(7),top+dialog.scale(12));
                LineTo(dc,left+dialog.scale(13),top+dialog.scale(4));
            }
            SelectObject(dc,pen);
            DeleteObject(markPen);
        }
        SelectObject(dc,oldPen);
        SelectObject(dc,oldBrush);
        DeleteObject(pen);
        DeleteObject(solid);

        wchar_t title[64]{};
        GetWindowTextW(child,title,static_cast<int>(std::size(title)));
        auto oldFont = dialog.font ? SelectObject(dc,dialog.font) : nullptr;
        RECT text = client;
        text.left += dialog.scale(25);
        SetBkMode(dc,TRANSPARENT);
        SetTextColor(dc,dialog.ink());
        DrawTextW(dc,title,-1,&text,DT_SINGLELINE|DT_LEFT|DT_VCENTER|DT_NOPREFIX);
        if(GetFocus() == child) DrawFocusRect(dc,&client);
        if(oldFont) SelectObject(dc,oldFont);
        EndPaint(child,&paint);
        return 0;
    }

    void paintCheckInDark(HWND child) {
        // Keep native checkbox and radio behavior and accessibility state.
        if(dark && !highContrast)
            SetWindowSubclass(child,checkProc,1,reinterpret_cast<DWORD_PTR>(this));
    }

    void setRecorderStatus(Check next,int key=0) {
        check = next;
        proposed = key;
        auto caption = key ? keyName(key) : L"按下新组合键";
        SetDlgItemTextW(hwnd,recorder,caption.c_str());
        const wchar_t *hint = L"按 Esc 可取消修改。";
        if(check == Check::valid) hint = L"可以保存这组快捷键。";
        if(check == Check::reserved) hint = L"这组按键不能使用，请换一组。";
        if(check == Check::occupied) hint = key==assistantKey()?L"已用于「闪电助手」，请换一组。":
            L"组合键已被占用，请换一组。原快捷键仍可用。";
        if(check == Check::conflict) {
            hint = field == Field::marks ? L"已用于「打开快捷浮窗」，请换一组。"
                                         : L"已用于「切换中英文标点」，请换一组。";
        }
        SetDlgItemTextW(hwnd,feedback,hint);
        EnableWindow(GetDlgItem(hwnd,IDOK),check == Check::valid);
        InvalidateRect(GetDlgItem(hwnd,feedback),nullptr,TRUE);
        InvalidateRect(GetDlgItem(hwnd,recorder),nullptr,TRUE);
    }

    void record(WPARAM key,LPARAM flags) {
        if(flags & (1L << 30)) return;
        switch(key) {
        case VK_CONTROL: case VK_LCONTROL: case VK_RCONTROL:
        case VK_SHIFT: case VK_LSHIFT: case VK_RSHIFT:
        case VK_MENU: case VK_LMENU: case VK_RMENU:
        case VK_LWIN: case VK_RWIN:
            return;
        default:
            break;
        }
        const int value = chord(key);
        if(!validChord(value)) setRecorderStatus(Check::reserved);
        else if(value == other) setRecorderStatus(Check::conflict,value);
        else if(value!=original&&(value==assistantKey()||(field==Field::clip&&!zapset::available(value))))
            setRecorderStatus(Check::occupied,value);
        else setRecorderStatus(Check::valid,value);
    }

    static LRESULT CALLBACK captureProc(HWND child,UINT msg,WPARAM key,LPARAM flags,
                                        UINT_PTR,DWORD_PTR data) {
        auto &dialog = *reinterpret_cast<Dialog *>(data);
        switch(msg) {
        case zapset::recordedAssistant:
            if(child==GetFocus()&&key==static_cast<WPARAM>(assistantKey()))
                dialog.setRecorderStatus(Check::occupied,static_cast<int>(key));
            return 0;
        case WM_GETDLGCODE:
            // Keep Tab available for ordinary focus traversal.
            if(key == VK_TAB && GetKeyState(VK_CONTROL) >= 0 && GetKeyState(VK_MENU) >= 0)
                return 0;
            return DLGC_WANTALLKEYS;
        case WM_KEYDOWN: case WM_SYSKEYDOWN:
            if(key == VK_ESCAPE) EndDialog(dialog.hwnd,IDCANCEL);
            else if(key == VK_RETURN && dialog.check == Check::valid &&
                    GetKeyState(VK_CONTROL) >= 0 && GetKeyState(VK_SHIFT) >= 0 &&
                    GetKeyState(VK_MENU) >= 0)
                EndDialog(dialog.hwnd,IDOK);
            else dialog.record(key,flags);
            return 0;
        case WM_KEYUP: case WM_SYSKEYUP: case WM_CHAR: case WM_SYSCHAR:
            return 0;
        case WM_NCDESTROY:
            RemoveWindowSubclass(child,captureProc,1);
            break;
        }
        return DefSubclassProc(child,msg,key,flags);
    }

    void updateCount() const {
        unsigned count = 0;
        for(int i=0;i<static_cast<int>(readings.size());++i)
            if(IsDlgButtonChecked(hwnd,fuzzyFirst+i) == BST_CHECKED) ++count;
        const auto summary = L"已选择 " + std::to_wstring(count) + L" 组";
        SetDlgItemTextW(hwnd,fuzzyCount,summary.c_str());
    }

    void initialize(HWND win) {
        hwnd = win;
        dpi = GetDpiForWindow(hwnd);
        if(!dpi) dpi = 96;
        HIGHCONTRASTW hc{sizeof(hc)};
        highContrast = SystemParametersInfoW(SPI_GETHIGHCONTRAST,sizeof(hc),&hc,0) &&
                       (hc.dwFlags & HCF_HIGHCONTRASTON);
        BOOL titleDark = dark && !highContrast;
        DwmSetWindowAttribute(hwnd,DWMWA_USE_IMMERSIVE_DARK_MODE,&titleDark,sizeof(titleDark));
        brush = CreateSolidBrush(background());
        int height = 204;
        HWND first = nullptr;
        if(field == Field::fuzzy) {
            SetWindowTextW(hwnd,L"模糊音");
            label(introduction,L"只合并勾选的读音。全部取消即关闭模糊音。");
            for(int i=0;i<static_cast<int>(readings.size());++i) {
                HWND checkbox = button(fuzzyFirst+i,readings[i],BS_AUTOCHECKBOX);
                if(!first) first = checkbox;
                paintCheckInDark(checkbox);
                CheckDlgButton(hwnd,fuzzyFirst+i,original & (1 << i) ? BST_CHECKED : BST_UNCHECKED);
            }
            label(fuzzyCount,L"");
            updateCount();
        } else if(field == Field::shift) {
            height = 217;
            SetWindowTextW(hwnd,L"切换中英文");
            label(introduction,L"单按并松开所选 Shift 键时切换中英文。");
            for(int i=0;i<static_cast<int>(shifts.size());++i) {
                auto radio = control(L"BUTTON",shifts[i],shiftFirst+i,BS_AUTORADIOBUTTON|
                                     (i==0 ? WS_GROUP : 0)|(i==original ? WS_TABSTOP : 0));
                paintCheckInDark(radio);
            }
            const int selected = std::clamp(original,0,2);
            CheckRadioButton(hwnd,shiftFirst,shiftFirst+2,shiftFirst+selected);
            first = GetDlgItem(hwnd,shiftFirst+selected);
        } else {
            height = 249;
            SetWindowTextW(hwnd,field == Field::marks ? L"修改快捷键 · 切换中英文标点"
                                                      : L"修改快捷键 · 打开快捷浮窗");
            label(introduction,L"在下方按新组合键，然后确认保存。");
            label(firstLabel,L"当前快捷键");
            label(oldBinding,keyName(original).c_str());
            label(secondLabel,L"新快捷键");
            label(feedback,L"");
            first = button(recorder,L"按下新组合键");
            if(!SetWindowSubclass(first,captureProc,1,reinterpret_cast<DWORD_PTR>(this)))
                throw std::runtime_error("option dialog capture");
        }
        button(IDCANCEL,L"取消",BS_OWNERDRAW|WS_GROUP);
        if(isRecorder()) button(recordAgain,L"重新录入");
        button(IDOK,L"保存");
        if(isRecorder()) setRecorderStatus(Check::empty);
        SendMessageW(hwnd,DM_SETDEFID,IDOK,0);
        setFont();

        // Position within the owner's monitor in physical pixels.
        const auto owner = GetWindow(hwnd,GW_OWNER);
        RECT ownerRect{};
        if(!owner || !GetWindowRect(owner,&ownerRect)) GetWindowRect(hwnd,&ownerRect);
        RECT window{0,0,scale(512),scale(height)};
        AdjustWindowRectExForDpi(&window,static_cast<DWORD>(GetWindowLongPtrW(hwnd,GWL_STYLE)),FALSE,
                                 static_cast<DWORD>(GetWindowLongPtrW(hwnd,GWL_EXSTYLE)),dpi);
        const LONG w = window.right-window.left;
        const LONG h = window.bottom-window.top;
        LONG x = ownerRect.left+(ownerRect.right-ownerRect.left-w)/2;
        LONG y = ownerRect.top+(ownerRect.bottom-ownerRect.top-h)/2;
        MONITORINFO monitor{sizeof(monitor)};
        if(GetMonitorInfoW(MonitorFromRect(&ownerRect,MONITOR_DEFAULTTONEAREST),&monitor)) {
            x = std::clamp(x,monitor.rcWork.left,std::max(monitor.rcWork.left,monitor.rcWork.right-w));
            y = std::clamp(y,monitor.rcWork.top,std::max(monitor.rcWork.top,monitor.rcWork.bottom-h));
        }
        SetWindowPos(hwnd,nullptr,x,y,w,h,SWP_NOZORDER|SWP_NOACTIVATE);
        layout();
        SetFocus(first);
    }

    void draw(const DRAWITEMSTRUCT &item) const {
        if(item.CtlType != ODT_BUTTON) return;
        const bool capture = item.CtlID == recorder;
        const bool disabled = (item.itemState & ODS_DISABLED) != 0;
        const bool primary = !disabled && item.CtlID == IDOK;
        const bool error = capture && (check == Check::conflict || check == Check::reserved || check == Check::occupied);
        auto border = error ? issue() : outline();
        auto fill = primary ? accent() : background();
        COLORREF text = disabled ? subtle() : ink();
        if(primary) text = highContrast ? GetSysColor(COLOR_HIGHLIGHTTEXT)
                                       : dark ? RGB(18,32,51) : RGB(255,255,255);
        if(item.itemState & ODS_SELECTED) border = accent();
        FillRect(item.hDC,&item.rcItem,brush ? brush : GetSysColorBrush(COLOR_WINDOW));
        auto pen = CreatePen(PS_SOLID,scale(1),primary ? accent() : border);
        auto areaBrush = CreateSolidBrush(fill);
        auto oldPen = SelectObject(item.hDC,pen);
        auto oldBrush = SelectObject(item.hDC,areaBrush);
        RECT r = item.rcItem;
        RoundRect(item.hDC,r.left,r.top,r.right,r.bottom,scale(11),scale(11));
        SelectObject(item.hDC,oldBrush);
        SelectObject(item.hDC,oldPen);
        DeleteObject(areaBrush);
        DeleteObject(pen);
        wchar_t name[128]{};
        GetWindowTextW(item.hwndItem,name,static_cast<int>(std::size(name)));
        SetBkMode(item.hDC,TRANSPARENT);
        SetTextColor(item.hDC,text);
        DrawTextW(item.hDC,name,-1,&r,DT_SINGLELINE|DT_CENTER|DT_VCENTER|DT_NOPREFIX|DT_END_ELLIPSIS);
        if(item.itemState & ODS_FOCUS) {
            InflateRect(&r,-scale(4),-scale(4));
            DrawFocusRect(item.hDC,&r);
        }
    }

    INT_PTR message(UINT cmd,WPARAM arg,LPARAM data) {
        switch(cmd) {
        case WM_ACTIVATE:
            if(isRecorder() && !accepted && LOWORD(arg) == WA_INACTIVE)
                EndDialog(hwnd,IDCANCEL);
            break;
        case WM_CLOSE:
            EndDialog(hwnd,IDCANCEL);
            return TRUE;
        case WM_DPICHANGED: {
            dpi = HIWORD(arg);
            auto slot = reinterpret_cast<RECT *>(data);
            SetWindowPos(hwnd,nullptr,slot->left,slot->top,slot->right-slot->left,
                         slot->bottom-slot->top,SWP_NOZORDER|SWP_NOACTIVATE);
            setFont();
            layout();
            return TRUE;
        }
        case WM_CTLCOLORDLG:
        case WM_CTLCOLORSTATIC:
        case WM_CTLCOLORBTN: {
            auto hdc = reinterpret_cast<HDC>(arg);
            int id = cmd == WM_CTLCOLORDLG ? 0 : GetDlgCtrlID(reinterpret_cast<HWND>(data));
            COLORREF text = ink();
            if(id == fuzzyCount) text = accent();
            if(id == feedback) text = check == Check::conflict || check == Check::reserved || check == Check::occupied ? issue() : subtle();
            SetBkColor(hdc,background());
            SetTextColor(hdc,text);
            return reinterpret_cast<INT_PTR>(brush ? brush : GetSysColorBrush(COLOR_WINDOW));
        }
        case WM_DRAWITEM:
            if(data) draw(*reinterpret_cast<DRAWITEMSTRUCT *>(data));
            return TRUE;
        case WM_COMMAND: {
            const auto id = LOWORD(arg);
            if(id == IDCANCEL) {
                EndDialog(hwnd,IDCANCEL);
                return TRUE;
            }
            if(id == IDOK) {
                if(isRecorder() && check != Check::valid) return TRUE;
                if(field == Field::fuzzy) {
                    proposed = 0;
                    for(int i=0;i<static_cast<int>(readings.size());++i)
                        if(IsDlgButtonChecked(hwnd,fuzzyFirst+i) == BST_CHECKED) proposed |= 1 << i;
                } else if(field == Field::shift) {
                    for(int i=0;i<static_cast<int>(shifts.size());++i)
                        if(IsDlgButtonChecked(hwnd,shiftFirst+i) == BST_CHECKED) proposed = i;
                }
                // Ending the modal window deactivates it synchronously. Do not
                // let that notification turn a confirmed recording into Cancel.
                accepted = true;
                EndDialog(hwnd,IDOK);
                return TRUE;
            }
            if(field == Field::fuzzy && id >= fuzzyFirst && id < fuzzyCount) {
                updateCount();
                return TRUE;
            }
            if(isRecorder() && id == recordAgain) {
                setRecorderStatus(Check::empty);
                SetFocus(GetDlgItem(hwnd,recorder));
                return TRUE;
            }
            break;
        }
        }
        return FALSE;
    }

    static INT_PTR CALLBACK proc(HWND dialog,UINT msg,WPARAM arg,LPARAM data) {
        auto *self = reinterpret_cast<Dialog *>(GetWindowLongPtrW(dialog,DWLP_USER));
        try {
            if(msg == WM_INITDIALOG) {
                self = reinterpret_cast<Dialog *>(data);
                SetWindowLongPtrW(dialog,DWLP_USER,reinterpret_cast<LONG_PTR>(self));
                self->initialize(dialog);
                return FALSE; // initialize selected the first focus target
            }
            return self ? self->message(msg,arg,data) : FALSE;
        } catch(...) {
            EndDialog(dialog,IDCANCEL);
            return TRUE;
        }
    }
};

struct alignas(DWORD) Template {
    DLGTEMPLATE dialog;
    WORD menu;
    WORD cls;
    WORD caption;
};

} // namespace option_dialog

inline bool editOption(HWND owner,Settings &draft,const std::string &field,bool dark) {
    using namespace option_dialog;
    if(!owner || !IsWindowEnabled(owner)) return false;
    auto option = Field::fuzzy;
    auto slot = &draft.fuzzy;
    int other = 0;
    if(field == "shift") {
        option = Field::shift;
        slot = &draft.shift;
    } else if(field == "marks") {
        option = Field::marks;
        slot = &draft.marks;
        other = draft.clip;
    } else if(field == "clip") {
        option = Field::clip;
        slot = &draft.clip;
        other = draft.marks;
    } else if(field != "fuzzy") {
        return false;
    }
    Dialog editor(option,*slot,other,dark);
    Template resource{};
    resource.dialog.style = DS_MODALFRAME|DS_CENTER|WS_POPUP|WS_CAPTION|WS_SYSMENU;
    resource.dialog.cx = 255;
    resource.dialog.cy = 115;
    if(DialogBoxIndirectParamW(GetModuleHandleW(nullptr),&resource.dialog,owner,Dialog::proc,
                               reinterpret_cast<LPARAM>(&editor)) != IDOK) return false;
    *slot = editor.proposed;
    return true;
}

} // namespace zapset
