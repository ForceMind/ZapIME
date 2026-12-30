// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "TypingJournal.h"
#include <icu.h>
#pragma comment(lib,"icu.lib")

namespace zapjournal {
// Called only for the IME's own committed prefix. No editor or key log.
inline int visible(const std::wstring &s){
    UErrorCode error=U_ZERO_ERROR;
    auto data=reinterpret_cast<const UChar*>(s.data());
    auto length=static_cast<int32_t>(s.size());
    std::unique_ptr<UBreakIterator,decltype(&ubrk_close)> iter(
        ubrk_open(UBRK_CHARACTER,"",data,length,&error),ubrk_close);
    if(!iter||U_FAILURE(error))return -1;
    int count=0;
    for(auto start=ubrk_first(iter.get()),end=ubrk_next(iter.get());end!=UBRK_DONE;
        start=end,end=ubrk_next(iter.get())){
        if(!u_isUWhiteSpace(data[start])&&!u_iscntrl(data[start]))++count;
    }
    return count;
}
struct Receipt {
    LONG64 flags=0;
    ULONGLONG last=0,elapsed=0;
    void advance(LONG64 route,bool continuing,bool allowed,ULONGLONG tick){
        if(!continuing){flags=route;last=tick;elapsed=0;}
        if(!allowed||revision(flags)!=revision(route)||!(route&(statsBit|historyBit))){
            flags=0;return;
        }
        elapsed+=std::min<ULONGLONG>(10000,tick-last);
        last=tick;
    }
    Json make(LONG64 route,const std::wstring &prefix,bool selected,uint64_t field)const{
        if(!flags||flags!=route||prefix.empty()||prefix.size()>8192||prefix.find(L'\0')!=prefix.npos)return nullptr;
        Json result={{"action","confirmed"},{"rev",revision(flags)},{"selected",selected}};
        if(flags&historyBit){result["text"]=zaplib::utf8(prefix);result["field"]=field;}
        if(flags&statsBit){result["chars"]=visible(prefix);result["elapsed"]=elapsed;}
        return result;
    }
};
}
