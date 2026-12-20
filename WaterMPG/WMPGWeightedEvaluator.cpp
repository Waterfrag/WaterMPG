#include "WMPGWeightedEvaluator.h"

#include <algorithm>
#include <cmath>
#include <optional>

namespace
	{
	enum class NormalizationMethod
		{
		Percentile = 0,
		RobustLinear = 1
		};

	double Quantile(std::vector<double> values, double q)
		{
		if (values.empty()) return 0.0;

		std::sort(values.begin(), values.end());
		const double position = q * (values.size() - 1);
		const std::size_t lower = static_cast<std::size_t>(std::floor(position));
		const std::size_t upper = std::min(lower + 1, values.size() - 1);
		const double fraction = position - lower;

		return values[lower] * (1.0 - fraction) + values[upper] * fraction;
		}

	// Normalise une serie de valeurs (celles d'un critere pour un poste) entre 0 et 1 :
	//   Percentile   : rang moyen (ex aequo au rang median) / (n - 1) ;
	//   RobustLinear : (v - Q_bas) / (Q_haut - Q_bas), borne a [0, 1] (quantiles par interpolation lineaire).
	// Moins de 2 valeurs, ou serie constante : 0,5 pour tous.
	std::vector<double> Normalize(const std::vector<double>& values, NormalizationMethod method, double lowQuantile, double highQuantile)
		{
		std::vector<double> result(values.size(), 0.5);

		if (values.size() < 2)
			return result;

		if (method == NormalizationMethod::Percentile)
			{
			std::vector<double> sorted = values;
			std::sort(sorted.begin(), sorted.end());

			for (std::size_t i = 0; i < values.size(); ++i)
				{
				const auto range = std::equal_range(sorted.begin(), sorted.end(), values[i]);
				const double rank = 0.5 * ((range.first - sorted.begin()) + (range.second - sorted.begin()) - 1);
				result[i] = rank / (sorted.size() - 1);
				}

			return result;
			}

		const double low = Quantile(values, lowQuantile);
		const double high = Quantile(values, highQuantile);

		if (high - low < 1e-9)
			return result;

		for (std::size_t i = 0; i < values.size(); ++i)
			result[i] = std::clamp((values[i] - low) / (high - low), 0.0, 1.0);

		return result;
		}
	}

WMPGWeightedEvaluator::WMPGWeightedEvaluator()
	: m_criteria(WMPGCreateDefaultCriteria())
	{
	WMPGEvaluationContext::DeclareParameters(m_parameters);

	m_parameters.SetCurrentGroup("Normalisation");
	m_parameters.AddInt("normalization.method", "Methode (0 = rang, 1 = lineaire)", 1, 0, 1,
		"0 : rang percentile au sein du poste. 1 : lineaire entre deux quantiles (garde les ecarts de niveau).");
	m_parameters.AddFloat("normalization.lowQuantile", "Quantile bas", 0.05, 0.0, 0.5,
		"Valeur ramenee a 0 (methode lineaire).");
	m_parameters.AddFloat("normalization.highQuantile", "Quantile haut", 0.97, 0.5, 1.0,
		"Valeur ramenee a 1 (methode lineaire).");
	m_parameters.AddFloat("normalization.missingValueScore", "Score si donnee absente", 0.3, 0.0, 1.0,
		"Valeur normalisee attribuee a un critere sans donnee (nouveau joueur...).");
	m_parameters.AddFloat("normalization.uncertaintyPenalty", "Penalite d'incertitude", 0.3, 0.0, 1.0,
		"Part de la note retiree a un joueur sans aucun historique (proportionnelle au manque de fiabilite).");

	m_parameters.SetCurrentGroup("Parametres des criteres");
	for (const auto& criterion : m_criteria)
		criterion->DeclareParameters(m_parameters);

	m_parameters.SetCurrentGroup("Poids (critere x poste)");
	for (const auto& criterion : m_criteria)
		{
		const auto defaults = criterion->GetDefaultWeights();

		for (std::size_t position = 0; position < WMPG_POSITION_COUNT; ++position)
			{
			const WMPGPlayerPosition playerPosition = WMPGPositionFromIndex(position);

			WMPGParameter& parameter = m_parameters.AddFloat(
				WeightParameterId(criterion->GetId(), playerPosition),
				criterion->GetLabel() + " (" + WMPGPositionShortName(playerPosition) + ")",
				defaults[position], 0.0, 10.0, criterion->GetDescription());

			parameter.rowLabel = criterion->GetLabel();
			parameter.columnLabel = WMPGPositionShortName(playerPosition);
			}
		}

	m_parameters.SetCurrentGroup({});
	}

std::string WMPGWeightedEvaluator::GetDescription() const
	{
	return "Chaque critere est normalise entre 0 et 1 au sein du poste, puis combine selon les poids du tableau. "
		"La note finale (0-100) est reduite pour les joueurs dont l'historique est faible.";
	}

std::string WMPGWeightedEvaluator::WeightParameterId(const std::string& criterionId, WMPGPlayerPosition position)
	{
	return std::string("weight.") + criterionId + "." + WMPGPositionShortName(position);
	}

std::vector<WMPGPlayerEvaluation> WMPGWeightedEvaluator::Evaluate(const WMPGMercatoDataSet& dataSet)
	{
	m_context.Build(dataSet, m_parameters);

	for (const auto& criterion : m_criteria)
		criterion->ReadParameters(m_parameters);

	const NormalizationMethod method = static_cast<NormalizationMethod>(m_parameters.GetInt("normalization.method"));
	const double lowQuantile = m_parameters.Get("normalization.lowQuantile");
	const double highQuantile = m_parameters.Get("normalization.highQuantile");
	const double missingValueScore = m_parameters.Get("normalization.missingValueScore");
	const double uncertaintyPenalty = m_parameters.Get("normalization.uncertaintyPenalty");

	const std::size_t playerCount = dataSet.players.size();
	const std::size_t criterionCount = m_criteria.size();

	// 1. Metriques et valeurs brutes.
	std::vector<WMPGPlayerMetrics> metrics(playerCount);
	std::vector<std::vector<std::optional<double>>> rawValues(playerCount, std::vector<std::optional<double>>(criterionCount));

	for (std::size_t p = 0; p < playerCount; ++p)
		{
		metrics[p] = m_context.ComputeMetrics(dataSet.players[p]);

		for (std::size_t c = 0; c < criterionCount; ++c)
			rawValues[p][c] = m_criteria[c]->Compute(dataSet.players[p], metrics[p]);
		}

	// 2. Normalisation par poste et par critere.
	std::vector<std::vector<double>> normalized(playerCount, std::vector<double>(criterionCount, missingValueScore));

	for (std::size_t position = 0; position < WMPG_POSITION_COUNT; ++position)
		{
		for (std::size_t c = 0; c < criterionCount; ++c)
			{
			std::vector<std::size_t> indices;
			std::vector<double> values;

			for (std::size_t p = 0; p < playerCount; ++p)
				{
				if (WMPGPositionIndex(dataSet.players[p].position) != position || !rawValues[p][c])
					continue;

				indices.push_back(p);
				values.push_back(*rawValues[p][c]);
				}

			const std::vector<double> result = Normalize(values, method, lowQuantile, highQuantile);

			for (std::size_t i = 0; i < indices.size(); ++i)
				normalized[indices[i]][c] = result[i];
			}
		}

	// 3. Note ponderee.
	std::vector<WMPGPlayerEvaluation> evaluations(playerCount);

	for (std::size_t p = 0; p < playerCount; ++p)
		{
		const WMPGPlayerProfile& player = dataSet.players[p];
		const WMPGPlayerMetrics& playerMetrics = metrics[p];

		WMPGPlayerEvaluation& evaluation = evaluations[p];
		evaluation.playerId = player.id;
		evaluation.startProbability = playerMetrics.startRate;
		evaluation.injuredMatches = playerMetrics.injuredMatches;
		evaluation.suspendedMatches = playerMetrics.suspendedMatches;
		evaluation.previousUnavailableMatches = playerMetrics.previousUnavailableMatches;
		evaluation.expectedGoals = playerMetrics.expectedGoals;
		evaluation.expectedRating = playerMetrics.rating.value_or(0.0);
		evaluation.calendarFactor = playerMetrics.calendarFactor;
		evaluation.reliability = playerMetrics.reliability;

		double weightedSum = 0.0;
		double weightTotal = 0.0;

		for (std::size_t c = 0; c < criterionCount; ++c)
			{
			const double weight = m_parameters.Get(WeightParameterId(m_criteria[c]->GetId(), player.position));

			WMPGCriterionScore score;
			score.criterionId = m_criteria[c]->GetId();
			score.label = m_criteria[c]->GetLabel();
			score.hasValue = rawValues[p][c].has_value();
			score.rawValue = rawValues[p][c].value_or(0.0);
			score.normalized = normalized[p][c];
			score.weight = weight;
			evaluation.breakdown.push_back(score);

			weightedSum += weight * normalized[p][c];
			weightTotal += weight;
			}

		// Note = 100 x moyenne ponderee des valeurs normalisees, reduite de penalite x (1 - fiabilite).
		const double baseScore = weightTotal > 0.0 ? 100.0 * weightedSum / weightTotal : 0.0;
		evaluation.score = baseScore * (1.0 - uncertaintyPenalty * (1.0 - playerMetrics.reliability));

		if (const char* status = WMPGAvailabilityName(player.availability); *status != '\0')
			evaluation.notes.push_back(std::string(status) + " (statut MPG)");
		if (!player.currentSeason.HasData() && player.previousSeason && player.previousSeason->HasData()) evaluation.notes.push_back("Donnees saison N-1 uniquement");
		if (!player.currentSeason.HasData() && !(player.previousSeason && player.previousSeason->HasData())) evaluation.notes.push_back("Aucun historique");
		if (playerMetrics.reliability < 0.5) evaluation.notes.push_back("Echantillon faible");
		}

	return evaluations;
	}
