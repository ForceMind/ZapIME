// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <windows.h>
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace zapui {
// One premultiplied DIB for the entire popup. A resize, shadow and updated
// candidate list are presented together, with no intermediate background.
class CandidateFrame {
    HDC dc=CreateCompatibleDC(nullptr);
    HBITMAP bitmap=nullptr;
    HGDIOBJ original=nullptr;
    uint32_t *pixels=nullptr;
    int stride;
    static uint32_t rgb(COLORREF c){
        return (GetRValue(c)<<16)|(GetGValue(c)<<8)|GetBValue(c);
    }
    static uint32_t mix(uint32_t a,uint32_t b,float coverage){
        unsigned t=static_cast<unsigned>(std::clamp(coverage,0.f,1.f)*256.f);
        constexpr uint32_t rb=0xff00ff,g=0x00ff00;
        return ((((a&rb)*(256-t)+(b&rb)*t)>>8)&rb)|
               ((((a&g)*(256-t)+(b&g)*t)>>8)&g);
    }
public:
    CandidateFrame(int w,int h,int pad):stride(w+2*pad){
        BITMAPINFO info{};
        info.bmiHeader={sizeof(BITMAPINFOHEADER),stride,-(h+2*pad),1,32,BI_RGB};
        void *data=nullptr;
        if(dc)bitmap=CreateDIBSection(dc,&info,DIB_RGB_COLORS,&data,nullptr,0);
        if(bitmap){
            original=SelectObject(dc,bitmap);
            pixels=static_cast<uint32_t*>(data);
            SetViewportOrgEx(dc,pad,pad,nullptr);
        }
    }
    CandidateFrame(const CandidateFrame &)=delete;
    ~CandidateFrame(){
        if(original)SelectObject(dc,original);
        if(bitmap)DeleteObject(bitmap);
        if(dc)DeleteDC(dc);
    }
    HDC canvas()const{return original?dc:nullptr;}
    void finish(int w,int h,int pad,float radius,float edge,COLORREF border,COLORREF background,bool dark){
        GdiFlush();
        const auto line=rgb(border),fill=rgb(background);
        const auto shadow=dark?0u:0x263955u;
        const float scale=pad/16.f;
        for(int y=-pad;y<h+pad;++y){
            auto row=pixels+(y+pad)*stride+pad;
            const float dy=radius-std::min(y,h-y-1)-.5f;
            for(int x=-pad;x<w+pad;++x){
                const float dx=radius-std::min(x,w-x-1)-.5f;
                if(dx<=0&&dy<=0){row[x]|=0xff000000u;continue;}
                auto distance=[&](float vertical){
                    if(dx<=0||vertical<=0)return std::max(dx,vertical)-radius;
                    return std::sqrt(dx*dx+vertical*vertical)-radius;
                };
                const float d=distance(dy);
                if(d< -edge-.5f){row[x]|=0xff000000u;continue;}
                if(d< -.5f){row[x]=0xff000000u|mix(fill,line,d+edge+.5f);continue;}
                // Compact contact shadow plus a larger, downward soft falloff.
                auto ramp=[](float t){t=std::clamp(1.f-t,0.f,1.f);return t*t;};
                const float offsetDistance=distance(dy+(y<h/2?3.f:-3.f)*scale);
                const float shade=(dark?2.35f:1.f)*(.08f*ramp(d/(4*scale))+.12f*ramp(offsetDistance/(13*scale)));
                const float cover=std::clamp(.5f-d,0.f,1.f);
                const auto alpha=static_cast<uint32_t>(255.f*(cover+(1.f-cover)*shade)+.5f);
                row[x]=(alpha<<24)|mix(mix(0,shadow,shade),line,cover);
            }
        }
    }
};
} // namespace zapui
