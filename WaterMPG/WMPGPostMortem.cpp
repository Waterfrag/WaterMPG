// Post mortem : chargement des journees terminees d'une ligue ou d'un tournoi (WMPGLoadPostMortem),
// compo que l'optimiseur aurait recommandee la veille (WMPGRecommendPostMortem) et analyse d'une
// journee (WMPGAnalysePostMortem) : compo reelle, compo de l'optimiseur et compo optimale a posteriori
// de chaque formation, rejouees par le moteur de match avec les notes reelles contre la compo finale
// de l'adversaire reel, puis contre celle de chaque coach de la journee. Lecture seule.

#include "WMPGPostMortem.h"

#include "WMPGCache.h"
#include "WMPGClient.h"
#include "WMPGCorrections.h"
#include "WMPGMatchDay.h"
#include "WMPGMercatoData.h"
#include "WMPGMonteCarloLineupOptimizer.h"

#include <WUJson.h>

#include <algorithm>
#include <array>
#include <cstdlib>
#include <cmath>
#include <chrono>
#include <cstdint>
#include <future>
#include <thread>
#include <optional>
#include <set>
#include <stdexcept>

namespace
	{
	constexpr long long MINUTE = 60;
	constexpr long long HOUR = 60 * MINUTE;
	constexpr long long DAY = 24 * HOUR;
	constexpr long long ANY_AGE = -1;

	int ToInt(const Water::WUJson& json, int defaultValue = 0)
		{
		if (json.IsNumber()) return static_cast<int>(std::lround(json.GetNumber()));
		if (json.IsString())
			{
			try { return std::stoi(json.GetString()); }
			catch (...) { return defaultValue; }
			}
		return defaultValue;
		}

	std::string ToString(const Water::WUJson& json)
		{
		if (json.IsString()) return json.GetString();
		if (json.IsNumber()) return std::to_string(static_cast<long long>(std::llround(json.GetNumber())));
		return {};
		}

	WMPGPlayerPosition ToPosition(int position)
		{
		switch (position)
			{
			case 2: return WMPGPlayerPosition::Defender;
			case 3: return WMPGPlayerPosition::Midfielder;
			case 4: return WMPGPlayerPosition::Forward;
			default: return WMPGPlayerPosition::Goalkeeper;
			}
		}

	bool StartsWith(const std::string& value, const char* prefix)
		{
		return value.rfind(prefix, 0) == 0;
		}

	std::string Trim(const std::string& value)
		{
		const auto first = value.find_first_not_of(" \t\r\n");
		if (first == std::string::npos) return {};
		const auto last = value.find_last_not_of(" \t\r\n");
		return value.substr(first, last - first + 1);
		}

	// Lecture via le cache partage avec le chargement principal (memes cles). Get : cache s'il a
	// moins de maxAgeSeconds (0 : toujours le reseau), sinon requete ; en cas d'echec, cache perime
	// (avertissement), sinon exception (required) ou avertissement et nullopt.
	class Fetcher
		{
		public:
			Fetcher(const WMPGClient& client, const WMPGCache& cache, std::vector<std::string>& warnings)
				: m_client(client), m_cache(cache), m_warnings(warnings) {}

			std::optional<Water::WUJson> Get(const std::string& path, bool authenticated, long long maxAgeSeconds, bool required) const
				{
				const std::string key = std::string(authenticated ? "auth" : "public") + path;

				if (maxAgeSeconds != 0)
					if (auto cached = Cached(key, maxAgeSeconds))
						return cached;

				std::string error;
				try
					{
					const std::string content = authenticated ? m_client.GetAuthenticated(path) : m_client.GetPublic(path);
					if (auto json = Parse(content))
						{
						m_cache.Put(key, content);
						return json;
						}
					error = "reponse JSON invalide pour " + path;
					}
				catch (const std::exception& exception)
					{
					error = exception.what();
					}

				if (auto stale = Cached(key, ANY_AGE))
					{
					m_warnings.push_back("Cache perime utilise pour " + path + " : " + error);
					return stale;
					}

				if (required)
					throw std::runtime_error(error);

				m_warnings.push_back(error);
				return std::nullopt;
				}

			// Cache seul, quel que soit son age.
			std::optional<Water::WUJson> CachedOnly(const std::string& path, bool authenticated) const
				{
				return Cached(std::string(authenticated ? "auth" : "public") + path, ANY_AGE);
				}

		private:
			static std::optional<Water::WUJson> Parse(const std::string& content)
				{
				try { return Water::WUJson::Parse(content); }
				catch (...) { return std::nullopt; }
				}

			std::optional<Water::WUJson> Cached(const std::string& key, long long maxAgeSeconds) const
				{
				if (const auto content = m_cache.Get(key, maxAgeSeconds))
					return Parse(*content);
				return std::nullopt;
				}

			const WMPGClient& m_client;
			const WMPGCache& m_cache;
			std::vector<std::string>& m_warnings;
		};

	struct PoolPlayer
		{
		std::string name;
		std::string clubId;
		WMPGPlayerPosition position = WMPGPlayerPosition::Goalkeeper;
		};

	std::map<std::string, PoolPlayer> LoadPool(const Fetcher& fetcher, int championshipId)
		{
		std::map<std::string, PoolPlayer> pool;
		const auto json = fetcher.Get("/championship-players-pool/" + std::to_string(championshipId), false, DAY, false);
		if (!json) return pool;

		const Water::WUJson players = json->Get("poolPlayers");
		if (!players.IsArray()) return pool;

		for (const Water::WUJson& entry : players.GetArray())
			{
			PoolPlayer player;
			player.name = ToString(entry.Get("lastName"));
			if (player.name.empty()) player.name = ToString(entry.Get("firstName"));
			player.clubId = ToString(entry.Get("clubId"));
			player.position = ToPosition(ToInt(entry.Get("position"), 1));
			pool[ToString(entry.Get("id"))] = player;
			}
		return pool;
		}

	bool IsFinished(const Water::WUJson& match)
		{
		return ToInt(match.Get("status")) == static_cast<int>(WMPGDivisionMatchStatus::Finished);
		}

	// --- Ligue ---------------------------------------------------------------------------

	void LoadLeague(const Fetcher& fetcher, const std::string& code, const WMPGPostMortemSource& source, WMPGPostMortemData& data,
		const WMPGPostMortemProgress& progress, const std::atomic<bool>& cancel)
		{
		std::string divisionId;
		std::string leagueId;

		if (StartsWith(code, "mpg_division_"))
			divisionId = code;
		else
			{
			leagueId = StartsWith(code, "mpg_league_") ? code : "mpg_league_" + code;
			const auto league = fetcher.Get("/league/" + leagueId, true, HOUR, true);

			data.name = ToString(league->Get("name"));
			const std::string number = ToString(league->Get("currentUserDivisionNumber"));
			if (!number.empty()) divisionId = ToString(league->Get("divisions").Get(number).Get("divisionId"));

			const Water::WUJson divisions = league->Get("divisionsIds");
			if (divisionId.empty() && divisions.IsArray() && divisions.Size() > 0)
				divisionId = ToString(divisions.Get(static_cast<size_t>(0)));

			if (divisionId.empty())
				throw std::runtime_error("Aucune division trouvee pour la ligue " + leagueId + ".");
			}

		const auto division = fetcher.Get("/division/" + divisionId, true, HOUR, true);
		if (leagueId.empty())
			{
			leagueId = ToString(division->Get("leagueId"));
			if (!leagueId.empty())
				if (const auto league = fetcher.Get("/league/" + leagueId, true, DAY, false))
					data.name = ToString(league->Get("name"));
			}

		data.competitionId = leagueId;
		data.divisionId = divisionId;
		if (data.name.empty()) data.name = divisionId;

		const Water::WUJson settings = division->Get("gameSettings");
		data.championshipId = ToInt(settings.Get("championshipId"));
		data.captainAvailable = settings.Get("captainAvailable").GetBool(true);
		data.tieBreak = settings.Get("isOneWay").GetBool(false) ? WMPGTieBreak::Attacker : WMPGTieBreak::Home;

		const Water::WUJson liveState = division->Get("liveState");
		data.seasonLength = ToInt(liveState.Get("totalGameWeeksWithPlayoffs"),ToInt(liveState.Get("totalGameWeeks")));
		const auto rules = settings.Get("bonusesRules");
		for (const auto& key : rules.GetKeys())
			if (auto bonus = WMPGBonusFromApiName(key); bonus != WMPGBonus::None)
				data.initialBonuses[bonus] = ToInt(rules.Get(key));
		const int currentGameweek = ToInt(liveState.Get("currentGameWeekWithPlayoffs"), ToInt(liveState.Get("currentGameWeek")));

		// Equipes.
		const Water::WUJson usersTeams = division->Get("usersTeams");
		const std::vector<std::string> users = usersTeams.GetKeys();

		// Noms de toutes les equipes en un appel : /team/{id} repond 422 hors de nos ligues,
		// /teams/division/{id} repond aussi pour une ligue dont on n'est pas membre.
		std::map<std::string, std::pair<std::string, std::string>> divisionTeams;
		if (const auto json = fetcher.Get("/teams/division/" + divisionId, true, DAY, false); json && json->IsArray())
			for (const Water::WUJson& entry : json->GetArray())
				divisionTeams[ToString(entry.Get("id"))] = { ToString(entry.Get("name")), ToString(entry.Get("abbreviation")) };

		for (std::size_t i = 0; i < users.size(); ++i)
			{
			const std::string teamId = ToString(usersTeams.Get(users[i]));
			if (teamId.empty()) continue;

			if (progress) progress("Equipes", 0.05f + 0.05f * static_cast<float>(i) / static_cast<float>(users.size()));

			WMPGPostMortemTeam team;
			team.id = teamId;
			if (const auto known = divisionTeams.find(teamId); known != divisionTeams.end() && !known->second.first.empty())
				{
				team.name = known->second.first;
				team.abbreviation = known->second.second;
				}
			else if (const auto json = fetcher.Get("/team/" + teamId, true, DAY, false))
				{
				team.name = ToString(json->Get("name"));
				team.abbreviation = ToString(json->Get("abbreviation"));
				}
			if (team.name.empty()) team.name = teamId;
			data.teams[teamId] = team;
			}

		// Journees : les matchs termines ne changent plus, le cache suffit.
		for (int gameweek = 1; gameweek <= currentGameweek; ++gameweek)
			{
			if (cancel.load()) return;
			if (progress) progress("Journee " + std::to_string(gameweek), 0.10f + 0.30f * static_cast<float>(gameweek) / static_cast<float>(std::max(1, currentGameweek)));

			const std::string path = "/division/" + divisionId + "/game-week/" + std::to_string(gameweek) + "/matches";

			auto allFinished = [](const Water::WUJson& json)
				{
				const Water::WUJson list = json.Get("divisionMatches");
				if (!list.IsArray() || list.Size() == 0) return false;
				for (const Water::WUJson& match : list.GetArray())
					if (!IsFinished(match)) return false;
				return true;
				};

			std::optional<Water::WUJson> json = fetcher.CachedOnly(path, true);
			if (!json || !allFinished(*json))
				json = fetcher.Get(path, true, 0, false);
			if (!json) continue;

			WMPGPostMortemGameweek entry;
			entry.gameweek = gameweek;

			const Water::WUJson list = json->Get("divisionMatches");
			if (!list.IsArray()) continue;

			for (const Water::WUJson& raw : list.GetArray())
				{
				if (!IsFinished(raw)) continue;

				WMPGDivisionMatch match = WMPGParseDivisionMatch(raw);
				match.match.tieBreak = data.tieBreak;
				if (match.divisionGameweek == 0) match.divisionGameweek = gameweek;
				entry.realGameweek = match.realGameweek;
				if (data.season == 0) data.season = ToInt(raw.Get("championshipSeason"));

				for (const char* side : { "home", "away" })
					{
					const Water::WUJson json = raw.Get(side);
					const std::string teamId = ToString(json.Get("teamId"));
					if (teamId.empty()) continue;
					entry.squads[teamId] = json.Get("assets").GetKeys();
					}

				entry.matches.push_back(std::move(match));
				}

			if (!entry.matches.empty())
				data.gameweeks.push_back(std::move(entry));
			}

		if (!source.myTeamId.empty() && data.teams.contains(source.myTeamId))
			data.myTeamId = source.myTeamId;
		}

	// --- Tournoi ---------------------------------------------------------------------------

	void LoadTournament(const Fetcher& fetcher, const std::string& id, WMPGPostMortemData& data,
		const WMPGPostMortemProgress& progress, const std::atomic<bool>& cancel)
		{
		data.tournament = true;
		data.competitionId = id;
		data.divisionId = id;
		data.tieBreak = WMPGTieBreak::Attacker;

		const auto tournament = fetcher.Get("/tournament/" + id, true, HOUR, true);
		data.name = ToString(tournament->Get("name"));
		if (data.name.empty()) data.name = id;

		const Water::WUJson settings = tournament->Get("gameSettings");
		data.championshipId = ToInt(settings.Get("championshipId"));
		data.captainAvailable = settings.Get("captainAvailable").GetBool(true);
		data.season = ToInt(settings.Get("season"));

		if (const auto team = fetcher.Get("/tournament/" + id + "/team", true, HOUR, false))
			data.myTeamId = ToString(team->Get("id"));

		// Tours successifs de notre equipe jusqu'au premier tour sans match termine (32 au plus) :
		// seul notre match de chaque tour est charge, le "vs tous" de l'analyse s'y reduit a l'adversaire.
		for (int round = 1; round <= 32; ++round)
			{
			if (cancel.load()) return;
			if (progress) progress("Tour " + std::to_string(round), (std::min)(0.40f, 0.10f + 0.03f * static_cast<float>(round)));

			const auto myMatch = fetcher.Get("/tournament/" + id + "/round/" + std::to_string(round) + "/my-match", true, HOUR, false);
			if (!myMatch || !myMatch->Get("id").IsString())
				break;

			const std::string matchId = ToString(myMatch->Get("id"));
			const std::string path = "/tournament-match/" + matchId;

			std::optional<Water::WUJson> json = fetcher.CachedOnly(path, true);
			if (!json || !IsFinished(*json))
				json = fetcher.Get(path, true, 0, false);
			if (!json || !IsFinished(*json))
				break;

			WMPGPostMortemGameweek entry;
			entry.gameweek = round;

			WMPGDivisionMatch match = WMPGParseDivisionMatch(*json);
			match.match.tieBreak = data.tieBreak;
			match.divisionGameweek = round;
			entry.realGameweek = match.realGameweek;
			if (data.season == 0) data.season = ToInt(json->Get("championshipSeason"));

			for (const char* side : { "home", "away" })
				{
				const Water::WUJson sideJson = myMatch->Get(side);
				WMPGPostMortemTeam team;
				team.id = ToString(sideJson.Get("teamId"));
				if (team.id.empty()) continue;
				team.name = ToString(sideJson.Get("username"));
				team.abbreviation = ToString(sideJson.Get("abbreviation"));
				if (team.name.empty()) team.name = team.id;
				data.teams[team.id] = team;
				entry.squads[team.id] = sideJson.Get("squad").GetKeys();
				}

			entry.matches.push_back(std::move(match));
			data.gameweeks.push_back(std::move(entry));
			}
		}

	// --- Prestations des joueurs de l'effectif analyse ---------------------------------------

	// Pour chaque journee et chaque joueur de l'effectif analyse a cette date :
	// 1. joueur present sur une feuille de match MPG de la journee (titulaire ou banc) : prestation
	//    officielle de la feuille (Pending -> DidNotPlay) ;
	// 2. sinon (non aligne) : /championship-player-stats du joueur, match de la journee reelle
	//    (Ligue Super : matchs de la journee LS d'apres le calendrier, tous championnats reels) ;
	//    sans note : DidNotPlay. Poste : celui de la feuille de match la plus proche dans le temps.
	void LoadPerformances(const Fetcher& fetcher, WMPGPostMortemData& data, const WMPGPostMortemProgress& progress, const std::atomic<bool>& cancel)
		{
		const std::string& teamId = data.analysedTeamId;
		const std::map<std::string, PoolPlayer> pool = LoadPool(fetcher, data.championshipId);

		// Ligue Super : correspondance journee de la competition -> matchs reels (calendrier).
		std::map<int, std::set<std::string>> calendarMatches;
		if (data.championshipId == 7)
			if (const auto calendar = fetcher.Get("/championship-calendar/7?season=" + std::to_string(data.season), true, 6 * HOUR, false))
				{
				const Water::WUJson gameweeks = calendar->Get("gameWeeks");
				for (const std::string& key : gameweeks.GetKeys())
					{
					const Water::WUJson gameweek = gameweeks.Get(key);
					const int number = ToInt(gameweek.Get("gameWeekNumber"), std::atoi(key.c_str()));
					const Water::WUJson ids = gameweek.Get("matchesIds");
					if (ids.IsArray())
						for (const Water::WUJson& matchId : ids.GetArray())
							calendarMatches[number].insert(ToString(matchId));
					}
				}

		// Joueurs presents sur une feuille de match : prestation officielle.
		std::map<std::string, std::vector<std::size_t>> missing;     // joueur -> journees (index) sans prestation.
		std::map<std::string, std::map<std::size_t, WMPGPlayerPosition>> sheetPositions;     // joueur -> journee -> poste sur la feuille.

		for (std::size_t g = 0; g < data.gameweeks.size(); ++g)
			{
			WMPGPostMortemGameweek& gameweek = data.gameweeks[g];
			const auto squad = gameweek.squads.find(teamId);
			if (squad == gameweek.squads.end()) continue;

			std::map<std::string, const WMPGMatchPlayer*> onSheets;
			for (const WMPGDivisionMatch& match : gameweek.matches)
				for (const WMPGMatchPlayer& player : match.match.players)
					onSheets[player.id] = &player;

			for (const std::string& id : squad->second)
				{
				if (const auto found = onSheets.find(id); found != onSheets.end())
					{
					// Poste de la feuille : MPG change le poste de certains joueurs en cours de saison.
					WMPGMatchPlayer player = *found->second;
					if (player.state == WMPGPerformanceState::Pending) player.state = WMPGPerformanceState::DidNotPlay;
					gameweek.performances[id] = player;
					sheetPositions[id][g] = player.position;
					}
				else
					missing[id].push_back(g);
				}
			}

		// Autres joueurs : statistiques detaillees du joueur (une requete par joueur, en cache).
		std::size_t done = 0;
		for (const auto& [id, gameweeks] : missing)
			{
			if (cancel.load()) return;
			if (progress) progress("Notes des joueurs non alignes", 0.45f + 0.5f * static_cast<float>(done++) / static_cast<float>(missing.size()));

			WMPGMatchPlayer base;
			base.id = id;
			base.state = WMPGPerformanceState::DidNotPlay;
			if (const auto info = pool.find(id); info != pool.end())
				{
				base.name = info->second.name;
				base.clubId = info->second.clubId;
				base.position = info->second.position;
				}

			const auto stats = fetcher.Get("/championship-player-stats/" + id + "/" + std::to_string(data.season), false, 6 * HOUR, false);
			if (stats && base.name.empty())
				base.position = ToPosition(ToInt(stats->Get("position"), 1));
			if (base.name.empty()) base.name = id.substr(id.rfind('_') + 1);

			for (const std::size_t g : gameweeks)
				{
				WMPGPostMortemGameweek& gameweek = data.gameweeks[g];
				WMPGMatchPlayer player = base;

				// Poste de la feuille de match la plus proche (le pool donne le poste actuel).
				if (const auto positions = sheetPositions.find(id); positions != sheetPositions.end())
					{
					std::size_t distance = SIZE_MAX;
					for (const auto& [other, position] : positions->second)
						{
						const std::size_t gap = other > g ? other - g : g - other;
						if (gap < distance) { distance = gap; player.position = position; }
						}
					}

				if (stats)
					{
					const auto calendar = calendarMatches.find(gameweek.realGameweek);
					const Water::WUJson championships = stats->Get("championships");

					for (const std::string& championship : championships.GetKeys())
						{
						// Hors Ligue Super : seul le championnat de la competition compte.
						if (calendar == calendarMatches.end() && championship != std::to_string(data.championshipId))
							continue;

						const Water::WUJson matches = championships.Get(championship).Get("total").Get("matches");
						if (!matches.IsArray()) continue;

						for (const Water::WUJson& match : matches.GetArray())
							{
							const bool sameMatch = calendar != calendarMatches.end()
								? calendar->second.contains(ToString(match.Get("matchId")))
								: ToInt(match.Get("gameWeekNumber")) == gameweek.realGameweek;
							if (!sameMatch) continue;

							const Water::WUJson performance = match.Get("playerPerformance");
							if (performance.Get("rating").IsNumber())
								{
								player.state = WMPGPerformanceState::Played;
								player.rating = performance.Get("rating").GetNumber();
								player.goals = ToInt(performance.Get("goals"));
								player.ownGoals = ToInt(performance.Get("ownGoals"));
								}
							}
						}
					}

				gameweek.performances[id] = player;
				}
			}
		}

	// --- Analyse ---------------------------------------------------------------------------

	// Copie d'un joueur (et de la feuille qui le reference) d'un match a un autre : les index changent.
	// tag distingue les titulaires fictifs "absent_..." des deux equipes, qui ont les memes ids.
	int CopyPlayer(WMPGMatch& target, const WMPGMatch& source, int index, const std::string& tag)
		{
		if (index < 0 || index >= static_cast<int>(source.players.size())) return -1;

		WMPGMatchPlayer player = source.players[index];
		if (StartsWith(player.id, "absent_")) player.id = tag + player.id;     // Titulaires fictifs de WMPGFinalLineupMatch.
		return target.AddPlayer(player);
		}

	WMPGTeamSheet CopySheet(WMPGMatch& target, const WMPGMatch& source, const WMPGTeamSheet& sheet, const std::string& tag)
		{
		WMPGTeamSheet copy = sheet;
		auto copy1 = [&](int index) { return CopyPlayer(target, source, index, tag); };

		for (int& starter : copy.starters) starter = copy1(starter);
		for (int& player : copy.bench) player = copy1(player);
		copy.captain = copy1(copy.captain);
		copy.bonusTarget = copy1(copy.bonusTarget);
		for (WMPGTacticalSub& sub : copy.tacticalSubs) { sub.starter = copy1(sub.starter); sub.sub = copy1(sub.sub); }
		for (WMPGLiveSub& sub : copy.liveSubs) { sub.sub = copy1(sub.sub); sub.subOff = copy1(sub.subOff); }
		return copy;
		}

	WMPGPostMortemScore Score(const WMPGMatchResult& result, bool home)
		{
		const WMPGTeamResult& ours = home ? result.home : result.away;
		const WMPGTeamResult& theirs = home ? result.away : result.home;

		WMPGPostMortemScore score;
		score.goalsFor = ours.score;
		score.goalsAgainst = theirs.score;
		score.points = result.Points(home);
		score.average = ours.average;
		return score;
		}

	// Meilleure compo : differentiel de buts, puis moyenne d'equipe, puis buts marques.
	bool Better(const WMPGPostMortemScore& a, const WMPGPostMortemScore& b)
		{
		const int diffA = a.goalsFor - a.goalsAgainst;
		const int diffB = b.goalsFor - b.goalsAgainst;
		if (diffA != diffB) return diffA > diffB;
		if (std::abs(a.average - b.average) > 1e-9) return a.average > b.average;
		return a.goalsFor > b.goalsFor;
		}

	struct Candidate
		{
		int index = -1;
		double rating = 0.0;
		int goals = 0;
		int ownGoals = 0;
		};

	// Un joueur domine par au moins k joueurs de sa ligne (note, buts >=, CSC <=) n'est jamais
	// indispensable a la meilleure compo : on l'ecarte. Ex aequo parfaits : seul le premier domine
	// l'autre (j < i), pour ne pas ecarter les deux. Resultat trie par buts puis note (le garde-fou
	// de combinaisons retire les derniers).
	std::vector<Candidate> Prune(std::vector<Candidate> candidates, int needed)
		{
		std::vector<Candidate> kept;
		for (std::size_t i = 0; i < candidates.size(); ++i)
			{
			int dominators = 0;
			for (std::size_t j = 0; j < candidates.size(); ++j)
				{
				if (i == j) continue;
				const Candidate& a = candidates[j];
				const Candidate& b = candidates[i];
				if (a.rating < b.rating || a.goals < b.goals || a.ownGoals > b.ownGoals) continue;
				const bool equal = a.rating == b.rating && a.goals == b.goals && a.ownGoals == b.ownGoals;
				if (!equal || j < i) dominators++;
				}
			if (dominators < needed) kept.push_back(candidates[i]);
			}

		std::sort(kept.begin(), kept.end(), [](const Candidate& a, const Candidate& b)
			{
			if (a.goals != b.goals) return a.goals > b.goals;
			return a.rating > b.rating;
			});
		return kept;
		}

	double Binomial(int n, int k)
		{
		if (k < 0 || k > n) return 1.0;     // Ligne incomplete : une seule facon (tous + Rotaldos).
		double value = 1.0;
		for (int i = 1; i <= k; ++i) value = value * (n - k + i) / i;
		return value;
		}

	// Toutes les facons de choisir 'needed' candidats (index dans le match) ; s'il n'y en a pas assez,
	// une seule : tous, completes par des Rotaldos (-1).
	void Combinations(const std::vector<Candidate>& candidates, int needed, std::vector<std::vector<int>>& output)
		{
		const int n = static_cast<int>(candidates.size());
		if (n <= needed)
			{
			std::vector<int> all;
			for (const Candidate& candidate : candidates) all.push_back(candidate.index);
			while (static_cast<int>(all.size()) < needed) all.push_back(-1);     // Rotaldo.
			output.push_back(all);
			return;
			}

		std::vector<int> pick(needed);
		for (int i = 0; i < needed; ++i) pick[i] = i;

		while (true)
			{
			std::vector<int> combination;
			for (const int i : pick) combination.push_back(candidates[i].index);
			output.push_back(combination);

			int i = needed - 1;
			while (i >= 0 && pick[i] == n - needed + i) --i;
			if (i < 0) break;
			pick[i]++;
			for (int j = i + 1; j < needed; ++j) pick[j] = pick[j - 1] + 1;
			}
		}
	}

const WMPGDivisionMatch* WMPGPostMortemGameweek::FindMatch(const std::string& teamId) const
	{
	for (const WMPGDivisionMatch& match : matches)
		if (match.match.home.teamId == teamId || match.match.away.teamId == teamId)
			return &match;
	return nullptr;
	}

std::string WMPGPostMortemData::TeamName(const std::string& teamId) const
	{
	const auto team = teams.find(teamId);
	return team != teams.end() ? team->second.name : teamId;
	}

std::string WMPGPostMortemData::TeamShortName(const std::string& teamId) const
	{
	const auto team = teams.find(teamId);
	if (team == teams.end()) return teamId;
	return team->second.abbreviation.empty() ? team->second.name : team->second.abbreviation;
	}

WMPGPostMortemData WMPGLoadPostMortem(const WMPGClient& client, const WMPGCache& cache, const WMPGPostMortemSource& source,
	const WMPGPostMortemProgress& progress, const std::atomic<bool>& cancel)
	{
	if (!client.IsAuthenticated())
		throw std::runtime_error("Connexion MPG requise.");

	WMPGPostMortemData data;
	const Fetcher fetcher(client, cache, data.warnings);

	const std::string code = Trim(source.code);
	if (code.empty())
		throw std::runtime_error("Code de ligue vide.");

	if (StartsWith(code, "mpg_tournament_"))
		LoadTournament(fetcher, code, data, progress, cancel);
	else
		LoadLeague(fetcher, code, source, data, progress, cancel);

	if (data.championshipId == 0)
		throw std::runtime_error("Championnat de la competition inconnu.");

	data.analysedTeamId = !source.analysedTeamId.empty() && data.teams.contains(source.analysedTeamId) ? source.analysedTeamId
		: !data.myTeamId.empty() ? data.myTeamId
		: !data.teams.empty() ? data.teams.begin()->first : std::string();

	if (!data.analysedTeamId.empty())
		LoadPerformances(fetcher, data, progress, cancel);

	// Statuts MPG publies pour chaque journee jouee (optimiseur de compo).
	std::set<int> realGameweeks;
	for (const WMPGPostMortemGameweek& gameweek : data.gameweeks)
		if (gameweek.realGameweek > 0) realGameweeks.insert(gameweek.realGameweek);
	for (const int realGameweek : realGameweeks)
		{
		if (cancel.load()) break;
		if (progress) progress("Statuts MPG J" + std::to_string(realGameweek), 0.97f);
		const auto json = fetcher.Get("/championship-players-statuses/" + std::to_string(data.championshipId) + "/season/" + std::to_string(data.season)
			+ "/game-week/" + std::to_string(realGameweek), true, DAY, false);
		if (!json) continue;
		const Water::WUJson statuses = json->Get("playersStatuses");
		for (const std::string& id : statuses.GetKeys())
			if (statuses.Get(id).IsNumber())
				data.mpgStatuses[realGameweek][id] = ToInt(statuses.Get(id));
		}

	if (progress) progress("Termine", 1.0f);
	return data;
	}

std::optional<WMPGPostMortemRecommendation> WMPGRecommendPostMortem(const WMPGPostMortemData& data, const WMPGPostMortemGameweek& gameweek,
	const WMPGMercatoDataSet& fullData, const WMPGLineupOptimizer& optimizer, const std::atomic<bool>* cancel,
	bool useMpgStatuses, const WMPGCorrectionSet* corrections, bool presenceOracle, bool opponentOracle,
	const WMPGPostMortemAnalysis* hindsight, int threads)
	{
	// Reconstitue la journee telle que l'optimiseur l'aurait vue en phase de preparation : donnees
	// tronquees, statuts et corrections de la journee, effectifs et bonus de l'epoque, compo d'origine
	// adverse de la journee precedente ; puis optimisation normale (WMPGLineupOptimizer::Optimize).
	const std::string& teamId = data.analysedTeamId;
	const WMPGDivisionMatch* match = gameweek.FindMatch(teamId);
	if (!match || gameweek.realGameweek <= 0) return std::nullopt;

	const bool home = match->match.home.teamId == teamId;
	const WMPGTeamSheet& ourSheet = home ? match->match.home : match->match.away;
	const std::string opponentId = home ? match->match.away.teamId : match->match.home.teamId;

	// Donnees telles qu'on les connaissait la veille (notes, bilans des clubs, ClubElo).
	WMPGMercatoDataSet truncated = WMPGTruncateSeason(fullData, gameweek.realGameweek);

	// Postes de l'epoque (MPG change certains postes en cours de saison).
	for (const auto& [id, player] : gameweek.performances)
		for (WMPGPlayerProfile& profile : truncated.players)
			if (profile.id == id) { profile.position = player.position; break; }

	// Statuts publies par MPG pour la journee, puis corrections manuelles de la journee.
	const auto statuses = data.mpgStatuses.find(gameweek.realGameweek);
	for (WMPGPlayerProfile& profile : truncated.players)
		{
		profile.availability = WMPGPlayerAvailability::Available;
		if (useMpgStatuses && statuses != data.mpgStatuses.end())
			if (const auto status = statuses->second.find(profile.id); status != statuses->second.end())
				profile.availability = WMPGAvailabilityFromMpgStatus(status->second);
		profile.mpgAvailability = profile.availability;
		profile.mpgPosition = profile.position;
		profile.externalStatus.reset();     // Betinf : etat actuel, sans objet pour une journee passee.
		profile.lastMatchEvent.reset();
		}
	if (corrections)
		WMPGApplyCorrections(*corrections, gameweek.realGameweek, truncated.players);

	WMPGMatchDay day;
	day.phase = WMPGLeaguePhase::Preparation;
	day.divisionId = data.divisionId;
	day.myTeamId = teamId;
	day.opponentTeamId = opponentId;
	day.divisionMatchId = match->id;
	day.home = home;
	day.tournament = data.tournament;
	day.divisionGameweek = gameweek.gameweek;
	day.realGameweek = gameweek.realGameweek;
	day.tieBreak = data.tieBreak;
	day.captainAvailable = data.captainAvailable;

	for (const std::string& id : { teamId, opponentId })
		{
		WMPGCoachTeam team;
		team.id = id;
		if (const auto info = data.teams.find(id); info != data.teams.end())
			{
			team.name = info->second.name;
			team.abbreviation = info->second.abbreviation;
			}
		if (const auto squad = gameweek.squads.find(id); squad != gameweek.squads.end())
			team.squad = squad->second;
		day.teams[id] = std::move(team);
		}

	// Seul bonus disponible : celui reellement joue ce jour-la (stock de l'epoque inconnu).
	if (ourSheet.bonus != WMPGBonus::None)
		day.availableBonuses[ourSheet.bonus] = 1;

	// Compo d'origine de l'adversaire a sa journee precedente.
	for (const WMPGPostMortemGameweek& previous : data.gameweeks)
		if (previous.gameweek == gameweek.gameweek - 1)
			if (const WMPGDivisionMatch* opponentMatch = previous.FindMatch(opponentId))
				{
				const bool opponentHome = opponentMatch->match.home.teamId == opponentId;
				day.opponentPreviousLineup = WMPGToLineupIds(opponentMatch->match, opponentHome ? opponentMatch->match.home : opponentMatch->match.away);
				}

	// Compo finale de l'adversaire (seule disponible ici) : un peu plus que sa compo d'origine,
	// donc borne haute du gain a connaitre la compo adverse. Remplacants deja entres retires du banc.
	if (opponentOracle)
		{
		WMPGLineupIds known = WMPGToLineupIds(match->match, home ? match->match.away : match->match.home);
		std::erase_if(known.bench, [&](const std::string& id) { return std::find(known.starters.begin(), known.starters.end(), id) != known.starters.end(); });
		known.tacticalSubs.clear();
		day.opponentKnownLineup = std::move(known);
		}

	// Oracle des presences : nos joueurs notes ce jour-la jouent a coup sur, les autres sont absents.
	if (presenceOracle)
		for (const std::string& id : day.teams[teamId].squad)
			for (WMPGPlayerProfile& profile : truncated.players)
				if (profile.id == id)
					{
					const auto performance = gameweek.performances.find(id);
					const bool played = performance != gameweek.performances.end() && performance->second.state == WMPGPerformanceState::Played;
					profile.forcedPlayProbability = played ? 1.0 : 0.0;
					profile.availability = played ? WMPGPlayerAvailability::Available : WMPGPlayerAvailability::Absent;
					break;
					}

	WMPGLineupInput input { truncated, day, cancel };
	input.threads = threads;
	auto& inventory = day.teams[opponentId].bonuses;
	inventory = data.initialBonuses;
	day.bonusHorizon = std::max(1,data.seasonLength-gameweek.gameweek+1);
	for (const auto& past : data.gameweeks)
		if (past.gameweek < gameweek.gameweek)
			if (const auto* game = past.FindMatch(opponentId))
				day.history[opponentId].push_back(WMPGToLineupIds(game->match,
					game->match.home.teamId == opponentId ? game->match.home : game->match.away));
	for (const auto& past : day.history[opponentId])
		if (inventory[past.bonus] > 0) --inventory[past.bonus];

	// Compos de l'analyse a posteriori a evaluer avec les memes scenarios : compo reelle d'origine (titulaires
	// avant remplacements, banc, remplacements tactiques, capitaine, bonus), puis compos optimales (sans banc).
	std::vector<WMPGLineupIds> extra;
	std::vector<std::string> optimalCompositions;
	bool realIncluded = false;
	if (hindsight)
		{
		const std::vector<int>& original = match->originalStarters[home ? 0 : 1];
		if (original.size() == 11)
			{
			WMPGTeamSheet sheet = ourSheet;
			sheet.starters = original;
			sheet.liveSubs.clear();
			extra.push_back(WMPGToLineupIds(match->match, sheet));
			realIncluded = true;
			}
		for (const WMPGPostMortemLineup& lineup : hindsight->optimal)
			{
			extra.push_back(WMPGToLineupIds(lineup.match, lineup.home ? lineup.match.home : lineup.match.away));
			optimalCompositions.push_back(lineup.composition);
			}
		if (!extra.empty()) input.evaluateLineups = &extra;
		}

	const WMPGLineupPlan plan = optimizer.Optimize(input);
	if (!plan.valid) return std::nullopt;

	WMPGPostMortemRecommendation recommendation;
	recommendation.lineup = plan.lineup;
	recommendation.byFormation = plan.compositions;
	recommendation.forecast = plan.evaluation;
	recommendation.messages = plan.messages;
	recommendation.forecasts.assign(plan.forecasts.begin(), plan.forecasts.begin() + plan.myForecastCount);
	recommendation.impacts = plan.impacts;
	if (plan.lineupEvaluations.size() == extra.size())
		{
		std::size_t next = 0;
		if (realIncluded) recommendation.realExpected = plan.lineupEvaluations[next++];
		for (const std::string& composition : optimalCompositions)
			recommendation.optimalExpected[composition] = plan.lineupEvaluations[next++];
		}
	for (const std::string& id : day.teams[teamId].squad)
		if (const WMPGPlayerProfile* profile = truncated.FindPlayer(id); profile && profile->availability != WMPGPlayerAvailability::Available)
			recommendation.unavailable.push_back(profile->GetDisplayName() + " (" + WMPGAvailabilityName(profile->availability) + ")");
	return recommendation;
	}

void WMPGRecommendPostMortems(const WMPGPostMortemData& data, const WMPGMercatoDataSet& fullData, const WMPGLineupOptimizer& optimizer,
	const std::atomic<bool>* cancel, bool useMpgStatuses, const WMPGCorrectionSet* corrections, bool presenceOracle, bool opponentOracle,
	const std::vector<std::optional<WMPGPostMortemAnalysis>>& hindsights,
	const std::function<void(std::size_t, std::optional<WMPGPostMortemRecommendation>, double)>& done)
	{
	const std::size_t count = data.gameweeks.size();
	if (count == 0) return;
	const std::size_t cores = std::max(1u, std::thread::hardware_concurrency());
	const std::size_t workers = std::min(count, cores);
	std::atomic<std::size_t> next = 0;
	auto work = [&]()
		{
		for (std::size_t n; (n = next++) < count;)
			{
			if (cancel && cancel->load()) return;
			const std::size_t i = count - 1 - n;
			const auto start = std::chrono::steady_clock::now();
			auto recommendation = WMPGRecommendPostMortem(data, data.gameweeks[i], fullData, optimizer, cancel, useMpgStatuses, corrections,
				presenceOracle, opponentOracle, i < hindsights.size() && hindsights[i] ? &*hindsights[i] : nullptr, static_cast<int>(cores / workers));
			if (cancel && cancel->load()) return;
			done(i, std::move(recommendation), std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count());
			}
		};
	std::vector<std::future<void>> pool;
	for (std::size_t t = 1; t < workers; ++t) pool.push_back(std::async(std::launch::async, work));
	work();
	for (auto& worker : pool) worker.get();
	}

std::optional<WMPGPostMortemAnalysis> WMPGAnalysePostMortem(const WMPGPostMortemData& data, const WMPGPostMortemGameweek& gameweek,
	const WMPGMatchEngine& engine, const WMPGPostMortemOptions& options, const std::atomic<bool>* cancel,
	const WMPGPostMortemRecommendation* recommendation)
	{
	// Etapes :
	// 1. compo finale (remplacements appliques) de chaque coach de la journee ;
	// 2. compo reelle rejouee par le moteur (score contre l'adversaire reel, puis contre chaque coach) ;
	// 3. compo de l'optimiseur (si fournie) rejouee avec les notes reelles ;
	// 4. pour chaque formation : recherche exhaustive (apres elagage) des titulaires parmi nos joueurs
	//    notes, contre la compo finale adverse ; les TOP meilleures sont affinees (capitaine, cible du
	//    McDo+) ; la meilleure est rejouee contre chaque coach.
	// Critere "meilleure" (Better) : ecart de buts, puis moyenne d'equipe, puis buts marques.
	const std::string& teamId = data.analysedTeamId;
	auto cancelled = [&]() { return cancel != nullptr && cancel->load(); };

	// Compos finales (remplacements appliques) de chaque coach de la journee.
	std::vector<WMPGMatch> finals;
	finals.reserve(gameweek.matches.size());
	std::map<std::string, std::pair<std::size_t, bool>> owners;     // equipe -> (match, a domicile)

	for (const WMPGDivisionMatch& match : gameweek.matches)
		{
		finals.push_back(WMPGFinalLineupMatch(match));
		finals.back().tieBreak = data.tieBreak;
		owners[match.match.home.teamId] = { finals.size() - 1, true };
		owners[match.match.away.teamId] = { finals.size() - 1, false };
		}

	const auto own = owners.find(teamId);
	if (own == owners.end())
		return std::nullopt;

	const WMPGMatch& ourFinal = finals[own->second.first];
	const bool home = own->second.second;
	const WMPGTeamSheet& ourSheet = home ? ourFinal.home : ourFinal.away;
	const WMPGTeamSheet& opponentSheet = home ? ourFinal.away : ourFinal.home;

	WMPGPostMortemAnalysis analysis;
	analysis.gameweek = gameweek.gameweek;
	analysis.opponentId = opponentSheet.teamId;

	// Score contre la compo finale de chaque coach (en gardant notre cote du terrain). L'adversaire
	// reel reprend le score deja calcule. Limite : un bonus vise (Valise) pointe un joueur de
	// l'adversaire d'origine, il reste sans effet contre un autre coach.
	auto playVersusAll = [&](WMPGPostMortemLineup& lineup)
		{
		const WMPGTeamSheet& sheet = lineup.home ? lineup.match.home : lineup.match.away;

		for (const auto& [other, owner] : owners)
			{
			if (other == teamId) continue;
			if (other == analysis.opponentId) { lineup.versus[other] = lineup.score; continue; }

			const WMPGMatch& final = finals[owner.first];
			const WMPGTeamSheet& theirs = owner.second ? final.home : final.away;

			WMPGMatch match;
			match.tieBreak = data.tieBreak;
			WMPGTeamSheet ours = CopySheet(match, lineup.match, sheet, "us_");
			WMPGTeamSheet opponent = CopySheet(match, final, theirs, "them_");
			(lineup.home ? match.home : match.away) = std::move(ours);
			(lineup.home ? match.away : match.home) = std::move(opponent);

			lineup.versus[other] = Score(engine.Play(match, false), lineup.home);
			}
		};

	// Compo reelle.
	analysis.real.real = true;
	analysis.real.composition = ourSheet.composition;
	analysis.real.match = ourFinal;
	analysis.real.home = home;
	analysis.real.result = engine.Play(ourFinal, true);
	analysis.real.score = Score(analysis.real.result, home);
	playVersusAll(analysis.real);

	// Compo de l'optimiseur : rejouee telle quelle (banc, remplacements tactiques, capitaine, bonus),
	// les titulaires sans note etant remplaces comme dans un vrai match.
	if (recommendation)
		{
		auto replay = [&](const WMPGLineupIds& ids, const WMPGLineupEvaluation& prediction)
			{
			WMPGPostMortemLineup lineup;
			lineup.recommended = true;
			lineup.composition = ids.composition;
			lineup.forecast = prediction;
			lineup.unavailable = recommendation->unavailable;
			lineup.home = home;

			WMPGMatch match;
			match.tieBreak = data.tieBreak;
			const WMPGTeamSheet opponent = CopySheet(match, ourFinal, opponentSheet, "them_");
			for (const auto& [id, player] : gameweek.performances)
				match.AddPlayer(player);

			WMPGTeamSheet sheet = WMPGToTeamSheet(ids, match);
			sheet.teamId = teamId;
			(home ? match.home : match.away) = std::move(sheet);
			(home ? match.away : match.home) = opponent;

			lineup.result = engine.Play(match, true);
			lineup.score = Score(lineup.result, home);
			lineup.match = std::move(match);
			const WMPGTeamSheet& played = home ? lineup.match.home : lineup.match.away;
			lineup.complete = std::count(played.starters.begin(), played.starters.end(), -1) == 0;
			playVersusAll(lineup);
			return lineup;
			};
		analysis.recommended = replay(recommendation->lineup, recommendation->forecast);
		analysis.recommended->expected = recommendation->forecast;
		for (const auto& option : recommendation->byFormation)
			if (option.lineup)
				{
				analysis.beforeKickoff.push_back(replay(*option.lineup, option.evaluation));
				analysis.beforeKickoff.back().expected = option.evaluation;
				}
		analysis.real.expected = recommendation->realExpected;
		}

	// Base des compos optimales : compo finale adverse + joueurs notes de notre effectif (effectif de
	// l'epoque et joueurs de notre feuille finale), repartis par ligne (poste de la feuille).
	WMPGMatch base;
	base.tieBreak = data.tieBreak;
	const WMPGTeamSheet opponentCopy = CopySheet(base, ourFinal, opponentSheet, "them_");

	std::array<std::vector<Candidate>, WMPG_POSITION_COUNT> lines;
	std::set<std::string> seen;

	auto addCandidate = [&](const WMPGMatchPlayer& player)
		{
		if (StartsWith(player.id, "absent_") || !seen.insert(player.id).second) return;
		if (player.state != WMPGPerformanceState::Played) return;

		const int index = base.AddPlayer(player);
		lines[static_cast<std::size_t>(player.position)].push_back({ index, player.rating, player.goals, player.ownGoals });
		};

	for (const auto& [id, player] : gameweek.performances)
		addCandidate(player);
	for (const int index : ourSheet.starters)
		if (index >= 0) addCandidate(ourFinal.players[index]);
	for (const int index : ourSheet.bench)
		if (index >= 0) addCandidate(ourFinal.players[index]);

	// Bonus reellement joue (McDo+ : cible choisie parmi nos titulaires).
	WMPGBonus bonus = WMPGBonus::None;
	std::string bonusTargetId;
	if (options.keepBonus)
		{
		bonus = ourSheet.bonus;
		if (ourSheet.bonusTarget >= 0 && ourSheet.bonusTarget < static_cast<int>(ourFinal.players.size()))
			bonusTargetId = ourFinal.players[ourSheet.bonusTarget].id;
		}

	std::vector<std::string> compositions = WMPGStandardCompositions();
	if (bonus == WMPGBonus::FourStrikers) compositions.push_back("424");

	// Une compo optimale par formation. Pas de banc : seuls des joueurs notes sont alignes ; une
	// ligne sans assez de joueurs notes est completee par des Rotaldos (complete = false).
	for (const std::string& composition : compositions)
		{
		if (cancelled()) return std::nullopt;

		WMPGComposition counts;
		if (!WMPGParseComposition(composition, counts)) continue;

		std::array<std::vector<Candidate>, WMPG_POSITION_COUNT> pruned;
		bool complete = true;
		for (std::size_t line = 0; line < WMPG_POSITION_COUNT; ++line)
			{
			pruned[line] = Prune(lines[line], counts[line]);
			if (static_cast<int>(pruned[line].size()) < counts[line]) complete = false;
			}

		// Garde-fou : trop de combinaisons -> on retire le moins bon candidat de la ligne la plus chargee.
		auto total = [&]()
			{
			double value = 1.0;
			for (std::size_t line = 0; line < WMPG_POSITION_COUNT; ++line)
				value *= Binomial(static_cast<int>(pruned[line].size()), counts[line]);
			return value;
			};
		while (total() > options.maxCombinations)
			{
			std::size_t worst = 0;
			double worstRatio = 0.0;
			for (std::size_t line = 0; line < WMPG_POSITION_COUNT; ++line)
				{
				const int n = static_cast<int>(pruned[line].size());
				if (n <= counts[line]) continue;
				const double ratio = Binomial(n, counts[line]) / Binomial(n - 1, counts[line]);
				if (ratio > worstRatio) { worstRatio = ratio; worst = line; }
				}
			if (worstRatio <= 0.0) break;
			pruned[worst].pop_back();
			}

		// Enumeration : produit cartesien des combinaisons de chaque ligne (G x D x M x A).
		std::array<std::vector<std::vector<int>>, WMPG_POSITION_COUNT> choices;
		for (std::size_t line = 0; line < WMPG_POSITION_COUNT; ++line)
			Combinations(pruned[line], counts[line], choices[line]);

		WMPGMatch match = base;
		WMPGTeamSheet& sheet = home ? match.home : match.away;
		(home ? match.away : match.home) = opponentCopy;
		sheet = WMPGTeamSheet();
		sheet.teamId = teamId;
		sheet.composition = composition;
		sheet.bonus = bonus;
		sheet.bonusTarget = bonus == WMPGBonus::BoostOnePlayer || bonusTargetId.empty() ? -1 : match.FindPlayer(bonusTargetId);

		// Capitaine provisoire pendant l'enumeration : meilleure note (puis plus de buts).
		auto bestStarter = [&]()
			{
			int best = -1;
			for (const int index : sheet.starters)
				if (index >= 0 && (best < 0 || match.players[index].rating > match.players[best].rating
					|| (match.players[index].rating == match.players[best].rating && match.players[index].goals > match.players[best].goals)))
					best = index;
			return best;
			};

		// Les TOP meilleures combinaisons, triees (Better), gardees pour l'affinage.
		struct Ranked { std::vector<int> starters; WMPGPostMortemScore score; };
		std::vector<Ranked> top;
		constexpr std::size_t TOP = 12;

		auto consider = [&]()
			{
			const WMPGPostMortemScore score = Score(engine.Play(match, false), home);
			if (top.size() == TOP && !Better(score, top.back().score)) return;
			const auto position = std::find_if(top.begin(), top.end(), [&](const Ranked& ranked) { return Better(score, ranked.score); });
			top.insert(position, { sheet.starters, score });
			if (top.size() > TOP) top.pop_back();
			};

		for (const auto& goalkeepers : choices[0])
			for (const auto& defenders : choices[1])
				{
				if (cancelled()) return std::nullopt;
				for (const auto& midfielders : choices[2])
					for (const auto& forwards : choices[3])
						{
						sheet.starters.clear();
						for (const auto* group : { &goalkeepers, &defenders, &midfielders, &forwards })
							sheet.starters.insert(sheet.starters.end(), group->begin(), group->end());

						const int captain = bestStarter();
						sheet.captain = data.captainAvailable ? captain : -1;
						if (bonus == WMPGBonus::BoostOnePlayer) sheet.bonusTarget = captain;
						consider();
						}
				}

		if (top.empty()) continue;

		// Affinage des meilleures : capitaine (et cible du McDo+) parmi les titulaires.
		std::vector<int> best = top.front().starters;
		int bestCaptain = -1;
		int bestTarget = sheet.bonusTarget;
		std::optional<WMPGPostMortemScore> bestScore;

		for (const Ranked& ranked : top)
			{
			sheet.starters = ranked.starters;
			std::vector<int> captains;
			for (const int index : ranked.starters) if (index >= 0) captains.push_back(index);
			if (!data.captainAvailable || captains.empty()) captains = { -1 };

			std::vector<int> targets = { bonus == WMPGBonus::BoostOnePlayer ? -1 : sheet.bonusTarget };
			if (bonus == WMPGBonus::BoostOnePlayer)
				{
				targets.clear();
				for (const int index : ranked.starters) if (index >= 0) targets.push_back(index);
				if (targets.empty()) targets = { -1 };
				}

			for (const int captain : captains)
				for (const int target : targets)
					{
					sheet.captain = captain;
					sheet.bonusTarget = target;
					const WMPGPostMortemScore score = Score(engine.Play(match, false), home);
					if (!bestScore || Better(score, *bestScore))
						{
						bestScore = score;
						best = ranked.starters;
						bestCaptain = captain;
						bestTarget = target;
						}
					}
			}

		sheet.starters = best;
		sheet.captain = bestCaptain;
		sheet.bonusTarget = bestTarget;

		WMPGPostMortemLineup lineup;
		lineup.composition = composition;
		lineup.complete = complete;
		lineup.home = home;
		lineup.result = engine.Play(match, true);
		lineup.score = Score(lineup.result, home);
		lineup.match = std::move(match);
		playVersusAll(lineup);
		if (recommendation)
			if (const auto expected = recommendation->optimalExpected.find(composition); expected != recommendation->optimalExpected.end())
				lineup.expected = expected->second;

		analysis.optimal.push_back(std::move(lineup));
		}

	return analysis;
	}
