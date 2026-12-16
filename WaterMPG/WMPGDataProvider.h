#pragma once

// Interface de l'etape de collecte : remplit un WMPGMercatoDataSet neutre.
// Une nouvelle source (autre API, fichiers, scraping...) = une nouvelle
// implementation, sans impact sur l'evaluation, la cotation ou l'optimisation.

#include "WMPGCompetition.h"
#include "WMPGMercatoData.h"

#include <atomic>
#include <functional>
#include <string>

struct WMPGLoadOptions
	{
	bool forceRefresh = false;          // Ignore le cache (sauf en secours si le reseau echoue).
	bool loadPlayerDetails = false;     // Detail match par match de chaque joueur (une requete par joueur).
	bool clubEloHistory = false;        // Classement ClubElo de la veille de chaque journee jouee (backtests).
	const std::atomic<bool>* cancelRequested = nullptr;
	};

using WMPGProgressCallback = std::function<void(const std::string& step, float progress)>;

class WMPGDataProvider
	{
	public:
		virtual ~WMPGDataProvider() = default;

		virtual std::string GetName() const = 0;

		// Peut lever une exception si les donnees essentielles sont inaccessibles.
		virtual WMPGMercatoDataSet Load(const WMPGCompetition& competition, const WMPGLoadOptions& options, const WMPGProgressCallback& progress) = 0;
	};
