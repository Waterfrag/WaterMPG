#pragma once

// Analyse de ligue : projection du reste de la saison pour tous les coachs.
//
// Pour chaque journee restante de la saison reguliere, la preparation de match complete (optimiseur de
// compo) est lancee pour chaque coach contre son adversaire reel, avec son stock de bonus (diminue des
// bonus recommandes aux journees precedentes). Puis des saisons completes sont simulees avec ces compos :
// memes prestations de joueurs pour tous les matchs d'un tirage, playoffs eventuels (compos heuristiques). On en tire le classement
// previsionnel, les resultats probables de chaque affiche et la force de chaque coach
// (points par match contre chacun des autres, independamment du calendrier).

#include "WMPGMatchDay.h"
#include "WMPGMercatoData.h"

#include <algorithm>
#include <atomic>
#include <map>
#include <optional>
#include <string>
#include <vector>

// Compos de la preparation de match : [journee de ligue][coach].
using WMPGLeagueLineups = std::map<int, std::map<std::string, WMPGLineupIds>>;

// Bonus de notre equipe a garder pour les playoffs, choisis sur les chances de titre : des saisons completes sont
// simulees en gardant chaque combinaison (un bonus par tour au plus), le reste etant joue comme prevu.
struct WMPGPlayoffBonusPlan
	{
	struct Option
		{
		std::map<WMPGBonus, int> keep;     // Bonus gardes, y compris ceux qu'aucune journee reguliere ne merite.
		int extra = 0;                     // Dont bonus retires des journees regulieres ou ils etaient prevus.
		double points = 0.0;               // Points attendus a la fin de la saison reguliere.
		double playoffs = 0.0;             // P(qualifie).
		double champion = 0.0;             // P(champion), rivaux sans reserve.
		double championRivalsKeep = 0.0;   // P(champion) si chaque rival garde aussi ses derniers bonus.
		// Les rivaux feront l'un ou l'autre : moyenne des deux cas.
		double Value() const { return 0.5 * (champion + championRivalsKeep); }
		};
	bool valid = false;
	std::vector<Option> options;           // Meilleure combinaison pour 0, 1, 2... bonus retires de la saison reguliere.
	std::vector<Option> tried;             // Toutes les combinaisons simulees ; la premiere ne retire rien de la saison reguliere.
	std::size_t chosen = 0;
	int draws = 0;
	std::optional<std::size_t> manual;     // Choix de l'utilisateur (indice dans tried), prioritaire sur chosen.
	const Option& Chosen() const { return manual ? tried[*manual] : options[chosen]; }
	const Option& Recommended() const { return options[chosen]; }

	// Applique le choix de l'utilisateur (nullptr : celui du calcul). Il est ramene aux bonus encore en stock, plus ceux
	// qu'aucune journee reguliere ne merite. Sans combinaison correspondante : choix du calcul (manual vide).
	void ApplyChoice(const std::map<WMPGBonus, int>* keep)
		{
		manual.reset();
		if (!valid || !keep || tried.empty()) return;
		std::map<WMPGBonus, int> target = tried.front().keep;
		for (const auto& [bonus, quantity] : *keep)
			{
			int available = 0;
			for (const Option& option : tried)
				if (const auto it = option.keep.find(bonus); it != option.keep.end()) available = (std::max)(available, it->second);
			if (const int kept = (std::min)(quantity, available); kept > 0) target[bonus] = (std::max)(target[bonus], kept);
			}
		for (std::size_t i = 0; i < tried.size() && !manual; ++i)
			if (tried[i].keep == target) manual = i;
		}
	};

// Plus petite reserve justifiee : chaque bonus garde en plus doit rapporter au moins minGain (probabilite de titre).
inline std::size_t WMPGChoosePlayoffOption(const std::vector<WMPGPlayoffBonusPlan::Option>& options, double minGain)
	{
	std::size_t chosen = 0;
	for (std::size_t i = 1; i < options.size(); ++i)
		if (options[i].Value() > options[chosen].Value() + minGain * (options[i].extra - options[chosen].extra))
			chosen = i;
	return chosen;
	}

// "Zahia, Suarez" ("aucun" si vide), phrase de conclusion, et une ligne par option comparee.
std::string WMPGBonusListText(const std::map<WMPGBonus, int>& bonuses);
std::string WMPGPlayoffBonusSummary(const WMPGPlayoffBonusPlan& plan);
std::string WMPGPlayoffBonusDetails(const WMPGPlayoffBonusPlan& plan);

struct WMPGLeagueAnalysisInput
	{
	const WMPGMercatoDataSet& dataSet;
	const WMPGMatchDay& day;
	const std::atomic<bool>* cancelRequested = nullptr;
	int draws = 1000;                  // Saisons simulees.
	bool strength = true;              // Points par match contre chacun des autres coachs (plus lent).
	int threads = 0;                   // 0 : nombre de coeurs.
	std::atomic<int>* progress = nullptr;        // Etapes terminees : compos optimisees puis journees simulees (affichage).
	std::atomic<int>* progressTotal = nullptr;   // Nombre total d'etapes (augmente a chaque phase du calcul).
	const WMPGPlayoffBonusPlan* playoffPlan = nullptr;   // Deja calcule pour ces donnees (nullptr : AnalyzeLeague le calcule).
	const std::map<WMPGBonus, int>* playoffChoice = nullptr;   // Bonus que l'utilisateur veut garder (nullptr : choix du calcul).
	std::vector<WMPGBonus> playoffBonusOrder;    // SimulateLeague : ordre d'utilisation en playoffs (vide : ordre de l'enumeration).
	};

struct WMPGLeagueAnalysis
	{
	bool valid = false;
	std::vector<std::string> messages;
	int draws = 0;
	int firstSimulatedGameweek = 0;    // Premiere journee MPG simulee.
	int regularGameweeks = 0;
	int totalGameweeks = 0;            // Playoffs compris.
	int playoffRounds = 0;
	double seconds = 0.0;
	WMPGPlayoffBonusPlan playoffPlan;  // Bonus que notre equipe garde pour les playoffs.

	struct Team
		{
		std::string id, name;
		// Classement actuel (matchs termines).
		int points = 0, played = 0, wins = 0, draws = 0, losses = 0, goalsFor = 0, goalsAgainst = 0;
		// Force : points par match attendus contre chacun des autres coachs (journees restantes, sans bonus).
		double strengthPoints = 0.0, strengthGoalsFor = 0.0, strengthGoalsAgainst = 0.0;
		// Calendrier restant (bonus compris) : points par match attendus et matchs simules.
		double schedulePoints = 0.0;
		int remainingMatches = 0;
		// Fin de saison reguliere.
		double expectedPoints = 0.0, expectedDifference = 0.0, expectedRank = 0.0;
		std::vector<double> rankShare;     // P(rang = k + 1), egalites departagees au hasard.
		double first = 0.0;                // P(premier de la saison reguliere), egalites partagees.
		double playoffs = 0.0;             // P(qualifie pour les playoffs).
		double champion = 0.0;             // P(vainqueur des playoffs) ; sans playoffs = first.
		};
	std::vector<Team> teams;

	struct Fixture
		{
		int gameweek = 0, realGameweek = 0;
		std::string home, away;
		bool played = false;
		int homeScore = -1, awayScore = -1;              // Score reel si joue.
		double homeWin = 0.0, draw = 0.0, awayWin = 0.0;
		double homeGoals = 0.0, awayGoals = 0.0;
		int likelyHome = 0, likelyAway = 0;
		double likelyShare = 0.0;                         // Frequence du score le plus probable.
		};
	std::vector<Fixture> fixtures;     // Saison reguliere, journees jouees comprises.

	struct Lineup
		{
		int gameweek = 0;
		std::string teamId;
		WMPGLineupIds lineup;
		double expectedRating = 0.0;   // Somme des notes attendues des titulaires (presence comprise).
		bool optimized = false;        // Compo de la preparation de match complete (sinon heuristique : optimisation impossible).
		};
	std::vector<Lineup> lineups;       // Compo estimee de chaque coach pour chaque journee simulee de saison reguliere.

	const Team* FindTeam(const std::string& id) const
		{
		for (const Team& team : teams) if (team.id == id) return &team;
		return nullptr;
		}
	};
