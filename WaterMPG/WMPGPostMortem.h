#pragma once

// Analyse post mortem d'une ligue (ou d'un tournoi) : matchs termines, compo optimale
// de chaque formation, confrontation avec la compo finale de tous les coachs de la
// journee, statistiques par formation. Lecture seule : rien n'est envoye a MPG.
//
// Chargement : /league (code), /division, /team, /division/{id}/game-week/{n}/matches
// (compos finales notees et effectif de chaque equipe), pool du championnat (noms,
// postes) et /championship-player-stats (note des joueurs de l'effectif non alignes).
// Tournoi : /tournament/{id}/round/{r}/my-match puis /tournament-match/{id}.

#include "WMPGLineupOptimizer.h"
#include "WMPGMatchEngine.h"
#include "WMPGMatchParser.h"

#include <atomic>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

class WMPGClient;
class WMPGCache;
class WMPGCorrectionSet;
struct WMPGMercatoDataSet;

struct WMPGPostMortemTeam
	{
	std::string id;
	std::string name;
	std::string abbreviation;
	};

struct WMPGPostMortemGameweek
	{
	int gameweek = 0;           // Journee de la ligue (tour du tournoi).
	int realGameweek = 0;       // Journee du championnat.

	std::vector<WMPGDivisionMatch> matches;                     // Matchs termines (compos finales notees).
	std::map<std::string, std::vector<std::string>> squads;      // Effectif de chaque equipe au moment du match.

	// Prestation reelle des joueurs de l'effectif analyse (note, buts, CSC ; DidNotPlay sans note).
	std::map<std::string, WMPGMatchPlayer> performances;

	const WMPGDivisionMatch* FindMatch(const std::string& teamId) const;
	};

struct WMPGPostMortemData
	{
	bool tournament = false;
	std::string competitionId;      // Ligue ou tournoi.
	std::string divisionId;         // Division (ligue) ; id du tournoi sinon.
	std::string name;

	int championshipId = 0;
	int season = 0;
	WMPGTieBreak tieBreak = WMPGTieBreak::Home;
	bool captainAvailable = true;
	std::map<WMPGBonus,int> initialBonuses;
	int seasonLength = 0;

	std::string myTeamId;           // Equipe de l'utilisateur (vide si inconnue).
	std::string analysedTeamId;     // Equipe dont les compos sont analysees.

	std::map<std::string, WMPGPostMortemTeam> teams;
	std::vector<WMPGPostMortemGameweek> gameweeks;     // Journees terminees, dans l'ordre.

	// Statuts MPG (blessures, suspensions...) publies pour chaque journee reelle : journee -> joueur -> statut.
	std::map<int, std::map<std::string, int>> mpgStatuses;
	std::vector<std::string> warnings;

	std::string TeamName(const std::string& teamId) const;
	std::string TeamShortName(const std::string& teamId) const;
	};

// Ce qu'il faut charger. code : code de ligue (URXNFKHM), id de ligue, de division ou de tournoi.
struct WMPGPostMortemSource
	{
	std::string code;
	std::string myTeamId;           // Equipe de l'utilisateur si connue (dashboard).
	std::string analysedTeamId;     // Vide : celle de l'utilisateur.

	bool operator==(const WMPGPostMortemSource&) const = default;
	};

using WMPGPostMortemProgress = std::function<void(const std::string& step, float progress)>;

// Leve une exception si la competition est introuvable.
WMPGPostMortemData WMPGLoadPostMortem(const WMPGClient& client, const WMPGCache& cache, const WMPGPostMortemSource& source,
	const WMPGPostMortemProgress& progress, const std::atomic<bool>& cancel);

// --- Analyse ---------------------------------------------------------------------------

struct WMPGPostMortemScore
	{
	int goalsFor = 0;
	int goalsAgainst = 0;
	int points = 0;
	double average = 0.0;           // Moyenne d'equipe (notes finales).
	};

struct WMPGPostMortemLineup
	{
	std::string composition;
	bool real = false;              // Compo reellement jouee.
	bool recommended = false;       // Compo que l'optimiseur de compo aurait recommandee avant la journee.
	std::optional<WMPGLineupEvaluation> forecast;     // Recommandee : ce que l'optimiseur en attendait.
	std::vector<std::string> unavailable;             // Recommandee : joueurs de l'effectif tenus pour indisponibles.
	// Esperance avant le match : la compo evaluee par l'optimiseur de compo avec ce qu'il savait la veille, sur les
	// memes scenarios que sa recommandation (compo reelle : compo d'origine, avant remplacements ; compo optimale :
	// banc et remplacements tactiques ajoutes par l'optimiseur). Absente sans calcul de l'optimiseur.
	std::optional<WMPGLineupEvaluation> expected;
	bool complete = true;           // 11 titulaires notes (sinon Rotaldos).

	WMPGMatch match;                // Match rejoue contre l'adversaire reel (compo finale adverse).
	bool home = true;               // Cote de l'equipe analysee dans match.
	WMPGMatchResult result;
	WMPGPostMortemScore score;      // Contre l'adversaire reel.

	// Contre la compo finale de chaque coach de la journee (adversaire reel inclus).
	std::map<std::string, WMPGPostMortemScore> versus;
	};

struct WMPGPostMortemAnalysis
	{
	int gameweek = 0;
	std::string opponentId;
	WMPGPostMortemLineup real;
	std::optional<WMPGPostMortemLineup> recommended;     // Optimiseur de compo (si calcule).
	std::vector<WMPGPostMortemLineup> beforeKickoff;
	std::vector<WMPGPostMortemLineup> optimal;     // Une par formation.
	};

struct WMPGPostMortemOptions
	{
	bool keepBonus = true;          // Les compos optimales gardent le bonus joue (McDo+ re-cible).
	bool compareOptimizer = true;   // Calcule aussi la compo que l'optimiseur de compo aurait recommandee.
	bool useMpgStatuses = true;     // Optimiseur : statuts MPG publies pour la journee (sinon tous disponibles).
	int maxCombinations = 30000;    // Par formation, apres elimination des joueurs domines.

	bool operator==(const WMPGPostMortemOptions&) const = default;
	};

// Compo que l'optimiseur de compo aurait recommandee la veille de la journee.
struct WMPGPostMortemRecommendation
	{
	WMPGLineupIds lineup;
	std::vector<WMPGLineupCompositionOption> byFormation;
	WMPGLineupEvaluation forecast;
	std::vector<std::string> messages;
	std::vector<std::string> unavailable;     // Joueurs de notre effectif tenus pour indisponibles (statut).
	std::vector<WMPGLineupForecast> forecasts;     // Previsions de nos joueurs (diagnostic).
	std::vector<WMPGLineupPlayerImpact> impacts;
	// Esperance avant match des compos de l'analyse a posteriori (parametre hindsight) : compo reelle d'origine,
	// compos optimales par formation.
	std::optional<WMPGLineupEvaluation> realExpected;
	std::map<std::string, WMPGLineupEvaluation> optimalExpected;
	};

// fullData : donnees completes du championnat (detail de chaque joueur), tronquees ici a la veille
// de la journee. Equipe analysee contre son adversaire reel, effectifs de l'epoque, seul bonus
// disponible : celui reellement joue ce jour-la. Statuts : ceux publies par MPG pour la journee
// (useMpgStatuses, sinon tous disponibles), puis les corrections manuelles du championnat.
std::optional<WMPGPostMortemRecommendation> WMPGRecommendPostMortem(const WMPGPostMortemData& data, const WMPGPostMortemGameweek& gameweek,
	const WMPGMercatoDataSet& fullData, const WMPGLineupOptimizer& optimizer, const std::atomic<bool>* cancel = nullptr,
	bool useMpgStatuses = true, const WMPGCorrectionSet* corrections = nullptr, bool presenceOracle = false, bool opponentOracle = false,
	const WMPGPostMortemAnalysis* hindsight = nullptr, int threads = 1);
// hindsight : analyse de la journee (sans recommandation) ; sa compo reelle et ses compos optimales sont evaluees
// avec les memes scenarios que la recommandation (realExpected, optimalExpected).
// presenceOracle (diagnostic) : l'optimiseur sait lesquels de nos joueurs auront une note (probabilite 1 ou 0).
// opponentOracle (diagnostic) : l'optimiseur connait la compo finale de l'adversaire (borne haute : un peu plus que sa compo d'origine).

// Recommandation de chaque journee, plusieurs journees a la fois (tous les coeurs), les plus recentes d'abord.
// hindsights : une analyse par journee (ou vide). done : appele depuis les threads de calcul, dans un ordre
// quelconque, avec l'indice de la journee, sa recommandation et sa duree en secondes.
void WMPGRecommendPostMortems(const WMPGPostMortemData& data, const WMPGMercatoDataSet& fullData, const WMPGLineupOptimizer& optimizer,
	const std::atomic<bool>* cancel, bool useMpgStatuses, const WMPGCorrectionSet* corrections, bool presenceOracle, bool opponentOracle,
	const std::vector<std::optional<WMPGPostMortemAnalysis>>& hindsights,
	const std::function<void(std::size_t, std::optional<WMPGPostMortemRecommendation>, double)>& done);

// Renvoie nullopt si l'equipe n'a pas de match termine cette journee. recommendation : compo de
// l'optimiseur a rejouer avec les notes reelles (banc et remplacements tactiques compris).
std::optional<WMPGPostMortemAnalysis> WMPGAnalysePostMortem(const WMPGPostMortemData& data, const WMPGPostMortemGameweek& gameweek,
	const WMPGMatchEngine& engine, const WMPGPostMortemOptions& options, const std::atomic<bool>* cancel = nullptr,
	const WMPGPostMortemRecommendation* recommendation = nullptr);
