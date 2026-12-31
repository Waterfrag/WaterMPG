#pragma once

// Optimiseur de compo par simulation (Monte Carlo).
//
// 1. Prevision de chaque joueur des deux effectifs : probabilite d'avoir une
//    note (temps de jeu saison / derniers matchs, statut MPG, club qui joue),
//    note attendue (moyenne ajustee a l'adversaire et au terrain), buts attendus.
// 2. Tirage de N scenarios (notes et buts de tous les joueurs).
// 3. Chaque compo candidate est jouee par le moteur de match MPG sur les memes
//    scenarios (nombres aleatoires communs : les ecarts entre compos sont fiables).
//    Candidats : chaque formation, puis echanges titulaire / remplacant, puis
//    chaque bonus disponible.
// 4. Un bonus n'est recommande que si son gain justifie de l'utiliser maintenant
//    compte tenu du stock et des journees restantes.

#include "WMPGLineupOptimizer.h"

#include <map>

class WMPGMonteCarloLineupOptimizer : public WMPGLineupOptimizer
	{
	public:
		WMPGMonteCarloLineupOptimizer();

		std::string GetId() const override { return "montecarlo"; }
		std::string GetName() const override { return "Simulation Monte Carlo"; }
		std::string GetDescription() const override;

		WMPGParameterSet& GetParameters() override { return m_parameters; }

		WMPGLineupPlan Optimize(const WMPGLineupInput& input) const override;
		bool SimulatesLeague() const override { return true; }
		WMPGLeagueAnalysis SimulateLeague(const WMPGLeagueAnalysisInput& input, const WMPGLeagueLineups& lineups) const override;
		PlayoffBonusSettings GetPlayoffBonusSettings() const override;
		bool PredictsLive() const override { return true; }
		std::shared_ptr<const WMPGLiveForecast> PrepareLive(const WMPGLivePredictionInput& input) const override;

	private:
		WMPGParameterSet m_parameters;
	};

// Mesure le cout en points de match d'une paire de titulaires du meme club (--clubtest).
std::string WMPGMeasureSameClubPairs(int scenarios);

// Compo finale d'une equipe MPG sur une journee passee, et celle de son adversaire (--modeltest).
struct WMPGBacktestLineup
	{
	std::string label;                  // Ligue / match, pour le rapport.
	int realGameweek = 0;
	std::vector<std::string> mine;      // Joueurs sur le terrain (hors Rotaldos).
	std::vector<std::string> theirs;
	};

// Backtest des previsions (--modeltest) : pour chaque journee reelle passee a partir de firstGameweek,
// previsions faites avec les seules donnees anterieures (saison tronquee), comparees au reel :
// score des matchs reels, probabilite de jouer, note, buts ; puis sur les compos MPG fournies.
// Necessite le detail match par match des joueurs (loadPlayerDetails).
// Saison tronquee : ce qu'on savait avant la journee reelle 'gameweek' (resultats, detail et totaux des joueurs
// avec detail complet, bilans des clubs ; statuts MPG remis a "disponible").
WMPGMercatoDataSet WMPGTruncateSeason(const WMPGMercatoDataSet& source, int gameweek);

// lastGameweek <= 0 : jusqu'a la derniere journee jouee. overrides : parametres de l'optimiseur de compo
// remplaces (id -> valeur). summaryOnly : une seule ligne de resume (comparaison de jeux de parametres).
std::string WMPGRunModelBacktest(const WMPGMercatoDataSet& dataSet, const std::vector<WMPGBacktestLineup>& lineups, int firstGameweek, int lastGameweek = 0,
	const std::map<std::string, double>& overrides = {}, bool summaryOnly = false, const std::string& label = {});
