// SPDX-License-Identifier: GPL-3.0-only
#define NOMINMAX
#include <windows.h>
#include <msctf.h>
#include <ctffunc.h>
#include <filesystem>
#include <algorithm>
#include <initializer_list>
#include <iostream>
#include <stdexcept>
#include <utility>
#include <nlohmann/json.hpp>
#include "../ChineseMarks.h"
#include "../Registration.h"
#include "../CandidateBar.h"
#include "../CandidateAnchor.h"
#include "../Identity.h"
#include "PersonalRanking.h"
#include "HistoryTests.h"
#include "../Ranking.h"
#include "../../common/zapime.h"
using Json=nlohmann::json;
static void require(bool condition,const char *message){if(!condition)throw std::runtime_error(message);}
static void testBrowserAnchor(){
    zapui::CandidateAnchor anchor;
    HWND a=reinterpret_cast<HWND>(1),b=reinterpret_cast<HWND>(2);
    RECT bounds{10,20,900,700},valid{100,200,150,220},rect{};
    auto missing=[](RECT &,BOOL &){return TF_E_NOLAYOUT;};
    auto seed=[&]{
        rect=valid;
        bool retried=false;
        require(anchor.locate(a,bounds,10,1000,S_OK,FALSE,rect,
            [&](RECT &,BOOL &){retried=true;return E_FAIL;})&&!retried,"measured without second read");
        rect={};
    };
    require(!anchor.locate(a,bounds,1,5,TF_E_NOLAYOUT,FALSE,rect,missing),"no initial layout");
    require(anchor.locate(a,bounds,2,20,TF_E_NOLAYOUT,FALSE,rect,
        [](RECT &r,BOOL &){r={55,70,55,90};return S_OK;})&&rect.left==55,"collapsed start");
    seed();
    require(anchor.locate(a,bounds,11,1050,S_OK,FALSE,rect,missing)&&EqualRect(&rect,&valid),"empty layout");
    require(anchor.locate(a,bounds,12,1150,TF_E_NOLAYOUT,FALSE,rect,missing)&&EqualRect(&rect,&valid),"pending layout");
    require(!anchor.locate(a,bounds,13,1181,TF_E_NOLAYOUT,FALSE,rect,missing),"expired layout");
    seed();require(!anchor.locate(b,bounds,11,1010,TF_E_NOLAYOUT,FALSE,rect,missing),"other editor");
    seed();require(!anchor.locate(a,bounds,12,1010,TF_E_NOLAYOUT,FALSE,rect,missing),"stale edit");
    seed();require(!anchor.locate(a,bounds,11,1010,S_OK,TRUE,rect,missing),"clipped");
    seed();require(!anchor.locate(a,bounds,11,1010,E_FAIL,FALSE,rect,missing),"layout failure");
    seed();anchor.clear();require(!anchor.locate(a,bounds,11,1010,TF_E_NOLAYOUT,FALSE,rect,missing),"composition ended");
    seed();OffsetRect(&bounds,0,9);
    require(!anchor.locate(a,bounds,11,1010,TF_E_NOLAYOUT,FALSE,rect,missing),"window moved");
    std::cout<<"PASS simulated browser layout gaps and candidate anchor isolation\n";
}
static void testChineseMarks() {
    using zapmarks::translate;
    for (const auto &[key, mark] : std::initializer_list<std::pair<char, std::wstring_view>>{
        {',', L"，"}, {'.', L"。"}, {'?', L"？"}, {'!', L"！"}, {';', L"；"}, {':', L"："},
        {'(', L"（"}, {')', L"）"}, {'[', L"【"}, {']', L"】"}, {'<', L"《"}, {'>', L"》"},
        {'\\', L"、"}, {'^', L"……"}, {'_', L"——"}}) {
        require(translate(key, L"你好") == mark, "Windows Chinese punctuation mapping");
    }
    require(translate('"', L"他说") == L"“" && translate('"', L"他说“你好") == L"”" &&
        translate('"', L"他说“你好”然后说") == L"“", "Windows Chinese double quote alternation");
    require(translate('\'', L"“他说‘你好") == L"’" && translate('\'', L"‘你好’") == L"‘",
        "Windows Chinese single quote alternation");
    require(translate('.', L"价格3").empty() && translate('.', L"地址127.0.0").empty(),
        "Windows preserves decimal and IP periods");
    require(translate(':', L"访问HTTPS").empty() && translate('.', L"访问WwW").empty() &&
        translate('?', L"访问https://example.test/path").empty() &&
        translate('_', L"访问https://example.test/foo").empty() &&
        translate('.', L"联系user+name@example").empty(), "Windows preserves URL and email syntax");
    require(translate(',', L"访问https://example.test") == L"，" && translate('.', L"nihao") == L"。" &&
        translate(',', L"你好") == L"，", "Windows Chinese punctuation after ordinary text");
    require(translate('-', L"").empty() && translate('=', L"").empty() && translate('+', L"").empty(),
        "Windows leaves paging keys alone outside candidate paging");
}
static Json request(uint64_t handle,const Json &op){
    auto text=op.dump();auto buffer=zapime_request(handle,reinterpret_cast<const uint8_t *>(text.data()),text.size());
    struct Guard{ZapBuffer b;~Guard(){zapime_buffer_free(b);}}guard{buffer};
    return Json::parse(buffer.data,buffer.data+buffer.len);
}
int main(){
    try{
        testHistory();
        testChineseMarks();
        using namespace zapaccountui;
        require(validUser(L"A._-9")&&validUser(std::wstring(64,L'b'))&&!validUser(std::wstring(65,L'b'))&&
                !validUser(L"ab")&&!validUser(L"_abc")&&!validUser(L"带空格 ")&&!validUser(L"abc+"),"registration user format");
        require(validMail(L"")&&validMail(L"me+a@example.org")&&!validMail(L"me@")&&
                !validMail(L"a b@c")&&!validMail(L"two@@example.org")&&!validMail(L".bad@x"),"optional registration mail");
        std::wstring scalar=L"\U0001F60A",emojis;
        for(int i=0;i<128;i++)emojis+=scalar;
        require(PasswordSize(L"abc").allowed(false)&&!PasswordSize(L"").allowed(false)&&
                !PasswordSize(L"1234567890\U0001F60A").allowed(true)&&
                PasswordSize(L"12345678901\U0001F60A").allowed(true)&&PasswordSize(emojis).allowed(true)&&
                !PasswordSize(emojis+L"x").allowed(true)&&!PasswordSize(std::wstring(129,L'a')).allowed(true)&&
                !PasswordSize(std::wstring(1,0xd800)).allowed(true),"registration scalar count and separate login");
        std::cout<<"PASS registration name, Unicode password length, optional email and separate login\n";
        const std::vector<RECT> wrapped{{0,50,100,90},{100,50,300,90},{0,90,150,130}};
        auto top=zapui::numberRow(4,wrapped,3),middle=zapui::numberRow(4,wrapped,5);
        auto bottom=zapui::numberRow(4,wrapped,6);
        require(top.index(3)==3&&top.index(4)==SIZE_MAX&&!top.number(4),"numbered top");
        require(middle.index(0)==4&&middle.index(1)==5&&middle.index(2)==SIZE_MAX&&
                !middle.number(3)&&middle.number(4)==1&&middle.number(5)==2&&!middle.number(6),"wrapped middle");
        require(bottom.number(6)==1&&bottom.index(0)==6&&bottom.index(1)==SIZE_MAX,"short last row");
        testBrowserAnchor();
        zaplibtest::testPersonalRanking();
        zaprank::Order order{2};
        require(order.original(0)==2&&order.original(1)==0&&order.original(2)==1&&
                order.original(3)==3&&order.original(SIZE_MAX)==SIZE_MAX,"visible index mapping");
        require(SUCCEEDED(CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED)),"COM init");
        auto dll=LoadLibraryW(L"ZapIMETsf.dll");require(dll!=nullptr,"native TSF DLL load");
        auto get=reinterpret_cast<HRESULT(__stdcall *)(REFCLSID,REFIID,void **)>(GetProcAddress(dll,"DllGetClassObject"));
        auto unload=reinterpret_cast<HRESULT(__stdcall *)()>(GetProcAddress(dll,"DllCanUnloadNow"));
        require(get&&unload,"COM exports");require(unload()==S_OK,"initial unloadability");
        require(get(ZapClsid,IID_IClassFactory,nullptr)==E_POINTER,"null output rejection");
        void *result=nullptr;
        require(get(GUID_NULL,IID_IClassFactory,&result)==CLASS_E_CLASSNOTAVAILABLE&&result==nullptr,"foreign CLSID isolation");
        IClassFactory *factory=nullptr;require(SUCCEEDED(get(ZapClsid,IID_IClassFactory,reinterpret_cast<void **>(&factory))),"class factory");
        require(unload()==S_FALSE,"factory keeps DLL alive");
        require(factory->CreateInstance(factory,IID_IUnknown,&result)==CLASS_E_NOAGGREGATION,"reject COM aggregation");
        require(factory->LockServer(TRUE)==S_OK&&factory->LockServer(FALSE)==S_OK,"balanced server locks");
        require(factory->LockServer(FALSE)==E_UNEXPECTED,"reject lock underflow");
        ITfTextInputProcessorEx *processor=nullptr;
        require(SUCCEEDED(factory->CreateInstance(nullptr,IID_ITfTextInputProcessorEx,reinterpret_cast<void **>(&processor))),"native TSF processor");
        ITfKeyEventSink *sink=nullptr;require(SUCCEEDED(processor->QueryInterface(IID_ITfKeyEventSink,reinterpret_cast<void **>(&sink))),"native key event sink");
        BOOL eaten=TRUE;require(SUCCEEDED(sink->OnTestKeyDown(nullptr,'N',0,&eaten))&&!eaten,"inactive TIP must not consume input");
        require(processor->Activate(nullptr,1)==E_INVALIDARG,"null thread manager rejection");
        require(processor->Deactivate()==S_OK,"inactive deactivation");sink->Release();processor->Release();factory->Release();
        require(unload()==S_OK,"COM references release");FreeLibrary(dll);CoUninitialize();
        auto base=std::filesystem::current_path();auto root=base/L"native-test-profile";
        Json config={{"resources",(base/L"EngineResources").u8string()},{"data",(root/L"data").u8string()},{"cache",(root/L"cache").u8string()},{"private",true}};
        auto bytes=config.dump();auto handle=zapime_open(reinterpret_cast<const uint8_t *>(bytes.data()),bytes.size());require(handle!=0,"packaged offline resources");
        Json view;for(char c:std::string("nihao"))view=request(handle,{{"op","key"},{"text",std::string(1,c)}});
        require(view["candidates"][0]=="你好","native Windows pinyin candidate");
        auto selected=request(handle,{{"op","select"},{"index",0},{"generation",view["generation"]}});
        require(selected["commit"]=="你好"&&selected["preedit"]=="","native Windows UTF-8 commit");
        // Frozen, synthetic inputs. Report missing and low-ranked rows separately.
        auto rank=[&](const std::string &code,const std::string &expected){
            request(handle,{{"op","reset"}});
            for(char c:code)view=request(handle,{{"op","key"},{"text",std::string(1,c)}});
            const auto &words=view.at("candidates");
            auto found=std::find(words.begin(),words.end(),expected);
            auto position=found==words.end()?0:static_cast<int>(found-words.begin()+1);
            std::cout<<"W3_rank "<<code<<" position="<<position<<" candidates="<<words.size()<<std::endl;
            return position;
        };
        {
            zaplib::LibraryWorker worker;
            zaplib::PersonalRows rows;
            rank("you","有");
            auto original=view.at("candidates");
            auto projected=view;
            rows.project(projected,false,worker);
            auto &list=projected.at("candidates");
            require(list.size()>=6&&list.size()<=40&&list.size()==rows.entries.size()&&
                    list[3]==u8"\U0001F449"&&list[4]==u8"\u2192","you symbol positions without learning");
            for(size_t i=0;i<list.size();++i){
                const auto &item=rows.entries[i];
                if(i==3||i==4){
                    require(item.symbol&&item.source==SIZE_MAX&&!item.customizable(),"static symbol");
                }else require(original.at(item.source)==list.at(i)&&(i>=3||item.source==i),"you word mapping");
            }
            rows.available=true;
            require(rows.flags()[3]==0&&rows.change("pin",4).is_null(),"no symbol library action");
            auto word=request(handle,{{"op","select"},{"index",rows.entries.at(5).source},
                                      {"generation",projected.at("generation")}});
            require(word.at("commit")==list.at(5),"you word after symbols");
            for(auto code:{"yo","youx","yo'u"}){
                Json other={{"code",code},{"candidates",Json::array({"有"})}};
                rows.project(other,false,worker);
                require(rows.entries.size()==1&&!rows.entries.front().symbol,"only exact you gets symbols");
            }
        }
        // No registration or personal library. Exercise real dictionary order,
        // the exact homophone boundary, model worker, and engine index roundtrip.
        {
            auto models=(base/L"EngineResources"/L"Ranking").u8string();
            require(rank("xianliu","限流")==2,"original homophones before scoring");
            auto projected=view;
            zaplib::PersonalRows rows;
            rows.initialize(projected);
            require(rows.rankablePrefix()==3,"completions stay outside comparison");
            std::vector<std::wstring> visible;
            for(auto &row:rows.entries)visible.push_back(zapipc::widen(row.text));
            auto quick=zaprank::firstFrame(visible,rows.rankablePrefix(),L"号为什么");
            require(quick==1&&visible[quick]==L"限流"&&zaprank::Order{quick}.original(0)==1&&
                    zaprank::Order{quick}.original(1)==0,"fast space and digit mapping before model completion");
            require(zaprank::firstFrame(visible,1,L"号为什么")==0&&
                    zaprank::firstFrame(visible,3,L"仙剑系列我最喜欢")==0&&
                    zaprank::firstFrame(visible,3,L"检查甲状")==2,"first-frame eligibility and context");
            require(zaprank::firstFrame({L"甲乙",L"丙丁"},2,L"")==0,"unknown pair stays stable");
            std::vector<unsigned> indices{0,1,2,3,4};
            size_t prior=0;
            for(size_t leader:{1u,2u,1u,0u}){
                zapui::changeLeader(indices,prior,leader);
                for(size_t i=0;i<indices.size();++i)
                    require(indices[i]==zaprank::Order{leader}.original(i),"two-stage selection mapping");
                prior=leader;
            }
            Json words=Json::array();
            for(size_t i=0;i<rows.rankablePrefix();++i)words.push_back(rows.entries[i].text);
            for(auto [prefix,expected]:std::initializer_list<std::pair<const char*,const char*>>{
                    {"","限流"},{"平台为什么","限流"},{"病理检查提示甲状腺","腺瘤"},{"仙剑系列我最喜欢","仙六"}}){
                auto scores=zaprank::score({{"resources",models},{"context",prefix},{"words",words},{"stage","desktop"}});
                require(scores.at("scored")==true&&scores.at("bigram")==true&&scores.at("trigram")==true&&
                        scores.at("keyboard")==true&&scores.at("desktop")==true,"all rankers scored");
                require(words.at(scores.at("pick").get<size_t>())==expected,"contextual first choice");
            }
            std::promise<std::pair<zaprank::Worker::Ticket,size_t>> first,latest;
            auto old=first.get_future(),fresh=latest.get_future();
            zaprank::Worker worker;
            worker.start(models);
            worker.submit(words,"平台为什么",[&](auto ticket,size_t pick){first.set_value({ticket,pick});});
            require(old.wait_for(std::chrono::seconds(10))==std::future_status::ready,"ranking completion");
            auto late=old.get();
            worker.submit(words,"病理检查提示甲状腺",[&](auto ticket,size_t pick){latest.set_value({ticket,pick});});
            require(!late.first->load(),"retired result cannot alter a newer frame");
            require(fresh.wait_for(std::chrono::seconds(10))==std::future_status::ready,"latest completion");
            auto chosen=fresh.get();
            require(chosen.first->load()&&chosen.second==2,"latest choice");
            worker.cancel();
            require(!chosen.first->load(),"navigation cancels queued publication");
            auto index=zaprank::Order{chosen.second}.original(0);
            auto committed=request(handle,{{"op","select"},{"index",rows.entries.at(index).source},
                                          {"generation",view.at("generation")}});
            require(committed.at("commit")=="腺瘤"&&committed.at("preedit")=="","ranked original index commit");
            std::cout<<"PASS offline homophone ranking, replacement and selection mapping\n";
        }
        {
            require(rank("l","了")==5,"initial baseline");
            auto state=view;
            zaplib::PersonalRows rows;
            rows.initialize(state);
            require(rows.singles.at("了")=="le"&&rows.rankablePrefix()>=5,"single reading metadata");
            {
                auto editor=GetDesktopWindow();
                const std::string context="任务完成";
                zaprank::Forecast next(editor,1,context);
                std::vector<std::wstring> words;
                for(size_t i=0;i<5;++i)words.push_back(zapipc::widen(rows.entries[i].text));
                require(next.pick(editor,1,context,words,5)==0,"no wait for unfinished prediction");
                auto predicted=zaprank::score({{"resources",(base/L"EngineResources"/L"Ranking").u8string()},
                                            {"words",Json::array()},{"context",context},{"stage","predict"}});
                require(predicted.at("prediction").size()<=128,"bounded prediction");
                next.fill(predicted);
                require(next.pick(editor,1,context,words,5)==4,"predict before first letter");
                require(!next.pick(nullptr,1,context,words,5)&&!next.pick(editor,2,context,words,5)&&
                        !next.pick(editor,1,"我明天再",words,5)&&!next.pick(editor,1,context,words,1),
                        "stale editor, settings, context or ineligible rows");
                std::swap(words[0],words[1]);
                require(next.pick(editor,1,context,words,5)==4,"prediction overrides learned order");
            }
            Json lookup={{"_profile","fixture.sqlite3"},{"rows",Json::array()},{"version",1},{"single_scores",{{"了",3}}}};
            rows.applyLookup(state,lookup);
            require(rows.entries[0].text=="了"&&rows.entries[0].source==4&&rows.entries[0].single,
                    "full reading bonus preserves source");
            Json choices=Json::array();
            for(size_t i=0;i<std::min<size_t>(8,rows.rankablePrefix());++i)
                choices.push_back(rows.entries[i].text);
            for(auto [before,expected]:std::initializer_list<std::pair<const char*,const char*>>{
                    {"任务完成","了"},{"我住在城","里"},{"我明天再","来"}}){
                auto scores=zaprank::score({{"resources",(base/L"EngineResources"/L"Ranking").u8string()},
                                             {"words",choices},{"context",before},{"stage","desktop"}});
                require(scores.at("scored")==true&&choices.at(scores.at("pick").get<size_t>())==expected,
                        "single character context overrides learned order");
            }
            auto selection=request(handle,{{"op","select"},{"index",rows.entries[0].source},
                                              {"generation",view.at("generation")}});
            require(selection.at("commit")=="了"&&selection.at("preedit")=="","single selected source");
            require(rank("le","了")==1&&view.at("singles").at("了")=="le","full single reading");
            std::cout<<"PASS initial learning, source mapping and single character context\n";
        }
        {
            require(rank("pingtaiweishenmexianliu","平台为什么限流")==2,"full input offers alternate tail");
            auto projected=view;
            zaplib::PersonalRows rows;
            rows.initialize(projected);
            require(rows.sentenceCount==3&&rows.rankablePrefix()==3&&!rows.entries[0].exact,
                    "whole sentences stay distinct from exact learned words");
            std::vector<std::wstring> visible,tails;
            for(auto &row:rows.entries)visible.push_back(zapipc::widen(row.text));
            std::wstring prefix;
            require(zaprank::sentenceTails(visible,3,tails,prefix)&&prefix==L"平台为什么"&&
                    zaprank::firstFrame(tails,3,prefix)==1,"first frame includes decoded sentence context");
            require(!rows.entries[3].complete,"partial choices retained");
            auto selectedRow=request(handle,{{"op","select"},{"index",rows.entries[1].source},
                                               {"generation",view.at("generation")}});
            require(selectedRow.at("commit")=="平台为什么限流"&&selectedRow.at("preedit")=="",
                    "whole sentence source commits without leftover composition");
            require(rank("nihao","你好吗")==2,"no sentence noise ahead of dictionary completions");
            std::cout<<"PASS whole-spelling homophone alternatives and sentence commit\n";
        }
        for(const auto &spell:{"nijinthenkaix","nijinthenkaixin","nijintianhenkaix","nijintianhenkaixin"}){
            require(rank(spell,"你今天很开心")==1,"full phrase ranked first");
            const auto serial=view.at("generation");
            auto stale=request(handle,{{"op","select"},{"index",0},{"generation",serial.get<uint64_t>()-1}});
            require(stale.value("error","")=="stale_generation","stale sentence rejected");
            auto answer=request(handle,{{"op","select"},{"index",0},{"generation",serial}});
            require(answer.at("commit")=="你今天很开心"&&answer.at("preedit")=="","sentence commit");
        }
        auto prefixRank=rank("nijinthenkaix","你今天");
        require(prefixRank>1&&prefixRank<=5,"retain prefix for partial selection");
        auto rest=request(handle,{{"op","select"},{"index",prefixRank-1},{"generation",view.at("generation")}});
        require(rest.at("commit")=="你今天"&&rest.at("preedit")=="henkaix"&&
                rest.at("candidates").at(0)=="很开心","remaining pinyin and candidate");
        require(rank("nihao","你好")==1&&view.at("candidates").at(1)=="你好吗","known full spelling order");
        for(const auto &test:std::initializer_list<std::pair<const char*,const char*>>{
                {"nh","你好"},{"nihso","你好"},{"beijign","北京"},{"zhongguoo","中国"},
                {"zhongguorenm","中国人民"},{"wjtxy","我今天想要"},{"mingtianqubj","明天去北京"}}){
            auto position=rank(test.first,test.second);
            require(position>0&&position<=5,"abbreviation or correction on first page");
            auto answer=request(handle,{{"op","select"},{"index",position-1},{"generation",view.at("generation")}});
            require(answer.at("commit")==test.second&&answer.at("preedit")=="","alternate consumes full spelling");
        }
        rank("nihso","你好");
        auto moved=request(handle,{{"op","caret"},{"position",3}});
        require(moved.at("caret")==3&&moved.at("code")=="nihso"&&moved.at("candidates").at(0)=="你好"&&
                moved.at("generation")!=view.at("generation"),"caret retains correction with a fresh generation");
        require(request(handle,{{"op","command"},{"name","CommitRaw"}}).at("commit")=="nihso","raw spelling preserved");
        std::cout<<"PASS W3 private mixed pinyin, full phrase, prefix continuation and corrections\n";
        auto options=[&](bool mixed,bool correction,int fuzzy){
            return request(handle,{{"op","windows_options"},{"mixed",mixed},{"correction",correction},{"fuzzy",fuzzy}});
        };
        for(bool correction:{false,true}){
            require(!options(true,correction,0).contains("error"),"configure mixed spelling precedence");
            for(const auto &test:std::initializer_list<std::pair<const char*,const char*>>{
                    {"shizenmy","是怎么样"},{"zenmy","怎么样"},{"shizeny","是怎样"}}){
                require(rank(test.first,test.second)==1&&view.at("code")==test.first,
                        "literal mixed spelling retains every key");
                if(correction&&std::string(test.first)=="shizenmy")
                    require(view.at("candidates").at(1)=="是怎样","correction remains selectable");
                auto answer=request(handle,{{"op","select"},{"index",0},{"generation",view.at("generation")}});
                require(answer.at("commit")==test.second&&answer.at("preedit")=="","mixed spelling committed once");
            }
        }
        require(rank("nihso","你好")==1,"typo still corrected without a complete literal answer");
        request(handle,{{"op","reset"}});
        std::cout<<"PASS W12.1 literal mixed syllables ahead of correction and original typo fallback\n";
        {
            // Use the real decoder, checked syllables and SQLite ABI. A fresh
            // worker for each request closes the thread-local DB between uses.
            const auto db=(root/L"trial.sqlite3").u8string();
            auto library=[&](Json op){
                op["db"]=db;
                std::packaged_task<Json()> task([text=op.dump()]{
                    auto buffer=zapime_library(reinterpret_cast<const uint8_t*>(text.data()),text.size());
                    struct Guard{ZapBuffer b;~Guard(){zapime_buffer_free(b);}}guard{buffer};
                    return Json::parse(buffer.data,buffer.data+buffer.len);
                });
                auto value=task.get_future();
                std::thread(std::move(task)).join();
                auto result=value.get();
                require(!result.contains("error"),"trial library request");
                result["_profile"]=db;
                return result;
            };
            const Json lookup={{"op","lookup"},{"code","chongzhi"},{"trials",true}};
            require(rank("chongzhi","重掷")==0,"fixture starts without combination");
            auto first=rank("chongzhi","重");
            require(first>0&&view.at("readings").at("重")=="chong","polyphonic character typed reading");
            zaplib::PersonalRows rows;
            zaplib::SelectionChain chain;
            auto state=view;
            rows.initialize(state);
            rows.applyLookup(state,library(lookup));
            auto &prefix=rows.entries.at(first-1);
            auto suffix=request(handle,{{"op","select"},{"index",prefix.source},{"generation",view.at("generation")}});
            require(suffix.at("commit")=="重"&&suffix.at("code")=="zhi","remaining syllable");
            chain.append(rows,prefix,suffix,1);
            rows.initialize(suffix);
            rows.applyLookup(suffix,library({{"op","lookup"},{"code","zhi"}}));
            require(chain.continues(rows,1)&&!chain.continues(rows,2),"same composition and preferences");
            auto tail=std::find_if(rows.entries.begin(),rows.entries.end(),[](const auto &e){return e.text=="掷";});
            require(tail!=rows.entries.end()&&tail->single&&rows.singles.at("掷")==rows.code,"verified final single");
            auto last=request(handle,{{"op","select"},{"index",tail->source},{"generation",suffix.at("generation")}});
            require(last.at("commit")=="掷"&&last.at("preedit")=="","final character committed");
            Json ack={{"op","learn"},{"_profile",db},{"code",rows.code},{"text","掷"},{"literalSingle",true}};
            require(!chain.combine(ack,"掷")&&!chain.combine(ack,"重置"),"missing or changed final context");
            require(chain.combine(ack,"重掷")&&ack.at("trial")==true&&ack.at("code")=="chong zhi","full trial");
            library(ack);
            for(int count=1;count<=3;++count){
                auto found=library(lookup);
                auto raw=view;
                rows.initialize(raw);
                rows.applyLookup(raw,found);
                const size_t index=count==3?0:1;
                const auto &entry=rows.entries.at(index);
                require(entry.text=="重掷"&&entry.source==SIZE_MAX&&entry.trial()==(count<3),"trial and promotion");
                if(count==3)break;
                require(rows.entries[0].text=="充值"&&rows.change("delete",1).is_object(),"no first place or undeletable trial");
                auto saved=library({{"op","get"},{"id",entry.record.at("id")},{"rev",entry.record.at("rev")}});
                require(saved.at("row").at("text")=="重掷","direct insertion recheck");
                Json confirm={{"op","learn"},{"trial",true},{"whole",true},{"text",entry.text},{"code",entry.reading},
                              {"id",entry.record.at("id")},{"rev",entry.record.at("rev")}};
                zaplib::PersonalRows disabled;
                raw=view;
                disabled.initialize(raw);
                disabled.adaptive=false;
                disabled.applyLookup(raw,found);
                require(raw.at("candidates")==view.at("candidates"),"learning disabled ignores provisional words");
                library(confirm);
            }
            std::cout<<"PASS W12.1 verified single pieces, trial across reopen, opt-out and third-choice promotion\n";
        }
        for(int fuzzy:{0,32}){
            require(!options(true,true,fuzzy).contains("error"),"W9 configure mixed pinyin");
            for(const auto &test:std::initializer_list<std::pair<const char*,const char*>>{
                    {"shoujiban","手机版"},{"banb","版本"},{"banbe","版本"},
                    {"shoujibanb","手机版本"},{"shoujibanbe","手机版本"},{"shoujibanben","手机版本"},
                    {"diannaobanb","电脑版本"},{"anzhuobanb","安卓版本"},{"ruanjianbanb","软件版本"}}){
                require(rank(test.first,test.second)==1,"W9 word boundary and suffix");
                if(std::string(test.second)=="手机版本")
                    require(view.at("readings").at("手机版本")=="shou ji ban ben","W10 canonical joined phrase");
                auto answer=request(handle,{{"op","select"},{"index",0},{"generation",view.at("generation")}});
                require(answer.at("commit")==test.second&&answer.at("preedit")=="","W9 one whole commit");
            }
        }
        const int phone=rank("shoujibanb","手机");
        require(phone>1&&phone<=5,"W9 original partial selection");
        auto part=request(handle,{{"op","select"},{"index",phone-1},{"generation",view.at("generation")}});
        require(part.at("commit")=="手机"&&part.at("preedit")=="banb"&&
                part.at("candidates").at(0)=="版本","W9 original remainder");
        require(view.at("readings").at("手机")=="shou ji"&&part.at("readings").at("版本")=="ban ben",
                "W10 verified pieces");
        require(request(handle,{{"op","select"},{"index",0},{"generation",view.at("generation")}})
                    .value("error","")=="stale_generation","W9 stale whole candidate");
        request(handle,{{"op","reset"}});
        require(!options(true,false,0).contains("error")&&rank("shoujibanbe","手机版本")==1,
                "W9 literal completion without autocorrection");
        require(request(handle,{{"op","command"},{"name","CommitRaw"}}).at("commit")=="shoujibanbe",
                "W9 preserve original letters");
        require(!options(false,false,0).contains("error")&&rank("shoujibanb","手机版本")==0,
                "W9 mixed off");
        request(handle,{{"op","reset"}});
        std::cout<<"PASS W9 mixed suffix boundaries and original candidate mapping\n";
        require(options(true,true,64).value("error","")=="invalid_windows_options","invalid fuzzy mask");
        require(!options(false,false,0).contains("error"),"turn off alternate spellings");
        require(rank("nihao","你好")==1,"full pinyin still works");
        require(options(true,true,0).value("error","")=="composition_active","freeze active composition");
        require(rank("nh","你好")==0&&rank("nihso","你好")==0,"alternate spellings disabled");
        request(handle,{{"op","reset"}});
        require(!options(true,true,0).contains("error")&&rank("nihso","你好")==1,"correction restored");
        request(handle,{{"op","reset"}});
        require(!options(true,false,0).contains("error")&&rank("beijign","北京")==0,"correction off");
        require(rank("zongguo","中国")==0,"z/zh off");
        request(handle,{{"op","reset"}});
        require(!options(true,false,1).contains("error")&&rank("zongguo","中国")==1,"z/zh on");
        request(handle,{{"op","reset"}});
        require(!options(true,false,2).contains("error")&&rank("zongguo","中国")==0&&
                rank("cifan","吃饭")>0,"independent c/ch");
        std::cout<<"PASS W6 pinyin options and active composition protection\n";
        require(request(handle,{{"op","personal_export"}})["error"]=="private_session","private boundary");
        require(zapime_close(handle),"native session release");
        std::filesystem::remove_all(root);
        std::cout<<"PASS: TSF COM lifecycle and native engine bridge (not registered-system typing)\n";
        return 0;
    }catch(const std::exception &e){std::cerr<<"FAIL: "<<e.what()<<"\n";return 1;}
}
