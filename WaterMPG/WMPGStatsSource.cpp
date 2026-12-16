#include "WMPGStatsSource.h"

#include <WUJson.h>
#include <WUcURL.h>

#include <algorithm>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>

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
