#pragma once

// Analyse de ligue : projection du reste de la saison pour tous les coachs.
//
// Pour chaque journee restante de la saison reguliere, la preparation de match complete (optimiseur de
// compo) est lancee pour chaque coach contre son adversaire reel, avec son stock de bonus (diminue des
// bonus recommandes aux journees precedentes). Puis des saisons completes sont simulees avec ces compos :
// memes prestations de joueurs pour tous les matchs d'un tirage, playoffs eventuels (compos heuristiques). On en tire le classement
// previsionnel, les resultats probables de chaque affiche et la force de chaque coach
// (points par match contre chacun des autres, independamment du calendrier).

#include "WMPGMatchDay.h"
#include "WMPGMercatoData.h"

#include <atomic>
#include <map>
#include <string>
#include <vector>

// Compos de la preparation de match : [journee de ligue][coach].
using WMPGLeagueLineups = std::map<int, std::map<std::string, WMPGLineupIds>>;

struct WMPGLeagueAnalysisInput
	{
	const WMPGMercatoDataSet& dataSet;
	const WMPGMatchDay& day;
	const std::atomic<bool>* cancelRequested = nullptr;
	int draws = 1000;                  // Saisons simulees.
	bool strength = true;              // Points par match contre chacun des autres coachs (plus lent).
	int threads = 0;                   // 0 : nombre de coeurs.
	std::atomic<int>* progress = nullptr;        // Etapes terminees : compos optimisees puis journees simulees (affichage).
	std::atomic<int>* progressTotal = nullptr;   // Nombre total d'etapes.
	};

struct WMPGLeagueAnalysis
	{
	bool valid = false;
	std::vector<std::string> messages;
	int draws = 0;
	int firstSimulatedGameweek = 0;    // Premiere journee MPG simulee.
	int regularGameweeks = 0;
	int totalGameweeks = 0;            // Playoffs compris.
	int playoffRounds = 0;
	double seconds = 0.0;

	struct Team
		{
		std::string id, name;
		// Classement actuel (matchs termines).
		int points = 0, played = 0, wins = 0, draws = 0, losses = 0, goalsFor = 0, goalsAgainst = 0;
		// Force : points par match attendus contre chacun des autres coachs (journees restantes, sans bonus).
		double strengthPoints = 0.0, strengthGoalsFor = 0.0, strengthGoalsAgainst = 0.0;
		// Calendrier restant (bonus compris) : points par match attendus et matchs simules.
		double schedulePoints = 0.0;
		int remainingMatches = 0;
		// Fin de saison reguliere.
		double expectedPoints = 0.0, expectedDifference = 0.0, expectedRank = 0.0;
		std::vector<double> rankShare;     // P(rang = k + 1), egalites departagees au hasard.
		double first = 0.0;                // P(premier de la saison reguliere), egalites partagees.
		double playoffs = 0.0;             // P(qualifie pour les playoffs).
		double champion = 0.0;             // P(vainqueur des playoffs) ; sans playoffs = first.
		};
	std::vector<Team> teams;

	struct Fixture
		{
		int gameweek = 0, realGameweek = 0;
		std::string home, away;
		bool played = false;
		int homeScore = -1, awayScore = -1;              // Score reel si joue.
		double homeWin = 0.0, draw = 0.0, awayWin = 0.0;
		double homeGoals = 0.0, awayGoals = 0.0;
		int likelyHome = 0, likelyAway = 0;
		double likelyShare = 0.0;                         // Frequence du score le plus probable.
		};
	std::vector<Fixture> fixtures;     // Saison reguliere, journees jouees comprises.

	struct Lineup
		{
		int gameweek = 0;
		std::string teamId;
		WMPGLineupIds lineup;
		double expectedRating = 0.0;   // Somme des notes attendues des titulaires (presence comprise).
		bool optimized = false;        // Compo de la preparation de match complete (sinon heuristique : optimisation impossible).
		};
	std::vector<Lineup> lineups;       // Compo estimee de chaque coach pour chaque journee simulee de saison reguliere.

	const Team* FindTeam(const std::string& id) const
		{
		for (const Team& team : teams) if (team.id == id) return &team;
		return nullptr;
		}
	};
