#pragma once

// Journee MPG en cours pour notre equipe : etape de la ligue (mercato,
// preparation, match en cours, saison terminee), adversaire, effectifs,
// compo enregistree sur MPG, bonus restants et match en direct.
//
// Rempli par le fournisseur de donnees (WMPGApiDataProvider) quand une ligue
// est selectionnee avec un token ; absent en simulation.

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

WMPGLineupIds WMPGToLineupIds(const WMPGMatch& match, const WMPGTeamSheet& sheet);

// Feuille de match a partir d'identifiants (les joueurs doivent etre dans match.players).
WMPGTeamSheet WMPGToTeamSheet(const WMPGLineupIds& lineup, const WMPGMatch& match);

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

	WMPGTieBreak tieBreak = WMPGTieBreak::Home;
	bool captainAvailable = true;
	bool liveSubstitutesAvailable = false;
	std::map<WMPGBonus, int> bonusesRules;  // Stock initial de la ligue.

	std::map<std::string, WMPGCoachTeam> teams;

	// Preparation.
	std::optional<WMPGLineupIds> savedLineup;           // Compo enregistree sur MPG pour cette journee.
	std::map<WMPGBonus, int> availableBonuses;          // Stock restant (compo ou equipe).
	std::optional<WMPGLineupIds> opponentPreviousLineup; // Compo de l'adversaire a la journee precedente.
	std::optional<WMPGLineupIds> opponentKnownLineup;    // Diagnostic (post mortem "oracle adverse") : vraie compo d'origine de l'adversaire.

	// Matchs suivants de la ligue (valeur des bonus gardes pour plus tard).
	struct FutureMatch { int divisionGameweek = 0; int realGameweek = 0; std::string opponentTeamId; bool home = true; };
	std::vector<FutureMatch> futureMatches;

	// Journee en cours ou terminee.
	std::optional<WMPGDivisionMatch> liveMatch;
	std::string liveUpdatedAt;

	int RemainingGameweeks() const { return totalGameweeks > 0 ? (std::max)(1, totalGameweeks - divisionGameweek + 1) : 1; }
	const WMPGCoachTeam* FindTeam(const std::string& id) const;
	std::string TeamName(const std::string& id) const;
	};
