#include "WMPGLineupOptimizer.h"

#include <cstdio>
#include <ctime>
#include "WMPGMatchEngine.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <random>
#include <chrono>
#include <condition_variable>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

// Enchainement de l'analyse de ligue, commun a tous les optimiseurs de compo : chaque compo est celle de
// Optimize (la preparation de match), la simulation des saisons est confiee a SimulateLeague. Une
// amelioration de l'optimiseur est donc prise en compte par l'analyse sans rien y changer.
WMPGLeagueLineups WMPGLineupOptimizer::PrepareLineups(const WMPGLeagueAnalysisInput& input, const WMPGLeagueLineups* rivals,
	std::map<WMPGBonus, double>* gains) const
	{
	// Pour chaque journee restante de la saison reguliere, la preparation de match complete (Optimize) est
	// lancee pour chaque coach contre son adversaire reel. Les journees s'enchainent : le stock de bonus d'un
	// coach perd les bonus recommandes aux journees precedentes, et la compo precedente de son adversaire est
	// celle qui vient d'etre calculee. Statuts actuels jusqu'a la journee a preparer, tous disponibles ensuite.
	// Les coachs d'une meme journee sont calcules en parallele (Optimize est const).
	const WMPGMatchDay& day = input.day;
	WMPGLeagueLineups optimized;
	auto cancelled = [&]() { return input.cancelRequested && input.cancelRequested->load(); };

	if (!day.tournament && !day.schedule.empty())
		{
		const int total = std::max(day.totalGameweeks, day.schedule.rbegin()->first);
		const int regular = total - std::max(0, input.dataSet.league.playoffGameweeks);
		int first = regular + 1;
		for (const auto& [gameweek, games] : day.schedule)
			if (gameweek <= regular)
				for (const auto& g : games)
					if (g.homeScore < 0 || g.awayScore < 0) first = std::min(first, gameweek);

		std::map<std::string, std::map<WMPGBonus, int>> initialStock;
		for (const auto& [id, team] : day.teams) initialStock[id] = team.bonuses;
		if (day.teams.count(day.myTeamId) && !day.availableBonuses.empty()) initialStock[day.myTeamId] = day.availableBonuses;
		std::map<std::string, WMPGLineupIds> initialPrevious;
		for (const auto& [id, lineups] : day.history)
			if (!lineups.empty()) initialPrevious[id] = lineups.back();

		// Journees futures : tous les joueurs supposes disponibles (comme la projection et le lot titre).
		WMPGMercatoDataSet available = input.dataSet;
		for (WMPGPlayerProfile& player : available.players) player.availability = WMPGPlayerAvailability::Available;
		const int threads = std::max(1, input.threads > 0 ? input.threads : static_cast<int>(std::thread::hardware_concurrency()));

		// Une tache par coach et par journee. Elle depend de la tache precedente du coach (stock de bonus)
		// et de celle de son adversaire (compo precedente) : elle demarre des que les deux sont finies, sans
		// attendre toute la journee. Le contexte de chaque tache ne depend que de ces deux resultats :
		// le resultat ne depend pas de l'ordre d'execution ni du nombre de threads.
		struct Job
			{
			int gameweek = 0, realWeek = 0;
			std::string team, opponent;
			bool home = true;
			int ownDependency = -1, opponentDependency = -1;   // Taches precedentes (-1 : etat initial).
			std::vector<int> dependents;
			int waiting = 0;
			std::optional<WMPGLineupIds> lineup;
			std::map<WMPGBonus, int> stockAfter;
			std::map<WMPGBonus, double> gains;
			};
		std::vector<Job> jobs;
		std::map<std::string, int> lastJob;
		for (int w = first; w <= regular; ++w)
			{
			const auto week = day.schedule.find(w);
			if (week == day.schedule.end()) break;
			std::vector<std::pair<std::string, int>> created;
			for (const auto& game : week->second)
				{
				if (game.homeScore >= 0 && game.awayScore >= 0) continue;
				for (const bool home : { true, false })
					{
					Job job;
					job.gameweek = w;
					job.realWeek = game.realWeek;
					job.team = home ? game.home : game.away;
					job.opponent = home ? game.away : game.home;
					job.home = home;
					if (!day.FindTeam(job.team) || (rivals && job.team != day.myTeamId)) continue;
					if (const auto it = lastJob.find(job.team); it != lastJob.end()) job.ownDependency = it->second;
					if (const auto it = lastJob.find(job.opponent); it != lastJob.end()) job.opponentDependency = it->second;
					created.push_back({ job.team, static_cast<int>(jobs.size()) });
					jobs.push_back(std::move(job));
					}
				}
			for (const auto& [team, index] : created) lastJob[team] = index;
			}
		for (std::size_t i = 0; i < jobs.size(); ++i)
			for (const int dependency : { jobs[i].ownDependency, jobs[i].opponentDependency })
				if (dependency >= 0)
					{
					if (std::find(jobs[dependency].dependents.begin(), jobs[dependency].dependents.end(), static_cast<int>(i)) != jobs[dependency].dependents.end()) continue;
					jobs[dependency].dependents.push_back(static_cast<int>(i));
					++jobs[i].waiting;
					}

		if (input.progressTotal) *input.progressTotal += static_cast<int>(jobs.size());

		// rivals : compo deja calculee de l'adversaire a sa journee precedente.
		auto knownPrevious = [&](const std::string& team, int gameweek) -> const WMPGLineupIds*
			{
			if (rivals)
				for (int w = gameweek - 1; w >= first; --w)
					if (const auto week = rivals->find(w); week != rivals->end())
						if (const auto it = week->second.find(team); it != week->second.end()) return &it->second;
			return nullptr;
			};

		auto run = [&](Job& job)
			{
			Job* own = job.ownDependency >= 0 ? &jobs[job.ownDependency] : nullptr;
			Job* opposing = job.opponentDependency >= 0 ? &jobs[job.opponentDependency] : nullptr;
			const std::map<WMPGBonus, int> stockBefore = own ? own->stockAfter : initialStock[job.team];
			WMPGMatchDay context = day;
			// Notre equipe a la journee a preparer : exactement le contexte de la preparation.
			if (job.team != day.myTeamId || job.gameweek != day.divisionGameweek)
				{
				context.phase = WMPGLeaguePhase::Preparation;
				context.myTeamId = job.team;
				context.opponentTeamId = job.opponent;
				context.home = job.home;
				context.divisionGameweek = job.gameweek;
				context.realGameweek = job.realWeek;
				context.availableBonuses = stockBefore;
				if (job.team != day.myTeamId) context.playoffReserve.reset();
				context.savedLineup.reset();
				context.opponentKnownLineup.reset();
				context.liveMatch.reset();
				context.opponentPreviousLineup.reset();
				if (opposing)
					{
					if (opposing->lineup) context.opponentPreviousLineup = opposing->lineup;
					}
				else if (const WMPGLineupIds* known = knownPrevious(job.opponent, job.gameweek))
					context.opponentPreviousLineup = *known;
				else if (const auto it = initialPrevious.find(job.opponent); it != initialPrevious.end())
					context.opponentPreviousLineup = it->second;
				context.futureMatches.clear();
				for (const auto& [gameweek, games] : day.schedule)
					if (gameweek > job.gameweek)
						for (const auto& g : games)
							if (g.home == job.team || g.away == job.team)
								context.futureMatches.push_back({ gameweek, g.realWeek, g.home == job.team ? g.away : g.home, g.home == job.team });
				}
			const bool future = job.gameweek > std::max(day.divisionGameweek, first);
			WMPGLineupInput lineupInput{ future ? available : input.dataSet, context, input.cancelRequested };
			lineupInput.threads = 0;   // Peu de compos calculables en meme temps (dependances) : scenarios en parallele aussi.
			lineupInput.lineupOnly = true;
			const WMPGLineupPlan plan = Optimize(lineupInput);
			if (plan.valid) job.lineup = plan.lineup;
			for (const WMPGLineupBonusOption& option : plan.bonuses) job.gains[option.bonus] = option.gain;
			job.stockAfter = stockBefore;
			if (job.lineup && job.lineup->bonus != WMPGBonus::None)
				if (auto& count = job.stockAfter[job.lineup->bonus]; count > 0) --count;
			};

		std::mutex mutex;
		std::condition_variable wake;
		std::vector<int> ready;
		std::size_t finished = 0;
		for (std::size_t i = 0; i < jobs.size(); ++i)
			if (jobs[i].waiting == 0) ready.push_back(static_cast<int>(i));
		auto work = [&]()
			{
			std::unique_lock<std::mutex> lock(mutex);
			for (;;)
				{
				wake.wait(lock, [&]() { return !ready.empty() || finished == jobs.size() || cancelled(); });
				if (ready.empty()) return;
				// Plus ancienne journee d'abord : le chemin critique avance.
				const auto pick = std::min_element(ready.begin(), ready.end());
				const int index = *pick;
				ready.erase(pick);
				lock.unlock();
				if (!cancelled()) run(jobs[index]);
				if (input.progress) ++*input.progress;
				lock.lock();
				++finished;
				for (const int dependent : jobs[index].dependents)
					if (--jobs[dependent].waiting == 0) ready.push_back(dependent);
				wake.notify_all();
				}
			};
		std::vector<std::thread> pool;
		for (int t = 1; t < std::min<int>(threads, static_cast<int>(jobs.size())); ++t) pool.emplace_back(work);
		work();
		for (std::thread& thread : pool) thread.join();
		if (cancelled())
			return {};
		for (const Job& job : jobs)
			if (job.lineup) optimized[job.gameweek][job.team] = *job.lineup;
		if (gains)
			{
			std::map<WMPGBonus, int> samples;
			for (const Job& job : jobs)
				for (const auto& [bonus, gain] : job.gains) { (*gains)[bonus] += gain; ++samples[bonus]; }
			for (auto& [bonus, gain] : *gains) gain /= std::max(1, samples[bonus]);
			}
		}
	return optimized;
	}

namespace
	{
	// Bonus du plus fort au plus faible.
	std::vector<WMPGBonus> StrongestFirst(const std::map<WMPGBonus, double>& gains)
		{
		std::vector<std::pair<WMPGBonus, double>> sorted(gains.begin(), gains.end());
		std::stable_sort(sorted.begin(), sorted.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
		std::vector<WMPGBonus> order;
		for (const auto& [bonus, gain] : sorted) order.push_back(bonus);
		return order;
		}

	// Retire des compos d'une equipe ses bonus des dernieres journees d'abord : quantity par bonus.
	void RemoveBonuses(WMPGLeagueLineups& lineups, const std::string& team, std::map<WMPGBonus, int> quantity)
		{
		for (auto week = lineups.rbegin(); week != lineups.rend(); ++week)
			if (const auto it = week->second.find(team); it != week->second.end())
				if (const auto left = quantity.find(it->second.bonus); left != quantity.end() && left->second > 0)
					{
					--left->second;
					it->second.bonus = WMPGBonus::None;
					it->second.bonusTarget.clear();
					}
		}

	// Bonus prevus en saison reguliere, de la derniere journee a la premiere. Le 4-2-4 est lie a sa formation : jamais garde.
	std::vector<WMPGBonus> PlannedBonuses(const WMPGLeagueLineups& lineups, const std::string& team)
		{
		std::vector<WMPGBonus> planned;
		for (auto week = lineups.rbegin(); week != lineups.rend(); ++week)
			if (const auto it = week->second.find(team); it != week->second.end()
				&& it->second.bonus != WMPGBonus::None && it->second.bonus != WMPGBonus::FourStrikers)
				planned.push_back(it->second.bonus);
		return planned;
		}
	}

WMPGPlayoffBonusPlan WMPGLineupOptimizer::ChoosePlayoffBonuses(const WMPGLeagueAnalysisInput& input, const WMPGLeagueLineups& lineups) const
	{
	WMPGPlayoffBonusPlan plan;
	const WMPGMatchDay& day = input.day;
	const PlayoffBonusSettings settings = GetPlayoffBonusSettings();
	const int rounds = input.dataSet.league.playoffGameweeks;
	const WMPGCoachTeam* mine = day.FindTeam(day.myTeamId);
	if (!settings.enabled || day.tournament || rounds <= 0 || lineups.empty() || !mine) return plan;

	// Bonus prevus en saison reguliere (candidats a la reserve) et bonus qu'aucune journee ne merite (gardes de toute facon).
	std::map<WMPGBonus, int> planned, spare;
	for (const WMPGBonus bonus : PlannedBonuses(lineups, day.myTeamId)) ++planned[bonus];
	for (const auto& [bonus, stock] : day.availableBonuses.empty() ? mine->bonuses : day.availableBonuses)
		if (bonus != WMPGBonus::None && bonus != WMPGBonus::FourStrikers)
			if (const auto it = planned.find(bonus); stock > (it == planned.end() ? 0 : it->second))
				spare[bonus] = stock - (it == planned.end() ? 0 : it->second);
	if (planned.empty() && spare.empty()) return plan;

	// Toutes les combinaisons de bonus prevus, un par tour de playoffs au plus.
	std::vector<std::map<WMPGBonus, int>> reserves{ {} };
	auto size = [](const std::map<WMPGBonus, int>& bonuses) { int sum = 0; for (const auto& [b, q] : bonuses) sum += q; return sum; };
	for (const auto& [bonus, count] : planned)
		for (std::size_t i = 0, known = reserves.size(); i < known; ++i)
			for (int quantity = 1; quantity <= count && size(reserves[i]) + quantity <= rounds; ++quantity)
				{
				auto next = reserves[i];
				next[bonus] = quantity;
				reserves.push_back(std::move(next));
				}

	// Second cas : chaque rival garde aussi ses deux derniers bonus prevus.
	WMPGLeagueLineups cautious = lineups;
	for (const auto& [id, team] : day.teams)
		if (id != day.myTeamId)
			{
			std::map<WMPGBonus, int> last;
			const std::vector<WMPGBonus> bonuses = PlannedBonuses(lineups, id);
			for (std::size_t i = 0; i < bonuses.size() && i < static_cast<std::size_t>(std::min(2, rounds)); ++i) ++last[bonuses[i]];
			RemoveBonuses(cautious, id, last);
			}

	WMPGLeagueAnalysisInput season = input;
	season.draws = settings.draws;
	season.strength = false;
	season.progress = nullptr;
	season.progressTotal = nullptr;
	if (input.progressTotal) *input.progressTotal += static_cast<int>(2 * reserves.size());

	std::map<int, WMPGPlayoffBonusPlan::Option> best;   // Par nombre de bonus retires de la saison reguliere.
	for (const auto& reserve : reserves)
		{
		WMPGPlayoffBonusPlan::Option option;
		option.keep = spare;
		for (const auto& [bonus, quantity] : reserve) option.keep[bonus] += quantity;
		option.extra = size(reserve);
		for (const bool rivalsKeep : { false, true })
			{
			WMPGLeagueLineups variant = rivalsKeep ? cautious : lineups;
			RemoveBonuses(variant, day.myTeamId, reserve);
			const WMPGLeagueAnalysis result = SimulateLeague(season, variant);
			const auto* team = result.valid ? result.FindTeam(day.myTeamId) : nullptr;
			if (!team) return {};
			(rivalsKeep ? option.championRivalsKeep : option.champion) = team->champion;
			if (!rivalsKeep)
				{
				option.points = team->expectedPoints;
				option.playoffs = team->playoffs;
				}
			if (input.progress) ++*input.progress;
			}
		plan.tried.push_back(option);
		const auto [it, added] = best.emplace(option.extra, option);
		if (!added && option.Value() > it->second.Value()) it->second = option;
		}
	for (auto& [extra, option] : best) plan.options.push_back(std::move(option));
	plan.chosen = WMPGChoosePlayoffOption(plan.options, settings.minGain);
	plan.draws = settings.draws;
	plan.valid = true;
	plan.ApplyChoice(input.playoffChoice);
	return plan;
	}

bool WMPGLineupOptimizer::NeedsPlayoffBonusPlan(const WMPGMercatoDataSet& dataSet, const WMPGMatchDay& day) const
	{
	const WMPGCoachTeam* mine = day.FindTeam(day.myTeamId);
	auto hasBonus = [](const std::map<WMPGBonus, int>& bonuses)
		{ return std::any_of(bonuses.begin(), bonuses.end(), [](const auto& entry) { return entry.first != WMPGBonus::None && entry.second > 0; }); };
	return SimulatesLeague() && GetPlayoffBonusSettings().enabled && !day.tournament && !day.schedule.empty() && mine
		&& dataSet.league.playoffGameweeks > 0 && day.RemainingGameweeks() > dataSet.league.playoffGameweeks
		&& hasBonus(day.availableBonuses.empty() ? mine->bonuses : day.availableBonuses);
	}

WMPGPlayoffBonusPlan WMPGLineupOptimizer::PlanPlayoffBonuses(const WMPGLeagueAnalysisInput& input) const
	{
	if (!NeedsPlayoffBonusPlan(input.dataSet, input.day)) return {};   // Rien a decider : pas de calcul long.
	std::map<WMPGBonus, double> gains;
	const WMPGLeagueLineups lineups = PrepareLineups(input, nullptr, &gains);
	WMPGLeagueAnalysisInput season = input;
	season.playoffBonusOrder = StrongestFirst(gains);
	return ChoosePlayoffBonuses(season, lineups);
	}

WMPGLeagueAnalysis WMPGLineupOptimizer::AnalyzeLeague(const WMPGLeagueAnalysisInput& input) const
	{
	const auto start = std::chrono::steady_clock::now();

	// Pour chaque journee restante de la saison reguliere, la preparation de match complete (Optimize) est
	// lancee pour chaque coach contre son adversaire reel. Les journees s'enchainent : le stock de bonus d'un
	// coach perd les bonus recommandes aux journees precedentes, et la compo precedente de son adversaire est
	// celle qui vient d'etre calculee. Statuts actuels jusqu'a la journee a preparer, tous disponibles ensuite.
	// Les coachs d'une meme journee sont calcules en parallele (Optimize est const).
	std::map<WMPGBonus, double> gains;
	WMPGLeagueLineups lineups = PrepareLineups(input, nullptr, &gains);
	WMPGLeagueAnalysisInput season = input;
	season.playoffBonusOrder = StrongestFirst(gains);

	// Notre equipe garde des bonus pour les playoffs : ses compos sont recalculees sans eux (memes compos adverses).
	const WMPGPlayoffBonusPlan playoffPlan = input.playoffPlan ? *input.playoffPlan : ChoosePlayoffBonuses(season, lineups);
	if (playoffPlan.valid)
		{
		WMPGMatchDay reserved = input.day;
		reserved.playoffReserve = playoffPlan.Chosen().keep;
		const WMPGLeagueAnalysisInput own{ input.dataSet, reserved, input.cancelRequested, input.draws, input.strength, input.threads, input.progress, input.progressTotal };
		for (auto& [gameweek, teams] : PrepareLineups(own, &lineups))
			for (auto& [team, lineup] : teams) lineups[gameweek][team] = lineup;
		}

	if (input.progressTotal && !input.day.schedule.empty())
		{
		const int total = std::max(input.day.totalGameweeks, input.day.schedule.rbegin()->first);
		const int first = lineups.empty() ? total - std::max(0, input.dataSet.league.playoffGameweeks) + 1 : lineups.begin()->first;
		*input.progressTotal += std::max(0, total - first + 1);
		}
	WMPGLeagueAnalysis analysis = SimulateLeague(season, lineups);
	analysis.playoffPlan = playoffPlan;
	if (playoffPlan.valid)
		analysis.messages.push_back(WMPGPlayoffBonusSummary(playoffPlan) + " Seule notre equipe garde des bonus dans le classement affiche ; les rivaux jouent les leurs comme le recommande leur preparation.");
	analysis.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
	return analysis;
	}

std::string WMPGBonusListText(const std::map<WMPGBonus, int>& bonuses)
	{
	std::string text;
	for (const auto& [bonus, quantity] : bonuses)
		if (quantity > 0)
			text += (text.empty() ? "" : ", ") + std::string(WMPGBonusName(bonus)) + (quantity > 1 ? " x" + std::to_string(quantity) : "");
	return text.empty() ? "aucun" : text;
	}

std::string WMPGPlayoffBonusSummary(const WMPGPlayoffBonusPlan& plan)
	{
	if (!plan.valid) return {};
	const auto& chosen = plan.Chosen();
	const auto& none = plan.options.front();
	std::string text = std::string("Bonus a garder pour les playoffs") + (plan.manual ? " (choix manuel) : " : " : ") + WMPGBonusListText(chosen.keep) + ".";
	if (chosen.extra > 0)
		{
		char buffer[200];
		std::snprintf(buffer, sizeof(buffer), " Titre %.0f %% au lieu de %.0f %%, points en saison reguliere %.1f au lieu de %.1f, qualification %.0f %% au lieu de %.0f %%.",
			100 * chosen.Value(), 100 * none.Value(), chosen.points, none.points, 100 * chosen.playoffs, 100 * none.playoffs);
		text += buffer;
		}
	if (plan.manual && chosen.keep != plan.Recommended().keep)
		{
		char buffer[80];
		std::snprintf(buffer, sizeof(buffer), " (titre %.1f %%, contre %.1f %%).", 100 * plan.Recommended().Value(), 100 * chosen.Value());
		text += " Choix du calcul : " + WMPGBonusListText(plan.Recommended().keep) + buffer;
		}
	return text;
	}

std::string WMPGPlayoffBonusDetails(const WMPGPlayoffBonusPlan& plan)
	{
	std::string text;
	for (std::size_t i = 0; i < plan.options.size(); ++i)
		{
		const auto& option = plan.options[i];
		char buffer[200];
		std::snprintf(buffer, sizeof(buffer), " : titre %.1f %% (%.1f %% si les rivaux gardent aussi des bonus), %.1f pts, qualification %.0f %%",
			100 * option.champion, 100 * option.championRivalsKeep, option.points, 100 * option.playoffs);
		text += (i ? "\n" : "") + std::string(i == plan.chosen ? "> " : "   ") + "Garder " + WMPGBonusListText(option.keep) + buffer;
		}
	return text;
	}


// --- Prediction d'un match en cours ----------------------------------------------------

namespace
	{
	// Part du match reel restant a jouer d'apres la minute affichee par MPG ("67'", "90' +5").
	// Minute inconnue (mi-temps, texte vide) : la moitie.
	double RemainingFraction(const std::string& matchTime)
		{
		std::size_t i = 0;
		while (i < matchTime.size() && !std::isdigit(static_cast<unsigned char>(matchTime[i]))) ++i;
		if (i == matchTime.size()) return 0.5;
		const int minute = std::atoi(matchTime.c_str() + i);
		return std::clamp((90.0 - minute) / 90.0, 0.0, 1.0);
		}
	}

// Scenarios figes (PrepareLive), dans lesquels chaque prestation est remplacee par ce qu'on sait deja :
//   - n'a pas joue : sans note ;
//   - note dans un match reel termine : note et buts reels tels quels ;
//   - note dans un match reel en cours : note provisoire et buts deja marques, plus des buts
//     supplementaires ~ Poisson(buts attendus x part du match restante), chacun ajoutant ratingPerGoal
//     a la note, et un ecart de note residualDeviation x racine(part restante) ;
//   - pas encore de note, match reel en cours : il n'est pas (encore) sur le terrain, il joue avec la
//     probabilite prevue x part restante ; buts deja marques eventuels gardes ;
//   - match reel a venir : tirage du scenario.
// Les feuilles (remplacements, bonus) restent celles du match : le moteur MPG fait le reste.
WMPGMatch WMPGEstimatedLiveMatch(const WMPGMatch& source, const WMPGLivePrediction& prediction)
	{
	WMPGMatch estimated = source;
	const std::size_t count = source.players.size();
	if (!prediction.valid || prediction.realRating.size() != count || prediction.playProbability.size() != count)
		return estimated;
	for (std::size_t i = 0; i < count; ++i)
		{
		WMPGMatchPlayer& player = estimated.players[i];
		if (player.state != WMPGPerformanceState::Pending) continue;
		if (prediction.playProbability[i] >= 0.5 && prediction.realRating[i] >= 0.0)
			{
			player.state = WMPGPerformanceState::Played;
			player.rating = prediction.realRating[i];
			}
		else if (player.goals == 0)
			player.state = WMPGPerformanceState::DidNotPlay;
		}
	return estimated;
	}

WMPGLivePrediction WMPGLineupOptimizer::PredictLive(const WMPGLiveForecast& live, const WMPGMatch& source, const std::atomic<bool>* cancelRequested)
	{
	WMPGLivePrediction prediction;
	prediction.message = live.message;
	if (live.ratings.empty()) return prediction;

	const std::size_t count = source.players.size();
	std::vector<int> column(count, -1);         // Joueur du match -> colonne des previsions (-1 : inconnu).
	std::vector<double> remaining(count, 1.0);
	for (std::size_t i = 0; i < count; ++i)
		{
		const auto it = live.index.find(source.players[i].id);
		if (it != live.index.end()) column[i] = it->second;
		if (source.players[i].matchLive) remaining[i] = RemainingFraction(source.players[i].matchTime);
		}

	std::mt19937 rng(live.seed);
	std::uniform_real_distribution<double> uniform;
	std::normal_distribution<double> normal;
	auto extraGoals = [&](std::size_t i) -> int
		{
		if (column[i] < 0) return 0;
		const WMPGLineupForecast& f = live.forecasts[column[i]];
		const double rate = f.position == WMPGPlayerPosition::Goalkeeper ? 0.0 : f.goalRate * remaining[i];
		return rate > 0.0 ? std::poisson_distribution<int>(rate)(rng) : 0;
		};

	const WMPGMatchEngine engine;
	WMPGMatch match = source;
	std::map<std::pair<int, int>, int> scores;
	for (auto& side : prediction.players) side.assign(count, { 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0 });   // Sommes (notes a 0, pas -1).
	prediction.playProbability.assign(count, 0.0);
	prediction.realRating.assign(count, 0.0);
	std::array<std::vector<std::map<int, int>>, 2> slotCounts;     // [equipe][case] : occupant -> simulations.

	for (std::size_t s = 0; s < live.ratings.size(); ++s)
		{
		if (cancelRequested && cancelRequested->load()) return {};
		const std::vector<float>& ratings = live.ratings[s];
		const std::vector<int>& goals = live.goals[s];

		for (std::size_t i = 0; i < count; ++i)
			{
			const WMPGMatchPlayer& known = source.players[i];
			WMPGMatchPlayer& player = match.players[i];
			player = known;
			if (known.state == WMPGPerformanceState::DidNotPlay) continue;

			const double deviation = column[i] >= 0 ? live.forecasts[column[i]].residualDeviation : 1.0;
			if (known.state == WMPGPerformanceState::Played)
				{
				if (!known.matchLive) continue;     // Note definitive.
				const int extra = extraGoals(i);
				player.goals = known.goals + extra;
				player.rating = std::clamp(std::round(2.0 * (known.rating + extra * live.ratingPerGoal
					+ normal(rng) * deviation * std::sqrt(remaining[i]))) / 2.0, 1.0, 10.0);
				continue;
				}

			// En attente : tirage du scenario.
			const bool drawnPlays = column[i] >= 0 && ratings[column[i]] >= 0.0f;
			bool plays = drawnPlays;
			if (known.matchLive && plays) plays = uniform(rng) < remaining[i];
			if (known.goals > 0) plays = true;      // Buteur deja connu, note pas encore publiee.
			if (!plays)
				{
				player.state = WMPGPerformanceState::DidNotPlay;
				player.rating = 0.0;
				player.goals = 0;
				continue;
				}
			const double drawn = drawnPlays ? ratings[column[i]] : (column[i] >= 0 ? live.forecasts[column[i]].meanRating : 5.0);
			const int drawnGoals = drawnPlays ? goals[column[i]] : 0;
			const int total = known.matchLive || known.goals > 0 ? known.goals + extraGoals(i) : drawnGoals;
			player.state = WMPGPerformanceState::Played;
			player.goals = total;
			player.rating = std::clamp(std::round(2.0 * (drawn + (total - drawnGoals) * live.ratingPerGoal)) / 2.0, 1.0, 10.0);
			}

		// Prestation reelle simulee, avant la compo : la meme pour les deux equipes.
		for (std::size_t i = 0; i < count; ++i)
			if (match.players[i].state == WMPGPerformanceState::Played)
				{
				prediction.playProbability[i] += 1.0;
				prediction.realRating[i] += match.players[i].rating;
				}
		const WMPGMatchResult result = engine.Play(match, false);
		scores[{ result.home.score, result.away.score }]++;
		prediction.homeGoals += result.home.score;
		prediction.awayGoals += result.away.score;
		prediction.homeMpgGoals += result.home.mpgGoals;
		prediction.awayMpgGoals += result.away.mpgGoals;
		prediction.homeRealGoals += result.home.realGoals;
		prediction.awayRealGoals += result.away.realGoals;
		if (result.home.score > result.away.score) prediction.homeWin += 1.0;
		else if (result.home.score < result.away.score) prediction.awayWin += 1.0;
		else prediction.draw += 1.0;

		for (int side = 0; side < 2; ++side)
			{
			const auto& lineup = (side == 0 ? result.home : result.away).lineup;
			if (slotCounts[side].size() < lineup.size()) slotCounts[side].resize(lineup.size());
			for (std::size_t slot = 0; slot < lineup.size(); ++slot)
				slotCounts[side][slot][lineup[slot].player >= 0 ? lineup[slot].player : -1]++;
			}
		for (int side = 0; side < 2; ++side)
			for (const WMPGLineupEntry& entry : (side == 0 ? result.home : result.away).lineup)
				if (entry.player >= 0)
					{
					WMPGLivePrediction::PlayerEstimate& estimate = prediction.players[side][entry.player];
					if (entry.mpgGoal && !entry.mpgGoalCanceled) estimate.mpgGoal += 1.0;
					estimate.realGoals += entry.goals;
					if (entry.goals > 0) estimate.goal += 1.0;
					estimate.onPitch += 1.0;
					estimate.rating += entry.rating;
					estimate.finalRating += entry.finalRating;
					if (entry.origin == WMPGLineupOrigin::TacticalSub && entry.replaced >= 0)
						prediction.players[side][entry.replaced].tacticalOut += 1.0;
					}
		}

	for (std::size_t i = 0; i < count; ++i)
		{
		const double played = prediction.playProbability[i];
		prediction.realRating[i] = played > 0.0 ? prediction.realRating[i] / played : -1.0;
		prediction.playProbability[i] = played / static_cast<double>(live.ratings.size());
		}

	const double n = static_cast<double>(live.ratings.size());
	prediction.simulations = static_cast<int>(live.ratings.size());
	prediction.homeWin /= n;
	prediction.draw /= n;
	prediction.awayWin /= n;
	prediction.homeGoals /= n;
	prediction.awayGoals /= n;
	prediction.homeMpgGoals /= n;
	prediction.awayMpgGoals /= n;
	prediction.homeRealGoals /= n;
	prediction.awayRealGoals /= n;
	for (auto& side : prediction.players)
		for (WMPGLivePrediction::PlayerEstimate& estimate : side)
			{
			const double onPitch = estimate.onPitch;
			estimate.rating = onPitch > 0.0 ? estimate.rating / onPitch : -1.0;
			estimate.finalRating = onPitch > 0.0 ? estimate.finalRating / onPitch : -1.0;
			estimate.onPitch /= n;
			estimate.mpgGoal /= n;
			estimate.goal /= n;
			estimate.realGoals /= n;
			estimate.tacticalOut /= n;
			}

	for (int side = 0; side < 2; ++side)
		for (const auto& counts : slotCounts[side])
			{
			std::vector<WMPGLivePrediction::SlotOutcome> outcomes;
			for (const auto& [player, hits] : counts) outcomes.push_back({ player, hits / n });
			std::sort(outcomes.begin(), outcomes.end(), [](const auto& a, const auto& b) { return a.probability > b.probability; });
			prediction.slots[side].push_back(std::move(outcomes));
			}

	for (const auto& [score, hits] : scores)
		prediction.scores.push_back({ score.first, score.second, hits / n });
	std::sort(prediction.scores.begin(), prediction.scores.end(),
		[](const WMPGLivePrediction::Score& a, const WMPGLivePrediction::Score& b) { return a.probability > b.probability; });
	if (prediction.scores.size() > 6) prediction.scores.resize(6);

	prediction.valid = true;
	return prediction;
	}

std::optional<long long> WMPGKickoffMinutes(const std::string& date)
	{
	std::tm time{};
	if (sscanf_s(date.c_str(), "%d-%d-%dT%d:%d", &time.tm_year, &time.tm_mon, &time.tm_mday, &time.tm_hour, &time.tm_min) != 5)
		return std::nullopt;
	time.tm_year -= 1900;
	time.tm_mon -= 1;
	const std::time_t seconds = _mkgmtime(&time);
	if (seconds < 0) return std::nullopt;
	return static_cast<long long>(seconds) / 60;
	}

std::string WMPGKickoffText(const std::string& date)
	{
	const auto minutes = WMPGKickoffMinutes(date);
	if (!minutes) return "?";
	const std::time_t seconds = static_cast<std::time_t>(*minutes * 60);
	std::tm local{};
	if (localtime_s(&local, &seconds) != 0) return "?";
	static const char* const DAYS[] = { "dim.", "lun.", "mar.", "mer.", "jeu.", "ven.", "sam." };
	char buffer[32];
	std::snprintf(buffer, sizeof(buffer), "%s %02d/%02d %dh%02d", DAYS[local.tm_wday], local.tm_mday, local.tm_mon + 1, local.tm_hour, local.tm_min);
	return buffer;
	}
