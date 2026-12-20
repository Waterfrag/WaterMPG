#include "WMPGBetinfSource.h"

#include "WMPGClubEloSource.h"

#include <WUcURL.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <sstream>

namespace
	{
	// Delai entre deux requetes demande par le site (robots.txt : Crawl-delay: 60).
	constexpr auto CRAWL_DELAY = std::chrono::seconds(60);

	// Championnat MPG -> page Betinf (Ligue 2 et Ligue des champions : pas de page).
	const char* PageOf(int championshipId)
		{
		switch (championshipId)
			{
			case 1: return "france";
			case 2: return "england";
			case 3: return "spain";
			case 5: return "italy";
			default: return nullptr;
			}
		}

	// --- Lecture HTML ------------------------------------------------------------------------

	std::string DecodeEntities(std::string text)
		{
		const std::pair<const char*, const char*> entities[] = { { "&amp;", "&" }, { "&#39;", "'" }, { "&apos;", "'" }, { "&quot;", "\"" }, { "&nbsp;", " " } };
		for (const auto& [from, to] : entities)
			for (std::size_t at = text.find(from); at != std::string::npos; at = text.find(from, at + 1))
				text.replace(at, std::string(from).size(), to);
		return text;
		}

	// Texte sans balises, espaces de bord retires.
	std::string StripTags(const std::string& html)
		{
		std::string text;
		bool inTag = false;
		for (const char c : html)
			{
			if (c == '<') inTag = true;
			else if (c == '>') inTag = false;
			else if (!inTag) text += c;
			}
		text = DecodeEntities(text);
		const std::size_t first = text.find_first_not_of(" \t\r\n");
		if (first == std::string::npos) return "";
		return text.substr(first, text.find_last_not_of(" \t\r\n") - first + 1);
		}

	// Cellules <td> d'une ligne <tr>.
	std::vector<std::string> Cells(const std::string& row)
		{
		std::vector<std::string> cells;
		for (std::size_t at = row.find("<td"); at != std::string::npos; at = row.find("<td", at))
			{
			const std::size_t open = row.find('>', at);
			if (open == std::string::npos) break;
			const std::size_t close = row.find("</td>", open);
			if (close == std::string::npos) break;
			cells.push_back(row.substr(open + 1, close - open - 1));
			at = close + 5;
			}
		return cells;
		}

	// "JJ.MM" -> AAAA-MM-JJ : annee de la page, ou la precedente si la date tomberait apres la page.
	std::string ResolveDate(const std::string& dayMonth, int pageYear, int pageMonth, int pageDay)
		{
		int day = 0, month = 0;
		if (sscanf_s(dayMonth.c_str(), "%d.%d", &day, &month) != 2 || day < 1 || day > 31 || month < 1 || month > 12) return "";
		int year = pageYear;
		if (month > pageMonth || (month == pageMonth && day > pageDay)) --year;
		char buffer[16];
		std::snprintf(buffer, sizeof(buffer), "%04d-%02d-%02d", year, month, day);
		return buffer;
		}

	// --- Telechargement ----------------------------------------------------------------------

	std::mutex downloadMutex;
	std::optional<std::chrono::steady_clock::time_point> lastDownload;

	// Corps de la reponse si HTTP 2xx (User-Agent de navigateur). Pas de requete si la precedente date de
	// moins de CRAWL_DELAY : deferred passe a vrai.
	std::optional<std::string> Download(const std::string& url, bool& deferred)
		{
		{
		std::lock_guard lock(downloadMutex);
		const auto now = std::chrono::steady_clock::now();
		if (lastDownload && now - *lastDownload < CRAWL_DELAY)
			{
			deferred = true;
			return std::nullopt;
			}
		lastDownload = now;
		}

		Water::WUcURL curl;
		Water::WUcURLRequest request;
		request.url = url;
		request.headers = { { "User-Agent", "Mozilla/5.0" } };
		request.connectTimeoutMs = 10000;
		request.timeoutMs = 30000;
		const Water::WUcURLResponse response = curl.Perform(request);
		if (!response.IsHttpSuccess()) return std::nullopt;
		return response.body;
		}

	// Page d'un championnat : cache de moins de 6 h (sauf forceRefresh), sinon site, sinon cache perime.
	// status : "" (frais), "perime", "reporte" ou "indisponible".
	WMPGBetinfPage FetchPage(const std::string& page, const WMPGCache& cache, bool forceRefresh, std::string& status)
		{
		const std::string key = "betinf_" + page;
		status.clear();

		if (!forceRefresh)
			if (const auto cached = cache.Get(key, WMPG_BETINF_MAX_AGE_SECONDS))
				if (WMPGBetinfPage parsed = WMPGParseBetinfPage(*cached); !parsed.entries.empty()) return parsed;

		bool deferred = false;
		if (const auto html = Download("https://www.betinf.com/" + page + "_injured.htm", deferred))
			if (WMPGBetinfPage parsed = WMPGParseBetinfPage(*html); !parsed.entries.empty())
				{
				cache.Put(key, *html);
				return parsed;
				}

		if (const auto stale = cache.Get(key, -1))
			if (WMPGBetinfPage parsed = WMPGParseBetinfPage(*stale); !parsed.entries.empty())
				{
				status = deferred ? "reporte" : "perime";
				return parsed;
				}

		status = deferred ? "reporte" : "indisponible";
		return {};
		}

	// --- Rapprochement avec MPG ------------------------------------------------------------------

	std::vector<std::string> Tokens(const std::string& normalized)
		{
		std::vector<std::string> tokens;
		std::istringstream stream(normalized);
		for (std::string token; stream >> token;) tokens.push_back(token);
		return tokens;
		}

	bool Contains(const std::vector<std::string>& outer, const std::vector<std::string>& inner)
		{
		return !inner.empty() && std::all_of(inner.begin(), inner.end(), [&](const std::string& token)
			{
			return std::find(outer.begin(), outer.end(), token) != outer.end();
			});
		}

	// Noms Betinf qui ne se rapprochent pas seuls du nom MPG (Betinf : "Paris" = Paris FC, "PSG" ; MPG : "Paris" = PSG).
	const std::map<std::string, std::string>& ClubAliases()
		{
		static const std::map<std::string, std::string> aliases =
			{
				{ "Paris", "Paris FC" }, { "PSG", "Paris" }, { "Paris Saint-Germain", "Paris" },
				{ "Manchester City", "Man. City" }, { "Manchester United", "Man. United" }, { "Wolves", "Wolverhampton" },
				{ "Deportivo La Coruna", "La Corogne" }, { "Racing Santander", "Santander" }, { "Ossasuna", "Osasuna" },
			};
		return aliases;
		}

	// Club MPG d'un titre de tableau Betinf : alias, nom normalise identique, sinon seul club dont le nom
	// contient l'autre (Betinf "Celta Vigo" / MPG "Celta").
	const WMPGClubProfile* FindClub(const std::string& betinfName, const std::vector<const WMPGClubProfile*>& clubs)
		{
		std::string name = betinfName;
		if (const auto alias = ClubAliases().find(betinfName); alias != ClubAliases().end()) name = alias->second;

		const std::string normalized = WMPGNormalizeName(name);
		for (const WMPGClubProfile* club : clubs)
			if (WMPGNormalizeName(club->name) == normalized || (!club->shortName.empty() && WMPGNormalizeName(club->shortName) == normalized))
				return club;

		const std::vector<std::string> tokens = Tokens(normalized);
		const WMPGClubProfile* found = nullptr;
		for (const WMPGClubProfile* club : clubs)
			{
			const std::vector<std::string> mine = Tokens(WMPGNormalizeName(club->name));
			if (Contains(tokens, mine) || Contains(mine, tokens))
				{
				if (found) return nullptr;   // Ambigu.
				found = club;
				}
			}
		return found;
		}

	// Joueur MPG d'une entree Betinf parmi des candidats : nom complet, nom seul (joueurs a un nom :
	// "Murillo"), nom en fin du nom Betinf avec la meme initiale de prenom, nom contenu dans le nom Betinf,
	// surnom Betinf egal au prenom MPG.
	// Chaque regle doit designer un seul joueur. strict : nom complet seulement (joueur a un nom compris).
	WMPGPlayerProfile* FindPlayer(const std::string& betinfName, const std::vector<WMPGPlayerProfile*>& candidates, bool strict)
		{
		const std::string name = WMPGNormalizeName(betinfName);
		const std::vector<std::string> tokens = Tokens(name);
		if (tokens.empty()) return nullptr;

		const auto unique = [&](const auto& rule) -> std::optional<WMPGPlayerProfile*>
			{
			WMPGPlayerProfile* found = nullptr;
			for (WMPGPlayerProfile* player : candidates)
				if (rule(*player))
					{
					if (found) return std::optional<WMPGPlayerProfile*>(nullptr);   // Ambigu : on s'arrete la, sans essayer les regles suivantes.
					found = player;
					}
			if (!found) return std::nullopt;
			return found;
			};

		const auto fullName = [&](const WMPGPlayerProfile& player) { return WMPGNormalizeName(player.firstName + " " + player.lastName); };
		const auto lastName = [&](const WMPGPlayerProfile& player) { return WMPGNormalizeName(player.lastName); };

		if (const auto found = unique([&](const WMPGPlayerProfile& player) { return fullName(player) == name; })) return *found;
		if (strict) return nullptr;
		if (const auto found = unique([&](const WMPGPlayerProfile& player) { return lastName(player) == name; })) return *found;

		if (const auto found = unique([&](const WMPGPlayerProfile& player)
			{
			const std::vector<std::string> last = Tokens(lastName(player));
			if (last.empty() || last.size() >= tokens.size() || !std::equal(last.rbegin(), last.rend(), tokens.rbegin())) return false;
			const std::string first = WMPGNormalizeName(player.firstName);
			return first.empty() || first[0] == tokens[0][0];
			})) return *found;

		if (const auto found = unique([&](const WMPGPlayerProfile& player) { return Contains(tokens, Tokens(lastName(player))); })) return *found;
		// Surnom Betinf range comme prenom chez MPG ("Peque" / Peque Fernandez).
		if (const auto found = unique([&](const WMPGPlayerProfile& player) { return tokens.size() == 1 && WMPGNormalizeName(player.firstName) == name; })) return *found;
		return nullptr;
		}

	// Le joueur a joue (ou, suspendu, son club a joue) un match apres la date de l'entree.
	bool PlayedSince(const WMPGPlayerProfile& player, const WMPGExternalStatus& status, const WMPGMercatoDataSet& dataSet)
		{
		for (const WMPGFixture& fixture : dataSet.fixtures)
			{
			if (!fixture.IsPlayed() || fixture.date.size() < 10 || fixture.date.substr(0, 10) <= status.date) continue;
			if (fixture.homeClubId != player.clubId && fixture.awayClubId != player.clubId) continue;
			if (status.availability == WMPGPlayerAvailability::Suspended) return true;   // Suspension purgee (ou mise a jour attendue).

			for (const WMPGPlayerMatchStats& match : player.currentSeason.matches)
				if (match.played && match.gameweek == fixture.gameweek) return true;
			}
		return false;
		}
	}

WMPGBetinfPage WMPGParseBetinfPage(const std::string& html)
	{
	WMPGBetinfPage page;

	// "Last updated 19.12.2026 07:15 GMT" : date de reference des entrees (JJ.MM sans annee).
	int pageDay = 0, pageMonth = 0, pageYear = 0;
	if (const std::size_t at = html.find("Last updated "); at != std::string::npos)
		{
		const std::size_t end = html.find('<', at);
		page.updated = html.substr(at + 13, end == std::string::npos ? std::string::npos : end - at - 13);
		sscanf_s(page.updated.c_str(), "%d.%d.%d", &pageDay, &pageMonth, &pageYear);
		}
	if (pageYear < 2000)
		{
		// Sans date de page : aujourd'hui.
		const std::chrono::year_month_day today(std::chrono::floor<std::chrono::days>(std::chrono::system_clock::now()));
		pageYear = static_cast<int>(today.year());
		pageMonth = static_cast<int>(static_cast<unsigned>(today.month()));
		pageDay = static_cast<int>(static_cast<unsigned>(today.day()));
		}

	// Un <h3 id="...">Club</h3> suivi de son tableau ; on s'arrete a la legende (div class=rm).
	const std::size_t legend = html.find("<div class=rm>");
	std::size_t heading = html.find("<h3");
	while (heading != std::string::npos && (legend == std::string::npos || heading < legend))
		{
		const std::size_t headingEnd = html.find("</h3>", heading);
		if (headingEnd == std::string::npos) break;
		const std::string club = StripTags(html.substr(heading, headingEnd - heading));

		std::size_t next = html.find("<h3", headingEnd);
		const std::size_t blockEnd = std::min(next, legend);
		const std::string block = html.substr(headingEnd, blockEnd == std::string::npos ? std::string::npos : blockEnd - headingEnd);
		heading = next;

		for (std::size_t row = block.find("<tr>"); row != std::string::npos; )
			{
			const std::size_t rowEnd = block.find("</tr>", row);
			if (rowEnd == std::string::npos) break;
			const std::vector<std::string> cells = Cells(block.substr(row, rowEnd - row));
			row = block.find("<tr>", rowEnd);
			if (cells.size() < 6) continue;   // En-tete (<th>).

			WMPGBetinfEntry entry;
			entry.club = club;
			entry.date = ResolveDate(StripTags(cells[0]), pageYear, pageMonth, pageDay);

			// "Jim Allevinah <span>(F)</span>".
			std::string name = StripTags(cells[1]);
			if (const std::size_t open = name.rfind('('); open != std::string::npos && name.size() > open + 1 && name.back() == ')')
				{
				entry.position = name[open + 1];
				name = StripTags(name.substr(0, open));
				}
			entry.name = name;
			entry.reason = StripTags(cells[4]);
			entry.marker = StripTags(cells[5]);
			if (!entry.name.empty() && !entry.date.empty()) page.entries.push_back(std::move(entry));
			}
		}

	return page;
	}

WMPGPlayerAvailability WMPGAvailabilityFromBetinfMarker(const std::string& marker, const std::string& reason)
	{
	if (marker == "s") return WMPGPlayerAvailability::Suspended;
	if (marker == "?") return WMPGPlayerAvailability::Uncertain;
	if (marker == "?+") return WMPGPlayerAvailability::Available;
	if (marker.empty() && reason.empty()) return WMPGPlayerAvailability::Absent;   // Liste sans blessure ni pronostic (selection, raison personnelle...).
	return WMPGPlayerAvailability::Injured;   // "?-" peu probable, "-" forfait, "" blesse sans pronostic.
	}

void WMPGAttachBetinfStatuses(WMPGMercatoDataSet& dataSet, const WMPGCache& cache, bool forceRefresh)
	{
	// Championnat reel de chaque club : celui de la competition, ou celui du club en Ligue Super.
	int championshipId = 0;
	try { championshipId = std::stoi(dataSet.league.championshipId); }
	catch (...) {}

	std::map<std::string, std::vector<const WMPGClubProfile*>> clubsByPage;
	for (const auto& [id, club] : dataSet.clubs)
		if (const char* page = PageOf(club.realChampionshipId > 0 ? club.realChampionshipId : championshipId))
			clubsByPage[page].push_back(&club);
	if (clubsByPage.empty()) return;   // Championnat non couvert par Betinf.

	std::map<std::string, std::vector<WMPGPlayerProfile*>> playersByClub;
	for (WMPGPlayerProfile& player : dataSet.players)
		playersByClub[player.clubId].push_back(&player);

	std::vector<std::string> unavailablePages, unmatchedClubs, unmatchedPlayers;
	int applied = 0;

	for (const auto& [page, clubs] : clubsByPage)
		{
		std::string status;
		const WMPGBetinfPage parsed = FetchPage(page, cache, forceRefresh, status);
		if (!status.empty()) unavailablePages.push_back(page + " (" + status + ")");
		if (parsed.entries.empty()) continue;

		std::vector<WMPGPlayerProfile*> pagePlayers;
		for (const WMPGClubProfile* club : clubs)
			if (const auto found = playersByClub.find(club->id); found != playersByClub.end())
				pagePlayers.insert(pagePlayers.end(), found->second.begin(), found->second.end());

		std::map<std::string, const WMPGClubProfile*> clubOf;
		for (const WMPGBetinfEntry& entry : parsed.entries)
			{
			if (!clubOf.contains(entry.club))
				{
				clubOf[entry.club] = FindClub(entry.club, clubs);
				if (!clubOf[entry.club]) unmatchedClubs.push_back(entry.club);
				}

			// Dans le club (toutes les regles), sinon dans tout le championnat par nom exact (transfert, club non reconnu).
			WMPGPlayerProfile* player = nullptr;
			if (const WMPGClubProfile* club = clubOf[entry.club])
				if (const auto found = playersByClub.find(club->id); found != playersByClub.end())
					player = FindPlayer(entry.name, found->second, false);
			if (!player) player = FindPlayer(entry.name, pagePlayers, true);
			if (!player)
				{
				unmatchedPlayers.push_back(entry.name + " (" + entry.club + ")");
				continue;
				}

			WMPGExternalStatus external;
			external.source = "Betinf";
			external.marker = entry.marker;
			external.reason = entry.reason;
			external.date = entry.date;
			external.sourceUpdated = parsed.updated;
			external.availability = WMPGAvailabilityFromBetinfMarker(entry.marker, entry.reason);
			external.outdated = PlayedSince(*player, external, dataSet);

			// MPG le donne disponible : Betinf complete (le statut MPG est garde pour les corrections manuelles).
			if (!external.outdated && external.availability != WMPGPlayerAvailability::Available
				&& player->SourceAvailability() == WMPGPlayerAvailability::Available)
				{
				if (!player->mpgAvailability) player->mpgAvailability = player->availability;
				player->availability = external.availability;
				external.applied = true;
				applied++;
				}
			player->externalStatus = std::move(external);
			}
		}

	const auto list = [](const std::vector<std::string>& items)
		{
		std::string text;
		for (std::size_t i = 0; i < items.size() && i < 12; ++i) text += (i ? ", " : "") + items[i];
		if (items.size() > 12) text += "...";
		return text;
		};

	if (!unavailablePages.empty())
		dataSet.warnings.push_back("Betinf (blessures) : page(s) " + list(unavailablePages)
			+ " ; reporte = le site demande 60 s entre deux requetes, relue au prochain chargement.");
	if (!unmatchedClubs.empty())
		dataSet.warnings.push_back("Betinf : club(s) non reconnu(s) : " + list(unmatchedClubs) + " (joueurs cherches par nom exact).");
	if (!unmatchedPlayers.empty())
		dataSet.warnings.push_back("Betinf : " + std::to_string(unmatchedPlayers.size()) + " joueur(s) non rapproche(s) de MPG : " + list(unmatchedPlayers) + ".");
	if (applied > 0)
		dataSet.warnings.push_back("Betinf : " + std::to_string(applied) + " joueur(s) disponible(s) selon MPG marque(s) blesse(s), incertain(s) ou suspendu(s).");
	}
