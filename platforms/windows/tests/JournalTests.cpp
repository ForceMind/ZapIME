// SPDX-License-Identifier: GPL-3.0-only
#define NOMINMAX
#include "../InputReceipt.h"
#include <iostream>
#include <fstream>
#include <objbase.h>
namespace fs=std::filesystem;
using namespace zapjournal;
static void check(bool ok,const char *where){if(!ok)throw std::runtime_error(where);}
struct Isolated {
    fs::path dir;
    Isolated(){
        GUID id{};check(CoCreateGuid(&id)==S_OK,"test scope");
        std::wstring scope;
        for(size_t i=0;i<sizeof(id);++i){
            auto c=reinterpret_cast<unsigned char*>(&id)[i];
            scope.push_back(L"0123456789abcdef"[c>>4]);scope.push_back(L"0123456789abcdef"[c&15]);
        }
        check(scope.size()==32&&SetEnvironmentVariableW(L"ZAPIME_TEST_LIBRARY_ID",scope.c_str()),"test scope");
        auto path=zaplib::root();
        check(path.filename()==scope&&path.parent_path().filename()==L"isolated"&&!fs::exists(path),"test path");
        check(fs::create_directories(path),"isolated directory");dir=path;
    }
    ~Isolated(){std::error_code ec;if(!dir.empty())fs::remove_all(dir,ec);}
};
static void journalTests(){
    Isolated sandbox;
    check(visible(L"中 a\t。👩‍🚀🇨🇳a\u0301")==6,"grapheme clusters");
    check(spelling("haha","ha ha")==full&&spelling("hh","ha ha")==initials&&
          spelling("shoujibanb","shou ji ban ben")==mixed&&spelling("xx","ha ha")==other,"method");
    auto at=now();
    Policy prefs=readPolicy();
    check(!prefs.stats&&!prefs.history&&prefs.hours==24&&!prefs.flags("example.exe"),"both off");
    check(!fs::exists(sandbox.dir/L"windows"/L"local-input"/L"journal.db"),"no storage while off");
    auto configure=[&](Policy next,int affected=-1){
        auto response=request({{"op","configure"},{"rev",prefs.rev},{"policy",next},{"affected",affected}},at);
        if(!response.contains("error"))prefs=response.at("policy").get<Policy>();
        return response;
    };
    check(zapset::assistantKey()==zapset::defaultAssistant,"assistant default");
    check(!zapset::writeAssistantKey('J')&&zapset::assistantKey()==zapset::defaultAssistant,"reject text chord");
    auto duplicate=prefs;duplicate.key=zapset::defaultAssistant;
    check(configure(duplicate).value("error","")=="conflict"&&readPolicy().key==defaultKey,"reserve assistant chord");
    check(!fs::exists(sandbox.dir/L"windows"/L"local-input"/L"journal.db"),"no empty db on first conflict");
    check(zapset::writeAssistantKey(0x300+'U')&&zapset::assistantKey()==0x300+'U'&&
          zapset::writeAssistantKey(zapset::defaultAssistant),"persist and restore assistant chord");
    prefs.stats=true;prefs.excluded={"Secret.exe"};
    check(!configure(prefs).contains("error"),"enable stats only");
    duplicate=prefs;duplicate.key=zapset::defaultAssistant;
    check(configure(duplicate).value("error","")=="conflict"&&readPolicy().key==defaultKey,"retain active journal key");
    check(!prefs.flags("SeCrEt.exe")&&!prefs.flags("")&&!prefs.flags("ZapIMEHost-test.exe"),"ineligible sources");
    const std::string app="notes.exe";
    Receipt tip;auto route=prefs.flags(app);
    tip.advance(route,false,true,100);tip.advance(route,true,true,30100);
    auto ack=tip.make(route,L"合成示例",true,3);
    check(!ack.contains("text")&&!ack.contains("field")&&ack.at("chars")==4&&ack.at("elapsed")==10000,"numeric only");
    tip.advance(route,true,false,31000);
    check(tip.make(route,L"合成示例",true,3).is_null(),"private after composition");
    Commit e;e.rev=prefs.rev;e.app=app;e.stats=true;e.chars=4;e.elapsed=2000;e.method=initials;e.when=at;
    check(append(e),"aggregate");
    e.first=true;check(append(e),"aggregate hit");
    auto days=request({{"op","stats"}},at).at("days");
    check(days.size()==1&&days[0][1]==8&&days[0][2]==4000&&days[0][5]==2&&days[0][6]==1,"aggregate formula");
    check(request({{"op","list"}},at).at("total")==0,"stats do not store text");
    prefs.history=true;prefs.stats=false;
    check(!configure(prefs).contains("error"),"history only");
    check(!append(e),"stale settings");
    tip.advance(prefs.flags(app),false,true,0);
    ack=tip.make(prefs.flags(app),L"合成示例",true,3);
    check(ack.at("text")=="合成示例"&&!ack.contains("chars"),"history only receipt");
    e.stats=false;e.history=true;e.scope="synthetic-1";e.rev=prefs.rev;
    e.app="secret.exe";e.text="excluded";check(!append(e),"apply exclusion before save");e.app=app;
    auto put=[&](const char *s,Tick ms){e.text=s;e.when=ms;check(append(e),"commit");};
    put("前",at);put("文",at+1);put("第二段\n",at+minute+1);put("第三段",at+minute+5);
    at+=2*minute;
    auto snapshot=request({{"op","list"},{"app",app},{"query","第二"}},at);
    check(snapshot.at("total")==1,"local filter");
    auto row=snapshot.at("rows").at(0);
    check(row.at("parts").size()==3&&row.at("parts")[0]["text"]=="前文","pause and newline");
    Json choose={{"op","select"},{"rev",prefs.rev},{"id",row.at("id")},{"version",row.at("version")},
        {"parts",Json::array({2u,1u})},{"recover",true},{"app",app}};
    check(request(choose,at).at("text")=="第二段\n第三段","recover ordered subset");
    choose["app"]="other.exe";check(request(choose,at).at("error")=="blocked","wrong target");
    choose["app"]=app;choose["parts"]=Json::array({1u,1u});
    check(request(choose,at).at("error")=="changed","duplicate");
    choose["parts"]=Json::array({1u});
    check(request(choose,row.at("expires").get<Tick>()).at("error")=="changed","expired");
    put("追加",at);
    check(request(choose,at).at("error")=="changed","stale preview");
    e.scope="synthetic-2";put("新框",at);at+=15*minute;put("新组",at);
    check(request({{"op","list"}},at).at("total")==3,"new field and idle");
    check(request({{"op","stats"}},at).at("days")==days,"history independent");
    at+=hour;
    auto shortened=prefs;shortened.hours=1;
    check(configure(shortened).at("affected")==3&&readPolicy().hours==24,"retention confirmation");
    check(!configure(shortened,3).contains("error")&&request({{"op","list"}},at).at("total")==0,"expiry commits");
    prefs.stats=true;check(!configure(prefs).contains("error"),"both enabled");
    e.rev=prefs.rev;e.stats=true;put("synthetic-only-994",at);
    check(request({{"op","stats"}},at).at("days")!=days,"both count");
    auto result=request({{"op","clearHistory"},{"rev",prefs.rev},{"count",1}},at);
    check(!result.contains("error")&&!append(e),"clear rejects delayed write");
    check(request({{"op","list"}},at).at("total")==0,"no resurrection");
    prefs=readPolicy();
    check(!request({{"op","clearStats"},{"rev",prefs.rev}},at).contains("error"),"clear stats");
    check(request({{"op","stats"}},at).at("days")[0][1]==0,"reset totals");
    markFailure();check(!routing(app)&&request({{"op","policy"}},at).at("paused")==true,"write interruption");
    check(request({{"op","retry"},{"rev",readPolicy().rev}},at).at("paused")==false,"manual resume");
    e.rev=readPolicy().rev;put("synthetic-only-994",at);
    std::ifstream file(sandbox.dir/L"windows"/L"local-input"/L"journal.db",std::ios::binary);
    std::string raw((std::istreambuf_iterator<char>(file)),std::istreambuf_iterator<char>());
    check(!raw.empty()&&raw.find("synthetic-only-994")==raw.npos&&raw.find(app)==raw.npos,"DPAPI storage");
    check(request({{"op","stats"}},at+31*day).at("days").empty(),"30 day window");
}
int main(){
    try{journalTests();std::cout<<"PASS W11 W12 isolated history, recovery, privacy and counters\n";return 0;}
    catch(const std::exception &e){std::cerr<<"FAIL "<<e.what()<<"\n";return 1;}
    catch(...){std::cerr<<"FAIL journal data\n";return 1;}
}
