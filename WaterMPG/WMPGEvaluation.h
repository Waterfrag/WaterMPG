#pragma once

// Interfaces de l'etape d'evaluation.
//
//   WMPGMercatoDataSet --(WMPGPlayerEvaluator)--> WMPGPlayerEvaluation (une par joueur)
//
// Le reste du pipeline (cotation, optimisation, UI) ne depend que de
// WMPGPlayerEvaluation : on peut remplacer completement l'evaluateur sans
// toucher au reste.

#include "WMPGMercatoData.h"
#include "WMPGParameters.h"

#include <string>
#include <vector>

// Contribution d'un critere a la note d'un joueur (pour l'affichage).
struct WMPGCriterionScore
	{
	std::string criterionId;
	std::string label;

	bool hasValue = false;
	double rawValue = 0.0;      // Valeur brute (unite propre au critere).
	double normalized = 0.0;    // Valeur ramenee entre 0 et 1, relativement aux joueurs du meme poste.
	double weight = 0.0;        // Poids applique pour ce poste.
	};

struct WMPGPlayerEvaluation
	{
	std::string playerId;

	double score = 0.0;             // Note d'evaluation, 0..100.
	bool positionNeutral = false;   // Note dans la meme unite pour tous les postes (pas de poids de poste a appliquer).
	double scorePerPoint = 0.0;     // Note correspondant a un point de match par journee (0 : note sans unite).

	// Grandeurs interpretables, utilisables par la cotation et l'optimisation.
	double startProbability = 0.0;  // Probabilite d'etre titulaire.
	int injuredMatches = 0;         // Matchs manques sur blessure, exclus du taux de titularisation.
	int suspendedMatches = 0;       // Matchs manques sur suspension, exclus du taux de titularisation.
	int previousUnavailableMatches = 0; // Saison N-1 : matchs manques sur blessure ou suspension, exclus du taux.
	double expectedGoals = 0.0;     // Buts reels attendus sur la duree de la competition MPG.
	double expectedRating = 0.0;    // Note MPG moyenne attendue (0 si inconnue).
	double calendarFactor = 1.0;    // >1 : calendrier favorable sur la periode.
	double reliability = 0.0;       // 0..1 : confiance dans les donnees.

	// Score s'il joue, journee par journee (premiere journee de la periode d'abord) : affiches de chaque match.
	std::vector<double> gameweekScores;
	int firstGameweek = 0;

	std::vector<WMPGCriterionScore> breakdown;
	std::vector<std::string> notes; // Remarques textuelles (blessure, donnees manquantes...).
	};

class WMPGPlayerEvaluator
	{
	public:
		virtual ~WMPGPlayerEvaluator() = default;

		virtual std::string GetId() const = 0;
		virtual std::string GetName() const = 0;
		virtual std::string GetDescription() const { return {}; }

		virtual WMPGParameterSet& GetParameters() = 0;

		// Evalue tous les joueurs du jeu de donnees (l'evaluation peut etre relative
		// a la population). Le resultat est aligne sur dataSet.players.
		virtual std::vector<WMPGPlayerEvaluation> Evaluate(const WMPGMercatoDataSet& dataSet) = 0;
	};
