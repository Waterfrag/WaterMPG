#include "WMPGApiDataProvider.h"

// Collecte API MPG : voir WMPGApiDataProvider.h pour la sequence de chargement.
// Les reponses de l'API ne sont pas documentees : la lecture est volontairement tolerante
// (champs absents, nombres en chaines, formes alternatives) et chaque format suppose est
// note au point de lecture.

#include "WMPGClient.h"
#include "WMPGClubEloSource.h"
#include "WMPGCorrections.h"
#include "WMPGMatchParser.h"
#include "WMPGStatsSource.h"
#include "WMPGBetinfSource.h"

#include <WUJson.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <ctime>
#include <functional>
#include <future>
#include <iterator>
#include <map>
#include <memory>
#include <set>
#include <stdexcept>

namespace
	{
	// Durees de validite du cache (secondes), passees a Fetch.
	// FRESH : effectifs, compos, matchs en direct, toujours relus sur MPG au chargement (le cache ne sert
	// qu'en secours si l'appel echoue).
	constexpr long long FRESH = 0;
	constexpr long long MINUTE = 60;
	constexpr long long HOUR = 60 * MINUTE;
	constexpr long long DAY = 24 * HOUR;

	// --- Lecture tolerante -------------------------------------------------------

	// Entier depuis un nombre (arrondi) ou une chaine numerique ; defaultValue sinon.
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

	// Nom de club : chaine, ou objet localise { "fr-FR": ..., "en-GB": ... } (francais de preference).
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

	// Saison par defaut d'apres la date locale : la saison AAAA commence en juillet AAAA
	// (remplacee par championships/active quand il repond).
	int CurrentSeasonFromDate()
		{
		const std::time_t now = std::time(nullptr);
		std::tm local = {};
		localtime_s(&local, &now);

		const int year = local.tm_year + 1900;
		return local.tm_mon + 1 >= 7 ? year : year - 1;
		}

	// Date UTC il y a hoursAgo heures, au format des dates de match (AAAA-MM-JJTHH:MM:SS) : comparable
	// en texte.
	std::string UtcDateHoursAgo(int hoursAgo)
		{
		const std::time_t then = std::time(nullptr) - static_cast<std::time_t>(hoursAgo) * 3600;
		std::tm utc = {};
		gmtime_s(&utc, &then);
		char buffer[32];
		std::strftime(buffer, sizeof(buffer), "%Y-%m-%dT%H:%M:%S", &utc);
		return buffer;
		}

	// Poste MPG (champ "position") : 1 gardien, 2 defenseur, 3 milieu, 4 attaquant.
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

	// Poste fin MPG (champ "ultraPosition") : 10 G, 20 DC, 21 DL, 30 MD, 31 MO, 40 A.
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

	// Club d'un cote de match : { clubId }, { id } ou { club: { id } } selon la ressource.
	std::string SideClubId(const Water::WUJson& side)
		{
		std::string id = ToString(side.Get("clubId"));
		if (id.empty()) id = ToString(side.Get("id"));
		if (id.empty() && side.Get("club").IsObject()) id = ToString(side.Get("club").Get("id"));
		return id;
		}

	// Parcourt recursivement une reponse de forme inconnue et collecte tous les
	// objets qui ressemblent a un match : { home: { clubId }, away: { clubId } }.
	// Sert pour le calendrier, le pool (nearestMatches), le detail joueur et les matchs par journee.
	// Journee : gameWeekNumber / gameWeek du match, sinon "number" d'un noeud parent de journee,
	// sinon inheritedGameweek. Dedoublonnage par identifiant de match (matchId, id, sinon
	// journee_dom_ext) ; une version jouee (avec score) remplace une version sans score.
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
			fixture.realGameweek = gameweek;
			fixture.championshipId = ToInt(node.Get("championshipId"), 0);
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

	// --- Ligue Super : joueurs de plusieurs championnats ----------------------------------
	// Chaque journee de la Ligue Super reprend une journee de chaque championnat (verifie 2026-12 :
	// J15 = L1 J15, PL J19, Liga J18, Serie A J17) ; les autres journees reelles ne comptent pas.
	// Les matchs et les prestations des joueurs portent la journee de leur championnat : on les
	// renumerote dans celle de la competition.

	// Journee de la competition de chaque match, d'apres /championship-calendar (gameWeeks.N.matchesIds).
	std::map<std::string, int> CalendarGameweeks(const Water::WUJson& calendar)
		{
		std::map<std::string, int> result;
		const Water::WUJson gameweeks = calendar.Get("gameWeeks");
		if (!gameweeks.IsObject()) return result;

		for (const std::string& key : gameweeks.GetKeys())
			{
			const Water::WUJson ids = gameweeks.Get(key).Get("matchesIds");
			const int gameweek = std::atoi(key.c_str());
			if (gameweek <= 0 || !ids.IsArray()) continue;
			for (const Water::WUJson& id : ids.GetArray())
				result[ToString(id)] = gameweek;
			}
		return result;
		}

	// Vrai si des matchs appartiennent a un autre championnat que celui de la competition.
	bool IsMultiChampionship(const std::map<std::string, WMPGFixture>& fixtures, int championshipId)
		{
		return std::any_of(fixtures.begin(), fixtures.end(), [&](const auto& entry)
			{
			return entry.second.championshipId > 0 && entry.second.championshipId != championshipId;
			});
		}

	// Journee de la competition de chaque journee reelle, par club.
	using ClubGameweeks = std::map<std::string, std::map<int, int>>;

	ClubGameweeks BuildClubGameweeks(const std::map<std::string, WMPGFixture>& fixtures)
		{
		ClubGameweeks result;
		for (const auto& [id, fixture] : fixtures)
			for (const std::string& club : { fixture.homeClubId, fixture.awayClubId })
				result[club][fixture.realGameweek] = fixture.gameweek;
		return result;
		}

	// Renumerote les prestations d'un joueur (journees de son championnat) dans la competition.
	// Une journee reelle absente de la competition est rattachee a la journee de la competition
	// precedente : le match compte toujours pour la forme et le temps de jeu, dans l'ordre.
	void RemapMatches(WMPGPlayerSeasonStats& season, const std::string& clubId, const std::function<const std::map<int, int>* (const std::string&)>& gameweeksOf)
		{
		const std::map<int, int>* own = gameweeksOf(clubId);

		for (WMPGPlayerMatchStats& match : season.matches)
			{
			if (own)
				if (const auto found = own->find(match.gameweek); found != own->end()) { match.gameweek = found->second; continue; }

			// Joueur transfere en cours de saison : l'adversaire situe le match.
			if (const std::map<int, int>* opponent = gameweeksOf(match.opponentClubId))
				if (const auto found = opponent->find(match.gameweek); found != opponent->end()) { match.gameweek = found->second; continue; }

			if (own && !own->empty())
				{
				const auto next = own->lower_bound(match.gameweek);
				match.gameweek = next != own->begin() ? std::prev(next)->second : next->second;
				}
			}

		std::stable_sort(season.matches.begin(), season.matches.end(), [](const auto& a, const auto& b) { return a.gameweek < b.gameweek; });
		}

	// Championnat ou lire le detail d'un joueur (/championship-player-stats range ses matchs
	// sous son championnat reel, jamais sous la Ligue Super).
	int DetailChampionship(const WMPGMercatoDataSet& dataSet, const WMPGPlayerProfile& player)
		{
		if (const WMPGClubProfile* club = dataSet.FindClub(player.clubId); club && club->realChampionshipId > 0)
			return club->realChampionshipId;
		return std::atoi(dataSet.league.championshipId.c_str());
		}

	// --- Statuts (blessures, suspensions...) ---------------------------------------

	// Le jaune numero yellowCards de la saison (dans la competition), recu lors de la journee reelle realGameweek,
	// suspend-il pour le prochain match ? Regles 2026-27 (verifiees le 2026-12-20, sauf mention) :
	// - Liga : chaque cycle de 5 jaunes (5e, 10e, 15e...) ;
	// - Premier League : 5e avant la 19e journee, 10e avant la 32e, 15e ;
	// - Serie A : 5e (confirme), puis 10e, 14e, 17e et chacun a partir du 19e (non confirme) ;
	// - Ligue des champions : 4e, puis 6e, 8e... (nouvelle regle UEFA 2026-27, 3e/5e/7e avant) ;
	// - Ligue 1 / Ligue 2 : 5 jaunes, mais la suspension part du mardi suivant la commission de discipline
	//   (le 2e mercredi apres la journee) : pas le prochain match, non traite ici.
	bool YellowSuspends(int championshipId, int yellowCards, int realGameweek)
		{
		switch (championshipId)
			{
			case 2: return (yellowCards == 5 && realGameweek <= 19) || (yellowCards == 10 && realGameweek <= 32) || yellowCards == 15;
			case 3: return yellowCards > 0 && yellowCards % 5 == 0;
			case 5: return yellowCards == 5 || yellowCards == 10 || yellowCards == 14 || yellowCards == 17 || yellowCards >= 19;
			case 6: return yellowCards >= 4 && yellowCards % 2 == 0;
			default: return false;
			}
		}

	constexpr const char* PLAYER_ID_PREFIX = "mpg_championship_player_";

	bool IsPlayerId(const std::string& value)
		{
		return value.rfind(PLAYER_ID_PREFIX, 0) == 0;
		}

	// Statut MPG (enum playerStatuses de l'application web) -> disponibilite : WMPGAvailabilityFromMpgStatus
	// (WMPGCorrections), partage avec le post mortem.

	// Statut d'une entree de la liste : nombre, ou objet { status | playerStatus | performanceStatus }.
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

	// Bloc "stats" d'un joueur du pool (/championship-players-pool) : totaux de la saison
	// (totalMatches = matchs du club, totalPlayedMatches, totalStartedMatches, totalMinutesPlayed,
	// averageRating, totalGoals...) et nearestMatches.matches (derniers matchs et prochain match).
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
		result.yellowCards = ToInt(stats.Get("totalYellowCards"));
		result.redCards = ToInt(stats.Get("totalRedCards"));

		// Derniers matchs (3 en general) : sert a la forme recente.
		const Water::WUJson nearest = stats.Get("nearestMatches").Get("matches");

		if (nearest.IsArray())
			{
			for (const Water::WUJson& match : nearest.GetArray())
				{
				// Match pas encore joue (journee en cours) : pas de score, pas de note.
				if (!match.Get("home").Get("score").IsNumber() && !match.Get("away").Get("score").IsNumber())
					continue;

				// Match deja compte dans les totaux (cartons...) : statut ou note du joueur renseignes. Le pool est mis a
				// jour avec retard (constate : le lendemain d'un match, prochain match encore = ce match, sans score).
				if (ToInt(match.Get("status")) > 0 || match.Get("rating").IsNumber())
					result.countedUntil = std::max(result.countedUntil, ToString(match.Get("date")));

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

	// Joueur du pool : { id "mpg_championship_player_<n>", firstName, lastName, clubId, position,
	// ultraPosition, quotation (cote, au moins 1), stats }.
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

	// Detail match par match (/championship-player-stats/{id}/{season}) :
	// championships.{championnat reel}.total = { stats, matches: [ { gameWeekNumber, side, home/away
	// { score, goals: [ { scorerId, type } ] }, playerPerformance { status, compositionStatus,
	// minutesPlayed, rating, goals, assists, ownGoals } } ] }. Remplace les derniers matchs du pool
	// par la saison complete (matchesComplete) ; status >= 4 : raison de l'absence (4 blesse, 5 suspendu,
	// 6 hors du groupe). Les penaltys sont comptes d'apres les buts du match (type "penalty").
	void ApplySeasonDetails(WMPGPlayerSeasonStats& season, const std::string& playerId, const Water::WUJson& total)
		{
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
					if (ToString(goal.Get("scorerId")) == playerId && ToString(goal.Get("type")) == "penalty")
						entry.penaltyGoals++;
				}

			penaltyGoals += entry.penaltyGoals;

			if (entry.gameweek > 0)
				entries.push_back(entry);
			}

		std::sort(entries.begin(), entries.end(), [](const auto& a, const auto& b) { return a.gameweek < b.gameweek; });

		season.matches = std::move(entries);
		season.matchesComplete = true;
		season.penaltyGoals = penaltyGoals;

		const int minutes = ToInt(total.Get("stats").Get("totalMinutesPlayed"));
		if (minutes > 0) season.minutes = minutes;
		}

	void ApplyPlayerDetails(WMPGPlayerProfile& player, const Water::WUJson& root, int championshipId)
		{
		ApplySeasonDetails(player.currentSeason, player.id, root.Get("championships").Get(std::to_string(championshipId)).Get("total"));
		}

	// Detail de la saison precedente : championnat du club actuel, sinon (Ligue Super, joueur venu d'un autre
	// championnat) celui ou il a le plus de matchs. Faux si le detail compte moins de matchs notes que le pool.
	bool ApplyPreviousSeasonDetails(WMPGPlayerProfile& player, const Water::WUJson& root, int championshipId)
		{
		const Water::WUJson championships = root.Get("championships");
		const auto matchCount = [](const Water::WUJson& championship)
			{
			const Water::WUJson matches = championship.Get("total").Get("matches");
			return matches.IsArray() ? matches.GetArray().size() : std::size_t(0);
			};

		Water::WUJson best = championships.Get(std::to_string(championshipId));
		if (matchCount(best) == 0 && championships.IsObject())
			for (const std::string& id : championships.GetKeys())
				if (const Water::WUJson championship = championships.Get(id); matchCount(championship) > matchCount(best)) best = championship;
		if (matchCount(best) == 0) return false;

		WMPGPlayerSeasonStats season = *player.previousSeason;
		ApplySeasonDetails(season, player.id, best.Get("total"));
		if (std::count_if(season.matches.begin(), season.matches.end(), [](const WMPGPlayerMatchStats& match) { return match.rating.has_value(); }) < season.matchesPlayed)
			return false;
		player.previousSeason = std::move(season);
		return true;
		}

	// Detail d'un joueur charge apres coup (journee en cours) : son championnat reel, puis les
	// journees de la competition (Ligue Super).
	void ApplyDetailsInCompetition(WMPGPlayerProfile& player, const Water::WUJson& details, const WMPGMercatoDataSet& dataSet)
		{
		ApplyPlayerDetails(player, details, DetailChampionship(dataSet, player));

		RemapMatches(player.currentSeason, player.clubId, [&](const std::string& clubId) -> const std::map<int, int>*
			{
			const WMPGClubProfile* club = dataSet.FindClub(clubId);
			return club && !club->competitionGameweeks.empty() ? &club->competitionGameweeks : nullptr;
			});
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

	// Complete les joueurs d'une compo lue par identifiant (WMPGParseFormation) avec le pool : nom,
	// club, poste. Les profils sont pointes : players ne doit pas etre redimensionne tant que la
	// fonction sert.
	WMPGPlayerLookup PoolLookup(const std::vector<WMPGPlayerProfile>& players)
		{
		auto profiles = std::make_shared<std::map<std::string, const WMPGPlayerProfile*>>();
		for (const WMPGPlayerProfile& player : players)
			(*profiles)[player.id] = &player;

		return [profiles](const std::string& id) -> std::optional<WMPGMatchPlayer>
			{
			const auto iterator = profiles->find(id);
			if (iterator == profiles->end()) return std::nullopt;

			WMPGMatchPlayer player;
			player.id = id;
			player.name = iterator->second->GetDisplayName();
			player.clubId = iterator->second->clubId;
			player.position = iterator->second->position;
			return player;
			};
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

void WMPGApiDataProvider::LoadSquadDetails(const std::set<std::string>& squadIds, const WMPGLoadOptions& options, WMPGMercatoDataSet& dataSet) const
	{
	for (WMPGPlayerProfile& player : dataSet.players)
		{
		if (!squadIds.count(player.id) || player.currentSeason.matchesComplete || !player.currentSeason.HasData())
			continue;
		if (options.cancelRequested && options.cancelRequested->load())
			throw std::runtime_error("Chargement annule.");

		if (const auto details = Fetch("/championship-player-stats/" + player.id + "/" + std::to_string(dataSet.league.season), Access::Public, 12 * HOUR, false, options, dataSet))
			ApplyDetailsInCompetition(player, *details, dataSet);
		}
	}

// Saison precedente match par match (fenetre glissante des evaluations : WMPGMatchHistory) : une requete par joueur la
// premiere fois, puis cache sans limite d'age (saison terminee). Un detail incomplet (cache ecrit pendant la saison)
// est relu ; s'il le reste, le joueur garde ses totaux, repartis sur la saison.
void WMPGApiDataProvider::LoadPreviousSeasonDetails(std::vector<WMPGPlayerProfile>& players, int season, const std::function<int(const WMPGPlayerProfile&)>& championshipOf,
	const WMPGLoadOptions& options, WMPGMercatoDataSet& dataSet, const WMPGProgressCallback& progress) const
	{
	constexpr int THREADS = 4;          // Requetes simultanees.
	constexpr int MAX_FAILURES = 8;     // Au-dela (hors ligne...), on n'insiste pas.

	std::vector<WMPGPlayerProfile*> targets;
	for (WMPGPlayerProfile& player : players)
		if (player.previousSeason && player.previousSeason->matchesPlayed > 0) targets.push_back(&player);

	WMPGLoadOptions detailOptions = options;
	detailOptions.forceRefresh = false;

	std::atomic<std::size_t> next = 0;
	std::atomic<int> failures = 0, incomplete = 0;
	const auto cancelled = [&]() { return options.cancelRequested && options.cancelRequested->load(); };

	const auto work = [&](bool reports)
		{
		WMPGMercatoDataSet scratch;     // Avertissements de Fetch, regroupes en un seul plus bas.
		for (std::size_t index = next++; index < targets.size() && failures < MAX_FAILURES && !cancelled(); index = next++)
			{
			if (reports && progress)
				progress("Matchs de la saison precedente " + std::to_string(index + 1) + " / " + std::to_string(targets.size()), 0.9f);

			WMPGPlayerProfile& player = *targets[index];
			const std::string path = "/championship-player-stats/" + player.id + "/" + std::to_string(season);
			bool applied = false, read = false;
			for (const long long maxAge : { -1LL, 30 * DAY })
				if (!applied)
					if (const auto details = Fetch(path, Access::Public, maxAge, false, detailOptions, scratch))
						{
						read = true;
						applied = ApplyPreviousSeasonDetails(player, *details, championshipOf(player));
						}
			if (!read) failures++;
			else if (!applied) incomplete++;
			}
		};

	std::vector<std::future<void>> workers;
	for (int i = 1; i < THREADS; ++i) workers.push_back(std::async(std::launch::async, work, false));
	work(true);
	for (auto& worker : workers) worker.get();
	if (cancelled()) throw std::runtime_error("Chargement annule.");

	// Quelques details incomplets sont normaux (le pool et le detail ne comptent pas toujours pareil).
	if (failures > 0 || static_cast<std::size_t>(incomplete) * 20 > targets.size())
		dataSet.warnings.push_back("Saison precedente match par match : " + std::to_string(failures) + " joueur(s) illisible(s)"
			+ (failures >= MAX_FAILURES ? " (lecture abandonnee)" : "") + ", " + std::to_string(incomplete)
			+ " incomplet(s) ; leurs totaux N-1 sont repartis sur la saison.");
	}

std::optional<Water::WUJson> WMPGApiDataProvider::FetchPlayerDetails(const std::string& playerId, int season, std::string& error) const
	{
	WMPGMercatoDataSet scratch;   // Recoit les avertissements de Fetch.
	auto details = Fetch("/championship-player-stats/" + playerId + "/" + std::to_string(season), Access::Public, 12 * HOUR, false, WMPGLoadOptions{}, scratch);
	if (!details && !scratch.warnings.empty()) error = scratch.warnings.back();
	return details;
	}

void WMPGApiDataProvider::ApplyFetchedPlayerDetails(WMPGPlayerProfile& player, const Water::WUJson& details, const WMPGMercatoDataSet& dataSet)
	{
	ApplyDetailsInCompetition(player, details, dataSet);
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
	int divisionStatus = competition.divisionStatus;   // 3 : mercato en cours.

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

	// Champs lus : gameSettings { championshipId, budget, mode, isOneWay, arePlayoffsEnabled,
	// playoffsContestantsQuantity, squadRestrictions }, mercatoState.turn, usersTeams { userId: teamId }, liveState
	// { firstRealGameWeek, totalGameWeeks, totalGameWeeksWithPlayoffs, currentGameWeek }.
	// Un champ absent garde la valeur par defaut de WMPGLeagueContext.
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

		// "Limiter les effectifs" (verifie 2026-12-19, Calcio) : squadRestrictions absent si l'option est coupee,
		// sinon { totalMaximumPlayers } ou { byPositions { 1..4 { maximumPlayers } } } (bundle web).
		const Water::WUJson restrictions = settings.Get("squadRestrictions");
		if (restrictions.IsObject())
			{
			league.squadRestricted = true;
			if (restrictions.Get("totalMaximumPlayers").IsNumber())
				league.maximumSquadSize = ToInt(restrictions.Get("totalMaximumPlayers"));
			const Water::WUJson byPositions = restrictions.Get("byPositions");
			int total = 0;
			for (std::size_t position = 0; position < WMPG_POSITION_COUNT; ++position)
				{
				league.maximumPlayers[position] = std::max(0, ToInt(byPositions.Get(std::to_string(position + 1)).Get("maximumPlayers"), 0));
				total += league.maximumPlayers[position];
				}
			if (!restrictions.Get("totalMaximumPlayers").IsNumber() && total > 0 && std::ranges::all_of(league.maximumPlayers, [](int value) { return value > 0; }))
				league.maximumSquadSize = total;
			}

		// Playoffs : elimination directe entre N qualifies -> log2(N) journees.
		if (settings.Get("arePlayoffsEnabled").GetBool(false))
			{
			const int contestants = ToInt(settings.Get("playoffsContestantsQuantity"), 0);
			league.playoffContestants = contestants;
			for (int remaining = contestants; remaining > 1; remaining = (remaining + 1) / 2)
				playoffGameweeks++;
			}

		mercato.turn = std::max(1, ToInt(json.Get("mercatoState").Get("turn"), 1));
		if (competition.type == WMPGCompetitionType::League && json.Get("status").IsNumber()) divisionStatus = ToInt(json.Get("status"));

		// usersTeams { userId: teamId }. Pendant le mercato, une equipe pas encore creee chez MPG est donnee
		// par son seul numero (ex. 3 pour mpg_team_<ligue>_1_1_3, verifie 2026-12-17).
		const std::string divisionPrefix = "mpg_division_";
		const Water::WUJson usersTeams = json.Get("usersTeams");
		for (const std::string& user : usersTeams.GetKeys())
			{
			const Water::WUJson team = usersTeams.Get(user);
			std::string teamId = ToString(team);
			if (team.IsNumber() && competition.divisionId.rfind(divisionPrefix, 0) == 0)
				teamId = "mpg_team_" + competition.divisionId.substr(divisionPrefix.size()) + "_" + teamId;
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

	// Nombre de journees de la saison reelle : borne la periode de la competition.
	int seasonGameweeks = 38;
	league.season = CurrentSeasonFromDate();

	// { championships: { "<id>": { season, lastGameWeekNumber | gameWeeks } } }.
	if (const auto championships = Fetch("/championships/active", Access::Public, DAY, false, options, dataSet))
		{
		const Water::WUJson championship = championships->Get("championships").Get(league.championshipId);

		if (championship.IsObject())
			{
			league.season = ToInt(championship.Get("season"), league.season);
			// Une valeur nulle ou negative rendrait les std::clamp de la periode invalides (borne haute < 1).
			const int lastGameweek = ToInt(championship.Get("lastGameWeekNumber"), ToInt(championship.Get("gameWeeks"), seasonGameweeks));
			if (lastGameweek > 0) seasonGameweeks = lastGameweek;
			}
		}

	// --- Regles (effectif minimal) ------------------------------------------------
	// /rules : rules.modes.{mode}.squadComposition.byPositions.{1..4}.min (G, D, M, A).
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

	// /team/{id} : { name, abbreviation, bonuses { nomApi: stock }, squad { cle: { id, price } },
	// availableBudget | budget }. Notre equipe donne l'effectif possede (prix payes) et le budget
	// restant ; les autres, les joueurs deja pris. Une equipe illisible est ignoree (avertissement).
	auto readTeam = [&](const Water::WUJson* team, const std::string& teamId, bool mine)
		{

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
			// Pendant un tour de mercato, "bids" : [ { id, price, bidDate } ] = nos offres envoyees, et
			// availableBudget = budget - mises en cours. Les offres ne sont pas encore payees : le
			// budget restant pour le calcul les reintegre (verifie 2026-12-17).
			const Water::WUJson bids = team->Get("bids");
			if (bids.IsArray())
				for (const Water::WUJson& bid : bids.GetArray())
					if (std::string playerId = ToString(bid.Get("id")); !playerId.empty())
						mercato.pendingBids.push_back({ std::move(playerId), ToInt(bid.Get("price")), ToString(bid.Get("bidDate")) });

			if (team->Get("availableBudget").IsNumber()) mercato.remainingBudget = ToInt(team->Get("availableBudget")) + mercato.PendingBidsTotal();
			else if (team->Get("budget").IsNumber()) mercato.remainingBudget = ToInt(team->Get("budget"));
			}
		else if (team->Get("budget").IsNumber())
			mercato.opponentBudgets.push_back(ToInt(team->Get("budget")));
		};

	// Pendant le mercato, /team/{id} d'un adversaire repond 403 "divisionIsNotLive" (verifie 2026-12-17) :
	// /teams/division/{id} donne alors l'effectif (joueurs remportes aux tours precedents) et le budget
	// restant de chaque equipe. Sert aussi de secours si /team echoue en cours de saison.
	const bool inMercato = competition.type == WMPGCompetitionType::League && divisionStatus == 3;
	std::vector<Water::WUJson> divisionTeams;
	bool divisionTeamsLoaded = false;
	auto divisionTeam = [&](const std::string& teamId) -> const Water::WUJson*
		{
		if (!divisionTeamsLoaded && !competition.divisionId.empty())
			{
			divisionTeamsLoaded = true;
			if (const auto list = Fetch("/teams/division/" + competition.divisionId, Access::Authenticated, FRESH, false, options, dataSet); list && list->IsArray())
				divisionTeams = list->GetArray();
			}
		for (const Water::WUJson& team : divisionTeams)
			if (ToString(team.Get("id")) == teamId) return &team;
		return nullptr;
		};
	auto loadTeam = [&](const std::string& teamId, bool mine)
		{
		std::optional<Water::WUJson> team;
		if (mine || !inMercato)
			team = Fetch("/team/" + teamId, Access::Authenticated, FRESH, false, options, dataSet);
		if (team)
			readTeam(&*team, teamId, mine);
		else if (const Water::WUJson* fallback = mine ? nullptr : divisionTeam(teamId))
			readTeam(fallback, teamId, false);
		else if (!mine)
			dataSet.warnings.push_back("Effectif de l'equipe " + teamId + " illisible : ses joueurs sont supposes libres.");
		};

	if (!competition.teamId.empty())
		loadTeam(competition.teamId, true);

	for (const std::string& teamId : teamIds)
		if (teamId != competition.teamId)
			loadTeam(teamId, false);

	mercato.unavailablePlayerIds.assign(takenByOthers.begin(), takenByOthers.end());

	// --- Clubs ---------------------------------------------------------------------
	report("Clubs", 0.2f);

	// Tous les clubs connus de MPG (tous championnats) : { championshipClubs: { id: { name, shortName } } }.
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

	// Seule ressource indispensable : sans pool (ni en cache), le chargement echoue.
	const std::string poolPath = "/championship-players-pool/" + league.championshipId;
	const auto currentPool = Fetch(poolPath, Access::Public, 6 * HOUR, true, options, dataSet);
	PoolData current = ParsePool(*currentPool, league.season);

	// Mercato : la liste officielle des joueurs libres fait foi (secours si un effectif adverse manque).
	if (inMercato && !competition.divisionId.empty())
		if (const auto free = Fetch("/division/" + competition.divisionId + "/available-players", Access::Authenticated, FRESH, false, options, dataSet))
			{
			const Water::WUJson list = free->Get("availablePlayers");
			if (list.IsArray() && !list.GetArray().empty())
				{
				std::set<std::string> freeIds, excluded(mercato.unavailablePlayerIds.begin(), mercato.unavailablePlayerIds.end());
				for (const Water::WUJson& player : list.GetArray()) freeIds.insert(ToString(player.Get("id")));
				for (const WMPGOwnedPlayer& owned : mercato.ownedPlayers) excluded.insert(owned.playerId);
				int added = 0;
				for (const WMPGPlayerProfile& player : current.players)
					if (!freeIds.contains(player.id) && excluded.insert(player.id).second)
						{
						mercato.unavailablePlayerIds.push_back(player.id);
						++added;
						}
				if (added > 0)
					dataSet.warnings.push_back(std::to_string(added) + " joueur(s) absents de la liste des joueurs libres de la ligue, marques indisponibles.");
				}
			}

	if (current.players.empty())
		throw std::runtime_error("Le pool de joueurs du championnat " + league.championshipId + " est vide.");

	report("Joueurs (saison precedente)", 0.4f);

	PoolData previous;
	if (const auto previousPool = Fetch(poolPath + "?season=" + std::to_string(league.season - 1), Access::Public, 30 * DAY, false, options, dataSet))
		previous = ParsePool(*previousPool, league.season - 1);

	// Saison N-1 : totaux du pool ; les matchs sont lus un par un plus bas (LoadPreviousSeasonDetails).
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

	// Matchs reels par identifiant, completes au fil des etapes (calendrier, pool, detail joueur,
	// matchs par journee), puis copies dans dataSet.fixtures.
	std::map<std::string, WMPGFixture> fixtures;
	std::map<std::string, int> calendarGameweeks;

	if (m_client.IsAuthenticated())
		if (const auto calendar = Fetch("/championship-calendar/" + league.championshipId + "?season=" + std::to_string(league.season), Access::Authenticated, 6 * HOUR, false, options, dataSet))
			{
			CollectFixtures(*calendar, 0, fixtures);
			calendarGameweeks = CalendarGameweeks(*calendar);
			}

	// Matchs recents et prochains matchs presents dans le pool.
	CollectFixtures(*currentPool, 0, fixtures);

	// Ligue Super : championnat reel de chaque club, et matchs renumerotes dans la competition
	// (les matchs des journees reelles qu'elle ne reprend pas sont retires).
	const bool multiChampionship = IsMultiChampionship(fixtures, championshipId);
	std::map<std::string, int> clubChampionships;
	if (multiChampionship)
		for (const auto& [id, fixture] : fixtures)
			if (fixture.championshipId > 0)
				{
				clubChampionships[fixture.homeClubId] = fixture.championshipId;
				clubChampionships[fixture.awayClubId] = fixture.championshipId;
				}

	auto detailChampionship = [&](const WMPGPlayerProfile& player)
		{
		const auto found = clubChampionships.find(player.clubId);
		return found != clubChampionships.end() ? found->second : championshipId;
		};

	auto remapFixtures = [&]()
		{
		if (!multiChampionship || calendarGameweeks.empty()) return;
		for (auto iterator = fixtures.begin(); iterator != fixtures.end();)
			{
			const auto found = calendarGameweeks.find(iterator->first);
			if (found == calendarGameweeks.end()) { iterator = fixtures.erase(iterator); continue; }
			iterator->second.gameweek = found->second;
			++iterator;
			}
		};

	if (multiChampionship && calendarGameweeks.empty())
		dataSet.warnings.push_back("Championnat multiple (Ligue Super) sans calendrier MPG (connexion requise) : journees des championnats reels melangees, calendrier et forme peu fiables.");

	// --- Detail par joueur (optionnel) -----------------------------------------------
	// Option loadPlayerDetails : une requete par joueur ayant joue (plusieurs centaines, cache 12 h) ;
	// apporte aussi les resultats de tous les matchs de la saison.
	// Toujours actif en tournoi : sinon seuls des titulaires absents et les deux effectifs du match a venir seraient
	// detailles, et la note d'un joueur (donc l'effectif optimal) dependrait de l'equipe enregistree et de l'adversaire.
	if (options.loadPlayerDetails || competition.type == WMPGCompetitionType::Tournament)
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

			const int realChampionship = detailChampionship(player);
			ApplyPlayerDetails(player, *details, realChampionship);
			CollectFixtures(details->Get("championships").Get(std::to_string(realChampionship)).Get("total").Get("matches"), 0, fixtures);
			}
		}
	else if (divisionStatus != 4 && divisionStatus != 5)
		{
		// Mercato : detail cible sur les titulaires habituels qui ont manque des matchs, pour
		// distinguer blessures / suspensions (exclues du taux de titularisation) des choix de l'entraineur.
		// Cibles : au moins un match joue, au moins un match du club manque, titulaire dans >= 60 % de ses
		// matchs joues ; les 150 plus fortes cotes au plus. Hors mercato (saison en cours ou terminee),
		// seuls les effectifs du match a preparer sont detailles (LoadSquadDetails).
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
				ApplyPlayerDetails(player, *details, detailChampionship(player));
			}
		}

	LoadPreviousSeasonDetails(current.players, league.season - 1, detailChampionship, options, dataSet, progress);

	remapFixtures();

	// --- Periode de la competition MPG ---------------------------------------------------
	report("Periode de la competition", 0.92f);

	int lastPlayedGameweek = 0;
	int firstUnplayedGameweek = 0;

	// Match sans score commence depuis plus de 4 h : termine, resultat pas encore publie par la source (constate :
	// le pool de la Ligue Super donnait encore la J15 de Serie A, jouee, comme prochain match).
	// Il ne fait pas d'une journee terminee la prochaine journee (un match dure environ 2 h).
	const std::string staleDate = UtcDateHoursAgo(4);

	for (const auto& [id, fixture] : fixtures)
		{
		if (fixture.IsPlayed())
			lastPlayedGameweek = std::max(lastPlayedGameweek, fixture.gameweek);
		else if (!fixture.date.empty() && fixture.date < staleDate)
			continue;
		else if (firstUnplayedGameweek == 0 || fixture.gameweek < firstUnplayedGameweek)
			firstUnplayedGameweek = fixture.gameweek;
		}

	// Ligue lancee : liveState donne la premiere journee reelle et la duree (journee reelle de la
	// journee MPG n = firstRealGameWeek + n - 1).
	if (firstRealGameweek && (totalGameweeksWithPlayoffs || totalGameweeks))
		{
		const int total = totalGameweeksWithPlayoffs.value_or(totalGameweeks.value_or(0));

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
		report("Tournoi : joueurs eligibles", 0.92f);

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

		rules.constraints.push_back("Budget " + std::to_string(league.budget) + ", " + std::to_string(WMPGTournamentRules::MAXIMUM_SQUAD_SIZE) + " joueurs au plus, sans minimum par poste");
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

		// { availablePlayers: [ { id, clubId, countryCode, birthDate, quotation, price? } ] }. Indispensable
		// (pas de prix sans elle) : une reponse inattendue arrete le chargement avec un message clair.
		const Water::WUJson availablePlayers = available->Get("availablePlayers");
		if (!availablePlayers.IsArray())
			throw std::runtime_error("Tournoi : liste des joueurs eligibles illisible (availablePlayers absent de /tournament/" + competition.id + "/available-players).");

		int refused = 0;
		int ignoredPrices = 0;

		for (const Water::WUJson& entry : availablePlayers.GetArray())
			{
			const std::string id = ToString(entry.Get("id"));
			const int quotation = ToInt(entry.Get("quotation"), 0);
			const int age = ageAt(ToString(entry.Get("birthDate")));

			const bool allowed = !excludedClubs.contains(ToString(entry.Get("clubId")))
				&& !excludedCountries.contains(ToString(entry.Get("countryCode")))
				&& (minAge <= 0 || age < 0 || age >= minAge) && (maxAge <= 0 || age < 0 || age <= maxAge)
				&& (minQuotation <= 0 || quotation >= minQuotation) && (maxQuotation <= 0 || quotation <= maxQuotation);

			if (!allowed) { refused++; continue; }
			// Prix d'achat en tournoi = la cote, ni plus ni moins (verifie : les equipes de MPG sont payees
			// a la cote). Le champ "price" des tournois sponsorises est ignore.
			if (!id.empty())
				{
				if (entry.Get("price").IsNumber() && ToInt(entry.Get("price")) != quotation) ignoredPrices++;
				rules.prices[id] = std::max(1, quotation);
				}
			}

		if (refused > 0)
			dataSet.warnings.push_back(std::to_string(refused) + " joueur(s) proposes par MPG exclus par les contraintes du tournoi.");
		if (ignoredPrices > 0)
			dataSet.warnings.push_back(std::to_string(ignoredPrices) + " prix de tournoi different(s) de la cote : ramene(s) a la cote.");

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
		mercato.pendingBids.clear();
		mercato.opponentBudgets.clear();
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
				{
				CollectFixtures(*matches, gameweek, fixtures);
				remapFixtures();
				}

			if (gameweek >= league.firstGameweek && !hasFixturesFor(gameweek)) missing++;
			}

		if (missing > 0)
			dataSet.warnings.push_back(std::to_string(missing) + " journee(s) de la periode sans affiche connue (playoffs, tirage a venir...) : facteur calendrier neutre pour ces journees.");
		}

	// --- Ligue Super : prestations des joueurs dans les journees de la competition ----------
	ClubGameweeks clubGameweeks;
	if (multiChampionship && !calendarGameweeks.empty())
		{
		clubGameweeks = BuildClubGameweeks(fixtures);
		auto gameweeksOf = [&](const std::string& clubId) -> const std::map<int, int>*
			{
			const auto found = clubGameweeks.find(clubId);
			return found != clubGameweeks.end() ? &found->second : nullptr;
			};
		for (WMPGPlayerProfile& player : current.players)
			RemapMatches(player.currentSeason, player.clubId, gameweeksOf);
		}

	// --- Statuts MPG pour la prochaine journee ---------------------------------------------
	// /championship-players-statuses/{championnat}/season/{saison}/game-week/{journee} : { playerId: statut }
	// (1 incertain, 2 blesse, 3 suspendu, 4 / 5 match reporte / avance, 6 absent). Repli sur
	// .../current-game-week/matches. Sans aucune liste, le statut deduit du dernier match (pool) est garde.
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

		// Statuts de la journee precedente : MPG remplit la liste de la journee a venir progressivement
		// (constate : 16 joueurs listes en debut de semaine contre 75 la semaine d'avant).
		std::map<std::string, int> previousStatuses;
		const int previousGameweek = nextGameweek - 1;
		if (previousGameweek >= 1)
			if (const auto json = Fetch("/championship-players-statuses/" + league.championshipId + "/season/" + std::to_string(league.season) + "/game-week/" + std::to_string(previousGameweek),
				Access::Authenticated, HOUR, false, options, dataSet))
				CollectStatuses(*json, previousStatuses);

		if (!statuses.empty() || !previousStatuses.empty())
			{
			// Source officielle : remplace le statut deduit du dernier match. Un joueur absent de la liste
			// de la journee a venir garde son statut blesse / incertain / absent de la journee precedente
			// s'il n'a pas joue depuis (une suspension, elle, a ete purgee). Un joueur remis sans avoir
			// rejoue reste donc blesse jusqu'a ce que MPG complete sa liste.
			int carried = 0;
			for (WMPGPlayerProfile& player : current.players)
				{
				if (const auto iterator = statuses.find(player.id); iterator != statuses.end())
					{
					player.availability = WMPGAvailabilityFromMpgStatus(iterator->second);
					continue;
					}

				player.availability = WMPGPlayerAvailability::Available;

				const auto previous = previousStatuses.find(player.id);
				if (previous == previousStatuses.end() || (previous->second != 1 && previous->second != 2 && previous->second != 6))
					continue;

				const auto& matches = player.currentSeason.matches;
				const bool playedSince = std::any_of(matches.begin(), matches.end(), [&](const WMPGPlayerMatchStats& match)
					{
					return match.gameweek >= previousGameweek && match.played;
					});

				if (!playedSince)
					{
					player.availability = WMPGAvailabilityFromMpgStatus(previous->second);
					carried++;
					}
				}

			if (carried > 0)
				dataSet.warnings.push_back("Statuts MPG J" + std::to_string(nextGameweek) + " incomplets : " + std::to_string(carried)
					+ " blessure(s) / absence(s) de la J" + std::to_string(previousGameweek) + " reprise(s) pour des joueurs qui n'ont pas rejoue depuis.");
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

		if (const auto found = clubChampionships.find(id); found != clubChampionships.end())
			club.realChampionshipId = found->second;
		if (const auto found = clubGameweeks.find(id); found != clubGameweeks.end())
			club.competitionGameweeks = found->second;

		dataSet.clubs[id] = club;
		}

	dataSet.players = std::move(current.players);

	// --- Historique des statuts MPG (saison en cours et precedente) --------------------------
	if (m_client.IsAuthenticated())
		{
		report("Historique des statuts MPG", 0.993f);
		LoadStatusHistory(options, progress, dataSet);
		}

	// --- Journee en cours (preparation / direct) -------------------------------------------
	if (m_client.IsAuthenticated() && competition.type == WMPGCompetitionType::League && competitionJson && !competition.teamId.empty())
		{
		report("Journee en cours", 0.995f);

		MatchDayInputs inputs;
		inputs.competition = &competition;
		inputs.division = &*competitionJson;
		inputs.divisionStatus = divisionStatus;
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
		// Seulement si des encheres restent a faire ; jamais dans les backtests (prix d'aujourd'hui).
		if (options.externalStatuses && divisionStatus != 4 && divisionStatus != 5)
			{
			WMPGAttachRecentAuctions(dataSet, m_cache, cancelled, [&](int done, int total)
				{ report("Prix recents MPGStats " + std::to_string(done + 1) + " / " + std::to_string(total), 0.997f); });
			if (cancelled()) throw std::runtime_error("Chargement annule");
			}
		}

	// --- Force des clubs a priori (ClubElo) ------------------------------------------------------
	report("Classement ClubElo", 0.998f);
	WMPGAttachClubElo(dataSet, m_cache, options.forceRefresh, options.clubEloHistory);

	// --- Blessures et suspensions Betinf : completent les statuts MPG (pages relues apres 6 h) ----
	if (options.externalStatuses)
		{
		report("Blessures Betinf", 0.999f);
		WMPGAttachBetinfStatuses(dataSet, m_cache, options.forceRefresh);
		}

	// --- Dernier match de chaque club : sorties sur blessure, expulsions, jaunes (detail MPG du match) ---
	// Apres Betinf : MPG prime ; une suspension complete un joueur disponible ou incertain, une sortie sur blessure
	// seulement un joueur disponible.
	if (options.externalStatuses && m_client.IsAuthenticated())
		{
		report("Dernier match des clubs", 0.9995f);
		LoadLastMatchEvents(options, dataSet);
		}

	dataSet.sourceDescription = "API MPG - championnat " + league.championshipId + ", saison " + std::to_string(league.season) + "-" + std::to_string(league.season + 1)
		+ " (" + std::to_string(dataSet.players.size()) + " joueurs, " + std::to_string(dataSet.fixtures.size()) + " matchs)";

	report("Termine", 1.0f);

	return dataSet;
	}

void WMPGApiDataProvider::LoadStatusHistory(const WMPGLoadOptions& options, const WMPGProgressCallback& progress, WMPGMercatoDataSet& dataSet) const
	{
	// /championship-players-statuses/{championnat}/season/{saison}/game-week/{journee}, une liste par journee
	// (verifie 2026-12-20 : repond aussi pour les saisons 2024 et 2025). Championnats nationaux 1 a 5 ; en Ligue Super,
	// le championnat reel de chaque club. Les journees passees ne changent plus : cache de 30 jours (saison en cours,
	// sauf la derniere journee jouee : 6 h) ou permanent (saison precedente), jamais relues par "Forcer le rafraichissement".
	int leagueChampionship = 0;
	try { leagueChampionship = std::stoi(dataSet.league.championshipId); }
	catch (...) { return; }

	const auto covered = [](int championship) { return championship >= 1 && championship <= 5; };
	const auto championshipOf = [&](const std::string& clubId)
		{
		const WMPGClubProfile* club = dataSet.FindClub(clubId);
		return club && club->realChampionshipId > 0 ? club->realChampionshipId : leagueChampionship;
		};

	// Saison en cours : journees reelles jouees de chaque championnat -> journee de la competition.
	std::map<int, std::map<int, int>> playedGameweeks;
	for (const WMPGFixture& fixture : dataSet.fixtures)
		{
		if (!fixture.IsPlayed()) continue;
		const int championship = fixture.championshipId > 0 ? fixture.championshipId : leagueChampionship;
		if (!covered(championship)) continue;
		playedGameweeks[championship][fixture.realGameweek > 0 ? fixture.realGameweek : fixture.gameweek] = fixture.gameweek;
		}

	std::set<int> championships;
	for (const auto& [id, club] : dataSet.clubs)
		if (const int championship = club.realChampionshipId > 0 ? club.realChampionshipId : leagueChampionship; covered(championship))
			championships.insert(championship);
	if (championships.empty()) return;

	std::map<std::string, WMPGPlayerProfile*> players;
	for (WMPGPlayerProfile& player : dataSet.players) players[player.id] = &player;

	// Journees de la saison precedente (18 clubs en Ligue 1 et Ligue 2 depuis 2023-2024 / 2024-2025).
	const auto previousSeasonLength = [](int championship) { return championship == 1 || championship == 4 ? 34 : 38; };

	int total = 0;
	for (const int championship : championships)
		total += static_cast<int>(playedGameweeks[championship].size()) + previousSeasonLength(championship);

	WMPGLoadOptions historyOptions = options;
	historyOptions.forceRefresh = false;
	WMPGMercatoDataSet scratch;     // Avertissements de Fetch regroupes en un seul.
	int done = 0, failures = 0;

	const auto read = [&](int championship, int season, int gameweek, long long maxAge) -> std::optional<std::map<std::string, int>>
		{
		if (options.cancelRequested && options.cancelRequested->load()) throw std::runtime_error("Chargement annule.");
		if (progress && done % 10 == 0)
			progress("Historique des statuts MPG (" + std::to_string(done) + " / " + std::to_string(total) + ")", 0.993f);
		done++;

		const auto json = Fetch("/championship-players-statuses/" + std::to_string(championship) + "/season/" + std::to_string(season)
			+ "/game-week/" + std::to_string(gameweek), Access::Authenticated, maxAge, false, historyOptions, scratch);
		if (!json)
			{
			failures++;
			return std::nullopt;
			}
		std::map<std::string, int> statuses;
		CollectStatuses(*json, statuses);
		return statuses;
		};

	std::map<int, int> currentRead, previousRead;   // Listes lues par championnat.
	const int season = dataSet.league.season;

	for (const int championship : championships)
		{
		// Saison en cours, journees jouees.
		const auto& gameweeks = playedGameweeks[championship];
		const int lastPlayed = gameweeks.empty() ? 0 : gameweeks.rbegin()->first;
		for (const auto& [realGameweek, gameweek] : gameweeks)
			{
			const auto statuses = read(championship, season, realGameweek, realGameweek < lastPlayed ? 30 * DAY : 6 * HOUR);
			if (!statuses) continue;
			currentRead[championship]++;
			for (const auto& [id, status] : *statuses)
				if (const auto found = players.find(id); found != players.end())
					found->second->currentSeason.statusHistory[gameweek] = status;
			}

		// Saison precedente, toutes les journees.
		for (int gameweek = 1; gameweek <= previousSeasonLength(championship); ++gameweek)
			{
			const auto statuses = read(championship, season - 1, gameweek, -1);
			if (!statuses) continue;
			previousRead[championship]++;
			for (const auto& [id, status] : *statuses)
				if (const auto found = players.find(id); found != players.end() && found->second->previousSeason)
					found->second->previousSeason->statusHistory[gameweek] = status;
			}
		}

	// Journees couvertes : celles du championnat du club actuel (indicatif pour la saison precedente : transferts).
	for (WMPGPlayerProfile& player : dataSet.players)
		{
		const int championship = championshipOf(player.clubId);
		player.currentSeason.statusHistoryGameweeks = currentRead[championship];
		if (player.previousSeason) player.previousSeason->statusHistoryGameweeks = previousRead[championship];
		}

	if (failures > 0)
		dataSet.warnings.push_back("Historique des statuts MPG : " + std::to_string(failures) + " liste(s) sur " + std::to_string(total)
			+ " indisponible(s)" + (scratch.warnings.empty() ? std::string() : " (" + scratch.warnings.back() + ")") + ".");
	}

void WMPGApiDataProvider::LoadLastMatchEvents(const WMPGLoadOptions& options, WMPGMercatoDataSet& dataSet) const
	{
	// Matchs joues candidats : ceux de la competition, plus, en Ligue Super, les journees reelles jouees apres la
	// derniere journee comptee de chaque championnat (une blessure dans un match qui ne compte pas rend aussi
	// le joueur absent ensuite). Ces derniers ont gameweek = 0 (hors competition).
	std::vector<WMPGFixture> candidates;
	for (const WMPGFixture& fixture : dataSet.fixtures)
		if (fixture.IsPlayed() && !fixture.date.empty() && fixture.id.starts_with("mpg_championship_match_"))
			candidates.push_back(fixture);

	// Championnat reel -> derniere journee reelle jouee comptee (Ligue Super). Une journee ne compte que si au moins
	// un quart des clubs du championnat l'ont jouee : un match avance (constate : un match de la J23 de Liga joue en
	// decembre, Supercoupe) ne doit pas faire sauter les journees reelles jouees depuis.
	std::map<int, int> clubsByChampionship;
	for (const auto& [id, club] : dataSet.clubs)
		if (club.realChampionshipId > 0) clubsByChampionship[club.realChampionshipId]++;
	std::map<int, std::map<int, int>> playedByReal;   // Championnat -> journee reelle -> matchs joues comptes.
	for (const WMPGFixture& fixture : candidates)
		if (clubsByChampionship.contains(fixture.championshipId)) playedByReal[fixture.championshipId][fixture.realGameweek]++;
	std::map<int, int> lastCountedReal;
	for (const auto& [championship, clubs] : clubsByChampionship)
		{
		int& last = lastCountedReal[championship];
		for (const auto& [realGameweek, played] : playedByReal[championship])
			if (2 * played * 4 >= clubs) last = std::max(last, realGameweek);   // played matchs = 2 x played clubs.
		}

	for (const auto& [championship, lastReal] : lastCountedReal)
		{
		if (lastReal == 0) continue;
		// /championship-matches/{c}/season/{s}/game-week/{n} : { matches: [{ id, date, home/away: { clubId, score } }] }.
		for (int realGameweek = lastReal + 1; realGameweek <= lastReal + 4; ++realGameweek)
			{
			if (options.cancelRequested && options.cancelRequested->load()) throw std::runtime_error("Chargement annule.");
			WMPGMercatoDataSet ignored;
			const auto json = Fetch("/championship-matches/" + std::to_string(championship) + "/season/" + std::to_string(dataSet.league.season)
				+ "/game-week/" + std::to_string(realGameweek), Access::Authenticated, HOUR, false, options, ignored);
			if (!json || !json->Get("matches").IsArray()) break;

			bool anyPlayed = false;
			for (const Water::WUJson& match : json->Get("matches").GetArray())
				{
				if (!match.Get("home").Get("score").IsNumber() || !match.Get("away").Get("score").IsNumber()) continue;
				WMPGFixture fixture;
				fixture.id = ToString(match.Get("id"));
				fixture.date = ToString(match.Get("date"));
				fixture.championshipId = championship;
				fixture.realGameweek = realGameweek;
				fixture.homeClubId = ToString(match.Get("home").Get("clubId"));
				fixture.awayClubId = ToString(match.Get("away").Get("clubId"));
				fixture.homeScore = ToInt(match.Get("home").Get("score"));
				fixture.awayScore = ToInt(match.Get("away").Get("score"));
				if (!fixture.id.starts_with("mpg_championship_match_") || fixture.date.empty()) continue;
				if (std::any_of(candidates.begin(), candidates.end(), [&](const WMPGFixture& known) { return known.id == fixture.id; })) continue;
				candidates.push_back(fixture);
				anyPlayed = true;
				}
			if (!anyPlayed) break;
			}
		}

	// Dernier match joue par chaque club (journee en cours comprise : certains clubs ont deja joue).
	std::map<std::string, const WMPGFixture*> lastByClub;
	for (const WMPGFixture& fixture : candidates)
		for (const std::string& clubId : { fixture.homeClubId, fixture.awayClubId })
			{
			const WMPGFixture*& last = lastByClub[clubId];
			if (!last || fixture.date > last->date) last = &fixture;
			}

	// Par identifiant : un match ne doit etre traite qu'une fois (un joueur deja passe incertain le resterait sans applied).
	std::map<std::string, const WMPGFixture*> fixtures;
	for (const auto& [clubId, fixture] : lastByClub)
		if (dataSet.clubs.contains(clubId)) fixtures.emplace(fixture->id, fixture);
	if (fixtures.empty()) return;

	std::map<std::string, WMPGPlayerProfile*> players;
	for (WMPGPlayerProfile& player : dataSet.players) players[player.id] = &player;

	// Un match termine depuis plus d'un jour ne change plus (cache 30 jours) ; avant, le detail peut encore
	// evoluer (match en cours ou juste termine : cache 1 h).
	const std::string dayAgo = UtcDateHoursAgo(24);
	const int competitionChampionship = std::atoi(dataSet.league.championshipId.c_str());
	WMPGMercatoDataSet scratch;
	int failures = 0, injuries = 0, suspensions = 0;

	const auto normalizeId = [](std::string id) { return id.starts_with(PLAYER_ID_PREFIX) ? id : PLAYER_ID_PREFIX + id; };

	for (const auto& [fixtureId, fixture] : fixtures)
		{
		if (options.cancelRequested && options.cancelRequested->load()) throw std::runtime_error("Chargement annule.");

		const auto json = Fetch("/championship-match/" + fixture->id, Access::Authenticated, fixture->date < dayAgo ? 30 * DAY : HOUR, false, options, scratch);
		if (!json)
			{
			failures++;
			continue;
			}

		const int championship = fixture->championshipId > 0 ? fixture->championshipId : competitionChampionship;
		const int realGameweek = fixture->realGameweek > 0 ? fixture->realGameweek : fixture->gameweek;

		// Evenements par joueur : home/away.substitutions [{ reason ("tactical", "injury"...), subOff, time }] et
		// home/away.bookings [{ playerId, type ("yellow", "secondYellow", "straightRed"), reason, time }].
		struct Events { int yellows = 0; std::string yellowTime, injuryTime, redTime; bool straightRed = false; };
		std::map<std::string, Events> events;
		for (const char* side : { "home", "away" })
			{
			const Water::WUJson substitutions = json->Get(side).Get("substitutions");
			if (substitutions.IsArray())
				for (const Water::WUJson& substitution : substitutions.GetArray())
					if (ToString(substitution.Get("reason")) == "injury")
						events[normalizeId(ToString(substitution.Get("subOff")))].injuryTime = ToString(substitution.Get("time"));

			const Water::WUJson bookings = json->Get(side).Get("bookings");
			if (bookings.IsArray())
				for (const Water::WUJson& booking : bookings.GetArray())
					{
					Events& entry = events[normalizeId(ToString(booking.Get("playerId")))];
					const std::string type = ToString(booking.Get("type"));
					if (type == "yellow")
						{
						entry.yellows++;
						entry.yellowTime = ToString(booking.Get("time"));
						}
					else if (type == "secondYellow" || type == "straightRed" || type == "red")
						{
						entry.straightRed = type != "secondYellow";
						entry.redTime = ToString(booking.Get("time"));
						}
					}
			}

		for (const auto& [id, entry] : events)
			{
			const auto found = players.find(id);
			if (found == players.end()) continue;
			WMPGPlayerProfile& player = *found->second;

			WMPGPlayerProfile::LastMatchEvent event;
			event.gameweek = fixture->gameweek;
			event.realGameweek = realGameweek;
			event.date = fixture->date.substr(0, 10);

			if (!entry.redTime.empty())
				{
				event.kind = entry.straightRed ? WMPGPlayerProfile::LastMatchEvent::Kind::StraightRed : WMPGPlayerProfile::LastMatchEvent::Kind::SecondYellow;
				event.minute = entry.redTime;
				}
			else if (entry.yellows > 0)
				{
				// Total de la saison ce match compris : le pool ne le compte pas encore s'il n'a pas ete mis a jour depuis.
				const WMPGPlayerSeasonStats& season = player.currentSeason;
				const int total = season.yellowCards + (season.countedUntil >= fixture->date ? 0 : entry.yellows);
				const int before = total - entry.yellows;
				bool suspends = false;
				for (int count = before + 1; count <= total; ++count)
					suspends = suspends || YellowSuspends(championship, count, realGameweek);
				if (suspends)
					{
					event.kind = WMPGPlayerProfile::LastMatchEvent::Kind::YellowAccumulation;
					event.minute = entry.yellowTime;
					event.yellowCards = total;
					}
				else if (entry.injuryTime.empty())
					continue;
				}
			else if (entry.injuryTime.empty())
				continue;

			if (!event.IsSuspension())
				{
				event.kind = WMPGPlayerProfile::LastMatchEvent::Kind::InjuryExit;
				event.minute = entry.injuryTime;
				}

			// MPG (liste de la journee a venir) prime : une suspension complete un joueur disponible ou incertain
			// (Betinf compris), une sortie sur blessure seulement un joueur disponible.
			const WMPGPlayerAvailability source = player.SourceAvailability();
			if (source == WMPGPlayerAvailability::Available || (event.IsSuspension() && source == WMPGPlayerAvailability::Uncertain))
				{
				if (!player.mpgAvailability) player.mpgAvailability = player.availability;
				player.availability = event.Availability();
				event.applied = true;
				(event.IsSuspension() ? suspensions : injuries)++;
				}
			player.lastMatchEvent = event;
			}
		}

	if (suspensions > 0)
		dataSet.warnings.push_back(std::to_string(suspensions) + " joueur(s) suspendu(s) pour le prochain match (rouge ou jaunes au dernier match de leur club), non liste(s) par MPG : marque(s) suspendu(s).");
	if (injuries > 0)
		dataSet.warnings.push_back(std::to_string(injuries) + " joueur(s) sorti(s) sur blessure au dernier match de leur club, disponible(s) selon MPG : marque(s) incertain(s).");
	if (failures > 0)
		dataSet.warnings.push_back("Dernier match des clubs : detail de " + std::to_string(failures) + " match(s) sur " + std::to_string(fixtures.size())
			+ " indisponible(s)" + (scratch.warnings.empty() ? std::string() : " (" + scratch.warnings.back() + ")") + ".");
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
	day.liveSubstitutesAvailable = settings.Get("liveSubstitutesAvailable").GetBool(false);

	const Water::WUJson bonusesRules = settings.Get("bonusesRules");
	for (const std::string& key : bonusesRules.GetKeys())
		if (const WMPGBonus bonus = WMPGBonusFromApiName(key); bonus != WMPGBonus::None)
			day.bonusesRules[bonus] = ToInt(bonusesRules.Get(key));

	// Etape : statut de la division, relu a chaque chargement (celui du dashboard date de l'ouverture de
	// l'application : le mercato a pu se terminer depuis). 4 saison en cours : direct si isLive, sinon
	// preparation ; 5 terminee ; 1 / 3 creation / mercato.
	const int status = inputs.divisionStatus;

	if (status == 5) day.phase = WMPGLeaguePhase::Finished;
	else if (status == 4) day.phase = competition.isLive ? WMPGLeaguePhase::Live : WMPGLeaguePhase::Preparation;
	else day.phase = WMPGLeaguePhase::Mercato;

	// liveState.currentGameWeek = journee MPG en preparation, ou en cours pendant le direct. On suit le
	// match en direct (ou le dernier joue) et on prepare le suivant.
	const int current = inputs.currentGameweek;
	const int liveGameweek = day.phase == WMPGLeaguePhase::Live || day.phase == WMPGLeaguePhase::Finished ? current : current - 1;
	const int preparedGameweek = day.phase == WMPGLeaguePhase::Live ? current + 1 : current;

	// Joueurs du pool (pour completer les compos lues par identifiant).
	const WMPGPlayerLookup lookup = PoolLookup(dataSet.players);

	// Notre match d'une journee MPG (/division/{id}/game-week/{n}/matches), nullopt hors de la saison
	// ou si l'affiche n'est pas encore connue (playoffs).
	auto findMyMatch = [&](int gameweek, long long maxAge) -> std::optional<WMPGDivisionMatch>
		{
		if (gameweek < 1 || (day.totalGameweeks > 0 && gameweek > day.totalGameweeks))
			return std::nullopt;

		const auto json = Fetch("/division/" + day.divisionId + "/game-week/" + std::to_string(gameweek) + "/matches", Access::Authenticated, maxAge, false, options, dataSet);
		if (!json) return std::nullopt;

		auto matches = WMPGParseDivisionMatches(*json);
		if (!day.tournament && !matches.empty())
			{
			auto& games = day.schedule[gameweek];
			games.clear();
			for (const auto& game : matches)
				{
				const int real = game.realGameweek > 0 ? game.realGameweek :
					(inputs.firstRealGameweek > 0 ? inputs.firstRealGameweek + gameweek - 1 : 0);
				const bool done = game.status == WMPGDivisionMatchStatus::Finished;
				games.push_back({game.match.home.teamId, game.match.away.teamId, real,
					done ? game.serverHomeScore.value_or(-1) : -1, done ? game.serverAwayScore.value_or(-1) : -1});
				if (done && gameweek < preparedGameweek && day.divisionGameweek == preparedGameweek)
					for (const auto* sheet : { &game.match.home, &game.match.away })
						day.history[sheet->teamId].push_back(WMPGToLineupIds(game.match, *sheet));
				}
			}
		for (WMPGDivisionMatch& match : matches)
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
		if (options.cancelRequested && options.cancelRequested->load()) throw std::runtime_error("Chargement annule.");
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

			// Detail match par match des deux effectifs (raison de chaque absence).
			std::set<std::string> squadIds;
			for (const std::string& teamId : { day.myTeamId, day.opponentTeamId })
				if (const WMPGCoachTeam* team = day.FindTeam(teamId))
					squadIds.insert(team->squad.begin(), team->squad.end());

			LoadSquadDetails(squadIds, options, dataSet);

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
				day.liveSubstitutesEnabled = info.sheet.liveSubstitutes;
				}

			if (day.availableBonuses.empty())
				if (const WMPGCoachTeam* team = day.FindTeam(day.myTeamId))
					day.availableBonuses = team->bonuses;

			// Matchs suivants : un bonus garde vaut ce qu'il rapportera plus tard (calendrier MPG fixe).
			const bool hasBonus = std::any_of(day.availableBonuses.begin(), day.availableBonuses.end(), [](const auto& entry) { return entry.first != WMPGBonus::None && entry.second > 0; });
			if (!day.tournament)
				for (int week = 1; week < preparedGameweek; ++week)
					{
					if (options.cancelRequested && options.cancelRequested->load()) break;
					findMyMatch(week, week + 1 == preparedGameweek ? FRESH : 12 * HOUR);
					}
			if (hasBonus || !day.tournament)
				for (int gameweek = preparedGameweek + 1; day.totalGameweeks > 0 && gameweek <= day.totalGameweeks; ++gameweek)
					{
					if (options.cancelRequested && options.cancelRequested->load()) throw std::runtime_error("Chargement annule.");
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
// /tournament/{id}/team (notre equipe), /tournament/{id}/coach (nextGameWeek), puis
// /tournament/{id}/round/{tour}/my-match (affiche, effectifs, statut) ; tour = journee reelle
// suivante - journee de depart + 1. Direct : /tournament-match/{id} ; preparation : compo
// enregistree (/tournament/{id}/match/{m}/team/{t}/match-team-formation).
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
	const bool firstRound = round == 1;

	// Pendant la journee en cours, nextGameWeek peut deja designer la suivante : repli sur le tour precedent.
	std::optional<Water::WUJson> myMatch = Fetch("/tournament/" + competition.id + "/round/" + std::to_string(round) + "/my-match", Access::Authenticated, FRESH, false, options, dataSet);
	if ((!myMatch || !myMatch->Get("id").IsString()) && round > 1)
		{
		round--;
		myMatch = Fetch("/tournament/" + competition.id + "/round/" + std::to_string(round) + "/my-match", Access::Authenticated, FRESH, false, options, dataSet);
		}
	if (!myMatch || !myMatch->Get("id").IsString())
		{
		// Premier tour : les affiches ne sont tirees qu'apres la cloture des inscriptions (404 tournamentMatchNotFound avant).
		dataSet.matchDayMissingReason = firstRound
			? "Tournoi : le tirage du tour 1 n'est pas encore fait (match introuvable). Recharger une fois les affiches connues."
			: "Tournoi : aucun match trouve pour le tour " + std::to_string(round) + " (equipe eliminee ?).";
		dataSet.warnings.push_back(dataSet.matchDayMissingReason);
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

		LoadSquadDetails(squadIds, options, dataSet);

		// Compo enregistree sur MPG pour ce match.
		const std::string path = "/tournament/" + competition.id + "/match/" + day.divisionMatchId + "/team/" + day.myTeamId + "/match-team-formation";
		if (const auto json = Fetch(path, Access::Authenticated, FRESH, false, options, dataSet))
			{
			WMPGMatch scratch;
			const WMPGFormationInfo info = WMPGParseFormation(*json, scratch, PoolLookup(dataSet.players));

			WMPGLineupIds lineup = WMPGToLineupIds(scratch, info.sheet);
			if (std::any_of(lineup.starters.begin(), lineup.starters.end(), [](const std::string& id) { return !id.empty(); }))
				day.savedLineup = std::move(lineup);
			}
		}

	dataSet.matchDay = std::move(day);
	}
