namespace WMPGBank
{
struct PlayerSummary
	{
	int played=0, goals=0, scorer=0, twice=0, three=0;
	double sum=0,squares=0;
	std::array<int,21> histogram{};
	void Add(const Cell& c)
		{
		if(c.raw < -1e10f) return;
		const double rating=std::clamp(RoundHalf(c.raw),1.0,10.0);
		sum+=rating;
		squares+=rating*rating;
		++histogram[static_cast<int>(rating*2)];
		++played;
		goals+=c.goals;
		scorer+=c.goals>0;
		twice+=c.goals>=2;
		three+=c.goals>=3;
		}
	};

static Report Inspect(const MatchSource& src,const Request& request,const std::atomic<bool>* cancel)
	{
	std::vector<PlayerSummary> rows(src.players.size());
	std::array<double,2> goals{};
	const auto stride=rows.size()+2;
	for(int first=0;first<request.count;first+=Block)
		{
		if(cancel && cancel->load()) return {false,"Annulation\n"};
		auto page=src.Get(first/Block,request.action,cancel);
		if(!page) return {false,"Bloc absent, invalide ou interrompu "+std::to_string(first/Block)+"\n"};
		for(int j=0;j<Block;++j)
			{
			const auto* line=page->data()+stride*j;
			int remaining[]={line[0].goals,line[1].goals};
			if(remaining[0]<0 || remaining[1]<0 || remaining[0]>10000 || remaining[1]>10000)
				return {false,"Score de club incoherent\n"};
			if(first+j<request.count)
				for(int k=0;k<2;++k) goals[k]+=remaining[k];
			for(std::size_t i=0;i<rows.size();++i)
				{
				const auto& c=line[i+2];
				if(!std::isfinite(c.raw) || c.goals<0 || c.goals>10000 ||
					(c.goals && (c.raw < -1e10f || src.players[i].position==WMPGPlayerPosition::Goalkeeper)))
					return {false,"Prestation incoherente\n"};
				if(!src.games.empty()) remaining[!src.players[i].home]-=c.goals;
				if(first+j<request.count) rows[i].Add(c);
				}
			if(remaining[0]<0 || remaining[1]<0) return {false,"Depassement du score reel\n"};
			}
		}
	std::ostringstream out;
	if(!src.games.empty())
		{
		const auto& g=src.games[0];
		out<<g.homeClubId<<" - "<<g.awayClubId<<"  buts moyens "<<goals[0]/request.count<<" / "<<goals[1]/request.count
			<<"  cibles "<<g.homeGoals<<" / "<<g.awayGoals<<"\n";
		}
	else out<<"Sans affiche\n";
	for(std::size_t i=0;i<rows.size();++i)
		{
		const auto& r=rows[i];
		const double mean=r.sum/std::max(1,r.played);
		const double sd=std::sqrt(std::max(0.0,r.squares/std::max(1,r.played)-mean*mean));
		const double n=request.count;
		out<<src.players[i].id<<'\t'<<src.players[i].name<<'\t'<<r.played/n<<'\t'<<mean<<'\t'<<sd<<'\t'
			<<r.goals/n<<'\t'<<r.scorer/n<<'\t'<<r.twice/n<<'\t'<<r.three/n<<'\t';
		for(int k=2;k<=20;++k) out<<r.histogram[k]<<(k==20?'\n':',');
		}
	return {true,out.str()};
	}

Report Prepare(const WMPGMercatoDataSet& data,const WMPGParameterSet& params,const Request& request,const std::atomic<bool>* cancel)
	{
	if(request.first<1 || request.last<request.first || request.last>1000 || request.last-request.first>100 ||
		request.count<1 || request.count>1000000 || data.players.empty())
		return {false,"Periode, donnees ou taille de banque invalides.\n"};
	if(Directory().empty()) return {false,"Repertoire de scenarios non configure.\n"};
	if(request.action==Action::Benchmark)
		{
		auto run=request;
		run.action=Action::Generate;
		auto cold=Prepare(data,params,run,cancel);
		if(!cold.ok) return cold;
		auto warm=Prepare(data,params,run,cancel);
		return {warm.ok,"Premier passage, cache existant conserve\n"+cold.text+"Second passage\n"+warm.text};
		}
	const auto begin=Clock::now();
	const auto before=Stats();
	std::ostringstream out;
	out<<"Scenarios par lot et journee : "<<request.count<<"\n"
		<<"ID\tNom\tP(note)\tMoyenne\tEcart type\tButs/match\tP(>=1)\tP(>=2)\tP(>=3)\tHistogramme 1..10 par demi-point\n";
	bool ok=true;
	for(int week=request.first;week<=request.last;++week)
		{
		if(cancel && cancel->load()) return {false,"Annulation\n"};
		WMPGMatchDay day;
		day.realGameweek=week;
		auto model=ReadSettings(params);
		model.seed+=7919*(week%10000);
		// Do not generate a historical prediction using the end-of-season totals.
		std::optional<WMPGMercatoDataSet> past;
		if(std::any_of(data.fixtures.begin(),data.fixtures.end(),[&](const auto& game)
			{ return game.gameweek>=week && game.IsPlayed(); }))
			{
			past=WMPGTruncateSeason(data,week);
			const auto detailed=std::count_if(past->players.begin(),past->players.end(),
				[](const auto& player){return player.currentSeason.matchesComplete;});
			out<<"J"<<week<<" historique reconstitue avant la journee. Details complets : "
				<<detailed<<"/"<<past->players.size()<<". Statuts du jour ignores.\n";
			}
		const auto& sourceData=past ? *past : data;
		const Forecaster forecaster(sourceData,day,model);
		if(!forecaster.HasFixtures())
			{
			ok=false;
			out<<"J"<<week<<" : calendrier absent\n";
			continue;
			}
		Universe all;
		all.Build(sourceData,week,forecaster,false);
		auto process=[&](const char* label,const Universe& universe,const Settings& settings)
			{
			out<<"J"<<week<<" / "<<label<<"\n";
			std::vector<int> indices;
			for(const auto& [id,players]:universe.fixtures) indices.push_back(id);
			std::vector<Report> results(indices.size());
			std::atomic<std::size_t> next{0};
			auto games=forecaster.GetFixtures();
			if(settings.environment==7 || settings.environment==8)
				{
				const double factor=1+0.3*(settings.environment==7 ? settings.stress : -settings.stress);
				for(auto& g:games) { g.homeGoals*=factor; g.awayGoals*=factor; }
				}
			auto worker=[&]()
				{
				for(;;)
					{
					const auto i=next.fetch_add(1);
					if(i>=indices.size() || (cancel && cancel->load())) return;
					MatchSource source(universe,indices[i],games,settings);
					results[i]=Inspect(source,request,cancel);
					}
				};
			const int workers=std::min(static_cast<int>(indices.size()),std::clamp(request.workers,1,16));
			std::vector<std::future<void>> tasks;
			for(int i=1;i<workers;++i) tasks.push_back(std::async(std::launch::async,worker));
			worker();
			for(auto& task:tasks) task.get();
			for(const auto& r:results) { ok=ok && r.ok; out<<r.text; }
			};
		process("recherche",all,model);
		if(request.allLots || request.marketLots)
			{
			auto validation=model;
			validation.seed+=2000003;
			validation.latentSeed^=0x3111db5u;
			process("validation",all,validation);
			if(!request.allLots) continue;
			if(validation.Robustness())
				for(int env=3;env<=8;++env)
					{
					auto stressed=validation;
					stressed.environment=env;
					const std::string label="robustesse "+std::to_string(env);
					process(label.c_str(),all,stressed);
					}
			auto extra=validation;
			extra.seed+=500003;
			extra.latentSeed^=0x84763au;
			process("finalistes",all,extra);
			auto audit=validation;
			audit.seed+=1000003;
			audit.latentSeed^=0x53014227u;
			process("audit",all,audit);
			auto title=model;
			title.seed+=100003;
			title.latentSeed^=0x7842u;
			Universe future;
			future.Build(sourceData,week,forecaster,week>request.first);
			process("titre",future,title);
			}
		}
	const auto cleaned=request.action==Action::Generate ? Clean(false) : std::string();
	const auto after=Stats();
	const auto errors=after.errors-before.errors;
	std::ostringstream summary;
	summary<<"Temps total "<<Micros(begin)/1000.0<<" ms. Blocs en RAM "<<after.hits-before.hits
		<<", lus "<<after.reads-before.reads<<", generes "<<after.generated-before.generated
		<<", corrompus "<<after.corrupt-before.corrupt<<", erreurs SQLite "<<errors
		<<". Temps cumules en ms : generation "<<(after.generationUs-before.generationUs)/1000.0
		<<", lecture "<<(after.readUs-before.readUs)/1000.0<<", ecriture "<<(after.writeUs-before.writeUs)/1000.0<<"\n";
	if(!cleaned.empty()) summary<<cleaned<<"\n";
	if(errors) summary<<"SQLite : "<<LastError()<<"\n";
	return {ok && !errors && !(cancel && cancel->load()),summary.str()+out.str()};
	}
}
