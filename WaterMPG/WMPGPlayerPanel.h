#pragma once

#include <WUIPanel.h>

#include <string>

struct WMPGPlayerProfile;

class WMPGAppState;

// Detail du joueur selectionne : decomposition de la note, mises, statistiques, calendrier.
class WMPGPlayerPanel : public Water::WUIPanel
	{
	public:
		explicit WMPGPlayerPanel(WMPGAppState& state);

	protected:
		void DrawContent() override;

	private:
		void DrawCorrections(const WMPGPlayerProfile& player);

		WMPGAppState& m_state;

		// Saisie d'une correction (remise a zero au changement de joueur).
		std::string m_formPlayerId;
		int m_formKind = 0;
		int m_formValue = 0;
		int m_formFrom = 1;
		int m_formTo = 0;
		bool m_formForced = false;
		bool m_correctionsEdited = false;   // Applique au debut de l'image suivante.
	};
