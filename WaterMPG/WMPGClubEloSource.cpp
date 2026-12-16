#include "WMPGClubEloSource.h"

#include <WUcURL.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <map>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace
	{
	constexpr long long DAY = 24 * 3600;

	struct EloRow
		{
		std::string name;
		std::string country;    // Code a 3 lettres (FRA, ENG...).
		double elo = 0.0;
		std::string normalized; // Nom normalise (calcule apres lecture).
		};

	// --- Dates ---------------------------------------------------------------------------

	std::string FormatDate(std::chrono::sys_days day)
		{
		const std::chrono::year_month_day ymd(day);
		char buffer[16];
		std::snprintf(buffer, sizeof(buffer), "%04d-%02u-%02u", static_cast<int>(ymd.year()), static_cast<unsigned>(ymd.month()), static_cast<unsigned>(ymd.day()));
		return buffer;
		}

	std::optional<std::chrono::sys_days> ParseDate(const std::string& text)
		{
		int y = 0; unsigned m = 0, d = 0;
		if (text.size() < 10 || sscanf_s(text.c_str(), "%d-%u-%u", &y, &m, &d) != 3) return std::nullopt;
		const std::chrono::year_month_day ymd{ std::chrono::year(y), std::chrono::month(m), std::chrono::day(d) };
		if (!ymd.ok()) return std::nullopt;
		return std::chrono::sys_days(ymd);
		}

	std::string Today() { return FormatDate(std::chrono::floor<std::chrono::days>(std::chrono::system_clock::now())); }

	// --- Lecture -------------------------------------------------------------------------

	// Cache : "nom;pays;elo" par ligne.
	std::vector<EloRow> ParseCache(const std::string& content)
		{
		std::vector<EloRow> rows;
		std::istringstream stream(content);
		std::string line;
		while (std::getline(stream, line))
			{
			const std::size_t a = line.find(';'), b = a == std::string::npos ? a : line.find(';', a + 1);
			if (b == std::string::npos) continue;
			try { rows.push_back({ line.substr(0, a), line.substr(a + 1, b - a - 1), std::stod(line.substr(b + 1)) }); }
			catch (...) {}
			}
		return rows;
		}

	std::string ToCache(const std::vector<EloRow>& rows)
		{
		std::string content;
		for (const EloRow& row : rows)
			{
			char elo[32];
			std::snprintf(elo, sizeof(elo), "%.1f", row.elo);
			content += row.name + ";" + row.country + ";" + elo + "\n";
			}
		return content;
		}

	// API : "Rank,Club,Country,Level,Elo,From,To".
	std::vector<EloRow> ParseCsv(const std::string& content)
		{
		std::vector<EloRow> rows;
		std::istringstream stream(content);
		std::string line;
		std::getline(stream, line);
		while (std::getline(stream, line))
			{
			std::vector<std::string> cells;
			std::stringstream cellStream(line);
			std::string cell;
			while (std::getline(cellStream, cell, ',')) cells.push_back(cell);
			if (cells.size() < 5) continue;
			try { rows.push_back({ cells[1], cells[2], std::stod(cells[4]) }); }
			catch (...) {}
			}
		return rows;
		}

	std::string DecodeEntities(std::string text)
		{
		const std::pair<const char*, const char*> entities[] = { { "&amp;", "&" }, { "&#39;", "'" }, { "&apos;", "'" }, { "&quot;", "\"" } };
		for (const auto& [from, to] : entities)
			for (std::size_t at = text.find(from); at != std::string::npos; at = text.find(from, at + 1))
				text.replace(at, std::string(from).size(), to);
		return text;
		}

	// Page du site : une ligne de tableau par club,
	// <tr>...alt="CZE"...<span class="Ast">Slavia Praha</span></a></td><td class="r">1768</td></tr>.
	std::vector<EloRow> ParseHtml(const std::string& content)
		{
		std::vector<EloRow> rows;
		std::set<std::string> seen;
		const std::string nameTag = "<span class=\"Ast\">", eloTag = "</span></a></td><td class=\"r\">", countryTag = "alt=\"";
		std::size_t row = content.find("<tr>");
		while (row != std::string::npos)
			{
			const std::size_t next = content.find("<tr>", row + 4);
			const std::string text = content.substr(row, next == std::string::npos ? std::string::npos : next - row);
			row = next;

			const std::size_t name = text.find(nameTag);
			if (name == std::string::npos) continue;
			const std::size_t nameEnd = text.find(eloTag, name);
			if (nameEnd == std::string::npos) continue;
			const std::size_t country = text.rfind(countryTag, name);
			EloRow entry;
			entry.name = DecodeEntities(text.substr(name + nameTag.size(), nameEnd - name - nameTag.size()));
			if (country != std::string::npos) entry.country = text.substr(country + countryTag.size(), 3);
			try { entry.elo = std::stod(text.substr(nameEnd + eloTag.size())); }
			catch (...) { continue; }
			if (seen.insert(entry.name).second) rows.push_back(std::move(entry));
			}
		return rows;
		}

	// Corps de la reponse si HTTP 2xx (User-Agent de navigateur : le site refuse les clients anonymes).
	std::optional<std::string> Download(const std::string& url, int connectTimeoutMs)
		{
		Water::WUcURL curl;
		Water::WUcURLRequest request;
		request.url = url;
		request.headers = { { "User-Agent", "Mozilla/5.0" } };
		request.connectTimeoutMs = connectTimeoutMs;
		request.timeoutMs = 60000;
		const Water::WUcURLResponse response = curl.Perform(request);
		if (!response.IsHttpSuccess()) return std::nullopt;
		return response.body;
		}

	// Classement complet a une date : cache, sinon API, sinon page du site, sinon cache perime.
	// Les dates passees ne changent plus : jamais retelechargees si elles sont en cache.
	// Un classement de moins de 200 clubs est considere comme une reponse invalide (page d'erreur...).
	// Cle de cache "clubelo_AAAA-MM-JJ" (format texte "nom;pays;elo"). downloaded : un telechargement a ete tente.
	std::vector<EloRow> FetchDate(const std::string& date, bool today, const WMPGCache& cache, bool forceRefresh, bool& downloaded)
		{
		constexpr std::size_t MINIMUM_ROWS = 200;
		const std::string key = "clubelo_" + date;
		downloaded = false;

		if (!(forceRefresh && today))
			if (const auto cached = cache.Get(key, today ? DAY : -1))
				if (auto rows = ParseCache(*cached); rows.size() >= MINIMUM_ROWS) return rows;

		downloaded = true;
		std::vector<EloRow> rows;
		if (const auto csv = Download("http://api.clubelo.com/" + date, 5000)) rows = ParseCsv(*csv);
		if (rows.size() < MINIMUM_ROWS)
			if (const auto page = Download("http://clubelo.com/" + date, 10000)) rows = ParseHtml(*page);
		if (rows.size() >= MINIMUM_ROWS)
			{
			cache.Put(key, ToCache(rows));
			return rows;
			}

		if (const auto stale = cache.Get(key, -1)) return ParseCache(*stale);
		return {};
		}

	// --- Correspondance des noms MPG -> ClubElo --------------------------------------------

	// Minuscules, sans accents ni ponctuation, sans les sigles de forme juridique (FC, AC, FK...).
	std::string Normalize(const std::string& text)
		{
		std::string ascii;
		for (std::size_t i = 0; i < text.size();)
			{
			const unsigned char c = static_cast<unsigned char>(text[i]);
			unsigned code = c;
			int length = 1;
			if (c >= 0xF0 && i + 3 < text.size()) { code = ((c & 0x07) << 18) | ((text[i + 1] & 0x3F) << 12) | ((text[i + 2] & 0x3F) << 6) | (text[i + 3] & 0x3F); length = 4; }
			else if (c >= 0xE0 && i + 2 < text.size()) { code = ((c & 0x0F) << 12) | ((text[i + 1] & 0x3F) << 6) | (text[i + 2] & 0x3F); length = 3; }
			else if (c >= 0xC0 && i + 1 < text.size()) { code = ((c & 0x1F) << 6) | (text[i + 1] & 0x3F); length = 2; }
			i += length;

			if (code < 0x80) { ascii += std::isalnum(static_cast<int>(code)) ? static_cast<char>(std::tolower(static_cast<int>(code))) : ' '; continue; }
			if (code >= 0xC0 && code <= 0xFF)
				{
				// Latin-1 : A-umlaut... -> lettre de base (0xD7 et 0xF7 = signes de multiplication et division).
				static const char* latin1 = "aaaaaaaceeeeiiiidnooooo ouuuuyts" "aaaaaaaceeeeiiiidnooooo ouuuuyty";
				const char letter = latin1[code - 0xC0];
				if (code == 0xDF) ascii += "ss";
				else if (code == 0xC6 || code == 0xE6) ascii += "ae";
				else ascii += letter;
				continue;
				}
			if (code >= 0x100 && code <= 0x17F)
				{
				// Latin etendu A, par paires majuscule/minuscule.
				static const char* extended =
					"aaaaaaccccccccddddeeeeeeeeeegggggggghhhhiiiiiiiiiiiijjkkkllllllllllnnnnnnnnnoooooooorrrrrrssssssssttttttuuuuuuuuuuuuwwyyyzzzzzzs";
				ascii += extended[code - 0x100];
				continue;
				}
			ascii += ' ';
			}

		static const std::set<std::string> ignored = { "fc", "cf", "ac", "sc", "afc", "fk", "sk", "sv", "ssc", "cd", "ud", "sd", "club", "the" };
		std::istringstream stream(ascii);
		std::string token, result;
		while (stream >> token)
			if (!ignored.contains(token)) result += (result.empty() ? "" : " ") + token;
		return result;
		}

	std::set<std::string> Tokens(const std::string& normalized)
		{
		std::set<std::string> tokens;
		std::istringstream stream(normalized);
		for (std::string token; stream >> token;) tokens.insert(token);
		return tokens;
		}

	// Noms MPG qui different trop de ClubElo pour etre rapproches automatiquement.
	const std::map<std::string, std::string>& Aliases()
		{
		static const std::map<std::string, std::string> aliases =
			{
				{ "Paris", "Paris SG" }, { "La Corogne", "Depor" }, { "Inter", "Internazionale" }, { "Nottingham Forest", "Forest" },
				{ "Athletic", "Athletic Club" }, { "Coventry City", "Coventry" }, { "Hull City", "Hull" }, { "Ipswich Town", "Ipswich" },
				{ "AEK Athens", "AEK" }, { "Bayern", "Bayern M\xC3\xBCnchen" }, { "Bruges", "Brugge" }, { "Club Brugge", "Brugge" },
				{ "Leipzig", "RB Leipzig" }, { "Slavia Prague", "Slavia Praha" }, { "Slovan Bratislava", "Slovan" }, { "Sporting CP", "Sporting" },
				{ "Sabah", "Sabah FK" }, { "Salzbourg", "RB Salzburg" }, { "Salzburg", "RB Salzburg" }, { "Copenhague", "FC Kobenhavn" },
				{ "Copenhagen", "FC Kobenhavn" }, { "Olympiacos", "Olympiakos" }, { "Etoile Rouge", "Crvena Zvezda" }, { "Red Star Belgrade", "Crvena Zvezda" },
				{ "Union Saint-Gilloise", "St Gillis" }, { "Union SG", "St Gillis" }, { "Francfort", "Frankfurt" }, { "Eintracht Frankfurt", "Frankfurt" },
				{ "Bayer Leverkusen", "Leverkusen" }, { "M'gladbach", "Gladbach" }, { "Monchengladbach", "Gladbach" },
			};
		return aliases;
		}

	// Pays ClubElo des championnats nationaux MPG (rapprochement par mots communs limite a ce pays).
	std::string ChampionshipCountry(const std::string& championshipId)
		{
		static const std::map<std::string, std::string> countries = { { "1", "FRA" }, { "2", "ENG" }, { "3", "ESP" }, { "4", "FRA" }, { "5", "ITA" } };
		const auto found = countries.find(championshipId);
		return found != countries.end() ? found->second : std::string();
		}

	// Index de la ligne ClubElo du club MPG, ou -1. Chaque etape n'accepte qu'une correspondance unique
	// (find renvoie -2 si plusieurs lignes conviennent, ce qui fait passer a l'etape suivante).
	int Match(const WMPGClubProfile& club, const std::vector<EloRow>& rows, const std::string& country)
		{
		auto find = [&](auto&& predicate) -> int
			{
			int found = -1;
			for (std::size_t r = 0; r < rows.size(); ++r)
				if (predicate(rows[r]))
					{
					if (found >= 0) return -2;   // Ambigu.
					found = static_cast<int>(r);
					}
			return found;
			};
		auto inCountry = [&](const EloRow& row) { return country.empty() || row.country == country; };

		// 1. Alias, 2. nom exact, 3. nom normalise (dans le pays si championnat national).
		if (const auto alias = Aliases().find(club.name); alias != Aliases().end())
			if (const int r = find([&](const EloRow& row) { return row.name == alias->second; }); r >= 0) return r;
		for (const std::string& name : { club.name, club.shortName })
			{
			if (name.empty()) continue;
			if (const int r = find([&](const EloRow& row) { return inCountry(row) && row.name == name; }); r >= 0) return r;
			const std::string normalized = Normalize(name);
			if (const int r = find([&](const EloRow& row) { return inCountry(row) && row.normalized == normalized; }); r >= 0) return r;
			}

		// 4. Championnat national : tous les mots de l'un dans l'autre (Hull City / Hull), sans ambiguite.
		if (!country.empty())
			{
			const std::set<std::string> mine = Tokens(Normalize(club.name));
			auto contains = [](const std::set<std::string>& a, const std::set<std::string>& b) { return std::includes(a.begin(), a.end(), b.begin(), b.end()); };
			if (const int r = find([&](const EloRow& row)
				{
				if (row.country != country) return false;
				const std::set<std::string> theirs = Tokens(row.normalized);
				return !theirs.empty() && !mine.empty() && (contains(mine, theirs) || contains(theirs, mine));
				}); r >= 0) return r;
			}
		return -1;
		}
	}

// Appele en fin de chargement (WMPGApiDataProvider::Load), apres le remplissage des clubs et des matchs.
// forceRefresh ne retelecharge que le classement du jour.
void WMPGAttachClubElo(WMPGMercatoDataSet& dataSet, const WMPGCache& cache, bool forceRefresh, bool history)
	{
	// Clubs du championnat : ceux des matchs (le profil peut couvrir d'anciens clubs).
	std::set<std::string> clubIds;
	for (const WMPGFixture& fixture : dataSet.fixtures) { clubIds.insert(fixture.homeClubId); clubIds.insert(fixture.awayClubId); }
	if (clubIds.empty()) for (const auto& [id, club] : dataSet.clubs) clubIds.insert(id);

	// Dates : aujourd'hui, et pour les backtests la veille de chaque journee jouee.
	const std::string today = Today();
	std::set<std::string> dates = { today };
	if (history)
		{
		std::map<int, std::string> firstDate;
		for (const WMPGFixture& fixture : dataSet.fixtures)
			if (fixture.IsPlayed() && fixture.date.size() >= 10)
				{
				const std::string date = fixture.date.substr(0, 10);
				auto [it, inserted] = firstDate.insert({ fixture.gameweek, date });
				if (!inserted && date < it->second) it->second = date;
				}
		for (const auto& [gameweek, date] : firstDate)
			if (const auto day = ParseDate(date))
				if (const std::string before = FormatDate(*day - std::chrono::days(1)); before < today) dates.insert(before);
		}

	const std::string country = ChampionshipCountry(dataSet.league.championshipId);
	std::set<std::string> unmatched;
	bool anyRanking = false;
	for (const std::string& date : dates)
		{
		bool downloaded = false;
		std::vector<EloRow> rows = FetchDate(date, date == today, cache, forceRefresh, downloaded);
		if (rows.empty()) continue;
		for (EloRow& row : rows) row.normalized = Normalize(row.name);
		anyRanking = true;

		for (const std::string& id : clubIds)
			{
			const auto club = dataSet.clubs.find(id);
			if (club == dataSet.clubs.end()) continue;
			// Ligue Super : pays du championnat reel du club.
			const std::string clubCountry = !country.empty() || club->second.realChampionshipId <= 0 ? country
				: ChampionshipCountry(std::to_string(club->second.realChampionshipId));
			const int r = Match(club->second, rows, clubCountry);
			if (r < 0) { if (date == today) unmatched.insert(club->second.name); continue; }
			club->second.eloHistory.push_back({ date, rows[r].elo });
			}

		// Site benevole : pas de rafale de telechargements.
		if (downloaded && date != *dates.rbegin()) std::this_thread::sleep_for(std::chrono::seconds(1));
		}

	for (auto& [id, club] : dataSet.clubs) std::sort(club.eloHistory.begin(), club.eloHistory.end());

	if (!anyRanking)
		dataSet.warnings.push_back("Classement ClubElo indisponible : force des clubs estimee sur les seuls resultats de la saison.");
	else if (!unmatched.empty())
		{
		std::string names;
		for (const std::string& name : unmatched) names += (names.empty() ? "" : ", ") + name;
		dataSet.warnings.push_back("ClubElo : clubs non reconnus (supposes de niveau moyen, corriges par leurs resultats) : " + names + ".");
		}
	}

// Backtest d'une journee : on ne garde que les notes connues avant son premier match (pas de fuite
// d'information future). Sans date de match connue pour la journee, rien n'est retire.
void WMPGTruncateClubElo(WMPGMercatoDataSet& dataSet, int gameweek)
	{
	std::string first;
	for (const WMPGFixture& fixture : dataSet.fixtures)
		if (fixture.gameweek == gameweek && fixture.date.size() >= 10 && (first.empty() || fixture.date.substr(0, 10) < first))
			first = fixture.date.substr(0, 10);
	if (first.empty()) return;

	for (auto& [id, club] : dataSet.clubs)
		std::erase_if(club.eloHistory, [&](const auto& entry) { return entry.first >= first; });
	}
