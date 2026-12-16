#pragma once

// Suivi du match MPG de la journee en cours (ou du dernier match joue) :
// notes en direct, buts reels, buts MPG, bonus (defense, capitaine, bonus joues),
// remplacements, score calcule par le moteur de match.
// Le detail du match est rafraichi en arriere-plan (automatiquement pendant la journee).
// Le match initial vient du jeu de donnees charge (matchDay->liveMatch) ; les
// rafraichissements interrogent directement l'API (division-match / tournament-match).

#include "WMPGMatchEngine.h"
#include "WMPGMatchParser.h"

#include <WUIPanel.h>

#include <chrono>
#include <future>
#include <optional>
#include <string>

class WMPGAppState;

class WMPGLivePanel : public Water::WUIPanel
	{
	public:
		explicit WMPGLivePanel(WMPGAppState& state);
		~WMPGLivePanel() override;

	protected:
		void DrawContent() override;

	private:
		// Resultat d'un rafraichissement (thread de fond).
		struct Fetched
			{
			std::string requestedId;        // Match demande : resultat ignore si un rechargement a change de match entre-temps.
			std::optional<WMPGDivisionMatch> match;
			std::string error;
			};

		void SetMatch(WMPGDivisionMatch match);
		void StartRefresh();
		void PollRefresh();

		void DrawScore();
		void DrawTeam(const char* id, const WMPGTeamResult& team, const WMPGTeamSheet& sheet, const std::string& teamName);

		std::string Name(int player) const;

		WMPGAppState& m_state;
		WMPGMatchEngine m_engine;

		int m_generation = -1;              // dataGeneration du match affiche.
		std::optional<WMPGDivisionMatch> m_match;
		WMPGMatch m_engineMatch;            // Feuilles telles que jouees par le moteur.
		WMPGMatchResult m_result;

		bool m_autoRefresh = true;
		int m_refreshSeconds = 60;
		std::future<Fetched> m_future;      // Un seul rafraichissement a la fois.
		std::chrono::steady_clock::time_point m_lastRefresh;
		std::string m_lastUpdate;
		std::string m_error;
	};
