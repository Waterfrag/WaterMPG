#pragma once

// Optimisation de l'effectif par simulation de matchs.
//
//   1. Candidats : l'optimiseur d'effectif de base (sac a dos) est lance pour chaque formation
//      (bonus de defense compris) et pour des effectifs polyvalents (titulaires de deux formations).
//   2. Arbitrage : chaque candidat joue les premieres journees de la periode contre des effectifs
//      de reference, avec l'optimiseur de compo (formation, remplacements tactiques, capitaine choisis
//      a chaque journee). On garde celui qui marque le plus de points de match attendus.
//
// Ligues : une shortlist par poste (joueurs jouables proches de la meilleure note pour leur prix de marche
// estime) est faite d'abord ; les effectifs sont pioches dedans au prix de marche, avec une reserve. Les mises
// individuelles initialisent la recherche conjointe. Les vecteurs sont compares sur les memes marches
// apres reconstruction de l'effectif au tour suivant, puis valides sur un lot independant.
//
// Les effets non additifs (seuil du bonus de defense, remplacants qui entrent, choix de la formation
// selon les affiches) sont ainsi mesures au lieu d'etre modelises joueur par joueur.

#include "WMPGKnapsackSquadOptimizer.h"
#include "WMPGLineupOptimizer.h"
#include "WMPGSquadOptimizer.h"

class WMPGSimulatedSquadOptimizer : public WMPGSquadOptimizer
	{
	public:
		WMPGSimulatedSquadOptimizer(WMPGSquadOptimizer& baseOptimizer, WMPGLineupOptimizer& lineupOptimizer);

		std::string GetId() const override { return "simulated"; }
		std::string GetName() const override { return "Formations simulees"; }
		std::string GetDescription() const override;

		WMPGParameterSet& GetParameters() override { return m_parameters; }

		WMPGSquadPlan Optimize(const WMPGOptimizerInput& input) override;

		// Terrain des matchs simules (parametre "side").
		enum class Side { Schedule = 0, Home = 1, Away = 2 };

		struct Reference { std::string label; std::vector<std::string> ids; };
		struct SimulationResult { double points = 0.0; double matches = 0.0; double Average() const { return matches > 0.0 ? points / matches : 0.0; } };

		// Joue un effectif contre des effectifs de reference sur les premieres journees de la periode.
		// Schedule : calendrier MPG connu, sinon domicile/exterieur alternes (journee impaire jouee des deux cotes, poids 1/2).
		// validationLot : lot distinct, et compo choisie sur `simulations` scenarios puis notee sur les `simulations` suivants ;
		// firstScenario : premier scenario utilise dans ce lot.
		// Les matchs (reference, journee) sont joues sur `threads` threads ; le resultat n'en depend pas.
		SimulationResult Simulate(const WMPGMercatoDataSet& dataSet, const std::vector<std::string>& squad, const std::vector<Reference>& references,
			Side side, int gameweeks, int simulations, int threads = 1, bool validationLot = false, int firstScenario = 0) const;

		// Effectifs de reference du dernier Optimize (diagnostic --mercatotest).
		const std::vector<Reference>& GetLastReferences() const { return m_lastReferences; }

	private:
		// Leve une exception si l'annulation du calcul en cours (Optimize) est demandee.
		void ThrowIfCancelled() const;

		WMPGSquadOptimizer& m_baseOptimizer;
		WMPGKnapsackSquadOptimizer m_generator;     // Copie privee de l'optimiseur de base (calcul en arriere-plan).
		WMPGLineupOptimizer& m_lineupOptimizer;
		WMPGParameterSet m_parameters;
		std::vector<Reference> m_lastReferences;
		const std::atomic<bool>* m_cancel = nullptr;  // Annulation du calcul en cours (input.cancelRequested d'Optimize).
	};
