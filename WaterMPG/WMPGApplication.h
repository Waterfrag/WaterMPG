#pragma once

#include <WUIApplication.h>
#include <WUIDockLayout.h>
#include <WUFileDialog.h>

#include "WMPGAppState.h"
#include "WMPGDashboardWindow.h"
#include "WMPGLivePanel.h"
#include "WMPGMercatoPanel.h"
#include "WMPGPostMortemPanels.h"
#include "WMPGPlayerPanel.h"
#include "WMPGPreparationPanel.h"
#include "WMPGSettingsPanel.h"
#include "WMPGSquadPanel.h"
#include "WMPGTokenWindow.h"

class WMPGApplication : public Water::WUIApplication
	{
	public:
		WMPGApplication();

		bool Create();
		int Run();
		void Recalculate();

	private:
		void Draw();
		void DrawMenu();
		void SetupLayout();
		// Affiche l'onglet correspondant a l'etape de la ligue (mercato, preparation, match).
		void FocusPhasePanel(WMPGLeaguePhase phase);
		// Nouvelle competition chargee : analyse post mortem de la meme competition.
		void StartPostMortem();
		void OpenPostMortemPanels();
		// Tente la connexion ; renvoie le message d'erreur, vide en cas de succes.
		std::string Connect(const std::string& token);

		Water::WUIDockLayout m_layout;
		WMPGTokenWindow m_tokenWindow;

		WMPGAppState m_state;

		WMPGDashboardWindow m_dashboardPanel;
		WMPGMercatoPanel m_mercatoPanel;
		WMPGPreparationPanel m_preparationPanel;
		WMPGLivePanel m_livePanel;
		WMPGPlayerPanel m_playerPanel;
		WMPGSquadPanel m_squadPanel;
		WMPGSettingsPanel m_settingsPanel;

		// Analyse post mortem (fenetres ouvertes au chargement d'une ligue ou d'un tournoi).
		WMPGPostMortemState m_postMortem;
		WMPGPostMortemPanel m_postMortemPanel;
		WMPGPostMortemMatchPanel m_postMortemMatchPanel;
		WMPGPostMortemLineupsPanel m_postMortemLineupsPanel;
		WMPGPostMortemStatsPanel m_postMortemStatsPanel;

		bool m_showTokenWindow;
		bool m_savedTokenTried = false;
		int m_focusedGeneration = 0;
		std::string m_pendingFocus;
	};
