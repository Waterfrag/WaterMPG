#pragma once

// Application WaterMPG : fenetre principale, menus et disposition des panneaux.
//
// Deroulement :
//  - au lancement, connexion avec le token memorise (WaterMPGData/token.txt) ; s'il
//    n'y en a pas ou s'il est refuse, seule la fenetre de saisie du token est affichee ;
//  - une fois connecte, les panneaux sont ancres (SetupLayout) : "Mes competitions" et
//    "Parametres" a gauche, Mercato / Preparation / Live / Post mortem en onglets au
//    centre, "Joueur" et "Effectif optimal" a droite ;
//  - choisir une competition lance son chargement en arriere-plan (WMPGAppState) ; a
//    chaque nouveau jeu de donnees, l'onglet de l'etape en cours de la ligue est mis au
//    premier plan et l'analyse post mortem de la meme competition est lancee.
//
// Tous les panneaux partagent m_state (donnees chargees, moteur, joueur selectionne).
// Les panneaux post mortem partagent en plus m_postMortem.

#include <WUIApplication.h>
#include <WUIDockLayout.h>

#include "WMPGAppState.h"
#include "WMPGScenarioBank.h"
#include <future>
#include "WMPGDashboardWindow.h"
#include "WMPGChampionshipPanel.h"
#include "WMPGLeagueAnalysisPanel.h"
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
		~WMPGApplication() { m_stopBank=true; if(m_bankJob.valid()) m_bankJob.wait(); }

		bool Create();
		int Run();

	private:
		void Draw();
		void DrawMenu();
		void DrawBank();
		bool m_showBank=false;
		int m_bankGeneration=-1;
		WMPGBank::Request m_request;
		std::atomic<bool> m_stopBank{false};
		std::future<std::string> m_cleanJob;   // Nettoyage de la base de scenarios au demarrage.
		std::string m_cleanReport;
		std::future<WMPGBank::Report> m_bankJob;
		std::string m_bankReport;
		char m_searchBank[96]={};
		std::uintmax_t m_diskBytes=0;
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

		// Declare avant les panneaux : detruit apres eux (leurs taches de fond
		// referencent state.client).
		WMPGAppState m_state;

		WMPGDashboardWindow m_dashboardPanel;
		WMPGMercatoPanel m_mercatoPanel;
		WMPGPreparationPanel m_preparationPanel;
		WMPGLivePanel m_livePanel;
		WMPGLeagueAnalysisPanel m_leagueAnalysisPanel;
		WMPGChampionshipPanel m_championshipPanel;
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
		// Derniere valeur de m_state.dataGeneration traitee (focus de l'onglet de l'etape).
		int m_focusedGeneration = 0;
		// Fenetre a mettre au premier plan apres le dessin des panneaux ("###" + id du panneau).
		std::string m_pendingFocus;
	};
