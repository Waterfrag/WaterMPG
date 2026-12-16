#pragma once

#include "WMPGCompetition.h"

#include <WUIPanel.h>

#include <functional>
#include <string>
#include <vector>

class WMPGClient;

class WMPGDashboardWindow : public Water::WUIPanel
	{
	public:
		using CompetitionSelectedCallback = std::function<void(const WMPGCompetition&)>;

		explicit WMPGDashboardWindow(WMPGClient& client);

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
		void LoadPublicTournaments();

		WMPGClient& m_client;

		std::vector<WMPGCompetition> m_competitions;

		CompetitionSelectedCallback m_competitionSelectedCallback;

		bool m_loading = false;
		std::string m_error;
		std::string m_selectedCompetitionId;
		int m_simulationChampionship = 0;

		// Tournois publics.
		std::vector<WMPGCompetition> m_tournaments;
		bool m_tournamentsLoaded = false;
		std::string m_tournamentError;
		char m_tournamentId[96] = {};
		int m_tournamentChampionship = 0;
		int m_tournamentBudget = 250;
		int m_tournamentPlayersByClub = 3;
	};