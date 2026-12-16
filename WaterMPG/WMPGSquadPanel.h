#pragma once

#include <WUIPanel.h>

#include <cstddef>

class WMPGAppState;

// Effectif optimal propose par l'optimiseur d'effectif (calcule en arriere-plan par le
// moteur) : classement des formations candidates (points par journee, cout, repartition
// des credits), puis l'effectif de la formation choisie avec les mises conseillees.
class WMPGSquadPanel : public Water::WUIPanel
	{
	public:
		explicit WMPGSquadPanel(WMPGAppState& state);

	protected:
		void DrawContent() override;

	private:
		WMPGAppState& m_state;

		// Formation affichee dans le classement de l'optimiseur (0 : effectif retenu).
		std::size_t m_selectedAlternative = 0;
		std::size_t m_planRun = static_cast<std::size_t>(-1);     // Compteur de calculs du moteur vu en dernier.
	};
