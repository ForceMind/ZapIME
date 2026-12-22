// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <string_view>

namespace zapaccountui {
inline bool validUser(std::wstring_view user){
    if(user.size()<3||user.size()>64)return false;
    bool first=true;
    for(auto c:user){
        if(!((c>=L'a'&&c<=L'z')||(c>=L'A'&&c<=L'Z')||(c>=L'0'&&c<=L'9'))&&
           (first||(c!=L'.'&&c!=L'-'&&c!=L'_')))return false;
        first=false;
    }
    return true;
}
inline bool validMail(std::wstring_view mail){
    if(mail.empty())return true;
    auto at=mail.find(L'@');
    if(mail.size()>254||at==0||at==mail.npos||at+1==mail.size()||
       mail.find(L'@',at+1)!=mail.npos)return false;
    for(auto part:{mail.substr(0,at),mail.substr(at+1)}){
        if(part.front()==L'.'||part.back()==L'.'||part.find(L"..")!=part.npos)return false;
        for(wchar_t c:part)
            if(c<33||c>126||std::wstring_view(L"()<>[]:;\\,\"").find(c)!=part.npos)return false;
    }
    return true;
}
// The service counts Unicode scalars. A surrogate pair is one character.
struct PasswordSize {
    size_t characters=0,bytes=0;
    bool valid=true;
    explicit PasswordSize(std::wstring_view text){
        for(size_t i=0;i<text.size();++i){
            auto c=text[i];
            if(c>=0xd800&&c<=0xdbff){
                if(++i>=text.size()||text[i]<0xdc00||text[i]>0xdfff){valid=false;return;}
                bytes+=4;
            }else if(c==0||(c>=0xdc00&&c<=0xdfff)){valid=false;return;}
            else bytes+=c<128?1:c<2048?2:3;
            ++characters;
        }
    }
    bool allowed(bool registration)const{
        return valid&&characters&&bytes<=512&&(!registration||(characters>=12&&characters<=128));
    }
};
}
