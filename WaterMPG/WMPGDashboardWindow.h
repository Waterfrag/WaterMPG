#pragma once

#include "WMPGCompetition.h"

#include <WUIPanel.h>

#include <atomic>
#include <functional>
#include <future>
#include <string>
#include <vector>

class WMPGClient;

// Panneau "Mes competitions" : point d'entree des chargements.
//  - Simulation sans ligue : mercato fictif sur un championnat (donnees publiques) ;
//  - Tournois : tournoi fictif (prix = cote, budget et limite par club reglables), tournoi
//    saisi par son identifiant, ou tournoi public ouvert de la liste ;
//  - Mes ligues et tournois : competitions du compte MPG (dashboard).
// Le panneau ne charge rien lui-meme : il transmet la competition choisie au callback
// (l'application lance alors le chargement en arriere-plan).
class WMPGDashboardWindow : public Water::WUIPanel
	{
	public:
		using CompetitionSelectedCallback = std::function<void(const WMPGCompetition&)>;

		explicit WMPGDashboardWindow(WMPGClient& client);
		~WMPGDashboardWindow() override;

		// Charge les competitions de l'utilisateur ; renvoie false si la connexion a echoue.
		bool Load();
		const std::string& GetError() const { return m_error; }
		const std::vector<WMPGCompetition>& GetCompetitions() const { return m_competitions; }

		void SetSelectedCompetitionId(const std::string& id) { m_selectedCompetitionId = id; }

		void SetCompetitionSelectedCallback(CompetitionSelectedCallback callback) { m_competitionSelectedCallback = std::move(callback); }

	protected:
		void DrawContent() override;

	private:
		void DrawCompetitionWidget(const WMPGCompetition& competition);
		void DrawSimulation();
		void DrawTournaments();
		void StartPublicTournaments();
		void PollPublicTournaments();

		WMPGClient& m_client;

		std::vector<WMPGCompetition> m_competitions;

		CompetitionSelectedCallback m_competitionSelectedCallback;

		std::string m_error;
		std::string m_selectedCompetitionId;    // Competition surlignee (derniere chargee).
		int m_simulationChampionship = 0;       // Index dans la liste des championnats (pas l'id MPG).

		// Tournois publics (lus en arriere-plan).
		struct TournamentsResult { std::vector<WMPGCompetition> tournaments; std::string error; bool loaded = false; };
		std::future<TournamentsResult> m_tournamentsRequest;
		std::atomic<bool> m_tournamentsCancel = false;
		std::vector<WMPGCompetition> m_tournaments;
		bool m_tournamentsLoaded = false;
		std::string m_tournamentError;
		char m_tournamentId[96] = {};
		int m_tournamentChampionship = 0;
		int m_tournamentBudget = 250;
		int m_tournamentPlayersByClub = 3;
	};