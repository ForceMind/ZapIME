// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "../PersonalRows.h"
#include <initializer_list>

namespace zaplibtest {
inline void testPersonalRanking(){
    using zaplib::Json;
    auto require=[](bool condition,const char *message){
        if(!condition)throw std::runtime_error(message);
    };
    const Json engine={{"code","yinxing"},
                       {"candidates",{"银杏","隐形","音形","隐","银行","印星"}},
                       {"complete",{true,true,true,false,true,true}},
                       {"exact",{true,true,false,true,false,true}}};
    auto row=[](const char *text,bool learned,bool pinned,int priority){
        return Json{{"text",text},{"learned",learned},{"pinned",pinned},
                    {"learning_priority",priority},{"id","fixture"},{"rev",1}};
    };
    auto lookup=[](std::initializer_list<Json> rows){
        Json values=Json::array();
        for(auto &entry:rows)values.push_back(entry);
        return Json{{"_profile","fixture.sqlite3"},{"rows",values},{"version",1}};
    };
    zaplib::PersonalRows projected;
    auto state=engine;
    projected.initialize(state);
    require(projected.rankablePrefix()==2&&!state.contains("exact"),"exact prefix metadata");
    auto missing=lookup({row("阴性",true,false,8)});
    missing.erase("_profile");
    projected.applyLookup(state,missing);
    require(!projected.available&&projected.profile.empty()&&projected.entries.size()==6,
            "ignore personal rows without a workspace");
    projected.applyLookup(state,lookup({row("隐形",true,false,0),
                                       row("音形",true,false,8),
                                       row("隐",true,false,8),
                                       row("阴性",true,false,8)}));
    require(projected.rankablePrefix()==2&&state["candidates"][0]=="银杏"&&
            projected.entries[1].source==1,"unconfirmed learning keeps engine order");
    require(projected.entries[2].source==2&&!projected.entries[2].preferred&&
            projected.entries[3].source==3&&!projected.entries[3].complete,
            "nonexact and partial rows never gain learned priority");
    require(state["candidates"][5]=="阴性"&&projected.entries[5].source==SIZE_MAX,
            "absent learned word remains a local row behind first five");

    state=engine;
    projected.initialize(state);
    projected.applyLookup(state,lookup({row("隐形",true,false,3)}));
    require(state["candidates"][0]=="隐形"&&projected.entries[0].source==1&&
            projected.entries[0].exact&&projected.entries[0].preferred&&
            projected.rankablePrefix()==0,"confirmed exact learning promotes original source");
    require(projected.change("delete",0)["id"]=="fixture","promoted learning is removable");

    state=engine;
    projected.initialize(state);
    projected.applyLookup(state,lookup({row("银行",true,true,0),
                                       row("阴性",false,false,0),
                                       row("隐形",true,false,3)}));
    require(state["candidates"][0]=="银行"&&state["candidates"][1]=="阴性"&&
            state["candidates"][2]=="隐形"&&projected.entries[0].source==4&&
            projected.entries[1].source==SIZE_MAX&&projected.entries[2].source==1&&
            projected.rankablePrefix()==0,"pinned and manual priorities precede adaptive learning");

    state=engine;
    state.erase("exact");
    projected.initialize(state);
    projected.applyLookup(state,lookup({row("隐形",true,false,8)}));
    require(projected.rankablePrefix()==0&&state["candidates"][0]=="银杏",
            "missing exact metadata cannot enable learned promotion or model ranking");
}
}
