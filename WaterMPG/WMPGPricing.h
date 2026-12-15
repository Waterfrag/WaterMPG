#pragma once

// Interfaces de l'etape de cotation.
//
//   joueurs + evaluations + contexte de ligue / mercato --(WMPGPricingModel)--> WMPGBidRange par joueur
//
// La cotation ne connait l'evaluation qu'au travers de WMPGPlayerEvaluation :
// on peut changer l'un sans toucher a l'autre.

#include "WMPGEvaluation.h"
#include "WMPGMercatoData.h"
#include "WMPGParameters.h"

#include <string>
#include <vector>

struct WMPGBidRange
	{
	int minimum = 0;            // Mise minimale (cote MPG).
	int target = 0;             // Mise conseillee.
	int maximum = 0;            // Mise a ne pas depasser.

	double fairValue = 0.0;     // Valeur du joueur pour nous, en credits.
	double marketEstimate = 0.0;// Prix auquel on s'attend a ce que le joueur parte.

	bool affordable = true;     // Faux si la mise minimale depasse ce qu'on peut engager a ce tour.
	bool recommended = true;    // Faux si le joueur vaut moins que sa cote.
	bool cappedByBudget = false;// La fourchette a ete reduite par le budget du tour.

	std::string comment;
	};

struct WMPGPricingInput
	{
	const WMPGMercatoDataSet& dataSet;
	const std::vector<WMPGPlayerEvaluation>& evaluations;  // Aligne sur dataSet.players.
	const std::vector<bool>& available;                     // Aligne sur dataSet.players.
	};

class WMPGPricingModel
	{
	public:
		virtual ~WMPGPricingModel() = default;

		virtual std::string GetId() const = 0;
		virtual std::string GetName() const = 0;
		virtual std::string GetDescription() const { return {}; }

		virtual WMPGParameterSet& GetParameters() = 0;

		// Resultat aligne sur dataSet.players.
		virtual std::vector<WMPGBidRange> Price(const WMPGPricingInput& input) = 0;
	};
