#pragma once

// Interface de l'etape "preparation de match" : a partir de l'effectif, des
// statuts, des affiches de la journee et de l'adversaire, propose une compo
// (formation, titulaires, banc, capitaine, remplacements tactiques) et le bonus
// le plus pertinent.
//
//   jeu de donnees + journee MPG --(WMPGLineupOptimizer)--> WMPGLineupPlan

#include "WMPGMatchDay.h"
#include "WMPGMercatoData.h"
#include "WMPGDistribution.h"
#include "WMPGParameters.h"
#include "WMPGLeagueAnalysis.h"

#include <atomic>
#include <optional>
#include <string>
#include <vector>

// Prevision d'un joueur pour la journee.
struct WMPGLineupForecast
	{
	std::string id;
	std::string name;
	std::string clubId;
	WMPGPlayerPosition position = WMPGPlayerPosition::Goalkeeper;
	WMPGPlayerAvailability availability = WMPGPlayerAvailability::Available;

	std::string opponentClubId;     // Vide si le club ne joue pas.
	bool home = false;

	double playProbability = 0.0;   // Probabilite d'avoir une note.
	double meanRating = 0.0;        // Note moyenne attendue s'il joue (buts compris).
	double ratingDeviation = 1.0;
	double goalRate = 0.0;          // Buts attendus s'il joue.

	// Contexte du match reel : la note depend des buts encaisses et marques par le club.
	int fixture = -1;                   // Index du match reel dans la simulation (-1 : ne joue pas).
	double expectedGoalsFor = 0.0;      // Buts attendus du club dans ce match.
	double expectedGoalsAgainst = 0.0;  // Buts attendus encaisses par le club dans ce match.
	double clubGoalsFor = 0.0;          // Moyennes habituelles du club (deja contenues dans la note moyenne du joueur).
	double clubGoalsAgainst = 0.0;
	double baseRating = 0.0;            // Note moyenne hors contexte du match.
	double concededSensitivity = 0.0;   // Note perdue par but encaisse par le club.
	double scoredSensitivity = 0.0;     // Note gagnee par but marque par le club (hors buts du joueur).
	double residualDeviation = 1.0;     // Ecart-type individuel (hors effet du score).

	// Detail du calcul (explications dans l'UI). -1 : donnee absente.
	struct Breakdown
		{
		int seasonPlayed = 0;           // Saison en cours : matchs joues / matchs du club.
		int seasonClubMatches = 0;
		int previousPlayed = 0;         // Saison precedente.
		int previousClubMatches = 0;
		double seasonPlayRate = -1.0;   // Taux de la saison, saison precedente incluse (lissage).
		int injuredMatches = 0;         // Matchs manques sur blessure (exclus du calcul).
		int suspendedMatches = 0;       // Matchs manques sur suspension (exclus du calcul).
		bool detailed = false;          // Detail match par match disponible (sinon : totaux de la saison).
		int trailingAbsences = 0;       // Derniers matchs du club manques d'affilee (blessure ou suspension).
		int trailingAbsenceStatus = 0;  // 4 blessure, 5 suspension.
		double ratingSample = 0.0;      // Matchs (ponderes) a l'origine de la note moyenne.
		double goalsObserved = 0.0;     // Buts (ponderes) et matchs correspondants.
		double goalSample = 0.0;
		int recentPlayed = 0;           // Derniers matchs termines.
		int recentCount = 0;
		double statusFactor = 1.0;      // Statut MPG (0 blesse / suspendu / absent).
		bool clubPlays = true;

		double seasonRating = 0.0;      // Moyenne saison (lissee avec la saison precedente).
		double recentRating = -1.0;     // Moyenne des derniers matchs.
		double opponentAdjustment = 0.0;
		double homeAdjustment = 0.0;
		} breakdown;

	// Valeur pour le choix des titulaires : s'il ne joue pas, il est remplace par le banc (note replacementRating).
	double replacementRating = 0.0;
	WMPGDistribution ratingDistribution;   // Note simulee (tirages ou il joue ; missing = sans note).

	double Score() const { return playProbability * meanRating + (1.0 - playProbability) * replacementRating; }
	};

// Impact d'un joueur mesure par simulation, a partir de la compo recommandee (sans bonus) :
// titulaire -> points perdus en le remplacant par la meilleure alternative de sa ligne ;
// non titulaire -> points gagnes (ou perdus) en l'alignant a la place du titulaire le plus favorable.
struct WMPGLineupPlayerImpact
	{
	std::string id;
	bool starter = false;
	bool bench = false;
	double deltaPoints = 0.0;       // Titulaire : points apportes (compo - variante). Non titulaire : variante - compo (< 0 : moins bien).
	std::string comparedWith;       // Joueur echange dans la variante.
	};

// Resultat simule d'une compo.
struct WMPGLineupEvaluation
	{
	double expectedPoints = 0.0;    // 3 victoire, 1 nul.
	double win = 0.0;
	double draw = 0.0;
	double loss = 0.0;
	double goalsFor = 0.0;
	double goalsAgainst = 0.0;
	double realGoalsFor = 0.0;      // Detail des buts (explication des formations).
	double mpgGoalsFor = 0.0;
	double realGoalsAgainst = 0.0;
	double mpgGoalsAgainst = 0.0;
	WMPGDistribution distribution;  // Note de chaque match simule (WMPGMatchNote).
	};

struct WMPGLineupCompositionOption
	{
	std::string composition;
	WMPGLineupEvaluation evaluation;
	std::optional<WMPGLineupIds> lineup;   // Compo affinee (echanges, remplacements tactiques) : meilleures formations seulement.
	};

struct WMPGLineupBonusOption
	{
	WMPGBonus bonus = WMPGBonus::None;
	std::string target;             // McDo+ : notre joueur. Valise : joueur adverse.
	int stock = 0;
	WMPGLineupEvaluation evaluation;
	double gain = 0.0;              // Points attendus en plus par rapport a "sans bonus".
	double requiredGain = 0.0;      // Gain minimum pour justifier son utilisation maintenant.
	std::string futureText;         // Gain du meme bonus aux matchs suivants.
	bool recommended = false;
	std::string comment;
	};

struct WMPGLineupPlan
	{
	bool valid = false;

	WMPGLineupIds lineup;                       // Compo recommandee (bonus compris).
	WMPGLineupEvaluation evaluation;            // Avec le bonus recommande.
	WMPGLineupEvaluation evaluationWithoutBonus; // Audit : meme feuille sans bonus, ou meilleure standard de la recherche pour le 424.

	std::vector<WMPGLineupCompositionOption> compositions;
	std::vector<WMPGLineupBonusOption> bonuses;

	std::optional<WMPGLineupEvaluation> savedEvaluation;   // Compo actuellement enregistree sur MPG (avec son bonus).
	std::optional<WMPGLineupEvaluation> savedEvaluationWithoutBonus;   // La meme sans son bonus, si elle en a un.

	WMPGLineupIds opponentLineup;               // Compo prevue de l'adversaire.
	std::vector<WMPGLineupForecast> forecasts;  // Nos joueurs puis ceux de l'adversaire.
	int myForecastCount = 0;

	std::vector<WMPGLineupPlayerImpact> impacts;    // Nos joueurs.
	const WMPGLineupPlayerImpact* FindImpact(const std::string& id) const;

	int simulations = 0;
	double milliseconds = 0.0;
	std::vector<std::string> messages;
	std::vector<std::string> diagnostics;

	const WMPGLineupForecast* FindForecast(const std::string& id) const;
	};

struct WMPGLineupInput
	{
	const WMPGMercatoDataSet& dataSet;
	const WMPGMatchDay& day;
	const std::atomic<bool>* cancelRequested = nullptr;
	bool bonusGainsOnly = false;      // Evaluation rapide : meilleure formation et gain de chaque bonus seulement.
	int simulations = 0;              // 0 : reglage de l'optimiseur.
	bool explainFormations = false;   // Diagnostic : decomposition des meilleures formations (plan.messages).
	bool quick = false;               // Evaluation d'un effectif (mercato) : une formation affinee, sans detail par joueur.
	bool validationLot = false;       // Marches reconstruits, independants du lot des effectifs ideaux.
	// Threads pour evaluer les scenarios de chaque compo (0 : nombre de coeurs). 1 (sequentiel) quand l'appelant
	// lance deja plusieurs optimisations en parallele (mercato, post mortem) : evite d'empiler les threads.
	int threads = 1;
	};

class WMPGLineupOptimizer
	{
	public:
		virtual ~WMPGLineupOptimizer() = default;

		virtual std::string GetId() const = 0;
		virtual std::string GetName() const = 0;
		virtual std::string GetDescription() const { return {}; }

		virtual WMPGParameterSet& GetParameters() = 0;

		// Appele depuis un thread de calcul : ne doit pas modifier les parametres.
		virtual WMPGLineupPlan Optimize(const WMPGLineupInput& input) const = 0;

		// Analyse de ligue (projection du reste de la saison pour tous les coachs), commune a tous les optimiseurs.
		// Chaque compo de chaque coach a chaque journee de saison reguliere est celle de Optimize (preparation de
		// match complete) ; les journees s'enchainent (stock de bonus, compo precedente de l'adversaire). Les
		// saisons sont ensuite simulees par SimulateLeague. Appele depuis un thread de calcul.
		WMPGLeagueAnalysis AnalyzeLeague(const WMPGLeagueAnalysisInput& input) const;

		// Simulation des saisons avec les compos calculees (propre au modele de match de l'optimiseur).
		virtual bool SimulatesLeague() const { return false; }
		virtual WMPGLeagueAnalysis SimulateLeague(const WMPGLeagueAnalysisInput&, const WMPGLeagueLineups&) const { return {}; }
	};
