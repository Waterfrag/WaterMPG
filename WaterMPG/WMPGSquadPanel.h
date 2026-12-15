#pragma once

#include <WUIPanel.h>

#include <cstddef>

class WMPGAppState;

// Effectif optimal propose par l'optimiseur.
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
		std::size_t m_planRun = static_cast<std::size_t>(-1);
	};
