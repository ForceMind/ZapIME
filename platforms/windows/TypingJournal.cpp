// SPDX-License-Identifier: GPL-3.0-only
#define NOMINMAX
#include "TypingJournal.h"
#include <winsqlite/winsqlite3.h>
#include <dpapi.h>
#include <set>
#include <string_view>
#pragma comment(lib,"winsqlite3.lib")
#pragma comment(lib,"crypt32.lib")

namespace zapjournal {
namespace {
namespace fs=std::filesystem;
struct Problem { const char *kind; };
void require(bool ok,const char *error="storage"){if(!ok)throw Problem{error};}

fs::path location(){
    auto p=zaplib::root()/L"windows"/L"local-input";
    for(auto &path:{p.parent_path().parent_path(),p.parent_path(),p})zaplib::safeLibraryDirectory(path);
    return p;
}
bool existsFile(const fs::path &p){
    auto attr=GetFileAttributesW(p.c_str());
    if(attr==INVALID_FILE_ATTRIBUTES){
        auto error=GetLastError();
        require(error==ERROR_FILE_NOT_FOUND||error==ERROR_PATH_NOT_FOUND);
        return false;
    }
    require(!(attr&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT)));
    return true;
}
class Statement {
    sqlite3_stmt *p=nullptr;
public:
    Statement(sqlite3 *db,const char *sql){
        require(sqlite3_prepare_v2(db,sql,-1,&p,nullptr)==SQLITE_OK);
    }
    Statement(const Statement&)=delete;
    ~Statement(){sqlite3_finalize(p);}
    void number(int i,Tick value){require(sqlite3_bind_int64(p,i,value)==SQLITE_OK);}
    void bytes(int i,const std::string &buf){
        require(sqlite3_bind_blob(p,i,buf.data(),static_cast<int>(buf.size()),SQLITE_TRANSIENT)==SQLITE_OK);
    }
    bool next(){
        const int result=sqlite3_step(p);
        require(result==SQLITE_ROW||result==SQLITE_DONE);
        return result==SQLITE_ROW;
    }
    Tick get(int i){return sqlite3_column_int64(p,i);}
    std::string data(int i){
        auto raw=static_cast<const char*>(sqlite3_column_blob(p,i));
        const int n=sqlite3_column_bytes(p,i);
        require(raw&&n>0&&n<512*1024);
        return {raw,static_cast<size_t>(n)};
    }
};
// Protect body, source and grouping identity together. No plaintext sidecar,
// text index or query log. The statistics table receives numbers only.
std::string protect(const std::string &in,bool seal){
    DATA_BLOB src{static_cast<DWORD>(in.size()),reinterpret_cast<BYTE*>(const_cast<char*>(in.data()))},out{};
    require(seal?CryptProtectData(&src,L"ZapIME.LocalInput.1",nullptr,nullptr,nullptr,CRYPTPROTECT_UI_FORBIDDEN,&out)
                :CryptUnprotectData(&src,nullptr,nullptr,nullptr,nullptr,CRYPTPROTECT_UI_FORBIDDEN,&out));
    struct Clear { DATA_BLOB &v;~Clear(){SecureZeroMemory(v.pbData,v.cbData);LocalFree(v.pbData);} } clear{out};
    return {reinterpret_cast<char*>(out.pbData),out.cbData};
}
bool appName(const std::string &app){
    return app.size()>4&&app.size()<768&&app.find('\0')==app.npos&&
        app.find_first_of("\\/:*?\"<>|")==app.npos&&!_wcsicmp(zaplib::wide(app.substr(app.size()-4)).c_str(),L".exe");
}
bool sameApp(const std::string &a,const std::string &b){
    return CompareStringOrdinal(zaplib::wide(a).c_str(),-1,zaplib::wide(b).c_str(),-1,TRUE)==CSTR_EQUAL;
}
Policy validated(const Json &v){
    auto policy=v.get<Policy>();
    require(Json(policy)==v&&policy.rev&&policy.rev<=maxRevision&&
         (policy.hours==1||policy.hours==24||policy.hours==168)&&
         policy.excluded.size()<=100&&zapset::validChord(policy.key),"invalid");
    for(auto &app:policy.excluded)require(appName(app),"invalid");
    return policy;
}
Tick localDay(Tick at){
    ULARGE_INTEGER u{};
    u.QuadPart=static_cast<ULONGLONG>(at)*10000+116444736000000000ULL;
    FILETIME f{u.LowPart,u.HighPart};SYSTEMTIME utc{},local{};
    require(FileTimeToSystemTime(&f,&utc)&&SystemTimeToTzSpecificLocalTime(nullptr,&utc,&local)&&
            SystemTimeToFileTime(&local,&f));
    u.LowPart=f.dwLowDateTime;u.HighPart=f.dwHighDateTime;
    return static_cast<Tick>((u.QuadPart-116444736000000000ULL)/10000)/day;
}
class Store {
    struct Closer {void operator()(sqlite3 *db){sqlite3_close_v2(db);}};
    std::unique_ptr<sqlite3,Closer> handle;
    bool transaction=false;
public:
    sqlite3 *db=nullptr;
    Policy policy;
    void exec(const char *sql){require(sqlite3_exec(db,sql,nullptr,nullptr,nullptr)==SQLITE_OK);}
    explicit Store(bool write,bool allowCreate=false){
        auto base=location(),file=base/L"journal.db";
        const bool fresh=!existsFile(file);
        if(fresh&&!allowCreate)return;
        if(fresh)fs::create_directories(base);
        for(auto suffix:{L"journal.db-journal",L"journal.db-wal",L"journal.db-shm"})existsFile(base/suffix);
        const auto rc=sqlite3_open_v2(file.u8string().c_str(),&db,
            write?(SQLITE_OPEN_READWRITE|(allowCreate?SQLITE_OPEN_CREATE:0)):SQLITE_OPEN_READONLY,nullptr);
        handle.reset(db);require(rc==SQLITE_OK);
        sqlite3_busy_timeout(db,800);
        if(write)exec("PRAGMA secure_delete=ON; PRAGMA synchronous=FULL; BEGIN IMMEDIATE");
        else exec("BEGIN");
        transaction=true;
        if(fresh){
            exec("CREATE TABLE IF NOT EXISTS config(id INTEGER PRIMARY KEY,value BLOB NOT NULL);"
                 "CREATE TABLE IF NOT EXISTS groups_v1(id INTEGER PRIMARY KEY AUTOINCREMENT,version INTEGER NOT NULL,"
                 " last INTEGER NOT NULL,content BLOB NOT NULL);"
                 "CREATE INDEX IF NOT EXISTS recent_v1 ON groups_v1(last DESC,id DESC);"
                 "CREATE TABLE IF NOT EXISTS daily(d INTEGER PRIMARY KEY,chars INTEGER,ms INTEGER,"
                 " f INTEGER,fh INTEGER,i INTEGER,ih INTEGER,m INTEGER,mh INTEGER,partial INTEGER)");
            Statement seed(db,"INSERT OR IGNORE INTO config VALUES(1,?)");
            seed.bytes(1,protect(Json(policy).dump(),true));seed.next();
        }
        Statement read(db,"SELECT value FROM config WHERE id=1");
        require(read.next());
        policy=validated(Json::parse(protect(read.data(0),false)));
    }
    ~Store(){if(transaction)sqlite3_exec(db,"ROLLBACK",nullptr,nullptr,nullptr);}
    void commit(){if(transaction){exec("COMMIT");transaction=false;}}
    void store(Policy p){
        require(p.rev==policy.rev&&p.rev<maxRevision,"changed");
        ++p.rev;
        Statement save(db,"UPDATE config SET value=? WHERE id=1");
        save.bytes(1,protect(Json(p).dump(),true));save.next();policy=std::move(p);
    }
    Tick countBefore(Tick before){
        Statement q(db,"SELECT count(*) FROM groups_v1 WHERE last<=?");
        q.number(1,before);require(q.next());return q.get(0);
    }
    void purge(Tick at){
        Statement q(db,"DELETE FROM groups_v1 WHERE last<=?");
        q.number(1,at-policy.hours*hour);q.next();
        Statement s(db,"DELETE FROM daily WHERE d<?");s.number(1,localDay(at)-29);s.next();
    }
    void record(const Commit &e){
        const auto w=zaplib::wide(e.text);
        require(!w.empty()&&w.size()<=8192&&w.find(L'\0')==w.npos&&!e.scope.empty()&&e.scope.size()<192);
        Json item;Tick id=0;
        {
            Statement previous(db,"SELECT id,last,content FROM groups_v1 ORDER BY last DESC,id DESC LIMIT 1");
            if(previous.next()&&e.when>=previous.get(1)&&e.when-previous.get(1)<15*minute){
                auto prior=Json::parse(protect(previous.data(2),false));
                if(prior.at("scope")==e.scope&&prior.at("app")==e.app&&
                   prior.at("units").get<size_t>()+w.size()<=8192&&prior.at("parts").size()<256){
                    item=std::move(prior);id=previous.get(0);
                }
            }
        }
        if(!id){
            require(countBefore(INT64_MAX)<5000,"full");
            item={{"app",e.app},{"scope",e.scope},{"units",0},{"parts",Json::array()}};
        }
        auto &parts=item.at("parts");
        bool split=parts.empty()||e.when-item.value("last",e.when)>=minute;
        for(size_t start=0;start<e.text.size();){
            auto line=e.text.find('\n',start);
            auto end=line==std::string::npos?e.text.size():line+1;
            if(split||parts.empty()||parts.back().at("text").get_ref<const std::string&>().back()=='\n')
                parts.push_back({{"at",e.when},{"text",""}});
            parts.back().at("text").get_ref<std::string&>().append(e.text,start,end-start);
            start=end;split=true;
        }
        item["units"]=item.at("units").get<size_t>()+w.size();item["last"]=e.when;
        Statement save(db,id?"UPDATE groups_v1 SET last=?,content=?,version=version+1 WHERE id=?":
                             "INSERT INTO groups_v1(last,content,version) VALUES(?,?,1)");
        save.number(1,e.when);save.bytes(2,protect(item.dump(),true));if(id)save.number(3,id);
        save.next();
    }
    void dayRow(Tick at,bool partial){
        Statement add(db,"INSERT OR IGNORE INTO daily VALUES(?,0,0,0,0,0,0,0,0,?)");
        add.number(1,localDay(at));add.number(2,partial?1:0);add.next();
        if(partial){
            Statement mark(db,"UPDATE daily SET partial=1 WHERE d=?");
            mark.number(1,localDay(at));mark.next();
        }
    }
    void aggregate(const Commit &e){
        require(e.chars>=0&&e.chars<=8192&&e.elapsed>=0&&e.elapsed<=86400000&&e.method>=other&&e.method<=mixed);
        dayRow(e.when,false);
        Statement update(db,"UPDATE daily SET chars=chars+?,ms=ms+?,f=f+?,fh=fh+?,i=i+?,ih=ih+?,m=m+?,mh=mh+? WHERE d=?");
        update.number(1,e.chars);update.number(2,e.chars?e.elapsed:0);
        for(int i=0;i<3;++i){
            update.number(3+2*i,e.method==i);update.number(4+2*i,e.method==i&&e.first);
        }
        update.number(9,localDay(e.when));update.next();
    }
};
bool paused(){return existsFile(location()/L"paused");}
bool contains(const std::string &s,const std::wstring &q){
    if(q.empty())return true;
    auto text=zaplib::wide(s);
    return FindNLSStringEx(LOCALE_NAME_INVARIANT,FIND_FROMSTART|NORM_IGNORECASE,
        text.c_str(),static_cast<int>(text.size()),q.data(),static_cast<int>(q.size()),nullptr,nullptr,nullptr,0)>=0;
}
Json list(Store &s,const Json &in,Tick at){
    const auto app=in.value("app","");
    const bool recovery=in.value("recover",false);
    if(recovery)require(s.policy.history&&!app.empty()&&s.policy.allows(app)&&!paused(),"blocked");
    auto q=zaplib::wide(in.value("query",""));
    require(q.size()<=128);
    const int start=in.value("start",0);require(start>=0&&start<=5000);
    Json result=Json::array();
    std::set<std::string> sources;
    Statement st(s.db,"SELECT id,version,last,content FROM groups_v1 WHERE last>? ORDER BY last DESC,id DESC");
    st.number(1,at-s.policy.hours*hour);int total=0;
    while(st.next()){
        auto item=Json::parse(protect(st.data(3),false));
        require(item.at("last")==st.get(2));
        auto source=item.at("app").get<std::string>();
        if(!recovery)sources.insert(source);
        if(!app.empty()&&!sameApp(app,source))continue;
        if(!q.empty()&&std::none_of(item.at("parts").begin(),item.at("parts").end(),
           [&](const Json &part){return contains(part.at("text").get_ref<const std::string&>(),q);}))continue;
        if(total++<start||result.size()>=12)continue;
        item.erase("scope");item.erase("units");
        item["id"]=st.get(0);item["version"]=st.get(1);item["expires"]=st.get(2)+s.policy.hours*hour;
        result.push_back(std::move(item));
    }
    return {{"rows",result},{"apps",sources},{"total",total}};
}
Json perform(Store &s,const Json &in,const std::string &op,Tick at){
    auto &p=s.policy;
    if(op=="list")return list(s,in,at);
    if(op=="stats"){
        Json values=Json::array();
        auto today=localDay(at);
        Statement st(s.db,"SELECT * FROM daily WHERE d BETWEEN ? AND ? ORDER BY d");
        st.number(1,today-29);st.number(2,today);
        while(st.next()){
            Json r=Json::array();
            r.push_back(today-st.get(0));
            for(int i=1;i<=9;++i)r.push_back(st.get(i));
            values.push_back(std::move(r));
        }
        return {{"days",values}};
    }
    if(op=="policy")return {{"count",s.countBefore(INT64_MAX)-s.countBefore(at-p.hours*hour)}};
    if(op=="expiry"){
        s.purge(at);
        if(p.stats&&!paused())s.dayRow(at,false);
        return Json::object();
    }
    require(in.at("rev")==p.rev,"changed");
    if(op=="select"||op=="remove"){
        Statement find(s.db,"SELECT version,last,content FROM groups_v1 WHERE id=?");
        auto id=in.at("id").get<Tick>();
        find.number(1,id);require(find.next()&&find.get(0)==in.at("version")&&
            find.get(1)>at-p.hours*hour,"changed");
        if(op=="remove"){
            Statement erase(s.db,"DELETE FROM groups_v1 WHERE id=?");
            erase.number(1,id);erase.next();s.store(p);return Json::object();
        }
        auto record=Json::parse(protect(find.data(2),false));
        require(record.at("last")==find.get(1),"changed");
        if(in.value("recover",false)){
            const auto app=in.at("app").get<std::string>();
            require(p.history&&!paused()&&p.allows(app)&&sameApp(app,record.at("app").get<std::string>()),"blocked");
        }
        const auto &parts=record.at("parts");
        const auto &chosen=in.at("parts");
        require(chosen.is_array()&&chosen.size()<=parts.size()&&!chosen.empty(),"changed");
        std::set<size_t> indices;
        for(auto &v:chosen)require(v.is_number_unsigned()&&v.get<size_t>()<parts.size()&&indices.insert(v.get<size_t>()).second,"changed");
        std::string combined;
        for(auto i:indices)combined+=parts.at(i).at("text").get_ref<const std::string&>();
        require(!combined.empty()&&combined.find('\0')==combined.npos&&zaplib::wide(combined).size()<=8192);
        return {{"text",combined},{"expires",find.get(1)+p.hours*hour}};
    }
    if(op=="clearHistory"||op=="clearStats"){
        if(op=="clearHistory"){
            const auto n=s.countBefore(INT64_MAX)-s.countBefore(at-p.hours*hour);
            require(in.at("count")==n,"changed");s.exec("DELETE FROM groups_v1");
        }else{
            s.exec("DELETE FROM daily");if(p.stats)s.dayRow(at,true);
        }
        s.store(p);return Json::object();
    }
    if(op=="configure"){
        auto next=validated(in.at("policy"));
        require(next.rev==p.rev,"changed");
        if(next.key!=p.key||(!p.history&&next.history)){
            auto prefs=zapset::load();
            require(!prefs.contains("error")&&prefs.at("clip")!=next.key&&prefs.at("marks")!=next.key&&
                    (next.key==p.key||next.key!=zapset::assistantKey()),"conflict");
            if(next.history&&next.key!=p.key)require(zapset::available(next.key),"conflict");
        }
        if(next.hours<p.hours){
            auto affected=s.countBefore(at-next.hours*hour)-s.countBefore(at-p.hours*hour);
            if(affected>0&&in.value("affected",Tick(-1))!=affected)return {{"error","confirm"},{"affected",affected}};
        }
        s.purge(at);
        if(next.stats!=p.stats)s.dayRow(at,true);
        s.store(next);s.purge(at);return Json::object();
    }
    if(op=="retry"){
        s.store(p);s.purge(at);return Json::object();
    }
    throw Problem{"invalid"};
}
} // namespace

std::string application(DWORD pid) noexcept {
    try{
        zapipc::Handle process(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,FALSE,pid));
        std::wstring value(32768,0);DWORD n=static_cast<DWORD>(value.size());
        if(!process||!QueryFullProcessImageNameW(process.h,0,value.data(),&n))return {};
        value.resize(n);
        return fs::path(value).filename().u8string();
    }catch(...){return {};}
}
bool Policy::allows(const std::string &app)const{
    if(!appName(app)||!_wcsnicmp(zaplib::wide(app).c_str(),L"ZapIMEHost",10)||sameApp(app,"ZapIME.Fluent.exe"))return false;
    return std::none_of(excluded.begin(),excluded.end(),[&](const auto &s){return sameApp(s,app);});
}
LONG64 Policy::flags(const std::string &app)const{
    if((!history&&!stats)||!allows(app))return 0;
    return (LONG64(rev)<<40)|(history?(historyBit|(LONG64(key)<<29)):0)|(stats?statsBit:0);
}
Policy readPolicy(){Store db(false);return db.policy;}
LONG64 routing(const std::string &app) noexcept {
    try{return paused()?0:readPolicy().flags(app);}catch(...){return 0;}
}
Method spelling(std::string_view typed,std::string_view reading){
    if(typed.empty()||reading.empty()||typed.size()>128||reading.size()>256)return other;
    // The decoder supplies canonical, space-separated syllables. Track both
    // alternatives for one-letter syllables. Never infer from word length.
    std::array<unsigned,129> paths{};paths[0]=1;
    while(!reading.empty()){
        auto sep=reading.find(' ');auto syllable=reading.substr(0,sep);
        if(syllable.empty())return other;
        std::array<unsigned,129> next{};
        for(size_t i=0;i<typed.size();++i)if(paths[i]&&typed[i]==syllable[0]){
            for(unsigned mode=0;mode<4;++mode)if(paths[i]&(1u<<mode)){
                if(typed.substr(i,syllable.size())==syllable)
                    next[i+syllable.size()]|=1u<<(mode|1);
                next[i+1]|=1u<<(mode|2);
            }
        }
        paths=next;if(sep==reading.npos)break;reading.remove_prefix(sep+1);
    }
    auto flags=paths[typed.size()];
    return flags&2?full:flags&4?initials:flags&8?mixed:other;
}
void markFailure() noexcept {
    try{
        auto file=location()/L"paused";
        zapipc::Handle h(CreateFileW(file.c_str(),GENERIC_WRITE,FILE_SHARE_READ,nullptr,
            OPEN_ALWAYS,FILE_ATTRIBUTE_NORMAL|FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
    }catch(...){}
}
bool append(const Commit &e) noexcept {
    try{
        if(!e.rev||paused()||(!e.history&&!e.stats)||(!e.history&&!e.text.empty()))return false;
        Store db(true);
        auto &policy=db.policy;
        if(!db.db||policy.rev!=e.rev||!policy.allows(e.app)||paused()||
            policy.history!=e.history||policy.stats!=e.stats)return false;
        db.purge(e.when);
        if(e.history)db.record(e);
        if(e.stats)db.aggregate(e);
        db.commit();return true;
    }catch(...){markFailure();return false;}
}
Json request(const Json &in,Tick at) noexcept {
    try{
        const auto name=in.at("op").get<std::string>();
        const bool writing=name!="policy"&&name!="list"&&name!="stats"&&name!="select";
        // Reject a first-time collision before SQLite creates an empty file.
        // The transaction below also checks the live binding on every change.
        if(name=="configure"&&!existsFile(location()/L"journal.db"))
            require(validated(in.at("policy")).key!=zapset::assistantKey(),"conflict");
        Store db(writing,name=="configure");
        if(!db.db&&writing&&name!="expiry")return {{"error","changed"}};
        if(!db.db&&name=="select")return {{"error","changed"}};
        Json answer=db.db?perform(db,in,name,at):Json{{"rows",Json::array()},{"apps",Json::array()},
            {"days",Json::array()},{"total",0},{"count",0}};
        db.commit();
        if(name=="retry"&&paused())require(DeleteFileW((location()/L"paused").c_str())!=FALSE);
        answer["policy"]=db.policy;answer["paused"]=paused();
        if(name=="policy"){
            zapipc::Handle conflict(OpenEventW(SYNCHRONIZE,FALSE,conflictName));
            answer["conflict"]=conflict&&WaitForSingleObject(conflict.h,0)==WAIT_OBJECT_0;
        }
        return answer;
    }catch(const Problem &e){return {{"error",e.kind}};}
    catch(...){return {{"error","storage"}};}
}
void expire() noexcept{request({{"op","expiry"}});}
}
