#include "WMPGStatsSource.h"

#include <WUJson.h>
#include <WUcURL.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <ctime>
#include <map>
#include <optional>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>

namespace
	{
	// Liste des championnats MPGStats : [ { id (= id MPG), cleanName } ], cache 7 jours.
	constexpr const char* LEAGUES_URL = "https://backend.mpgstats.fr/leagues/summary.json";
	// Fichier d'un championnat : LEAGUE_URL + cleanName + ".json", cache 24 h.
	constexpr const char* LEAGUE_URL = "https://api.mpgstats.fr/leagues/";
	constexpr long long DAY = 24 * 3600;

	std::string Download(const std::string& url)
		{
		Water::WUcURL curl;
		const Water::WUcURLResponse response = curl.Get(url, { { "Accept", "application/json" } });
		if (response.HasTransportError()) throw std::runtime_error("erreur reseau (" + url + ") : " + response.error);
		if (!response.IsHttpSuccess()) throw std::runtime_error("erreur HTTP " + std::to_string(response.statusCode) + " (" + url + ")");
		return response.body;
		}

	// Contenu frais du cache, sinon telecharge, sinon cache perime (sans avertissement : des encheres
	// de quelques jours restent representatives). error : raison du dernier echec de telechargement.
	std::optional<Water::WUJson> Fetch(const std::string& url, const std::string& key, long long maxAge, const WMPGCache& cache, bool forceRefresh, std::string& error)
		{
		auto parse = [](const std::string& content) -> std::optional<Water::WUJson>
			{
			try { return Water::WUJson::Parse(content); }
			catch (...) { return std::nullopt; }
			};

		if (!forceRefresh)
			if (const auto cached = cache.Get(key, maxAge))
				if (auto json = parse(*cached)) return json;

		try
			{
			const std::string content = Download(url);
			if (auto json = parse(content))
				{
				cache.Put(key, content);
				return json;
				}
			error = "reponse JSON invalide (" + url + ")";
			}
		catch (const std::exception& exception)
			{
			error = exception.what();
			}

		if (const auto stale = cache.Get(key, -1))
			if (auto json = parse(*stale)) return json;
		return std::nullopt;
		}

	// Nom MPGStats du championnat (ex. 4 -> "Ligue-2") : les identifiants sont ceux de MPG.
	std::optional<std::string> LeagueName(int championshipId, const WMPGCache& cache, bool forceRefresh, std::string& error)
		{
		const auto leagues = Fetch(LEAGUES_URL, "mpgstats_leagues", 7 * DAY, cache, forceRefresh, error);
		if (!leagues || !leagues->IsArray()) return std::nullopt;
		for (const Water::WUJson& league : leagues->GetArray())
			if (static_cast<int>(league.Get("id").GetNumber(-1)) == championshipId)
				return league.Get("cleanName").GetString("");
		error = "championnat " + std::to_string(championshipId) + " absent de MPGStats";
		return std::nullopt;
		}

	double Number(const Water::WUJson& object, const std::string& key)
		{
		const Water::WUJson value = object.Get(key);
		return value.IsNumber() ? value.GetNumber() : -1.0;
		}

	// Bloc "a" d'un joueur (periode par defaut, prix du premier tour) -> echantillons par taille.
	// Cles : n, BR1..3, m, D1a, Q1a, Q2a, Q3a, D9a, M (toutes tailles) ; n8, BR18..38, m8, Q18, Q28, Q38, D98, M8 (8 coachs).
	// n : ventes observees ; BRt : part des ligues (en %) ou le joueur est achete au tour t ; m / M : prix
	// min / max ; D1 / D9 : deciles ; Q1..Q3 : quartiles. Une valeur absente vaut -1 (ignoree). Un
	// echantillon de moins de 3 quantiles est vide (Valid() faux).
	WMPGAuctionMarket ReadMarket(const Water::WUJson& block)
		{
		WMPGAuctionMarket market;
		const char* suffixes[] = { "", "6", "8", "10" };
		for (int s = 0; s < 4; ++s)
			{
			const std::string x = suffixes[s];
			WMPGAuctionMarket::Sample& sample = market.samples[s];
			sample.sales = static_cast<int>(std::max(0.0, Number(block, "n" + x)));
			for (int turn = 0; turn < 3; ++turn)
				sample.buyRate[turn] = std::max(0.0, Number(block, "BR" + std::to_string(turn + 1) + x)) / 100.0;

			const std::string q = s == 0 ? "a" : x;
			const std::pair<double, std::string> points[] =
				{
					{ 0.0, "m" + x }, { 0.1, "D1" + q }, { 0.25, "Q1" + q }, { 0.5, "Q2" + q }, { 0.75, "Q3" + q }, { 0.9, "D9" + q }, { 1.0, "M" + x },
				};
			for (const auto& [probability, key] : points)
				{
				const double value = Number(block, key);
				if (value <= 0.0) continue;
				// Quantiles croissants (arrondis de la source).
				if (!sample.quantiles.empty() && value < sample.quantiles.back().second) continue;
				sample.quantiles.push_back({ probability, value });
				}
			if (sample.quantiles.size() < 3) sample.quantiles.clear();
			}
		return market;
		}
	}

void WMPGAttachAuctionMarkets(WMPGMercatoDataSet& dataSet, const WMPGCache& cache, bool forceRefresh)
	{
	if (dataSet.tournament) return;     // Tournoi : prix fixes, pas d'encheres.

	std::string error;
	int championshipId = 0;
	try { championshipId = std::stoi(dataSet.league.championshipId); }
	catch (...) { return; }

	const auto name = LeagueName(championshipId, cache, forceRefresh, error);
	const auto league = name ? Fetch(LEAGUE_URL + *name + ".json", "mpgstats_league_" + std::to_string(championshipId), DAY, cache, forceRefresh, error) : std::nullopt;
	if (!league || !league->Get("p").IsArray())
		{
		if (error.empty()) error = "fichier du championnat sans liste de joueurs";
		dataSet.warnings.push_back("Encheres MPGStats indisponibles (prix de marche estime) : " + error);
		return;
		}

	std::map<std::string, std::size_t> byId;
	for (std::size_t p = 0; p < dataSet.players.size(); ++p) byId[dataSet.players[p].id] = p;

	// Tableau "p" : { k (numero MPG du joueur), a (bloc encheres) }. Un joueur n'est retenu que si son
	// echantillon toutes tailles est exploitable.
	int attached = 0;
	for (const Water::WUJson& entry : league->Get("p").GetArray())
		{
		const Water::WUJson block = entry.Get("a");
		if (!block.IsObject()) continue;
		const auto found = byId.find("mpg_championship_player_" + std::to_string(static_cast<long long>(entry.Get("k").GetNumber(0))));
		if (found == byId.end()) continue;
		WMPGAuctionMarket market = ReadMarket(block);
		if (!market.samples[0].Valid()) continue;
		dataSet.players[found->second].auctionMarket = std::move(market);
		attached++;
		}

	if (attached == 0)
		dataSet.warnings.push_back("Encheres MPGStats : aucun joueur reconnu (prix de marche estime).");
	}

namespace
	{
	constexpr const char* PLAYER_URL = "https://backend.mpgstats.fr/player/auctions/";
	constexpr int MAX_RECENT_PLAYERS = 60;              // Par championnat et par 24 h.
	constexpr long long RECENT_STALE = 7 * DAY;         // Au-dela, un prix "recent" ne l'est plus.

	// Garde les lignes "short" du championnat (~2 % du fichier) : { "k": colonnes, "r": lignes }. nullopt : format inattendu.
	std::optional<std::string> CompactRecent(const std::string& content, int championshipId)
		{
		const Water::WUJson json = Water::WUJson::Parse(content);
		const Water::WUJson keys = json.Get("k");
		if (!keys.IsArray() || !json.Get("r").IsArray()) return std::nullopt;
		int leagueColumn = -1, periodColumn = -1, column = 0;
		for (const Water::WUJson& key : keys.GetArray())
			{
			const std::string name = key.GetString("");
			if (name == "leagueId") leagueColumn = column;
			if (name == "periodType") periodColumn = column;
			column++;
			}
		if (leagueColumn < 0 || periodColumn < 0) return std::nullopt;

		std::string rows;
		for (const Water::WUJson& row : json.Get("r").GetArray())
			if (row.Get(static_cast<std::size_t>(periodColumn)).GetString("") == "short"
				&& static_cast<int>(row.Get(static_cast<std::size_t>(leagueColumn)).GetNumber(-1)) == championshipId)
				rows += (rows.empty() ? "" : ",") + row.Dump();
		return "{\"k\":" + keys.Dump() + ",\"r\":[" + rows + "]}";
		}

	// Lignes compactees -> echantillons par taille et nombre de ligues observees. Colonnes : MPGdivisionSize (0 : toutes),
	// turn (0 : tous), nbBuys, buyRate (% des ligues), <min|d1|q1|q2|q3|d9|max>Price. Prix : ceux du tour 1.
	void ApplyRecent(const std::string& content, WMPGAuctionMarket& market)
		{
		const Water::WUJson json = Water::WUJson::Parse(content);
		std::map<std::string, std::size_t> columns;
		for (const Water::WUJson& key : json.Get("k").GetArray()) columns.emplace(key.GetString(""), columns.size());

		std::array<WMPGAuctionMarket::Sample, 4> recent;
		std::array<double, 4> leagues = {};
		for (const Water::WUJson& row : json.Get("r").GetArray())
			{
			auto number = [&](const char* name)
				{
				const auto found = columns.find(name);
				if (found == columns.end()) return -1.0;
				const Water::WUJson value = row.Get(found->second);
				return value.IsNumber() ? value.GetNumber() : -1.0;
				};
			const int size = static_cast<int>(number("MPGdivisionSize")), turn = static_cast<int>(number("turn"));
			const int s = size == 0 ? 0 : size == 6 ? 1 : size == 8 ? 2 : size == 10 ? 3 : -1;
			const double rate = number("buyRate") / 100.0;
			if (s < 0 || turn < 0 || turn > 3 || rate <= 0.0) continue;
			if (turn == 0)
				{
				recent[s].sales = static_cast<int>(std::max(0.0, number("nbBuys")));
				leagues[s] = recent[s].sales / rate;
				continue;
				}
			recent[s].buyRate[turn - 1] = rate;
			if (turn != 1) continue;
			const std::pair<double, const char*> points[] =
				{ { 0.0, "minPrice" }, { 0.1, "d1Price" }, { 0.25, "q1Price" }, { 0.5, "q2Price" }, { 0.75, "q3Price" }, { 0.9, "d9Price" }, { 1.0, "maxPrice" } };
			for (const auto& [probability, name] : points)
				{
				const double value = number(name);
				if (value <= 0.0 || (!recent[s].quantiles.empty() && value < recent[s].quantiles.back().second)) continue;
				recent[s].quantiles.push_back({ probability, value });
				}
			if (recent[s].quantiles.size() < 3) recent[s].quantiles.clear();
			}

		// Taille trop peu vendue jusqu'ici : lissage vers toutes les tailles, comme Select.
		const WMPGAuctionMarket before = market;
		for (int s = 0; s < 4; ++s)
			{
			const WMPGAuctionMarket::Sample& size = before.samples[s];
			market.samples[s] = WMPGBlendRecentSample(size.Valid() && size.sales >= 8 ? size : before.samples[0], recent[s], leagues[s]);
			}
		}
	}

void WMPGAttachRecentAuctions(WMPGMercatoDataSet& dataSet, const WMPGCache& cache,
	const std::function<bool()>& cancelled, const std::function<void(int done, int total)>& progress)
	{
	if (dataSet.tournament) return;
	int championshipId = 0;
	try { championshipId = std::stoi(dataSet.league.championshipId); }
	catch (...) { return; }

	// Numeros MPGStats ("i") : dans le fichier du championnat, deja en cache a ce stade.
	const std::string suffix = std::to_string(championshipId);
	const auto file = cache.Get("mpgstats_league_" + suffix, -1);
	if (!file) return;
	std::map<std::string, long long> sourceIds;
	try
		{
		for (const Water::WUJson& entry : Water::WUJson::Parse(*file).Get("p").GetArray())
			if (entry.Get("i").IsNumber())
				sourceIds["mpg_championship_player_" + std::to_string(static_cast<long long>(entry.Get("k").GetNumber(0)))] = static_cast<long long>(entry.Get("i").GetNumber());
		}
	catch (...) { return; }

	// Joueurs encore libres les plus disputes : credits que les ligues de meme taille depensent sur chacun.
	std::set<std::string> excluded(dataSet.mercato.unavailablePlayerIds.begin(), dataSet.mercato.unavailablePlayerIds.end());
	for (const WMPGOwnedPlayer& owned : dataSet.mercato.ownedPlayers) excluded.insert(owned.playerId);
	const int coachCount = dataSet.league.coachCount;
	std::vector<std::pair<double, WMPGPlayerProfile*>> targets;
	for (WMPGPlayerProfile& player : dataSet.players)
		{
		if (!player.auctionMarket || excluded.count(player.id) || !sourceIds.count(player.id)) continue;
		const WMPGAuctionMarket::Sample* sample = player.auctionMarket->Select(coachCount);
		if (!sample) continue;
		const double rate = sample->buyRate[0] + sample->buyRate[1] + sample->buyRate[2];
		targets.push_back({ rate * player.auctionMarket->MedianPrice(coachCount), &player });
		}
	std::sort(targets.begin(), targets.end(), [](const auto& a, const auto& b) { return a.first != b.first ? a.first > b.first : a.second->id < b.second->id; });
	if (targets.size() > MAX_RECENT_PLAYERS) targets.resize(MAX_RECENT_PLAYERS);

	// Dates des telechargements des dernieres 24 h : la limite vaut pour toutes les ligues du championnat.
	const std::string quotaKey = "mpgstats_recent_quota_" + suffix;
	const long long now = static_cast<long long>(std::time(nullptr));
	std::vector<long long> downloads;
	if (const auto quota = cache.Get(quotaKey, DAY))
		{
		std::istringstream stream(*quota);
		for (long long date = 0; stream >> date;) if (date > now - DAY) downloads.push_back(date);
		}

	int failures = 0, missing = 0, done = 0;
	bool requested = false;
	for (const auto& target : targets)
		{
		if (cancelled && cancelled()) return;
		if (progress) progress(done++, static_cast<int>(targets.size()));
		WMPGPlayerProfile& player = *target.second;
		const std::string key = "mpgstats_recent_" + suffix + "_" + std::to_string(sourceIds[player.id]);
		std::optional<std::string> content = cache.Get(key, DAY);
		if (!content && failures < 3 && downloads.size() < MAX_RECENT_PLAYERS)
			{
			// Site benevole : pas de rafale ; abandon apres 3 echecs de suite.
			if (requested) std::this_thread::sleep_for(std::chrono::milliseconds(300));
			requested = true;
			downloads.push_back(now);
			std::string quota;
			for (const long long date : downloads) quota += std::to_string(date) + "\n";
			cache.Put(quotaKey, quota);
			try
				{
				content = CompactRecent(Download(PLAYER_URL + std::to_string(sourceIds[player.id]) + ".json"), championshipId);
				}
			catch (...) {}
			if (content) { cache.Put(key, *content); failures = 0; }
			else failures++;
			}
		if (!content) content = cache.Get(key, RECENT_STALE);
		if (!content) { missing++; continue; }
		try { ApplyRecent(*content, *player.auctionMarket); }
		catch (...) { missing++; }
		}
	if (missing > 0)
		dataSet.warnings.push_back("Prix recents MPGStats absents pour " + std::to_string(missing) + " des " + std::to_string(targets.size()) + " joueurs les plus disputes (prix habituels).");
	}
