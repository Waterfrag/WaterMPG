#pragma once

// Matchs MPG en direct de toutes les competitions du compte, independamment de la competition chargee.
//
// En haut, un tableau des matchs en cours (dashboard MPG : ligues et tournois dont la journee est en
// direct) : score (buts reels connus, buts MPG estimes entre parentheses), chances de victoire / nul /
// defaite. Le premier est selectionne par defaut ; en dessous, le detail du match selectionne : notes en
// direct, buts reels, buts MPG, bonus, remplacements, score calcule par le moteur de match, prediction.
//
// Chaque competition en direct est chargee en arriere-plan comme un chargement normal (cache compris,
// une a la fois, la selectionnee d'abord) : le jeu de donnees donne le match, le nom des equipes et les
// previsions des joueurs. La competition deja chargee dans l'application reprend ses donnees sans
// requete. Les rafraichissements du direct interrogent directement l'API (division-match / tournament-match).

#include "WMPGCompetition.h"
#include "WMPGLineupOptimizer.h"
#include "WMPGMatchEngine.h"
#include "WMPGMatchParser.h"
#include "WMPGMercatoData.h"

#include <WUIPanel.h>

#include <atomic>
#include <chrono>
#include <future>
#include <memory>
#include <optional>
#include <string>
#include <vector>

class WMPGAppState;

class WMPGLivePanel : public Water::WUIPanel
	{
	public:
		explicit WMPGLivePanel(WMPGAppState& state);
		~WMPGLivePanel() override;

	protected:
		void DrawContent() override;

	private:
		// Resultat d'un rafraichissement du match (thread de fond).
		struct Fetched
			{
			std::optional<WMPGDivisionMatch> match;
			std::string error;
			};

		struct PredictionResult
			{
			std::shared_ptr<const WMPGLiveForecast> forecast;
			WMPGLivePrediction prediction;
			};

		// Un match en direct (une competition du dashboard).
		struct Entry
			{
			~Entry();

			WMPGCompetition competition;

			// Jeu de donnees de la competition (match du direct, equipes, previsions des joueurs).
			std::shared_ptr<const WMPGMercatoDataSet> data;
			std::string loadError;
			bool loading = false;

			std::optional<WMPGDivisionMatch> match;
			WMPGMatch engineMatch;              // Feuilles telles que jouees par le moteur.
			WMPGMatchResult result;
			// Match en cours : moteur joue avec les notes reelles et les notes estimees des joueurs en
			// attente (score entre parentheses, colonne But MPG, deroulement).
			std::optional<WMPGMatchResult> estimated;

			std::future<Fetched> refresh;       // Un seul rafraichissement a la fois.
			std::chrono::steady_clock::time_point lastRefresh;
			std::string lastUpdate;
			std::string error;

			// Prediction. Les previsions des joueurs (notes et buts attendus, scenarios) sont calculees une
			// seule fois par match et par jeu de donnees : les mises a jour du direct ne font que remplacer
			// ce qui est connu.
			std::shared_ptr<const WMPGLiveForecast> forecast;
			std::shared_ptr<std::atomic<bool>> predictionCancel;
			std::future<PredictionResult> predictionFuture;
			std::optional<WMPGLivePrediction> prediction;
			bool predictionDirty = false;      // Match mis a jour depuis la derniere prediction lancee.

			const WMPGMatchDay* Day() const { return data && data->matchDay ? &*data->matchDay : nullptr; }
			bool Open() const { return match && match->status != WMPGDivisionMatchStatus::Finished; }
			std::string TeamName(const std::string& teamId) const;
			std::string Name(int player) const;
			void CancelPrediction();
			};

		// Liste des competitions en direct (dashboard).
		struct DashboardResult
			{
			std::vector<WMPGCompetition> competitions;
			std::string error;
			};
		struct LoadResult
			{
			std::string competitionId;
			std::shared_ptr<const WMPGMercatoDataSet> data;
			std::string error;
			};

		void StartDashboard();
		void PollDashboard();

		void StartLoads();
		void PollLoad();
		void SetData(Entry& entry, std::shared_ptr<const WMPGMercatoDataSet> data);

		void SetMatch(Entry& entry, WMPGDivisionMatch match);
		void UpdateEstimate(Entry& entry);
		void StartRefresh(Entry& entry);
		void PollRefresh(Entry& entry);

		void StartPrediction(Entry& entry);
		void PollPrediction(Entry& entry);

		void DrawTable();
		void DrawDetail(Entry& entry);
		void DrawScore(Entry& entry);
		void DrawPrediction(Entry& entry);
		void DrawTeam(Entry& entry, const char* id, bool home);

		Entry* Selected();

		WMPGAppState& m_state;
		WMPGMatchEngine m_engine;

		std::vector<std::unique_ptr<Entry>> m_entries;
		std::string m_selectedId;           // Competition du match affiche (la premiere par defaut).

		std::future<DashboardResult> m_dashboard;
		bool m_dashboardRequested = false;
		std::chrono::steady_clock::time_point m_lastDashboard;
		std::string m_dashboardError;

		// Chargement des competitions : un a la fois.
		std::future<LoadResult> m_load;
		std::shared_ptr<std::atomic<bool>> m_loadCancel;

		int m_generation = -1;              // dataGeneration de l'application deja reprise.

		bool m_autoRefresh = true;
		int m_refreshSeconds = 60;
	};
