#pragma once

// Collecte des donnees via l'API MPG (api.mpg.football).
//
// Donnees publiques (/api/data/...) : championnats, clubs, pool de joueurs
// (saison en cours et N-1), statistiques detaillees par joueur.
// Donnees authentifiees : division (regles, coachs, tour de mercato, journees),
// equipes (budget, effectifs), regles MPG, calendrier.
//
// Toutes les reponses sont mises en cache (JSON brut) dans WaterMPGData/cache.

#include "WMPGCache.h"
#include "WMPGDataProvider.h"

#include <map>
#include <optional>
#include <string>

class WMPGClient;

namespace Water { class WUJson; }

class WMPGApiDataProvider : public WMPGDataProvider
	{
	public:
		WMPGApiDataProvider(const WMPGClient& client, WMPGCache cache);

		std::string GetName() const override { return "API MPG"; }

		WMPGMercatoDataSet Load(const WMPGCompetition& competition, const WMPGLoadOptions& options, const WMPGProgressCallback& progress) override;

	private:
		enum class Access
			{
			Public,
			Authenticated
			};

		// Telecharge (ou lit en cache) une ressource. En cas d'echec : leve une
		// exception si required, sinon ajoute un avertissement et renvoie nullopt.
		std::optional<Water::WUJson> Fetch(const std::string& path, Access access, long long maxAgeSeconds, bool required,
			const WMPGLoadOptions& options, WMPGMercatoDataSet& dataSet) const;

		// Journee en cours : etape, match du coach, compo enregistree, match en direct.
		struct MatchDayInputs
			{
			const WMPGCompetition* competition = nullptr;
			const Water::WUJson* division = nullptr;
			std::map<std::string, WMPGCoachTeam> teams;
			int currentGameweek = 0;
			int totalGameweeks = 0;
			int firstRealGameweek = 0;
			bool oneWay = false;
			};

		void LoadMatchDay(const MatchDayInputs& inputs, const WMPGLoadOptions& options, WMPGMercatoDataSet& dataSet) const;
		void LoadTournamentMatchDay(const WMPGCompetition& competition, const Water::WUJson& tournament, const WMPGLoadOptions& options, WMPGMercatoDataSet& dataSet) const;

		const WMPGClient& m_client;
		WMPGCache m_cache;
	};
