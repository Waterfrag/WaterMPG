// Included once by the simulation translation unit. Pages are immutable once published.
namespace WMPGBank
{
namespace fs=std::filesystem;
using Clock=std::chrono::steady_clock;
static std::uint64_t Micros(Clock::time_point t)
	{
	return std::chrono::duration_cast<std::chrono::microseconds>(Clock::now()-t).count();
	}
constexpr int Block=1024;
constexpr std::uint64_t Version=0x574d504700080001ULL;
constexpr std::size_t MaxBytes=MemoryMiB*1024u*1024u;
struct Hash
	{
	std::uint64_t h=14695981039346656037ULL;
	void Bytes(const void* ptr,std::size_t n)
		{
		auto p=static_cast<const unsigned char*>(ptr);
		while(n--) h=(h^*p++)*1099511628211ULL;
		}
	template<class T> void Add(const T& value)
		{
		static_assert(std::is_arithmetic_v<T> || std::is_enum_v<T>);
		Bytes(&value,sizeof value);
		}
	void Add(const std::string& value) { Add(value.size()); Bytes(value.data(),value.size()); }
	};
struct Cell { float raw; int goals; };
static_assert(sizeof(Cell)==8);
using Page=std::vector<Cell>;
using Handle=std::shared_ptr<const Page>;
struct Entry { Handle page; std::uint64_t tick; bool persisted; };
struct Store
	{
	std::mutex mutex;
	fs::path directory;
	std::map<std::uint64_t,Entry> pages;
	Statistics stats;
	std::uint64_t tick=0;
	std::array<std::mutex,64> locks;
	};
static Store store;
struct BlockInfo
	{
	std::uint64_t simulation;
	int index,season,week,seed,environment;
	std::string championship,home,away;
	double homeGoals,awayGoals;
	const std::vector<WMPGLineupForecast>& players;
	};

struct SqlStatement
	{
	sqlite3* db;
	sqlite3_stmt* stmt=nullptr;
	SqlStatement(sqlite3* connection,const char* sql):db(connection)
		{
		check(sqlite3_prepare_v2(db,sql,-1,&stmt,nullptr));
		}
	SqlStatement(const SqlStatement&)=delete;
	~SqlStatement(){sqlite3_finalize(stmt);}
	void check(int code) const
		{
		if(code!=SQLITE_OK) throw std::runtime_error(sqlite3_errmsg(db));
		}
	void num(int n,sqlite3_int64 v){check(sqlite3_bind_int64(stmt,n,v));}
	void real(int n,double v){check(sqlite3_bind_double(stmt,n,v));}
	void text(int n,const std::string& v){check(sqlite3_bind_text(stmt,n,v.data(),static_cast<int>(v.size()),SQLITE_TRANSIENT));}
	void blob(int n,const void* bytes,int size){check(sqlite3_bind_blob(stmt,n,bytes,size,SQLITE_TRANSIENT));}
	bool next()
		{
		int rc=sqlite3_step(stmt);
		if(rc==SQLITE_ROW) return true;
		if(rc!=SQLITE_DONE) check(rc);
		return false;
		}
	void execute(){while(next()){} check(sqlite3_reset(stmt));}
	};

static constexpr const char* Schema=R"sql(
BEGIN IMMEDIATE;
CREATE TABLE IF NOT EXISTS T_SIMULATION(
 id INTEGER PRIMARY KEY, format INTEGER NOT NULL, championship TEXT NOT NULL, season INTEGER NOT NULL,
 gameweek INTEGER NOT NULL, home_club TEXT NOT NULL, away_club TEXT NOT NULL,
 seed INTEGER NOT NULL, environment INTEGER NOT NULL, lambda_home REAL NOT NULL, lambda_away REAL NOT NULL,
 player_count INTEGER NOT NULL, created_utc TEXT NOT NULL DEFAULT CURRENT_TIMESTAMP
);
CREATE INDEX IF NOT EXISTS I_SIMULATION_WEEK ON T_SIMULATION(championship,season,gameweek);
CREATE TABLE IF NOT EXISTS T_SIMULATION_BLOCK(
 simulation_id INTEGER NOT NULL REFERENCES T_SIMULATION(id) ON DELETE CASCADE,
 block_index INTEGER NOT NULL, sample_count INTEGER NOT NULL, codec TEXT NOT NULL,
 raw_bytes INTEGER NOT NULL, checksum INTEGER NOT NULL, payload BLOB NOT NULL,
 PRIMARY KEY(simulation_id,block_index)
) WITHOUT ROWID;
CREATE TABLE IF NOT EXISTS T_SIMULATION_STATS(
 simulation_id INTEGER NOT NULL, block_index INTEGER NOT NULL, slot INTEGER NOT NULL,
 player_id TEXT NOT NULL, club_id TEXT NOT NULL, played INTEGER NOT NULL, goals INTEGER NOT NULL,
 scored INTEGER NOT NULL, rating_sum REAL NOT NULL,
 PRIMARY KEY(simulation_id,block_index,slot),
 FOREIGN KEY(simulation_id,block_index) REFERENCES T_SIMULATION_BLOCK(simulation_id,block_index) ON DELETE CASCADE
) WITHOUT ROWID;
CREATE VIEW IF NOT EXISTS V_SIMULATION_PLAYER AS
 SELECT s.simulation_id,s.player_id,s.club_id,SUM(b.sample_count) AS samples,
  1.0*SUM(s.played)/SUM(b.sample_count) AS play_probability,
  SUM(s.rating_sum)/NULLIF(SUM(s.played),0) AS mean_rating,
  1.0*SUM(s.goals)/SUM(b.sample_count) AS mean_goals,
  1.0*SUM(s.scored)/SUM(b.sample_count) AS score_probability
 FROM T_SIMULATION_STATS s JOIN T_SIMULATION_BLOCK b USING(simulation_id,block_index)
 GROUP BY s.simulation_id,s.slot,s.player_id,s.club_id;
COMMIT;
)sql";

// Un seul acces SQLite a la fois par processus. Calcul et compression restent paralleles.
struct Database
	{
	std::mutex mutex;
	sqlite3* db=nullptr;
	std::string error;
	~Database(){close();}
	void close(){if(db) sqlite3_close_v2(db);db=nullptr;}
	void sql(const char* query)
		{
		if(sqlite3_exec(db,query,nullptr,nullptr,nullptr)!=SQLITE_OK)
			throw std::runtime_error(sqlite3_errmsg(db));
		}
	void open(const fs::path& path)
		{
		if(db) return;
		fs::create_directories(path.parent_path());
		const auto utf8=path.u8string();
		try
			{
			if(sqlite3_open_v2(reinterpret_cast<const char*>(utf8.c_str()),&db,
				SQLITE_OPEN_READWRITE|SQLITE_OPEN_CREATE|SQLITE_OPEN_FULLMUTEX,nullptr)!=SQLITE_OK)
				throw std::runtime_error(db?sqlite3_errmsg(db):"SQLite indisponible");
			sqlite3_busy_timeout(db,10000);
			sql("PRAGMA journal_mode=WAL; PRAGMA synchronous=NORMAL; PRAGMA foreign_keys=ON; PRAGMA cache_size=-8192;");
			sql(Schema);
			}
		catch(...){close();throw;}
		}
	};
static Database database;
std::string LastError(){std::lock_guard lock(database.mutex);return database.error;}
static fs::path DatabaseFile(const fs::path& root){return root/"WaterMPG.db";}
void SetDirectory(const fs::path& path)
	{
	std::scoped_lock lock(store.mutex,database.mutex);
	database.close();
	database.error.clear();
	store.directory=path;
	store.pages.clear();
	store.stats={};
	}
Statistics Stats() { std::lock_guard guard(store.mutex); return store.stats; }
void ReleaseMemory()
	{
	std::lock_guard guard(store.mutex);
	store.pages.clear();
	store.stats.bytes=0;
	}
static fs::path Directory() { std::lock_guard guard(store.mutex); return store.directory; }
std::uintmax_t DiskBytes()
	{
	const auto root=Directory();
	if(root.empty()) return 0;
	std::uintmax_t total=0;
	for(auto suffix:{"","-wal","-shm"})
		{
		std::error_code ec;
		auto p=DatabaseFile(root);
		p+=suffix;
		auto size=fs::file_size(p,ec);
		if(!ec) total+=size;
		}
	return total;
	}
std::string Clean(bool wholeFile,std::uintmax_t maxBytes)
	{
	const auto root=Directory();
	std::error_code ec;
	const auto path=DatabaseFile(root);
	if(root.empty() || !fs::exists(path,ec)) return {};
	const auto before=DiskBytes();
	// Les pages encore en RAM ne sont plus dans la base : une preparation les reecrira.
	const auto forget=[](){std::lock_guard guard(store.mutex);for(auto& [id,entry]:store.pages) entry.persisted=false;};
	const auto size=[](std::uintmax_t bytes){return std::to_string(bytes/1048576)+" Mio";};
	std::lock_guard lock(database.mutex);
	try
		{
		if(wholeFile && before>maxBytes)
			{
			// Effacer ligne a ligne une base de plusieurs Gio serait tres long : tout est regenerable.
			database.close();
			if(!fs::remove(path,ec)) return "Base trop grosse ("+size(before)+") mais utilisee par un autre programme : nettoyage au prochain lancement.";
			for(auto suffix:{"-wal","-shm"})
				{
				auto side=path;
				side+=suffix;
				fs::remove(side,ec);
				}
			forget();
			return "Base supprimee : "+size(before)+" liberes.";
			}
		database.open(path);
		SqlStatement old(database.db,"DELETE FROM T_SIMULATION WHERE created_utc<datetime('now',?)");
		old.text(1,"-"+std::to_string(MaxAgeDays)+" days");
		old.execute();
		const int removed=sqlite3_changes(database.db);
		if(!removed) return {};
		forget();
		database.sql("VACUUM");
		database.sql("PRAGMA wal_checkpoint(TRUNCATE)");
		const auto after=DiskBytes();
		return std::to_string(removed)+" simulation(s) de plus de "+std::to_string(MaxAgeDays)+" jours effacee(s), "+
			size(before>after ? before-after : 0)+" liberes.";
		}
	catch(const std::exception& e){database.error=e.what();return std::string("Nettoyage impossible : ")+e.what();}
	}
static std::uint64_t Checksum(const Page& page)
	{
	Hash h;
	h.Bytes(page.data(),page.size()*sizeof(Cell));
	return h.h;
	}
enum class Lookup {Missing,Valid,Broken,Error};
static Lookup Read(const fs::path& path,const BlockInfo& info,Page& page)
	{
	std::vector<char> packed;
	std::uint64_t checksum=0;
	const auto bytes=page.size()*sizeof(Cell);
	{
	std::lock_guard lock(database.mutex);
	try
		{
		if(!database.db && !fs::exists(path)) return Lookup::Missing;
		database.open(path);
		SqlStatement q(database.db,
			"SELECT b.raw_bytes,b.checksum,b.codec,b.payload,b.sample_count,s.format,s.player_count "
			"FROM T_SIMULATION_BLOCK b JOIN T_SIMULATION s ON s.id=b.simulation_id "
			"WHERE b.simulation_id=? AND b.block_index=?");
		q.num(1,info.simulation);q.num(2,info.index);
		if(!q.next()) return Lookup::Missing;
		auto* row=q.stmt;
		const int n=sqlite3_column_bytes(row,3);
		if(sqlite3_column_int64(row,0)!=static_cast<sqlite3_int64>(bytes) ||
			sqlite3_column_int(row,4)!=Block || sqlite3_column_int64(row,5)!=Version ||
			sqlite3_column_int(row,6)!=static_cast<int>(info.players.size()) ||
			n<=0 || n>LZ4_compressBound(static_cast<int>(bytes)) ||
			sqlite3_column_type(row,2)!=SQLITE_TEXT ||
			std::string(reinterpret_cast<const char*>(sqlite3_column_text(row,2)))!="lz4")
			return Lookup::Broken;
		checksum=static_cast<std::uint64_t>(sqlite3_column_int64(row,1));
		auto* data=static_cast<const char*>(sqlite3_column_blob(row,3));
		if(!data) return Lookup::Broken;
		packed.assign(data,data+n);
		}
	catch(const std::exception& e){database.error=e.what();return Lookup::Error;}
	}
	const int got=LZ4_decompress_safe(packed.data(),reinterpret_cast<char*>(page.data()),
		static_cast<int>(packed.size()),static_cast<int>(bytes));
	return got==static_cast<int>(bytes) && Checksum(page)==checksum ? Lookup::Valid : Lookup::Broken;
	}

static bool Write(const fs::path& path,const BlockInfo& info,const Page& page)
	{
	const int bytes=static_cast<int>(page.size()*sizeof(Cell));
	std::vector<char> packed(LZ4_compressBound(bytes));
	const int n=LZ4_compress_default(reinterpret_cast<const char*>(page.data()),packed.data(),bytes,static_cast<int>(packed.size()));
	const auto checksum=Checksum(page);
	struct Summary {int played=0,goals=0,scored=0;double sum=0;};
	std::vector<Summary> stats(info.players.size());
	for(int j=0;j<Block;++j)
		for(std::size_t i=0;i<stats.size();++i)
			{
			const auto& cell=page[j*(stats.size()+2)+i+2];
			if(cell.raw < -1e10f) continue;
			auto& s=stats[i];
			++s.played;
			s.goals+=cell.goals;
			s.scored+=cell.goals>0;
			s.sum+=std::clamp(std::round(double(cell.raw)*2)/2,1.0,10.0);
			}
	std::lock_guard lock(database.mutex);
	try
		{
		if(n<=0) throw std::runtime_error("Compression LZ4 impossible");
		database.open(path);
		database.sql("BEGIN IMMEDIATE");
		SqlStatement sim(database.db,"INSERT INTO T_SIMULATION(id,format,championship,season,gameweek,home_club,away_club,seed,environment,lambda_home,lambda_away,player_count) "
			"VALUES(?,?,?,?,?,?,?,?,?,?,?,?) ON CONFLICT(id) DO UPDATE SET format=excluded.format,player_count=excluded.player_count,created_utc=CURRENT_TIMESTAMP");
		sim.num(1,info.simulation);sim.num(2,Version);sim.text(3,info.championship);sim.num(4,info.season);
		sim.num(5,info.week);sim.text(6,info.home);sim.text(7,info.away);sim.num(8,info.seed);
		sim.num(9,info.environment);sim.real(10,info.homeGoals);sim.real(11,info.awayGoals);
		sim.num(12,static_cast<int>(stats.size()));sim.execute();
		// REPLACE efface aussi les anciens agregats par la cle etrangere.
		SqlStatement block(database.db,"INSERT OR REPLACE INTO T_SIMULATION_BLOCK VALUES(?,?,?,'lz4',?,?,?)");
		block.num(1,info.simulation);block.num(2,info.index);block.num(3,Block);
		block.num(4,bytes);block.num(5,checksum);block.blob(6,packed.data(),n);block.execute();
		SqlStatement stat(database.db,"INSERT INTO T_SIMULATION_STATS VALUES(?,?,?,?,?,?,?,?,?)");
		for(std::size_t i=0;i<stats.size();++i)
			{
			const auto& s=stats[i];
			stat.num(1,info.simulation);stat.num(2,info.index);stat.num(3,static_cast<int>(i));
			stat.text(4,info.players[i].id);stat.text(5,info.players[i].clubId);
			stat.num(6,s.played);stat.num(7,s.goals);stat.num(8,s.scored);stat.real(9,s.sum);stat.execute();
			}
		database.sql("COMMIT");
		return true;
		}
	catch(const std::exception& e)
		{
		if(database.db) sqlite3_exec(database.db,"ROLLBACK",nullptr,nullptr,nullptr);
		database.error=e.what();
		return false;
		}
	}
// Serialize duplicate misses, without blocking readers of other fixtures.
template<class Generate>
Handle Fetch(std::uint64_t key,const BlockInfo& info,Action action,const Generate& generate)
	{
	std::lock_guard stripe(store.locks[key%store.locks.size()]);
	const auto root=action==Action::Compute ? fs::path{} : Directory();
	const auto path=DatabaseFile(root);
	if(action!=Action::Validate)
		{
		Handle ready;
		{
		std::lock_guard guard(store.mutex);
		if(auto it=store.pages.find(key);it!=store.pages.end())
			{
			++store.stats.hits;
			it->second.tick=++store.tick;
			if(root.empty() || it->second.persisted) return it->second.page;
			ready=it->second.page;
			}
		}
		// Page tiree par un calcul : la preparation l'enregistre.
		if(ready)
			{
			const auto start=Clock::now();
			const bool written=Write(path,info,*ready);
			std::lock_guard guard(store.mutex);
			store.stats.writeUs+=Micros(start);
			if(!written) ++store.stats.errors;
			else if(auto it=store.pages.find(key);it!=store.pages.end()) it->second.persisted=true;
			return ready;
			}
		}
	const auto cells=Block*(info.players.size()+2);
	auto page=std::make_shared<Page>(cells);
	auto start=Clock::now();
	const auto status=root.empty()?Lookup::Missing:Read(path,info,*page);
	const bool loaded=status==Lookup::Valid;
	const bool broken=status==Lookup::Broken;
	{
	std::lock_guard guard(store.mutex);
	store.stats.readUs+=Micros(start);
	if(loaded) ++store.stats.reads;
	if(broken) ++store.stats.corrupt;
	if(status==Lookup::Error) ++store.stats.errors;
	}
	if(action==Action::Validate)
		{
		if(!loaded)
			{
			std::lock_guard guard(store.mutex);
			if(auto it=store.pages.find(key);it!=store.pages.end())
				{
				store.stats.bytes-=it->second.page->size()*sizeof(Cell);
				store.pages.erase(it);
				}
			}
		return loaded ? page : Handle{};
		}
	bool persisted=true;
	if(!loaded)
		{
		start=Clock::now();
		if(!generate(*page)) return {};
		auto elapsed=Micros(start);
		start=Clock::now();
		persisted=!root.empty() && status!=Lookup::Error && Write(path,info,*page);
		std::lock_guard guard(store.mutex);
		++store.stats.generated;
		store.stats.generationUs+=elapsed;
		store.stats.writeUs+=Micros(start);
		if(!root.empty() && !persisted && status!=Lookup::Error) ++store.stats.errors;
		}
	std::lock_guard guard(store.mutex);
	store.pages[key]={page,++store.tick,persisted};
	store.stats.bytes+=cells*sizeof(Cell);
	while(store.stats.bytes>MaxBytes && !store.pages.empty())
		{
		auto old=std::min_element(store.pages.begin(),store.pages.end(),[](const auto& a,const auto& b){return a.second.tick<b.second.tick;});
		store.stats.bytes-=old->second.page->size()*sizeof(Cell);
		store.pages.erase(old);
		}
	return page;
	}
}
