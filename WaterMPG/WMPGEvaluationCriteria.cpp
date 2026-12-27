#include "WMPGEvaluationCriteria.h"

#include <algorithm>

// Criteres par defaut de l'evaluateur pondere. Valeur brute : plus haut = mieux (la normalisation se fait
// ensuite par poste dans WMPGWeightedEvaluator). std::nullopt = donnee absente (score "donnee absente").

namespace
	{
	// Taux de titularisation (fenetre glissante + forme recente).
	class StartRateCriterion : public WMPGEvaluationCriterion
		{
		public:
			std::string GetId() const override { return "startRate"; }
			std::string GetLabel() const override { return "Titularisation"; }
			std::string GetDescription() const override { return "Taux de titularisation pondere saison N / N-1 et derniers matchs."; }
			std::array<double, WMPG_POSITION_COUNT> GetDefaultWeights() const override { return { 3.0, 3.0, 2.5, 2.5 }; }

			std::optional<double> Compute(const WMPGPlayerProfile&, const WMPGPlayerMetrics& metrics) const override
				{
				return metrics.startRate;
				}
		};

	// Capacite a marquer : buts par match joue, lisses vers la moyenne du poste.
	class GoalThreatCriterion : public WMPGEvaluationCriterion
		{
		public:
			std::string GetId() const override { return "goalThreat"; }
			std::string GetLabel() const override { return "Buts / match"; }
			std::string GetDescription() const override { return "Buts reels par match joue (fenetre glissante, lisse vers la moyenne du poste)."; }
			std::array<double, WMPG_POSITION_COUNT> GetDefaultWeights() const override { return { 0.0, 1.5, 3.0, 4.0 }; }

			std::optional<double> Compute(const WMPGPlayerProfile&, const WMPGPlayerMetrics& metrics) const override
				{
				return metrics.goalsPerMatch;
				}
		};

	// Production attendue sur la periode : titularisation x buts x calendrier.
	class ExpectedGoalsCriterion : public WMPGEvaluationCriterion
		{
		public:
			std::string GetId() const override { return "expectedGoals"; }
			std::string GetLabel() const override { return "Buts attendus (periode)"; }
			std::string GetDescription() const override { return "Buts reels attendus sur la duree de la competition : titularisation x buts/match x calendrier."; }
			std::array<double, WMPG_POSITION_COUNT> GetDefaultWeights() const override { return { 0.0, 1.0, 3.0, 4.0 }; }

			std::optional<double> Compute(const WMPGPlayerProfile&, const WMPGPlayerMetrics& metrics) const override
				{
				return metrics.expectedGoals;
				}
		};

	// Note MPG moyenne.
	class RatingCriterion : public WMPGEvaluationCriterion
		{
		public:
			std::string GetId() const override { return "rating"; }
			std::string GetLabel() const override { return "Note moyenne"; }
			std::string GetDescription() const override { return "Note MPG moyenne (fenetre glissante, lissee vers la moyenne du poste)."; }
			std::array<double, WMPG_POSITION_COUNT> GetDefaultWeights() const override { return { 3.0, 1.5, 1.5, 1.0 }; }

			std::optional<double> Compute(const WMPGPlayerProfile&, const WMPGPlayerMetrics& metrics) const override
				{
				return metrics.rating;
				}
		};

	// Forme : note moyenne sur les derniers matchs joues.
	class FormCriterion : public WMPGEvaluationCriterion
		{
		public:
			std::string GetId() const override { return "form"; }
			std::string GetLabel() const override { return "Forme recente"; }
			std::string GetDescription() const override { return "Note moyenne sur les derniers matchs joues de la saison en cours."; }
			std::array<double, WMPG_POSITION_COUNT> GetDefaultWeights() const override { return { 1.0, 0.5, 1.0, 1.0 }; }

			std::optional<double> Compute(const WMPGPlayerProfile&, const WMPGPlayerMetrics& metrics) const override
				{
				return metrics.recentRating;
				}
		};

	// Calendrier du club sur la periode de la competition MPG.
	class CalendarCriterion : public WMPGEvaluationCriterion
		{
		public:
			std::string GetId() const override { return "calendar"; }
			std::string GetLabel() const override { return "Calendrier"; }
			std::string GetDescription() const override { return "Faiblesse des adversaires sur la periode (defenses pour les offensifs, attaques pour les gardiens)."; }
			std::array<double, WMPG_POSITION_COUNT> GetDefaultWeights() const override { return { 1.5, 1.0, 1.5, 2.0 }; }

			std::optional<double> Compute(const WMPGPlayerProfile&, const WMPGPlayerMetrics& metrics) const override
				{
				return metrics.calendarFactor;
				}
		};

	// Force du club : offensive pour les joueurs de champ, defensive pour les gardiens.
	class ClubStrengthCriterion : public WMPGEvaluationCriterion
		{
		public:
			std::string GetId() const override { return "clubStrength"; }
			std::string GetLabel() const override { return "Force du club"; }
			std::string GetDescription() const override { return "Attaque du club pour les joueurs de champ, solidite defensive pour les gardiens."; }
			std::array<double, WMPG_POSITION_COUNT> GetDefaultWeights() const override { return { 1.5, 0.5, 1.0, 1.0 }; }

			std::optional<double> Compute(const WMPGPlayerProfile& player, const WMPGPlayerMetrics& metrics) const override
				{
				if (player.position == WMPGPlayerPosition::Goalkeeper)
					return 1.0 / std::max(0.2, metrics.club.defenseWeakness);

				return metrics.club.attack;
				}
		};

	// Profil offensif : poste fin MPG (lateral, milieu offensif) et passes decisives.
	// Sert notamment a reperer les defenseurs qui jouent en realite plus haut.
	class OffensiveProfileCriterion : public WMPGEvaluationCriterion
		{
		public:
			std::string GetId() const override { return "offensiveProfile"; }
			std::string GetLabel() const override { return "Profil offensif"; }
			std::string GetDescription() const override { return "Poste fin offensif (lateral, milieu offensif) et passes decisives par match."; }
			std::array<double, WMPG_POSITION_COUNT> GetDefaultWeights() const override { return { 0.0, 1.0, 0.5, 0.0 }; }

			void DeclareParameters(WMPGParameterSet& parameters) override
				{
				parameters.AddFloat("offensiveProfile.ultraPositionBonus", "Bonus poste fin offensif", 0.25, 0.0, 1.0,
					"Valeur ajoutee pour un lateral (DL) ou un milieu offensif (MO).");
				parameters.AddFloat("offensiveProfile.assistWeight", "Poids passes decisives", 1.0, 0.0, 3.0,
					"Poids des passes decisives par match.");
				}

			void ReadParameters(const WMPGParameterSet& parameters) override
				{
				m_ultraPositionBonus = parameters.Get("offensiveProfile.ultraPositionBonus");
				m_assistWeight = parameters.Get("offensiveProfile.assistWeight");
				}

			std::optional<double> Compute(const WMPGPlayerProfile& player, const WMPGPlayerMetrics& metrics) const override
				{
				const bool offensiveUltraPosition =
					player.ultraPosition == WMPGUltraPosition::FullBack ||
					player.ultraPosition == WMPGUltraPosition::OffensiveMidfielder;

				return (offensiveUltraPosition ? m_ultraPositionBonus : 0.0) + m_assistWeight * metrics.assistsPerMatch;
				}

		private:
			double m_ultraPositionBonus = 0.25;
			double m_assistWeight = 1.0;
		};
	}

std::vector<std::unique_ptr<WMPGEvaluationCriterion>> WMPGCreateDefaultCriteria()
	{
	std::vector<std::unique_ptr<WMPGEvaluationCriterion>> criteria;

	criteria.push_back(std::make_unique<StartRateCriterion>());
	criteria.push_back(std::make_unique<GoalThreatCriterion>());
	criteria.push_back(std::make_unique<ExpectedGoalsCriterion>());
	criteria.push_back(std::make_unique<RatingCriterion>());
	criteria.push_back(std::make_unique<FormCriterion>());
	criteria.push_back(std::make_unique<CalendarCriterion>());
	criteria.push_back(std::make_unique<ClubStrengthCriterion>());
	criteria.push_back(std::make_unique<OffensiveProfileCriterion>());

	return criteria;
	}
