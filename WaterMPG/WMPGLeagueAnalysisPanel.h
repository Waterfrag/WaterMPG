#pragma once

// Analyse de ligue : classement previsionnel, force de chaque coach (points par match contre
// chacun des autres), resultats probables de chaque journee a venir et compo estimee de chaque
// coach pour chaque journee (preparation de match complete). Calcul en arriere-plan par l'optimiseur de compo selectionne
// (WMPGLineupOptimizer::AnalyzeLeague), relance a chaque chargement ; lecture seule.

#include "WMPGLeagueAnalysis.h"

#include <WUIPanel.h>

#include <atomic>
#include <future>
#include <memory>
#include <optional>
#include <string>

class WMPGAppState;

class WMPGLeagueAnalysisPanel : public Water::WUIPanel
	{
	public:
		explicit WMPGLeagueAnalysisPanel(WMPGAppState& state);
		~WMPGLeagueAnalysisPanel() override;

	protected:
		void DrawContent() override;

	private:
		void StartComputation(bool newPlayoffPlan = false);   // Vrai : bonus a garder pour les playoffs recalcules (reglages modifies).
		void CancelComputation();
		void PollComputation();

		void DrawControls(const WMPGMatchDay& day);
		void DrawStandings(const WMPGMatchDay& day);
		void DrawGameweeks(const WMPGMatchDay& day);
		void DrawLineups(const WMPGMatchDay& day);
		bool GameweekCombo(const char* id, int& gameweek, bool simulatedOnly) const;
		std::string PlayerName(const std::string& id) const;

		WMPGAppState& m_state;

		int m_generation = -1;              // inputGeneration du dernier calcul lance.
		int m_choiceVersion = 0;            // playoffChoiceVersion du dernier calcul lance (bonus a garder choisis a la main).
		std::shared_ptr<std::atomic<bool>> m_cancel;
		std::shared_ptr<std::atomic<int>> m_progress;
		std::shared_ptr<std::atomic<int>> m_progressTotal;
		std::future<WMPGLeagueAnalysis> m_future;
		std::optional<WMPGLeagueAnalysis> m_analysis;

		// Reglages du calcul.
		int m_draws = 5000;
		bool m_strength = false;   // Decoche par defaut : allonge nettement le calcul.

		// Affichage.
		int m_resultsGameweek = 0;
		int m_lineupsGameweek = 0;
		std::string m_lineupsTeam;          // Vide : tous les coachs.
	};
