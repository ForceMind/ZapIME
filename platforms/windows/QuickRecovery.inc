// SPDX-License-Identifier: GPL-3.0-only
// Part of QuickClipboard. Reuse its non-activating compositor, ordered worker,
// DPI, desktop lock notifications and original TSF selection, not the clipboard data.
    struct Recovery {
        std::string app;
        Json rows=Json::array();
        unsigned rev=0;
        int group=0,index=0,focus=0,scroll=0,limit=0,base=0,count=0;
        bool copying=false;
        uint64_t verifyAt=0;
        std::set<size_t> chosen;
        std::vector<RECT> bounds;
        std::wstring text()const{
            std::wstring result;
            for(auto i:chosen)result+=zaplib::wide(rows.at(group).at("parts").at(i).at("text").get<std::string>());
            return result;
        }
    } restore;
    bool recovering()const{return !restore.app.empty();}
    void chooseGroup(int index){
        restore.group=index;restore.index=restore.focus=restore.scroll=0;
        restore.chosen.clear();restore.bounds.clear();pressed=none;
        status.clear();
    }
    void loadGroups(int start=0){
        chooseGroup(0);restore.rows=Json::array();restore.base=start;
        listError=false;
        listBusy=worker.post({Job::groups,session,++latestList,
            {{"op","list"},{"recover",true},{"app",restore.app},{"start",start}},nullptr});
        if(!listBusy){listError=true;status=L"无法读取本机记录，按回车重试";}
    }
    void onGroups(const Result &r){
        if(r.request!=latestList)return;
        listBusy=false;
        if(r.value.contains("error")){
            if(r.value.at("error")=="blocked"){finish({{"kind","close"}});return;}
            status=L"读取失败，按回车重试";listError=true;return;
        }
        restore.rows=r.value.at("rows");restore.count=r.value.at("total").get<int>();
        restore.rev=r.value.at("policy").at("rev").get<unsigned>();
        restore.verifyAt=GetTickCount64()+800;
    }
    void insertParts(bool copyOnly){
        if(listBusy||pasteBusy||restore.rows.empty()||restore.chosen.empty())return;
        const auto &row=restore.rows.at(restore.group);
        restore.copying=copyOnly;
        pasteBusy=worker.post({Job::resolve,session,latestList,
            {{"op","select"},{"app",restore.app},{"recover",true},{"rev",restore.rev},
             {"id",row.at("id")},{"version",row.at("version")},{"parts",restore.chosen}},nullptr});
        status=pasteBusy?L"正在核对所选片段…":L"操作繁忙，请重试";
    }
    void resolved(const Result &r){
        if(!pasteBusy||r.request!=latestList)return;
        pasteBusy=false;
        if(!sameTarget()||!zaplib::history::availableDesktop()||r.value.value("error","")=="blocked"){
            finish({{"kind","close"}});return;
        }
        if(r.value.contains("error")||r.value.at("expires").get<zapjournal::Tick>()<=zapjournal::now()||
           zaplib::wide(r.value.at("text").get<std::string>())!=restore.text()){
            loadGroups();status=L"记录已变化，未写入。请重新选择";return;
        }
        if(restore.copying){
            status=zaplib::history::copy(window,restore.text()).contains("error")?
                L"未能写入剪贴板，请重试":L"已复制所选片段";
            return;
        }
        const auto &row=restore.rows.at(restore.group);
        finish({{"kind","paste"},{"recovery",true},{"id",row.at("id").dump()},{"rev",row.at("version")},
                {"journalRev",restore.rev},{"text",r.value.at("text")},{"expires",r.value.at("expires")}});
    }
    void checkRecovery(){
        if(!recovering()||listBusy||pasteBusy||listError)return;
        if(!restore.rows.empty()&&restore.rows.at(restore.group).at("expires").get<zapjournal::Tick>()<=zapjournal::now()){
            loadGroups();status=L"记录已过期，请重新选择";draw();return;
        }
        if(GetTickCount64()>=restore.verifyAt){
            restore.verifyAt=GetTickCount64()+800;
            worker.post({Job::verify,session,latestList,{{"op","policy"}},nullptr});
        }
    }
    static std::wstring localTimeLabel(const Json &v,bool date){
        auto z=static_cast<time_t>(v.get<int64_t>()/1000);
        tm local{};wchar_t text[48]{};
        if(!localtime_s(&local,&z))wcsftime(text,48,date?L"%m/%d %H:%M":L"%H:%M",&local);
        return text;
    }
    static constexpr int older=81,newer=82,copyParts=83,cancelParts=84,fragment=100;
    RECT recoveryControl(int id)const{
        int w=dipWidth();
        switch(id){
        case manage:return rect(w-172,10,110,36);
        case dismiss:return rect(w-53,10,36,36);
        case older:return rect(w-99,61,38,32);
        case newer:return rect(w-54,61,38,32);
        case cancelParts:return rect(w-322,393,70,36);
        case copyParts:return rect(w-246,393,98,36);
        case paste:return rect(w-138,393,120,36);
        case retry:return rect(20,182,w-40,70);
        }
        return {};
    }
    int hitRecovery(POINT point)const{
        for(int id:{static_cast<int>(manage),static_cast<int>(dismiss),older,newer,cancelParts,copyParts,static_cast<int>(paste)}){
            auto bounds=recoveryControl(id);if(PtInRect(&bounds,point))return id;
        }
        if(listError)return retry;
        if(point.y<s(102)||point.y>=s(344))return none;
        for(size_t i=0;i<restore.bounds.size();++i)if(PtInRect(&restore.bounds[i],point))return fragment+static_cast<int>(i);
        return none;
    }
    void partAction(int item){
        if(item==dismiss||item==cancelParts){finish({{"kind","close"}});return;}
        if(item==manage){finish({{"kind","manageHistory"}});return;}
        if(pasteBusy||listBusy)return;
        if(item==retry){loadGroups();return;}
        if(item==older||item==newer){
            int pos=restore.group+(item==older?1:-1);
            if(pos>=0&&pos<static_cast<int>(restore.rows.size()))chooseGroup(pos);
            else if(pos<0&&restore.base>0)loadGroups(std::max(0,restore.base-12));
            else if(restore.base+pos<restore.count&&pos>=0)loadGroups(restore.base+pos);
        }else if(item>=fragment){
            if(restore.rows.empty())return;
            auto index=static_cast<size_t>(item-fragment);
            if(index>=restore.rows.at(restore.group).at("parts").size())return;
            restore.index=item-fragment;restore.focus=0;
            if(!restore.chosen.erase(index))restore.chosen.insert(index);
            status.clear();
        }else if(item==copyParts||item==paste)insertParts(item==copyParts);
    }
    void recoveryKey(UINT key){
        if(key==VK_ESCAPE){partAction(cancelParts);return;}
        if(key==VK_TAB){restore.focus=(restore.focus+1)%7;return;}
        if(pasteBusy||listBusy)return;
        if(key==VK_LEFT||key==VK_RIGHT){partAction(key==VK_LEFT?older:newer);return;}
        if(key==VK_PRIOR||key==VK_NEXT){
            restore.scroll=std::clamp(restore.scroll+(key==VK_NEXT?1:-1)*s(180),0,restore.limit);return;
        }
        if(key==VK_UP||key==VK_DOWN){
            if(restore.bounds.empty())return;
            restore.focus=0;
            restore.index=std::clamp(restore.index+(key==VK_UP?-1:1),0,static_cast<int>(restore.bounds.size())-1);
            auto &rc=restore.bounds.at(restore.index);
            if(rc.top<s(102)||rc.bottom>s(344))restore.scroll=std::clamp(restore.scroll+int(rc.top)-s(102),0,restore.limit);
        }else if(key==VK_SPACE||key==VK_RETURN){
            if(listError){loadGroups();return;}
            const int order[]={key==VK_SPACE?fragment+restore.index:static_cast<int>(paste),
                cancelParts,copyParts,paste,manage,older,newer};
            partAction(order[restore.focus]);
        }
    }
    void presentRecovery(HDC dc){
        const auto p=colors(night);const int w=dipWidth();
        auto controlText=[&](int id,const wchar_t *name,int tabIndex,bool enabled=true,bool blue=false){
            auto r=recoveryControl(id);
            const bool focus=restore.focus==tabIndex;
            auto bg=blue&&enabled?p.accent:(hovered==id||focus)?p.button:p.bg;
            rounding(dc,r,bg,focus?p.accent:blue||id==copyParts?p.border:bg);
            label(dc,r,name,normal.value,!enabled?p.disabled:blue?p.selected:p.accent,DT_CENTER);
        };
        bolt(dc,p.accent);label(dc,rect(53,6,w-238,42),L"找回输入",title.value,p.fg);
        controlText(manage,L"全部历史",4);controlText(dismiss,L"×",-1);
        segment(dc,0,53,w,53,p.border);
        const bool ready=!restore.rows.empty();
        const auto app=zaplib::wide(restore.app);
        label(dc,rect(22,57,138,37),app,normal.value,p.fg);
        controlText(older,L"‹",5,restore.base+restore.group+1<restore.count);
        controlText(newer,L"›",6,restore.base+restore.group>0);
        restore.bounds.clear();
        if(ready){
            const auto &row=restore.rows.at(restore.group);
            const auto &parts=row.at("parts");
            label(dc,rect(166,57,w-270,37),localTimeLabel(parts.at(0).at("at"),true)+L" – "+
                  localTimeLabel(row.at("last"),false)+L"    "+std::to_wstring(restore.base+restore.group+1)+
                  L" / "+std::to_wstring(restore.count),detailFont.value,p.number);
            auto saved=SaveDC(dc);
            IntersectClipRect(dc,0,s(102),width,s(344));
            SelectObject(dc,normal.value);
            LONG top=s(103)-restore.scroll;
            for(size_t i=0;i<parts.size();++i){
                const auto &part=parts.at(i);
                auto text=zaplib::wide(part.at("text").get<std::string>());
                UINT flags=DT_WORDBREAK|DT_EDITCONTROL|DT_NOPREFIX;
                RECT body{LONG(s(62)),top+s(30),width-s(32),top+s(31)};
                DrawTextW(dc,text.c_str(),static_cast<int>(text.size()),&body,flags|DT_CALCRECT);
                RECT block{LONG(s(18)),top,width-s(18),std::max<LONG>(top+s(73),body.bottom+s(14))};
                restore.bounds.push_back(block);body.right=width-s(32);body.bottom=block.bottom-s(6);
                const bool checked=restore.chosen.count(i)>0;
                if(block.bottom>=s(102)&&block.top<s(344)){
                    rounding(dc,block,checked||hovered==fragment+int(i)?p.button:p.bg,
                        !restore.focus&&restore.index==int(i)?p.accent:p.border);
                    RECT cb{LONG(s(32)),top+s(12),LONG(s(50)),top+s(30)};
                    rounding(dc,cb,checked?p.accent:p.bg,checked?p.accent:p.number,4);
                    if(checked)label(dc,cb,L"✓",detailFont.value,p.selected,DT_CENTER);
                    label(dc,{LONG(s(62)),top+s(7),width-s(28),top+s(28)},localTimeLabel(part.at("at"),false),detailFont.value,p.number);
                    SetTextColor(dc,p.fg);
                    DrawTextW(dc,text.c_str(),static_cast<int>(text.size()),&body,flags);
                }
                top=block.bottom+s(8);
            }
            RestoreDC(dc,saved);
            restore.limit=std::max(0,int(top)+restore.scroll-s(346));
            if(restore.limit){
                const int thumb=std::max(s(18),s(240)*s(240)/(restore.limit+s(240)));
                LONG y=s(102)+MulDiv(restore.scroll,s(240)-thumb,restore.limit);
                fill(dc,{width-s(11),y,width-s(7),y+thumb},p.border);
            }
        }else label(dc,recoveryControl(retry),listBusy?L"正在读取本机记录…":
            listError?L"读取失败，点击重试":L"此应用暂无可找回的内容",normal.value,p.number,DT_CENTER);
        const auto count=restore.chosen.size();
        label(dc,rect(22,345,w-40,35),status.empty()?L"插入位置    "+app+L" 的当前光标处":status,detailFont.value,p.number);
        segment(dc,0,381,w,381,p.border);
        label(dc,rect(20,389,w-343,42),L"已选 "+std::to_wstring(count)+L" 段  ·  "+
            std::to_wstring(std::max(0,zapjournal::visible(restore.text())))+L" 字",normal.value,p.accent);
        controlText(cancelParts,L"取消",1);controlText(copyParts,L"复制",2,count&&!pasteBusy);
        controlText(paste,L"插入所选",3,count&&!pasteBusy,true);
    }
