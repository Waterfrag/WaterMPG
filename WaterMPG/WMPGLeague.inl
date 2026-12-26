// Projection conditionnelle a un calendrier complet de championnat.
// Les scores de clubs et les prestations sont partages par tous les matchs d'une meme journee.
struct Standing
	{
	int points = 0, difference = 0, goals = 0;
	void Record(int scored, int against)
		{
		points += scored > against ? 3 : scored == against ? 1 : 0;
		difference += scored - against;
		goals += scored;
		}
	auto Key() const { return std::array<int,3>{points,difference,goals}; }
	};

double TitleShare(const std::vector<Standing>& table, int mine)
	{
	int tied = 0;
	for (const auto& row : table)
		{
		if (row.Key() > table[mine].Key()) return 0;
		if (row.Key() == table[mine].Key()) ++tied;
		}
	return 1.0/tied;
	}

// Playoffs MPG (verifie dans l'app MPG, 2026-12-18) : les N premiers (2, 4, 6 ou 8), premier contre dernier
// puis tableau fixe (8 : 1-8, 4-5, 3-6, 2-7 ; demies 1-8/4-5 et 3-6/2-7). Tableau complete a 2^rounds par
// des places vides (-1) : a 6, les 2 premiers sont exemptes, barrages 4-5 et 3-6, puis 1 contre le
// vainqueur de 4-5 et 2 contre celui de 3-6.
bool ValidPlayoffs(int rounds, int contestants, std::size_t teams)
	{
	return contestants >= 2 && static_cast<std::size_t>(contestants) <= teams && rounds <= 10 && contestants <= (1 << rounds);
	}

// players : equipes triees par classement final ; garde les qualifies et complete le tableau.
void SeedPlayoffs(std::vector<int>& players, int contestants, int rounds)
	{
	players.resize(std::min(players.size(), static_cast<std::size_t>(contestants)));
	players.resize(std::size_t{1} << rounds, -1);
	}

std::vector<double> TitleProbabilities(const WMPGLineupInput& input, const Settings& settings,
	const std::vector<WMPGLineupIds>& finalists)
	{
	const auto& day = input.day;
	if (day.tournament || day.divisionGameweek < 1 || day.totalGameweeks < day.divisionGameweek
		|| day.teams.size() < 2 || finalists.empty()) return {};
	const int rounds = input.dataSet.league.playoffGameweeks;
	const int regular = day.totalGameweeks - rounds;
	if (rounds < 0 || rounds > 10 || regular < day.divisionGameweek ||
		(rounds && !ValidPlayoffs(rounds, input.dataSet.league.PlayoffContestants(), day.teams.size()))) return {};
	const int contestants = input.dataSet.league.PlayoffContestants();
	std::map<std::string,int> ids;
	std::vector<Squad> squads;
	WMPGMatch match;
	match.tieBreak = day.tieBreak;
	std::vector<WMPGPlayerProfile> profiles;
	for (const auto& [id,team] : day.teams)
		{
		ids.emplace(id,static_cast<int>(squads.size()));
		auto& squad = squads.emplace_back();
		for (const auto& pid : team.squad)
			{
			const auto* p = input.dataSet.FindPlayer(pid);
			if (!p) continue;
			WMPGMatchPlayer player;
			player.id = pid;
			player.position = p->position;
			player.clubId = p->clubId;
			const int idx = match.AddPlayer(player);
			if (idx != static_cast<int>(profiles.size())) return {};
			profiles.push_back(*p);
			squad.players.push_back(idx);
			}
		if (squad.players.size() < 11) return {};
		}
	const auto mine = ids.find(day.myTeamId);
	const auto other = ids.find(day.opponentTeamId);
	if (mine == ids.end() || other == ids.end() || mine == other) return {};
	const int me = mine->second;
	const int opponent = other->second;
	std::vector<Standing> initial(ids.size());
	for (int w = 1; w <= regular; ++w)
		{
		auto it = day.schedule.find(w);
		if (it == day.schedule.end() || it->second.empty()) return {};
		std::set<std::string> seen;
		for (const auto& g : it->second)
			{
			if (!ids.count(g.home) || !ids.count(g.away) || !seen.insert(g.home).second || !seen.insert(g.away).second) return {};
			if (w < day.divisionGameweek)
				{
				if (g.homeScore < 0 || g.awayScore < 0) return {};
				initial[ids.at(g.home)].Record(g.homeScore,g.awayScore);
				initial[ids.at(g.away)].Record(g.awayScore,g.homeScore);
				}
			else if (g.realWeek <= 0 || g.realWeek != it->second.front().realWeek) return {};
			if (w == day.divisionGameweek && (g.home == day.myTeamId || g.away == day.myTeamId))
				if (g.realWeek != day.realGameweek || g.home != (day.home ? day.myTeamId : day.opponentTeamId)
					|| g.away != (day.home ? day.opponentTeamId : day.myTeamId)) return {};
			}
		if (seen.size() != ids.size()) return {};
		}
	const int n = settings.seasonDraws;
	std::vector<std::vector<Standing>> tables(n,initial);
	std::vector<std::vector<std::vector<int>>> bracket;
	if (rounds) bracket.resize(finalists.size(),std::vector<std::vector<int>>(n));
	std::vector<std::vector<std::pair<int,int>>> results(finalists.size(),std::vector<std::pair<int,int>>(n));
	std::vector<WMPGTeamSheet> candidates;
	for (const auto& lineup : finalists) candidates.push_back(WMPGToTeamSheet(lineup,match));
	std::vector<std::map<WMPGBonus,int>> stock(ids.size());
	for (const auto& [id,team] : day.teams) stock[ids.at(id)] = team.bonuses;
	stock[me] = day.availableBonuses;
	if (finalists.front().bonus != WMPGBonus::None) --stock[me][finalists.front().bonus];
	std::vector<std::vector<std::map<WMPGBonus,int>>> stocks(n,stock);
	std::mt19937 rng(settings.latentSeed ^ 0x13457u);
	WMPGMatchEngine engine;
	WMPGMatchDay round;
	for (int w = day.divisionGameweek; w <= day.totalGameweeks; ++w)
		{
		const bool current = w == day.divisionGameweek;
		const bool knockout = w > regular;
		round.realGameweek = knockout ? day.schedule.at(regular).front().realWeek + w-regular
			: day.schedule.at(w).front().realWeek;
		Settings model = settings;
		if(model.useBank) model.seed=static_cast<int>(settings.latentSeed)+7919*(round.realGameweek%10000)+100003;
		else model.seed += 100003 + 313*w;
		model.latentSeed ^= 0x7842u;
		Forecaster forecaster(input.dataSet,round,model);
		if (!forecaster.HasFixtures()) return {};
		Universe league;
		if(model.useBank)
			{
			league.Build(input.dataSet,round.realGameweek,forecaster,!current);
			model.universe=&league;
			}
		std::vector<WMPGLineupForecast> forecast;
		for (auto& profile : profiles)
			{
			if (!current) profile.availability = WMPGPlayerAvailability::Available;
			forecast.push_back(forecaster.Forecast(profile));
			}
		LineupBuilder builder(forecast,model,day.captainAvailable);
		std::vector<WMPGTeamSheet> sheets(ids.size());
		for (const auto& [id,index] : ids)
			{
			WMPGMatchDay context;
			auto past = day.history.find(id);
			if (past != day.history.end() && !past->second.empty()) context.opponentPreviousLineup = past->second.back();
			sheets[index] = PredictOpponentSheet(context,match,builder,squads[index]);
			}
		const auto scenarios = ProjectScenarios(n,forecast,forecaster.GetFixtures(),model,input.cancelRequested,input.threads > 0 ? input.threads : static_cast<int>(std::thread::hardware_concurrency()));
		if (static_cast<int>(scenarios.size()) != n) return {};
		for (int s = 0; s < n; ++s)
			{
			if (input.cancelRequested && input.cancelRequested->load()) return {};
			for (std::size_t i = 0; i < profiles.size(); ++i)
				{
				auto& player = match.players[i];
				player.rating = std::max(0.0f,scenarios[s].ratings[i]);
				player.goals = scenarios[s].goals[i];
				player.state = scenarios[s].ratings[i] < 0 ? WMPGPerformanceState::DidNotPlay : WMPGPerformanceState::Played;
				}
			if (knockout)
				{
				// Tableau MPG (PlayoffBracket) : N premiers, premier contre dernier puis tableau fixe.
				// Memes tirages de bonus et de departage quelle que soit la decision testee.
				match.tieBreak = WMPGTieBreak::Attacker;
				std::vector<WMPGBonus> use(ids.size(),WMPGBonus::None);
				std::vector<unsigned> luck(ids.size());
				for (std::size_t t = 0; t < ids.size(); ++t)
					{
					luck[t] = rng();
					for (auto& [b,q] : stocks[s][t])
						if (q > 0 && b != WMPGBonus::None) { use[t]=b; --q; break; }
					}
				for (std::size_t k = 0; k < finalists.size(); ++k)
					{
					auto& players = bracket[k][s];
					if (w == regular+1)
						{
						auto table = tables[s];
						auto [ours,theirs] = results[k][s];
						if (!day.home) std::swap(ours,theirs);
						table[me].Record(ours,theirs);
						table[opponent].Record(theirs,ours);
						for (int i=0; i<static_cast<int>(ids.size()); ++i) players.push_back(i);
						std::stable_sort(players.begin(),players.end(),[&](int a,int b)
							{
							if (table[a].Key() != table[b].Key()) return table[a].Key() > table[b].Key();
							return luck[a] > luck[b];
							});
						SeedPlayoffs(players, contestants, rounds);
						}
					std::vector<int> winners;
					for (std::size_t j=0; j<players.size()/2; ++j)
						{
						const int h=players[j], a=players[players.size()-1-j];
						if (h < 0 || a < 0) { winners.push_back(std::max(h, a)); continue; }   // Exempte.
						match.home = sheets[h]; match.away = sheets[a];
						AssignBonus(match.home,use[h],sheets[a],forecast,builder,squads[h]);
						AssignBonus(match.away,use[a],sheets[h],forecast,builder,squads[a]);
						match.home.teamId = std::to_string(h); match.away.teamId = std::to_string(a);
						const auto r = engine.Play(match,false);
						winners.push_back(r.home.score == r.away.score ? (luck[h]>luck[a] ? h : a)
							: (r.home.score > r.away.score ? h : a));
						}
					players = std::move(winners);
					}
				continue;
				}
			for (const auto& g : day.schedule.at(w))
				{
				const int h = ids.at(g.home), a = ids.at(g.away);
				const bool test = current && (h == me || a == me);
				match.home = sheets[h];
				match.away = sheets[a];
				// Un bonus au plus par equipe et par journee, sans remise.
				for (int side : {h,a})
					{
					if (test && side == me) continue;
					auto& inventory = stocks[s][side];
					int remaining = 0;
					for (auto [b,q] : inventory) if (b != WMPGBonus::None && q > 0) remaining += q;
					if (!remaining) continue;
					int ticket = std::uniform_int_distribution<int>(1,std::max(remaining, day.totalGameweeks-w+1))(rng);
					for (auto& [b,q] : inventory)
						if (b != WMPGBonus::None && q > 0 && (ticket -= q) <= 0)
							{
							AssignBonus(side == h ? match.home : match.away,b,sheets[side == h ? a : h],forecast,builder,squads[side]);
							--q;
							break;
							}
					}
				for (std::size_t k = 0; k < (test ? candidates.size() : 1); ++k)
					{
					if (test) (h == me ? match.home : match.away) = candidates[k];
					match.home.teamId = g.home;
					match.away.teamId = g.away;
					const auto r = engine.Play(match,false);
					if (test) results[k][s] = {r.home.score,r.away.score};
					else
						{
						tables[s][h].Record(r.home.score,r.away.score);
						tables[s][a].Record(r.away.score,r.home.score);
						}
					}
				}
			}
		}
	std::vector<double> probabilities(finalists.size());
	for (std::size_t k = 0; k < results.size(); ++k)
		for (int s = 0; s < n; ++s)
			{
			if (rounds)
				{
				if (bracket[k][s].front() == me) probabilities[k] += 1.0/n;
				continue;
				}
			auto table = tables[s];
			auto [mine,theirs] = results[k][s];
			if (!day.home) std::swap(mine,theirs);
			table[me].Record(mine,theirs);
			table[opponent].Record(theirs,mine);
			probabilities[k] += TitleShare(table,me)/n;
			}
	return probabilities;
	}
