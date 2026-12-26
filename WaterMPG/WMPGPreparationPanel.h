#pragma once

// Preparation du prochain match : compo et bonus recommandes par l'optimiseur
// de compo, comparaison des formations et des bonus, compo enregistree sur MPG.
// Onglets : Compo (titulaires, banc, remplacements tactiques de la formation choisie),
// Bonus, Formations, Effectif (previsions et impact de chaque joueur, explication du
// joueur selectionne), Adversaire (compo probable), Compo MPG actuelle.
// Le calcul tourne en arriere-plan ; il est relance a chaque chargement et apres chaque
// correction manuelle (pas apres un changement de reglage : bouton "Calculer la compo").
// Rien n'est envoye a MPG : la compo est a reporter dans l'application MPG.

#include "WMPGLineupOptimizer.h"

#include <WUIPanel.h>

#include <atomic>
#include <future>
#include <memory>
#include <optional>

class WMPGAppState;

class WMPGPreparationPanel : public Water::WUIPanel
	{
	public:
		explicit WMPGPreparationPanel(WMPGAppState& state);
		~WMPGPreparationPanel() override;

	protected:
		void DrawContent() override;

	private:
		bool IsKnockout() const;
		void StartComputation();
		void CancelComputation();
		void PollComputation();

		void DrawHeader(const WMPGMatchDay& day);
		void DrawRecommendation(const WMPGMatchDay& day);
		void DrawLineupTable(const char* id, const WMPGLineupIds& lineup, bool bench);
		void DrawSubs(const WMPGLineupIds& lineup);
		void DrawLiveSubs(const WMPGMatchDay& day);
		void DrawLiveComparison();
		void DrawBonuses();
		void DrawCompositions();
		void DrawCompositionSelector();
		static constexpr const char* LIVE_SELECTION = "live:";   // Suivi de la formation.
		const WMPGLiveLineup* SelectedLive() const;         // Compo pour le mode live affichee (nullptr : compo tactique).
		bool IsLiveSelected() const { return SelectedLive() != nullptr; }
		const WMPGLineupIds& SelectedLineup() const;
		const WMPGLiveSubPlan* SelectedLiveSubs() const;    // Remplacements live de SelectedLineup (nullptr : ligue sans live).
		std::string LiveSubText(const WMPGLiveSubRule& rule) const;
		void DrawForecasts(const char* id, int first, int last, bool withImpact);
		void DrawImpactCell(const WMPGLineupPlayerImpact* impact);
		void DrawExplanation(const std::string& playerId);

		std::string PlayerName(const std::string& id) const;
		std::string LineupText(const WMPGMatchDay& day, const WMPGLineupIds& lineup) const;

		WMPGAppState& m_state;

		int m_generation = -1;              // inputGeneration du dernier calcul lance.
		std::shared_ptr<std::atomic<bool>> m_cancel;
		std::future<WMPGLineupPlan> m_future;
		std::optional<WMPGLineupPlan> m_plan;
		std::string m_selectedComposition;   // Formation affichee (vide : la recommandee ; LIVE_SELECTION + formation : mode live).
	};
