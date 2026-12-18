// Exerce la meme voie que le moteur de production, y compris les lectures disque.
{
using namespace WMPGBank;
const auto path=std::filesystem::temp_directory_path()/("wmpg-bank-"+std::to_string(Clock::now().time_since_epoch().count()));
SetDirectory(path);
const auto cmd=Parse({L"app",L"--generate-scenarios",L"--league",L"PL",L"--from",L"2",L"--simulations",L"900"});
assert(cmd.league==2 && cmd.request.count==900);
bool refused=false;
try { Parse({L"app",L"--generate-scenarios",L"--league",L"4",L"--simulations",L"-1"}); }
catch(const std::invalid_argument&) { refused=true; }
assert(refused);
Request req{2,2,900,2};
req.action=Action::Validate;
assert(!Prepare(data,params,req).ok && Stats().generated==0);
req.action=Action::Generate;
assert(Prepare(data,params,req).ok && Stats().generated==2 && DiskBytes()>0);
Settings model=ReadSettings(params);
model.seed+=7919*2;
Forecaster forecaster(data,day,model);
Universe universe;
universe.Build(data,2,forecaster,false);
model.universe=&universe;
const auto& games=forecaster.GetFixtures();
auto a=universe.Find("0_0"),b=universe.Find("0_2");
auto first=ProjectScenarios(900,{a,b},games,model,nullptr);
assert(Stats().generated==2 && Stats().hits==2);
ReleaseMemory();
auto more=ProjectScenarios(1100,{b,a},games,model,nullptr);
assert(Stats().reads==2 && Stats().generated==4);
auto gk=a;
gk.baseRating+=0.5;
auto margin=ProjectScenarios(900,{gk},games,model,nullptr);
assert(Stats().generated==4);
for(int i=0;i<900;++i)
	{
	assert(first[i].ratings[0]==more[i].ratings[1] && first[i].goals[1]==more[i].goals[0]);
	assert(first[i].ratings[1]==more[i].ratings[0]);
	if(first[i].ratings[0]<0) assert(margin[i].ratings[0]<0);
	else assert(margin[i].ratings[0]>=first[i].ratings[0]);
	}
auto changed=data;
changed.players[0].forcedPlayProbability=0;
assert(Prepare(changed,params,req).ok && Stats().generated==5);
changed=data;
changed.mercato.remainingBudget=100;
std::reverse(changed.players.begin(),changed.players.end());
for(auto& p:changed.players) p.quotation+=4;
assert(Prepare(changed,params,req).ok && Stats().generated==5);
MatchSource fixture(universe,0,games,model);
assert(std::filesystem::exists(path/"WaterMPG.db"));
{
SqlStatement check(database.db,"SELECT COUNT(*),SUM(samples) FROM V_SIMULATION_PLAYER");
assert(check.next() && sqlite3_column_int(check.stmt,0)>0 && sqlite3_column_int(check.stmt,1)>0);
SqlStatement corrupt(database.db,"UPDATE T_SIMULATION_BLOCK SET payload=X'00' WHERE simulation_id=? AND block_index=0");
corrupt.num(1,fixture.key.h);
corrupt.execute();
assert(sqlite3_changes(database.db)==1);
}
req.action=Action::Validate;
assert(!Prepare(data,params,req).ok && Stats().corrupt==1);
ReleaseMemory();
req.action=Action::Generate;
assert(Prepare(data,params,req).ok && Stats().generated==6);
req.action=Action::Validate;
assert(Prepare(data,params,req).ok);
auto after=ProjectScenarios(900,{a,b},games,model,nullptr);
for(int i=0;i<900;++i) assert(after[i].ratings==first[i].ratings && after[i].goals==first[i].goals);
std::atomic<bool> stop(true);
req.action=Action::Generate;
assert(Parse({L"app",L"--generate-scenarios",L"--league",L"PL",L"--market-lots"}).request.marketLots);
req.marketLots=true;
assert(Prepare(data,params,req).ok);
SetDirectory(path);
assert(Stats().bytes==0);
req.action=Action::Validate;
assert(Prepare(data,params,req).ok && Stats().reads==4 && Stats().generated==0);
req.marketLots=false;
req.action=Action::Generate;
req.allLots=true;
assert(!Prepare(data,params,req,&stop).ok);
assert(Prepare(data,params,req).ok);
req.action=Action::Validate;
assert(Prepare(data,params,req).ok);
// Le prechargement alimente aussi la recherche, la validation et la robustesse.
const auto ready=Stats().generated;
WMPGLineupInput fromBank{data,day};
fromBank.simulations=200;
assert(engine.Optimize(fromBank).valid);
fromBank.quick=true;
fromBank.validationLot=true;
assert(engine.Optimize(fromBank).valid);
assert(Stats().generated==ready);
params.Set("seed",2);
assert(!Prepare(data,params,req).ok);
params.Set("seed",1);
req.action=Action::Generate;
req.allLots=false;
auto past=data;
past.fixtures[2].homeScore=3;
past.fixtures[2].awayScore=1;
past.players[0].forcedPlayProbability=1;
past.clubs["0"].eloHistory.push_back({"2025-01-01",1800});
auto truncated=WMPGTruncateSeason(past,2);
assert(truncated.clubs["0"].eloHistory.empty());
assert(!truncated.players[0].forcedPlayProbability && !truncated.players[0].currentSeason.HasData());
assert(!truncated.fixtures[2].IsPlayed());
assert(Prepare(past,params,req).ok);
past.players[0].currentSeason.goals=100;
past.fixtures[2].homeScore=7;
req.action=Action::Validate;
assert(Prepare(past,params,req).ok);
{
SqlStatement integrity(database.db,"PRAGMA integrity_check");
assert(integrity.next() && std::string(reinterpret_cast<const char*>(sqlite3_column_text(integrity.stmt,0)))=="ok");
SqlStatement fks(database.db,"PRAGMA foreign_key_check");
assert(!fks.next());
}
SetDirectory(path/"parallel");
std::vector<std::future<Handle>> readers;
for(int t=0;t<12;++t) readers.push_back(std::async(std::launch::async,[&]{return fixture.Get(0,Action::Generate,nullptr);}));
auto ref=readers.front().get();
assert(ref);
for(int t=1;t<12;++t) assert(readers[t].get()==ref);
assert(Stats().generated==1 && Stats().hits==11 && !Stats().errors);
SetDirectory(path/"not-a-directory");
std::ofstream(path/"not-a-directory")<<"x";
assert(fixture.Get(0,Action::Generate,nullptr));
assert(Stats().errors && !LastError().empty());
auto failures=Stats().errors;
assert(fixture.Get(0,Action::Generate,nullptr));
assert(Stats().errors>failures && Stats().generated==1);
SetDirectory({});
std::filesystem::remove_all(path);
std::cout<<"Bank OK"<<std::endl;
}
