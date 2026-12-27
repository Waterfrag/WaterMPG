#pragma once

// Extraction des metriques communes aux deux evaluateurs (points de match, criteres ponderes) :
//   - force offensive / defensive des clubs : a priori ClubElo corrige par les buts reels, ou
//     a defaut bilan saison N + N-1 pondere et lisse vers la moyenne du championnat,
//   - difficulte du calendrier de chaque club sur la periode de la competition MPG,
//   - metriques par joueur (titularisation, buts, note, forme...).
//
// Toutes les regles de ponderation N / N-1 et de lissage sont ici, parametrables. Build prepare les
// donnees de la population (clubs, calendrier, moyennes par poste), ComputeMetrics traite un joueur.
//
// Lissage bayesien (Shrink) : valeur lissee = (valeur x n + a priori x k) / (n + k), ou n est la taille
// de l'echantillon (matchs) et k le nombre de matchs "fictifs" a la valeur a priori.

#include "WMPGMatchHistory.h"
#include "WMPGMercatoData.h"
#include "WMPGParameters.h"

#include <array>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

struct WMPGClubStrength
	{
	double attack = 1.0;            // Buts marques / moyenne du championnat.
	double defenseWeakness = 1.0;   // Buts encaisses / moyenne du championnat (>1 : passoire).

	// Calendrier sur la periode de la competition MPG.
	int windowMatches = 0;
	int windowKnownMatches = 0;     // Matchs de la periode dont l'adversaire est connu.
	double calendarAttack = 1.0;    // >1 : adversaires qui encaissent beaucoup.
	double calendarDefense = 1.0;   // >1 : adversaires qui marquent peu.
	std::map<int, std::pair<double, double>> gameweekCalendar;  // Journee -> (attaque, defense), memes facteurs pour un seul match.

	std::vector<int> playedGameweeks; // Journees deja jouees par le club (saison en cours).
	};

struct WMPGPlayerMetrics
	{
	double startRate = 0.0;                 // Taux de titularisation : fenetre glissante et forme recente.
	double seasonStartRate = 0.0;           // Fenetre glissante seule.
	std::optional<double> recentStartRate;
	int injuredMatches = 0;                 // Matchs du club manques sur blessure (exclus du taux).
	int suspendedMatches = 0;               // Matchs du club manques sur suspension (exclus du taux).
	int previousUnavailableMatches = 0;      // Saison N-1 : matchs manques sur blessure ou suspension (exclus du taux, dans la fenetre).

	double goalsPerMatch = 0.0;             // Buts par match joue, lisse vers la moyenne du poste.
	double assistsPerMatch = 0.0;

	std::optional<double> rating;           // Note moyenne ponderee de la fenetre, lissee.
	std::optional<double> recentRating;     // Note moyenne sur les derniers matchs joues.

	double effectiveMatches = 0.0;          // Matchs joues, ponderes par leur anciennete.
	double reliability = 0.0;

	WMPGClubStrength club;

	double calendarFactor = 1.0;            // Facteur calendrier adapte au poste.
	double expectedGoals = 0.0;             // Buts reels attendus sur la periode.
	};

class WMPGEvaluationContext
	{
	public:
		static void DeclareParameters(WMPGParameterSet& parameters);

		// Garde un pointeur sur dataSet : il doit rester valide pendant les appels a ComputeMetrics.
		void Build(const WMPGMercatoDataSet& dataSet, const WMPGParameterSet& parameters);

		WMPGPlayerMetrics ComputeMetrics(const WMPGPlayerProfile& player) const;

		const WMPGClubStrength& GetClubStrength(const std::string& clubId) const;
		const WMPGMercatoDataSet& GetDataSet() const { return *m_dataSet; }

		// Bilans des clubs : melange une valeur saison N et une valeur saison N-1 au prorata des
		// echantillons, la saison N-1 etant ponderee par previousSeasonWeight.
		static double Blend(double current, double currentSample, double previous, double previousSample, double previousSeasonWeight);

	private:
		void BuildClubStrengths();
		bool BuildEloStrengths(const std::set<std::string>& clubIds, const std::map<std::string, std::set<int>>& playedGameweeks);
		void BuildCalendar();
		void BuildPositionPriors();

		const WMPGMercatoDataSet* m_dataSet = nullptr;

		std::map<std::string, WMPGClubStrength> m_clubs;
		WMPGClubStrength m_neutralClub;

		std::array<double, WMPG_POSITION_COUNT> m_goalPrior = {};      // Buts par match joue, moyenne du poste.
		std::array<double, WMPG_POSITION_COUNT> m_ratingPrior = {};    // Note moyenne du poste.

		// Parametres lus au Build.
		WMPGMatchHistorySettings m_history;     // Fenetre glissante et demi-vie.
		int m_lastPlayedGameweek = 0;
		double m_goalShrinkMatches = 5.0;
		double m_ratingShrinkMatches = 3.0;
		std::array<double, WMPG_POSITION_COUNT> m_ratingShrinkFactor = { 1.0, 1.0, 1.0, 1.0 };
		double m_luckRemoval = 0.0;
		std::array<double, WMPG_POSITION_COUNT> m_luckConceded = { 0.75, 0.52, 0.26, 0.16 };
		std::array<double, WMPG_POSITION_COUNT> m_luckScored = { 0.15, 0.25, 0.25, 0.22 };
		// Score de chaque match joue : (club, journee) -> (buts marques, buts encaisses, adversaire).
		struct MatchResult { double goalsFor = 0.0, goalsAgainst = 0.0; std::string opponentId; };
		std::map<std::pair<std::string, int>, MatchResult> m_results;
		double m_leagueGoals = 1.3;     // Buts par equipe et par match, saison en cours.
		double m_clubShrinkMatches = 6.0;
		double m_clubPreviousSeasonWeight = 0.35;
		double m_clubEloScale = 0.16;
		double m_clubEloShrinkMatches = 50.0;
		double m_penaltyWeight = 1.0;
		int m_recentMatchCount = 5;
		double m_recentStartWeight = 0.35;
		double m_subAppearanceWeight = 0.0;
		double m_reliableMatchCount = 15.0;
		double m_homeAdvantage = 1.15;
		double m_defenderCalendarAttackShare = 0.5;
		double m_injuredStartFactor = 0.4;
		double m_absentStartFactor = 0.5;
		double m_uncertainStartFactor = 0.85;
	};
