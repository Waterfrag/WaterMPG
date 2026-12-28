#pragma once

// Collecte des donnees via l'API MPG (api.mpg.football).
//
// Donnees publiques (/api/data/...) : championnats, clubs, pool de joueurs
// (saison en cours et N-1), statistiques detaillees par joueur.
// Donnees authentifiees : division (regles, coachs, tour de mercato, journees),
// equipes (budget, effectifs), regles MPG, calendrier.
//
// Toutes les reponses sont mises en cache (JSON brut) dans WaterMPGData/cache.
//
// Sequence de Load (voir le .cpp, une section par etape) :
//   competition (division ou tournoi) -> championnat (saison) -> regles (effectif minimal)
//   -> equipes des coachs -> clubs -> pool de joueurs N et N-1 -> calendrier -> detail par
//   joueur (complet ou cible) -> periode de la competition -> tournoi (prix, contraintes)
//   -> matchs journee par journee -> statuts (blessures, suspensions) -> bilans des clubs
//   -> journee en cours (WMPGMatchDay) -> encheres MPGStats -> classement ClubElo -> blessures Betinf.
// Seuls le pool de joueurs et, pour un tournoi, la liste des joueurs eligibles sont bloquants
// (exception, comme l'annulation) ; le reste degrade le jeu de donnees avec un avertissement.
//
// Duree de cache par ressource : constantes FRESH / HOUR / DAY aux appels de Fetch. FRESH
// (effectifs, compos, matchs en direct) : toujours relu sur MPG, le cache ne sert qu'en secours.

#include "WMPGCache.h"
#include "WMPGDataProvider.h"

#include <map>
#include <optional>
#include <set>
#include <string>

class WMPGClient;

namespace Water { class WUJson; }

class WMPGApiDataProvider : public WMPGDataProvider
	{
	public:
		WMPGApiDataProvider(const WMPGClient& client, WMPGCache cache);

		std::string GetName() const override { return "API MPG"; }

		WMPGMercatoDataSet Load(const WMPGCompetition& competition, const WMPGLoadOptions& options, const WMPGProgressCallback& progress) override;

		// Detail match par match d'un joueur (/championship-player-stats, lecture publique, cache 12 h), charge a
		// la demande (fenetre joueur) ; utilisable hors du thread de l'interface. nullopt et error en cas d'echec.
		std::optional<Water::WUJson> FetchPlayerDetails(const std::string& playerId, int season, std::string& error) const;
		// Applique ce detail au joueur (saison complete, journees de la competition en Ligue Super).
		static void ApplyFetchedPlayerDetails(WMPGPlayerProfile& player, const Water::WUJson& details, const WMPGMercatoDataSet& dataSet);

	private:
		enum class Access
			{
			Public,
			Authenticated
			};

		// Telecharge (ou lit en cache) une ressource. Ordre : cache de moins de maxAgeSeconds (sauf
		// forceRefresh), sinon API (reponse mise en cache), sinon cache perime (avec avertissement).
		// En cas d'echec : leve une exception si required, sinon ajoute un avertissement et renvoie nullopt.
		// Cle de cache : "public" ou "auth" suivi du chemin.
		std::optional<Water::WUJson> Fetch(const std::string& path, Access access, long long maxAgeSeconds, bool required,
			const WMPGLoadOptions& options, WMPGMercatoDataSet& dataSet) const;

		// Journee en cours : etape, match du coach, compo enregistree, match en direct.
		// Donnees deja lues par Load (division, equipes, liveState) transmises a LoadMatchDay.
		struct MatchDayInputs
			{
			const WMPGCompetition* competition = nullptr;
			const Water::WUJson* division = nullptr;
			int divisionStatus = 0;     // Statut de la division, a defaut celui du dashboard.
			std::map<std::string, WMPGCoachTeam> teams;
			int currentGameweek = 0;
			int totalGameweeks = 0;
			int firstRealGameweek = 0;
			bool oneWay = false;
			};

		// Detail match par match (/championship-player-stats) des joueurs de ces effectifs qui ne l'ont pas
		// encore : raison de chaque absence (blessure, suspension), pour ne compter le temps de jeu que
		// sur les matchs ou le joueur etait disponible.
		void LoadSquadDetails(const std::set<std::string>& squadIds, const WMPGLoadOptions& options, WMPGMercatoDataSet& dataSet) const;

		// Matchs de la saison precedente (season) des joueurs qui en ont une. championshipOf : championnat reel du club actuel.
		void LoadPreviousSeasonDetails(std::vector<WMPGPlayerProfile>& players, int season, const std::function<int(const WMPGPlayerProfile&)>& championshipOf,
			const WMPGLoadOptions& options, WMPGMercatoDataSet& dataSet, const WMPGProgressCallback& progress) const;

		// Historique des statuts MPG (blessures, suspensions...) publies avant chaque journee jouee de la saison en
		// cours et de toutes les journees de la saison precedente : remplit statusHistory des saisons des joueurs.
		// A appeler apres le remplissage des joueurs, des clubs et des matchs. Avec token seulement.
		void LoadStatusHistory(const WMPGLoadOptions& options, const WMPGProgressCallback& progress, WMPGMercatoDataSet& dataSet) const;

		// Dernier match de chaque club : detail MPG (/championship-match/{id}) ; un joueur remplace pour blessure que MPG
		// et Betinf donnent disponible passe incertain, un joueur expulse ou qui atteint un seuil de jaunes passe suspendu.
		// A appeler en dernier.
		void LoadLastMatchEvents(const WMPGLoadOptions& options, WMPGMercatoDataSet& dataSet) const;

		// Ligue : remplit dataSet.matchDay (et league.homeByGameweek). A appeler apres le remplissage des joueurs et des clubs.
		void LoadMatchDay(const MatchDayInputs& inputs, const WMPGLoadOptions& options, WMPGMercatoDataSet& dataSet) const;
		// Tournoi rejoint : match du tour en cours.
		void LoadTournamentMatchDay(const WMPGCompetition& competition, const Water::WUJson& tournament, const WMPGLoadOptions& options, WMPGMercatoDataSet& dataSet) const;

		const WMPGClient& m_client;
		WMPGCache m_cache;
	};
