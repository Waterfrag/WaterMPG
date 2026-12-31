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

#include <array>
#include <atomic>
#include <map>
#include <memory>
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
	std::string kickoff;            // Coup d'envoi de son match (ISO 8601, UTC ; vide : inconnu).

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
		// Matchs joues / matchs ou il etait disponible, dans la fenetre glissante (sans ponderation).
		int seasonPlayed = 0;           // Saison en cours.
		int seasonClubMatches = 0;
		int previousPlayed = 0;         // Saison precedente.
		int previousClubMatches = 0;
		double seasonPlayRate = -1.0;   // Taux de jeu pondere sur la fenetre (les deux saisons).
		double playSample = 0.0;        // Matchs (ponderes) a l'origine de ce taux.
		int injuredMatches = 0;         // Matchs manques sur blessure (exclus du calcul).
		int suspendedMatches = 0;       // Matchs manques sur suspension (exclus du calcul).
		int previousUnavailable = 0;    // Saison precedente : matchs manques sur blessure ou suspension (retires des matchs du club).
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

		double seasonRating = 0.0;      // Moyenne ponderee de la fenetre, lissee.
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

// Consigne de remplacement live : a appliquer juste avant le coup d'envoi du match du remplacant.
struct WMPGLiveSubRule
	{
	std::string starter;
	std::string sub;
	std::string kickoff;            // Coup d'envoi du remplacant : heure limite (ISO 8601, UTC).
	double threshold = 0.0;         // Entre si la note du titulaire est strictement inferieure et qu'il n'a pas marque (0 : seulement s'il est absent).
	bool fallback = false;          // Second choix, si le premier remplacant n'est pas entre.
	double share = 0.0;             // Part des simulations ou le remplacement est fait.
	};

// Remplacements live d'une compo (memes titulaires, capitaine et bonus que la version tactique).
struct WMPGLiveSubPlan
	{
	std::vector<WMPGLiveSubRule> rules;     // Par coup d'envoi du remplacant.
	std::vector<std::string> uncovered;     // Titulaires de champ incertains qu'aucun remplacant ne peut couvrir (Rotaldo s'ils sont absents).
	WMPGLineupEvaluation evaluation;        // En mode live.
	WMPGLineupEvaluation tactical;          // Meme compo en mode tactique, memes scenarios.
	};

// Meilleure compo d'une formation en jouant en mode live (titulaires choisis pour ce mode), comparee a la compo
// recommandee en mode tactique sur des scenarios qui n'ont servi a choisir ni l'une ni l'autre. Meme bonus.
struct WMPGLiveLineup
	{
	WMPGLineupIds lineup;                   // Sans remplacements tactiques.
	WMPGLiveSubPlan live;
	WMPGLineupEvaluation recommended;       // Compo recommandee en mode tactique, memes scenarios que live.evaluation.
	double gain = 0.0;                      // Points attendus : live.evaluation - recommended.
	double margin = 0.0;                    // Marge d'erreur de gain (95 %).
	};

// Date ISO 8601 UTC -> minutes depuis 1970 (absent si illisible ou sans heure) ; texte en heure locale ("sam. 23/01 17h00").
std::optional<long long> WMPGKickoffMinutes(const std::string& date);
std::string WMPGKickoffText(const std::string& date);

struct WMPGLineupCompositionOption
	{
	std::string composition;
	WMPGLineupEvaluation evaluation;
	std::optional<WMPGLineupIds> lineup;   // Compo affinee (echanges, remplacements tactiques) : meilleures formations seulement.
	std::optional<WMPGLiveSubPlan> live;   // Remplacements live de cette compo (ligues qui les autorisent).
	};

struct WMPGLineupBonusOption
	{
	WMPGBonus bonus = WMPGBonus::None;
	std::string target;             // McDo+ : notre joueur. Valise : joueur adverse.
	int stock = 0;
	WMPGLineupEvaluation evaluation;
	double gain = 0.0;              // Points attendus en plus par rapport a "sans bonus".
	int reserved = 0;               // Exemplaires gardes pour les playoffs (WMPGMatchDay::playoffReserve).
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
	std::optional<WMPGLiveSubPlan> live;        // Remplacements live de la compo recommandee (ligues qui les autorisent).
	std::vector<WMPGLiveLineup> liveLineups;    // Compos pour le mode live (memes ligues), une par formation, la meilleure d'abord.
	WMPGLineupEvaluation evaluationWithoutBonus; // Audit : meme feuille sans bonus, ou meilleure standard de la recherche pour le 424.

	std::vector<WMPGLineupCompositionOption> compositions;
	std::vector<WMPGLineupBonusOption> bonuses;

	std::optional<WMPGLineupEvaluation> savedEvaluation;   // Compo actuellement enregistree sur MPG (avec son bonus).
	std::optional<WMPGLineupEvaluation> savedEvaluationWithoutBonus;   // La meme sans son bonus, si elle en a un.
	std::vector<WMPGLineupEvaluation> lineupEvaluations;   // WMPGLineupInput::evaluateLineups, dans le meme ordre.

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
	int firstScenario = 0;            // Evaluation rapide : premier scenario du lot (marches du mercato : des scenarios differents chacun).
	int checkScenarios = 0;           // Evaluation rapide : la compo choisie est notee sur autant de scenarios suivants, pas sur ceux du choix (0 : memes scenarios).
	bool suspensionsServed = false;   // Journee simulee apres la prochaine : les suspendus d'aujourd'hui sont de retour.
	bool lineupOnly = false;          // Meme compo, sans les mesures d'affichage : audit, robustesse, impacts, distributions (analyse de ligue).
	bool validationLot = false;       // Marches reconstruits, independants du lot des effectifs ideaux.
	// Threads pour evaluer les scenarios de chaque compo (0 : nombre de coeurs). 1 (sequentiel) quand l'appelant
	// lance deja plusieurs optimisations en parallele (mercato, post mortem) : evite d'empiler les threads.
	int threads = 1;
	// Compos supplementaires a evaluer avec les memes scenarios que la recommandation (post mortem : compo reelle,
	// compos optimales a posteriori) -> plan.lineupEvaluations, dans le meme ordre. Une compo sans banc recoit le banc
	// et les remplacements tactiques que l'optimiseur lui aurait donnes (titulaires, capitaine et bonus gardes).
	const std::vector<WMPGLineupIds>* evaluateLineups = nullptr;
	};

// Prediction du score d'un match MPG en cours (panneau Live). Les prestations connues remplacent
// la prevision : note et buts d'un match reel termine tels quels ; match reel en cours : note
// provisoire et buts deja marques, plus des buts supplementaires tires selon les buts attendus du
// joueur sur le temps restant ; match a venir : note et buts attendus.
//
// En deux temps : PrepareLive calcule une fois les previsions des joueurs du match et tire les
// scenarios (notes et buts attendus) ; PredictLive, appele a chaque mise a jour du match, ne fait que
// remplacer dans ces memes scenarios ce qui est connu. Les previsions ne bougent donc pas pendant le direct.
struct WMPGLivePredictionInput
	{
	const WMPGMercatoDataSet& dataSet;
	const WMPGMatchDay& day;
	const WMPGMatch& match;             // Joueurs du match (detail division-match).
	int realGameweek = 0;               // Journee reelle du match (0 : celle de day).
	const std::atomic<bool>* cancelRequested = nullptr;
	};

// Previsions figees d'un match (resultat de PrepareLive).
struct WMPGLiveForecast
	{
	std::map<std::string, int> index;           // Identifiant de joueur -> indice dans forecasts.
	std::vector<WMPGLineupForecast> forecasts;
	std::vector<std::vector<float>> ratings;    // [scenario][joueur], < 0 : ne joue pas.
	std::vector<std::vector<int>> goals;        // [scenario][joueur].
	double ratingPerGoal = 1.25;                // Note par but supplementaire.
	unsigned seed = 1;                          // Tirages des buts supplementaires (resultats stables).
	std::string message;
	};

struct WMPGLivePrediction
	{
	bool valid = false;
	int simulations = 0;

	double homeWin = 0.0, draw = 0.0, awayWin = 0.0;
	double homeGoals = 0.0, awayGoals = 0.0;            // Score attendu.
	double homeMpgGoals = 0.0, awayMpgGoals = 0.0;      // Dont buts MPG.

	struct Score { int home = 0, away = 0; double probability = 0.0; };
	std::vector<Score> scores;                          // Scores les plus probables, decroissants.

	double homeRealGoals = 0.0, awayRealGoals = 0.0;    // Dont buts reels comptes.

	// Par joueur (indice de WMPGMatch::players), independamment des compos : prestation reelle simulee.
	std::vector<double> playProbability;                // A une note.
	std::vector<double> realRating;                     // Note reelle moyenne quand il a une note (-1 : jamais).

	// Par equipe (0 domicile, 1 exterieur : en tournoi un joueur peut etre dans les deux) et par joueur
	// (indice de WMPGMatch::players). Probabilites : toutes simulations confondues (absence comprise).
	struct PlayerEstimate
		{
		double onPitch = 0.0;           // Dans la compo finale.
		double mpgGoal = 0.0;           // But MPG (non annule).
		double goal = 0.0;              // Au moins un but reel compte.
		double realGoals = 0.0;         // Buts reels attendus (connus + a venir).
		double rating = -1.0;           // Sachant qu'il est dans la compo finale (-1 s'il n'y est jamais) :
		double finalRating = -1.0;      // note (malus de poste compris) et note finale.
		double tacticalOut = 0.0;       // Sorti par un remplacement tactique.
		};
	std::array<std::vector<PlayerEstimate>, 2> players;

	// Issues de chaque poste (case 0..10 de la compo, dans l'ordre de WMPGTeamResult::lineup) : occupant de la
	// compo finale (indice de WMPGMatch::players, -1 : Rotaldo) et part des simulations, decroissante.
	struct SlotOutcome { int player = -1; double probability = 0.0; };
	std::array<std::vector<std::vector<SlotOutcome>>, 2> slots;
	const PlayerEstimate* Find(bool home, int player) const
		{
		const auto& side = players[home ? 0 : 1];
		return player >= 0 && player < static_cast<int>(side.size()) ? &side[player] : nullptr;
		}

	std::string message;
	};

// Match en cours, "notes reelles + estimees" : les joueurs notes gardent leur note, les joueurs en attente
// prennent leur note reelle estimee (realRating) s'ils jouent dans au moins 50 % des simulations, sinon
// sont absents (sauf buteur deja connu). Le moteur MPG joue ensuite ce match (remplacements, bonus...).
// Renvoie source inchange si prediction ne correspond pas (tailles differentes).
WMPGMatch WMPGEstimatedLiveMatch(const WMPGMatch& source, const WMPGLivePrediction& prediction);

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
		// Notre equipe garde pour les playoffs les bonus de PlanPlayoffBonuses.
		WMPGLeagueAnalysis AnalyzeLeague(const WMPGLeagueAnalysisInput& input) const;

		// Bonus de notre equipe a garder pour les playoffs (chances de titre). Invalide sans playoffs, une fois la
		// saison reguliere finie, sans bonus, si l'option est desactivee ou si la ligue n'est pas simulable.
		bool NeedsPlayoffBonusPlan(const WMPGMercatoDataSet& dataSet, const WMPGMatchDay& day) const;
		WMPGPlayoffBonusPlan PlanPlayoffBonuses(const WMPGLeagueAnalysisInput& input) const;
		struct PlayoffBonusSettings { bool enabled = false; double minGain = 0.01; int draws = 5000; };
		virtual PlayoffBonusSettings GetPlayoffBonusSettings() const { return {}; }

		// Simulation des saisons avec les compos calculees (propre au modele de match de l'optimiseur).
		virtual bool SimulatesLeague() const { return false; }
		virtual WMPGLeagueAnalysis SimulateLeague(const WMPGLeagueAnalysisInput&, const WMPGLeagueLineups&) const { return {}; }

		// Prediction du score d'un match en cours (propre au modele de prevision de l'optimiseur).
		// Appele depuis un thread de calcul.
		virtual bool PredictsLive() const { return false; }
		virtual std::shared_ptr<const WMPGLiveForecast> PrepareLive(const WMPGLivePredictionInput&) const { return nullptr; }
		// Commun a tous les optimiseurs : n'utilise que les previsions figees et le moteur de match.
		static WMPGLivePrediction PredictLive(const WMPGLiveForecast& forecast, const WMPGMatch& match, const std::atomic<bool>* cancelRequested = nullptr);

	private:
		// Compos (Optimize) de tous les coachs pour les journees regulieres restantes. rivals : compos deja connues,
		// seule notre equipe est recalculee. gains : gain moyen de chaque bonus, toutes preparations confondues.
		WMPGLeagueLineups PrepareLineups(const WMPGLeagueAnalysisInput& input, const WMPGLeagueLineups* rivals = nullptr,
			std::map<WMPGBonus, double>* gains = nullptr) const;
		WMPGPlayoffBonusPlan ChoosePlayoffBonuses(const WMPGLeagueAnalysisInput& input, const WMPGLeagueLineups& lineups) const;
	};
