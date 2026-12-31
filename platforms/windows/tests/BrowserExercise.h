// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// Called only after the disposable profile probe's hosted-runner, empty
// language fixture and process-local activation checks. No remote debugging.
static void browserExercise(bool edge){
    auto scope=env(L"ZAPIME_TEST_LIBRARY_ID");
    require(scope.size()==32&&zaplib::root().parent_path().filename()==L"isolated","browser_scope");
    auto dir=fs::temp_directory_path()/((edge?L"ZapIME-edge-":L"ZapIME-chrome-")+scope);
    require(fs::create_directory(dir),"browser_directory");
    auto file=dir/L"input.html";
    std::ofstream page(file);
    page<<R"HTML(<!doctype html><meta charset=utf-8><title>ZapIME-loading</title>
    <style>textarea{width:95vw;height:80vh;font-size:20px}</style>
    <textarea autofocus spellcheck="false" rows="6" cols="60"></textarea>
    <div id="rich" role="textbox" aria-multiline="true" contenteditable="true" hidden><span>SOURCE</span></div>
    <script>
    const box=document.querySelector("textarea");
    const rich=document.getElementById("rich");
    let all=false,edits=0,inputs=0,lastText=rich.textContent;
    let restored=false,earlyEdit=false;
    // Model a composer that restores the selection after the OS focus event.
    // Never repair a premature insertion or change the test text.
    window.addEventListener("focus",()=>{
      if(!all)return;
      restored=false;
      setTimeout(()=>{
        if(!document.hasFocus()||document.activeElement!==rich||edits)return;
        const range=document.createRange();range.selectNodeContents(rich);
        const sel=getSelection();sel.removeAllRanges();sel.addRange(range);
        restored=true;
      },150);
    });
    // One TSF edit can dispatch multiple input events with identical text.
    // Count actual changes, including intermediate deletions and replays.
    function trackText(){
      const next=rich.textContent;
      if(next!==lastText){if(!restored)earlyEdit=true;++edits;lastText=next}
    }
    new MutationObserver(trackText).observe(rich,{subtree:true,childList:true,characterData:true});
    let starts=0,ends=0,assistant=false;
    function report(){
      if(!rich.hidden){
        const sel=getSelection();
        let result="ZapIME-rich-check-"+[Number(document.activeElement===rich),
          Number(rich.contains(sel.focusNode)),Number(rich.textContent==="SOURCEafter"),
          Number(rich.textContent==="after"),Number(sel.isCollapsed),inputs,edits,Number(earlyEdit)].join("-");
        if(document.activeElement===rich&&sel.rangeCount===1&&rich.contains(sel.focusNode)){
          if(!all&&rich.textContent==="SOURCE")result="ZapIME-rich-ready";
          if(all&&edits===0&&sel.toString()==="SOURCE")result="ZapIME-selected-all";
          if(all&&!earlyEdit&&inputs>0&&edits===1&&rich.textContent==="SOURCEafter"&&sel.isCollapsed){
            const before=document.createRange();
            before.selectNodeContents(rich);before.setEnd(sel.focusNode,sel.focusOffset);
            if(before.toString()==="SOURCEafter")result="ZapIME-rich-appended";
          }
        }
        document.title=result;
        return;
      }
      if(assistant){
        document.title=box.value==="ASOURCEafterZ"&&box.selectionStart===12&&box.selectionEnd===12?"ZapIME-appended":
          box.value==="ASOURCEZ"&&box.selectionStart===1&&box.selectionEnd===7?"ZapIME-selected":"ZapIME-changed";
        return;
      }
      document.title=document.activeElement!==box?"ZapIME-blur":
        starts>ends?"ZapIME-composing":box.value==="\u4f60\u597d"&&starts===1&&ends===1?"ZapIME-committed":
        box.value==="\u4f60\u597dab"&&starts===1&&ends===1?"ZapIME-english":
        box.value==="\u4f60\u597dab"&&starts===2&&ends===2?"ZapIME-cancelled":
        ends?"ZapIME-ended":box.value==="nihao"?"ZapIME-raw":
        box.value?"ZapIME-other":"ZapIME-ready";
    }
    box.addEventListener("compositionstart",()=>{++starts;report()});
    box.addEventListener("compositionend",()=>{++ends;report()});
    box.oninput=box.onfocus=box.onblur=report;
    box.addEventListener("keydown",e=>{
      if(e.key==="F4"&&document.title==="ZapIME-appended"&&document.hasFocus()){
        e.preventDefault();rich.hidden=false;box.hidden=true;rich.focus();report();
      }
      if(e.key==="F2"&&document.title==="ZapIME-cancelled"&&document.hasFocus()){
        e.preventDefault();assistant=true;box.value="ASOURCEZ";box.setSelectionRange(1,7);report();
      }
    });
    rich.addEventListener("keydown",e=>{
      if(e.ctrlKey&&e.code==="KeyA"&&document.hasFocus()){
        // Like a rich chat composer, select the container, not just its text node.
        e.preventDefault();all=true;
        const r=document.createRange();r.selectNodeContents(rich);
        const sel=getSelection();sel.removeAllRanges();sel.addRange(r);report();
      }
    });
    rich.onbeforeinput=trackText;
    rich.oninput=()=>{++inputs;trackText();report()};
    rich.onfocus=report;
    // The browser may deliver input and selectionchange before final focus.
    // Re-read the real DOM; do not adjust selection, content or event count.
    setInterval(()=>{if(all)report()},60);
    document.addEventListener("selectionchange",()=>{if(assistant)report()});
    window.onload=()=>{box.focus();report()};
    </script>)HTML";
    page.close();require(page.good(),"browser_fixture");
    const fs::path executable=edge?
        fs::path(env(L"ProgramFiles(x86)"))/L"Microsoft/Edge/Application/msedge.exe":
        fs::path(env(L"ProgramFiles"))/L"Google/Chrome/Application/chrome.exe";
    std::cout<<"browser_probe browser="<<(edge?"Edge":"Chrome")<<std::endl;
    require(fs::is_regular_file(executable),"browser_installation");
    auto command=L"\""+executable.wstring()+L"\" --no-first-run --no-default-browser-check "
        L"--disable-background-networking --disable-sync --disable-background-mode --user-data-dir=\""+
        (dir/L"profile").wstring()+L"\" --app=\"file:///"+file.generic_wstring()+L"\"";
    STARTUPINFOW si{sizeof(si)};PROCESS_INFORMATION pi{};
    require(CreateProcessW(executable.c_str(),command.data(),nullptr,nullptr,FALSE,0,nullptr,dir.c_str(),&si,&pi),
            "browser_start");
    CloseHandle(pi.hThread);
    zapipc::Handle process(pi.hProcess);
    HWND window=nullptr;
    auto owns=[&](HWND h){
        DWORD pid=0;
        return h&&GetWindowThreadProcessId(h,&pid)&&pid==pi.dwProcessId&&
            WaitForSingleObject(process.h,0)==WAIT_TIMEOUT;
    };
    auto titled=[&](HWND h,const wchar_t *state){
        wchar_t title[96]{};
        return owns(h)&&GetWindowTextW(h,title,96)>0&&wcsstr(title,state)!=nullptr;
    };
    auto wait=[](auto condition,DWORD limit){
        auto until=GetTickCount64()+limit;
        do{if(condition())return true;pumpFor(25);}while(GetTickCount64()<until);
        return condition();
    };
    auto close=[&]{
        const bool sent=owns(window)&&PostMessageW(window,WM_CLOSE,0,0);
        bool exited=wait([&]{return WaitForSingleObject(process.h,0)==WAIT_OBJECT_0;},4000);
        if(!exited)std::cout<<"browser_probe close_sent="<<sent<<" owned_window="<<owns(window)<<std::endl;
        return exited;
    };
    try{
        bool sawFixture=false,foreground=false;
        const bool focused=wait([&]{
            for(HWND h=nullptr;(h=FindWindowExW(nullptr,h,L"Chrome_WidgetWin_1",nullptr));){
                if(!owns(h)||!IsWindowVisible(h))continue;
                if(!titled(h,L"ZapIME-ready")&&!titled(h,L"ZapIME-blur"))continue;
                sawFixture=true;window=h;
                if(IsIconic(h))ShowWindow(h,SW_RESTORE);
                if(GetForegroundWindow()!=h)SetForegroundWindow(h);
                foreground=GetForegroundWindow()==h;
                if(foreground)return true;
            }
            return false;
        },12000);
        if(!focused){
            std::cout<<"browser_probe fixture="<<sawFixture<<" foreground="<<foreground
                     <<" running="<<(WaitForSingleObject(process.h,0)==WAIT_TIMEOUT)<<std::endl;
            for(HWND h=nullptr;(h=FindWindowExW(nullptr,h,L"Chrome_WidgetWin_1",nullptr));){
                if(!owns(h)||!IsWindowVisible(h))continue;
                std::cout<<"browser_probe owned loading="<<titled(h,L"ZapIME-loading")
                         <<" titled="<<titled(h,L"ZapIME-")<<" minimized="<<IsIconic(h)<<std::endl;
                if(!window)window=h;
            }
        }
        require(focused,"browser_autofocus");
        auto stage=[&]{
            auto tid=GetWindowThreadProcessId(window,nullptr);
            for(HWND h=nullptr;(h=FindWindowExW(HWND_MESSAGE,h,L"STATIC",nullptr));){
                if(GetWindowThreadProcessId(h,nullptr)!=tid)continue;
                if(auto value=exercise::prop(h,L"ZapIME.Stage"))return value;
            }
            return uintptr_t{0};
        };
        auto report=[&]{
            GUITHREADINFO gui{sizeof(gui)};
            GetGUIThreadInfo(GetWindowThreadProcessId(window,nullptr),&gui);
            std::cout<<"browser_probe stage="<<stage()<<" visible="<<(editorPopup(pi.dwProcessId)!=nullptr)
                     <<" lang="<<LOWORD(reinterpret_cast<ULONG_PTR>(GetKeyboardLayout(GetWindowThreadProcessId(window,nullptr))))
                     <<" focus="<<(gui.hwndFocus&&GetAncestor(gui.hwndFocus,GA_ROOT)==window)
                     <<" ready="<<titled(window,L"ZapIME-ready")<<" composing="<<titled(window,L"ZapIME-composing")
                     <<" other="<<titled(window,L"ZapIME-other")<<" blur="<<titled(window,L"ZapIME-blur")
                     <<" ended="<<titled(window,L"ZapIME-ended")<<" raw="<<titled(window,L"ZapIME-raw")
                     <<" committed="<<titled(window,L"ZapIME-committed")<<std::endl;
        };
        auto press=[&](WORD key,bool switching=false,bool control=false){
            require(window==GetForegroundWindow()&&titled(window,L"ZapIME-"),"browser_focus");
            INPUT keys[4]{};UINT n=0;
            auto add=[&](WORD vk,DWORD flags){
                auto &k=keys[n++];k.type=INPUT_KEYBOARD;k.ki.wVk=vk;k.ki.dwFlags=flags;
                k.ki.wScan=static_cast<WORD>(MapVirtualKeyW(vk,MAPVK_VK_TO_VSC));
            };
            if(switching)add(VK_LWIN,KEYEVENTF_EXTENDEDKEY);
            else if(control)add(VK_LCONTROL,0);
            add(key,0);add(key,KEYEVENTF_KEYUP);
            if(switching)add(VK_LWIN,KEYEVENTF_EXTENDEDKEY|KEYEVENTF_KEYUP);
            else if(control)add(VK_LCONTROL,KEYEVENTF_KEYUP);
            require(SendInput(n,keys,sizeof(INPUT))==n,"browser_input");
        };
        // Autofocus can precede creation of the renderer's TSF document.
        // Click the middle of the page, then check the focused DOM element.
        pumpFor(600);
        RECT client{};POINT old{};
        require(GetClientRect(window,&client)&&GetCursorPos(&old),"browser_bounds");
        POINT at{client.right/2,client.bottom/2};
        require(ClientToScreen(window,&at)&&window==GetForegroundWindow()&&
                GetAncestor(WindowFromPoint(at),GA_ROOT)==window&&SetCursorPos(at.x,at.y),"browser_hit");
        INPUT click[2]{};click[0].type=click[1].type=INPUT_MOUSE;
        click[0].mi.dwFlags=MOUSEEVENTF_LEFTDOWN;click[1].mi.dwFlags=MOUSEEVENTF_LEFTUP;
        auto sent=SendInput(2,click,sizeof(INPUT));pumpFor(200);
        require(SetCursorPos(old.x,old.y)&&sent==2&&titled(window,L"ZapIME-ready"),"browser_click");
        report();
        // The shell may give the new foreground browser its previous input
        // source. Use ordinary switching only on this isolated app window.
        // Selection and cold service startup run on the browser UI thread.
        // Don't cycle past a pending activation, including on the final try.
        auto active=[&]{return stage()!=0&&GetForegroundWindow()==window&&titled(window,L"ZapIME-ready");};
        auto settle=[&]{
            DWORD_PTR ignored=0;
            require(owns(window)&&SendMessageTimeoutW(window,WM_NULL,0,0,SMTO_BLOCK|SMTO_ABORTIFHUNG,
                                                       2500,&ignored),"browser_ui_responsive");
        };
        wait(active,1000);
        settle();
        for(int i=0;i<4&&!active();++i){
            require(titled(window,L"ZapIME-ready"),"browser_switch_target");
            press(VK_SPACE,true);
            wait(active,2000);
            settle();report();
        }
        std::cout<<"browser_probe activation="<<stage()<<std::endl;
        require(active(),"browser_active_zapime");
        uintptr_t last=0;
        bool composing=false;
        {
            std::optional<VisibilityTrace> trace;
            for(auto key:std::string("NIHAO")){
                press(static_cast<WORD>(key));
                pumpFor(125);
                if(!last&&!editorPopup(pi.dwProcessId)){
                    report();
                    wait([&]{return editorPopup(pi.dwProcessId)!=nullptr;},1200);
                }
                report();
                auto popup=editorPopup(pi.dwProcessId);
                auto current=exercise::prop(popup,L"ZapIME.CandidateGeneration");
                std::cout<<"browser_probe stage="<<stage()<<" generation="<<current
                         <<" hides="<<(trace?trace->hides:0)<<std::endl;
                require(popup&&current>last,"browser_new_candidate_frame");
                if(!trace)trace.emplace(pi.dwProcessId);
                trace->check();last=current;
            }
            pumpFor(200);trace->check();
            composing=titled(window,L"ZapIME-composing");
        }
        press('1');
        bool committed=wait([&]{return titled(window,L"ZapIME-committed")&&!editorPopup(pi.dwProcessId);},2000);
        report();
        require(composing,"browser_composition");
        require(committed,"browser_committed_value");
        press(VK_LSHIFT);pumpFor(100);press('A');press('B');
        require(wait([&]{return titled(window,L"ZapIME-english");},2000),"browser_shift_to_english");
        press(VK_RSHIFT);pumpFor(100);press('N');
        require(wait([&]{return titled(window,L"ZapIME-composing")&&editorPopup(pi.dwProcessId);},2000),
                "browser_shift_back_to_chinese");
        press(VK_ESCAPE);
        // SendInput only queues Escape. Wait for the renderer to confirm the
        // second composition ended without changing the previous commit before
        // posting WM_CLOSE, which can otherwise overtake pending key input.
        require(wait([&]{return titled(window,L"ZapIME-cancelled")&&!editorPopup(pi.dwProcessId);},2000),
                "browser_cancel_before_close");
        settle();
        std::cout<<"PASS browser left Shift English and right Shift Chinese\n";
        if(!edge){
            press(VK_F2);
            require(wait([&]{return titled(window,L"ZapIME-selected");},2000),"browser_assistant_selection");
            settle();
            GUITHREADINFO gui{sizeof(gui)};
            require(GetForegroundWindow()==window&&GetGUIThreadInfo(0,&gui)&&owns(gui.hwndFocus),
                    "browser_assistant_focus");
            auto field=gui.hwndFocus;
            auto sink=zapquick::endpoint(GetWindowThreadProcessId(field,nullptr));
            require(sink&&owns(sink)&&SetPropW(window,L"ZapIME.Test.RestoreFocus",field)&&
                    SetPropW(field,L"ZapIME.ActivationProbe",reinterpret_cast<HANDLE>(1)),"browser_assistant_endpoint");
            driveAssistant(window,field,sink,true);
            require(wait([&]{return titled(window,L"ZapIME-appended")&&GetForegroundWindow()==window;},2000),
                    "browser_assistant_exact_body");
            std::cout<<"PASS W13.2 Chrome selected span, exact request and single append with caret"<<std::endl;
            press(VK_F4);
            require(wait([&]{return titled(window,L"ZapIME-rich-ready");},2000),"browser_rich_focus");
            press('A',false,true);
            require(wait([&]{return titled(window,L"ZapIME-selected-all");},2000),"browser_rich_ctrl_a");
            settle();
            require(GetForegroundWindow()==window&&GetGUIThreadInfo(0,&gui)&&gui.hwndFocus==field&&
                    zapquick::endpoint(GetWindowThreadProcessId(field,nullptr))==sink,"browser_rich_endpoint");
            driveAssistant(window,field,sink,true);
            auto appended=[&]{return titled(window,L"ZapIME-rich-appended")&&GetForegroundWindow()==window;};
            bool ready=wait(appended,2000);
            pumpFor(200);
            if(!ready||!appended()){
                wchar_t snapshot[96]{};
                if(owns(window))GetWindowTextW(window,snapshot,96);
                const wchar_t *prefix=L"ZapIME-rich-check-";
                std::string flags;
                if(!wcsncmp(snapshot,prefix,wcslen(prefix)))
                    for(auto c=snapshot+wcslen(prefix);*c&&(*c==L'-'||(*c>=L'0'&&*c<=L'9'));++c)
                        flags.push_back(static_cast<char>(*c));
                std::cout<<"rich final focus-inside-exact-replaced-collapsed-inputs-edits-early="<<flags
                         <<" foreground="<<(GetForegroundWindow()==window)
                         <<" selected="<<titled(window,L"ZapIME-selected-all")
                         <<" appended="<<titled(window,L"ZapIME-rich-appended")<<std::endl;
                require(false,"browser_rich_single_append_and_caret");
            }
            RemovePropW(window,L"ZapIME.Test.RestoreFocus");
            RemovePropW(field,L"ZapIME.ActivationProbe");
            std::cout<<"PASS W13.2 Chrome rich Ctrl+A, exact selection, one append and terminal caret\n";
        }
    }catch(...){
        std::cout<<"browser_probe closed_after_failure="<<close()<<std::endl;
        throw;
    }
    require(close(),"browser_exit");
    // Browser profiles remain in runner temp, outside artifacts.
    std::cout<<"PASS "<<(edge?"Edge":"Chrome")<<" TSF candidate continuity, commit and exit\n";
}
