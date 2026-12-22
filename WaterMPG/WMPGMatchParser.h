#pragma once

// Lecture des reponses de l'API MPG pour les matchs entre coachs :
//   /division/{id}/game-week/{n}/matches        (liste des matchs d'une journee)
//   /division-match/{id}                        (detail d'un match, notes en direct)
//   /division/{id}/match/{m}/team/{t}/match-team-formation           (compo en preparation)
//   /match-team-formations/division-match/{id}/previous-formations-by-teams
//
// Formats observes en decembre 2026 (voir mpg-api-reference).
//
// Utilise par WMPGApiDataProvider (journee en cours), le panneau Live (rafraichissement du
// direct) et le post mortem (matchs termines). Aucune requete ici : lecture de JSON deja telecharges.

#include "WMPGMatchModel.h"

#include <array>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace Water { class WUJson; }

enum class WMPGDivisionMatchStatus
	{
	ToCome = 0,
	Live = 1,       // Journee en cours (ou terminee mais pas encore validee par MPG).
	Finished = 2    // Valide : compo finale (remplacements appliques), buts MPG calcules.
	};

// Resultat officiel d'un joueur dans un match termine (sert a la validation du moteur).
struct WMPGServerPlayerResult
	{
	double bonusRating = 0.0;
	int mpgGoals = 0;
	int canceledGoals = 0;
	};

struct WMPGDivisionMatch
	{
	std::string id;
	std::string divisionId;
	WMPGDivisionMatchStatus status = WMPGDivisionMatchStatus::ToCome;
	int divisionGameweek = 0;
	int realGameweek = 0;

	WMPGMatch match;
	// Titulaires d'origine de chaque equipe (0 domicile, 1 exterieur ; indices de match.players, -1 case vide) :
	// avant remplacements. match garde la compo renvoyee par l'API (finale une fois le match joue).
	std::array<std::vector<int>, 2> originalStarters;

	std::optional<int> serverHomeScore;
	std::optional<int> serverAwayScore;
	std::map<std::string, WMPGServerPlayerResult> serverResults;   // Par identifiant de joueur.

	// Matchs reels de la journee : identifiant -> periode ("fullTime"...) et minute.
	std::map<std::string, std::string> realMatchPeriods;
	std::map<std::string, std::string> realMatchTimes;
	};

// Lit un match de division (liste ou detail).
WMPGDivisionMatch WMPGParseDivisionMatch(const Water::WUJson& json);

// Tous les matchs d'une journee (/division/{id}/game-week/{n}/matches).
std::vector<WMPGDivisionMatch> WMPGParseDivisionMatches(const Water::WUJson& json);

// Compo d'une equipe au format "match-team-formation" (playersOnPitch : identifiants).
// Les joueurs inconnus de match.players sont ajoutes avec un poste inconnu (gardien) :
// fournir lookup pour les completer.
struct WMPGFormationInfo
	{
	WMPGTeamSheet sheet;
	std::map<WMPGBonus, int> availableBonuses;   // Stock restant (compo en preparation).
	bool hasSelectedBonus = false;
	};

using WMPGPlayerLookup = std::function<std::optional<WMPGMatchPlayer>(const std::string& playerId)>;

WMPGFormationInfo WMPGParseFormation(const Water::WUJson& json, WMPGMatch& match, const WMPGPlayerLookup& lookup);

// Match termine : la compo renvoyee par l'API est la compo finale (remplacements
// appliques, entrants presents aussi sur le banc). Renvoie une feuille equivalente
// pour le moteur : chaque entrant remplace un titulaire fictif absent.
WMPGMatch WMPGFinalLineupMatch(const WMPGDivisionMatch& source);
