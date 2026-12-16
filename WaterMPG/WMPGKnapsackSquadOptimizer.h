#pragma once

// Optimiseur "sac a dos" : selectionnable seul, et generateur d'effectifs candidats de l'optimiseur par
// defaut (WMPGSimulatedSquadOptimizer, qui en garde une copie privee).
//
// Objectif : maximiser la valeur de l'effectif, ou chaque joueur vaut
//   note x poids du poste x poids de sa place (titulaire dans la formation, 1er remplacant, autres)
// (0 pour un remplacant non jouable ; paire de gardiens evaluee journee par journee si les notes par journee
// sont connues), sous contraintes : budget, effectif minimal MPG, effectif max par poste, profondeur de
// joueurs jouables, part de budget et mise maximale par poste.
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
