#pragma once

#include <WUIPanel.h>

class WMPGAppState;

// Detail du joueur selectionne : decomposition de la note, mises, statistiques, calendrier.
class WMPGPlayerPanel : public Water::WUIPanel
	{
	public:
		explicit WMPGPlayerPanel(WMPGAppState& state);

	protected:
		void DrawContent() override;

	private:
		WMPGAppState& m_state;
	};
