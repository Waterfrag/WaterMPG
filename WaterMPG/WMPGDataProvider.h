#pragma once

// Interface de l'etape de collecte : remplit un WMPGMercatoDataSet neutre.
// Une nouvelle source (autre API, fichiers, scraping...) = une nouvelle
// implementation, sans impact sur l'evaluation, la cotation ou l'optimisation.
//
// Seule implementation actuelle : WMPGApiDataProvider (API MPG + MPGStats + ClubElo + Betinf).
// Load est appele sur le thread de chargement (WMPGLoadTask) : il ne doit toucher a aucun
// etat partage avec l'interface.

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
	bool externalStatuses = true;       // Etat actuel complementaire : Betinf, sorties sur blessure du dernier match (a couper pour les backtests).
	const std::atomic<bool>* cancelRequested = nullptr;   // Annulation demandee (testee entre les requetes) ; nullptr : jamais.
	};

// Avancement : libelle de l'etape et fraction 0..1 (appele depuis le thread de chargement).
using WMPGProgressCallback = std::function<void(const std::string& step, float progress)>;

class WMPGDataProvider
	{
	public:
		virtual ~WMPGDataProvider() = default;

		virtual std::string GetName() const = 0;

		// Peut lever une exception si les donnees essentielles sont inaccessibles (ou si le chargement est annule).
		// Les donnees secondaires manquantes sont signalees dans WMPGMercatoDataSet::warnings.
		virtual WMPGMercatoDataSet Load(const WMPGCompetition& competition, const WMPGLoadOptions& options, const WMPGProgressCallback& progress) = 0;
	};
