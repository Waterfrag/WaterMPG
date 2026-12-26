// Canonical order is independent of MPG squads, provider ordering and league IDs.
struct Universe
	{
	int week=0, season=0;
	std::string championship;
	std::map<std::string,WMPGLineupForecast> players;
	std::map<int,std::vector<const WMPGLineupForecast*>> fixtures;
	const WMPGLineupForecast& Find(const std::string& id) const { return players.at(id); }
	void Build(const WMPGMercatoDataSet& data,int gameweek,const Forecaster& forecaster,bool future)
		{
		week=gameweek;
		season=data.league.season;
		championship=data.league.championshipId;
		for(const auto& p:data.players)
			{
			if(!future || p.availability==WMPGPlayerAvailability::Available)
				players.emplace(p.id,forecaster.Forecast(p));
			else
				{
				auto available=p;
				available.availability=WMPGPlayerAvailability::Available;
				players.emplace(p.id,forecaster.Forecast(available));
				}
			}
		for(const auto& [id,f]:players) fixtures[f.fixture].push_back(&f);
		}
	};

struct MatchSource
	{
	std::vector<FixtureForecast> games;
	std::vector<WMPGLineupForecast> players;
	Settings model;
	WMPGBank::Hash key, stream;
	MatchSource(const Universe& all,int fixture,const std::vector<FixtureForecast>& fixtures,const Settings& settings)
		: model(settings)
		{
		using namespace WMPGBank;
		model.universe=&all;
		stream.Add(all.championship);
		stream.Add(all.season);
		stream.Add(all.week);
		stream.Add(settings.seed);
		if(fixture>=0)
			{
			const auto& game=fixtures.at(fixture);
			games.push_back(game);
			stream.Add(game.homeClubId);
			stream.Add(game.awayClubId);
			}
		key=stream;
		key.Add(Version);
#if defined(_MSC_VER)
		key.Add(_MSC_FULL_VER);
#elif defined(__GNUC__)
		key.Add(std::string(__VERSION__));
#endif
#if defined(__GLIBCXX__)
		key.Add(__GLIBCXX__);
#elif defined(_MSVC_STL_UPDATE)
		key.Add(_MSVC_STL_UPDATE);
#endif
		key.Add(settings.ratingPerGoal);
		key.Add(settings.uncertainty);
		if(settings.uncertainty)
			{
			key.Add(settings.latentSeed);
			key.Add(settings.previousSeasonMatches);
			key.Add(settings.goalShrinkMatches);
			key.Add(settings.ratingShrinkMatches);
			for(double prior:settings.goalPrior) key.Add(prior);
			}
		if(fixture>=0) { key.Add(games.front().homeGoals); key.Add(games.front().awayGoals); }
		const int env=settings.environment;
		const double delta=env%2 ? settings.stress : -settings.stress;
		// Stress the entire club. The keeper adjustment stays local to the MPG view.
		for(const auto* src:all.fixtures.at(fixture))
			{
			auto& f=players.emplace_back(*src);
			f.fixture=fixture>=0 ? 0 : -1;
			if((env==3 || env==4) && f.playProbability>0 && f.playProbability<1)
				f.playProbability=std::clamp(f.playProbability+0.2*delta,0.0,1.0);
			if(env==5 || env==6) f.residualDeviation*=1+0.3*delta;
			if(env==7 || env==8) f.goalRate*=1+0.3*delta;
			key.Add(f.id); key.Add(f.clubId); key.Add(f.home); key.Add(f.position);
			key.Add(f.playProbability); key.Add(f.goalRate); key.Add(f.baseRating);
			key.Add(f.residualDeviation); key.Add(f.concededSensitivity); key.Add(f.scoredSensitivity);
			key.Add(f.clubGoalsFor); key.Add(f.clubGoalsAgainst);
			if(settings.uncertainty)
				{
				key.Add(f.breakdown.seasonClubMatches);
				key.Add(f.breakdown.goalsObserved);
				key.Add(f.breakdown.ratingSample);
				}
			}
		}

	WMPGBank::Handle Get(int block,WMPGBank::Action action,const std::atomic<bool>* cancel) const
		{
		using namespace WMPGBank;
		auto id=key;
		id.Add(block);
		const auto& all=*model.universe;
		const auto g=games.empty()?FixtureForecast{"","",0,0}:games.front();
		const BlockInfo info{key.h,block,all.season,all.week,model.seed,model.environment,
			all.championship,g.homeClubId,g.awayClubId,g.homeGoals,g.awayGoals,players};
		return Fetch(id.h,info,action,[&](Page& page)
			{
			auto local=model;
			auto seed=stream;
			seed.Add(block);
			// Avalanche before reducing the fixture stream to the engine seed.
			auto z=seed.h;
			z=(z^(z>>30))*0xbf58476d1ce4e5b9ULL;
			z=(z^(z>>27))*0x94d049bb133111ebULL;
			local.seed=static_cast<int>((z^(z>>31))&0x7fffffffu);
			local.latentSeed^=0x9e3779b9u*static_cast<unsigned>(block);
			return GenerateScenarios(Block,players,games,local,cancel,&page).size()==Block;
			});
		}
	};

// Affiches et blocs tires puis projetes en parallele (threads) : chaque tache remplit ses propres cases,
// le resultat ne depend pas du nombre de threads.
std::vector<Scenario> ProjectScenarios(int count,const std::vector<WMPGLineupForecast>& forecasts,
	const std::vector<FixtureForecast>& fixtures,const Settings& model,const std::atomic<bool>* cancel,int threads=1)
	{
	using namespace WMPGBank;
	if(!model.universe)
		{
		auto local=model;
		local.seed+=model.firstScenario;
		return GenerateScenarios(count,forecasts,fixtures,local,cancel);
		}
	if(cancel && cancel->load()) return {};
	const auto& all=*model.universe;
	std::map<int,std::vector<std::size_t>> selected;
	for(std::size_t i=0;i<forecasts.size();++i) selected[forecasts[i].fixture].push_back(i);
	std::vector<Scenario> result(count);
	for(auto& scenario:result)
		{
		scenario.ratings.resize(forecasts.size());
		scenario.goals.resize(forecasts.size());
		}
	struct Column { std::size_t to,from; double margin; };
	struct Fixture { MatchSource source; std::vector<Column> columns; };
	std::vector<std::unique_ptr<Fixture>> games;
	std::vector<std::pair<const Fixture*,int>> tasks;
	// Scenarios [begin, begin + count) du lot, bloc par bloc.
	const int begin=model.firstScenario;
	for(const auto& [index,indices]:selected)
		{
		auto& game=*games.emplace_back(new Fixture{MatchSource(all,index,fixtures,model),{}});
		const auto& source=game.source;
		for(auto i:indices)
			{
			const auto& f=forecasts[i];
			const auto it=std::lower_bound(source.players.begin(),source.players.end(),f.id,
				[](const auto& a,const auto& id){return a.id<id;});
			if(it==source.players.end() || it->id!=f.id) throw std::logic_error("Joueur absent de la banque");
			game.columns.push_back({i,2+static_cast<std::size_t>(it-source.players.begin()),f.baseRating-it->baseRating});
			}
		for(int block=begin/Block;block*Block<begin+count;++block) tasks.emplace_back(&game,block);
		}
	std::atomic<std::uint64_t> elapsed{0};
	std::atomic<std::size_t> next{0};
	std::atomic<bool> stopped{false};
	auto work=[&]()
		{
		for(std::size_t t;!stopped && (t=next++)<tasks.size();)
			{
			const auto& [game,block]=tasks[t];
			const auto& source=game->source;
			const auto page=cancel && cancel->load() ? Handle{} : source.Get(block,Action::Compute,cancel);
			if(!page) { stopped=true; return; }
			const auto start=Clock::now();
			for(int s=std::max(begin,block*Block);s<std::min(begin+count,(block+1)*Block);++s)
				{
				const auto* data=page->data()+(s-block*Block)*(source.players.size()+2);
				auto& out=result[s-begin];
				for(const auto& col:game->columns)
					{
					const auto& cell=data[col.from];
					out.ratings[col.to]=cell.raw < -1e10f ? -1.f :
						static_cast<float>(std::clamp(RoundHalf(cell.raw+col.margin),1.0,10.0));
					out.goals[col.to]=cell.goals;
					}
				}
			elapsed+=Micros(start);
			}
		};
	std::vector<std::future<void>> pool;
	for(std::size_t t=1;t<std::min(tasks.size(),static_cast<std::size_t>(std::max(1,threads)));++t)
		pool.push_back(std::async(std::launch::async,work));
	work();
	for(auto& worker:pool) worker.get();
	if(stopped) return {};
	std::lock_guard guard(store.mutex);
	store.stats.projectionUs+=elapsed;
	return result;
	}
