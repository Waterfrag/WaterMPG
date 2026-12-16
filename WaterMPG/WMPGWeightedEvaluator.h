#pragma once

// Evaluateur "criteres ponderes" (l'evaluateur par defaut est WMPGMatchPointsEvaluator) : somme ponderee
// de criteres normalises par poste. Note sans unite, propre a chaque poste (positionNeutral = false).
//
//   donnees -> metriques (WMPGEvaluationContext) -> criteres -> normalisation par poste
//           -> moyenne ponderee (poids critere x poste) -> penalite d'incertitude -> note 0..100

#include "WMPGEvaluation.h"
#include "WMPGEvaluationContext.h"
#include "WMPGEvaluationCriteria.h"

#include <memory>
#include <vector>

class WMPGWeightedEvaluator : public WMPGPlayerEvaluator
	{
	public:
		WMPGWeightedEvaluator();

		std::string GetId() const override { return "weighted"; }
		std::string GetName() const override { return "Criteres ponderes"; }
		std::string GetDescription() const override;

		WMPGParameterSet& GetParameters() override { return m_parameters; }

		std::vector<WMPGPlayerEvaluation> Evaluate(const WMPGMercatoDataSet& dataSet) override;

		static std::string WeightParameterId(const std::string& criterionId, WMPGPlayerPosition position);

	private:
		std::vector<std::unique_ptr<WMPGEvaluationCriterion>> m_criteria;
		WMPGParameterSet m_parameters;
		WMPGEvaluationContext m_context;
	};
