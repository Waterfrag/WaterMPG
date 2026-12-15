#pragma once

// Optimiseur par defaut.
//
// Objectif : maximiser la valeur de l'effectif, ou chaque joueur vaut
//   note x poids du poste x poids de sa place (titulaire dans la formation, 1er remplacant, autres)
// sous contraintes : budget, effectif minimal MPG, effectif max par poste, part de budget max par poste.
//
// Resolution :
//  1. programmation dynamique exacte par poste (sac a dos "exactement k joueurs"),
//  2. combinaison des postes sous le budget,
//  3. recherche locale (echanges 1 pour 1) pour integrer la diversification des clubs.

#include "WMPGSquadOptimizer.h"

class WMPGKnapsackSquadOptimizer : public WMPGSquadOptimizer
	{
	public:
		WMPGKnapsackSquadOptimizer();

		std::string GetId() const override { return "knapsack"; }
		std::string GetName() const override { return "Sac a dos par poste + diversification"; }
		std::string GetDescription() const override;

		WMPGParameterSet& GetParameters() override { return m_parameters; }

		WMPGSquadPlan Optimize(const WMPGOptimizerInput& input) override;

	private:
		WMPGParameterSet m_parameters;
	};
