#pragma once

// Interfaces de l'etape d'optimisation de l'effectif.
//
//   joueurs + evaluations + fourchettes de mise --(WMPGSquadOptimizer)--> WMPGSquadPlan

#include "WMPGDistribution.h"
#include "WMPGEvaluation.h"
#include "WMPGMercatoData.h"
#include "WMPGParameters.h"
#include "WMPGPricing.h"

#include <array>
#include <atomic>
#include <string>
#include <vector>

struct WMPGSquadPick
	{
	std::size_t playerIndex = 0;    // Index dans dataSet.players.
	int price = 0;                  // Mise prevue (ou prix paye si deja possede).
	bool owned = false;             // Deja dans l'effectif.
	bool starter = false;           // Titulaire dans la formation cible.
	double value = 0.0;             // Contribution a l'objectif.

	// Shortlist (optimiseur simule) : prix de marche, perte si le joueur nous echappe, mise maximale.
	int market = 0;
	int maximum = 0;                // 0 : non calcule.
	double lossCredits = 0.0;
	std::size_t fallback = static_cast<std::size_t>(-1);  // Joueur de repli (index dans dataSet.players).
	double winProbability = 1.0;    // Chance de remporter l'enchere avec cette mise (1 : deja possede ou non estimee).
	std::vector<double> winCurve;   // Meme chance pour chaque mise possible : cote, cote + 1... (vide : non estimee).
	};

// Effectif candidat d'une formation (optimiseur simule) : consultable dans le classement.
struct WMPGSquadAlternative
	{
	std::string label;
	double points = 0.0;            // Points de match par journee simulee.
	double idealPoints = 0.0;       // Si toutes les encheres sont remportees (points = idealPoints - perte attendue).
	double expectedWins = 0.0;      // Encheres remportees en moyenne.
	int targets = 0;
	double lossShare = 0.0;         // Note perdue en moyenne (encheres perdues), en part de la note de l'effectif complet.
	bool tie = false;               // A egalite avec le premier (bruit de simulation).
	WMPGDistribution distribution;  // Points par journee selon l'issue des encheres (vide sans risque evalue).

	std::vector<WMPGSquadPick> picks;
	std::array<int, WMPG_POSITION_COUNT> counts = {};
	std::array<int, WMPG_POSITION_COUNT> spentByPosition = {};
	int totalCost = 0;
	int budget = 0;
	double expectedStarterGoals = 0.0;
	};

struct WMPGSquadPlan
	{
	bool feasible = false;

	std::vector<WMPGSquadPick> picks;
	std::array<int, WMPG_POSITION_COUNT> counts = {};
	std::array<int, WMPG_POSITION_COUNT> spentByPosition = {};

	int totalCost = 0;              // Somme des mises prevues (hors joueurs deja possedes).
	int budget = 0;                 // Budget disponible pour ces mises.
	double objective = 0.0;
	double expectedStarterGoals = 0.0;

	std::vector<std::string> messages;

	// Classement des formations (vide si l'optimiseur n'en compare pas) ; le premier est l'effectif retenu.
	std::vector<WMPGSquadAlternative> alternatives;
	};

struct WMPGOptimizerInput
	{
	const WMPGMercatoDataSet& dataSet;
	const std::vector<WMPGPlayerEvaluation>& evaluations;  // Aligne sur dataSet.players.
	const std::vector<WMPGBidRange>& bids;                  // Aligne sur dataSet.players.
	const std::vector<bool>& available;                     // Aligne sur dataSet.players.
	// Annulation demandee (fermeture de l'application) ; nullptr : jamais. Un optimiseur long la teste
	// regulierement et leve une exception pour s'arreter ; un optimiseur rapide peut l'ignorer.
	const std::atomic<bool>* cancelRequested = nullptr;
	};

class WMPGSquadOptimizer
	{
	public:
		virtual ~WMPGSquadOptimizer() = default;

		virtual std::string GetId() const = 0;
		virtual std::string GetName() const = 0;
		virtual std::string GetDescription() const { return {}; }

		virtual WMPGParameterSet& GetParameters() = 0;

		virtual WMPGSquadPlan Optimize(const WMPGOptimizerInput& input) = 0;
	};
