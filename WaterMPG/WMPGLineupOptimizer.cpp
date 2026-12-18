#include "WMPGLineupOptimizer.h"

#include <algorithm>
#include <atomic>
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
WMPGLeagueAnalysis WMPGLineupOptimizer::AnalyzeLeague(const WMPGLeagueAnalysisInput& input) const
	{
	// Pour chaque journee restante de la saison reguliere, la preparation de match complete (Optimize) est
	// lancee pour chaque coach contre son adversaire reel. Les journees s'enchainent : le stock de bonus d'un
	// coach perd les bonus recommandes aux journees precedentes, et la compo precedente de son adversaire est
	// celle qui vient d'etre calculee. Statuts actuels jusqu'a la journee a preparer, tous disponibles ensuite.
	// Les coachs d'une meme journee sont calcules en parallele (Optimize est const).
	const auto start = std::chrono::steady_clock::now();
	if (!SimulatesLeague())
		{
		WMPGLeagueAnalysis analysis;
		analysis.messages.push_back("Cet optimiseur de compo ne sait pas simuler une saison : pas d'analyse de ligue.");
		return analysis;
		}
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

		// Taches de chaque journee, et progression (compos a calculer + journees a simuler).
		int jobCount = 0;
		for (int w = first; w <= regular; ++w)
			if (const auto it = day.schedule.find(w); it != day.schedule.end())
				for (const auto& g : it->second)
					if (g.homeScore < 0 || g.awayScore < 0) jobCount += 2;
		if (input.progressTotal) input.progressTotal->store(jobCount + std::max(0, total - first + 1));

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
					if (!day.FindTeam(job.team)) continue;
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
				context.savedLineup.reset();
				context.opponentKnownLineup.reset();
				context.liveMatch.reset();
				context.opponentPreviousLineup.reset();
				if (opposing)
					{
					if (opposing->lineup) context.opponentPreviousLineup = opposing->lineup;
					}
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
			const WMPGLineupPlan plan = Optimize(lineupInput);
			if (plan.valid) job.lineup = plan.lineup;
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
			{
			WMPGLeagueAnalysis result;
			result.messages.push_back("Analyse annulee.");
			return result;
			}
		for (const Job& job : jobs)
			if (job.lineup) optimized[job.gameweek][job.team] = *job.lineup;
		}

	WMPGLeagueAnalysis analysis = SimulateLeague(input, optimized);
	analysis.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
	return analysis;
	}

