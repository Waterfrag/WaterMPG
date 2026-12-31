// Analyse de ligue (WMPGLeagueAnalysis.h) : generalise TitleProbabilities a tous les coachs.
// Inclus dans l'espace de noms anonyme de WMPGMonteCarloLineupOptimizer.cpp.
//
// Chaque tirage s est une saison : pour chaque journee simulee, les memes scenarios de prestations
// (ProjectScenarios) servent a tous les matchs. Les tirages sont independants et repartis sur des
// threads ; tout l'aleatoire propre a un tirage (bonus, departage) vient d'un generateur seme par
// (journee, tirage) : le resultat ne depend pas du nombre de threads.

// optimized[journee][coach] : compo de la preparation de match complete (bonus compris). Elle remplace l'heuristique ;
// un coach sans compo optimisee (echec) garde l'heuristique et un bonus tire au hasard dans son stock.
WMPGLeagueAnalysis AnalyzeLeagueImpl(const WMPGLeagueAnalysisInput& input, const Settings& settings,
	const WMPGLeagueLineups& optimized)
	{
	using Clock = std::chrono::steady_clock;
	const auto start = Clock::now();
	const auto bankBefore = WMPGBank::Stats();
	WMPGLeagueAnalysis result;
	const auto& day = input.day;
	auto fail = [&](const std::string& message) { result.messages.push_back(message); return result; };

	if (day.tournament) return fail("Tournoi : pas de classement de ligue.");
	if (day.teams.size() < 2) return fail("Equipes de la ligue inconnues.");
	if (day.schedule.empty()) return fail("Calendrier de la ligue inconnu.");

	const int rounds = input.dataSet.league.playoffGameweeks;
	const int total = std::max(day.totalGameweeks, day.schedule.rbegin()->first);
	const int regular = total - rounds;
	if (rounds < 0 || rounds > 10 || regular < 1 || (rounds && !ValidPlayoffs(rounds, input.dataSet.league.PlayoffContestants(), day.teams.size())))
		return fail("Playoffs incoherents avec le nombre d'equipes.");
	const int contestants = rounds ? input.dataSet.league.PlayoffContestants() : 0;

	// Equipes et joueurs de la simulation (un WMPGMatch commun, un index par joueur).
	std::map<std::string, int> ids;
	std::vector<Squad> squads;
	WMPGMatch match;
	match.tieBreak = day.tieBreak;
	std::vector<WMPGPlayerProfile> profiles;
	for (const auto& [id, team] : day.teams)
		{
		ids.emplace(id, static_cast<int>(squads.size()));
		auto& squad = squads.emplace_back();
		for (const auto& pid : team.squad)
			{
			const auto* p = input.dataSet.FindPlayer(pid);
			if (!p) continue;
			WMPGMatchPlayer player;
			player.id = pid;
			player.name = p->GetDisplayName();
			player.position = p->position;
			player.clubId = p->clubId;
			const int index = match.AddPlayer(player);
			if (index != static_cast<int>(profiles.size())) return fail("Joueur present dans deux effectifs.");
			profiles.push_back(*p);
			squad.players.push_back(index);
			}
		if (squad.players.size() < 11)
			return fail("Effectif incomplet : " + day.TeamName(id) + ".");
		}
	const int teamCount = static_cast<int>(ids.size());

	result.teams.resize(teamCount);
	for (const auto& [id, index] : ids)
		{
		result.teams[index].id = id;
		result.teams[index].name = day.TeamName(id);
		result.teams[index].rankShare.assign(teamCount, 0.0);
		}

	// Matchs joues : classement initial. Premiere journee simulee : la premiere qui a un match sans score.
	std::vector<Standing> initial(teamCount);
	int first = regular + 1;
	for (int w = 1; w <= regular; ++w)
		{
		const auto it = day.schedule.find(w);
		if (it == day.schedule.end() || it->second.empty())
			return fail("Calendrier incomplet : journee " + std::to_string(w) + " inconnue.");
		std::set<std::string> seen;
		for (const auto& g : it->second)
			{
			if (!ids.count(g.home) || !ids.count(g.away) || !seen.insert(g.home).second || !seen.insert(g.away).second)
				return fail("Journee " + std::to_string(w) + " : affiches incoherentes avec les equipes.");
			WMPGLeagueAnalysis::Fixture fixture;
			fixture.gameweek = w;
			fixture.realGameweek = g.realWeek;
			fixture.home = g.home;
			fixture.away = g.away;
			fixture.played = g.homeScore >= 0 && g.awayScore >= 0;
			if (fixture.played)
				{
				fixture.homeScore = g.homeScore;
				fixture.awayScore = g.awayScore;
				const int h = ids.at(g.home), a = ids.at(g.away);
				initial[h].Record(g.homeScore, g.awayScore);
				initial[a].Record(g.awayScore, g.homeScore);
				for (const auto& [team, scored, against] : { std::tuple{ h, g.homeScore, g.awayScore }, std::tuple{ a, g.awayScore, g.homeScore } })
					{
					auto& row = result.teams[team];
					row.played++;
					row.goalsFor += scored;
					row.goalsAgainst += against;
					(scored > against ? row.wins : scored == against ? row.draws : row.losses)++;
					}
				}
			else
				{
				first = std::min(first, w);
				if (g.realWeek <= 0) return fail("Journee " + std::to_string(w) + " : journee reelle inconnue.");
				}
			result.fixtures.push_back(fixture);
			}
		}
	for (int t = 0; t < teamCount; ++t) result.teams[t].points = initial[t].points;
	if (first <= regular)
		for (int w = first; w <= regular; ++w)
			for (const auto& g : day.schedule.at(w))
				if (g.homeScore < 0 && g.realWeek != day.schedule.at(w).front().realWeek)
					return fail("Journee " + std::to_string(w) + " : matchs sur plusieurs journees reelles.");

	// Ordre d'utilisation des bonus en playoffs : celui demande, puis les autres dans l'ordre de l'enumeration.
	std::vector<WMPGBonus> playoffOrder = input.playoffBonusOrder;
	for (int b = 1; b < WMPG_BONUS_COUNT; ++b)
		if (std::find(playoffOrder.begin(), playoffOrder.end(), static_cast<WMPGBonus>(b)) == playoffOrder.end())
			playoffOrder.push_back(static_cast<WMPGBonus>(b));

	const int n = std::max(1, input.draws);
	result.draws = n;
	result.firstSimulatedGameweek = first;
	result.regularGameweeks = regular;
	result.totalGameweeks = total;
	result.playoffRounds = rounds;

	// Etat de chaque saison simulee.
	std::vector<std::vector<Standing>> tables(n, initial);
	std::vector<std::map<WMPGBonus, int>> stock(teamCount);
	for (const auto& [id, team] : day.teams) stock[ids.at(id)] = team.bonuses;
	if (const auto mine = ids.find(day.myTeamId); mine != ids.end() && !day.availableBonuses.empty())
		stock[mine->second] = day.availableBonuses;
	std::vector<std::vector<std::map<WMPGBonus, int>>> stocks(n, stock);
	std::vector<std::vector<int>> bracket(rounds ? n : 0);
	std::vector<std::vector<unsigned>> luck(n, std::vector<unsigned>(teamCount));
	{
	std::mt19937 rng(settings.latentSeed ^ 0x5eed1eu);
	for (auto& row : luck) for (auto& value : row) value = rng();
	}

	// Cumuls par affiche (indice dans result.fixtures) et par equipe ; entiers : sommes exactes, independantes de l'ordre.
	struct FixtureCount { long long homeWin = 0, draw = 0, awayWin = 0, homeGoals = 0, awayGoals = 0; std::map<std::pair<int, int>, int> scores; };
	std::vector<FixtureCount> counts(result.fixtures.size());
	std::vector<long long> strengthPoints(teamCount), strengthFor(teamCount), strengthAgainst(teamCount), schedulePoints(teamCount);
	std::vector<int> strengthMatches(teamCount);

	const int threads = std::max(1, input.threads > 0 ? input.threads : static_cast<int>(std::thread::hardware_concurrency()));
	WMPGMatchEngine engine;
	const int startGameweek = first <= regular ? first : regular + 1;
	for (int w = startGameweek; w <= total; ++w)
		{
		if (input.cancelRequested && input.cancelRequested->load()) return fail("Analyse annulee.");
		const bool current = w <= std::max(startGameweek, day.divisionGameweek);
		const bool knockout = w > regular;
		WMPGMatchDay round;
		round.realGameweek = knockout ? day.schedule.at(regular).front().realWeek + w - regular : day.schedule.at(w).front().realWeek;
		if (!knockout)
			for (const auto& g : day.schedule.at(w))
				if (g.homeScore < 0) { round.realGameweek = g.realWeek; break; }

		Settings model = settings;
		if (model.useBank) model.seed = static_cast<int>(settings.latentSeed) + 7919 * (round.realGameweek % 10000) + 100003;
		else model.seed += 100003 + 313 * w;
		model.latentSeed ^= 0x7842u;
		Forecaster forecaster(input.dataSet, round, model);
		if (!forecaster.HasFixtures())
			{
			result.messages.push_back("Affiches de la journee reelle " + std::to_string(round.realGameweek) + " inconnues : projection arretee a la journee " + std::to_string(w - 1) + ".");
			break;
			}
		Universe universe;
		if (model.useBank)
			{
			universe.Build(input.dataSet, round.realGameweek, forecaster, !current);
			model.universe = &universe;
			}
		std::vector<WMPGLineupForecast> forecast;
		for (auto& profile : profiles)
			{
			if (!current) profile.availability = WMPGPlayerAvailability::Available;
			forecast.push_back(forecaster.Forecast(profile));
			}
		LineupBuilder builder(forecast, model, day.captainAvailable);
		// sheets : compos jouees (bonus compris) ; plain : les memes sans bonus (force, tous contre tous).
		std::vector<WMPGTeamSheet> sheets(teamCount), plain(teamCount);
		std::vector<bool> fixed(teamCount, false);
		const auto weekLineups = optimized.find(w);
		for (const auto& [id, index] : ids)
			{
			plain[index] = PredictOpponentSheet(WMPGMatchDay{}, match, builder, squads[index]);
			plain[index].teamId = id;
			sheets[index] = plain[index];
			const WMPGLineupIds* best = nullptr;
			if (!knockout && weekLineups != optimized.end())
				if (const auto it = weekLineups->second.find(id); it != weekLineups->second.end()) best = &it->second;
			if (best)
				{
				sheets[index] = WMPGToTeamSheet(*best, match);
				sheets[index].teamId = id;
				fixed[index] = true;
				// Force : la meme compo sans son bonus (le 4-2-4 exige le sien : compo heuristique).
				if (best->composition != WMPG_FOUR_STRIKERS_COMPOSITION)
					{
					WMPGLineupIds withoutBonus = *best;
					withoutBonus.bonus = WMPGBonus::None;
					withoutBonus.bonusTarget.clear();
					plain[index] = WMPGToTeamSheet(withoutBonus, match);
					plain[index].teamId = id;
					}
				}
			if (!knockout)
				{
				WMPGLeagueAnalysis::Lineup lineup;
				lineup.gameweek = w;
				lineup.teamId = id;
				lineup.optimized = fixed[index];
				lineup.lineup = fixed[index] ? *best : WMPGToLineupIds(match, sheets[index]);
				for (const int player : sheets[index].starters)
					if (player >= 0) lineup.expectedRating += builder.F(player).Score();
				result.lineups.push_back(std::move(lineup));
				}
			}
		const auto scenarios = ProjectScenarios(n, forecast, forecaster.GetFixtures(), model, input.cancelRequested,
			input.threads > 0 ? input.threads : static_cast<int>(std::thread::hardware_concurrency()));
		if (static_cast<int>(scenarios.size()) != n) return fail("Analyse annulee.");

		// Affiches restantes de la journee.
		struct Game { int h, a; std::size_t fixture; };
		std::vector<Game> games;
		if (!knockout)
			for (std::size_t f = 0; f < result.fixtures.size(); ++f)
				if (result.fixtures[f].gameweek == w && !result.fixtures[f].played)
					games.push_back({ ids.at(result.fixtures[f].home), ids.at(result.fixtures[f].away), f });

		// Tirages repartis par blocs ; chaque bloc a ses cumuls, fusionnes ensuite.
		struct Partial
			{
			std::vector<FixtureCount> games;
			std::vector<long long> strengthPoints, strengthFor, strengthAgainst, schedulePoints;
			std::vector<int> strengthMatches;
			};
		const int blocks = std::min(n, threads);
		std::vector<Partial> partials(blocks);
		std::vector<std::thread> pool;
		std::atomic<bool> cancelled = false;
		auto work = [&](int block)
			{
			Partial& part = partials[block];
			part.games.resize(games.size());
			part.strengthPoints.assign(teamCount, 0);
			part.strengthFor.assign(teamCount, 0);
			part.strengthAgainst.assign(teamCount, 0);
			part.schedulePoints.assign(teamCount, 0);
			part.strengthMatches.assign(teamCount, 0);
			WMPGMatch local = match;
			for (int s = block; s < n; s += blocks)
				{
				if (input.cancelRequested && input.cancelRequested->load()) { cancelled = true; return; }
				for (std::size_t i = 0; i < profiles.size(); ++i)
					{
					auto& player = local.players[i];
					player.rating = std::max(0.0f, scenarios[s].ratings[i]);
					player.goals = scenarios[s].goals[i];
					player.state = scenarios[s].ratings[i] < 0 ? WMPGPerformanceState::DidNotPlay : WMPGPerformanceState::Played;
					}
				std::mt19937 rng(settings.latentSeed ^ (0x9e3779b9u * static_cast<unsigned>(w)) ^ (0x85ebca6bu * static_cast<unsigned>(s + 1)));
				if (knockout)
					{
					// Tableau MPG (PlayoffBracket) : N premiers, premier contre dernier puis tableau fixe.
					local.tieBreak = WMPGTieBreak::Attacker;
					auto& players = bracket[s];
					if (w == regular + 1)
						{
						players.resize(teamCount);
						std::iota(players.begin(), players.end(), 0);
						std::stable_sort(players.begin(), players.end(), [&](int a, int b)
							{
							if (tables[s][a].Key() != tables[s][b].Key()) return tables[s][a].Key() > tables[s][b].Key();
							return luck[s][a] > luck[s][b];
							});
						SeedPlayoffs(players, contestants, rounds);
						}
					std::vector<WMPGBonus> use(teamCount, WMPGBonus::None);
					// Bonus du plus fort au plus faible (un exempte garde le sien).
					for (std::size_t slot = 0; slot < players.size(); ++slot)
						{
						const int t = players[slot];
						if (t < 0 || players[players.size() - 1 - slot] < 0) continue;
						auto& inventory = stocks[s][t];
						for (const WMPGBonus b : playoffOrder)
							if (const auto it = inventory.find(b); it != inventory.end() && it->second > 0) { use[t] = b; --it->second; break; }
						}
					std::vector<int> winners;
					for (std::size_t j = 0; j < players.size() / 2; ++j)
						{
						const int h = players[j], a = players[players.size() - 1 - j];
						if (h < 0 || a < 0) { winners.push_back(std::max(h, a)); continue; }   // Exempte.
						local.home = sheets[h];
						local.away = sheets[a];
						AssignBonus(local.home, use[h], sheets[a], forecast, builder, squads[h]);
						AssignBonus(local.away, use[a], sheets[h], forecast, builder, squads[a]);
						const auto r = engine.Play(local, false);
						winners.push_back(r.home.score == r.away.score ? (rng() & 1u ? h : a) : (r.home.score > r.away.score ? h : a));
						}
					players = std::move(winners);
					continue;
					}

				for (std::size_t k = 0; k < games.size(); ++k)
					{
					const auto [h, a, f] = games[k];
					local.home = sheets[h];
					local.away = sheets[a];
					// Un bonus au plus par equipe et par journee, sans remise (comme la projection du mode titre).
					// Compo optimisee : son bonus (ou son absence de bonus) est celui recommande.
					for (int side : { h, a })
						{
						auto& inventory = stocks[s][side];
						if (fixed[side])
							{
							const WMPGBonus chosen = (side == h ? local.home : local.away).bonus;
							if (chosen != WMPGBonus::None && inventory[chosen] > 0) --inventory[chosen];
							continue;
							}
						int remaining = 0;
						for (auto [b, q] : inventory) if (b != WMPGBonus::None && q > 0) remaining += q;
						if (!remaining) continue;
						int ticket = std::uniform_int_distribution<int>(1, std::max(remaining, total - w + 1))(rng);
						for (auto& [b, q] : inventory)
							if (b != WMPGBonus::None && q > 0 && (ticket -= q) <= 0)
								{
								AssignBonus(side == h ? local.home : local.away, b, sheets[side == h ? a : h], forecast, builder, squads[side]);
								--q;
								break;
								}
						}
					const auto r = engine.Play(local, false);
					const int hs = r.home.score, as = r.away.score;
					tables[s][h].Record(hs, as);
					tables[s][a].Record(as, hs);
					auto& c = part.games[k];
					(hs > as ? c.homeWin : hs == as ? c.draw : c.awayWin)++;
					c.homeGoals += hs;
					c.awayGoals += as;
					c.scores[{ hs, as }]++;
					part.schedulePoints[h] += hs > as ? 3 : hs == as ? 1 : 0;
					part.schedulePoints[a] += as > hs ? 3 : hs == as ? 1 : 0;
					}

				// Force : chaque coach contre chacun des autres, a domicile et a l'exterieur, sans bonus.
				if (input.strength)
					for (int h = 0; h < teamCount; ++h)
						for (int a = 0; a < teamCount; ++a)
							{
							if (h == a) continue;
							local.home = plain[h];
							local.away = plain[a];
							const auto r = engine.Play(local, false);
							const int hs = r.home.score, as = r.away.score;
							part.strengthPoints[h] += hs > as ? 3 : hs == as ? 1 : 0;
							part.strengthPoints[a] += as > hs ? 3 : hs == as ? 1 : 0;
							part.strengthFor[h] += hs; part.strengthAgainst[h] += as;
							part.strengthFor[a] += as; part.strengthAgainst[a] += hs;
							part.strengthMatches[h]++;
							part.strengthMatches[a]++;
							}
				}
			};
		for (int b = 1; b < blocks; ++b) pool.emplace_back(work, b);
		work(0);
		for (auto& thread : pool) thread.join();
		if (cancelled) return fail("Analyse annulee.");

		for (const Partial& part : partials)
			{
			for (std::size_t k = 0; k < games.size(); ++k)
				{
				auto& c = counts[games[k].fixture];
				const auto& p = part.games[k];
				c.homeWin += p.homeWin; c.draw += p.draw; c.awayWin += p.awayWin;
				c.homeGoals += p.homeGoals; c.awayGoals += p.awayGoals;
				for (const auto& [score, count] : p.scores) c.scores[score] += count;
				}
			for (int t = 0; t < teamCount; ++t)
				{
				strengthPoints[t] += part.strengthPoints[t];
				strengthFor[t] += part.strengthFor[t];
				strengthAgainst[t] += part.strengthAgainst[t];
				strengthMatches[t] += part.strengthMatches[t];
				schedulePoints[t] += part.schedulePoints[t];
				}
			}
		for (const auto& game : games)
			{
			result.teams[game.h].remainingMatches++;
			result.teams[game.a].remainingMatches++;
			}
		if (input.progress) ++*input.progress;
		}

	// --- Synthese -----------------------------------------------------------------------
	for (std::size_t f = 0; f < result.fixtures.size(); ++f)
		{
		auto& fixture = result.fixtures[f];
		const auto& c = counts[f];
		const long long played = c.homeWin + c.draw + c.awayWin;
		if (fixture.played || played == 0) continue;
		fixture.homeWin = double(c.homeWin) / played;
		fixture.draw = double(c.draw) / played;
		fixture.awayWin = double(c.awayWin) / played;
		fixture.homeGoals = double(c.homeGoals) / played;
		fixture.awayGoals = double(c.awayGoals) / played;
		int best = 0;
		for (const auto& [score, count] : c.scores)
			if (count > best) { best = count; fixture.likelyHome = score.first; fixture.likelyAway = score.second; }
		fixture.likelyShare = double(best) / played;
		}

	for (int s = 0; s < n; ++s)
		{
		std::vector<int> order(teamCount);
		std::iota(order.begin(), order.end(), 0);
		std::stable_sort(order.begin(), order.end(), [&](int a, int b)
			{
			if (tables[s][a].Key() != tables[s][b].Key()) return tables[s][a].Key() > tables[s][b].Key();
			return luck[s][a] > luck[s][b];
			});
		for (int rank = 0; rank < teamCount; ++rank)
			{
			auto& team = result.teams[order[rank]];
			team.rankShare[rank] += 1.0 / n;
			team.expectedRank += (rank + 1.0) / n;
			if (rounds && rank < contestants) team.playoffs += 1.0 / n;
			}
		for (int t = 0; t < teamCount; ++t)
			{
			auto& team = result.teams[t];
			team.expectedPoints += double(tables[s][t].points) / n;
			team.expectedDifference += double(tables[s][t].difference) / n;
			team.first += TitleShare(tables[s], t) / n;
			}
		if (rounds && !bracket[s].empty() && bracket[s].size() == 1)
			result.teams[bracket[s].front()].champion += 1.0 / n;
		}
	for (int t = 0; t < teamCount; ++t)
		{
		auto& team = result.teams[t];
		if (!rounds) team.champion = team.first;
		if (strengthMatches[t] > 0)
			{
			team.strengthPoints = double(strengthPoints[t]) / strengthMatches[t];
			team.strengthGoalsFor = double(strengthFor[t]) / strengthMatches[t];
			team.strengthGoalsAgainst = double(strengthAgainst[t]) / strengthMatches[t];
			}
		if (team.remainingMatches > 0)
			team.schedulePoints = double(schedulePoints[t]) / (double(team.remainingMatches) * n);
		}
	std::stable_sort(result.teams.begin(), result.teams.end(), [](const auto& a, const auto& b)
		{
		return a.expectedPoints != b.expectedPoints ? a.expectedPoints > b.expectedPoints : a.expectedDifference > b.expectedDifference;
		});

	result.valid = true;
	if (first > regular) result.messages.push_back("Saison reguliere terminee.");
	{
	int lineups = 0, optimizedLineups = 0;
	for (const auto& lineup : result.lineups) { ++lineups; optimizedLineups += lineup.optimized ? 1 : 0; }
	result.messages.push_back("Compos : preparation de match complete (optimiseur de compo) pour chaque coach a chaque journee de saison reguliere, "
		"contre son adversaire reel, bonus compris : " + std::to_string(optimizedLineups) + " sur " + std::to_string(lineups) + "."
		+ (optimizedLineups < lineups ? " Les autres (optimisation impossible) : meilleure formation heuristique, bonus tire au hasard dans le stock." : std::string()));
	}
	result.messages.push_back("Journees enchainees : le stock de bonus de chaque coach perd les bonus recommandes aux journees precedentes ; la compo precedente "
		"de l'adversaire est celle calculee pour lui a la journee d'avant. Statuts actuels jusqu'a la journee a preparer, tous les joueurs disponibles ensuite.");
	result.messages.push_back("Force (tous contre tous) : memes compos, sans leur bonus, contre chacun des autres coachs a domicile et a l'exterieur.");
	if (rounds)
		result.messages.push_back("Playoffs (affiches inconnues d'avance) : compos heuristiques, les " + std::to_string(contestants) + " premiers (tableau MPG : premier contre dernier, a 6 les 2 premiers exemptes du barrage), bonus restants joues du plus fort au plus faible (gain moyen mesure), egalite tiree au sort.");
	if (settings.useBank)
		{
		const auto bank = WMPGBank::Stats();
		result.messages.push_back("Scenarios en cache (lot titre, partage avec le mode titre de la preparation) : " + std::to_string(bank.hits - bankBefore.hits)
			+ " bloc(s) en memoire, " + std::to_string(bank.reads - bankBefore.reads) + " lu(s) sur disque, " + std::to_string(bank.generated - bankBefore.generated) + " genere(s).");
		}
	else result.messages.push_back("Banque de scenarios desactivee : scenarios tires a chaque calcul.");
	result.seconds = std::chrono::duration<double>(Clock::now() - start).count();
	return result;
	}
