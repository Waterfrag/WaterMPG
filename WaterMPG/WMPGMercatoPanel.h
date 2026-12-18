#pragma once

#include <WUIPanel.h>

#include <cstddef>
#include <vector>

class WMPGAppState;

// Onglet Mercato : progression du chargement, contexte de la ligue (modifiable : coachs,
// budgets, tour, journees couvertes, effectif minimal) et tableau de tous les joueurs du
// championnat avec leur evaluation (note, titularisation, buts...) et leur fourchette de
// mise (min / cible / max), a cote de notre offre en cours au tour de mercato. Cliquer une ligne
// selectionne le joueur (panneau Joueur).
// Une modification du contexte relance le pipeline si le recalcul automatique est actif.
class WMPGMercatoPanel : public Water::WUIPanel
	{
	public:
		explicit WMPGMercatoPanel(WMPGAppState& state);

	protected:
		void DrawContent() override;

	private:
		void DrawLoading();
		void DrawContext();
		void DrawFilters();
		void DrawPlayerTable();

		void RebuildRows();

		WMPGAppState& m_state;

		// Filtres.
		int m_positionFilter = 0;       // 0 = tous, 1..4 = G, D, M, A.
		char m_search[64] = {};
		bool m_onlyAvailable = true;
		bool m_onlyRecommended = false;
		bool m_onlyPlan = false;
		bool m_onlyPendingBids = false;  // Seulement les joueurs sur lesquels on a une offre en cours.
		bool m_showUncertain = true;     // Incertains, blesses, suspendus, absents.
		bool m_showOverrated = true;     // Joueurs commentes "Surcote" par le module de prix.

		// Lignes affichees (indices dans dataSet.players), filtrees et triees. Reconstruites quand
		// un filtre ou le tri change (m_rowsDirty) ou apres chaque calcul du moteur (compteur de
		// calculs, incremente aussi par un nouveau jeu de donnees : indices toujours valides).
		std::vector<std::size_t> m_rows;
		std::size_t m_rowsRunCounter = static_cast<std::size_t>(-1);
		bool m_rowsDirty = true;
		int m_sortColumn = 5;           // Colonne (enum Column du .cpp) ; remplace par le tri ImGui des la premiere image.
		bool m_sortDescending = true;
	};
