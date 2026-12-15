#include "WMPGApiDataProvider.h"
#include "WMPGStatsSource.h"

#include "WMPGClient.h"
#include "WMPGMatchParser.h"

#include <WUJson.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <ctime>
#include <map>
#include <cstdlib>
#include <set>
#include <stdexcept>

namespace
	{
	constexpr long long MINUTE = 60;
	// Effectifs et compos : toujours relus sur MPG au chargement (le cache ne sert qu'en secours si l'appel echoue).
	constexpr long long FRESH = 0;
	constexpr long long HOUR = 60 * MINUTE;
	constexpr long long DAY = 24 * HOUR;

	// --- Lecture tolerante -------------------------------------------------------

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

	std::optional<double> ToOptionalNumber(const Water::WUJson& json)
		{
		if (json.IsNumber()) return json.GetNumber();
		return std::nullopt;
		}

	std::string ToString(const Water::WUJson& json)
		{
		if (json.IsString()) return json.GetString();
		if (json.IsNumber()) return std::to_string(static_cast<long long>(std::llround(json.GetNumber())));
		return {};
		}

	std::string LocalizedName(const Water::WUJson& json)
		{
		if (json.IsString()) return json.GetString();
		if (!json.IsObject()) return {};

		for (const char* locale : { "fr-FR", "fr", "en-GB" })
			if (json.Contains(locale) && json.Get(locale).IsString())
				return json.Get(locale).GetString();

		for (const std::string& key : json.GetKeys())
			if (json.Get(key).IsString())
				return json.Get(key).GetString();

		return {};
		}

	// Premiere valeur numerique trouvee pour une cle, en profondeur.
	std::optional<double> FindNumberDeep(const Water::WUJson& json, const std::string& key, int depth = 0)
		{
		if (depth > 6) return std::nullopt;

		if (json.IsObject())
			{
			if (json.Contains(key) && json.Get(key).IsNumber())
				return json.Get(key).GetNumber();

			for (const std::string& child : json.GetKeys())
				{
				const Water::WUJson value = json.Get(child);
				if (value.IsObject())
					if (auto found = FindNumberDeep(value, key, depth + 1))
						return found;
				}
			}

		return std::nullopt;
		}

	int CurrentSeasonFromDate()
		{
		const std::time_t now = std::time(nullptr);
		std::tm local = {};
		localtime_s(&local, &now);

		const int year = local.tm_year + 1900;
		return local.tm_mon + 1 >= 7 ? year : year - 1;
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

	WMPGUltraPosition ToUltraPosition(int position)
		{
		switch (position)
			{
			case 10: return WMPGUltraPosition::Goalkeeper;
			case 20: return WMPGUltraPosition::CentralDefender;
			case 21: return WMPGUltraPosition::FullBack;
			case 30: return WMPGUltraPosition::DefensiveMidfielder;
			case 31: return WMPGUltraPosition::OffensiveMidfielder;
			case 40: return WMPGUltraPosition::Forward;
			default: return WMPGUltraPosition::Unknown;
			}
		}

	// --- Matchs ----------------------------------------------------------------

	std::string SideClubId(const Water::WUJson& side)
		{
		std::string id = ToString(side.Get("clubId"));
		if (id.empty()) id = ToString(side.Get("id"));
		if (id.empty() && side.Get("club").IsObject()) id = ToString(side.Get("club").Get("id"));
		return id;
		}

	// Parcourt recursivement une reponse de forme inconnue et collecte tous les
	// objets qui ressemblent a un match : { home: { clubId }, away: { clubId } }.
	void CollectFixtures(const Water::WUJson& node, int inheritedGameweek, std::map<std::string, WMPGFixture>& fixtures, int depth = 0)
		{
		if (depth > 12) return;

		if (node.IsArray())
			{
			for (const Water::WUJson& element : node.GetArray())
				CollectFixtures(element, inheritedGameweek, fixtures, depth + 1);
			return;
			}

		if (!node.IsObject())
			return;

		int gameweek = ToInt(node.Get("gameWeekNumber"), 0);
		if (gameweek == 0) gameweek = ToInt(node.Get("gameWeek"), 0);
		if (gameweek == 0 && (node.Contains("matches") || node.Contains("matchesIds"))) gameweek = ToInt(node.Get("number"), 0);
		if (gameweek == 0) gameweek = inheritedGameweek;

		const Water::WUJson home = node.Get("home");
		const Water::WUJson away = node.Get("away");

		if (home.IsObject() && away.IsObject())
			{
			WMPGFixture fixture;
			fixture.homeClubId = SideClubId(home);
			fixture.awayClubId = SideClubId(away);
			fixture.gameweek = gameweek;
			fixture.date = ToString(node.Get("date"));

			fixture.id = ToString(node.Get("matchId"));
			if (fixture.id.empty()) fixture.id = ToString(node.Get("id"));
			if (fixture.id.empty()) fixture.id = std::to_string(gameweek) + "_" + fixture.homeClubId + "_" + fixture.awayClubId;

			if (home.Get("score").IsNumber() && away.Get("score").IsNumber())
				{
				fixture.homeScore = ToInt(home.Get("score"));
				fixture.awayScore = ToInt(away.Get("score"));
				}

			if (!fixture.homeClubId.empty() && !fixture.awayClubId.empty() && fixture.gameweek > 0)
				{
				auto iterator = fixtures.find(fixture.id);

				if (iterator == fixtures.end())
					fixtures[fixture.id] = fixture;
				else if (!iterator->second.IsPlayed() && fixture.IsPlayed())
					iterator->second = fixture;
				}

			return;
			}

		for (const std::string& key : node.GetKeys())
			{
			const Water::WUJson child = node.Get(key);
			if (child.IsObject() || child.IsArray())
				CollectFixtures(child, gameweek, fixtures, depth + 1);
			}
		}

	// --- Statuts (blessures, suspensions...) ---------------------------------------

	constexpr const char* PLAYER_ID_PREFIX = "mpg_championship_player_";

	bool IsPlayerId(const std::string& value)
		{
		return value.rfind(PLAYER_ID_PREFIX, 0) == 0;
		}

	// Statut MPG (enum playerStatuses de l'application web) -> disponibilite.
	WMPGPlayerAvailability ToAvailability(int status)
		{
		switch (status)
			{
			case 1: return WMPGPlayerAvailability::Uncertain;
			case 2: return WMPGPlayerAvailability::Injured;
			case 3: return WMPGPlayerAvailability::Suspended;
			case 6: return WMPGPlayerAvailability::Absent;
			default: return WMPGPlayerAvailability::Available;   // 4 / 5 : match reporte / avance.
			}
		}

	std::optional<int> StatusValue(const Water::WUJson& value)
		{
		if (value.IsNumber()) return ToInt(value);

		if (value.IsObject())
			for (const char* key : { "status", "playerStatus", "performanceStatus" })
				if (value.Get(key).IsNumber())
					return ToInt(value.Get(key));

		return std::nullopt;
		}

	// Reponse de forme non verifiee : on accepte { playerId: statut }, { playerId: { status } },
	// ou des objets { id / playerId, status }, a n'importe quelle profondeur.
	void CollectStatuses(const Water::WUJson& node, std::map<std::string, int>& statuses, int depth = 0)
		{
		if (depth > 8) return;

		if (node.IsArray())
			{
			for (const Water::WUJson& element : node.GetArray())
				CollectStatuses(element, statuses, depth + 1);
			return;
			}

		if (!node.IsObject())
			return;

		std::string id = ToString(node.Get("playerId"));
		if (id.empty()) id = ToString(node.Get("id"));

		if (IsPlayerId(id))
			if (const auto status = StatusValue(node))
				statuses[id] = *status;

		for (const std::string& key : node.GetKeys())
			{
			const Water::WUJson child = node.Get(key);

			if (IsPlayerId(key))
				{
				if (const auto status = StatusValue(child))
					statuses[key] = *status;
				}
			else if (child.IsObject() || child.IsArray())
				CollectStatuses(child, statuses, depth + 1);
			}
		}

	// --- Joueurs -----------------------------------------------------------------

	WMPGPlayerSeasonStats ParsePoolStats(const Water::WUJson& stats, int season)
		{
		WMPGPlayerSeasonStats result;
		result.season = season;

		if (!stats.IsObject())
			return result;

		result.clubMatches = ToInt(stats.Get("totalMatches"));
		result.matchesPlayed = ToInt(stats.Get("totalPlayedMatches"));
		result.matchesStarted = ToInt(stats.Get("totalStartedMatches"));
		result.minutes = ToInt(stats.Get("totalMinutesPlayed"));
		result.averageRating = ToOptionalNumber(stats.Get("averageRating"));
		result.goals = ToInt(stats.Get("totalGoals"));
		result.assists = ToInt(stats.Get("totalAssists"));
		result.cleanSheets = ToInt(stats.Get("totalCleanSheets"));

		// Derniers matchs (3 en general) : sert a la forme recente.
		const Water::WUJson nearest = stats.Get("nearestMatches").Get("matches");

		if (nearest.IsArray())
			{
			for (const Water::WUJson& match : nearest.GetArray())
				{
				// Match pas encore joue (journee en cours) : pas de score, pas de note.
				if (!match.Get("home").Get("score").IsNumber() && !match.Get("away").Get("score").IsNumber())
					continue;

				WMPGPlayerMatchStats entry;
				entry.gameweek = ToInt(match.Get("gameWeekNumber"));

				const std::string side = ToString(match.Get("side"));
				entry.home = side == "home";
				entry.opponentClubId = SideClubId(match.Get(entry.home ? "away" : "home"));

				// status 1 : titulaire note, 2 : entre en jeu (deduit des donnees, non documente).
				const int status = ToInt(match.Get("status"));
				entry.rating = ToOptionalNumber(match.Get("rating"));
				entry.played = status == 1 || status == 2 || entry.rating.has_value();
				entry.started = status == 1;
				entry.absenceStatus = status >= 4 ? status : 0;
				entry.goals = ToInt(match.Get("goalsScored"));

				if (entry.gameweek > 0)
					result.matches.push_back(entry);
				}

			std::sort(result.matches.begin(), result.matches.end(), [](const auto& a, const auto& b) { return a.gameweek < b.gameweek; });
			}

		return result;
		}

	WMPGPlayerProfile ParsePoolPlayer(const Water::WUJson& json, int season)
		{
		WMPGPlayerProfile player;
		player.id = ToString(json.Get("id"));
		player.firstName = ToString(json.Get("firstName"));
		player.lastName = ToString(json.Get("lastName"));
		player.clubId = ToString(json.Get("clubId"));
		player.position = ToPosition(ToInt(json.Get("position"), 1));
		player.ultraPosition = ToUltraPosition(ToInt(json.Get("ultraPosition")));
		player.quotation = std::max(1, ToInt(json.Get("quotation"), 1));
		player.currentSeason = ParsePoolStats(json.Get("stats"), season);

		// Statut de secours : prestation lors du dernier match joue par le club
		// (enum playerPerformances : 4 = blesse, 5 = suspendu, 6 = hors du groupe).
		// Les matchs a venir figurent aussi dans la liste, sans statut.
		const Water::WUJson nearest = json.Get("stats").Get("nearestMatches").Get("matches");

		if (nearest.IsArray())
			{
			int lastGameweek = -1;
			int lastStatus = 0;

			for (const Water::WUJson& match : nearest.GetArray())
				{
				if (!match.Get("status").IsNumber()) continue;

				const int gameweek = ToInt(match.Get("gameWeekNumber"));
				if (gameweek > lastGameweek)
					{
					lastGameweek = gameweek;
					lastStatus = ToInt(match.Get("status"));
					}
				}

			// "Hors du groupe" n'est significatif que pour un titulaire habituel.
			const WMPGPlayerSeasonStats& season = player.currentSeason;
			const bool usualStarter = season.clubMatches > 0 && season.matchesStarted * 2 >= season.clubMatches;

			if (lastStatus == 4) player.availability = WMPGPlayerAvailability::Injured;
			else if (lastStatus == 5) player.availability = WMPGPlayerAvailability::Suspended;
			else if (lastStatus == 6 && usualStarter) player.availability = WMPGPlayerAvailability::Absent;
			}

		return player;
		}

	// Detail match par match (/championship-player-stats/{id}/{season}).
	void ApplyPlayerDetails(WMPGPlayerProfile& player, const Water::WUJson& root, int championshipId)
		{
		const Water::WUJson championship = root.Get("championships").Get(std::to_string(championshipId));
		const Water::WUJson total = championship.Get("total");
		const Water::WUJson matches = total.Get("matches");

		if (!matches.IsArray())
			return;

		std::vector<WMPGPlayerMatchStats> entries;
		int penaltyGoals = 0;

		for (const Water::WUJson& match : matches.GetArray())
			{
			const Water::WUJson performance = match.Get("playerPerformance");

			// Match a venir : ni score ni prestation.
			if (!performance.IsObject() && !match.Get("home").Get("score").IsNumber())
				continue;

			WMPGPlayerMatchStats entry;
			entry.gameweek = ToInt(match.Get("gameWeekNumber"));
			entry.home = ToString(match.Get("side")) == "home";
			entry.opponentClubId = SideClubId(match.Get(entry.home ? "away" : "home"));

			const int status = ToInt(performance.Get("status"));
			const int compositionStatus = ToInt(performance.Get("compositionStatus"));

			entry.minutes = ToInt(performance.Get("minutesPlayed"));
			entry.rating = ToOptionalNumber(performance.Get("rating"));
			entry.played = entry.minutes > 0 || status == 1 || status == 2;
			entry.started = compositionStatus == 1 && entry.played;
			entry.absenceStatus = status >= 4 ? status : 0;
			entry.goals = ToInt(performance.Get("goals"));
			entry.assists = ToInt(performance.Get("assists"));
			entry.ownGoals = ToInt(performance.Get("ownGoals"));

			for (const char* side : { "home", "away" })
				{
				const Water::WUJson goals = match.Get(side).Get("goals");
				if (!goals.IsArray()) continue;

				for (const Water::WUJson& goal : goals.GetArray())
					if (ToString(goal.Get("scorerId")) == player.id && ToString(goal.Get("type")) == "penalty")
						entry.penaltyGoals++;
				}

			penaltyGoals += entry.penaltyGoals;

			if (entry.gameweek > 0)
				entries.push_back(entry);
			}

		std::sort(entries.begin(), entries.end(), [](const auto& a, const auto& b) { return a.gameweek < b.gameweek; });

		player.currentSeason.matches = std::move(entries);
		player.currentSeason.matchesComplete = true;
		player.currentSeason.penaltyGoals = penaltyGoals;

		const int minutes = ToInt(total.Get("stats").Get("totalMinutesPlayed"));
		if (minutes > 0) player.currentSeason.minutes = minutes;
		}

	// Bilan des clubs reconstruit a partir du pool : buts marques = somme des buts
	// des joueurs du club, buts encaisses = somme des buts encaisses par ses gardiens.
	// Le detail domicile / exterieur n'est pas disponible : tout est range en "domicile".
	std::map<std::string, WMPGClubSeasonStats> ClubStatsFromPool(const std::vector<WMPGPlayerProfile>& players, const std::map<std::string, int>& goalsConceded, int season)
		{
		std::map<std::string, WMPGClubSeasonStats> result;

		for (const WMPGPlayerProfile& player : players)
			{
			WMPGClubSeasonStats& stats = result[player.clubId];
			stats.season = season;
			stats.homeMatches = std::max(stats.homeMatches, player.currentSeason.clubMatches);
			stats.homeGoalsFor += player.currentSeason.goals;

			if (player.position == WMPGPlayerPosition::Goalkeeper)
				{
				const auto iterator = goalsConceded.find(player.id);
				if (iterator != goalsConceded.end())
					stats.homeGoalsAgainst += iterator->second;
				}
			}

		return result;
		}

	struct PoolData
		{
		std::vector<WMPGPlayerProfile> players;
		std::map<std::string, int> goalsConceded;   // Gardiens.
		};

	PoolData ParsePool(const Water::WUJson& root, int season)
		{
		PoolData data;

		Water::WUJson list = root.Get("poolPlayers");
		if (!list.IsArray()) list = root.Get("players");
		if (!list.IsArray()) list = root.Get("availablePlayers");
		if (!list.IsArray()) return data;

		for (const Water::WUJson& json : list.GetArray())
			{
			WMPGPlayerProfile player = ParsePoolPlayer(json, season);
			if (player.id.empty()) continue;

			if (player.position == WMPGPlayerPosition::Goalkeeper)
				data.goalsConceded[player.id] = ToInt(json.Get("stats").Get("totalGoalsConceded"));

			data.players.push_back(std::move(player));
			}

		return data;
		}
	}

WMPGApiDataProvider::WMPGApiDataProvider(const WMPGClient& client, WMPGCache cache)
	: m_client(client), m_cache(std::move(cache))
	{
	}

std::optional<Water::WUJson> WMPGApiDataProvider::Fetch(const std::string& path, Access access, long long maxAgeSeconds, bool required,
	const WMPGLoadOptions& options, WMPGMercatoDataSet& dataSet) const
	{
	const std::string cacheKey = std::string(access == Access::Public ? "public" : "auth") + path;

	auto parse = [&](const std::string& content) -> std::optional<Water::WUJson>
		{
		try { return Water::WUJson::Parse(content); }
		catch (...) { return std::nullopt; }
		};

	if (!options.forceRefresh)
		if (const auto cached = m_cache.Get(cacheKey, maxAgeSeconds))
			if (auto json = parse(*cached))
				return json;

	std::string error;

	try
		{
		const std::string content = access == Access::Public ? m_client.GetPublic(path) : m_client.GetAuthenticated(path);

		if (auto json = parse(content))
			{
			m_cache.Put(cacheKey, content);
			return json;
			}

		error = "reponse JSON invalide pour " + path;
		}
	catch (const std::exception& exception)
		{
		error = exception.what();
		}

	// Secours : cache perime.
	if (const auto stale = m_cache.Get(cacheKey, -1))
		if (auto json = parse(*stale))
			{
			dataSet.warnings.push_back("Donnees en cache (perimees) utilisees pour " + path + " : " + error);
			return json;
			}

	if (required)
		throw std::runtime_error(error);

	dataSet.warnings.push_back(error);
	return std::nullopt;
	}

WMPGMercatoDataSet WMPGApiDataProvider::Load(const WMPGCompetition& competition, const WMPGLoadOptions& options, const WMPGProgressCallback& progress)
	{
	auto report = [&](const std::string& step, float value) { if (progress) progress(step, value); };
	auto cancelled = [&]() { return options.cancelRequested != nullptr && options.cancelRequested->load(); };

	WMPGMercatoDataSet dataSet;
	WMPGLeagueContext& league = dataSet.league;
	WMPGMercatoState& mercato = dataSet.mercato;

	league.competitionId = competition.id;
	league.competitionName = competition.name;
	league.divisionId = competition.divisionId;

	// --- Competition MPG (division ou tournoi) --------------------------------
	report("Ligue MPG", 0.02f);

	int championshipId = competition.championshipId;
	int mode = 1;
	std::vector<std::string> teamIds;
	std::optional<int> firstRealGameweek;
	std::optional<int> totalGameweeks;
	std::optional<int> totalGameweeksWithPlayoffs;
	std::optional<int> currentGameweek;
	bool oneWay = false;
	int playoffGameweeks = 0;

	std::optional<Water::WUJson> competitionJson;

	if (competition.type == WMPGCompetitionType::League && !competition.divisionId.empty())
		competitionJson = Fetch("/division/" + competition.divisionId, Access::Authenticated, FRESH, false, options, dataSet);
	else if (competition.IsSimulatedTournament())
		{
		// Simulation : reglages d'un tournoi public type (prix = cote), sans requete.
		competitionJson = Water::WUJson::Parse("{\"gameSettings\":{\"budget\":" + std::to_string(competition.simulatedBudget) + ",\"championshipId\":" + std::to_string(competition.championshipId)
			+ ",\"playersByClub\":" + std::to_string(competition.simulatedPlayersByClub > 0 ? competition.simulatedPlayersByClub : -1) + "},\"firstRoundUsersQuantity\":128}");
		}
	else if (competition.type == WMPGCompetitionType::Tournament)
		competitionJson = Fetch("/tournament/" + competition.id, Access::Authenticated, FRESH, false, options, dataSet);

	if (competitionJson)
		{
		const Water::WUJson& json = *competitionJson;
		const Water::WUJson settings = json.Get("gameSettings");

		if (championshipId == 0)
			{
			if (settings.Get("championshipId").IsNumber()) championshipId = ToInt(settings.Get("championshipId"));
			else if (const auto value = FindNumberDeep(json, "championshipId")) championshipId = static_cast<int>(*value);
			}

		if (settings.Get("budget").IsNumber()) league.budget = ToInt(settings.Get("budget"));
		else if (const auto value = FindNumberDeep(json, "budget")) league.budget = static_cast<int>(*value);
		if (settings.Get("mode").IsNumber()) mode = ToInt(settings.Get("mode"));

		oneWay = settings.Get("isOneWay").GetBool(false);
		league.oneWay = oneWay;

		// Playoffs : elimination directe entre N qualifies -> log2(N) journees.
		if (settings.Get("arePlayoffsEnabled").GetBool(false))
			{
			const int contestants = ToInt(settings.Get("playoffsContestantsQuantity"), 0);
			for (int remaining = contestants; remaining > 1; remaining = (remaining + 1) / 2)
				playoffGameweeks++;
			}

		mercato.turn = std::max(1, ToInt(json.Get("mercatoState").Get("turn"), 1));

		const Water::WUJson usersTeams = json.Get("usersTeams");
		for (const std::string& user : usersTeams.GetKeys())
			{
			const std::string teamId = ToString(usersTeams.Get(user));
			if (!teamId.empty()) teamIds.push_back(teamId);
			}

		const Water::WUJson liveState = json.Get("liveState");
		if (liveState.Get("firstRealGameWeek").IsNumber()) firstRealGameweek = ToInt(liveState.Get("firstRealGameWeek"));
		if (liveState.Get("totalGameWeeks").IsNumber()) totalGameweeks = ToInt(liveState.Get("totalGameWeeks"));
		if (liveState.Get("totalGameWeeksWithPlayoffs").IsNumber()) totalGameweeksWithPlayoffs = ToInt(liveState.Get("totalGameWeeksWithPlayoffs"));
		if (liveState.Get("currentGameWeek").IsNumber()) currentGameweek = ToInt(liveState.Get("currentGameWeek"));
		}

	if (!teamIds.empty())
		league.coachCount = static_cast<int>(teamIds.size());
	else if (competition.type != WMPGCompetitionType::Tournament)
		dataSet.warnings.push_back("Nombre de coachs inconnu : valeur par defaut utilisee (" + std::to_string(league.coachCount) + ").");

	if (championshipId == 0)
		{
		championshipId = 1;
		dataSet.warnings.push_back("Championnat inconnu : Ligue 1 utilisee par defaut.");
		}

	league.championshipId = std::to_string(championshipId);

	// --- Championnat (saison, journees) ------------------------------------------
	report("Championnat", 0.08f);

	int seasonGameweeks = 38;
	league.season = CurrentSeasonFromDate();

	if (const auto championships = Fetch("/championships/active", Access::Public, DAY, false, options, dataSet))
		{
		const Water::WUJson championship = championships->Get("championships").Get(league.championshipId);

		if (championship.IsObject())
			{
			league.season = ToInt(championship.Get("season"), league.season);
			seasonGameweeks = ToInt(championship.Get("lastGameWeekNumber"), ToInt(championship.Get("gameWeeks"), seasonGameweeks));
			}
		}

	// --- Regles (effectif minimal) ------------------------------------------------
	if (m_client.IsAuthenticated())
		if (const auto rules = Fetch("/rules", Access::Authenticated, 7 * DAY, false, options, dataSet))
			{
			const Water::WUJson byPositions = rules->Get("rules").Get("modes").Get(std::to_string(mode)).Get("squadComposition").Get("byPositions");

			for (std::size_t position = 0; position < WMPG_POSITION_COUNT; ++position)
				{
				const Water::WUJson entry = byPositions.Get(std::to_string(position + 1));
				if (entry.Get("min").IsNumber())
					league.minimumPlayers[position] = ToInt(entry.Get("min"));
				}
			}

	// --- Equipes : budget, effectif, joueurs deja pris ---------------------------
	report("Equipes", 0.12f);

	mercato.remainingBudget = league.budget;

	std::set<std::string> takenByOthers;
	std::map<std::string, WMPGCoachTeam> coachTeams;

	auto loadTeam = [&](const std::string& teamId, bool mine)
		{
		const auto team = Fetch("/team/" + teamId, Access::Authenticated, FRESH, false, options, dataSet);
		if (!team) return;

		WMPGCoachTeam& coachTeam = coachTeams[teamId];
		coachTeam.id = teamId;
		coachTeam.name = ToString(team->Get("name"));
		coachTeam.abbreviation = ToString(team->Get("abbreviation"));

		const Water::WUJson bonuses = team->Get("bonuses");
		for (const std::string& key : bonuses.GetKeys())
			if (const WMPGBonus bonus = WMPGBonusFromApiName(key); bonus != WMPGBonus::None)
				coachTeam.bonuses[bonus] = ToInt(bonuses.Get(key));

		const Water::WUJson squad = team->Get("squad");

		for (const std::string& key : squad.GetKeys())
			{
			const Water::WUJson entry = squad.Get(key);
			std::string playerId = ToString(entry.Get("id"));
			if (playerId.empty()) playerId = key;

			coachTeam.squad.push_back(playerId);

			if (mine)
				mercato.ownedPlayers.push_back({ playerId, ToInt(entry.Get("price")) });
			else
				takenByOthers.insert(playerId);
			}

		if (mine)
			{
			if (team->Get("availableBudget").IsNumber()) mercato.remainingBudget = ToInt(team->Get("availableBudget"));
			else if (team->Get("budget").IsNumber()) mercato.remainingBudget = ToInt(team->Get("budget"));
			}
		};

	if (!competition.teamId.empty())
		loadTeam(competition.teamId, true);

	for (const std::string& teamId : teamIds)
		if (teamId != competition.teamId)
			loadTeam(teamId, false);

	mercato.unavailablePlayerIds.assign(takenByOthers.begin(), takenByOthers.end());

	// --- Clubs ---------------------------------------------------------------------
	report("Clubs", 0.2f);

	std::map<std::string, WMPGClubProfile> allClubs;

	if (const auto clubs = Fetch("/championship-clubs", Access::Public, 7 * DAY, false, options, dataSet))
		{
		const Water::WUJson map = clubs->Get("championshipClubs");

		for (const std::string& id : map.GetKeys())
			{
			const Water::WUJson json = map.Get(id);

			WMPGClubProfile club;
			club.id = id;
			club.name = LocalizedName(json.Get("name"));
			club.shortName = ToString(json.Get("shortName"));
			allClubs[id] = club;
			}
		}

	// --- Pool de joueurs (saison N et N-1) -----------------------------------------
	report("Joueurs (saison en cours)", 0.3f);

	const std::string poolPath = "/championship-players-pool/" + league.championshipId;
	const auto currentPool = Fetch(poolPath, Access::Public, 6 * HOUR, true, options, dataSet);
	PoolData current = ParsePool(*currentPool, league.season);

	if (current.players.empty())
		throw std::runtime_error("Le pool de joueurs du championnat " + league.championshipId + " est vide.");

	report("Joueurs (saison precedente)", 0.4f);

	PoolData previous;
	if (const auto previousPool = Fetch(poolPath + "?season=" + std::to_string(league.season - 1), Access::Public, 30 * DAY, false, options, dataSet))
		previous = ParsePool(*previousPool, league.season - 1);

	std::map<std::string, const WMPGPlayerProfile*> previousById;
	for (const WMPGPlayerProfile& player : previous.players)
		previousById[player.id] = &player;

	for (WMPGPlayerProfile& player : current.players)
		{
		const auto iterator = previousById.find(player.id);
		if (iterator != previousById.end() && iterator->second->currentSeason.HasData())
			{
			player.previousSeason = iterator->second->currentSeason;
			player.previousSeason->matches.clear();
			}
		}

	// --- Calendrier --------------------------------------------------------------------
	report("Calendrier", 0.5f);

	std::map<std::string, WMPGFixture> fixtures;

	if (m_client.IsAuthenticated())
		if (const auto calendar = Fetch("/championship-calendar/" + league.championshipId + "?season=" + std::to_string(league.season), Access::Authenticated, 6 * HOUR, false, options, dataSet))
			CollectFixtures(*calendar, 0, fixtures);

	// Matchs recents et prochains matchs presents dans le pool.
	CollectFixtures(*currentPool, 0, fixtures);

	// --- Detail par joueur (optionnel) -----------------------------------------------
	if (options.loadPlayerDetails)
		{
		std::size_t index = 0;

		for (WMPGPlayerProfile& player : current.players)
			{
			if (cancelled()) throw std::runtime_error("Chargement annule.");

			report("Detail joueur " + std::to_string(index + 1) + " / " + std::to_string(current.players.size()), 0.55f + 0.35f * index / current.players.size());
			index++;

			if (!player.currentSeason.HasData())
				continue;

			const auto details = Fetch("/championship-player-stats/" + player.id + "/" + std::to_string(league.season), Access::Public, 12 * HOUR, false, options, dataSet);
			if (!details) continue;

			ApplyPlayerDetails(player, *details, championshipId);
			CollectFixtures(details->Get("championships").Get(league.championshipId).Get("total").Get("matches"), 0, fixtures);
			}
		}
	else if (competition.divisionStatus != 4 && competition.divisionStatus != 5)
		{
		// Mercato : detail cible sur les titulaires habituels qui ont manque des matchs, pour
		// distinguer blessures / suspensions (exclues du taux de titularisation) des choix de l'entraineur.
		constexpr std::size_t MAX_TARGETED_DETAILS = 150;

		std::vector<WMPGPlayerProfile*> targets;
		for (WMPGPlayerProfile& player : current.players)
			{
			const WMPGPlayerSeasonStats& season = player.currentSeason;
			if (season.matchesPlayed >= 1 && season.clubMatches > season.matchesPlayed && season.matchesStarted * 10 >= season.matchesPlayed * 6)
				targets.push_back(&player);
			}

		std::sort(targets.begin(), targets.end(), [](const WMPGPlayerProfile* a, const WMPGPlayerProfile* b) { return a->quotation > b->quotation; });
		if (targets.size() > MAX_TARGETED_DETAILS) targets.resize(MAX_TARGETED_DETAILS);

		for (std::size_t index = 0; index < targets.size(); ++index)
			{
			if (cancelled()) throw std::runtime_error("Chargement annule.");
			report("Absences des titulaires " + std::to_string(index + 1) + " / " + std::to_string(targets.size()), 0.55f + 0.35f * index / targets.size());

			WMPGPlayerProfile& player = *targets[index];
			const auto details = Fetch("/championship-player-stats/" + player.id + "/" + std::to_string(league.season), Access::Public, 12 * HOUR, false, options, dataSet);
			if (details)
				ApplyPlayerDetails(player, *details, championshipId);
			}
		}

	// --- Periode de la competition MPG ---------------------------------------------------
	report("Periode de la competition", 0.92f);

	int lastPlayedGameweek = 0;
	int firstUnplayedGameweek = 0;

	for (const auto& [id, fixture] : fixtures)
		{
		if (fixture.IsPlayed())
			lastPlayedGameweek = std::max(lastPlayedGameweek, fixture.gameweek);
		else if (firstUnplayedGameweek == 0 || fixture.gameweek < firstUnplayedGameweek)
			firstUnplayedGameweek = fixture.gameweek;
		}

	if (firstRealGameweek && (totalGameweeksWithPlayoffs || totalGameweeks))
		{
		const int total = totalGameweeksWithPlayoffs.value_or(*totalGameweeks);

		league.firstGameweek = *firstRealGameweek;
		league.lastGameweek = *firstRealGameweek + total - 1;
		league.playoffGameweeks = totalGameweeks && totalGameweeksWithPlayoffs ? *totalGameweeksWithPlayoffs - *totalGameweeks : 0;
		}
	else
		{
		// Ligue pas encore commencee : on deduit la duree des regles (aller simple / aller-retour, playoffs).
		const int regularGameweeks = (oneWay ? 1 : 2) * (league.coachCount - 1);

		league.firstGameweek = firstUnplayedGameweek > 0 ? firstUnplayedGameweek : (currentGameweek ? *currentGameweek : lastPlayedGameweek + 1);
		league.lastGameweek = league.firstGameweek + regularGameweeks + playoffGameweeks - 1;
		league.playoffGameweeks = playoffGameweeks;

		if (competition.type != WMPGCompetitionType::Tournament)
			dataSet.warnings.push_back("Journees de la competition deduites des regles de la ligue (debut = prochaine journee) : a verifier.");
		}

	league.firstGameweek = std::clamp(league.firstGameweek, 1, seasonGameweeks);
	league.lastGameweek = std::clamp(league.lastGameweek, league.firstGameweek, seasonGameweeks);

	// --- Tournoi : prix fixes, contraintes, duree ------------------------------------------
	if (competition.type == WMPGCompetitionType::Tournament && competitionJson)
		{
		report("Tournoi : joueurs eligibles", 0.91f);

		const Water::WUJson& json = *competitionJson;
		const Water::WUJson settings = json.Get("gameSettings");

		WMPGTournamentRules rules;
		rules.playersByClub = std::max(0, ToInt(settings.Get("playersByClub"), -1));
		rules.users = ToInt(json.Get("firstRoundUsersQuantity"), ToInt(json.Get("usersQuantity"), 0));
		rules.startingGameweek = ToInt(settings.Get("startingGameWeekNumber"), league.firstGameweek);
		for (int remaining = rules.users; remaining > 1; remaining = (remaining + 1) / 2)
			rules.rounds++;
		if (json.Get("hasPreliminaryRound").GetBool(false)) rules.rounds++;
		rules.rounds = std::max(1, rules.rounds);

		// Contraintes de l'organisateur.
		std::set<std::string> excludedClubs;
		std::set<std::string> excludedCountries;
		if (settings.Get("excludedChampionshipClubsIds").IsArray())
			for (const Water::WUJson& club : settings.Get("excludedChampionshipClubsIds").GetArray())
				excludedClubs.insert(ToString(club));
		if (settings.Get("excludedCountryCodes").IsArray())
			for (const Water::WUJson& country : settings.Get("excludedCountryCodes").GetArray())
				excludedCountries.insert(ToString(country));

		const int minAge = ToInt(settings.Get("minPlayersAge"), -1);
		const int maxAge = ToInt(settings.Get("maxPlayersAge"), -1);
		const int minQuotation = ToInt(settings.Get("minPlayersQuotation"), -1);
		const int maxQuotation = ToInt(settings.Get("maxPlayersQuotation"), -1);
		const std::string referenceDate = ToString(json.Get("ageCalculationReferenceDate"));

		rules.constraints.push_back("Budget " + std::to_string(league.budget) + ", effectif de " + std::to_string(league.minimumPlayers[0] + league.minimumPlayers[1] + league.minimumPlayers[2] + league.minimumPlayers[3])
			+ " joueurs (" + std::to_string(league.minimumPlayers[0]) + " G, " + std::to_string(league.minimumPlayers[1]) + " D, " + std::to_string(league.minimumPlayers[2]) + " M, " + std::to_string(league.minimumPlayers[3]) + " A)");
		rules.constraints.push_back(rules.playersByClub > 0 ? std::to_string(rules.playersByClub) + " joueurs max par club" : "Pas de limite de joueurs par club");
		if (!excludedClubs.empty())
			{
			std::string names;
			for (const std::string& id : excludedClubs)
				names += (names.empty() ? "" : ", ") + (allClubs.contains(id) ? allClubs.at(id).name : id);
			rules.constraints.push_back("Clubs interdits : " + names);
			}
		if (!excludedCountries.empty())
			{
			std::string codes;
			for (const std::string& code : excludedCountries) codes += (codes.empty() ? "" : ", ") + code;
			rules.constraints.push_back("Nationalites interdites : " + codes);
			}
		if (minAge > 0 || maxAge > 0)
			rules.constraints.push_back("Age : " + (minAge > 0 ? std::to_string(minAge) : std::string("-")) + " a " + (maxAge > 0 ? std::to_string(maxAge) : std::string("-")) + " ans");
		if (minQuotation > 0 || maxQuotation > 0)
			rules.constraints.push_back("Cote : " + (minQuotation > 0 ? std::to_string(minQuotation) : std::string("-")) + " a " + (maxQuotation > 0 ? std::to_string(maxQuotation) : std::string("-")));

		// Age a la date de reference (AAAA-MM-JJ).
		auto ageAt = [&](const std::string& birthDate) -> int
			{
			if (birthDate.size() < 10 || referenceDate.size() < 10) return -1;
			const int years = std::atoi(referenceDate.substr(0, 4).c_str()) - std::atoi(birthDate.substr(0, 4).c_str());
			return referenceDate.substr(5, 5) < birthDate.substr(5, 5) ? years - 1 : years;
			};

		std::optional<Water::WUJson> available;
		if (competition.IsSimulatedTournament())
			{
			// Simulation : tout le championnat, au prix de la cote.
			std::string list = "{\"availablePlayers\":[";
			for (const WMPGPlayerProfile& player : current.players)
				list += (list.back() == '[' ? "" : ",") + std::string("{\"id\":\"") + player.id + "\",\"clubId\":\"" + player.clubId + "\",\"quotation\":" + std::to_string(player.quotation) + "}";
			available = Water::WUJson::Parse(list + "]}");
			rules.constraints.push_back("Simulation : tous les joueurs du championnat, prix = cote");
			}
		else
			available = Fetch("/tournament/" + competition.id + "/available-players", Access::Authenticated, 30 * MINUTE, true, options, dataSet);
		int refused = 0;

		for (const Water::WUJson& entry : available->Get("availablePlayers").GetArray())
			{
			const std::string id = ToString(entry.Get("id"));
			const int quotation = ToInt(entry.Get("quotation"), 0);
			const int age = ageAt(ToString(entry.Get("birthDate")));

			const bool allowed = !excludedClubs.contains(ToString(entry.Get("clubId")))
				&& !excludedCountries.contains(ToString(entry.Get("countryCode")))
				&& (minAge <= 0 || age < 0 || age >= minAge) && (maxAge <= 0 || age < 0 || age <= maxAge)
				&& (minQuotation <= 0 || quotation >= minQuotation) && (maxQuotation <= 0 || quotation <= maxQuotation);

			if (!allowed) { refused++; continue; }
			// Prix propre au tournoi s'il est fourni, sinon la cote (verifie : les equipes aleatoires de MPG
			// tiennent alors dans le budget en cotes).
			if (!id.empty())
				rules.prices[id] = entry.Get("price").IsNumber() ? ToInt(entry.Get("price")) : quotation;
			}

		if (refused > 0)
			dataSet.warnings.push_back(std::to_string(refused) + " joueur(s) proposes par MPG exclus par les contraintes du tournoi.");

		// Elimination directe : chaque tour se joue sur une journee ; les premiers comptent le plus
		// (il faut les passer pour jouer les suivants).
		constexpr int EVALUATED_ROUNDS = 4;
		league.firstGameweek = std::clamp(rules.startingGameweek, 1, seasonGameweeks);
		league.lastGameweek = std::clamp(league.firstGameweek + std::min(rules.rounds, EVALUATED_ROUNDS) - 1, league.firstGameweek, seasonGameweeks);
		league.playoffGameweeks = 0;
		rules.constraints.push_back("Debut J" + std::to_string(league.firstGameweek) + ", " + std::to_string(rules.rounds) + " tours a elimination directe (" + std::to_string(rules.users)
			+ " coachs) ; calendrier evalue sur J" + std::to_string(league.firstGameweek) + " a J" + std::to_string(league.lastGameweek));

		mercato.remainingBudget = league.budget;
		mercato.ownedPlayers.clear();
		mercato.unavailablePlayerIds.clear();
		dataSet.tournament = std::move(rules);
		}

	// --- Matchs journee par journee ----------------------------------------------------
	// Toute la saison jusqu'a la fin de la periode : resultats passes (force des clubs,
	// avec domicile / exterieur) et affiches a venir (calendrier).
	auto hasFixturesFor = [&](int gameweek)
		{
		for (const auto& [id, fixture] : fixtures)
			if (fixture.gameweek == gameweek)
				return true;
		return false;
		};

	if (m_client.IsAuthenticated())
		{
		int missing = 0;

		for (int gameweek = 1; gameweek <= league.lastGameweek; ++gameweek)
			{
			if (cancelled()) throw std::runtime_error("Chargement annule.");

			report("Matchs J" + std::to_string(gameweek), 0.92f + 0.07f * gameweek / std::max(1, league.lastGameweek));

			// Journees passees : resultats definitifs, cache long.
			const long long maxAge = gameweek < lastPlayedGameweek ? 30 * DAY : 6 * HOUR;
			const std::string path = "/championship-matches/" + league.championshipId + "/season/" + std::to_string(league.season) + "/game-week/" + std::to_string(gameweek);

			if (const auto matches = Fetch(path, Access::Authenticated, maxAge, false, options, dataSet))
				CollectFixtures(*matches, gameweek, fixtures);

			if (gameweek >= league.firstGameweek && !hasFixturesFor(gameweek)) missing++;
			}

		if (missing > 0)
			dataSet.warnings.push_back(std::to_string(missing) + " journee(s) de la periode sans affiche connue (playoffs, tirage a venir...) : facteur calendrier neutre pour ces journees.");
		}

	// --- Statuts MPG pour la prochaine journee ---------------------------------------------
	if (m_client.IsAuthenticated())
		{
		report("Blessures et suspensions", 0.99f);

		const int nextGameweek = firstUnplayedGameweek > 0 ? firstUnplayedGameweek : (currentGameweek ? *currentGameweek : lastPlayedGameweek + 1);
		std::map<std::string, int> statuses;

		const std::string seasonPath = "/championship-players-statuses/" + league.championshipId + "/season/" + std::to_string(league.season) + "/game-week/" + std::to_string(nextGameweek);

		if (const auto json = Fetch(seasonPath, Access::Authenticated, HOUR, false, options, dataSet))
			CollectStatuses(*json, statuses);

		if (statuses.empty())
			if (const auto json = Fetch("/championship-players-statuses/" + league.championshipId + "/current-game-week/matches", Access::Authenticated, HOUR, false, options, dataSet))
				CollectStatuses(*json, statuses);

		if (!statuses.empty())
			{
			// Source officielle : remplace le statut deduit du dernier match.
			for (WMPGPlayerProfile& player : current.players)
				{
				const auto iterator = statuses.find(player.id);
				player.availability = iterator != statuses.end() ? ToAvailability(iterator->second) : WMPGPlayerAvailability::Available;
				}
			}
		else
			dataSet.warnings.push_back("Statuts MPG (blessures, suspensions) indisponibles : un titulaire habituel absent du dernier match est considere comme absent.");
		}

	for (auto& [id, fixture] : fixtures)
		dataSet.fixtures.push_back(fixture);

	std::sort(dataSet.fixtures.begin(), dataSet.fixtures.end(), [](const WMPGFixture& a, const WMPGFixture& b)
		{
		return a.gameweek != b.gameweek ? a.gameweek < b.gameweek : a.date < b.date;
		});

	// --- Clubs du championnat et bilans --------------------------------------------------
	std::set<std::string> clubIds;
	for (const WMPGPlayerProfile& player : current.players) clubIds.insert(player.clubId);

	const auto currentClubStats = ClubStatsFromPool(current.players, current.goalsConceded, league.season);
	const auto previousClubStats = ClubStatsFromPool(previous.players, previous.goalsConceded, league.season - 1);

	// Les resultats ne servent au bilan des clubs que s'ils couvrent (presque) toute la saison :
	// le pool ne fournit que les 3 derniers matchs de chaque club.
	std::size_t playedFixtures = 0;
	for (const WMPGFixture& fixture : dataSet.fixtures)
		if (fixture.IsPlayed())
			playedFixtures++;

	const double expectedPlayedFixtures = lastPlayedGameweek * clubIds.size() / 2.0;
	const bool hasPlayedFixtures = expectedPlayedFixtures > 0.0 && playedFixtures >= 0.8 * expectedPlayedFixtures;

	for (const std::string& id : clubIds)
		{
		WMPGClubProfile club = allClubs.contains(id) ? allClubs[id] : WMPGClubProfile{};
		club.id = id;
		if (club.name.empty()) club.name = id;

		// Sans resultats de matchs, la saison en cours est reconstruite depuis le pool.
		if (!hasPlayedFixtures && currentClubStats.contains(id))
			club.currentSeason = currentClubStats.at(id);

		if (previousClubStats.contains(id) && previousClubStats.at(id).Matches() > 0)
			club.previousSeason = previousClubStats.at(id);

		dataSet.clubs[id] = club;
		}

	dataSet.players = std::move(current.players);

	// --- Journee en cours (preparation / direct) -------------------------------------------
	if (m_client.IsAuthenticated() && competition.type == WMPGCompetitionType::League && competitionJson && !competition.teamId.empty())
		{
		report("Journee en cours", 0.995f);

		MatchDayInputs inputs;
		inputs.competition = &competition;
		inputs.division = &*competitionJson;
		inputs.teams = std::move(coachTeams);
		inputs.currentGameweek = currentGameweek.value_or(0);
		inputs.totalGameweeks = totalGameweeksWithPlayoffs.value_or(totalGameweeks.value_or(0));
		inputs.firstRealGameweek = firstRealGameweek.value_or(0);
		inputs.oneWay = oneWay;

		LoadMatchDay(inputs, options, dataSet);
		}

	// --- Tournoi : match du tour en cours ---------------------------------------------------
	if (m_client.IsAuthenticated() && competition.type == WMPGCompetitionType::Tournament && !competition.IsSimulatedTournament() && competitionJson)
		{
		report("Match du tournoi", 0.995f);
		LoadTournamentMatchDay(competition, *competitionJson, options, dataSet);
		}

	// --- Encheres observees (MPGStats) : prix de marche et chances de remporter chaque joueur -----
	if (competition.type == WMPGCompetitionType::League)
		{
		report("Encheres MPGStats", 0.997f);
		WMPGAttachAuctionMarkets(dataSet, m_cache, options.forceRefresh);
		}

	dataSet.sourceDescription = "API MPG - championnat " + league.championshipId + ", saison " + std::to_string(league.season) + "-" + std::to_string(league.season + 1)
		+ " (" + std::to_string(dataSet.players.size()) + " joueurs, " + std::to_string(dataSet.fixtures.size()) + " matchs)";

	report("Termine", 1.0f);

	return dataSet;
	}

void WMPGApiDataProvider::LoadMatchDay(const MatchDayInputs& inputs, const WMPGLoadOptions& options, WMPGMercatoDataSet& dataSet) const
	{
	const WMPGCompetition& competition = *inputs.competition;
	const Water::WUJson& division = *inputs.division;

	WMPGMatchDay day;
	day.divisionId = competition.divisionId;
	day.myTeamId = competition.teamId;
	day.teams = inputs.teams;
	day.totalGameweeks = inputs.totalGameweeks;
	day.tieBreak = inputs.oneWay ? WMPGTieBreak::Attacker : WMPGTieBreak::Home;

	const Water::WUJson settings = division.Get("gameSettings");
	day.captainAvailable = settings.Get("captainAvailable").GetBool(true);

	const Water::WUJson bonusesRules = settings.Get("bonusesRules");
	for (const std::string& key : bonusesRules.GetKeys())
		if (const WMPGBonus bonus = WMPGBonusFromApiName(key); bonus != WMPGBonus::None)
			day.bonusesRules[bonus] = ToInt(bonusesRules.Get(key));

	// Etape : statut du dashboard, sinon celui de la division.
	int status = competition.divisionStatus;
	if (status == 0) status = ToInt(division.Get("status"));

	if (status == 5) day.phase = WMPGLeaguePhase::Finished;
	else if (status == 4) day.phase = competition.isLive ? WMPGLeaguePhase::Live : WMPGLeaguePhase::Preparation;
	else day.phase = WMPGLeaguePhase::Mercato;

	const int current = inputs.currentGameweek;
	const int liveGameweek = day.phase == WMPGLeaguePhase::Live || day.phase == WMPGLeaguePhase::Finished ? current : current - 1;
	const int preparedGameweek = day.phase == WMPGLeaguePhase::Live ? current + 1 : current;

	// Joueurs du pool (pour completer les compos lues par identifiant).
	std::map<std::string, const WMPGPlayerProfile*> profiles;
	for (const WMPGPlayerProfile& player : dataSet.players)
		profiles[player.id] = &player;

	const WMPGPlayerLookup lookup = [&](const std::string& id) -> std::optional<WMPGMatchPlayer>
		{
		const auto iterator = profiles.find(id);
		if (iterator == profiles.end()) return std::nullopt;

		WMPGMatchPlayer player;
		player.id = id;
		player.name = iterator->second->GetDisplayName();
		player.clubId = iterator->second->clubId;
		player.position = iterator->second->position;
		return player;
		};

	auto findMyMatch = [&](int gameweek, long long maxAge) -> std::optional<WMPGDivisionMatch>
		{
		if (gameweek < 1 || (day.totalGameweeks > 0 && gameweek > day.totalGameweeks))
			return std::nullopt;

		const auto json = Fetch("/division/" + day.divisionId + "/game-week/" + std::to_string(gameweek) + "/matches", Access::Authenticated, maxAge, false, options, dataSet);
		if (!json) return std::nullopt;

		for (WMPGDivisionMatch& match : WMPGParseDivisionMatches(*json))
			if (match.match.home.teamId == day.myTeamId || match.match.away.teamId == day.myTeamId)
				{
				if (match.divisionGameweek == 0) match.divisionGameweek = gameweek;
				match.match.tieBreak = day.tieBreak;
				return std::move(match);
				}

		return std::nullopt;
		};

	// --- Calendrier domicile / exterieur (mercato : simulation des effectifs candidats) ---
	// Affiches lues de la journee a preparer jusqu'a la premiere inconnue (10 au plus) ; en mercato
	// d'avant-saison, la division n'a souvent pas encore d'affiches : rien n'est lu, sans avertissement.
	{
	const std::size_t warnings = dataSet.warnings.size();
	const int first = day.phase == WMPGLeaguePhase::Mercato ? 1 : std::max(1, preparedGameweek);
	for (int gameweek = first; gameweek < first + 10; ++gameweek)
		{
		if (options.cancelRequested && options.cancelRequested->load()) break;
		const auto match = findMyMatch(gameweek, 12 * HOUR);
		if (!match) break;
		const int real = match->realGameweek > 0 ? match->realGameweek
			: (inputs.firstRealGameweek > 0 ? inputs.firstRealGameweek + gameweek - 1 : 0);
		if (real > 0) dataSet.league.homeByGameweek[real] = match->match.home.teamId == day.myTeamId;
		}
	dataSet.warnings.resize(warnings);
	}

	if (day.phase == WMPGLeaguePhase::Mercato)
		{
		dataSet.matchDay = std::move(day);
		return;
		}

	// --- Journee en cours ou derniere journee jouee ---
	if (auto match = findMyMatch(liveGameweek, FRESH))
		{
		// Le detail porte les notes en direct et l'avancement des matchs reels.
		if (match->status != WMPGDivisionMatchStatus::Finished)
			if (const auto detail = Fetch("/division-match/" + match->id, Access::Authenticated, FRESH, false, options, dataSet))
				{
				WMPGDivisionMatch parsed = WMPGParseDivisionMatch(*detail);
				if (parsed.divisionGameweek == 0) parsed.divisionGameweek = liveGameweek;
				parsed.match.tieBreak = day.tieBreak;
				match = std::move(parsed);
				}

		day.liveMatch = std::move(match);
		}

	// --- Journee a preparer ---
	if (day.phase != WMPGLeaguePhase::Finished)
		if (const auto match = findMyMatch(preparedGameweek, FRESH))
			{
			day.divisionMatchId = match->id;
			day.divisionGameweek = preparedGameweek;
			day.realGameweek = match->realGameweek > 0 ? match->realGameweek
				: (inputs.firstRealGameweek > 0 ? inputs.firstRealGameweek + preparedGameweek - 1 : 0);
			day.home = match->match.home.teamId == day.myTeamId;
			day.opponentTeamId = day.home ? match->match.away.teamId : match->match.home.teamId;

			// Detail match par match des deux effectifs : raison de chaque absence (blessure,
			// suspension), pour ne compter le temps de jeu que sur les matchs ou le joueur etait disponible.
			std::set<std::string> squadIds;
			for (const std::string& teamId : { day.myTeamId, day.opponentTeamId })
				if (const WMPGCoachTeam* team = day.FindTeam(teamId))
					squadIds.insert(team->squad.begin(), team->squad.end());

			const int championship = std::atoi(dataSet.league.championshipId.c_str());
			for (WMPGPlayerProfile& player : dataSet.players)
				{
				if (!squadIds.count(player.id) || player.currentSeason.matchesComplete || !player.currentSeason.HasData())
					continue;
				if (options.cancelRequested && options.cancelRequested->load())
					break;

				if (const auto details = Fetch("/championship-player-stats/" + player.id + "/" + std::to_string(dataSet.league.season), Access::Public, 12 * HOUR, false, options, dataSet))
					ApplyPlayerDetails(player, *details, championship);
				}

			// Compo enregistree sur MPG et bonus restants.
			const std::string path = "/division/" + day.divisionId + "/match/" + match->id + "/team/" + day.myTeamId + "/match-team-formation";
			if (const auto json = Fetch(path, Access::Authenticated, FRESH, false, options, dataSet))
				{
				WMPGMatch scratch;
				const WMPGFormationInfo info = WMPGParseFormation(*json, scratch, lookup);

				WMPGLineupIds lineup = WMPGToLineupIds(scratch, info.sheet);
				if (std::any_of(lineup.starters.begin(), lineup.starters.end(), [](const std::string& id) { return !id.empty(); }))
					day.savedLineup = std::move(lineup);

				day.availableBonuses = info.availableBonuses;
				day.liveSubstitutesAvailable = info.sheet.liveSubstitutes;
				}

			if (day.availableBonuses.empty())
				if (const WMPGCoachTeam* team = day.FindTeam(day.myTeamId))
					day.availableBonuses = team->bonuses;

			// Matchs suivants : un bonus garde vaut ce qu'il rapportera plus tard (calendrier MPG fixe).
			const bool hasBonus = std::any_of(day.availableBonuses.begin(), day.availableBonuses.end(), [](const auto& entry) { return entry.first != WMPGBonus::None && entry.second > 0; });
			if (hasBonus)
				for (int gameweek = preparedGameweek + 1; day.totalGameweeks > 0 && gameweek <= day.totalGameweeks; ++gameweek)
					{
					if (options.cancelRequested && options.cancelRequested->load()) break;
					const auto future = findMyMatch(gameweek, 12 * HOUR);
					if (!future) continue;   // Playoffs : affiche inconnue.

					WMPGMatchDay::FutureMatch entry;
					entry.divisionGameweek = gameweek;
					entry.realGameweek = future->realGameweek > 0 ? future->realGameweek
						: (inputs.firstRealGameweek > 0 ? inputs.firstRealGameweek + gameweek - 1 : 0);
					entry.home = future->match.home.teamId == day.myTeamId;
					entry.opponentTeamId = entry.home ? future->match.away.teamId : future->match.home.teamId;
					day.futureMatches.push_back(entry);
					}

			// Compo de l'adversaire a la journee precedente.
			if (day.liveMatch)
				{
				const std::string previousPath = "/match-team-formations/division-match/" + day.liveMatch->id + "/previous-formations-by-teams";
				if (const auto json = Fetch(previousPath, Access::Authenticated, FRESH, false, options, dataSet))
					{
					const Water::WUJson formation = json->Get(day.opponentTeamId);
					if (formation.IsObject())
						{
						WMPGMatch scratch;
						const WMPGFormationInfo info = WMPGParseFormation(formation, scratch, lookup);
						day.opponentPreviousLineup = WMPGToLineupIds(scratch, info.sheet);
						}
					}
				}
			}

	dataSet.matchDay = std::move(day);
	}

// Tournoi auquel on est inscrit : match du tour en cours (elimination directe, terrain neutre).
void WMPGApiDataProvider::LoadTournamentMatchDay(const WMPGCompetition& competition, const Water::WUJson& tournament, const WMPGLoadOptions& options, WMPGMercatoDataSet& dataSet) const
	{
	if (!tournament.Get("userJoined").GetBool(false))
		return;

	const Water::WUJson settings = tournament.Get("gameSettings");
	const int startingGameweek = ToInt(settings.Get("startingGameWeekNumber"), 0);

	const auto team = Fetch("/tournament/" + competition.id + "/team", Access::Authenticated, FRESH, false, options, dataSet);
	const auto coach = Fetch("/tournament/" + competition.id + "/coach", Access::Authenticated, FRESH, false, options, dataSet);
	if (!team || !coach || startingGameweek <= 0)
		return;

	const int nextGameweek = ToInt(coach->Get("nextGameWeek").Get("gameWeekNumber"), startingGameweek);
	int round = std::max(1, nextGameweek - startingGameweek + 1);

	// Pendant la journee en cours, nextGameWeek peut deja designer la suivante : repli sur le tour precedent.
	std::optional<Water::WUJson> myMatch = Fetch("/tournament/" + competition.id + "/round/" + std::to_string(round) + "/my-match", Access::Authenticated, FRESH, false, options, dataSet);
	if ((!myMatch || !myMatch->Get("id").IsString()) && round > 1)
		{
		round--;
		myMatch = Fetch("/tournament/" + competition.id + "/round/" + std::to_string(round) + "/my-match", Access::Authenticated, FRESH, false, options, dataSet);
		}
	if (!myMatch || !myMatch->Get("id").IsString())
		{
		dataSet.warnings.push_back("Tournoi : aucun match trouve pour le tour " + std::to_string(round) + " (equipe eliminee ?).");
		return;
		}

	WMPGMatchDay day;
	day.tournament = true;
	day.divisionId = competition.id;
	day.myTeamId = ToString(team->Get("id"));
	day.divisionMatchId = ToString(myMatch->Get("id"));
	day.divisionGameweek = round;
	day.totalGameweeks = dataSet.tournament ? dataSet.tournament->rounds : 0;
	day.realGameweek = ToInt(myMatch->Get("championshipGameWeekNumber"), nextGameweek);
	day.tieBreak = WMPGTieBreak::Attacker;     // Terrain neutre : l'attaquant gagne les egalites.
	day.captainAvailable = settings.Get("captainAvailable").GetBool(true);

	// Equipes : effectifs des deux coachs.
	for (const char* side : { "home", "away" })
		{
		const Water::WUJson json = myMatch->Get(side);
		WMPGCoachTeam coachTeam;
		coachTeam.id = ToString(json.Get("teamId"));
		coachTeam.name = ToString(json.Get("username"));
		coachTeam.abbreviation = ToString(json.Get("abbreviation"));
		const Water::WUJson squad = json.Get("squad");
		for (const std::string& key : squad.GetKeys())
			coachTeam.squad.push_back(key);

		if (coachTeam.id == day.myTeamId) day.home = std::string(side) == "home";
		else day.opponentTeamId = coachTeam.id;
		day.teams[coachTeam.id] = std::move(coachTeam);
		}

	// Statut du match : 0 a venir, sinon en cours ou termine.
	const int status = ToInt(myMatch->Get("status"), 0);
	day.phase = status == 0 ? WMPGLeaguePhase::Preparation : WMPGLeaguePhase::Live;

	std::map<std::string, const WMPGPlayerProfile*> profiles;
	for (const WMPGPlayerProfile& player : dataSet.players)
		profiles[player.id] = &player;

	const WMPGPlayerLookup lookup = [&](const std::string& id) -> std::optional<WMPGMatchPlayer>
		{
		const auto iterator = profiles.find(id);
		if (iterator == profiles.end()) return std::nullopt;

		WMPGMatchPlayer player;
		player.id = id;
		player.name = iterator->second->GetDisplayName();
		player.clubId = iterator->second->clubId;
		player.position = iterator->second->position;
		return player;
		};

	if (day.phase == WMPGLeaguePhase::Live)
		{
		if (const auto detail = Fetch("/tournament-match/" + day.divisionMatchId, Access::Authenticated, FRESH, false, options, dataSet))
			{
			WMPGDivisionMatch match = WMPGParseDivisionMatch(*detail);
			match.divisionGameweek = round;
			match.match.tieBreak = day.tieBreak;
			day.liveMatch = std::move(match);
			}
		}
	else
		{
		// Detail match par match des deux effectifs (absences sur blessure / suspension).
		std::set<std::string> squadIds;
		for (const auto& [id, coachTeam] : day.teams)
			squadIds.insert(coachTeam.squad.begin(), coachTeam.squad.end());

		const int championship = std::atoi(dataSet.league.championshipId.c_str());
		for (WMPGPlayerProfile& player : dataSet.players)
			{
			if (!squadIds.count(player.id) || player.currentSeason.matchesComplete || !player.currentSeason.HasData())
				continue;
			if (options.cancelRequested && options.cancelRequested->load())
				break;

			if (const auto details = Fetch("/championship-player-stats/" + player.id + "/" + std::to_string(dataSet.league.season), Access::Public, 12 * HOUR, false, options, dataSet))
				ApplyPlayerDetails(player, *details, championship);
			}

		// Compo enregistree sur MPG pour ce match.
		const std::string path = "/tournament/" + competition.id + "/match/" + day.divisionMatchId + "/team/" + day.myTeamId + "/match-team-formation";
		if (const auto json = Fetch(path, Access::Authenticated, FRESH, false, options, dataSet))
			{
			WMPGMatch scratch;
			const WMPGFormationInfo info = WMPGParseFormation(*json, scratch, lookup);

			WMPGLineupIds lineup = WMPGToLineupIds(scratch, info.sheet);
			if (std::any_of(lineup.starters.begin(), lineup.starters.end(), [](const std::string& id) { return !id.empty(); }))
				day.savedLineup = std::move(lineup);
			}
		}

	dataSet.matchDay = std::move(day);
	}
