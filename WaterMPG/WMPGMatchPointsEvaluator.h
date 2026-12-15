#pragma once

// Evaluateur "points de match attendus" : la note d'un joueur est sa contribution
// attendue aux points MPG de son equipe par journee, dans la meme unite pour tous
// les postes (pas de normalisation par poste, pas de poids de poste arbitraires).
//
//   contribution = P(jouer) x [ valeur d'un point de note au poste x (note hors buts - note du remplacant)
//                               + valeur d'un but reel x buts par match x calendrier ]
//
// Les valeurs par defaut ont ete mesurees avec --matchtest : sur les matchs MPG reels,
// on donne +1 / -1 point de note a un titulaire (ou un but de plus) et on rejoue le match
// avec le moteur. Gardien 0,15 pt de match par point de note, defenseur 0,077,
// milieu 0,042, attaquant 0,047 ; un but reel vaut environ 0,38 pt de match.
//
// Note affichee = points de match attendus par journee x echelle (300 par defaut :
// 100 = un tiers de point par journee).

#include "WMPGEvaluation.h"
#include "WMPGEvaluationContext.h"

#include <map>
#include <string>

class WMPGMatchPointsEvaluator : public WMPGPlayerEvaluator
	{
	public:
		WMPGMatchPointsEvaluator();

		std::string GetId() const override { return "matchpoints"; }
		std::string GetName() const override { return "Points de match attendus"; }
		std::string GetDescription() const override;

		WMPGParameterSet& GetParameters() override { return m_parameters; }

		std::vector<WMPGPlayerEvaluation> Evaluate(const WMPGMercatoDataSet& dataSet) override;

	private:
		WMPGParameterSet m_parameters;
		WMPGEvaluationContext m_context;
	};

// Backtest de l'evaluateur (--modeltest evaluateur) : a chaque journee reelle G de la periode, evaluation
// avec les seules donnees anterieures (fenetre de 'horizon' journees a partir de G), comparee au reel
// de ces journees : probabilite de jouer, note, buts, effet du calendrier, points de match.
// overrides : parametres de l'evaluateur remplaces. summaryOnly : une ligne de resume.
std::string WMPGRunEvaluatorBacktest(const WMPGMercatoDataSet& dataSet, int firstGameweek, int lastGameweek, int horizon,
	const std::map<std::string, double>& overrides, bool summaryOnly, const std::string& label);
