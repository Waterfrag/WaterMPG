#pragma once

#include <WUIPanel.h>

#include <cstddef>
#include <vector>

class WMPGAppState;

// Contexte de la ligue (modifiable) et tableau des joueurs evalues / cotes.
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

		// Lignes affichees (indices dans dataSet.players), filtrees et triees.
		std::vector<std::size_t> m_rows;
		std::size_t m_rowsRunCounter = static_cast<std::size_t>(-1);
		bool m_rowsDirty = true;
		int m_sortColumn = 5;
		bool m_sortDescending = true;
	};
