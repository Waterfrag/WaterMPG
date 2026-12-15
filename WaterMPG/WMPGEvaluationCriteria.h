#pragma once

// Criteres de l'evaluateur pondere. Chaque critere produit une valeur brute
// (plus haut = mieux) a partir des metriques d'un joueur ; l'evaluateur la
// normalise par poste puis applique le poids (critere x poste).
//
// Pour ajouter un critere : deriver de WMPGEvaluationCriterion et l'ajouter
// dans WMPGCreateDefaultCriteria(). Ses poids apparaissent automatiquement
// dans l'UI et dans le fichier de configuration.

#include "WMPGEvaluationContext.h"

#include <array>
#include <memory>
#include <optional>
#include <string>
#include <vector>

class WMPGEvaluationCriterion
	{
	public:
		virtual ~WMPGEvaluationCriterion() = default;

		virtual std::string GetId() const = 0;
		virtual std::string GetLabel() const = 0;
		virtual std::string GetDescription() const = 0;

		// Poids par defaut pour G, D, M, A.
		virtual std::array<double, WMPG_POSITION_COUNT> GetDefaultWeights() const = 0;

		// Parametres propres au critere (optionnel).
		virtual void DeclareParameters(WMPGParameterSet&) {}
		virtual void ReadParameters(const WMPGParameterSet&) {}

		// Valeur brute, ou std::nullopt si la donnee est indisponible.
		virtual std::optional<double> Compute(const WMPGPlayerProfile& player, const WMPGPlayerMetrics& metrics) const = 0;
	};

std::vector<std::unique_ptr<WMPGEvaluationCriterion>> WMPGCreateDefaultCriteria();
