#pragma once

// Journee MPG en cours pour notre equipe : etape de la ligue (mercato,
// preparation, match en cours, saison terminee), adversaire, effectifs,
// compo enregistree sur MPG, bonus restants et match en direct.
//
// Rempli par le fournisseur de donnees (WMPGApiDataProvider) quand une ligue
// est selectionnee avec un token ; absent en simulation.
//
// Les compos y sont gardees par identifiants de joueurs (WMPGLineupIds) : elles survivent a la
// reconstruction des WMPGMatch (qui designent les joueurs par indice) et se comparent simplement.

#include "WMPGMatchModel.h"
#include "WMPGMatchParser.h"

#include <algorithm>
#include <map>
#include <optional>
#include <string>
#include <vector>

enum class WMPGLeaguePhase
	{
	Unknown,
	Mercato,        // Mercato en cours (ou ligue en creation).
	Preparation,    // Saison en cours : composition a preparer pour la prochaine journee.
	Live,           // Journee en cours.
	Finished        // Saison terminee.
	};

const char* WMPGLeaguePhaseName(WMPGLeaguePhase phase);

// Compo par identifiants de joueurs (independante d'un WMPGMatch).
struct WMPGLineupIds
	{
	struct Sub
		{
		std::string starter;
		std::string sub;
		double threshold = 5.0;
		};

	std::string composition = "343";
	std::vector<std::string> starters;      // 11 cases ("" : vide), ordre MPG.
	std::vector<std::string> bench;
	std::string captain;
	std::vector<Sub> tacticalSubs;
	WMPGBonus bonus = WMPGBonus::None;
	std::string bonusTarget;

	bool IsComplete() const;                // 11 titulaires renseignes.
	};

// Indices de joueurs invalides -> "" (case vide).
WMPGLineupIds WMPGToLineupIds(const WMPGMatch& match, const WMPGTeamSheet& sheet);

// Feuille de match a partir d'identifiants (les joueurs doivent etre dans match.players) ; un joueur
// introuvable laisse sa case vide (-1), un remplacement dont un joueur manque est abandonne.
WMPGTeamSheet WMPGToTeamSheet(const WMPGLineupIds& lineup, const WMPGMatch& match);

// Equipe d'un coach de la ligue (/team/{id}) ou d'un match de tournoi.
struct WMPGCoachTeam
	{
	std::string id;
	std::string name;
	std::string abbreviation;
	std::vector<std::string> squad;         // Identifiants des joueurs.
	std::map<WMPGBonus, int> bonuses;       // Stock restant.
	};

struct WMPGMatchDay
	{
	struct LeagueGame
		{
		std::string home, away;
		int realWeek = 0, homeScore = -1, awayScore = -1;
		};
	int bonusHorizon = 0; // Estimation du stock adverse en post mortem.
	std::map<int, std::vector<LeagueGame>> schedule;
	std::map<std::string, std::vector<WMPGLineupIds>> history; // Journees terminees uniquement.
	WMPGLeaguePhase phase = WMPGLeaguePhase::Unknown;

	std::string divisionId;
	std::string myTeamId;
	std::string opponentTeamId;
	std::string divisionMatchId;
	bool home = true;
	bool tournament = false;                // Elimination directe : un nul vaut une chance sur deux de se qualifier.

	int divisionGameweek = 0;               // Journee MPG.
	int totalGameweeks = 0;                 // Playoffs compris.
	int realGameweek = 0;                   // Journee du championnat reel.

	// Note egale a la moyenne de la ligne adverse (but MPG) : Home (ligue aller-retour, l'equipe a
	// domicile l'emporte toujours) ou Attacker (aller simple et tournoi : l'attaquant l'emporte des deux cotes).
	WMPGTieBreak tieBreak = WMPGTieBreak::Home;
	bool captainAvailable = true;           // gameSettings.captainAvailable.
	bool liveSubstitutesAvailable = false;  // gameSettings.liveSubstitutesAvailable : chaque coach choisit a chaque match entre tactique et live.
	bool liveSubstitutesEnabled = false;    // Mode live choisi sur la compo enregistree (isLiveSubstitutesEnabled).
	std::map<WMPGBonus, int> bonusesRules;  // Stock initial de la ligue (lu, pas encore exploite).

	std::map<std::string, WMPGCoachTeam> teams;

	// Preparation.
	std::optional<WMPGLineupIds> savedLineup;           // Compo enregistree sur MPG pour cette journee.
	std::map<WMPGBonus, int> availableBonuses;          // Stock restant (compo ou equipe).
	// Bonus a garder pour les playoffs (WMPGLineupOptimizer::PlanPlayoffBonuses), compris dans availableBonuses :
	// jamais recommandes en saison reguliere. Absent : pas de plan, les playoffs comptent comme des journees ordinaires.
	std::optional<std::map<WMPGBonus, int>> playoffReserve;
	std::optional<WMPGLineupIds> opponentPreviousLineup; // Compo de l'adversaire a la journee precedente.
	std::optional<WMPGLineupIds> opponentKnownLineup;    // Diagnostic (post mortem "oracle adverse") : vraie compo d'origine de l'adversaire.

	// Matchs suivants de la ligue (valeur des bonus gardes pour plus tard).
	struct FutureMatch { int divisionGameweek = 0; int realGameweek = 0; std::string opponentTeamId; bool home = true; };
	std::vector<FutureMatch> futureMatches;

	// Journee en cours ou terminee.
	std::optional<WMPGDivisionMatch> liveMatch;

	// Journees restantes, celle a preparer comprise (au moins 1) : sert a la valeur des bonus gardes.
	int RemainingGameweeks() const { return totalGameweeks > 0 ? (std::max)(1, totalGameweeks - divisionGameweek + 1) : 1; }
	const WMPGCoachTeam* FindTeam(const std::string& id) const;
	std::string TeamName(const std::string& id) const;
	};
