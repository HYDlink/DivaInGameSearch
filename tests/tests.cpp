#include "core.h"
#include "selector.h"
#include "song_metadata.h"
#include "dsc_bpm.h"
#include "ui_state.h"
#include <Windows.h>
#include <fstream>
#include <iostream>
#include <stdexcept>

static int checks=0;
// 检查条件，失败抛出中文说明；参数 value/text 为断言与原因。
static void Check(bool value,const char* text) { ++checks; if(!value) throw std::runtime_error(text); }
// 在测试隔离目录写入夹具；参数 path/text 为目标与 UTF-8 内容。
static void Write(const diva::fs::path& path,const std::string& text) { diva::fs::create_directories(path.parent_path()); std::ofstream out(path,std::ios::binary); out<<text; }
// 提供可控内存协议，记录阶段调用。
struct FakeMemory:diva::Memory {
    diva::Snapshot state{true,5,6,1,728,3,0,48,3};
    int transitions=0,selections=0,failSelections=0,stylePrepares=0,styleToggles=0,styleClears=0;
    int availableStyles=3;
    bool fail=false,directEnabled=false,allowStyleSwitch=false;
    // 返回本帧状态副本。
    diva::Snapshot Read() override { return state; }
    // 记录目标菜单；参数 next 为菜单编号。
    bool Transition(int next) override { ++transitions;state.subCurrent=next;state.subNext=next+1;state.subProc=1;return !fail; }
    // 模拟请求字段写入；参数 request 为定位动作。
    bool Select(const diva::Request& request) override { ++selections;if(failSelections>0) { --failSelections;return false; }state.pvid=request.pvid;state.difficulty=request.difficulty;state.style=request.style;return !fail; }
    // 按测试条件启用原界面路径。
    bool SupportsDirect() const override { return directEnabled; }
    // 只模拟目标请求缓存更新，实际高亮仍必须独立读回；参数 request 为目标。
    bool DirectSelect(const diva::Request& request) override { return Select(request); }
    // 模拟切换难度以刷新 NC 可用风格选项；参数 request 为目标。
    bool PrepareStyleSwitch(const diva::Request& request) override { ++stylePrepares;if(!allowStyleSwitch || fail) return false; state.visibleDifficulty=request.difficulty;return true; }
    // 模拟向 NC 注入 F7 切换风格，按可用风格数循环推进。
    bool RequestStyleToggle() override { ++styleToggles;if(!allowStyleSwitch || fail || availableStyles<=0) return false; state.style=(state.style+1)%availableStyles;return true; }
    // 记录切换标志清理。
    void ClearStyleToggle() override { ++styleClears; }
};
// 验证 Unicode、读音、全局过滤和排序。
static void TestSearch() {
    using namespace diva;
    Check(Normalize("ＡＢＣ　１２３")=="abc123","全半角规范化失败");
    Check(Normalize("メルト")==Normalize("めると"),"平片假名统一失败");
    Check(Romanize("せんぼんざくら")=="senbonzakura","假名转写失败");
    Check(Romanize("きゃっと")=="kyatto","拗音促音失败");
    Check(Romanize("シェイク")=="sheiku" && Romanize("ファインダー")=="faindaa","外来语假名转写失败");
    Check(Normalize("ÉTOILE")==Normalize("étoile"),"Unicode 大小写统一失败");
    Catalog c;
    for(int id:{637,2,1}) {
        Song s; s.id=id; s.name=id==637?"千本桜":"恋は戦争"; s.english=id==637?"Senbonzakura":"Love is War";
        s.reading=id==637?"センボンザクラ":"こいはせんそう"; s.aliases=id==637?"千本樱":"恋战"; s.sources={id==637?"曲包甲":"曲包乙"};
        s.charts[0][3]={float(id%10),"rom/script/x.dsc",s.sources.front(),true}; PrepareSong(s); c.songs.push_back(s);
    }
    Query q; q.text="千本樱"; Check(Search(c,q,{}).size()==1,"中文别名失败");
    q.text="ＳＥＮＢＯＮＺＡＫＵＲＡ"; Check(Search(c,q,{}).size()==1,"英文兼容字符失败");
    q.text="せんぼんざくら"; Check(Search(c,q,{}).size()==1,"假名检索失败");
    q.text="koi ha senso"; Check(Search(c,q,{}).size()==2,"长音与多词检索失败");
    q.text="000637"; Check(Search(c,q,{}).size()==1,"前导零编号失败");
    q.text="PV_637"; Check(Search(c,q,{}).size()==1,"带前缀编号失败");
    q.text="love war"; Check(Search(c,q,{}).size()==2,"多词匹配失败");
    q.text="曲包甲"; q.modMode=true; Check(Search(c,q,{}).size()==1,"Mod 名搜索失败");
    q={};q.favoritesOnly=true;q.difficulty=3; Check(Search(c,q,{637}).size()==1,"组合过滤失败");
    q.difficulty=4; Check(Search(c,q,{637}).empty(),"缺失难度过滤失败");
    q={}; q.style=1; Check(Search(c,q,{}).empty(),"未生效风格过滤失败");
    q={}; q.sortColumn=SongSortColumn::Pvid; q.sortDirection=SortDirection::Ascending; auto results=Search(c,q,{}); Check(c.songs[results.front().index].id==1,"全局编号升序排序失败");
    q.sortDirection=SortDirection::Descending; results=Search(c,q,{}); Check(c.songs[results.front().index].id==637,"全局编号降序排序失败");
    q.sortColumn=SongSortColumn::Extreme; q.sortDirection=SortDirection::Descending; results=Search(c,q,{}); Check(c.songs[results.front().index].id==637,"等级全局降序排序失败");
    q.sortDirection=SortDirection::Ascending; results=Search(c,q,{}); Check(c.songs[results.front().index].id==1,"等级升序排序失败");
    {
        Catalog levels;
        for(int id:{1,2,3}) {
            Song song; song.id=id; song.name="曲"+std::to_string(id); song.sources={"曲包"};
            song.charts[0][0].available=true;
            if(id!=1) song.charts[0][3]={id==2?9.0f:6.0f,"x.dsc","曲包",true};
            if(id==2) { song.metadata.releaseDate=20150101; song.metadata.bpm[3]=ParseBpmValue("133~267"); }
            if(id==3) { song.metadata.releaseDate=20100108; song.metadata.bpm[3]=ParseBpmValue("180"); }
            PrepareSong(song); levels.songs.push_back(std::move(song));
        }
        q={}; q.sortColumn=SongSortColumn::Extreme; q.sortDirection=SortDirection::Ascending; auto ordered=Search(levels,q,{});
        Check(levels.songs[ordered[0].index].id==3 && levels.songs[ordered[1].index].id==2 && levels.songs[ordered[2].index].id==1,"等级升序未把缺失难度排在最后");
        q.sortDirection=SortDirection::Descending; ordered=Search(levels,q,{});
        Check(levels.songs[ordered[0].index].id==2 && levels.songs[ordered[1].index].id==3 && levels.songs[ordered[2].index].id==1,"等级降序未把缺失难度排在最后");
        q.sortColumn=SongSortColumn::ReleaseDate; q.sortDirection=SortDirection::Ascending; ordered=Search(levels,q,{});
        Check(levels.songs[ordered[0].index].id==3 && levels.songs[ordered[1].index].id==2 && levels.songs[ordered[2].index].id==1,"发布日期升序未把缺失日期排在最后");
        q.sortDirection=SortDirection::Descending; ordered=Search(levels,q,{});
        Check(levels.songs[ordered[0].index].id==2 && levels.songs[ordered[1].index].id==3 && levels.songs[ordered[2].index].id==1,"发布日期降序未把缺失日期排在最后");
        q.sortColumn=SongSortColumn::Bpm; q.sortDirection=SortDirection::Ascending; ordered=Search(levels,q,{});
        Check(levels.songs[ordered[0].index].id==3 && levels.songs[ordered[1].index].id==2 && levels.songs[ordered[2].index].id==1,"BPM 升序未按上限排序或未把缺失排最后");
        q.sortDirection=SortDirection::Descending; ordered=Search(levels,q,{});
        Check(levels.songs[ordered[0].index].id==2 && levels.songs[ordered[1].index].id==3 && levels.songs[ordered[2].index].id==1,"BPM 降序未按上限排序或未把缺失排最后");
    }
    CountPackSongs(c);
    Check(c.packSongCounts[0]["曲包甲"]==1 && c.packSongCounts[0]["曲包乙"]==2 && c.packSongCounts[1].empty(),"来源歌曲数未按风格统计");
    Check(c.styleSongCounts[0]==3 && c.styleSongCounts[1]==0 && c.styleSongCounts[2]==0,"风格可用歌曲数统计错误");
    q={};
    q.text="不存在的歌曲"; Check(Search(c,q,{}).empty(),"无结果处理失败");
    Catalog names;
    for(int id:{2,3,1}) {
        Song song; song.id=id; song.name=id==2?"Ｂ":id==3?"a":"Ａ";
        song.charts[0][3].available=true; PrepareSong(song); names.songs.push_back(std::move(song));
    }
    q={}; q.sortColumn=SongSortColumn::Name; q.sortDirection=SortDirection::Ascending; results=Search(names,q,{});
    Check(names.songs[results[0].index].id==1 && names.songs[results[1].index].id==3 && names.songs[results[2].index].id==2,"名称排序未统一全角与大小写或稳定编号");
    q.text="a"; results=Search(names,q,{});
    Check(results.size()==2 && results[0].score==900 && results[1].score==900,"缓存名称精确匹配改变相关度");
}
// 验证真实格式 priority、enabled、include、字段覆盖与 NC 继承；参数 root 为本项目根目录。
static void TestCatalog(const diva::fs::path& root) {
    using namespace diva; auto test=root/L"tests/runtime";
    std::error_code ec; fs::remove_all(test,ec);
    fs::create_directories(test); auto h=test/L"home",g=test/L"game";
    Write(h/L"data/base_pv_db.txt","pv_001.song_name=原名\npv_001.song_name_reading=あいう\npv_001.difficulty.extreme.length=1\npv_001.difficulty.extreme.0.script_file_name=rom/script/base.dsc\npv_001.difficulty.extreme.0.level=PV_LV_08_5\n");
    Write(g/L"config.toml","enabled=true\nmods='mods'\npriority=['高','禁用','低','NC']\n");
    Write(g/L"mods/高/config.toml","enabled=true\nname='高优先级'\ninclude=['子目录']\n");
    Write(g/L"mods/高/子目录/rom/mod_pv_db.txt","pv_001.song_name=实际名称\npv_001.difficulty.hard.length=1\npv_001.difficulty.hard.0.script_file_name=rom/script/mod.dsc\npv_001.difficulty.hard.0.level=PV_LV_07_0\n");
    Write(g/L"mods/高/子目录/rom/script/mod.dsc","测试脚本占位，不执行");
    Write(g/L"mods/低/config.toml","include=['.']\nname='低优先级'\n");
    Write(g/L"mods/低/rom/mod_pv_db.txt","pv_001.song_name=不应覆盖\npv_001.song_name_en=English Alias\n");
    Write(g/L"mods/禁用/config.toml","enabled=false\ninclude=['.']\n");
    Write(g/L"mods/禁用/rom/mod_pv_db.txt","pv_001.song_name=禁用错误\npv_900.song_name=不应加载\n");
    Write(g/L"mods/未列出/config.toml","include=['.']\n");
    Write(g/L"mods/未列出/rom/mod_pv_db.txt","pv_901.song_name=不在优先级中\n");
    Write(g/L"mods/NC/config.toml","include=['.']\ndll=['NewClassics.dll']\n");
    Write(g/L"mods/NC/rom/nc_db.toml","[[songs]]\nid=1\n[[songs.extreme]]\nstyle='ARCADE'\n[[songs.extreme]]\nstyle='CONSOLE'\nscript_file_name='rom/script_nc/nc.dsc'\nlevel='PV_LV_09_5'\n");
    Write(g/L"mods/NC/rom/script_nc/nc.dsc","测试脚本占位，不执行");
    Write(h/L"aliases.toml","[aliases]\n1='中文别名'\n");
    auto c=LoadCatalog(h,g);
    Check(c.songs.size()==1,"禁用或非 priority 来源被加载");
    const auto& song=c.songs[0];
    Check(song.name=="实际名称","DML 首项优先或 include 解析失败");
    Check(song.english=="English Alias","逐字段合并丢失名称");
    Check(song.charts[0][2].source=="高优先级" && song.charts[0][2].available,"脚本实际来源解析失败");
    Check(song.charts[0][3].available && song.charts[0][3].level==8.5f,"NC 无脚本继承失败");
    Check(song.charts[1][3].available && song.charts[1][3].level==9.5f,"NC 风格分离失败");
    Check(!song.charts[2][3].available,"未定义 NC 风格误生效");
    Check(song.aliases.empty(),"已废弃的 aliases.toml 仍被读取");
    Write(g/L"config.toml","enabled=true\nmods='mods'\npriority=['高','禁用','低','NC','歌词']\n");
    Write(g/L"mods/歌词/config.toml","enabled=true\nname='改过名的歌词包'\ninclude=['.']\n");
    Write(g/L"mods/歌词/use_song_name/rom_steam_cn/rom/pv_db.txt","pv_001.song_name=简体译名\npv_999.song_name=不存在歌曲\n");
    Write(g/L"mods/歌词/use_song_name/rom_steam_tw/rom/pv_db.txt","pv_001.song_name=繁體譯名\n");
    auto translated=LoadCatalog(h,g); Query translatedQuery; translatedQuery.text="简体译名";
    Check(translated.songs.size()==1 && translated.songs[0].name=="实际名称" && Search(translated,translatedQuery,{}).size()==1,"简体歌名未作为别名加载或创建了额外歌曲");
    translatedQuery.text="繁體譯名"; Check(Search(translated,translatedQuery,{}).size()==1,"繁体歌名未加载");
    translatedQuery.text="中文别名"; Check(Search(translated,translatedQuery,{}).empty(),"已废弃的 aliases.toml 仍参与检索");
    Check(translated.configurationKey!=c.configurationKey,"中文歌名文件未加入配置指纹");
    Write(g/L"mods/歌词/config.toml","enabled=false\nname='改过名的歌词包'\ninclude=['.']\n");
    translatedQuery.text="简体译名"; Check(Search(LoadCatalog(h,g),translatedQuery,{}).empty(),"禁用的歌词模组仍被加载");
    // 重现641：人物包复制原版脚本字段，磁盘无松散文件时仍应读取官方CPK谱面。
    Write(g/L"mods/低/rom/mod_pv_db.txt","pv_001.song_name=不应覆盖\npv_001.song_name_en=English Alias\npv_001.difficulty.extreme.0.script_file_name=rom/script/base.dsc\n");
    auto copied=LoadCatalog(h,g);Query copiedQuery;copiedQuery.text="实际名称";
    Check(copied.songs[0].charts[0][3].available && copied.songs[0].charts[0][3].source=="原版" && Search(copied,copiedQuery,{}).size()==1,"Mod重复原版CPK脚本路径导致歌曲被过滤");
    Write(g/L"mods/低/rom/mod_pv_db.txt","pv_001.difficulty.extreme.0.script_file_name=rom/script/nonexistent.dsc\n");
    auto missing=LoadCatalog(h,g);Check(!missing.songs[0].charts[0][3].available,"陌生脚本被无条件当作CPK内原版谱面");
    Check(SaveFavorites(h/L"favorites.txt",{1,637}) && LoadFavorites(h/L"favorites.txt").size()==2,"收藏持久化失败");
    // 验证曲目别名双文件机制：首次自动生成、不覆盖用户文件、新增PVID更新参照表、附加别名与中文Mod译名共存。
    auto readAll=[](const fs::path& p){ std::ifstream in(p,std::ios::binary); return std::string(std::istreambuf_iterator<char>(in),{}); };
    const auto aliasUser=h/L"song_aliases.toml",aliasRef=h/L"song_aliases_reference.toml";
    Check(fs::exists(aliasUser) && fs::exists(aliasRef),"首次加载未自动生成曲目别名用户表与参照表");
    Check(readAll(aliasUser).find("[song]")!=std::string::npos && readAll(aliasRef).find("1 = \"\"")!=std::string::npos,"曲目别名模板缺少[song]或PVID行");
    const std::string customAliases="[song]\n1 = \"自定义别名|别名二\"\n99999 = \"未知曲目\"\n";
    Write(aliasUser,customAliases);
    auto withAliases=LoadCatalog(h,g);
    Check(readAll(aliasUser)==customAliases,"二次加载意外覆盖了用户曲目别名表");
    Check(withAliases.songs[0].name=="实际名称","曲目别名不应替换歌曲主标题");
    Check(withAliases.songs[0].aliases.find("自定义别名|别名二")!=std::string::npos,"用户曲目别名未生效");
    // 验证曲目元信息（发布日期与 BPM）：三语日期格式、区间解析、内置加载与用户字段级覆盖。
    Check(ParseReleaseDate("2010-01-08")==20100108 && ParseReleaseDate("invalid")==0,"发布日期解析失败");
    Check(FormatReleaseDate(20100108,"zh-CN")=="2010-01-08" && FormatReleaseDate(20100108,"ja")=="2010/01/08" && FormatReleaseDate(20100108,"en")=="01/08/2010","三语数字日期格式化失败");
    const auto rangeBpm=ParseBpmValue("133~267");
    Check(rangeBpm.available && rangeBpm.minBpm==133.0f && rangeBpm.maxBpm==267.0f && !ParseBpmValue("废弃谱面").available,"BPM 区间或废弃谱面解析失败");
    Write(h/L"data/song_metadata.toml","[song.1]\nrelease_date = \"2010-01-08\"\nexex_release_date = \"2014-07-17\"\nbpm = \"175\"\n");
    const auto metaUser=h/L"song_metadata.toml";
    auto withBuiltinMeta=LoadCatalog(h,g);
    Check(fs::exists(metaUser),"首次加载未生成用户元信息覆盖模板 song_metadata.toml");
    Check(withBuiltinMeta.songs[0].metadata.releaseDate==20100108 && withBuiltinMeta.songs[0].metadata.exexReleaseDate==20140717 && ResolveSongBpm(withBuiltinMeta.songs[0],-1).text=="175","内置曲目元信息未生效");
    const std::string userMeta="[song.1]\nbpm_extreme = \"133~267\"\nnote = \"测试变速\"\n";
    Write(metaUser,userMeta);
    auto withUserMeta=LoadCatalog(h,g);
    Check(readAll(metaUser)==userMeta,"二次加载意外覆盖了用户 song_metadata.toml");
    Check(withUserMeta.songs[0].metadata.releaseDate==20100108 && ResolveSongBpm(withUserMeta.songs[0],3).text=="133~267" && withUserMeta.songs[0].metadata.bpmVaries && withUserMeta.songs[0].metadata.note=="测试变速","用户元信息字段级覆盖未生效");
    // 验证 ui_state.ini 读写与非法值回退。
    UiState st; st.songSortColumn=SongSortColumn::Bpm; st.songSortDirection=SortDirection::Descending; st.songFilterPack="高优先级"; st.songFilterDifficulty=3;
    Check(SaveUiState(h/L"ui_state.ini",st),"保存 ui_state.ini 失败");
    const auto loadedSt=LoadUiState(h/L"ui_state.ini");
    Check(loadedSt.songSortColumn==SongSortColumn::Bpm && loadedSt.songSortDirection==SortDirection::Descending && loadedSt.songFilterPack=="高优先级" && loadedSt.songFilterDifficulty==3,"读取 ui_state.ini 不一致");
    Check(!Search(withAliases,Query{"自定义别名"},{}).empty() && !Search(withAliases,Query{"别名二"},{}).empty(),"用户曲目多别名检索失败");
    Write(g/L"mods/高/子目录/rom/mod_pv_db.txt","pv_001.song_name=重建名称\npv_001.difficulty.extreme.length=0\npv_999.song_name=新增曲目\npv_999.difficulty.normal.length=1\npv_999.difficulty.normal.0.level=PV_LV_05_0\npv_999.difficulty.normal.0.script_file_name=rom/script/pv_001_hard.dsc\n");
    auto changed=LoadCatalog(h,g);
    Check(changed.songs[0].name=="重建名称" && !changed.songs[0].charts[0][3].available,"索引刷新未丢弃过期字段");
    Check(changed.configurationKey!=c.configurationKey,"数据库变化未改变启动指纹");
    Check(readAll(aliasRef).find("999 = \"\"")!=std::string::npos,"新增曲目未同步到自动参照表");
    Check(readAll(aliasUser)==customAliases,"新增曲目刷新时意外改写了用户别名表");
    Write(aliasUser,"[song\n1 = \"broken\"");
    auto broken=LoadCatalog(h,g);
    Check(!broken.songs.empty() && broken.songs[0].name=="重建名称","非法曲目别名表语法影响了基础曲库加载");
    Check(readAll(aliasUser)=="[song\n1 = \"broken\"","非法语法时不应改写用户别名表");
    // 验证 New Classics 专属 mod_nc_pv_db.txt：启用 NC 时加载，禁用 NC 时不加载。
    Write(g/L"mods/高/子目录/rom/mod_nc_pv_db.txt","pv_10033.song_name=【PD2】NC独占曲目\npv_10033.difficulty.hard.length=1\npv_10033.difficulty.hard.0.script_file_name=rom/script/mod.dsc\npv_10033.difficulty.hard.0.level=PV_LV_06_5\n");
    auto withNcPvdb=LoadCatalog(h,g);
    Query ncPvdbQuery; ncPvdbQuery.text="PD2";
    auto ncPvdbHits=Search(withNcPvdb,ncPvdbQuery,{});
    Check(ncPvdbHits.size()==1 && withNcPvdb.songs[ncPvdbHits[0].index].id==10033 && withNcPvdb.songs[ncPvdbHits[0].index].source=="高优先级","启用 NC 时未读取 mod_nc_pv_db.txt");
    Check(readAll(aliasRef).find("10033 = \"\"")!=std::string::npos,"mod_nc_pv_db.txt 新增曲目未同步到参照表");
    Write(g/L"mods/NC/config.toml","enabled=false\ninclude=['.']\ndll=['NewClassics.dll']\n");
    auto withoutNcPvdb=LoadCatalog(h,g);
    Check(Search(withoutNcPvdb,ncPvdbQuery,{}).empty(),"禁用 NC 时不应加载 mod_nc_pv_db.txt");
}
// 验证跨帧等待、拒绝、超时和独立读回。
static void TestSelector() {
    using namespace diva; FakeMemory m; Selector s; Request r{637,4,1,1};
    auto bad=m.state; bad.subCurrent=7; Check(!s.Submit(r,true,bad,0),"演奏状态未拒绝");
    bad=m.state; bad.supported=false; Check(!s.Submit(r,true,bad,0),"未知版本未拒绝");
    Check(!s.Submit(r,false,m.state,0),"缺失难度未拒绝");
    Check(s.Submit(r,true,m.state,0),"有效请求未接受");
    Check(!s.Submit(r,true,m.state,1),"重复请求未拒绝");
    s.Tick(m,10); Check(m.transitions==1 && m.selections==0,"准备菜单未先执行");
    s.Tick(m,109); Check(m.selections==0,"跨帧等待不足 100 毫秒");
    s.Tick(m,110); Check(m.transitions==2 && m.selections==1 && s.Busy(),"选曲提交顺序失败");
    m.state.subCurrent=5; m.state.subNext=6; m.state.visiblePvid=48;
    s.Tick(m,300); s.Tick(m,310); s.Tick(m,320); Check(s.Busy(),"仅请求字段一致时误报成功");
    m.state.visiblePvid=637; m.state.visibleDifficulty=4; s.Tick(m,330); s.Tick(m,340); Check(s.Busy(),"缺少连续读回确认"); s.Tick(m,350);
    Check(!s.Busy() && s.succeeded,"真实字段一致后未确认成功");
    m.state={true,5,6,1,728,3,0,48,3}; Check(s.Submit(r,true,m.state,1000),"后续请求未接受"); s.Tick(m,1001);s.Tick(m,1101);s.Tick(m,7001);
    Check(!s.Busy() && !s.succeeded,"超时没有停止或残留成功");
    m.state={true,5,6,1,728,3,0,48,3}; s.Submit(r,true,m.state,8000); s.Tick(m,8001);m.state.subCurrent=7;s.Tick(m,8200); Check(!s.Busy(),"离开允许菜单未取消");
    m.state={true,5,6,1,728,3,0,48,3};m.fail=true;s.Submit(r,true,m.state,9000);s.Tick(m,9001);Check(!s.Busy() && !s.succeeded,"内存写入失败未停止");m.fail=false;
    m.state={true,5,6,1,728,3,0,48,3};s.Submit(r,true,m.state,10000);m.state.supported=false;s.Tick(m,10001);Check(!s.Busy(),"执行中版本失效未停止");
    // 原样使用 01:26:58 与 01:29:24 实机采样：5/6、控制 1、实际 48，旧请求 728/3。
    FakeMemory normal;Selector ordinary;normal.state={true,5,6,1,728,3,0,48,2};Request hard{438,2,0,2};
    Check(ordinary.Submit(hard,true,normal.state,11000),"真实普通选曲采样被误拒绝");
    ordinary.Tick(normal,11001);normal.state.subProc=2;ordinary.Tick(normal,11200);Check(normal.selections==0,"菜单仍在处理请求时写入了歌曲");
    normal.state.subProc=1;normal.state.stable=false;ordinary.Tick(normal,11210);Check(normal.selections==0,"菜单尚未稳定时写入了歌曲");
    normal.state.stable=true;ordinary.Tick(normal,11400);Check(normal.selections==1 && normal.transitions==2,"普通选曲准备后未提交");
    normal.state.subCurrent=5;normal.state.subNext=6;normal.state.visiblePvid=438;normal.state.visibleDifficulty=3;
    ordinary.Tick(normal,11600);ordinary.Tick(normal,11610);ordinary.Tick(normal,11620);Check(ordinary.Busy(),"实际难度不一致时误报成功");
    normal.state.visibleDifficulty=2;ordinary.Tick(normal,11630);ordinary.Tick(normal,11640);ordinary.Tick(normal,11650);Check(ordinary.succeeded,"普通选曲独立读回一致后未成功");
    normal.state={true,5,6,1,438,2,0,438,2};normal.state.mode=0x101;Check(!ordinary.Submit(hard,true,normal.state,12000),"PV 观看模式未被拒绝");
    normal.state.mode=0;normal.state.subProc=2;Check(!ordinary.Submit(hard,true,normal.state,12001),"过渡菜单未被拒绝");
    normal.state.subProc=1;normal.state.visiblePvid=-1;Check(!ordinary.Submit(hard,true,normal.state,12002),"误用演奏对象的负 PVID 未拒绝");
    FakeMemory recover;Selector retry;recover.state={true,5,6,1,728,3,0,48,2};retry.Submit(hard,true,recover.state,13000);retry.Tick(recover,13001);
    recover.failSelections=1;retry.Tick(recover,13200);Check(retry.Busy() && recover.state.subCurrent==5 && recover.state.pvid==48 && recover.state.difficulty==2,"写入失败后未请求恢复原高亮");
    retry.Tick(recover,13210);Check(!retry.Busy() && !retry.succeeded && retry.message.find("已返回原选曲")!=std::string::npos,"恢复完成被误报为目标定位成功");
    FakeMemory inPlace;Selector native;inPlace.directEnabled=true;inPlace.state={true,5,6,1,728,3,0,48,2};native.Submit(hard,true,inPlace.state,14000);native.Tick(inPlace,14001);
    Check(inPlace.transitions==0 && inPlace.selections==1,"原界面定位不应发出顶层菜单切换");
    native.Tick(inPlace,14200);Check(native.Busy(),"原界面定位仅缓存更新时误报成功");
    inPlace.state.visiblePvid=438;inPlace.state.visibleDifficulty=2;native.Tick(inPlace,14210);native.Tick(inPlace,14220);native.Tick(inPlace,14230);Check(native.succeeded && inPlace.transitions==0,"原界面高亮确认失败");
    FakeMemory list;Selector playlist;list.directEnabled=true;list.state={true,6,7,1,728,3,0,48,-1};list.state.playlistSong=true;
    Check(playlist.Submit(hard,true,list.state,15000),"播放列表歌曲选择未接受");
    playlist.Tick(list,15001);Check(list.transitions==0 && list.selections==1,"播放列表定位触发了菜单切换");
    playlist.Tick(list,15200);Check(playlist.Busy(),"播放列表仅请求缓存变化时误报成功");
    list.state.visiblePvid=438;playlist.Tick(list,15205);Check(playlist.Busy(),"列表索引未确认时误报成功");
    list.state.playlistHighlightMatched=true;playlist.Tick(list,15210);playlist.Tick(list,15220);playlist.Tick(list,15230);
    Check(playlist.succeeded && list.transitions==0,"播放列表独立高亮未确认");
    list.state.visiblePvid=48;Check(playlist.Submit(hard,true,list.state,16000),"播放列表二次请求未接受");
    list.state.playlistSong=false;playlist.Tick(list,16001);Check(!playlist.Busy() && list.transitions==0 && list.selections==1,"退出歌曲选择后仍执行定位或切换菜单");
    // 验证 New Classics 跨风格自动切换：街机 -> 家用机（1 次切换）、街机 -> 混合（2 次切换）以及目标风格不可用时安全拒绝。
    FakeMemory consoleMem;Selector consoleSel;consoleMem.directEnabled=true;consoleMem.allowStyleSwitch=true;consoleMem.state={true,5,6,1,728,3,0,48,2};
    Request consoleReq{5,2,1,3};
    Check(consoleSel.Submit(consoleReq,true,consoleMem.state,17000),"跨风格主机定位请求未接受");
    consoleSel.Tick(consoleMem,17001);Check(consoleMem.stylePrepares==1 && consoleMem.styleToggles==0 && consoleMem.selections==0,"跨风格切换未先准备难度与列表");
    consoleSel.Tick(consoleMem,17050);Check(consoleMem.styleToggles==1 && consoleMem.state.style==1 && consoleMem.selections==0,"跨风格未触发游戏风格切换");
    consoleSel.Tick(consoleMem,17140);Check(consoleMem.selections==1 && consoleMem.transitions==0,"风格匹配后未在原界面提交定位");
    consoleMem.state.visiblePvid=5;consoleMem.state.visibleDifficulty=2;
    consoleSel.Tick(consoleMem,17250);consoleSel.Tick(consoleMem,17260);consoleSel.Tick(consoleMem,17270);
    Check(!consoleSel.Busy() && consoleSel.succeeded && consoleMem.state.style==1,"主机风格自动切换定位未确认成功");
    FakeMemory mixedMem;Selector mixedSel;mixedMem.directEnabled=true;mixedMem.allowStyleSwitch=true;mixedMem.state={true,5,6,1,728,3,0,48,2};
    Request mixedReq{5,2,2,4};
    Check(mixedSel.Submit(mixedReq,true,mixedMem.state,18000),"跨风格混合定位请求未接受");
    mixedSel.Tick(mixedMem,18001);mixedSel.Tick(mixedMem,18050);mixedSel.Tick(mixedMem,18140);mixedSel.Tick(mixedMem,18230);
    Check(mixedMem.styleToggles==2 && mixedMem.state.style==2 && mixedMem.selections==1,"混合风格二次切换定位失败");
    mixedMem.state.visiblePvid=5;mixedMem.state.visibleDifficulty=2;
    mixedSel.Tick(mixedMem,18340);mixedSel.Tick(mixedMem,18350);mixedSel.Tick(mixedMem,18360);
    Check(!mixedSel.Busy() && mixedSel.succeeded,"混合风格自动切换定位未确认成功");
    FakeMemory unavailableMem;Selector unavailableSel;unavailableMem.directEnabled=true;unavailableMem.allowStyleSwitch=true;unavailableMem.availableStyles=2;
    unavailableMem.state={true,5,6,1,728,3,0,48,2};
    Check(unavailableSel.Submit(mixedReq,true,unavailableMem.state,19000),"不可用风格测试请求未接受");
    unavailableSel.Tick(unavailableMem,19001);unavailableSel.Tick(unavailableMem,19050);unavailableSel.Tick(unavailableMem,19140);unavailableSel.Tick(unavailableMem,19230);unavailableSel.Tick(unavailableMem,19320);
    Check(unavailableMem.styleToggles==3 && unavailableMem.styleClears>=1 && !unavailableSel.succeeded,"目标风格不存在时未在三次尝试后安全中止");
}
// 构造测试用 FT 新布局 .dsc 二进制流；参数 words 为 32 位指令字序列。
static std::vector<char> BuildDscBytes(const std::vector<std::int32_t>& words) {
    std::vector<char> out;
    out.resize((words.size() + 2) * 4);
    const std::uint32_t sig = 0x15122517u;
    std::memcpy(out.data(), &sig, 4);
    for (size_t i = 0; i < words.size(); ++i) {
        std::memcpy(out.data() + (i + 1) * 4, &words[i], 4);
    }
    const std::int32_t endOp = 0;
    std::memcpy(out.data() + (words.size() + 1) * 4, &endOp, 4);
    return out;
}
// 写入二进制测试文件；参数 path/bytes 为目标路径与字节内容。
static void WriteBytes(const diva::fs::path& path, const std::vector<char>& bytes) {
    diva::fs::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
}
// 验证 .dsc BPM 自动提取算法、磁盘增量缓存与当前选中难度优先展示/排序。
static void TestDscBpmAndCache(const diva::fs::path& projectRoot) {
    using namespace diva;
    auto pushTarget = [](std::vector<std::int32_t>& w, std::int32_t time10us, std::int32_t type = 0) {
        w.push_back(1); w.push_back(time10us); // TIME
        w.push_back(6); w.push_back(type); w.push_back(100000); w.push_back(100000);
        w.push_back(0); w.push_back(300000); w.push_back(500); w.push_back(2); // TARGET
    };

    // 1. BAR_TIME_SET 提取（128 BPM，4/4 拍）。
    {
        std::vector<std::int32_t> w;
        w.push_back(28); w.push_back(128); w.push_back(3); // BAR_TIME_SET(128, 4-1)
        for (int k = 0; k < 10; ++k) pushTarget(w, k * 50000);
        const auto bytes = BuildDscBytes(w);
        const auto bpm = ExtractDscBpmFromMemory(bytes.data(), bytes.size());
        Check(bpm.available && bpm.text == "128", "BAR_TIME_SET 提取 BPM 失败");
    }

    // 2. TARGET_FLYING_TIME 首音符孤立噪声过滤（1 颗 1668ms + 200 颗 1751ms => 137）。
    {
        std::vector<std::int32_t> w;
        w.push_back(58); w.push_back(1668);
        pushTarget(w, 10000);
        w.push_back(58); w.push_back(1751);
        for (int k = 1; k <= 200; ++k) pushTarget(w, 10000 + k * 25000);
        const auto bytes = BuildDscBytes(w);
        const auto bpm = ExtractDscBpmFromMemory(bytes.data(), bytes.size());
        Check(bpm.available && bpm.text == "137", "TARGET_FLYING_TIME 未过滤单颗首音符噪声");
    }

    // 2b. 主机 F 格式（0x12020220，11 参 TARGET 内嵌单音符飞行时间）与 F2nd PVSC 容器。
    {
        std::vector<std::uint32_t> fWords = {0x12020220u, 28u, 100u, 3u};
        for (int n = 0; n < 4; ++n) {
            fWords.push_back(1u); fWords.push_back(static_cast<std::uint32_t>(n * 10000));
            fWords.push_back(6u);
            fWords.insert(fWords.end(), {0u, 0xFFFFFFFFu, 0xFFFFFFFFu, 100000u, 100000u, 0u, 2u, 300000u, 500u, 1500u, 3u});
        }
        fWords.push_back(0u);
        const auto fb = ExtractDscBpmFromMemory(fWords.data(), fWords.size() * 4);
        Check(fb.available && fb.text == "160", "F 格式单音符飞行时间 BPM 提取异常");

        std::vector<std::uint32_t> pvsc = {
            0x43535650u, 0u, 0x20u, 0x10000000u, 0u, 0u, 0u, 0u,
            0x13120420u, 0u
        };
        for (int n = 0; n < 4; ++n) {
            pvsc.push_back(1u); pvsc.push_back(static_cast<std::uint32_t>(n * 10000));
            pvsc.push_back(6u);
            pvsc.insert(pvsc.end(), {0u, 0xFFFFFFFFu, 0xFFFFFFFFu, 100000u, 100000u, 0u, 2u, 300000u, 500u, 1200u, 3u, 0xFFFFFFFFu});
        }
        pvsc.push_back(0u);
        const auto f2b = ExtractDscBpmFromMemory(pvsc.data(), pvsc.size() * 4);
        Check(f2b.available && f2b.text == "200", "F2nd PVSC 容器 DSC BPM 提取异常");
    }

    // 3. TARGET_FLYING_TIME 变速区间 + 失败分支（branch=1）忽略。
    {
        std::vector<std::int32_t> w;
        w.push_back(58); w.push_back(2000); // 120 BPM
        for (int k = 0; k < 20; ++k) pushTarget(w, k * 25000);
        w.push_back(58); w.push_back(1200); // 200 BPM
        for (int k = 20; k < 40; ++k) pushTarget(w, k * 25000);
        w.push_back(65); w.push_back(1); // PV_BRANCH_MODE = fail
        w.push_back(58); w.push_back(3000); // 80 BPM（失败分支，应忽略）
        for (int k = 40; k < 80; ++k) pushTarget(w, k * 25000);
        const auto bytes = BuildDscBytes(w);
        const auto bpm = ExtractDscBpmFromMemory(bytes.data(), bytes.size());
        Check(bpm.available && bpm.text == "120~200", "变速区间或失败分支过滤失败");
    }

    // 4. 极端无流速指令兜底：纯 Note 命中间隔众数（200ms 八分音 => 150 BPM）。
    {
        std::vector<std::int32_t> w;
        for (int k = 0; k < 30; ++k) pushTarget(w, k * 20000); // 200ms 间隔
        const auto bytes = BuildDscBytes(w);
        const auto bpm = ExtractDscBpmFromMemory(bytes.data(), bytes.size());
        Check(bpm.available && bpm.text == "150", "无流速指令时的 Note 间隔兜底估算失败");
    }

    // 5. 端到端增量缓存、修改重扫、用户覆盖优先级与当前选中难度优先展示/排序。
    const fs::path root = projectRoot / L"build/tmp/dsc-bpm-test";
    std::error_code ec;
    fs::remove_all(root, ec);
    const fs::path h = root / L"home";
    const fs::path g = root / L"game";
    Write(h / L"data/base_pv_db.txt", "");
    Write(h / L"data/song_metadata.toml", "");
    Write(g / L"config.toml", "enabled=true\nmods='mods'\npriority=['PackA']\n");
    Write(g / L"mods/PackA/config.toml", "enabled=true\nname='自定义曲包'\ninclude=['.']\n");
    Write(g / L"mods/PackA/rom/mod_pv_db.txt",
        "pv_5001.song_name=曲目甲\n"
        "pv_5001.difficulty.normal.length=1\n"
        "pv_5001.difficulty.normal.0.level=PV_LV_05_0\n"
        "pv_5001.difficulty.normal.0.script_file_name=rom/script/pv_5001_normal.dsc\n"
        "pv_5001.difficulty.extreme.length=1\n"
        "pv_5001.difficulty.extreme.0.level=PV_LV_09_0\n"
        "pv_5001.difficulty.extreme.0.script_file_name=rom/script/pv_5001_extreme.dsc\n"
        "pv_5002.song_name=曲目乙\n"
        "pv_5002.difficulty.normal.length=1\n"
        "pv_5002.difficulty.normal.0.level=PV_LV_05_0\n"
        "pv_5002.difficulty.normal.0.script_file_name=rom/script/pv_5002_normal.dsc\n"
        "pv_5002.difficulty.extreme.length=1\n"
        "pv_5002.difficulty.extreme.0.level=PV_LV_09_0\n"
        "pv_5002.difficulty.extreme.0.script_file_name=rom/script/pv_5002_extreme.dsc\n");

    auto makeConstTft = [&](int ms, int count) {
        std::vector<std::int32_t> w;
        w.push_back(58); w.push_back(ms);
        for (int k = 0; k < count; ++k) pushTarget(w, k * 25000);
        return BuildDscBytes(w);
    };
    const fs::path s5001Normal = g / L"mods/PackA/rom/script/pv_5001_normal.dsc";
    const fs::path s5001Extreme = g / L"mods/PackA/rom/script/pv_5001_extreme.dsc";
    const fs::path s5002Normal = g / L"mods/PackA/rom/script/pv_5002_normal.dsc";
    const fs::path s5002Extreme = g / L"mods/PackA/rom/script/pv_5002_extreme.dsc";
    // 曲目甲：Normal=120, Extreme=180；曲目乙：Normal=160, Extreme=140（用于测试切换当前难度时 BPM 排序翻转）。
    WriteBytes(s5001Normal, makeConstTft(2000, 12));  // 120
    WriteBytes(s5001Extreme, makeConstTft(1333, 12)); // 180
    WriteBytes(s5002Normal, makeConstTft(1500, 12));  // 160
    WriteBytes(s5002Extreme, makeConstTft(1714, 12)); // 140

    auto joinDiag = [](const Catalog& c) {
        std::string all;
        for (const auto& d : c.diagnostics) all += d + "\n";
        return all;
    };

    const auto first = LoadCatalog(h, g);
    Check(fs::exists(h / L"dsc_bpm_cache.tsv"), "首次扫描未生成磁盘缓存文件 dsc_bpm_cache.tsv");
    Check(joinDiag(first).find("命中缓存 0 份，新扫描 4 份") != std::string::npos, "首次加载未按预期执行冷扫描");
    Check(first.songs.size() == 2, "测试曲库数量不符");
    Check(ResolveSongBpm(first.songs[0], 0, -1, 1).text == "120", "未优先展示当前选中难度 Normal BPM");
    Check(ResolveSongBpm(first.songs[0], 0, -1, 3).text == "180", "未优先展示当前选中难度 Extreme BPM");
    Check(ResolveSongBpm(first.songs[0], 0, -1, 4).text == "180", "缺失当前选中难度 ExEx 时未回退到 Extreme BPM");
    Check(SongBpmVaries(first.songs[0], 0), "分难度 .dsc BPM 差异未被 SongBpmVaries 识别");

    // 按当前选中难度进行 BPM 升序排序：选中 Normal 时 甲(120) < 乙(160)；选中 Extreme 时 乙(140) < 甲(180)。
    Query bq; bq.sortColumn = SongSortColumn::Bpm; bq.sortDirection = SortDirection::Ascending; bq.difficulty = -1;
    bq.preferredDifficulty = 1;
    auto byNormal = Search(first, bq, {});
    Check(byNormal.size() == 2 && first.songs[byNormal[0].index].id == 5001, "选中 Normal 时 BPM 升序结果不正确");
    bq.preferredDifficulty = 3;
    auto byExtreme = Search(first, bq, {});
    Check(byExtreme.size() == 2 && first.songs[byExtreme[0].index].id == 5002, "选中 Extreme 时 BPM 升序未切换为当前难度口径");

    // 二次加载应全部命中缓存。
    const auto second = LoadCatalog(h, g);
    Check(joinDiag(second).find("命中缓存 4 份，新扫描 0 份") != std::string::npos, "二次加载未全部命中 DSC BPM 缓存");

    // 更新其中一份 .dsc（曲目甲 Extreme 改为 200 BPM 且尺寸变更）：应增量重扫 1 份，其余 3 份命中缓存。
    WriteBytes(s5001Extreme, makeConstTft(1200, 18)); // 200 BPM，且文件长度变更
    const auto updated = LoadCatalog(h, g);
    Check(joinDiag(updated).find("命中缓存 3 份，新扫描 1 份") != std::string::npos, "谱面更新后未触发增量重扫");
    Check(ResolveSongBpm(updated.songs[0], 0, -1, 3).text == "200", "增量重扫后未更新 Extreme BPM");

    // 用户根目录 song_metadata.toml 覆盖应高于 .dsc 自动提取，同时保留未覆盖难度的 .dsc 值。
    Write(h / L"song_metadata.toml", "[song.5001]\nbpm_extreme = \"222\"\n");
    const auto overridden = LoadCatalog(h, g);
    Check(ResolveSongBpm(overridden.songs[0], 0, -1, 3).text == "222", "用户 song_metadata.toml 未覆盖 .dsc 自动提取 BPM");
    Check(ResolveSongBpm(overridden.songs[0], 0, -1, 1).text == "120", "用户部分难度覆盖不应抹掉其余难度的 .dsc BPM");
}
// 运行全部原生测试；参数 argc/argv 提供本项目根目录以约束夹具输出。
int wmain(int argc,wchar_t** argv) {
    SetConsoleOutputCP(CP_UTF8);
    try { if(argc!=2) throw std::runtime_error("缺少项目目录参数"); TestSearch(); TestCatalog(argv[1]); TestDscBpmAndCache(argv[1]); TestSelector(); std::cout<<"全部通过："<<checks<<" 项原生核心断言。\n"; return 0; }
    catch(const std::exception& error) { std::cout<<"验证失败："<<error.what()<<"\n"; return 1; }
}
