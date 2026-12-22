#pragma once

// Moteur de match MPG : a partir des feuilles de match et des notes reelles,
// determine la composition finale (remplacements), les notes finales (bonus),
// les buts reels comptes, les buts MPG et le score.
//
// Regles : article officiel "MPG : Toutes les regles a connaitre" (ligue1.com,
// 2026), completees et verifiees sur les matchs termines de l'API (voir
// --matchtest : 72 scores officiels sur 72). Les points non precises par les
// regles sont des options de WMPGMatchRules. NE PAS modifier ces regles sans
// les revalider avec --matchtest.
//
// Ordre d'application (WMPGMatchEngine::Play) :
//   1. Bonus effectifs : Miroir (retourne le bonus adverse ; McDo+ adverse perdu,
//      4-2-4 adverse conserve ; deux Miroirs s'annulent).
//   2. Compo finale de chaque equipe :
//      a. titulaires ayant une note (ou en attente de leur match) ;
//      b. ligue a remplacements live : seuls les remplacements live du coach
//         s'appliquent (au plus 2 face a un Tonton Pat'), un titulaire absent non
//         remplace devient un Rotaldo ; pas de remplacement auto ni tactique ;
//      c. sinon, titulaire absent : remplacant tactique prevu pour lui, puis banc
//         du meme poste, puis des postes inferieurs (-1 par poste), sinon Rotaldo ;
//         un remplacant du bon poste encore en attente bloque la recherche ;
//      d. remplacements tactiques (note du titulaire < seuil), 5 au plus, sauf
//         Tonton Pat' adverse ; si le remplacant n'a pas joue le titulaire reste.
//   3. Bonus de note : defense a 4 / 5 (titulaires defenseurs d'origine),
//      capitaine +0,5 (pas le gardien, pas cumule avec McDo+ sur lui), McDo+,
//      Zahia, Suarez, Cheat Code ; moyenne d'equipe.
//   4. Moyenne de chaque ligne (joueurs en attente exclus).
//   5. Buts : buts reels et CSC de chaque joueur ; tentative de but MPG pour
//      tout joueur de champ sans but reel et avec une note >= 5 : il doit
//      franchir chaque ligne adverse de son chemin (note > moyenne de la ligne,
//      -1 apres la premiere ligne franchie, -0,5 apres chacune des suivantes).
//      Egalite : le domicile passe toujours, l'exterieur seulement si
//      tieBreak == Attacker (ligue aller simple / tournoi). CSC Rotaldo : 1 par
//      tranche de 3 Rotaldos, 3 au plus.
//   6. Annulations : Arret MPG (gardien adverse >= 8 : annule un but MPG), puis
//      Valise (but du joueur vise : MPG d'abord, sinon reel).
//   7. Score = buts reels + buts MPG + CSC adverses + CSC Rotaldo adverses.

#include "WMPGMatchModel.h"

// Valeurs des regles. Les valeurs par defaut sont celles de MPG (validees par --matchtest) ;
// l'optimiseur en fait varier certaines pour ses diagnostics (explainFormations).
struct WMPGMatchRules
	{
	double rotaldoRating = 2.5;         // Note forfaitaire d'un Rotaldo (poste sans joueur).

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

	double mpgGoalMinimumRating = 5.0;  // Note finale minimum pour tenter un but MPG.
	double firstLineMalus = 1.0;        // Apres la premiere ligne franchie.
	double nextLineMalus = 0.5;         // Apres chaque ligne suivante.

	int rotaldosPerOwnGoal = 3;         // Un CSC par tranche de 3 Rotaldos...
	int maxRotaldoOwnGoals = 3;         // ... dans la limite de 3.

	int maxTacticalSubs = 5;          // Limite MPG (jamais plus de 5 dans les compos observees).
	int liveSubsAllowedAgainstTontonPat = 2;    // Remplacements live pris en compte face au Tonton Pat'.
	double positionStepPenalty = 1.0;   // Remplacant d'un poste inferieur : -1 par poste saute.

	// Valise : annule le but du joueur vise (bonusTarget, removeGoal.playerId dans l'API).
	// Sans cible connue : premier but MPG de la compo, sinon premier but reel.
	bool valiseCancelsMpgGoalFirst = true;
	};

// Sans etat autre que les regles : Play est const et peut etre appele en parallele
// depuis plusieurs threads (chacun avec son propre WMPGMatch).
class WMPGMatchEngine
	{
	public:
		explicit WMPGMatchEngine(WMPGMatchRules rules = {}) : m_rules(rules) {}

		const WMPGMatchRules& GetRules() const { return m_rules; }
		void SetRules(const WMPGMatchRules& rules) { m_rules = rules; }

		// withEvents = false : pas de texte (simulation, beaucoup plus rapide).
		WMPGMatchResult Play(const WMPGMatch& match, bool withEvents = true) const;
		// Meme calcul dans un resultat reutilise d'un match a l'autre (simulation : aucune allocation par match).
		void Play(const WMPGMatch& match, bool withEvents, WMPGMatchResult& result) const;

	private:
		WMPGMatchRules m_rules;
	};
