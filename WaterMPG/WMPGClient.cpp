#include "WMPGClient.h"

#include <WUJson.h>

#include <cctype>
#include <cstdlib>
#include <stdexcept>
#include <string>
#include <set>
#include <utility>

namespace
	{
	// Nom affichable d'une tuile du dashboard : le champ varie selon le type de tuile.
	std::string GetCompetitionName(const Water::WUJson& tile)
		{
		std::string name = tile.Get("name").GetString("");
		if (!name.empty()) return name;

		name = tile.Get("title").GetString("");
		if (!name.empty()) return name;

		name = tile.Get("leagueName").GetString("");
		if (!name.empty()) return name;

		name = tile.Get("tournamentName").GetString("");
		if (!name.empty()) return name;

		name = tile.Get("shortId").GetString("");
		if (!name.empty()) return name;

		return "Competition";
		}
	}

void WMPGClient::SetToken(const std::string& token)
	{
	// Tolere un token colle tel quel depuis le navigateur : "Bearer <token>",
	// retours a la ligne, espaces ou guillemets autour.
	std::string cleaned;
	for (const char character : token)
		if (!std::isspace(static_cast<unsigned char>(character)) && character != '"' && character != '\'')
			cleaned += character;

	if (cleaned.size() >= 6)
		{
		std::string prefix = cleaned.substr(0, 6);
		for (char& character : prefix)
			character = static_cast<char>(std::tolower(static_cast<unsigned char>(character)));

		if (prefix == "bearer")
			cleaned.erase(0, 6);
		}

	m_token = cleaned;
	}

std::vector<WMPGCompetition> WMPGClient::GetDashboard() const
	{
	if (!IsAuthenticated())
		throw std::runtime_error("WMPGClient: aucun token d'authentification.");

	// Reponse : { orderedTiles: [ { type: "league" | "tournament" | ..., leagueId / tournamentId,
	// divisionId, teamId, divisionStatus (1 creation, 3 mercato, 4 saison, 5 terminee), isLive,
	// championshipId (nombre ou chaine) } ] }. Les autres types de tuiles sont ignores.
	const std::string response = GetAuthenticated("/dashboard");

	Water::WUJson root;

	try
		{
		root = Water::WUJson::Parse(response);
		}
	catch (const std::exception& exception)
		{
		throw std::runtime_error(std::string("WMPGClient: reponse JSON invalide: ") + exception.what());
		}

	const Water::WUJson orderedTiles = root.Get("orderedTiles");

	if (!orderedTiles.IsArray())
		throw std::runtime_error("WMPGClient: le dashboard ne contient pas de tableau orderedTiles.");

	std::vector<WMPGCompetition> competitions;

	for (const Water::WUJson& tile : orderedTiles.GetArray())
		{
		if (!tile.IsObject())
			continue;

		const std::string type = tile.Get("type").GetString("");

		WMPGCompetition competition;

		if (type == "league")
			{
			competition.type = WMPGCompetitionType::League;
			competition.id = tile.Get("leagueId").GetString("");
			competition.name = GetCompetitionName(tile);
			competition.divisionId = tile.Get("divisionId").GetString("");
			competition.teamId = tile.Get("teamId").GetString("");
			}
		else if (type == "tournament")
			{
			competition.type = WMPGCompetitionType::Tournament;
			competition.id = tile.Get("tournamentId").GetString("");
			competition.name = GetCompetitionName(tile);
			competition.divisionId = tile.Get("divisionId").GetString("");
			competition.teamId = tile.Get("teamId").GetString("");
			}
		else
			{
			continue;
			}

		if (competition.id.empty())
			continue;

		const Water::WUJson divisionStatus = tile.Get("divisionStatus").IsNumber() ? tile.Get("divisionStatus") : tile.Get("status");
		if (divisionStatus.IsNumber())
			competition.divisionStatus = static_cast<int>(divisionStatus.GetNumber());
		competition.isLive = tile.Get("isLive").GetBool(false);

		const Water::WUJson championshipId = tile.Get("championshipId");
		if (championshipId.IsNumber())
			competition.championshipId = static_cast<int>(championshipId.GetNumber());
		else if (championshipId.IsString())
			competition.championshipId = std::atoi(championshipId.GetString().c_str());

		competitions.push_back(std::move(competition));
		}

	return competitions;
	}

void WMPGClient::RefreshLeagueState(WMPGCompetition& competition) const
	{
	for (const WMPGCompetition& current : GetDashboard())
		if (current.type == competition.type && current.id == competition.id && current.divisionId == competition.divisionId)
			{
			competition.divisionStatus = current.divisionStatus;
			competition.isLive = current.isLive;
			return;
			}
	}

std::string WMPGClient::GetAuthenticated(const std::string& path) const
	{
	if (!IsAuthenticated())
		throw std::runtime_error("WMPGClient: aucun token d'authentification.");

	return Get(std::string(API_BASE_URL) + path, true);
	}

std::string WMPGClient::GetPublic(const std::string& path) const
	{
	return Get(std::string(API_BASE_URL) + PUBLIC_DATA_PATH + path, false);
	}

std::string WMPGClient::Get(const std::string& url, bool authenticated, int timeoutMs) const
	{
	Water::WUcURL curl;

	Water::WUcURLRequest request;
	request.url = url;
	request.headers = GetHeaders(authenticated);
	if (timeoutMs > 0) request.timeoutMs = timeoutMs;
	const Water::WUcURLResponse response = curl.Perform(request);

	if (response.HasTransportError())
		throw std::runtime_error("WMPGClient: erreur reseau (" + url + "): " + response.error);

	if (!response.IsHttpSuccess())
		throw std::runtime_error("WMPGClient: erreur HTTP " + std::to_string(response.statusCode) + " (" + url + ").");

	return response.body;
	}

// En-tetes de l'application web MPG (l'API filtre sur application / platform / client-version).
Water::WUcURLHeaders WMPGClient::GetHeaders(bool authenticated) const
	{
	Water::WUcURLHeaders headers =
		{
			{ "Accept", "application/json" },
			{ "application", "mpg" },
			{ "client-language", "fr-FR" },
			{ "client-version", "13.7.0" },
			{ "platform", "web" }
		};

	if (authenticated)
		headers.push_back({ "Authorization", "Bearer " + m_token });

	return headers;
	}

std::vector<WMPGCompetition> WMPGClient::GetPublicTournaments(std::string& warning, const std::atomic<bool>* cancelRequested) const
	{
	if (!IsAuthenticated())
		throw std::runtime_error("WMPGClient: aucun token d'authentification.");

	std::vector<WMPGCompetition> tournaments;
	std::set<std::string> known;   // Un tournoi peut figurer dans les deux listes : dedoublonnage par id.

	// Entree { type: "mpg_tournament", id, name, championshipId, usersQuantity, startIn (secondes) } ;
	// les ligues publiques (autres types) sont ignorees.
	auto add = [&](const Water::WUJson& entry)
		{
		if (!entry.IsObject() || entry.Get("type").GetString("") != "mpg_tournament") return;

		WMPGCompetition competition;
		competition.type = WMPGCompetitionType::Tournament;
		competition.id = entry.Get("id").GetString("");
		competition.name = entry.Get("name").GetString(competition.id);
		if (competition.id.empty() || !known.insert(competition.id).second) return;

		if (entry.Get("championshipId").IsNumber()) competition.championshipId = static_cast<int>(entry.Get("championshipId").GetNumber());
		if (entry.Get("usersQuantity").IsNumber()) competition.usersQuantity = static_cast<int>(entry.Get("usersQuantity").GetNumber());
		if (entry.Get("startIn").IsNumber()) competition.startInSeconds = static_cast<long long>(entry.Get("startIn").GetNumber());
		tournaments.push_back(std::move(competition));
		};

	// Delai court : MPG laisse parfois la liste complete sans reponse (constate le 2026-12-28).
	constexpr int TIMEOUT_MS = 10000;
	auto fetch = [&](const std::string& path) { return Water::WUJson::Parse(Get(std::string(API_BASE_URL) + path, true, TIMEOUT_MS)); };

	const Water::WUJson first = fetch("/contest/first-public-contests");
	if (first.Get("tournaments").IsArray())
		for (const Water::WUJson& entry : first.Get("tournaments").GetArray())
			add(entry);

	// Liste complete, par pages (ligues et tournois melanges) : { contests: [...], hasNext }.
	// 20 pages au plus, garde-fou contre une pagination qui ne se terminerait pas.
	try
		{
		int offset = 0;
		for (int page = 0; page < 20 && !(cancelRequested && cancelRequested->load()); ++page)
			{
			const Water::WUJson json = fetch("/contest/mixed-public-contests?offset=" + std::to_string(offset));
			const Water::WUJson contests = json.Get("contests");
			if (!contests.IsArray() || contests.GetArray().empty()) break;

			for (const Water::WUJson& entry : contests.GetArray())
				add(entry);

			offset += static_cast<int>(contests.GetArray().size());
			if (!json.Get("hasNext").GetBool(false)) break;
			}
		}
	catch (const std::exception& exception)
		{
		warning = std::string("Liste incomplete, MPG n'a pas renvoye la suite : ") + exception.what();
		}

	return tournaments;
	}
