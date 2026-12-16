#pragma once

// Competition MPG selectionnable : ligue (division d'une ligue privee ou publique) ou tournoi
// (elimination directe a prix fixes), telle que listee par le dashboard (WMPGClient::GetDashboard),
// la liste des tournois publics (WMPGClient::GetPublicTournaments) ou creee pour une simulation.
// C'est l'entree de WMPGDataProvider::Load.

#include <string>

enum class WMPGCompetitionType
	{
	League,
	Tournament
	};

struct WMPGCompetition
	{
	WMPGCompetitionType type = WMPGCompetitionType::League;

	std::string id;                 // leagueId / tournamentId MPG (ou "simulation_...").
	std::string name;

	std::string divisionId;         // Ligue : division ou se joue la saison (/division/{id}).
	std::string teamId;             // Notre equipe (/team/{id}) ; vide si on n'est pas inscrit.

	int championshipId = 0;     // 0 si le dashboard ne le fournit pas.

	// Etat de la ligue selon le dashboard (leagueStatuses : 1 creation, 3 mercato,
	// 4 saison en cours, 5 terminee ; isLive : journee en cours).
	int divisionStatus = 0;
	bool isLive = false;

	// Tournois publics (liste des tournois ouverts).
	int usersQuantity = 0;
	long long startInSeconds = -1;     // -1 : inconnu.

	// Simulation de tournoi (id "simulation_tournament_..." : pas de tournoi MPG, prix = cote).
	int simulatedBudget = 250;
	int simulatedPlayersByClub = 3;     // 0 : pas de limite.
	bool IsSimulatedTournament() const { return type == WMPGCompetitionType::Tournament && id.rfind("simulation_", 0) == 0; }
	};