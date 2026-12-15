#pragma once

#include <string>

enum class WMPGCompetitionType
	{
	League,
	Tournament
	};

struct WMPGCompetition
	{
	WMPGCompetitionType type = WMPGCompetitionType::League;

	std::string id;
	std::string name;

	std::string divisionId;
	std::string teamId;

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