#pragma once

// Distribution d'une evaluation simulee (un tirage par simulation), affichee en
// courbe dans les infobulles (WMPGDistributionView).

#include <algorithm>
#include <cmath>
#include <utility>
#include <vector>

struct WMPGDistribution
	{
	std::vector<float> samples;     // Tries par ordre croissant.
	int missing = 0;                // Tirages sans valeur (joueur sans note...), hors courbe.

	void Set(std::vector<float> values, int missingCount = 0)
		{
		samples = std::move(values);
		std::sort(samples.begin(), samples.end());
		missing = missingCount;
		}

	bool Empty() const { return samples.empty(); }
	int Total() const { return static_cast<int>(samples.size()) + missing; }

	double Mean() const
		{
		if (samples.empty()) return 0.0;
		double sum = 0.0;
		for (const float value : samples) sum += value;
		return sum / static_cast<double>(samples.size());
		}

	// Quantile par interpolation lineaire (q dans [0, 1]).
	double Quantile(double q) const
		{
		if (samples.empty()) return 0.0;
		const double position = std::clamp(q, 0.0, 1.0) * static_cast<double>(samples.size() - 1);
		const std::size_t below = static_cast<std::size_t>(std::floor(position));
		const std::size_t above = (std::min)(below + 1, samples.size() - 1);
		const double t = position - static_cast<double>(below);
		return samples[below] * (1.0 - t) + samples[above] * t;
		}
	};

// Note d'un match simule : ecart de buts, departage par l'ecart de moyenne d'equipe
// (divise par 4, limite a +-0,45 pour ne jamais inverser l'ecart de buts).
inline double WMPGMatchNote(int goalsFor, int goalsAgainst, double average, double opponentAverage)
	{
	return (goalsFor - goalsAgainst) + std::clamp((average - opponentAverage) / 4.0, -0.45, 0.45);
	}
