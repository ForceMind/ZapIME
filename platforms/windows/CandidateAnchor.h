// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <windows.h>
#include <msctf.h>
#include <cstdint>

namespace zapui {
// A browser may not have laid out the new end of an existing composition
// inside the write lock. Prefer a fresh anchor at its unchanged start. Only
// geometry may survive a layout gap, never text, selection or candidate IDs.
class CandidateAnchor {
    HWND editor=nullptr;
    RECT window{},last{};
    uint64_t stamp=0;
    ULONGLONG measured=0;
public:
    void clear(){editor=nullptr;}
    template<class StartRect>
    bool locate(HWND focus,const RECT &bounds,uint64_t epoch,ULONGLONG now,
                HRESULT result,BOOL clipped,RECT &rect,StartRect start){
        auto temporary=[](HRESULT hr,const RECT &r){
            return hr==TF_E_NOLAYOUT||(hr==S_OK&&r.bottom<=r.top);
        };
        if(!clipped&&temporary(result,rect)){
            rect={};
            result=start(rect,clipped);
            if(!clipped&&temporary(result,rect)&&focus&&editor==focus&&
               epoch==stamp+1&&now-measured<=180&&EqualRect(&bounds,&window)){
                rect=last;
                stamp=epoch; // Never extend the lifetime of the measurement.
                return true;
            }
        }
        if(!focus||clipped||result!=S_OK||rect.bottom<=rect.top){
            clear();
            return false;
        }
        editor=focus;window=bounds;last=rect;stamp=epoch;measured=now;
        return true;
    }
};
}
