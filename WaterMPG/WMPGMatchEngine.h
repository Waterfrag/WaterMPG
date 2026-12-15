#pragma once

// Moteur de match MPG : a partir des feuilles de match et des notes reelles,
// determine la composition finale (remplacements), les notes finales (bonus),
// les buts reels comptes, les buts MPG et le score.
//
// Regles : article officiel « MPG : Toutes les regles a connaitre » (ligue1.com,
// 2026), completees et verifiees sur les matchs termines de l'API (voir
// --matchtest). Les points non precises par les regles sont des options de
// WMPGMatchRules.

#include "WMPGMatchModel.h"

struct WMPGMatchRules
	{
	double rotaldoRating = 2.5;

	double defenseBonus4 = 0.5;         // Defense a 4 : par defenseur titulaire.
	double defenseBonus5 = 1.0;         // Defense a 5.
	double captainBonus = 0.5;

	double boostOnePlayer = 1.0;        // McDo+.
	double boostAllPlayers = 0.5;       // Zahia.
	bool boostAllIncludesGoalkeeper = true;
	double nerfGoalkeeper = -1.0;       // Suarez.
	double nerfAllPlayers = -0.5;       // Cheat Code (joueurs de champ).

	// Arret MPG : gardien a 8 ou plus. L'article parle d'un but reel annule, mais les
	// matchs termines de l'API gardent tous les buts reels : seul un but MPG est annule.
	double keeperSaveRating = 8.0;
	int maxKeeperSaves = 1;
	bool keeperSaveCancelsRealGoal = false;

	double mpgGoalMinimumRating = 5.0;
	double firstLineMalus = 1.0;        // Apres la premiere ligne franchie.
	double nextLineMalus = 0.5;         // Apres chaque ligne suivante.

	int rotaldosPerOwnGoal = 3;
	int maxRotaldoOwnGoals = 3;

	int maxTacticalSubs = 5;          // Limite MPG (jamais plus de 5 dans les compos observees).
	int liveSubsAllowedAgainstTontonPat = 2;    // Remplacements live pris en compte face au Tonton Pat'.
	double positionStepPenalty = 1.0;   // Remplacant d'un poste inferieur : -1 par poste saute.

	// Valise : annule le but du joueur vise (bonusTarget, removeGoal.playerId dans l'API).
	// Sans cible connue : premier but MPG de la compo, sinon premier but reel.
	bool valiseCancelsMpgGoalFirst = true;
	};

class WMPGMatchEngine
	{
	public:
		explicit WMPGMatchEngine(WMPGMatchRules rules = {}) : m_rules(rules) {}

		const WMPGMatchRules& GetRules() const { return m_rules; }
		void SetRules(const WMPGMatchRules& rules) { m_rules = rules; }

		// withEvents = false : pas de texte (simulation, beaucoup plus rapide).
		WMPGMatchResult Play(const WMPGMatch& match, bool withEvents = true) const;

	private:
		WMPGMatchRules m_rules;
	};
