// Optimiseur de compo Monte Carlo (voir WMPGMonteCarloLineupOptimizer.h).
//
// Organisation du fichier :
//   - Settings / ReadSettings : parametres de l'optimiseur (defauts calibres par backtest) ;
//   - Forecaster : prevision de chaque joueur (P(jouer), note, buts) et score attendu des matchs reels ;
//   - LineupBuilder : construction d'une feuille (titulaires, banc, capitaine, remplacements tactiques) ;
//   - Simulator : tirage des scenarios et evaluation d'une feuille par le moteur de match ;
//   - WMPGMonteCarloLineupOptimizer::Optimize : recherche (formations, echanges, capitaine, bonus) ;
//   - outils de mesure : --clubtest (WMPGMeasureSameClubPairs) et --modeltest (WMPGRunModelBacktest).
//
// Les matchs et les RNG sont locaux. Seules les pages immuables sont partagees via le magasin synchronise.

#include "WMPGMonteCarloLineupOptimizer.h"

#include "WMPGMatchEngine.h"
#include "WMPGClubEloSource.h"
#include "WMPGCorrections.h"

#include "WMPGScenarioBank.h"
#include <fstream>
#include <future>
#include <mutex>
#include <memory>
#include <cstdint>
#include <type_traits>
#include <algorithm>
#include <array>
#include <cctype>
#include <cstdlib>
#include <chrono>
#include <condition_variable>
#include <cmath>
#include <cstdio>
#include <map>
#include <numeric>
#include <thread>
#include <tuple>
#include <random>
#include <set>
#include <sstream>
#include <string>

#include "ThirdParty/sqlite3.h"
#include "ThirdParty/lz4.h"
#include "WMPGScenarioStore.inl"

const WMPGLineupForecast* WMPGLineupPlan::FindForecast(const std::string& id) const
	{
	for (const WMPGLineupForecast& forecast : forecasts)
		if (forecast.id == id)
			return &forecast;
	return nullptr;
	}

namespace
	{
	constexpr int LINE_COUNT = 4;

	int Line(WMPGPlayerPosition position) { return static_cast<int>(position); }

	double CeilHalf(double value) { return std::ceil(value * 2.0) / 2.0; }
	double RoundHalf(double value) { return std::round(value * 2.0) / 2.0; }

	// Copie des parametres (lus une fois par Optimize). Les valeurs ci-dessous doivent rester
	// identiques aux defauts declares dans le constructeur : elles servent telles quelles a --clubtest.
	// Signification de chaque parametre : textes d'aide du constructeur.
	struct Universe;
	struct Settings
		{
		const Universe* universe = nullptr;
		bool useBank = true;
		int environment = 0;
		int simulations = 2000;
		int firstScenario = 0;            // Decalage dans la banque de scenarios (0 : debut du lot).
		int seed = 1;
		unsigned latentSeed = 1;
		bool uncertainty = false, mixOpponent = true;
		bool suspensionsServed = false;   // Voir WMPGLineupInput.
		int decision = 0, seasonDraws = 1000;
		double stress = 0.5;
		bool robustness = false;
		// Hypotheses perturbees : necessaires au choix par regret, sinon seulement affichees (a la demande).
		bool Robustness() const { return stress > 0 && (robustness || decision == 1); }

		int recentMatches = 3;
		double previousSeasonMatches = 6.0;
		bool statusHistory = true;
		double ratingShrinkMatches = 6.0;
		double goalShrinkMatches = 8.0;
		std::array<double, 4> goalPrior = { 0.0, 0.035, 0.10, 0.18 };
		double recentPlayWeight = 0.4;
		double uncertainFactor = 0.6;
		double unknownPlayProbability = 0.3;
		double maxPlayProbability = 1.0;

		double defaultRating = 5.0;
		double recentRatingWeight = 0.15;
		double defaultDeviation = 1.0;
		double deviationPriorMatches = 10.0;
		double lowStartFactor = 1.0;
		double fullStartMatches = 5.0;
		double clubShrinkMatches = 30.0;
		double eloScale = 0.16;           // Ecart de log-buts par 100 points Elo (0 = sans ClubElo).
		double eloShrinkMatches = 50.0;
		std::array<double, 4> concededSensitivity = { 0.75, 0.52, 0.26, 0.16 };
		std::array<double, 4> scoredSensitivity = { 0.15, 0.25, 0.25, 0.22 };
		std::array<double, 4> luckRemoval = { 1.0, 1.0, 1.0, 1.0 };
		bool linePrior = true;
		double residualFactor = 0.8;
		double opponentKeeperMargin = 0.5;
		double ratingPerGoal = 1.25;
		double homeGoalFactor = 1.05;
		double awayGoalFactor = 0.95;

		double replacementRating = 4.5;
		double subMargin = 0.0;
		int maxTacticalSubs = 5;
		double minSubPlayProbability = 0.5;
		int searchPasses = 3;
		int alternativesPerSlot = 0;
		double searchMinGain = 0.01;
		double demotionMinGain = 0.03;

		double bonusMinGain = 0.1;
		int bonusFutureSimulations = 500;
		double bonusFutureFactor = 0.85;
		};

	const char* const LINE_KEYS[] = { "G", "D", "M", "A" };

	Settings ReadSettings(const WMPGParameterSet& p)
		{
		Settings s;
		s.simulations = p.GetInt("simulations");
		
		s.seed = p.GetInt("seed");
		s.latentSeed = static_cast<unsigned>(s.seed);
		s.uncertainty = p.GetBool("uncertainty");
		s.mixOpponent = p.GetBool("mixOpponent");
		s.decision = p.GetInt("decision");
		s.seasonDraws = p.GetInt("seasonDraws");
		s.stress = p.Get("stress");
		s.robustness = p.GetBool("robustness");
		s.recentMatches = p.GetInt("recentMatches");
		s.previousSeasonMatches = p.Get("previousSeasonMatches");
		s.statusHistory = p.GetBool("statusHistory");
		s.ratingShrinkMatches = p.Get("ratingShrinkMatches");
		s.goalShrinkMatches = p.Get("goalShrinkMatches");
		for (int line = 1; line < 4; ++line) s.goalPrior[line] = p.Get(std::string("goalPrior") + LINE_KEYS[line]);
		s.recentPlayWeight = p.Get("recentPlayWeight");
		s.uncertainFactor = p.Get("uncertainFactor");
		s.unknownPlayProbability = p.Get("unknownPlayProbability");
		s.maxPlayProbability = p.Get("maxPlayProbability");
		s.defaultRating = p.Get("defaultRating");
		s.recentRatingWeight = p.Get("recentRatingWeight");
		s.defaultDeviation = p.Get("defaultDeviation");
		s.deviationPriorMatches = p.Get("deviationPriorMatches");
		s.lowStartFactor = p.Get("lowStartFactor");
		s.fullStartMatches = p.Get("fullStartMatches");
		s.clubShrinkMatches = p.Get("clubShrinkMatches");
		s.eloScale = p.Get("eloScale");
		s.eloShrinkMatches = p.Get("eloShrinkMatches");
		s.residualFactor = p.Get("residualFactor");
		s.opponentKeeperMargin = p.Get("opponentKeeperMargin");
		for (int line = 0; line < 4; ++line)
			{
			s.concededSensitivity[line] = p.Get(std::string("conceded") + LINE_KEYS[line]);
			s.scoredSensitivity[line] = p.Get(std::string("scored") + LINE_KEYS[line]);
			s.luckRemoval[line] = p.Get(std::string("luckRemoval") + LINE_KEYS[line]);
			}
		s.linePrior = p.GetBool("linePrior");
		s.ratingPerGoal = p.Get("ratingPerGoal");
		s.homeGoalFactor = p.Get("homeGoalFactor");
		s.awayGoalFactor = p.Get("awayGoalFactor");
		s.replacementRating = p.Get("replacementRating");
		s.subMargin = p.Get("subMargin");
		s.maxTacticalSubs = static_cast<int>(p.Get("maxTacticalSubs"));
		s.minSubPlayProbability = p.Get("minSubPlayProbability");
		s.searchPasses = p.GetInt("searchPasses");
		s.alternativesPerSlot = p.GetInt("alternativesPerSlot");
		s.searchMinGain = p.Get("searchMinGain");
		s.demotionMinGain = p.Get("demotionMinGain");
		s.bonusMinGain = p.Get("bonusMinGain");
		s.bonusFutureSimulations = p.GetInt("bonusFutureSimulations");
		s.bonusFutureFactor = p.Get("bonusFutureFactor");
		return s;
		}

	// --- Previsions ------------------------------------------------------------------

	struct ClubForm
		{
		double goalsFor = 1.3;
		double goalsAgainst = 1.3;
		};

	// Score attendu d'un match reel (buts par equipe).
	struct FixtureForecast
		{
		std::string homeClubId;
		std::string awayClubId;
		double homeGoals = 1.3;
		double awayGoals = 1.3;
		};

	struct ClubOpponent
		{
		std::string clubId;
		bool home = false;
		int fixture = -1;
		};

	// Previsions de la journee day.realGameweek a partir des donnees de la saison :
	//   - force de chaque club (buts marques / encaisses par match : ClubElo corrige par les resultats,
	//     sinon resultats de la saison lisses vers la moyenne) ;
	//   - score attendu de chaque match reel de la journee ;
	//   - prevision de chaque joueur (Forecast).
	class Forecaster
		{
		public:
			Forecaster(const WMPGMercatoDataSet& dataSet, const WMPGMatchDay& day, const Settings& settings)
				: m_settings(settings)
				{
				// Buts marques / encaisses par match de chaque club, d'apres les resultats des matchs
				// reels de la saison (lisses vers la moyenne).
				struct Raw { double goalsFor = 0.0, goalsAgainst = 0.0, matches = 0.0; };
				std::map<std::string, Raw> raws;
				double totalGoals = 0.0, totalMatches = 0.0;

				for (const WMPGFixture& fixture : dataSet.fixtures)
					{
					if (!fixture.IsPlayed()) continue;

					Raw& home = raws[fixture.homeClubId];
					Raw& away = raws[fixture.awayClubId];
					home.goalsFor += *fixture.homeScore; home.goalsAgainst += *fixture.awayScore; home.matches += 1.0;
					away.goalsFor += *fixture.awayScore; away.goalsAgainst += *fixture.homeScore; away.matches += 1.0;
					totalGoals += *fixture.homeScore + *fixture.awayScore;
					totalMatches += 2.0;
					m_results[{ fixture.homeClubId, fixture.gameweek }] = { double(*fixture.homeScore), double(*fixture.awayScore), fixture.awayClubId };
					m_results[{ fixture.awayClubId, fixture.gameweek }] = { double(*fixture.awayScore), double(*fixture.homeScore), fixture.homeClubId };
					}

				// Note moyenne de chaque poste dans le championnat (saison en cours).
				{
				std::array<double, 4> sum = {}, count = {};
				// Stabiliser les additions flottantes si le fournisseur reordonne les joueurs.
				std::vector<const WMPGPlayerProfile*> ordered;
				ordered.reserve(dataSet.players.size());
				for(const auto& p:dataSet.players) ordered.push_back(&p);
				if(settings.useBank)
					std::sort(ordered.begin(),ordered.end(),[](auto* a,auto* b){return a->id<b->id;});
				for(const auto* p:ordered)
					if(p->currentSeason.averageRating && p->currentSeason.matchesPlayed>0)
						{
						sum[Line(p->position)]+=*p->currentSeason.averageRating*p->currentSeason.matchesPlayed;
						count[Line(p->position)]+=p->currentSeason.matchesPlayed;
						}
				for (int line = 0; line < 4; ++line)
					m_linePrior[line] = count[line] >= 20.0 ? sum[line] / count[line] : settings.defaultRating;
				}

				// Buts par equipe et par match dans le championnat (1,3 sans match joue ; une moyenne nulle,
				// tous les matchs a 0-0, rendrait les scores attendus indefinis : 1,3 aussi).
				m_averageGoals = totalMatches > 0.0 && totalGoals > 0.0 ? totalGoals / totalMatches : 1.3;

				// Force des clubs : ClubElo si disponible, sinon resultats de la saison lisses (clubShrinkMatches
				// matchs fictifs a la moyenne du championnat).
				if (!BuildEloForms(dataSet, settings))
					for (const auto& [id, raw] : raws)
						{
						const double k = settings.clubShrinkMatches;
						m_forms[id] = { (raw.goalsFor + k * m_averageGoals) / (raw.matches + k), (raw.goalsAgainst + k * m_averageGoals) / (raw.matches + k) };
						}

				for (const WMPGFixture& fixture : dataSet.fixtures)
					if (!fixture.IsPlayed())
						{
						m_unplayed.insert({ fixture.homeClubId, fixture.gameweek });
						m_unplayed.insert({ fixture.awayClubId, fixture.gameweek });
						}

				// Score attendu de chaque match reel de la journee (modele multiplicatif) :
				//   buts domicile = attaque(dom) x defense(ext) / moyenne x homeGoalFactor, et symetriquement.
				for (const WMPGFixture& fixture : dataSet.fixtures)
					if (fixture.gameweek == day.realGameweek)
						{
						const ClubForm home = Form(fixture.homeClubId);
						const ClubForm away = Form(fixture.awayClubId);

						FixtureForecast forecast;
						forecast.homeClubId = fixture.homeClubId;
						forecast.awayClubId = fixture.awayClubId;
						forecast.homeGoals = home.goalsFor * away.goalsAgainst / m_averageGoals * settings.homeGoalFactor;
						forecast.awayGoals = away.goalsFor * home.goalsAgainst / m_averageGoals * settings.awayGoalFactor;

						const int index = static_cast<int>(m_fixtures.size());
						m_fixtures.push_back(forecast);
						m_opponents[fixture.homeClubId] = { fixture.awayClubId, true, index };
						m_opponents[fixture.awayClubId] = { fixture.homeClubId, false, index };
						}
				}

			bool HasFixtures() const { return !m_opponents.empty(); }
			const std::vector<FixtureForecast>& GetFixtures() const { return m_fixtures; }

			// Prevision d'un joueur, en trois parties :
			//   1. P(avoir une note) : taux de matchs joues (saison lissee par la saison precedente, puis
			//      melangee avec les derniers matchs), plafonnee, multipliee par le facteur de statut MPG ;
			//   2. note attendue : moyenne saison (+ saison precedente) sans la chance du club, lissee vers
			//      la moyenne du poste, melangee avec la forme recente, decalee selon le score attendu du match ;
			//   3. buts attendus : rythme lisse vers une valeur typique du poste, ajuste a l'adversaire.
			WMPGLineupForecast Forecast(const WMPGPlayerProfile& player) const
				{
				WMPGLineupForecast forecast;
				forecast.id = player.id;
				forecast.name = player.GetDisplayName();
				forecast.clubId = player.clubId;
				forecast.position = player.position;
				forecast.availability = player.availability;

				// Affiches inconnues : tous les clubs sont supposes jouer (sans contexte de match).
				const auto opponent = m_opponents.find(player.clubId);
				const bool plays = opponent != m_opponents.end() || m_opponents.empty();
				if (opponent != m_opponents.end())
					{
					forecast.opponentClubId = opponent->second.clubId;
					forecast.home = opponent->second.home;
					forecast.fixture = opponent->second.fixture;
					}

				WMPGLineupForecast::Breakdown& detail = forecast.breakdown;
				detail.clubPlays = plays;

				// Temps de jeu : saison en cours lissee par la saison precedente, qui compte pour
				// previousSeasonMatches matchs (evite qu'un carton rouge sur 6 matchs fasse tout basculer).
				const WMPGPlayerSeasonStats& current = player.currentSeason;

				// Matchs termines (la journee en cours peut figurer sans note).
				std::vector<WMPGPlayerMatchStats> allMatches;
				for (const WMPGPlayerMatchStats& entry : current.matches)
					if (!m_unplayed.count({ player.clubId, entry.gameweek }))
						allMatches.push_back(entry);

				// Absence d'un match : raison MPG du match (4 blesse, 5 suspendu), sinon (statusHistory) statut publie
				// avant la journee (2 blesse, 3 suspendu) s'il n'a pas joue. 0 : disponible.
				const auto absence = [&](const WMPGPlayerSeasonStats& season, int gameweek, const WMPGPlayerMatchStats* entry)
					{
					if (entry && entry->Unavailable()) return entry->absenceStatus;
					if (!m_settings.statusHistory || (entry && entry->played)) return 0;
					const int status = season.StatusAt(gameweek);
					return status == 2 ? 4 : status == 3 ? 5 : 0;
					};

				// Matchs ou il etait disponible : les matchs manques sur blessure ou suspension ne comptent pas.
				std::vector<WMPGPlayerMatchStats> matches;
				for (const WMPGPlayerMatchStats& entry : allMatches)
					{
					if (const int status = absence(current, entry.gameweek, &entry))
						{
						(status == 4 ? detail.injuredMatches : detail.suspendedMatches)++;
						continue;
						}
					matches.push_back(entry);
					}

				// Sans detail complet, journees jouees par le club hors des derniers matchs connus : statuts publies seulement.
				if (m_settings.statusHistory && !current.matchesComplete)
					for (const auto& [gameweek, status] : current.statusHistory)
						if (!m_unplayed.count({ player.clubId, gameweek })
							&& std::none_of(allMatches.begin(), allMatches.end(), [&](const WMPGPlayerMatchStats& entry) { return entry.gameweek == gameweek; }))
							if (const int reason = absence(current, gameweek, nullptr))
								(reason == 4 ? detail.injuredMatches : detail.suspendedMatches)++;

				// Absences en cours (affichage) : derniers matchs manques d'affilee.
				for (auto it = allMatches.rbegin(); it != allMatches.rend(); ++it)
					{
					const int status = absence(current, it->gameweek, &*it);
					if (status == 0) break;
					detail.trailingAbsences++;
					detail.trailingAbsenceStatus = status;
					}

				int seasonPlayed = current.matchesPlayed;
				int seasonMatches = current.clubMatches;

				if (current.matchesComplete)
					{
					// Detail complet : matchs avec une note MPG sur les matchs ou il etait disponible.
					detail.detailed = true;
					seasonMatches = static_cast<int>(matches.size());
					seasonPlayed = static_cast<int>(std::count_if(matches.begin(), matches.end(), [](const WMPGPlayerMatchStats& entry) { return entry.rating.has_value(); }));
					}
				else
					seasonMatches = std::max(seasonPlayed, seasonMatches - detail.injuredMatches - detail.suspendedMatches);

				detail.seasonPlayed = seasonPlayed;
				detail.seasonClubMatches = seasonMatches;

				double previousRate = -1.0;
				if (player.previousSeason && player.previousSeason->clubMatches > 0)
					{
					const WMPGPlayerSeasonStats& previous = *player.previousSeason;
					detail.previousPlayed = previous.matchesPlayed;
					detail.previousClubMatches = previous.clubMatches;

					// Journees manquees sur blessure / suspension (raisons des matchs, statuts publies) retirees des matchs du club.
					if (m_settings.statusHistory)
						{
						std::set<int> unavailable;
						for (const WMPGPlayerMatchStats& entry : previous.matches)
							if (absence(previous, entry.gameweek, &entry)) unavailable.insert(entry.gameweek);
						for (const auto& [gameweek, status] : previous.statusHistory)
							{
							const auto entry = std::find_if(previous.matches.begin(), previous.matches.end(), [&](const WMPGPlayerMatchStats& match) { return match.gameweek == gameweek; });
							if (absence(previous, gameweek, entry != previous.matches.end() ? &*entry : nullptr)) unavailable.insert(gameweek);
							}
						detail.previousUnavailable = static_cast<int>(unavailable.size());
						detail.previousClubMatches = std::max(detail.previousPlayed, detail.previousClubMatches - detail.previousUnavailable);
						}
					if (detail.previousClubMatches > 0)
						previousRate = std::clamp(static_cast<double>(detail.previousPlayed) / detail.previousClubMatches, 0.0, 1.0);
					}

				// Taux de la saison : (joues + k x taux precedent) / (matchs + k), k = previousSeasonMatches.
				double play = m_settings.unknownPlayProbability;
				if (seasonMatches > 0 && previousRate >= 0.0)
					play = (seasonPlayed + m_settings.previousSeasonMatches * previousRate) / (seasonMatches + m_settings.previousSeasonMatches);
				else if (seasonMatches > 0)
					play = static_cast<double>(seasonPlayed) / seasonMatches;
				else if (previousRate >= 0.0)
					play = previousRate;
				play = std::clamp(play, 0.0, 1.0);
				detail.seasonPlayRate = play;

				// Derniers matchs (ou il etait disponible) : part recentPlayWeight du taux de jeu.
				std::vector<double> recentRatings;
				const int recentCount = std::min<int>(m_settings.recentMatches, static_cast<int>(matches.size()));
				int recentPlayed = 0;

				for (int i = static_cast<int>(matches.size()) - recentCount; i < static_cast<int>(matches.size()); ++i)
					if (matches[i].rating)
						{
						recentPlayed++;
						recentRatings.push_back(*matches[i].rating);
						}

				detail.recentPlayed = recentPlayed;
				detail.recentCount = recentCount;

				if (recentCount > 0)
					play = (1.0 - m_settings.recentPlayWeight) * play + m_settings.recentPlayWeight * recentPlayed / recentCount;

				// Meme un titulaire indiscutable manque des matchs sans statut prealable (blessure de la veille, rotation...).
				play = std::min(play, m_settings.maxPlayProbability);

				switch (player.availability)
					{
					case WMPGPlayerAvailability::Injured:
					case WMPGPlayerAvailability::Absent:
						detail.statusFactor = 0.0;
						break;
					case WMPGPlayerAvailability::Suspended:
						detail.statusFactor = m_settings.suspensionsServed ? 1.0 : 0.0;
						break;
					case WMPGPlayerAvailability::Uncertain:
						detail.statusFactor = m_settings.uncertainFactor;
						break;
					default:
						break;
					}

				forecast.playProbability = plays ? play * detail.statusFactor : 0.0;
				// Diagnostic post mortem ("oracle") : probabilite imposee.
				if (player.forcedPlayProbability) forecast.playProbability = plays ? *player.forcedPlayProbability : 0.0;

				// Note et buts : saison en cours + saison precedente (comptee pour previousSeasonMatches
				// matchs au plus), lisses vers une valeur typique du poste tant que l'echantillon est petit
				// (2 buts en 3 entrees en jeu ne font pas un buteur a 0,7 but par match).
				const WMPGPlayerSeasonStats* previous = player.previousSeason ? &*player.previousSeason : nullptr;
				const double currentSample = current.matchesPlayed;
				const double previousSample = previous ? previous->matchesPlayed : 0.0;
				const double previousWeight = previousSample > 0.0 ? std::min(previousSample, m_settings.previousSeasonMatches) / previousSample : 0.0;

				double ratingSum = 0.0, ratingSample = 0.0;
				if (current.averageRating && currentSample > 0.0) { ratingSum += *current.averageRating * currentSample; ratingSample += currentSample; }
				if (previous && previous->averageRating && previousSample > 0.0) { ratingSum += *previous->averageRating * previousSample * previousWeight; ratingSample += previousSample * previousWeight; }
				// Chance du club retiree (saison en cours) : un gardien dont la defense a peu encaisse a une moyenne
				// gonflee par des buts evites qui ne se repetent pas.
				const int ratingLine = Line(player.position);
				const double luckWeight = m_settings.luckRemoval[ratingLine];
				std::map<int, double> luckByGameweek;
				if (luckWeight > 0.0 && current.averageRating && currentSample > 0.0)
					{
					double luckSum = 0.0;
					int luckCount = 0;
					for (const WMPGPlayerMatchStats& entry : matches)
						if (entry.rating)
							{
							const double luck = LuckEffect(entry, ratingLine);
							luckByGameweek[entry.gameweek] = luck;
							luckSum += luck;
							luckCount++;
							}
					// Chance connue sur les seuls matchs du detail : chacun corrige sa propre note, les autres
					// matchs de la saison restent sans correction (pas d'extrapolation de 2 ou 3 matchs a toute la saison).
					if (luckCount > 0)
						ratingSum -= luckWeight * luckSum / luckCount * std::min(static_cast<double>(luckCount), currentSample);
					}
				// Lissage bayesien : (somme + k x a priori) / (echantillon + k). Sans echantillon ni lissage
				// (k = 0), l'a priori seul (evite 0 / 0).
				const double prior = m_settings.linePrior ? m_linePrior[ratingLine] : m_settings.defaultRating;
				const double ratingWeight = ratingSample + m_settings.ratingShrinkMatches;
				double mean = ratingWeight > 0.0 ? (ratingSum + m_settings.ratingShrinkMatches * prior) / ratingWeight : prior;

				const double goalSum = current.goals + (previous ? previous->goals * previousWeight : 0.0);
				const double goalSample = currentSample + previousSample * previousWeight;
				const double goalPrior = m_settings.goalPrior[Line(player.position)];
				const double goalWeight = goalSample + m_settings.goalShrinkMatches;
				double goalRate = goalWeight > 0.0 ? (goalSum + m_settings.goalShrinkMatches * goalPrior) / goalWeight : goalPrior;

				// Peu de titularisations : note revue a la baisse (une note d'entree en jeu ou un petit echantillon
				// est moins fiable), sans toucher a la dispersion.
				const double starts = current.matchesStarted + (previous ? previous->matchesStarted * previousWeight : 0.0);
				const double startConfidence = m_settings.fullStartMatches > 0.0 ? std::clamp(starts / m_settings.fullStartMatches, 0.0, 1.0) : 1.0;
				mean *= m_settings.lowStartFactor + (1.0 - m_settings.lowStartFactor) * startConfidence;

				detail.seasonRating = mean;
				detail.ratingSample = ratingSample;
				detail.goalsObserved = goalSum;
				detail.goalSample = goalSample;

				// Dispersion : notes de toute la saison, tirees vers la dispersion par defaut (variance lissee) :
				//   sigma^2 = (k x defaultDeviation^2 + somme des carres des ecarts) / (k + n - 1), k = deviationPriorMatches.
				double deviation = m_settings.defaultDeviation;
				{
				std::vector<double> seasonRatings;
				for (const WMPGPlayerMatchStats& entry : matches) if (entry.rating) seasonRatings.push_back(*entry.rating);
				if (seasonRatings.size() >= 2)
					{
					double seasonMean = 0.0;
					for (double rating : seasonRatings) seasonMean += rating;
					seasonMean /= seasonRatings.size();
					double squares = 0.0;
					for (double rating : seasonRatings) squares += (rating - seasonMean) * (rating - seasonMean);
					const double freedom = static_cast<double>(seasonRatings.size() - 1);
					const double prior = m_settings.deviationPriorMatches;
					deviation = std::sqrt((prior * deviation * deviation + squares) / (prior + freedom));
					}
				}

				// Forme : moyenne des derniers matchs notes (chance du club retiree aussi), poids recentRatingWeight.
				if (!recentRatings.empty())
					{
					double sum = 0.0;
					for (double rating : recentRatings) sum += rating;
					double recentMean = sum / recentRatings.size();
					if (!luckByGameweek.empty())
						{
						double luck = 0.0;
						int count = 0;
						for (int i = static_cast<int>(matches.size()) - recentCount; i < static_cast<int>(matches.size()); ++i)
							if (matches[i].rating)
								if (const auto found = luckByGameweek.find(matches[i].gameweek); found != luckByGameweek.end()) { luck += found->second; count++; }
						if (count > 0) recentMean -= luckWeight * luck / count;
						}
					detail.recentRating = recentMean;
					mean = (1.0 - m_settings.recentRatingWeight) * mean + m_settings.recentRatingWeight * recentMean;
					}

				if (player.position == WMPGPlayerPosition::Goalkeeper) goalRate = 0.0;

				// Score attendu du match : la note moyenne du joueur correspond aux buts que son club
				// marque et encaisse d'habitude ; on la decale selon l'ecart avec ce match :
				//   ajustement = s_enc x (encaisses habituels - encaisses attendus) + s_marq x (marques attendus - marques habituels).
				// baseRating (hors match) sert a la simulation, qui tire le score du match et applique le meme
				// decalage scenario par scenario. Buts du joueur : multiplies par (buts attendus du club / habituels),
				// borne a [0,4 ; 2,5].
				const int line = Line(player.position);
				forecast.baseRating = mean;
				forecast.concededSensitivity = m_settings.concededSensitivity[line];
				forecast.scoredSensitivity = m_settings.scoredSensitivity[line];

				if (forecast.fixture >= 0)
					{
					const FixtureForecast& fixture = m_fixtures[forecast.fixture];
					const ClubForm club = Form(player.clubId);

					forecast.clubGoalsFor = club.goalsFor;
					forecast.clubGoalsAgainst = club.goalsAgainst;
					forecast.expectedGoalsFor = forecast.home ? fixture.homeGoals : fixture.awayGoals;
					forecast.expectedGoalsAgainst = forecast.home ? fixture.awayGoals : fixture.homeGoals;

					detail.opponentAdjustment = forecast.concededSensitivity * (club.goalsAgainst - forecast.expectedGoalsAgainst)
						+ forecast.scoredSensitivity * (forecast.expectedGoalsFor - club.goalsFor);
					mean += detail.opponentAdjustment;

					if (club.goalsFor > 0.0)
						goalRate *= std::clamp(forecast.expectedGoalsFor / club.goalsFor, 0.4, 2.5);
					}

				// residualDeviation : part individuelle de la dispersion (le reste vient du score du match simule).
				forecast.meanRating = std::clamp(mean, 2.0, 9.0);
				forecast.ratingDeviation = deviation;
				forecast.residualDeviation = deviation * m_settings.residualFactor;
				forecast.goalRate = goalRate;
				forecast.replacementRating = forecast.playProbability > 0.0 ? m_settings.replacementRating : 0.0;
				return forecast;
				}

		private:
			// Force des clubs a priori d'apres ClubElo (attaque exp(+s.d), defense exp(-s.d), d = ecart a l'Elo
			// moyen du championnat / 100), corrigee par le rapport buts reels / buts attendus face aux adversaires
			// rencontres. Faux (rien n'est calcule) si moins de la moitie des clubs ont une note.
			bool BuildEloForms(const WMPGMercatoDataSet& dataSet, const Settings& settings)
				{
				if (settings.eloScale <= 0.0) return false;

				std::set<std::string> clubIds;
				for (const WMPGFixture& fixture : dataSet.fixtures) { clubIds.insert(fixture.homeClubId); clubIds.insert(fixture.awayClubId); }
				std::map<std::string, double> elo;
				double eloSum = 0.0;
				for (const std::string& id : clubIds)
					if (const WMPGClubProfile* club = dataSet.FindClub(id))
						if (const auto rating = club->CurrentElo()) { elo[id] = *rating; eloSum += *rating; }
				if (clubIds.empty() || elo.size() * 2 < clubIds.size()) return false;
				const double eloMean = eloSum / static_cast<double>(elo.size());

				// A priori, normalise a une moyenne de 1 (les clubs sans note sont moyens).
				std::map<std::string, std::pair<double, double>> prior;
				double attackSum = 0.0, defenseSum = 0.0;
				for (const std::string& id : clubIds)
					{
					const auto rating = elo.find(id);
					const double d = rating != elo.end() ? (rating->second - eloMean) / 100.0 : 0.0;
					prior[id] = { std::exp(settings.eloScale * d), std::exp(-settings.eloScale * d) };
					attackSum += prior[id].first;
					defenseSum += prior[id].second;
					}
				const double n = static_cast<double>(clubIds.size());
				for (auto& [id, strength] : prior) { strength.first *= n / attackSum; strength.second *= n / defenseSum; }

				// Buts reels et attendus (a priori) sur les matchs joues.
				struct Totals { double scored = 0.0, conceded = 0.0, expectedScored = 0.0, expectedConceded = 0.0; };
				std::map<std::string, Totals> totals;
				for (const WMPGFixture& fixture : dataSet.fixtures)
					{
					if (!fixture.IsPlayed()) continue;
					const auto& home = prior[fixture.homeClubId];
					const auto& away = prior[fixture.awayClubId];
					const double homeExpected = m_averageGoals * home.first * away.second * settings.homeGoalFactor;
					const double awayExpected = m_averageGoals * away.first * home.second * settings.awayGoalFactor;
					Totals& h = totals[fixture.homeClubId];
					Totals& a = totals[fixture.awayClubId];
					h.scored += *fixture.homeScore; h.conceded += *fixture.awayScore; h.expectedScored += homeExpected; h.expectedConceded += awayExpected;
					a.scored += *fixture.awayScore; a.conceded += *fixture.homeScore; a.expectedScored += awayExpected; a.expectedConceded += homeExpected;
					}

				// Force = a priori x (buts reels + pseudo) / (buts attendus + pseudo), pseudo = k matchs moyens
				// selon l'a priori (k = eloShrinkMatches). Sans match ni pseudo (k = 0) : l'a priori seul.
				const double k = settings.eloShrinkMatches;
				auto corrected = [](double base, double observed, double expected, double pseudo)
					{
					return expected + pseudo > 0.0 ? base * (observed + pseudo) / (expected + pseudo) : base;
					};
				for (const std::string& id : clubIds)
					{
					const auto& [attack, defense] = prior[id];
					const Totals& t = totals[id];
					const double attackPseudo = k * m_averageGoals * attack, defensePseudo = k * m_averageGoals * defense;
					m_forms[id] = { corrected(m_averageGoals * attack, t.scored, t.expectedScored, attackPseudo),
						corrected(m_averageGoals * defense, t.conceded, t.expectedConceded, defensePseudo) };
					}
				m_eloClubs = static_cast<int>(elo.size());
				return true;
				}

		public:
			int EloClubs() const { return m_eloClubs; }

		private:
			int m_eloClubs = 0;

			ClubForm Form(const std::string& clubId) const
				{
				const auto iterator = m_forms.find(clubId);
				if (iterator != m_forms.end()) return iterator->second;
				return { m_averageGoals, m_averageGoals };
				}

			const Settings& m_settings;
			std::map<std::string, ClubForm> m_forms;                // Force de chaque club (buts par match).
			std::map<std::string, ClubOpponent> m_opponents;        // Club -> son match de la journee.
			std::vector<FixtureForecast> m_fixtures;                // Matchs reels de la journee.
			std::set<std::pair<std::string, int>> m_unplayed;       // (club, journee) des matchs pas encore joues.
			struct Result { double goalsFor = 0.0, goalsAgainst = 0.0; std::string opponentId; };
			std::map<std::pair<std::string, int>, Result> m_results;  // (club, journee) -> score du match joue
			std::array<double, 4> m_linePrior = { 5.0, 5.0, 5.0, 5.0 };
			double m_averageGoals = 1.3;

			// Effet sur la note du score de son club ce jour-la, au-dela du niveau habituel du club
			// (positif = son club a moins encaisse / plus marque que d'habitude).
			double LuckEffect(const WMPGPlayerMatchStats& entry, int line) const
				{
				// Son club ce jour-la : l'adversaire de son adversaire (robuste aux transferts).
				const auto opponent = m_results.find({ entry.opponentClubId, entry.gameweek });
				if (opponent == m_results.end()) return 0.0;
				const ClubForm club = Form(opponent->second.opponentId);
				const double goalsFor = opponent->second.goalsAgainst;
				const double goalsAgainst = opponent->second.goalsFor;
				return m_settings.concededSensitivity[line] * (club.goalsAgainst - goalsAgainst) + m_settings.scoredSensitivity[line] * (goalsFor - club.goalsFor);
				}
		};

	// --- Construction de compos -------------------------------------------------------

	// Joueurs d'une equipe dans le WMPGMatch de simulation.
	struct Squad
		{
		std::vector<int> players;       // Index dans match.players.
		};

	// Remplacement live possible (LineupBuilder::LiveCandidates).
	struct LiveCandidate
		{
		int slot = 0, starter = -1, sub = -1;
		double threshold = 0.0;     // 0 : seulement si le titulaire est absent.
		long long deadline = 0;     // Coup d'envoi du remplacant (minutes).
		double gain = 0.0;          // Points de note gagnes en moyenne (estimation).
		};

	// Construction heuristique des feuilles de match (sans simulation) a partir des previsions.
	// Les joueurs sont des index dans les previsions (= index dans le WMPGMatch de simulation).
	// Score() d'un joueur = P(jouer) x note attendue + (1 - P(jouer)) x replacementRating.
	class LineupBuilder
		{
		public:
			LineupBuilder(const std::vector<WMPGLineupForecast>& forecasts, const Settings& settings, bool captainAvailable)
				: m_forecasts(forecasts), m_settings(settings), m_captainAvailable(captainAvailable)
				{
				}

			const WMPGLineupForecast& F(int player) const { return m_forecasts[player]; }
			const std::vector<WMPGLineupForecast>& Forecasts() const { return m_forecasts; }

			// Le moteur teste note < seuil apres arrondi au demi-point.
			// La derniere note admise est seuil - 0,5 (borne brute exclue = seuil - 0,25).
			static double TacticalGain(const WMPGLineupForecast& starter, const WMPGLineupForecast& sub, double threshold, double lostBonus = 0.0)
				{
				const double scale = std::sqrt(2.0) * std::max(0.3, starter.ratingDeviation);
				// La premiere tranche inclut toutes les notes ramenees a 1 par le simulateur.
				double previous = 0.0;
				double gain = 0.0;
				for (double rating = 1.0; rating < threshold; rating += 0.5)
					{
					const double cumulative = 0.5 * std::erfc((starter.meanRating - (rating + 0.25)) / scale);
					gain += (cumulative - previous) * (sub.meanRating - lostBonus - rating);
					previous = cumulative;
					}
				return starter.playProbability * sub.playProbability * std::max(0.0, gain);
				}

			// Meilleurs joueurs de chaque ligne pour une formation (par Score decroissant ; moins de joueurs
			// que de cases : la ligne reste incomplete, les cases vides seront des Rotaldos).
			std::array<std::vector<int>, LINE_COUNT> PickStarters(const Squad& squad, const WMPGComposition& counts) const
				{
				std::array<std::vector<int>, LINE_COUNT> byLine;
				for (int player : squad.players)
					byLine[Line(F(player).position)].push_back(player);

				for (auto& line : byLine)
					std::sort(line.begin(), line.end(), [&](int a, int b) { return F(a).Score() > F(b).Score(); });

				std::array<std::vector<int>, LINE_COUNT> starters;
				for (int line = 0; line < LINE_COUNT; ++line)
					for (int i = 0; i < counts[line] && i < static_cast<int>(byLine[line].size()); ++i)
						starters[line].push_back(byLine[line][i]);

				return starters;
				}

			// Valeur heuristique d'une formation (somme des scores des titulaires, -2,5 par case vide).
			// Sert seulement a deviner la formation de l'adversaire.
			double HeuristicValue(const Squad& squad, const WMPGComposition& counts) const
				{
				double value = 0.0;
				const auto starters = PickStarters(squad, counts);
				for (int line = 0; line < LINE_COUNT; ++line)
					{
					for (int player : starters[line]) value += F(player).Score();
					value -= (counts[line] - static_cast<int>(starters[line].size())) * 2.5;
					}
				return value;
				}

			// Feuille complete : titulaires imposes (par ligne, -1 = case vide), puis banc de 7 au plus
			// (meilleur gardien restant, le meilleur de chaque ligne de champ, puis les meilleurs Score restants
			// hors gardiens ; trie par poste puis Score, ordre de priorite du remplacement auto), capitaine
			// (meilleur Score de champ titulaire) et remplacements tactiques.
			WMPGTeamSheet Build(const Squad& squad, const std::string& composition, const std::array<std::vector<int>, LINE_COUNT>& starters) const
				{
				WMPGTeamSheet sheet;
				sheet.composition = composition;
				sheet.starters.assign(11, -1);

				WMPGComposition counts;
				WMPGParseComposition(composition, counts);

				std::set<int> used;
				int slot = 0;
				for (int line = 0; line < LINE_COUNT; ++line)
					for (int i = 0; i < counts[line]; ++i, ++slot)
						if (i < static_cast<int>(starters[line].size()))
							{
							sheet.starters[slot] = starters[line][i];
							used.insert(starters[line][i]);
							}

				// Banc : 1 gardien, puis au moins un joueur par ligne, puis les meilleurs restants.
				std::array<std::vector<int>, LINE_COUNT> rest;
				for (int player : squad.players)
					if (!used.count(player))
						rest[Line(F(player).position)].push_back(player);

				for (auto& line : rest)
					std::sort(line.begin(), line.end(), [&](int a, int b) { return F(a).Score() > F(b).Score(); });

				std::vector<int> bench;
				if (!rest[0].empty()) bench.push_back(rest[0][0]);

				std::array<std::size_t, LINE_COUNT> taken = { 1, 0, 0, 0 };
				for (int line = 1; line < LINE_COUNT; ++line)
					if (!rest[line].empty())
						{
						bench.push_back(rest[line][0]);
						taken[line] = 1;
						}

				while (bench.size() < 7)
					{
					int bestLine = -1;
					for (int line = 1; line < LINE_COUNT; ++line)
						if (taken[line] < rest[line].size() && (bestLine < 0 || F(rest[line][taken[line]]).Score() > F(rest[bestLine][taken[bestLine]]).Score()))
							bestLine = line;
					if (bestLine < 0) break;
					bench.push_back(rest[bestLine][taken[bestLine]++]);
					}

				std::sort(bench.begin(), bench.end(), [&](int a, int b)
					{
					return Line(F(a).position) != Line(F(b).position) ? Line(F(a).position) < Line(F(b).position) : F(a).Score() > F(b).Score();
					});
				sheet.bench = bench;

				// Capitaine : meilleur joueur de champ titulaire.
				if (m_captainAvailable)
					for (int s = 1; s < 11; ++s)
						if (sheet.starters[s] >= 0 && (sheet.captain < 0 || F(sheet.starters[s]).Score() > F(sheet.captain).Score()))
							sheet.captain = sheet.starters[s];

				AssignTacticalSubs(sheet);
				return sheet;
				}

			// Bonus perdus si le titulaire sort : capitaine et bonus de defense ne passent pas au remplacant.
			double LostBonus(const WMPGTeamSheet& sheet, int starter) const
				{
				double lost = starter == sheet.captain ? m_rules.captainBonus : 0.0;
				if (Line(F(starter).position) == 1)
					{
					WMPGComposition counts;
					if (WMPGParseComposition(sheet.composition, counts))
						lost += counts[1] >= 5 ? m_rules.defenseBonus5 : counts[1] == 4 ? m_rules.defenseBonus4 : 0.0;
					}
				return lost;
				}

			// Remplacements tactiques : par ligne de champ, le i-eme meilleur remplacant (note attendue, P(jouer)
			// >= minSubPlayProbability) sur le i-eme titulaire le plus faible. Seuil = note attendue du remplacant
			// - subMargin - bonus perdus par le titulaire, arrondi au 0,5 superieur, borne a [3 ; 7] ; ignore sous 4.
			// MPG en limite le nombre : on garde les maxTacticalSubs plus rentables (TacticalGain).
			// A refaire si le capitaine change (bonus perdu).
			void AssignTacticalSubs(WMPGTeamSheet& sheet) const
				{
				sheet.tacticalSubs.clear();
				const std::vector<int>& bench = sheet.bench;

				struct Candidate { WMPGTacticalSub sub; double gain = 0.0; };
				std::vector<Candidate> candidates;

				for (int line = 1; line < LINE_COUNT; ++line)
					{
					std::vector<int> subs;
					for (int player : bench)
						if (Line(F(player).position) == line && F(player).playProbability >= m_settings.minSubPlayProbability)
							subs.push_back(player);
					std::sort(subs.begin(), subs.end(), [&](int a, int b) { return F(a).meanRating > F(b).meanRating; });

					std::vector<int> lineStarters;
					for (int s = 1; s < 11; ++s)
						if (sheet.starters[s] >= 0 && Line(F(sheet.starters[s]).position) == line)
							lineStarters.push_back(sheet.starters[s]);
					std::sort(lineStarters.begin(), lineStarters.end(), [&](int a, int b) { return F(a).meanRating < F(b).meanRating; });

					for (std::size_t i = 0; i < subs.size() && i < lineStarters.size(); ++i)
						{
						// Le titulaire garde ses bonus : le remplacant doit faire mieux que sa note + bonus perdus.
						const double lost = LostBonus(sheet, lineStarters[i]);
						const double threshold = std::clamp(CeilHalf(F(subs[i]).meanRating - m_settings.subMargin - lost), 3.0, 7.0);
						if (threshold < 4.0) continue;
						candidates.push_back({ { lineStarters[i], subs[i], threshold }, TacticalGain(F(lineStarters[i]), F(subs[i]), threshold, lost) });
						}
					}

				std::stable_sort(candidates.begin(), candidates.end(), [](const Candidate& a, const Candidate& b) { return a.gain > b.gain; });
				for (const Candidate& candidate : candidates)
					if (static_cast<int>(sheet.tacticalSubs.size()) < m_settings.maxTacticalSubs)
						sheet.tacticalSubs.push_back(candidate.sub);
				}

			// Remplacements live possibles d'une feuille : pour chaque titulaire de champ, un remplacant et un second
			// choix, pris dans tout l'effectif (meme poste, ou poste inferieur avec le malus de poste). Le remplacant
			// doit debuter son match apres le titulaire (en meme temps : absence seule) ; la note du titulaire n'est
			// connue que LIVE_MATCH_MINUTES apres son coup d'envoi. Seuil calcule comme pour les remplacements tactiques.
			// Paires choisies par gain estime decroissant, chacun une fois ; le second choix peut etre partage.
			std::vector<LiveCandidate> LiveCandidates(const Squad& squad, const WMPGTeamSheet& sheet) const
				{
				constexpr long long LIVE_MATCH_MINUTES = 120;
				std::vector<LiveCandidate> pairs;
				for (int slot = 1; slot < 11; ++slot)
					{
					const int starter = sheet.starters[slot];
					if (starter < 0) continue;
					const WMPGLineupForecast& s = F(starter);
					const auto starterKickoff = WMPGKickoffMinutes(s.kickoff);
					for (int player : squad.players)
						{
						const WMPGLineupForecast& r = F(player);
						const int step = Line(s.position) - Line(r.position);
						if (step < 0 || Line(r.position) == 0 || r.playProbability < m_settings.minSubPlayProbability
							|| std::find(sheet.starters.begin(), sheet.starters.end(), player) != sheet.starters.end()) continue;
						const auto kickoff = WMPGKickoffMinutes(r.kickoff);
						// Titulaire sans match cette journee : absence connue d'avance.
						if (!kickoff || (s.fixture >= 0 && (!starterKickoff || *starterKickoff > *kickoff))) continue;

						const double penalty = step * m_rules.positionStepPenalty;
						const double lost = LostBonus(sheet, starter) + penalty;
						LiveCandidate pair{ slot, starter, player, 0.0, *kickoff, 0.0 };
						pair.gain = (1.0 - s.playProbability) * r.playProbability * std::max(0.0, r.meanRating - penalty - m_rules.rotaldoRating);
						if (starterKickoff && *starterKickoff + LIVE_MATCH_MINUTES <= *kickoff)
							{
							const double threshold = std::clamp(CeilHalf(r.meanRating - m_settings.subMargin - lost), 3.0, 7.0);
							if (threshold >= 4.0)
								{
								pair.threshold = threshold;
								pair.gain += TacticalGain(s, r, threshold, lost);
								}
							}
						if (pair.gain > 0.005) pairs.push_back(pair);
						}
					}
				std::stable_sort(pairs.begin(), pairs.end(), [](const LiveCandidate& a, const LiveCandidate& b) { return a.gain > b.gain; });
				return pairs;
				}

			WMPGTeamSheet BuildBest(const Squad& squad, const std::string& composition) const
				{
				WMPGComposition counts;
				WMPGParseComposition(composition, counts);
				return Build(squad, composition, PickStarters(squad, counts));
				}

		private:
			const std::vector<WMPGLineupForecast>& m_forecasts;
			const Settings& m_settings;
			bool m_captainAvailable = true;
			WMPGMatchRules m_rules;     // Regles MPG par defaut (valeur des bonus capitaine / defense).
		};

	std::array<std::vector<int>, LINE_COUNT> StartersByLine(const WMPGTeamSheet& sheet, const std::vector<WMPGLineupForecast>& forecasts)
		{
		std::array<std::vector<int>, LINE_COUNT> starters;
		for (int player : sheet.starters)
			if (player >= 0)
				starters[Line(forecasts[player].position)].push_back(player);
		return starters;
		}

	// --- Simulation -------------------------------------------------------------------

	// Un scenario : note et buts de chaque joueur (index des previsions = index de WMPGMatch::players).
#include "WMPGScenario.inl"
#include "WMPGScenarioBank.inl"

	// Consignes de remplacements live, prises par le coach juste avant le coup d'envoi de chaque remplacant.
	struct LivePolicy
		{
		struct Rule
			{
			int slot = 0;               // Case du titulaire.
			int starter = -1, sub = -1;
			double threshold = 0.0;     // 0 : seulement si le titulaire est absent.
			bool fallback = false;
			long long deadline = 0;     // Coup d'envoi du remplacant (minutes).
			double gain = 0.0;          // Estimation, pour le choix des paires.
			};
		std::vector<Rule> rules;        // Dans l'ordre d'application.

		// Hypothese : les compos officielles sont connues au moment de decider. Un absent (titulaire deja en
		// jeu ou remplacant) est donc connu ; la note du titulaire ne l'est que si son match est fini (threshold > 0).
		// Un buteur n'est jamais sorti. Gardien : remplace d'office par le second s'il ne joue pas, comme en
		// mode tactique (regles MPG).
		void Apply(const Scenario& scenario, const std::vector<WMPGMatchPlayer>& players, WMPGTeamSheet& sheet, std::vector<char>* applied) const
			{
			sheet.liveSubstitutes = true;
			sheet.tacticalSubs.clear();
			sheet.liveSubs.clear();
			auto absent = [&](int player) { return player < 0 || scenario.ratings[player] < 0.0f; };

			if (absent(sheet.starters[0]))
				for (int player : sheet.bench)
					if (players[player].position == WMPGPlayerPosition::Goalkeeper && !absent(player)) { sheet.starters[0] = player; break; }

			for (std::size_t r = 0; r < rules.size(); ++r)
				{
				const Rule& rule = rules[r];
				if (absent(rule.sub)) continue;
				if (std::any_of(sheet.liveSubs.begin(), sheet.liveSubs.end(), [&](const WMPGLiveSub& done) { return done.slot == rule.slot || done.sub == rule.sub; })) continue;
				if (!absent(rule.starter) && (scenario.goals[rule.starter] > 0 || !(scenario.ratings[rule.starter] < rule.threshold))) continue;
				sheet.liveSubs.push_back({ rule.slot, rule.sub, rule.starter });
				if (applied) (*applied)[r] = 1;
				}
			}
		};

	class Simulator
		{
		public:
			Simulator(WMPGMatch match, bool myHome, int scenarios, const std::vector<WMPGLineupForecast>& forecasts, const std::vector<FixtureForecast>& fixtures,
				const Settings& settings, const std::atomic<bool>* cancel, int threads = 1)
				: m_match(std::move(match)), m_myHome(myHome), m_cancel(cancel),
				m_threads(threads > 0 ? threads : static_cast<int>((std::max)(1u, std::thread::hardware_concurrency())))
				{
				m_scenarios = ProjectScenarios(scenarios, forecasts, fixtures, settings, cancel, m_threads);
				}

			void Opponents(std::vector<WMPGTeamSheet> choices) { m_choices = std::move(choices); }

			bool Cancelled() const { return m_cancel != nullptr && m_cancel->load(); }

			// Notes simulees d'un joueur (index des previsions) : tirages ou il joue, les autres comptes a part.
			WMPGDistribution PlayerRatings(std::size_t index) const
				{
				std::vector<float> ratings;
				ratings.reserve(m_scenarios.size());
				int missing = 0;
				for (const Scenario& scenario : m_scenarios)
					{
					if (scenario.ratings[index] < 0.0f) missing++;
					else ratings.push_back(scenario.ratings[index]);
					}
				WMPGDistribution distribution;
				distribution.Set(std::move(ratings), missing);
				return distribution;
				}
			// Valeur d'un nul (1 en ligue ; 1,5 en elimination directe = une chance sur deux de se qualifier, sur 3).
			void SetDrawPoints(double points) { m_drawPoints = points; }
			void SetRules(const WMPGMatchRules& rules) { m_engine.SetRules(rules); }
			const WMPGMatchRules& GetRules() const { return m_engine.GetRules(); }

			// Joue la feuille 'mine' contre 'opponent' sur tous les scenarios ; moyennes par scenario.
			// Les identifiants d'equipe du WMPGMatch sont conserves. Scenarios joues en parallele par blocs
			// fixes (chaque bloc a sa copie du match) ; les resultats sont additionnes ensuite dans l'ordre des
			// scenarios : resultat identique au calcul sequentiel, quel que soit le nombre de threads.
			WMPGLineupEvaluation Evaluate(const WMPGTeamSheet& mine, const WMPGTeamSheet& opponent, std::vector<double>* sample = nullptr,
				const LivePolicy* live = nullptr, std::vector<double>* liveShares = nullptr)
				{
				WMPGTeamSheet& mySheet = m_myHome ? m_match.home : m_match.away;
				WMPGTeamSheet& theirSheet = m_myHome ? m_match.away : m_match.home;
				const std::string myId = mySheet.teamId;
				const std::string theirId = theirSheet.teamId;

				mySheet = mine;
				theirSheet = opponent;
				mySheet.teamId = myId;
				theirSheet.teamId = theirId;

				WMPGLineupEvaluation evaluation;
				if (m_scenarios.empty()) return evaluation;

				struct Outcome { int raw = 0, myScore = 0, theirScore = 0, myReal = 0, myMpg = 0, theirReal = 0, theirMpg = 0; float note = 0.0f; };
				std::vector<Outcome> outcomes(m_scenarios.size());
				std::vector<std::vector<char>> applied(live && liveShares ? m_scenarios.size() : 0, std::vector<char>(live ? live->rules.size() : 0));
				auto play = [&](std::size_t begin, std::size_t end)
					{
					WMPGMatch match = m_match;
					WMPGMatchResult result;
					WMPGTeamSheet& their = m_myHome ? match.away : match.home;
					for (std::size_t s = begin; s < end; ++s)
						{
						const Scenario& scenario = m_scenarios[s];
						if (!m_choices.empty())
							{
							their = m_choices[s];
							their.teamId = theirId;
							}
						// Prestations du scenario (non joue = DidNotPlay : le moteur fait les remplacements).
						for (std::size_t i = 0; i < match.players.size(); ++i)
							{
							WMPGMatchPlayer& player = match.players[i];
							if (scenario.ratings[i] < 0.0f)
								{
								player.state = WMPGPerformanceState::DidNotPlay;
								player.rating = 0.0;
								player.goals = 0;
								}
							else
								{
								player.state = WMPGPerformanceState::Played;
								player.rating = scenario.ratings[i];
								player.goals = scenario.goals[i];
								}
							}
						if (live)
							{
							WMPGTeamSheet& my = m_myHome ? match.home : match.away;
							my = m_myHome ? m_match.home : m_match.away;
							live->Apply(scenario, match.players, my, applied.empty() ? nullptr : &applied[s]);
							}
						m_engine.Play(match, false, result);
						const WMPGTeamResult& my = m_myHome ? result.home : result.away;
						const WMPGTeamResult& other = m_myHome ? result.away : result.home;
						Outcome& outcome = outcomes[s];
						outcome.raw = result.Points(m_myHome);
						outcome.myScore = my.score;
						outcome.theirScore = other.score;
						outcome.myReal = my.realGoals;
						outcome.myMpg = my.mpgGoals;
						outcome.theirReal = other.realGoals;
						outcome.theirMpg = other.mpgGoals;
						outcome.note = static_cast<float>(WMPGMatchNote(my.score, other.score, my.average, other.average));
						}
					};
				constexpr std::size_t BLOCK = 128;
				const std::size_t blocks = (m_scenarios.size() + BLOCK - 1) / BLOCK;
				const std::size_t workers = (std::min)(blocks, static_cast<std::size_t>(m_threads));
				if (workers <= 1) play(0, m_scenarios.size());
				else
					{
					std::atomic<std::size_t> next = 0;
					auto work = [&]()
						{
						for (std::size_t b; (b = next++) < blocks;)
							play(b * BLOCK, (std::min)(m_scenarios.size(), (b + 1) * BLOCK));
						};
					std::vector<std::future<void>> tasks;
					for (std::size_t t = 1; t < workers; ++t) tasks.push_back(std::async(std::launch::async, work));
					work();
					for (auto& task : tasks) task.get();
					}

				if (live && liveShares)
					{
					liveShares->assign(live->rules.size(), 0.0);
					for (const auto& row : applied)
						for (std::size_t r = 0; r < row.size(); ++r)
							(*liveShares)[r] += row[r] / static_cast<double>(m_scenarios.size());
					}

				std::vector<float> notes;
				notes.reserve(m_scenarios.size());
				for (const Outcome& outcome : outcomes)
					{
					const double points = outcome.raw == 1 ? m_drawPoints : outcome.raw;
					if (sample) sample->push_back(points);
					evaluation.expectedPoints += points;
					evaluation.win += outcome.raw == 3 ? 1.0 : 0.0;
					evaluation.draw += outcome.raw == 1 ? 1.0 : 0.0;
					evaluation.loss += outcome.raw == 0 ? 1.0 : 0.0;
					evaluation.goalsFor += outcome.myScore;
					evaluation.goalsAgainst += outcome.theirScore;
					evaluation.realGoalsFor += outcome.myReal;
					evaluation.mpgGoalsFor += outcome.myMpg;
					evaluation.realGoalsAgainst += outcome.theirReal;
					evaluation.mpgGoalsAgainst += outcome.theirMpg;
					notes.push_back(outcome.note);
					}

				const double n = static_cast<double>(m_scenarios.size());
				evaluation.expectedPoints /= n;
				evaluation.win /= n;
				evaluation.draw /= n;
				evaluation.loss /= n;
				evaluation.goalsFor /= n;
				evaluation.goalsAgainst /= n;
				evaluation.realGoalsFor /= n;
				evaluation.mpgGoalsFor /= n;
				evaluation.realGoalsAgainst /= n;
				evaluation.mpgGoalsAgainst /= n;
				evaluation.distribution.Set(std::move(notes));
				return evaluation;
				}

		private:
			WMPGMatch m_match;
			bool m_myHome = true;
			double m_drawPoints = 1.0;
			const std::atomic<bool>* m_cancel = nullptr;
			int m_threads = 1;   // Threads d'evaluation des scenarios.
			std::vector<Scenario> m_scenarios;
			std::vector<WMPGTeamSheet> m_choices;
			WMPGMatchEngine m_engine;
		};

	// --- Etapes de l'optimisation -------------------------------------------------------

	// Compo probable de l'adversaire : formation de sa journee precedente (sauf 4-2-4, qui demande un bonus),
	// sinon la meilleure formation standard selon l'heuristique ; titulaires, banc, capitaine et remplacements
	// tactiques construits comme pour nous, sans bonus. Diagnostic post mortem "oracle adverse" : sa vraie compo
	// d'origine (bonus compris) si tous ses titulaires sont connus.
	WMPGTeamSheet PredictOpponentSheet(const WMPGMatchDay& day, const WMPGMatch& match, const LineupBuilder& builder, const Squad& opponentSquad)
		{
		std::string opponentComposition;
		if (day.opponentPreviousLineup) opponentComposition = day.opponentPreviousLineup->composition;

		WMPGComposition counts;
		if (!WMPGParseComposition(opponentComposition, counts) || opponentComposition == WMPG_FOUR_STRIKERS_COMPOSITION)
			{
			double best = -1e9;
			for (const std::string& composition : WMPGStandardCompositions())
				{
				WMPGParseComposition(composition, counts);
				const double value = builder.HeuristicValue(opponentSquad, counts);
				if (value > best) { best = value; opponentComposition = composition; }
				}
			}

		WMPGTeamSheet opponentSheet = builder.BuildBest(opponentSquad, opponentComposition);
		if (day.opponentKnownLineup)
			{
			WMPGTeamSheet known = WMPGToTeamSheet(*day.opponentKnownLineup, match);
			known.teamId = opponentSheet.teamId;
			if (std::count(known.starters.begin(), known.starters.end(), -1) == 0) opponentSheet = std::move(known);
			}
		return opponentSheet;
		}

	#include "WMPGStrategies.inl"
#include "WMPGLeague.inl"
#include "WMPGLeagueAnalysis.inl"
#include "WMPGDecision.inl"

	// Diagnostic (WMPGLineupInput::explainFormations) : pour chaque formation affinee, points attendus et
	// detail des buts normalement, sans bonus de defense et sans remplacements tactiques (plan.messages).
	void ExplainFormations(WMPGLineupPlan& plan, const WMPGMatch& match, Simulator& simulator, const WMPGTeamSheet& opponentSheet)
		{
		for (const WMPGLineupCompositionOption& option : plan.compositions)
			{
			if (!option.lineup) continue;
			const WMPGTeamSheet sheet = WMPGToTeamSheet(*option.lineup, match);
			const WMPGMatchRules rules = simulator.GetRules();

			auto describe = [&](const char* label, const WMPGTeamSheet& variant, const WMPGMatchRules& variantRules)
				{
				simulator.SetRules(variantRules);
				const WMPGLineupEvaluation e = simulator.Evaluate(variant, opponentSheet);
				char buffer[256];
				std::snprintf(buffer, sizeof(buffer), "%s %-26s %.3f pts (V %2.0f%% N %2.0f%% D %2.0f%%)  pour : reels %.2f + MPG %.2f   contre : reels %.2f + MPG %.2f",
					option.composition.c_str(), label, e.expectedPoints, e.win * 100, e.draw * 100, e.loss * 100, e.realGoalsFor, e.mpgGoalsFor, e.realGoalsAgainst, e.mpgGoalsAgainst);
				plan.messages.push_back(buffer);
				};

			WMPGMatchRules noDefenseBonus = rules;
			noDefenseBonus.defenseBonus4 = 0.0;
			noDefenseBonus.defenseBonus5 = 0.0;
			WMPGTeamSheet noSubs = sheet;
			noSubs.tacticalSubs.clear();

			describe("normal", sheet, rules);
			describe("sans bonus de defense", sheet, noDefenseBonus);
			describe("sans rempl. tactiques", noSubs, rules);
			simulator.SetRules(rules);
			}
		}

	// Consignes de remplacements live d'une feuille (paires de LiveCandidates), dans l'ordre d'application.
	LivePolicy BuildLivePolicy(const Squad& squad, const LineupBuilder& builder, const WMPGTeamSheet& sheet)
		{
		const std::vector<LiveCandidate> pairs = builder.LiveCandidates(squad, sheet);
		LivePolicy policy;
		auto add = [&](const LiveCandidate& pair, bool fallback)
			{
			policy.rules.push_back({ pair.slot, pair.starter, pair.sub, pair.threshold, fallback, pair.deadline, pair.gain });
			};

		std::map<int, LiveCandidate> first;     // Par case.
		std::set<int> subs;
		for (const LiveCandidate& pair : pairs)
			if (!first.count(pair.slot) && subs.insert(pair.sub).second)
				{
				first[pair.slot] = pair;
				add(pair, false);
				}
		// Second choix : pas avant le premier (dont l'absence n'est connue qu'a son coup d'envoi).
		std::set<int> second;
		for (const LiveCandidate& pair : pairs)
			if (const auto main = first.find(pair.slot); !second.count(pair.slot)
				&& (main == first.end() || (pair.sub != main->second.sub && pair.deadline >= main->second.deadline)))
				{
				second.insert(pair.slot);
				add(pair, true);
				}

		std::stable_sort(policy.rules.begin(), policy.rules.end(), [](const LivePolicy::Rule& a, const LivePolicy::Rule& b)
			{
			if (a.deadline != b.deadline) return a.deadline < b.deadline;
			if (a.fallback != b.fallback) return !a.fallback;
			return a.gain > b.gain;
			});
		return policy;
		}

	// Remplacements live d'une feuille (titulaires, capitaine et bonus inchanges), compares au mode tactique sur
	// les memes scenarios. sample : points en live, par scenario.
	WMPGLiveSubPlan PlanLiveSubs(const WMPGMatch& match, const Squad& squad, const LineupBuilder& builder, Simulator& simulator,
		const WMPGTeamSheet& sheet, const WMPGTeamSheet& opponentSheet, std::vector<double>* sample = nullptr)
		{
		LivePolicy policy = BuildLivePolicy(squad, builder, sheet);
		WMPGLiveSubPlan plan;
		std::vector<double> shares;
		plan.tactical = simulator.Evaluate(sheet, opponentSheet);
		plan.evaluation = simulator.Evaluate(sheet, opponentSheet, nullptr, &policy, &shares);
		std::set<int> covered;
		for (const LivePolicy::Rule& rule : policy.rules) covered.insert(rule.slot);

		// Consignes presque jamais utilisees : retirees (liste lisible), puis plan reevalue tel qu'affiche.
		constexpr double MIN_SHARE = 0.02;
		std::vector<LivePolicy::Rule> kept;
		for (std::size_t r = 0; r < policy.rules.size(); ++r)
			if (shares[r] >= MIN_SHARE)
				{
				kept.push_back(policy.rules[r]);
				kept.back().fallback = std::any_of(kept.begin(), kept.end() - 1, [&](const LivePolicy::Rule& rule) { return rule.slot == kept.back().slot; });
				}
		if (kept.size() < policy.rules.size())
			{
			policy.rules = std::move(kept);
			plan.evaluation = simulator.Evaluate(sheet, opponentSheet, nullptr, &policy, &shares);
			}
		if (sample)
			{
			sample->clear();
			simulator.Evaluate(sheet, opponentSheet, sample, &policy);
			}

		for (std::size_t r = 0; r < policy.rules.size(); ++r)
			{
			const LivePolicy::Rule& rule = policy.rules[r];
			plan.rules.push_back({ match.players[rule.starter].id, match.players[rule.sub].id, builder.F(rule.sub).kickoff, rule.threshold, rule.fallback, shares[r] });
			}
		for (int slot = 1; slot < 11; ++slot)
			if (const int starter = sheet.starters[slot]; starter >= 0 && builder.F(starter).playProbability < 0.95
				&& !covered.count(slot))
				plan.uncovered.push_back(match.players[starter].id);
		return plan;
		}

	// Titulaires pour le mode live : recherche locale evaluee en live (un titulaire qui joue tot, couvert par un
	// remplacant qui joue tard, vaut plus qu'en mode tactique). Depart : la meilleure feuille de 'starts' en live
	// (toutes de la meme formation). Echanges titulaire / non titulaire de la meme ligne, puis capitaine. Bonus des feuilles de
	// depart conserve ; la cible du McDo+ est rechoisie si elle n'est plus titulaire.
	WMPGTeamSheet SearchLiveLineup(const Squad& squad, const LineupBuilder& builder, Simulator& simulator, const Settings& settings,
		bool captainAvailable, const std::vector<WMPGTeamSheet>& starts, const WMPGTeamSheet& opponentSheet)
		{
		constexpr double MIN_PLAY = 0.3;        // Comme les alternatives de la recherche tactique.

		auto points = [&](const WMPGTeamSheet& sheet)
			{
			const LivePolicy policy = BuildLivePolicy(squad, builder, sheet);
			return simulator.Evaluate(sheet, opponentSheet, nullptr, &policy).expectedPoints;
			};
		auto isStarter = [](const WMPGTeamSheet& sheet, int player) { return std::find(sheet.starters.begin(), sheet.starters.end(), player) != sheet.starters.end(); };
		auto fixTarget = [&](WMPGTeamSheet& sheet)
			{
			if (sheet.bonus != WMPGBonus::BoostOnePlayer || (isStarter(sheet, sheet.bonusTarget) && sheet.bonusTarget != sheet.captain)) return;
			sheet.bonusTarget = -1;
			for (int s = 1; s < 11; ++s)
				if (const int player = sheet.starters[s]; player >= 0 && player != sheet.captain
					&& (sheet.bonusTarget < 0 || builder.F(player).Score() > builder.F(sheet.bonusTarget).Score()))
					sheet.bonusTarget = player;
			};

		struct { WMPGTeamSheet sheet; double points = -1.0; } best;
		for (WMPGTeamSheet start : starts)
			{
			fixTarget(start);
			if (const double value = points(start); value > best.points) { best.sheet = std::move(start); best.points = value; }
			}

		auto attempt = [&](WMPGTeamSheet sheet, double required)
			{
			fixTarget(sheet);
			const double value = points(sheet);
			if (value <= best.points + required) return false;
			best.sheet = std::move(sheet);
			best.points = value;
			return true;
			};

		for (int pass = 0; pass < settings.searchPasses; ++pass)
			{
			bool improved = false;
			for (int slot = 0; slot < 11; ++slot)
				for (int player : squad.players)
					{
					if (simulator.Cancelled()) return best.sheet;
					const int outgoing = best.sheet.starters[slot];
					if (outgoing < 0 || isStarter(best.sheet, player) || builder.F(player).position != builder.F(outgoing).position
						|| builder.F(player).playProbability < MIN_PLAY) continue;

					WMPGTeamSheet sheet = best.sheet;
					sheet.starters[slot] = player;
					std::replace(sheet.bench.begin(), sheet.bench.end(), player, outgoing);     // Seul le gardien du banc compte en live.
					if (sheet.captain == outgoing) sheet.captain = player;
					improved = attempt(std::move(sheet), settings.searchMinGain) || improved;
					}
			if (!improved) break;
			}

		if (captainAvailable)
			for (int slot = 1; slot < 11; ++slot)
				{
				if (simulator.Cancelled()) return best.sheet;
				const int player = best.sheet.starters[slot];
				if (player < 0 || player == best.sheet.captain) continue;
				WMPGTeamSheet sheet = best.sheet;
				sheet.captain = player;
				attempt(std::move(sheet), 1e-9);
				}

		// Banc et remplacants dans l'ordre habituel (tout l'effectif reste disponible en live).
		WMPGTeamSheet sheet = builder.Build(squad, best.sheet.composition, StartersByLine(best.sheet, builder.Forecasts()));
		sheet.captain = best.sheet.captain;
		sheet.bonus = best.sheet.bonus;
		sheet.bonusTarget = best.sheet.bonusTarget;
		return sheet;
		}

	// Impact de chaque joueur de notre effectif (explications), mesure par simulation sur la compo retenue
	// sans bonus : titulaire -> points perdus en le remplacant par la meilleure alternative de sa ligne
	// (Rotaldo s'il n'y en a pas) ; non titulaire -> meilleur ecart en le mettant a la place d'un titulaire
	// de sa ligne. Le capitaine retenu est conserve s'il reste titulaire. Faux si le calcul est annule.
	bool MeasureImpacts(WMPGLineupPlan& plan, const WMPGMatch& match, const Squad& mySquad, const LineupBuilder& builder, Simulator& simulator,
		const WMPGTeamSheet& best, const WMPGLineupEvaluation& bestEvaluation, const WMPGTeamSheet& opponentSheet)
		{
		const auto starters = StartersByLine(best, plan.forecasts);

		for (int player : mySquad.players)
			{
			if (simulator.Cancelled()) return false;

			const int line = Line(plan.forecasts[player].position);
			const auto& lineStarters = starters[line];
			const bool isStarter = std::find(lineStarters.begin(), lineStarters.end(), player) != lineStarters.end();

			WMPGLineupPlayerImpact impact;
			impact.id = match.players[player].id;
			impact.starter = isStarter;
			impact.bench = std::find(best.bench.begin(), best.bench.end(), player) != best.bench.end();

			double bestVariant = -1.0;
			int comparedWith = -1;

			auto tryVariant = [&](std::size_t slot, int replacement)
				{
				auto candidate = starters;
				candidate[line][slot] = replacement;
				WMPGTeamSheet sheet = builder.Build(mySquad, best.composition, candidate);
				// Capitaine retenu conserve s'il reste titulaire (sinon le choix par defaut du constructeur).
				if (best.captain >= 0 && std::find(std::begin(sheet.starters), std::end(sheet.starters), best.captain) != std::end(sheet.starters))
					sheet.captain = best.captain;
				const double points = simulator.Evaluate(sheet, opponentSheet).expectedPoints;
				if (points > bestVariant)
					{
					bestVariant = points;
					comparedWith = isStarter ? replacement : lineStarters[slot];
					}
				};

			if (isStarter)
				{
				const std::size_t slot = std::find(lineStarters.begin(), lineStarters.end(), player) - lineStarters.begin();
				for (int other : mySquad.players)
					if (Line(plan.forecasts[other].position) == line && std::find(lineStarters.begin(), lineStarters.end(), other) == lineStarters.end())
						tryVariant(slot, other);
				if (comparedWith < 0)
					tryVariant(slot, -1);   // Personne d'autre a ce poste : Rotaldo.

				impact.deltaPoints = bestEvaluation.expectedPoints - bestVariant;
				}
			else
				{
				for (std::size_t slot = 0; slot < lineStarters.size(); ++slot)
					tryVariant(slot, player);

				impact.deltaPoints = comparedWith >= 0 ? bestVariant - bestEvaluation.expectedPoints : 0.0;
				}

			if (comparedWith >= 0) impact.comparedWith = match.players[comparedWith].id;
			plan.impacts.push_back(impact);
			}
		return true;
		}
	}

#include "WMPGScenarioReport.inl"

WMPGMonteCarloLineupOptimizer::WMPGMonteCarloLineupOptimizer()
	{
	WMPGParameterSet& p = m_parameters;

	p.SetCurrentGroup("Simulation");
	
	p.AddInt("simulations", "Simulations", 2000, 200, 100000, "Nombre de scenarios joues pour chaque compo. Plus il y en a, plus les ecarts sont fiables (et plus le calcul est long).");
	p.AddInt("seed", "Graine aleatoire", 1, 1, 100000, "Change les scenarios tires (resultats reproductibles a graine egale).");

	p.AddBool("uncertainty", "Incertitude des parametres", false, "Beta pour la presence, gamma pour les buts, normale pour la note. Experimental.");
	p.AddBool("mixOpponent", "Strategies adverses", true, "Tire une formation et un bonus selon l'historique et le stock connu.");
	p.AddInt("decision", "Objectif des finalistes", 0, 0, 2, "0 : points attendus. 1 : regret maximal minimum. 2 : probabilite de titre en ligue complete, sinon points.");
	p.AddBool("robustness", "Afficher les tests de robustesse", false, "Rejoue les finalistes dans 8 hypotheses perturbees et affiche leur regret (Preparation, Robustesse et validation). Calcul nettement plus long ; ne change pas la compo, sauf objectif 1 qui les calcule toujours.");
	p.AddFloat("stress", "Amplitude des tests de robustesse", 0.5, 0.0, 1.0, "Variation de note du gardien adverse. Les autres variations sont proportionnelles.");
	p.AddInt("seasonDraws", "Saisons par finaliste", 1000, 100, 10000, "Trajectoires communes pour le mode titre.");
	p.SetCurrentGroup("Temps de jeu");
	p.AddInt("recentMatches", "Derniers matchs", 3, 0, 10, "Nombre de derniers matchs du joueur pris en compte pour sa forme et son temps de jeu recent.");
	p.AddFloat("previousSeasonMatches", "Poids de la saison precedente", 6.0, 0.0, 30.0, "Le taux de matchs joues de la saison precedente compte comme ce nombre de matchs dans celui de la saison en cours. Evite qu'une absence ponctuelle (carton rouge...) pese trop quand la saison compte peu de matchs.");
	p.AddBool("statusHistory", "Historique des statuts MPG", true, "Retire du taux de jeu (saison en cours et precedente) les journees ou MPG donnait le joueur blesse ou suspendu et ou il n'a pas joue : un titulaire blesse la moitie de la saison n'est plus vu comme un remplacant.");
	p.AddFloat("recentPlayWeight", "Poids du temps de jeu recent", 0.4, 0.0, 1.0, "Part des derniers matchs dans la probabilite d'avoir une note (le reste : toute la saison).");
	p.AddFloat("uncertainFactor", "Facteur joueur incertain", 0.6, 0.0, 1.0, "Probabilite de jouer multipliee par ce facteur pour un joueur au statut incertain.");
	p.AddFloat("unknownPlayProbability", "Probabilite sans historique", 0.3, 0.0, 1.0, "Probabilite d'avoir une note pour un joueur sans aucune donnee de temps de jeu.");
	p.AddFloat("maxPlayProbability", "Probabilite de jouer maximale", 1.0, 0.5, 1.0, "Plafond de la probabilite d.avoir une note. Backtest --modeltest (championnat 4, J4-J15) : les joueurs prevus a 100 % n.ont eu une note que dans 90 % des cas (85 % en comptant les blesses du jour). Mais en post mortem (112 matchs, MPG Battle div. 1 et 4) : plafond 1 -> 201 pts, 0,92 -> 197, 0,88 -> 195 : laisse a 1.");

	p.SetCurrentGroup("Notes");
	p.AddFloat("defaultRating", "Note par defaut", 5.0, 2.0, 8.0, "Note attendue d'un joueur sans historique.");
	p.AddFloat("ratingShrinkMatches", "Lissage de la note (matchs)", 6.0, 0.0, 20.0, "La note moyenne est tiree vers la note par defaut comme si le joueur avait joue ce nombre de matchs a cette note : evite de surestimer un joueur sur 1 ou 2 bons matchs.");
	p.AddFloat("goalShrinkMatches", "Lissage des buts (matchs)", 8.0, 0.0, 30.0, "Les buts par match sont tires vers la valeur typique du poste (parametres ci-dessous) comme si le joueur avait joue ce nombre de matchs a ce rythme : 2 buts en 3 entrees en jeu ne font pas un buteur.");
	p.AddFloat("goalPriorD", "Buts par match typiques : defenseur", 0.035, 0.0, 0.5, "Rythme vers lequel les buts d'un defenseur sont lisses (buts par match joue, entrees en jeu comprises).");
	p.AddFloat("goalPriorM", "Buts par match typiques : milieu", 0.10, 0.0, 0.5, "Rythme vers lequel les buts d'un milieu sont lisses (buts par match joue, entrees en jeu comprises).");
	p.AddFloat("goalPriorA", "Buts par match typiques : attaquant", 0.18, 0.0, 0.8, "Rythme vers lequel les buts d'un attaquant sont lisses (buts par match joue, entrees en jeu comprises).");
	p.AddFloat("recentRatingWeight", "Poids de la forme", 0.15, 0.0, 1.0, "Part de la moyenne des derniers matchs dans la note attendue.");
	p.AddFloat("defaultDeviation", "Ecart-type des notes", 1.0, 0.3, 2.5, "Dispersion des notes d'un match a l'autre.");
	p.AddFloat("deviationPriorMatches", "Lissage de l'ecart-type (matchs)", 10.0, 0.0, 40.0, "L'ecart-type des notes de la saison est tire vers l'ecart-type par defaut comme si le joueur avait joue ce nombre de matchs a cette dispersion : 3 notes ne suffisent pas a faire un joueur irregulier.");
	p.AddFloat("lowStartFactor", "Note des joueurs peu titularises", 1.0, 0.5, 1.0, "Un joueur sans titularisation est compte a cette part de sa note. Backtest (championnat 4, 2026) : 1 (aucun malus) est le mieux calibre ; 0,8 sous-estimait ces joueurs de 0,7 point.");
	p.AddFloat("fullStartMatches", "Titularisations pour une note pleine", 5.0, 1.0, 20.0, "A partir de ce nombre de titularisations (saison + saison precedente ponderee), la note est comptee en entier ; entre les deux, le malus decroit lineairement.");
	p.AddFloat("opponentKeeperMargin", "Marge sur le gardien adverse", 0.5, -1.0, 2.0,
		"Ajoute ce nombre de points a la note attendue du gardien adverse (dispersion inchangee) : test de robustesse, les buts MPG deviennent plus difficiles a marquer.");
	p.AddFloat("residualFactor", "Part individuelle de l'ecart-type", 0.8, 0.3, 1.0, "Part de la dispersion des notes propre au joueur ; le reste vient du score du match (buts encaisses et marques par son club), tire une fois pour tout le club.");
	p.AddFloat("ratingPerGoal", "Note par but", 1.25, 0.0, 2.0, "Hausse de note quand le joueur marque (mesure : 1,2 a 1,4 selon le poste).");
	p.AddFloat("homeGoalFactor", "Facteur buts domicile", 1.05, 0.5, 1.5, "Multiplie les buts attendus a domicile.");
	p.AddFloat("awayGoalFactor", "Facteur buts exterieur", 0.95, 0.5, 1.5, "Multiplie les buts attendus a l'exterieur.");

	p.SetCurrentGroup("Effet du score du match");
	p.AddFloat("clubShrinkMatches", "Lissage des clubs (matchs)", 30.0, 0.0, 60.0, "Buts marques et encaisses par match de chaque club, tires vers la moyenne comme si le club avait joue ce nombre de matchs moyens. Backtest : la forme d.un club sur quelques journees ne predit presque rien, un lissage fort est le mieux calibre.");
	p.AddFloat("eloScale", "ClubElo : buts par 100 points Elo", 0.16, 0.0, 0.6, "Force a priori des clubs d.apres le classement ClubElo : 100 points d.ecart multiplient les buts marques par exp(valeur) et les buts encaisses par exp(-valeur). 0 = force estimee sur les seuls resultats de la saison (lissage ci-dessus).");
	p.AddFloat("eloShrinkMatches", "ClubElo : poids de l.a priori (matchs)", 50.0, 0.0, 200.0, "Avec ClubElo : les buts reels du club, compares a ceux attendus face a ses adversaires, corrigent l.a priori Elo comme si celui-ci valait ce nombre de matchs.");
	for (int line = 0; line < 4; ++line)
		{
		const double conceded[] = { 0.75, 0.52, 0.26, 0.16 };
		const double scored[] = { 0.15, 0.25, 0.25, 0.22 };
		const std::string position = WMPGPositionName(static_cast<WMPGPlayerPosition>(line));
		WMPGParameter& c = p.AddFloat(std::string("conceded") + LINE_KEYS[line], position + " : par but encaisse", conceded[line], 0.0, 1.5, "Note perdue par un titulaire de ce poste pour chaque but encaisse par son club (backtest --modeltest, championnat 4, 2026 : G 0,75, D 0,52, M 0,26, A 0,16).");
		c.rowLabel = position;
		c.columnLabel = "Par but encaisse";
		WMPGParameter& s = p.AddFloat(std::string("scored") + LINE_KEYS[line], position + " : par but marque", scored[line], 0.0, 1.5, "Note gagnee par un titulaire de ce poste pour chaque but marque par son club, hors ses propres buts (backtest : G 0,15, D 0,25, M 0,25, A 0,22).");
		s.rowLabel = position;
		s.columnLabel = "Par but marque";
		WMPGParameter& l = p.AddFloat(std::string("luckRemoval") + LINE_KEYS[line], position + " : chance du club retiree", 1.0, 0.0, 1.0,
			"Part retiree de la note moyenne passee de l'effet des buts encaisses et marques par son club au-dela de son niveau "
			"(chance qui ne se repete pas : un gardien dont la defense a peu encaisse n'est pas forcement meilleur). 0 = note brute, 1 = correction complete (backtest : erreur et pente meilleures sur toutes les lignes, J4-J10 et J11-J15).");
		l.rowLabel = position;
		l.columnLabel = "Chance retiree";
		}
	p.AddBool("linePrior", "Lissage vers la moyenne du poste", true,
		"La note est lissee vers la note moyenne du poste dans le championnat (gardiens plus hauts que les defenseurs) plutot que vers la note par defaut.");

	p.SetCurrentGroup("Composition");
	p.AddFloat("replacementRating", "Note d'un remplacant", 4.5, 0.0, 6.0, "Pour le choix initial des titulaires : note retenue quand un joueur ne joue pas (il est remplace par le banc). Plus elle est haute, plus on ose aligner des joueurs forts mais incertains. La simulation tranche ensuite.");
	p.AddFloat("subMargin", "Marge remplacement tactique", 0.0, -1.0, 2.0, "Seuil du remplacement tactique = note attendue du remplacant moins cette marge et les bonus perdus (arrondi au 0,5 superieur).");
	p.AddInt("maxTacticalSubs", "Remplacements tactiques max", 5, 0, 6, "Nombre maximum de remplacements tactiques acceptes par MPG (5 dans toutes les ligues observees). On garde les plus rentables.");
	p.AddFloat("minSubPlayProbability", "Remplacant tactique : temps de jeu min", 0.5, 0.0, 1.0, "Un remplacant n'est designe pour un remplacement tactique que s'il a au moins cette probabilite de jouer.");
	p.AddInt("searchPasses", "Passes de recherche", 3, 0, 6, "Nombre de passes d'echanges titulaire / remplacant testes par simulation apres le choix de la formation.");
	p.AddInt("alternativesPerSlot", "Alternatives par poste", 0, 0, 10, "Joueurs testes a chaque poste lors de la recherche (meilleurs scores et meilleures notes). 0 : tous les joueurs du poste.");
	p.AddFloat("searchMinGain", "Gain minimum d'un echange", 0.01, 0.0, 0.2, "Un echange de joueurs n'est retenu que s'il rapporte au moins ce nombre de points attendus (en dessous, c'est du bruit de simulation).");
	p.AddFloat("demotionMinGain", "Gain minimum pour mettre un meilleur joueur sur le banc", 0.03, 0.0, 0.3,
		"Supplement de gain exige quand l'echange met sur le banc un joueur au meilleur score : titulaire et remplacant inverses valent souvent autant "
		"(le remplacement tactique fait jouer le meilleur des deux), on garde alors l'ordre naturel, plus robuste.");

	p.SetCurrentGroup("Bonus");
	p.AddFloat("bonusMinGain", "Gain minimum d'un bonus", 0.1, 0.0, 1.0, "Points de match attendus en dessous desquels un bonus n'est jamais joue : mieux vaut finir la ligue avec un bonus inutilise. Au-dessus, un bonus n'est joue que s'il rapporte plus maintenant qu'aux matchs suivants.");
	p.AddInt("bonusFutureSimulations", "Simulations par match futur", 500, 100, 5000, "Scenarios joues pour estimer le gain de chaque bonus a chacun des matchs restants de la ligue.");
	p.AddFloat("bonusFutureFactor", "Decote des gains futurs", 0.85, 0.3, 1.0, "Les gains estimes aux matchs suivants sont multiplies par ce facteur : compos, blessures et formes futures sont incertaines.");
	}

std::string WMPGMonteCarloLineupOptimizer::GetDescription() const
	{
	return "Simule le match contre la compo probable de l'adversaire sur des milliers de scenarios (notes et buts tires selon la forme, "
		"le temps de jeu, les statuts et les affiches), avec les regles MPG completes (buts MPG, bonus de defense, remplacements). "
		"Teste chaque formation, des echanges de joueurs et chaque bonus disponible.";
	}

WMPGLeagueAnalysis WMPGMonteCarloLineupOptimizer::SimulateLeague(const WMPGLeagueAnalysisInput& input, const WMPGLeagueLineups& lineups) const
	{
	return AnalyzeLeagueImpl(input, ReadSettings(m_parameters), lineups);
	}

WMPGLineupPlan WMPGMonteCarloLineupOptimizer::Optimize(const WMPGLineupInput& input) const
	{
	const auto start = std::chrono::steady_clock::now();
	Settings settings = ReadSettings(m_parameters);
	settings.seed += 7919 * (input.day.realGameweek % 10000);
	if (settings.useBank && input.quick && input.validationLot)
		{
		settings.seed+=2000003;
		settings.latentSeed^=0x3111db5u;
		}
	if (input.simulations > 0) settings.simulations = input.simulations;
	settings.firstScenario = input.firstScenario;
	settings.suspensionsServed = input.suspensionsServed;
	const WMPGMatchDay& day = input.day;

	WMPGLineupPlan plan;

	const WMPGCoachTeam* myTeam = day.FindTeam(day.myTeamId);
	const WMPGCoachTeam* opponentTeam = day.FindTeam(day.opponentTeamId);

	if (!myTeam || myTeam->squad.empty())
		{
		plan.messages.push_back("Effectif de l'equipe inconnu.");
		return plan;
		}

	// --- Previsions et joueurs de la simulation ---
	Forecaster forecaster(input.dataSet, day, settings);
	Universe universe;
	if(settings.useBank)
		{
		universe.Build(input.dataSet,day.realGameweek,forecaster,false);
		settings.universe=&universe;
		}
	if (!forecaster.HasFixtures())
		plan.messages.push_back("Affiches de la journee " + std::to_string(day.realGameweek) + " inconnues : adversaires et terrain ignores.");

	WMPGMatch match;
	match.tieBreak = day.tieBreak;
	(day.home ? match.home : match.away).teamId = day.myTeamId;
	(day.home ? match.away : match.home).teamId = day.opponentTeamId;

	Squad mySquad;
	Squad opponentSquad;

	auto addSquad = [&](const WMPGCoachTeam& team, Squad& squad)
		{
		for (const std::string& id : team.squad)
			{
			const WMPGPlayerProfile* profile = input.dataSet.FindPlayer(id);
			if (!profile) continue;

			WMPGMatchPlayer player;
			player.id = id;
			player.name = profile->GetDisplayName();
			player.clubId = profile->clubId;
			player.position = profile->position;

			const int index = match.AddPlayer(player);
			if (index == static_cast<int>(plan.forecasts.size()))
				{
				plan.forecasts.push_back(settings.universe ? universe.Find(id) : forecaster.Forecast(*profile));
				for (const WMPGFixture& fixture : input.dataSet.fixtures)
					if (fixture.gameweek == day.realGameweek && (fixture.homeClubId == player.clubId || fixture.awayClubId == player.clubId))
						plan.forecasts.back().kickoff = fixture.date;
				}
			squad.players.push_back(index);
			}
		};

	addSquad(*myTeam, mySquad);
	plan.myForecastCount = static_cast<int>(plan.forecasts.size());
	if (opponentTeam) addSquad(*opponentTeam, opponentSquad);
	else plan.messages.push_back("Effectif de l'adversaire inconnu : il est simule avec des Rotaldos.");

	// Marge de securite : gardien adverse suppose meilleur que prevu.
	if (settings.opponentKeeperMargin != 0.0)
		for (std::size_t i = plan.myForecastCount; i < plan.forecasts.size(); ++i)
			if (plan.forecasts[i].position == WMPGPlayerPosition::Goalkeeper)
				{
				// La simulation part de baseRating (note de reference, decalee selon le score simule).
				plan.forecasts[i].baseRating += settings.opponentKeeperMargin;
				plan.forecasts[i].meanRating = std::clamp(plan.forecasts[i].meanRating + settings.opponentKeeperMargin, 2.0, 9.0);
				}

	LineupBuilder builder(plan.forecasts, settings, day.captainAvailable);

	// --- Feuille de reference adverse, completee par des tirages communs ---
	const WMPGTeamSheet opponentSheet = PredictOpponentSheet(day, match, builder, opponentSquad);
	plan.opponentLineup = WMPGToLineupIds(match, opponentSheet);

	// --- Simulation : scenarios tires une fois, communs a toutes les compos evaluees ---
	plan.simulations = settings.simulations;
	Simulator simulator(match, day.home, settings.simulations, plan.forecasts, forecaster.GetFixtures(), settings, input.cancelRequested, input.threads);
	if (day.tournament) simulator.SetDrawPoints(1.5);
	simulator.Opponents(OpponentDraws(day,settings,builder,opponentSquad,opponentSheet,
		builder.BuildBest(mySquad,"343"),plan.forecasts,settings.simulations));
	if (!input.quick && !input.bonusGainsOnly && !input.lineupOnly)
		for (std::size_t i = 0; i < plan.forecasts.size(); ++i)
			plan.forecasts[i].ratingDistribution = simulator.PlayerRatings(i);

	// --- Etape 1 : chaque formation standard, titulaires choisis par Score (heuristique) ---
	std::map<std::string, WMPGTeamSheet> sheets;
	WMPGTeamSheet best;
	WMPGLineupEvaluation bestEvaluation;
	bestEvaluation.expectedPoints = -1.0;

	for (const std::string& composition : WMPGStandardCompositions())
		{
		if (simulator.Cancelled()) return plan;

		const WMPGTeamSheet sheet = builder.BuildBest(mySquad, composition);
		const WMPGLineupEvaluation evaluation = simulator.Evaluate(sheet, opponentSheet);
		plan.compositions.push_back({ composition, evaluation });
		sheets[composition] = sheet;

		if (evaluation.expectedPoints > bestEvaluation.expectedPoints)
			{
			best = sheet;
			bestEvaluation = evaluation;
			}
		}

	std::sort(plan.compositions.begin(), plan.compositions.end(), [](const auto& a, const auto& b) { return a.evaluation.expectedPoints > b.evaluation.expectedPoints; });

	// --- Etape 2 : affinage (recherche locale) d'une feuille, evaluee par simulation ---
	// Echanges titulaire / remplacant, sur les meilleures formations : l'affinage (echanges, remplacements
	// tactiques) peut inverser un classement serre, chaque formation doit donc en profiter.
	//   a. jusqu'a searchPasses passes : pour chaque case de titulaire, chaque alternative de la ligne
	//      (alternativesPerSlot meilleurs Score + meilleures notes parmi P(jouer) >= 0,3 ; 0 = toutes) ;
	//      la feuille est reconstruite (banc, capitaine, remplacements tactiques) et retenue si elle gagne
	//      plus de searchMinGain points (+ demotionMinGain si elle met sur le banc un meilleur Score) ;
	//      arret des qu'une passe n'ameliore rien ;
	//   b. capitaine : chaque titulaire de champ teste, remplacements tactiques tels quels puis recalcules.
	// 'best' et 'bestEvaluation' (parametres) masquent les variables du meme nom : ils designent ici la
	// feuille affinee. Faux si le calcul est annule.
	auto refine = [&](WMPGTeamSheet& best, WMPGLineupEvaluation& bestEvaluation) -> bool
		{
		for (int pass = 0; pass < settings.searchPasses; ++pass)
			{
			bool improved = false;
			const auto starters = StartersByLine(best, plan.forecasts);

			for (int line = 0; line < LINE_COUNT; ++line)
				{
				std::vector<int> others;
				for (int player : mySquad.players)
					if (Line(plan.forecasts[player].position) == line && std::find(starters[line].begin(), starters[line].end(), player) == starters[line].end())
						others.push_back(player);
				// Alternatives : les meilleurs scores (note x temps de jeu) et les meilleures notes : un
				// joueur fort mais incertain peut valoir mieux qu'un titulaire sur (le banc compense son absence).
				std::vector<int> byScore = others;
				std::sort(byScore.begin(), byScore.end(), [&](int a, int b) { return plan.forecasts[a].Score() > plan.forecasts[b].Score(); });
				std::vector<int> byRating;
				for (int player : others)
					if (plan.forecasts[player].playProbability >= 0.3) byRating.push_back(player);
				std::sort(byRating.begin(), byRating.end(), [&](int a, int b) { return plan.forecasts[a].meanRating > plan.forecasts[b].meanRating; });

				const int limit = settings.alternativesPerSlot > 0 ? settings.alternativesPerSlot : static_cast<int>(others.size());
				others.clear();
				for (const std::vector<int>* list : { &byScore, &byRating })
					for (int i = 0; i < limit && i < static_cast<int>(list->size()); ++i)
						if (std::find(others.begin(), others.end(), (*list)[i]) == others.end())
							others.push_back((*list)[i]);

				for (std::size_t i = 0; i < starters[line].size(); ++i)
					for (int other : others)
						{
						if (simulator.Cancelled()) return false;

						// Titulaires de la feuille courante ('best' a pu changer depuis le debut de la passe).
						auto candidate = StartersByLine(best, plan.forecasts);
						if (i >= candidate[line].size()) continue;
						if (std::find(candidate[line].begin(), candidate[line].end(), other) != candidate[line].end()) continue;
						const int outgoing = candidate[line][i];
						candidate[line][i] = other;

						const WMPGTeamSheet sheet = builder.Build(mySquad, best.composition, candidate);
						const WMPGLineupEvaluation evaluation = simulator.Evaluate(sheet, opponentSheet);

						// Mettre un meilleur joueur sur le banc doit rapporter nettement plus (sinon egalite, bruit).
						const bool demotes = plan.forecasts[other].Score() < plan.forecasts[outgoing].Score();
						const double required = settings.searchMinGain + (demotes ? settings.demotionMinGain : 0.0);

						if (evaluation.expectedPoints > bestEvaluation.expectedPoints + required)
							{
							best = sheet;
							bestEvaluation = evaluation;
							improved = true;
							}
						}
				}

			if (!improved) break;
			}

		// Capitaine : chaque titulaire de champ teste en simulation. Le +0,5 ne sert qu'aux buts MPG (perdu si
		// le joueur marque en reel) ou a la moyenne de sa ligne (defenseurs) : le plus fort n'est pas forcement le meilleur choix.
		if (day.captainAvailable)
			{
			const WMPGTeamSheet base = best;
			for (int s = 1; s < 11; ++s)
				{
				if (base.starters[s] < 0 || base.starters[s] == base.captain) continue;
				if (simulator.Cancelled()) return false;

				// Remplacements tels quels, puis refaits pour ce capitaine (seuil abaisse du bonus perdu).
				WMPGTeamSheet candidate = base;
				candidate.captain = base.starters[s];
				WMPGTeamSheet reassigned = candidate;
				builder.AssignTacticalSubs(reassigned);

				for (const WMPGTeamSheet* sheet : { &candidate, &reassigned })
					{
					if (sheet == &reassigned && reassigned.tacticalSubs == candidate.tacticalSubs) continue;
					const WMPGLineupEvaluation evaluation = simulator.Evaluate(*sheet, opponentSheet);
					if (evaluation.expectedPoints > bestEvaluation.expectedPoints + 1e-9)
						{
						best = *sheet;
						bestEvaluation = evaluation;
						}
					}
				}
			}
		return true;
		};

	// --- Etape 3 : affinage de chaque formation (1 en evaluation rapide ; aucun affinage pour le
	// seul gain des bonus) et de la compo enregistree ; la meilleure est la compo sans bonus ---
	const std::size_t refined = (std::min)(plan.compositions.size(), static_cast<std::size_t>(input.bonusGainsOnly || input.quick ? 1 : static_cast<int>(plan.compositions.size())));
	bestEvaluation.expectedPoints = -1.0;
	std::vector<WMPGTeamSheet> refinedSheets;     // Formations affinees : le bonus peut changer le classement.
	for (std::size_t i = 0; i < refined; ++i)
		{
		WMPGTeamSheet sheet = sheets[plan.compositions[i].composition];
		WMPGLineupEvaluation evaluation = plan.compositions[i].evaluation;
		if (!input.bonusGainsOnly && !refine(sheet, evaluation)) return plan;

		plan.compositions[i].evaluation = evaluation;
		plan.compositions[i].lineup = WMPGToLineupIds(match, sheet);
		refinedSheets.push_back(sheet);
		if (evaluation.expectedPoints > bestEvaluation.expectedPoints)
			{
			best = sheet;
			bestEvaluation = evaluation;
			}
		}
	// Compo enregistree comme point de depart supplementaire : la recherche locale (echanges un par un)
	// peut ne pas la retrouver depuis les compos construites par note. Evaluee sans son bonus : seulement
	// si sa formation est standard (un 4-2-4 sans le bonus 4-2-4 n'est pas une compo valide).
	const std::vector<std::string>& standardCompositions = WMPGStandardCompositions();
	if (!input.bonusGainsOnly && !input.quick && day.savedLineup && day.savedLineup->IsComplete()
		&& std::find(standardCompositions.begin(), standardCompositions.end(), day.savedLineup->composition) != standardCompositions.end())
		{
		WMPGTeamSheet sheet = WMPGToTeamSheet(*day.savedLineup, match);
		sheet.bonus = WMPGBonus::None;
		sheet.bonusTarget = -1;
		if (!day.captainAvailable) sheet.captain = -1;

		WMPGLineupEvaluation evaluation = simulator.Evaluate(sheet, opponentSheet);
		if (!refine(sheet, evaluation)) return plan;
		for (auto& composition : plan.compositions)
			if (composition.composition == sheet.composition && evaluation.expectedPoints > composition.evaluation.expectedPoints)
				{
				for (auto& existing : refinedSheets)
					if (existing.composition == sheet.composition) existing = sheet;
				composition.evaluation = evaluation;
				composition.lineup = WMPGToLineupIds(match, sheet);
				}

		if (evaluation.expectedPoints > bestEvaluation.expectedPoints)
			{
			best = sheet;
			bestEvaluation = evaluation;
			}
		}

	std::sort(plan.compositions.begin(), plan.compositions.end(), [](const auto& a, const auto& b) { return a.evaluation.expectedPoints > b.evaluation.expectedPoints; });

	plan.evaluationWithoutBonus = bestEvaluation;

	// Diagnostic : ce qui fait la difference entre les formations affinees.
	if (input.explainFormations)
		ExplainFormations(plan, match, simulator, opponentSheet);

	

	// --- Etape 4 : bonus ---
	// Gain de chaque bonus en stock sur ce match = points attendus avec le bonus (essaye sur chaque formation
	// affinee, sauf 4-2-4 qui impose sa formation) - points attendus de la meilleure compo sans bonus.
	// Cible McDo+ : meilleur Score de champ titulaire hors capitaine. Cible Valise : titulaire adverse qui
	// maximise P(jouer) x (buts attendus + 0,1 x max(0, note - 5) pour milieux et attaquants).
	auto bestOpponentScorer = [&]() -> int
		{
		int target = -1;
		double bestValue = -1.0;
		for (int player : opponentSheet.starters)
			{
			if (player < 0) continue;
			const WMPGLineupForecast& f = plan.forecasts[player];
			const double value = f.playProbability * (f.goalRate + (f.position >= WMPGPlayerPosition::Midfielder ? 0.1 * std::max(0.0, f.meanRating - 5.0) : 0.0));
			if (value > bestValue) { bestValue = value; target = player; }
			}
		return target;
		};

	// Gain de chaque bonus sur ce match (points de match attendus).
	struct BonusCandidate { WMPGLineupBonusOption option; WMPGTeamSheet sheet; };
	std::vector<BonusCandidate> candidates;

	for (const auto& [bonus, stock] : day.availableBonuses)
		{
		if (stock <= 0 || bonus == WMPGBonus::None) continue;
		if (simulator.Cancelled()) return plan;

		// Bonus essaye sur chaque formation affinee : Zahia ou le bonus de defense ne profitent pas autant a
		// toutes les formations, la meilleure avec bonus n'est pas forcement la meilleure sans.
		bool first = true;
		BonusCandidate chosen;
		for (const WMPGTeamSheet& baseSheet : refinedSheets)
		{
		if (!first && bonus == WMPGBonus::FourStrikers) break;

		WMPGTeamSheet sheet = baseSheet;
		WMPGLineupBonusOption option;
		option.bonus = bonus;
		option.stock = stock;

		switch (bonus)
			{
			case WMPGBonus::FourStrikers:
				sheet = builder.BuildBest(mySquad, WMPG_FOUR_STRIKERS_COMPOSITION);
				break;

			case WMPGBonus::BoostOnePlayer:
				{
				// McDo+ sur le meilleur joueur de champ qui n'est pas capitaine.
				for (int s = 1; s < 11; ++s)
					{
					const int player = sheet.starters[s];
					if (player >= 0 && player != sheet.captain && (sheet.bonusTarget < 0 || plan.forecasts[player].Score() > plan.forecasts[sheet.bonusTarget].Score()))
						sheet.bonusTarget = player;
					}
				if (sheet.bonusTarget >= 0) option.target = match.players[sheet.bonusTarget].id;
				break;
				}

			case WMPGBonus::RemoveGoal:
				sheet.bonusTarget = bestOpponentScorer();
				if (sheet.bonusTarget >= 0) option.target = match.players[sheet.bonusTarget].id;
				break;

			case WMPGBonus::Mirror:
				option.comment = "Depend du stock et de la probabilite de bonus adverse.";
				break;

			default:
				break;
			}

		sheet.bonus = bonus;
		option.evaluation = simulator.Evaluate(sheet, opponentSheet);
		option.gain = option.evaluation.expectedPoints - bestEvaluation.expectedPoints;
		if (first || option.evaluation.expectedPoints > chosen.option.evaluation.expectedPoints)
			chosen = { option, sheet };
		first = false;
		}

		if (!first)
			candidates.push_back(std::move(chosen));
		}

	if (input.bonusGainsOnly)
		{
		for (const BonusCandidate& candidate : candidates)
			plan.bonuses.push_back(candidate.option);
		plan.valid = true;
		return plan;
		}

	// --- Etape 5 : faut-il jouer un bonus maintenant ? ---
	// Gain des memes bonus aux matchs suivants de la ligue (vrais adversaires, vraies affiches) : c'est
	// ce que vaut un bonus garde. Decote : compos et etats de forme futurs incertains. Chaque match futur
	// est une optimisation rapide (bonusGainsOnly, bonusFutureSimulations scenarios), RemainingGameweeks() - 1
	// matchs au plus.
	const int remaining = day.RemainingGameweeks();
	std::vector<std::map<WMPGBonus, double>> futureGains;
	std::vector<int> futureGameweeks;
	if (!candidates.empty())
		for (const WMPGMatchDay::FutureMatch& future : day.futureMatches)
			{
			if (static_cast<int>(futureGains.size()) >= remaining - 1) break;
			if (simulator.Cancelled()) return plan;

			WMPGMatchDay futureDay = day;
			futureDay.divisionGameweek = future.divisionGameweek;
			futureDay.realGameweek = future.realGameweek;
			futureDay.opponentTeamId = future.opponentTeamId;
			futureDay.home = future.home;
			futureDay.opponentPreviousLineup.reset();
			futureDay.opponentKnownLineup.reset();      // Vraie compo de l'adversaire du jour (oracle) : pas celle d'un futur adversaire.
			futureDay.savedLineup.reset();
			futureDay.liveMatch.reset();
			futureDay.futureMatches.clear();

			WMPGLineupInput futureInput{ input.dataSet, futureDay, input.cancelRequested };
			futureInput.bonusGainsOnly = true;
			futureInput.threads = input.threads;
			futureInput.simulations = settings.bonusFutureSimulations;
			const WMPGLineupPlan futurePlan = Optimize(futureInput);

			std::map<WMPGBonus, double> gains;
			for (const WMPGLineupBonusOption& option : futurePlan.bonuses)
				gains[option.bonus] = option.gain * settings.bonusFutureFactor;
			futureGains.push_back(gains);
			futureGameweeks.push_back(future.divisionGameweek);
			}

	// Journees restantes sans affiche connue (playoffs) : gain moyen des matchs connus.
	const std::size_t known = futureGains.size();
	if (!candidates.empty())
		while (static_cast<int>(futureGains.size()) < remaining - 1)
			{
			std::map<WMPGBonus, double> average;
			for (const BonusCandidate& candidate : candidates)
				{
				double sum = 0.0;
				for (std::size_t t = 0; t < known; ++t)
					sum += futureGains[t][candidate.option.bonus];
				average[candidate.option.bonus] = known > 0 ? sum / known : candidate.option.gain * settings.bonusFutureFactor;
				}
			futureGains.push_back(average);
			}

	// Valeur des bonus restants sur les matchs suivants : un bonus par match au plus, jamais en dessous
	// du gain minimum (mieux vaut finir la ligue avec un bonus inutilise que le gacher).
	// Programmation dynamique : value(t, stock) = max(value(t + 1, stock), max sur i de gain_t(i) + value(t + 1, stock - i)),
	// memorisee par (match, stock restant).
	const std::size_t count = candidates.size();
	const int matches = static_cast<int>(futureGains.size());
	std::vector<std::map<std::vector<int>, double>> memo(matches + 1);
	auto value = [&](auto& self, int t, std::vector<int>& stock) -> double
		{
		if (t >= matches) return 0.0;
		if (const auto found = memo[t].find(stock); found != memo[t].end()) return found->second;

		double result = self(self, t + 1, stock);
		for (std::size_t i = 0; i < count; ++i)
			{
			if (stock[i] <= 0) continue;
			const auto found = futureGains[t].find(candidates[i].option.bonus);
			const double gain = found != futureGains[t].end() ? found->second : 0.0;
			if (gain < settings.bonusMinGain) continue;

			stock[i]--;
			result = std::max(result, gain + self(self, t + 1, stock));
			stock[i]++;
			}
		memo[t][stock] = result;
		return result;
		};

	std::vector<int> stock(count);
	for (std::size_t i = 0; i < count; ++i)
		stock[i] = std::max(0, candidates[i].option.stock);
	const double keepAll = value(value, 0, stock);

	// Bonus joue maintenant : celui dont le gain depasse le plus ce qu'il rapporterait plus tard.
	// Cout d'opportunite d'un bonus = valeur future avec tout le stock - valeur future avec un exemplaire de moins.
	// Recommande si gain >= bonusMinGain et gain > cout d'opportunite (le plus grand ecart l'emporte).
	int recommendedIndex = -1;
	double recommendedMargin = 0.0;
	for (std::size_t i = 0; i < count; ++i)
		{
		WMPGLineupBonusOption& option = candidates[i].option;

		stock[i]--;
		const double opportunity = keepAll - value(value, 0, stock);
		stock[i]++;
		option.requiredGain = std::max(opportunity, settings.bonusMinGain);

		for (std::size_t t = 0; t < known; ++t)
			{
			char buffer[32];
			std::snprintf(buffer, sizeof(buffer), "%sJ%d %+.2f", t == 0 ? "" : ", ", futureGameweeks[t], futureGains[t][option.bonus] / settings.bonusFutureFactor);
			option.futureText += buffer;
			}

		if (option.gain >= settings.bonusMinGain && option.gain - opportunity > recommendedMargin + 1e-9)
			{
			recommendedMargin = option.gain - opportunity;
			recommendedIndex = static_cast<int>(i);
			}
		}

	WMPGTeamSheet recommendedSheet = best;
	WMPGLineupEvaluation recommendedEvaluation = bestEvaluation;
	for (std::size_t i = 0; i < count; ++i)
		{
		candidates[i].option.recommended = static_cast<int>(i) == recommendedIndex;
		if (candidates[i].option.recommended)
			{
			recommendedSheet = candidates[i].sheet;
			recommendedEvaluation = candidates[i].option.evaluation;
			}
		plan.bonuses.push_back(candidates[i].option);
		}

	std::sort(plan.bonuses.begin(), plan.bonuses.end(), [](const auto& a, const auto& b) { return a.gain > b.gain; });

	if (!input.quick)
		{
		std::map<WMPGBonus,WMPGTeamSheet> bonusSheets;
		for (const auto& candidate : candidates) bonusSheets.emplace(candidate.option.bonus,candidate.sheet);
		Decide(input,settings,match,forecaster.GetFixtures(),builder,mySquad,opponentSquad,
			opponentSheet,refinedSheets,best,bonusSheets,plan,recommendedSheet,recommendedEvaluation);
		if (simulator.Cancelled()) return plan;
		}
	if (!input.quick && !input.lineupOnly)
		{
		const WMPGTeamSheet* impactSheet = &best;
		for (const auto& candidate : refinedSheets)
			if (candidate.composition == recommendedSheet.composition) impactSheet = &candidate;
		if (!MeasureImpacts(plan,match,mySquad,builder,simulator,*impactSheet,
			simulator.Evaluate(*impactSheet,opponentSheet),opponentSheet)) return plan;
		}
	plan.lineup = WMPGToLineupIds(match, recommendedSheet);
	plan.evaluation = recommendedEvaluation;

	// --- Remplacements live (ligues qui les autorisent) ---
	if (day.liveSubstitutesAvailable && !input.quick && !input.lineupOnly)
		{
		// Titulaires pour le live, par formation : cherches sur le lot de la recherche, avec le bonus recommande
		// (le bonus 4-2-4 impose sa formation : elle seule est proposee).
		std::map<std::string, std::vector<WMPGTeamSheet>> starts;
		starts[recommendedSheet.composition].push_back(recommendedSheet);
		if (recommendedSheet.bonus != WMPGBonus::FourStrikers)
			for (WMPGTeamSheet sheet : refinedSheets)
				{
				sheet.bonus = recommendedSheet.bonus;
				sheet.bonusTarget = recommendedSheet.bonusTarget;
				starts[sheet.composition].push_back(sheet);
				}
		std::vector<WMPGTeamSheet> liveSheets;
		for (const auto& [composition, sheets] : starts)
			{
			liveSheets.push_back(SearchLiveLineup(mySquad, builder, simulator, settings, day.captainAvailable, sheets, opponentSheet));
			if (simulator.Cancelled()) return plan;
			}

		// Mesures affichees : lot independant, deux fois plus grand (la recherche favorise ce qui a eu de la chance sur le sien).
		Settings fresh = settings;
		fresh.simulations = 2 * settings.simulations;
		fresh.seed += 1500007;
		fresh.latentSeed ^= 0x2c9277b5u;
		Simulator check(match, day.home, fresh.simulations, plan.forecasts, forecaster.GetFixtures(), fresh, input.cancelRequested, input.threads);
		if (day.tournament) check.SetDrawPoints(1.5);
		check.Opponents(OpponentDraws(day, fresh, builder, opponentSquad, opponentSheet,
			builder.BuildBest(mySquad, "343"), plan.forecasts, fresh.simulations));

		plan.live = PlanLiveSubs(match, mySquad, builder, check, recommendedSheet, opponentSheet);
		for (WMPGLineupCompositionOption& option : plan.compositions)
			if (option.lineup)
				option.live = PlanLiveSubs(match, mySquad, builder, check, WMPGToTeamSheet(*option.lineup, match), opponentSheet);

		std::vector<double> tacticalSample;
		const WMPGLineupEvaluation tactical = check.Evaluate(recommendedSheet, opponentSheet, &tacticalSample);
		std::vector<WMPGLiveLineup> liveLineups;
		for (const WMPGTeamSheet& sheet : liveSheets)
			{
			WMPGLiveLineup live;
			std::vector<double> sample;
			live.live = PlanLiveSubs(match, mySquad, builder, check, sheet, opponentSheet, &sample);
			if (check.Cancelled()) return plan;
			live.recommended = tactical;
			live.lineup = WMPGToLineupIds(match, sheet);
			live.lineup.tacticalSubs.clear();
			const auto difference = Paired(sample, tacticalSample);
			live.gain = difference.mean;
			live.margin = difference.halfWidth;
			liveLineups.push_back(std::move(live));
			}
		std::stable_sort(liveLineups.begin(), liveLineups.end(), [](const WMPGLiveLineup& a, const WMPGLiveLineup& b) { return a.gain > b.gain; });
		plan.liveLineups = std::move(liveLineups);
		}

	// Compo choisie parmi des dizaines sur peu de scenarios : ses points sur ces memes scenarios sont surestimes.
	if (input.quick && input.checkScenarios > 0)
		{
		Settings fresh = settings;
		fresh.simulations = input.checkScenarios;
		fresh.firstScenario = settings.firstScenario + settings.simulations;
		Simulator check(match, day.home, fresh.simulations, plan.forecasts, forecaster.GetFixtures(), fresh, input.cancelRequested, input.threads);
		if (day.tournament) check.SetDrawPoints(1.5);
		check.Opponents(OpponentDraws(day,fresh,builder,opponentSquad,opponentSheet,
			builder.BuildBest(mySquad,"343"),plan.forecasts,fresh.simulations));
		plan.evaluation = check.Evaluate(recommendedSheet, opponentSheet);
		if (check.Cancelled()) return plan;
		}

	// --- Compo enregistree sur MPG ---
	if (!plan.savedEvaluation && day.savedLineup && day.savedLineup->IsComplete())
		{
		const WMPGTeamSheet saved = WMPGToTeamSheet(*day.savedLineup, match);
		plan.savedEvaluation = simulator.Evaluate(saved, opponentSheet);

		// A bonus egal : la recommandation peut garder le bonus pour une journee suivante.
		if (saved.bonus != WMPGBonus::None && saved.bonus != WMPGBonus::FourStrikers)
			{
			WMPGTeamSheet withoutBonus = saved;
			withoutBonus.bonus = WMPGBonus::None;
			withoutBonus.bonusTarget = -1;
			plan.savedEvaluationWithoutBonus = simulator.Evaluate(withoutBonus, opponentSheet);
			}
		}

	// --- Compos supplementaires (post mortem), memes scenarios ---
	if (input.evaluateLineups)
		for (const WMPGLineupIds& ids : *input.evaluateLineups)
			{
			if (simulator.Cancelled()) return plan;
			WMPGTeamSheet sheet = WMPGToTeamSheet(ids, match);
			if (sheet.bench.empty())
				{
				// Banc et remplacements tactiques de l'optimiseur ; titulaires, capitaine et bonus inchanges.
				const WMPGTeamSheet built = builder.Build(mySquad, sheet.composition, StartersByLine(sheet, plan.forecasts));
				sheet.bench = built.bench;
				builder.AssignTacticalSubs(sheet);
				}
			if (!day.captainAvailable) sheet.captain = -1;
			plan.lineupEvaluations.push_back(simulator.Evaluate(sheet, opponentSheet));
			}

	plan.valid = true;
	plan.milliseconds = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
	return plan;
	}

// Previsions de chaque joueur du match (modele de compo) et scenarios tires une fois pour toutes :
// le direct ne fait ensuite que remplacer ce qui est connu (WMPGLineupOptimizer::PredictLive).
std::shared_ptr<const WMPGLiveForecast> WMPGMonteCarloLineupOptimizer::PrepareLive(const WMPGLivePredictionInput& input) const
	{
	auto live = std::make_shared<WMPGLiveForecast>();
	const Settings settings = ReadSettings(m_parameters);
	live->ratingPerGoal = settings.ratingPerGoal;
	live->seed = static_cast<unsigned>(settings.seed) ^ 0x2545f491u;

	WMPGMatchDay day = input.day;
	if (input.realGameweek > 0) day.realGameweek = input.realGameweek;
	const Forecaster forecaster(input.dataSet, day, settings);
	if (!forecaster.HasFixtures())
		live->message = "Affiches de la journee " + std::to_string(day.realGameweek) + " inconnues : adversaires et terrain ignores.";

	int unknown = 0;
	for (const WMPGMatchPlayer& player : input.match.players)
		{
		if (live->index.count(player.id)) continue;
		live->index[player.id] = static_cast<int>(live->forecasts.size());
		if (const WMPGPlayerProfile* profile = input.dataSet.FindPlayer(player.id))
			live->forecasts.push_back(forecaster.Forecast(*profile));
		else
			{
			// Joueur absent du jeu de donnees : ne joue pas, sauf prestation connue.
			WMPGLineupForecast forecast;
			forecast.id = player.id;
			forecast.position = player.position;
			forecast.playProbability = 0.0;
			forecast.meanRating = forecast.baseRating = settings.defaultRating;
			live->forecasts.push_back(forecast);
			unknown++;
			}
		}
	if (unknown > 0)
		live->message += (live->message.empty() ? "" : " ") + std::to_string(unknown) + " joueur(s) inconnu(s) du jeu de donnees : supposes absents sauf note connue.";

	std::vector<Scenario> scenarios = GenerateScenarios(settings.simulations, live->forecasts, forecaster.GetFixtures(), settings, input.cancelRequested);
	if (input.cancelRequested && input.cancelRequested->load()) return nullptr;
	live->ratings.reserve(scenarios.size());
	live->goals.reserve(scenarios.size());
	for (Scenario& scenario : scenarios)
		{
		live->ratings.push_back(std::move(scenario.ratings));
		live->goals.push_back(std::move(scenario.goals));
		}
	return live;
	}

const WMPGLineupPlayerImpact* WMPGLineupPlan::FindImpact(const std::string& id) const
	{
	for (const WMPGLineupPlayerImpact& impact : impacts)
		if (impact.id == id)
			return &impact;
	return nullptr;
	}

// --- Mesure : cout d'une paire de titulaires du meme club ------------------------
// Deux equipes types (3-4-3), chaque joueur dans un club different. On place ensuite deux
// de nos titulaires dans le meme club (meme match reel, meme cote), sans changer leur niveau,
// et on compare les points attendus. Tirages communs : seule la correlation change.
std::string WMPGMeasureSameClubPairs(int scenarios)
	{
	auto Format = [](const char* format, auto... values)
		{
		char buffer[512];
		std::snprintf(buffer, sizeof(buffer), format, values...);
		return std::string(buffer);
		};

	const Settings settings;

	struct PairCase { const char* label; std::vector<int> slots; };
	const std::vector<PairCase> cases =
		{
			{ "Gardien + defenseur", { 0, 1 } },
			{ "Gardien + milieu", { 0, 4 } },
			{ "Gardien + attaquant", { 0, 8 } },
			{ "Defenseur + defenseur", { 1, 2 } },
			{ "Defenseur + milieu", { 1, 4 } },
			{ "Defenseur + attaquant", { 1, 8 } },
			{ "Milieu + milieu", { 4, 5 } },
			{ "Milieu + attaquant", { 4, 8 } },
			{ "Attaquant + attaquant", { 8, 9 } },
			{ "Gardien + 2 defenseurs", { 0, 1, 2 } },
			{ "3 defenseurs", { 1, 2, 3 } },
			{ "Milieu + 2 attaquants", { 4, 8, 9 } },
		};

	// Niveaux types d'un titulaire par poste.
	const double meanRating[] = { 5.3, 5.0, 5.3, 5.2 };
	const double goalRate[] = { 0.0, 0.05, 0.15, 0.30 };
	const double clubGoals = 1.3;
	const WMPGPlayerPosition lines[11] =
		{
		WMPGPlayerPosition::Goalkeeper,
		WMPGPlayerPosition::Defender, WMPGPlayerPosition::Defender, WMPGPlayerPosition::Defender,
		WMPGPlayerPosition::Midfielder, WMPGPlayerPosition::Midfielder, WMPGPlayerPosition::Midfielder, WMPGPlayerPosition::Midfielder,
		WMPGPlayerPosition::Forward, WMPGPlayerPosition::Forward, WMPGPlayerPosition::Forward
		};

	std::ostringstream report;
	report << "Cout d'une paire de titulaires du meme club (points de match par journee, " << scenarios << " tirages par cas)\n";
	report << "Forces : ecart de note moyen entre nous et l'adversaire.\n\n";

	const double strengths[] = { -0.4, 0.0, 0.4 };
	std::vector<double> totals(cases.size(), 0.0);

	for (const double strength : strengths)
		{
		WMPGMatch match;
		std::vector<WMPGLineupForecast> forecasts;
		std::vector<FixtureForecast> fixtures;
		WMPGTeamSheet sheets[2];

		for (int team = 0; team < 2; ++team)
			{
			sheets[team].composition = "343";
			for (int slot = 0; slot < 11; ++slot)
				{
				const int line = static_cast<int>(lines[slot]);

				WMPGMatchPlayer player;
				player.id = std::to_string(team) + "_" + std::to_string(slot);
				player.name = player.id;
				player.clubId = player.id;
				player.position = lines[slot];
				const int index = match.AddPlayer(player);
				sheets[team].starters.push_back(index);

				// Un match reel par joueur (club adverse fictif).
				FixtureForecast fixture;
				fixture.homeClubId = player.id;
				fixture.homeGoals = clubGoals;
				fixture.awayGoals = clubGoals;
				fixtures.push_back(fixture);

				WMPGLineupForecast forecast;
				forecast.id = player.id;
				forecast.position = lines[slot];
				forecast.playProbability = 1.0;
				forecast.meanRating = meanRating[line] + (team == 0 ? strength : 0.0);
				forecast.baseRating = forecast.meanRating;
				forecast.ratingDeviation = 1.1;
				forecast.residualDeviation = 1.1 * settings.residualFactor;
				forecast.goalRate = goalRate[line];
				forecast.fixture = static_cast<int>(fixtures.size()) - 1;
				forecast.home = true;
				forecast.expectedGoalsFor = clubGoals;
				forecast.expectedGoalsAgainst = clubGoals;
				forecast.clubGoalsFor = clubGoals;
				forecast.clubGoalsAgainst = clubGoals;
				forecast.concededSensitivity = settings.concededSensitivity[line];
				forecast.scoredSensitivity = settings.scoredSensitivity[line];
				forecasts.push_back(forecast);
				}
			}

		match.home = sheets[0];
		match.away = sheets[1];
		match.home.teamId = "moi";
		match.away.teamId = "adversaire";

		Simulator reference(match, true, scenarios, forecasts, fixtures, settings, nullptr);
		const WMPGLineupEvaluation base = reference.Evaluate(sheets[0], sheets[1]);
		report << Format("Force %+.1f : %.3f pts attendus (V %.0f%% N %.0f%% D %.0f%%)\n", strength, base.expectedPoints, base.win * 100, base.draw * 100, base.loss * 100);

		for (std::size_t c = 0; c < cases.size(); ++c)
			{
			std::vector<WMPGLineupForecast> grouped = forecasts;
			const int first = sheets[0].starters[cases[c].slots.front()];
			for (std::size_t s = 1; s < cases[c].slots.size(); ++s)
				grouped[sheets[0].starters[cases[c].slots[s]]].fixture = grouped[first].fixture;

			Simulator simulator(match, true, scenarios, grouped, fixtures, settings, nullptr);
			const double cost = base.expectedPoints - simulator.Evaluate(sheets[0], sheets[1]).expectedPoints;
			totals[c] += cost / std::size(strengths);
			report << Format("   %-24s : %+.4f\n", cases[c].label, cost);
			}
		report << "\n";
		}

	report << "Moyenne sur les forces :\n";
	for (std::size_t c = 0; c < cases.size(); ++c)
		report << Format("   %-24s : %+.4f pt de match par journee\n", cases[c].label, totals[c]);

	return report.str();
	}

// --- Backtest des previsions (--modeltest) ------------------------------------------------

WMPGMercatoDataSet WMPGTruncateSeason(const WMPGMercatoDataSet& source, int gameweek)
	{
	WMPGMercatoDataSet data = source;
	data.matchDay.reset();
	// Bilans des clubs recalcules depuis les resultats anterieurs (le bilan fourni couvre toute la saison).
	for (auto& [id, club] : data.clubs) club.currentSeason = {};
	WMPGTruncateClubElo(data, gameweek);
	for (WMPGFixture& fixture : data.fixtures)
		if (fixture.gameweek >= gameweek)
			{
			fixture.homeScore.reset();
			fixture.awayScore.reset();
			}

	for (WMPGPlayerProfile& player : data.players)
		{
		// Statut publie par MPG avant la journee (connu avant le match) ; disponible si l'historique n'est pas charge.
		player.availability = WMPGAvailabilityFromMpgStatus(player.currentSeason.StatusAt(gameweek));
		player.externalStatus.reset();
		player.lastMatchEvent.reset();
		player.mpgAvailability.reset();
		player.forcedPlayProbability.reset();
		WMPGPlayerSeasonStats& season = player.currentSeason;
		if (!season.matchesComplete) { season={}; continue; }
		season.minutes=season.assists=season.cleanSheets=0;

		std::vector<WMPGPlayerMatchStats> kept;
		for (const WMPGPlayerMatchStats& entry : season.matches)
			if (entry.gameweek < gameweek) kept.push_back(entry);
		season.matches = std::move(kept);
		// Statuts publies : seulement ceux des journees deja jouees (aucune information future).
		std::erase_if(season.statusHistory, [&](const auto& entry) { return entry.first >= gameweek; });
		season.statusHistoryGameweeks = std::min(season.statusHistoryGameweeks, std::max(0, gameweek - 1));

		season.clubMatches = static_cast<int>(season.matches.size());
		season.matchesPlayed = season.matchesStarted = season.goals = season.penaltyGoals = season.assists = 0;
		double sum = 0.0;
		for (const WMPGPlayerMatchStats& entry : season.matches)
			{
			if (!entry.rating) continue;
			season.minutes+=entry.minutes;
			season.cleanSheets+=entry.cleanSheet ? 1 : 0;
			season.assists+=entry.assists;
			season.matchesPlayed++;
			season.matchesStarted += entry.started ? 1 : 0;
			season.goals += entry.goals;
			season.penaltyGoals += entry.penaltyGoals;
			sum += *entry.rating;
			}
		season.averageRating = season.matchesPlayed > 0 ? std::optional<double>(sum / season.matchesPlayed) : std::nullopt;
		}
	return data;
	}

namespace
	{
	struct BacktestRecord
		{
		int gameweek = 0;
		int line = 0;
		bool home = false;
		// Prevision.
		double play = 0.0, mean = 0.0, base = 0.0, goalRate = 0.0, variance = 0.0;
		double clubGoalsFor = 0.0, clubGoalsAgainst = 0.0, expectedFor = 0.0, expectedAgainst = 0.0;
		double naive = -1.0;    // Moyenne brute de la saison jusque-la (-1 : aucune note).
		bool injuryReturn = false;   // A manque des matchs de la saison sur blessure (mesure de presence a part).
		// Reel.
		bool unavailable = false;
		bool played = false;
		double rating = 0.0;
		int goals = 0;
		int scored = 0, conceded = 0;
		};

	// Moindres carres : resout (X'X) b = X'y par elimination de Gauss.
	std::vector<double> LeastSquares(const std::vector<std::vector<double>>& rows, const std::vector<double>& y)
		{
		const std::size_t k = rows.empty() ? 0 : rows[0].size();
		std::vector<std::vector<double>> a(k, std::vector<double>(k + 1, 0.0));
		for (std::size_t r = 0; r < rows.size(); ++r)
			for (std::size_t i = 0; i < k; ++i)
				{
				for (std::size_t j = 0; j < k; ++j) a[i][j] += rows[r][i] * rows[r][j];
				a[i][k] += rows[r][i] * y[r];
				}
		for (std::size_t i = 0; i < k; ++i)
			{
			std::size_t pivot = i;
			for (std::size_t j = i + 1; j < k; ++j) if (std::fabs(a[j][i]) > std::fabs(a[pivot][i])) pivot = j;
			std::swap(a[i], a[pivot]);
			if (std::fabs(a[i][i]) < 1e-12) return std::vector<double>(k, 0.0);
			for (std::size_t j = 0; j < k; ++j)
				if (j != i)
					{
					const double f = a[j][i] / a[i][i];
					for (std::size_t c = i; c <= k; ++c) a[j][c] -= f * a[i][c];
					}
			}
		std::vector<double> b(k);
		for (std::size_t i = 0; i < k; ++i) b[i] = a[i][k] / a[i][i];
		return b;
		}
	}

std::string WMPGRunModelBacktest(const WMPGMercatoDataSet& dataSet, const std::vector<WMPGBacktestLineup>& lineups, int firstGameweek, int lastGameweek,
	const std::map<std::string, double>& overrides, bool summaryOnly, const std::string& label)
	{
	auto Format = [](const char* format, auto... values)
		{
		char buffer[512];
		std::snprintf(buffer, sizeof(buffer), format, values...);
		return std::string(buffer);
		};

	WMPGMonteCarloLineupOptimizer optimizer;
	for (const auto& [id, value] : overrides) optimizer.GetParameters().Set(id, value);
	const Settings settings = ReadSettings(optimizer.GetParameters());
	const char* lineNames[] = { "G", "D", "M", "A" };

	int lastPlayed = 0;
	for (const WMPGFixture& fixture : dataSet.fixtures)
		if (fixture.IsPlayed()) lastPlayed = std::max(lastPlayed, fixture.gameweek);
	if (lastGameweek > 0) lastPlayed = std::min(lastPlayed, lastGameweek);

	auto ClubFullName = [](const WMPGMercatoDataSet& data, const std::string& id) { const WMPGClubProfile* club = data.FindClub(id); return club ? club->name : id; };
	struct FixtureRecord { int gameweek; double predictedHome, predictedAway; int home, away; std::string homeClub, awayClub, date; };
	std::vector<FixtureRecord> fixtureRecords;
	int eloClubsMin = 1 << 20;
	std::vector<BacktestRecord> records;
	std::map<std::pair<int, std::string>, std::size_t> recordIndex;

	int empiricalN=0, ratedN=0;
	double brier=0, ratingSq=0, expectedGoals=0, actualGoals=0;
	int detailed = 0;
	for (const WMPGPlayerProfile& player : dataSet.players) detailed += player.currentSeason.matchesComplete ? 1 : 0;

	for (int gameweek = firstGameweek; gameweek <= lastPlayed; ++gameweek)
		{
		const WMPGMercatoDataSet truncated = WMPGTruncateSeason(dataSet, gameweek);
		WMPGMatchDay day;
		day.realGameweek = gameweek;
		const Forecaster forecaster(truncated, day, settings);
		eloClubsMin = std::min(eloClubsMin, forecaster.EloClubs());
		if (!forecaster.HasFixtures()) continue;

		// Controle separe du modele effectivement tire, sans remplacer les estimations analytiques.
		std::map<std::string,WMPGBank::PlayerSummary> empirical;
		if(settings.useBank && detailed)
			{
			Settings model=settings;
			model.seed+=7919*(gameweek%10000);
			Universe history;
			history.Build(truncated,gameweek,forecaster,false);
			for(const auto& [index,group]:history.fixtures)
				{
				if(index<0) continue;
				const MatchSource source(history,index,forecaster.GetFixtures(),model);
				std::vector<WMPGBank::PlayerSummary*> sums;
				for(const auto* f:group) sums.push_back(&empirical[f->id]);
				for(int start=0;start<model.simulations;start+=WMPGBank::Block)
					{
					const auto page=source.Get(start/WMPGBank::Block,WMPGBank::Action::Generate,nullptr);
					for(int j=0;j<std::min(WMPGBank::Block,model.simulations-start);++j)
						for(std::size_t k=0;k<sums.size();++k) sums[k]->Add((*page)[j*(sums.size()+2)+k+2]);
					}
				}
			}
		// Matchs reels : score prevu / reel.
		std::map<std::string, std::pair<int, int>> clubGoals;   // Club -> (marques, encaisses) reels.
		for (const WMPGFixture& fixture : dataSet.fixtures)
			if (fixture.gameweek == gameweek && fixture.IsPlayed())
				{
				clubGoals[fixture.homeClubId] = { *fixture.homeScore, *fixture.awayScore };
				clubGoals[fixture.awayClubId] = { *fixture.awayScore, *fixture.homeScore };
				for (const FixtureForecast& forecast : forecaster.GetFixtures())
					if (forecast.homeClubId == fixture.homeClubId && forecast.awayClubId == fixture.awayClubId)
						fixtureRecords.push_back({ gameweek, forecast.homeGoals, forecast.awayGoals, *fixture.homeScore, *fixture.awayScore,
							ClubFullName(dataSet, fixture.homeClubId), ClubFullName(dataSet, fixture.awayClubId), fixture.date });
				}

		for (std::size_t p = 0; p < dataSet.players.size(); ++p)
			{
			const WMPGPlayerProfile& full = dataSet.players[p];
			if (!full.currentSeason.matchesComplete) continue;

			const auto actual = std::find_if(full.currentSeason.matches.begin(), full.currentSeason.matches.end(), [&](const WMPGPlayerMatchStats& e) { return e.gameweek == gameweek; });
			if (actual == full.currentSeason.matches.end()) continue;

			const WMPGLineupForecast forecast = forecaster.Forecast(truncated.players[p]);
			// Transfert en cours de saison : le club actuel n'est pas celui de la journee.
			if (forecast.fixture < 0 || forecast.opponentClubId != actual->opponentClubId) continue;
			const auto goals = clubGoals.find(full.clubId);
			if (goals == clubGoals.end()) continue;

			BacktestRecord record;
			record.gameweek = gameweek;
			record.line = Line(full.position);
			record.home = forecast.home;
			record.play = forecast.playProbability;
			record.injuryReturn = forecast.breakdown.injuredMatches > 0;
			record.mean = forecast.meanRating;
			record.base = forecast.baseRating;
			record.goalRate = forecast.goalRate;
			record.clubGoalsFor = forecast.clubGoalsFor;
			record.clubGoalsAgainst = forecast.clubGoalsAgainst;
			record.expectedFor = forecast.expectedGoalsFor;
			record.expectedAgainst = forecast.expectedGoalsAgainst;
			// Variance simulee : residu individuel + score du match reel + buts du joueur + arrondi au demi-point.
			record.variance = forecast.residualDeviation * forecast.residualDeviation
				+ forecast.concededSensitivity * forecast.concededSensitivity * forecast.expectedGoalsAgainst
				+ forecast.scoredSensitivity * forecast.scoredSensitivity * forecast.expectedGoalsFor
				+ settings.ratingPerGoal * settings.ratingPerGoal * forecast.goalRate + 0.25 * 0.25 / 3.0;
			if (truncated.players[p].currentSeason.averageRating) record.naive = *truncated.players[p].currentSeason.averageRating;

			record.unavailable = actual->Unavailable();
			record.played = actual->rating.has_value();
			record.rating = actual->rating.value_or(0.0);
			record.goals = actual->goals;
			record.scored = goals->second.first;
			record.conceded = goals->second.second;

			if(const auto it=empirical.find(full.id);it!=empirical.end())
				{
				const auto& sim=it->second;
				const double prediction=double(sim.played)/settings.simulations;
				brier+=std::pow(prediction-(record.played ? 1 : 0),2);
				expectedGoals+=double(sim.goals)/settings.simulations;
				actualGoals+=record.goals;
				++empiricalN;
				if(record.played && sim.played)
					{
					ratingSq+=std::pow(sim.sum/sim.played-record.rating,2);
					++ratedN;
					}
				}
			recordIndex[{ gameweek, full.id }] = records.size();
			records.push_back(record);
			}
		}

	// --- Resume (comparaison de jeux de parametres) ---------------------------------------
	std::string summary;
	{
	auto slope = [](const std::vector<std::pair<double, double>>& points)
		{
		double mx = 0, my = 0;
		for (const auto& [x, y] : points) { mx += x; my += y; }
		if (points.empty()) return 0.0;
		mx /= points.size(); my /= points.size();
		double sxy = 0, sxx = 0;
		for (const auto& [x, y] : points) { sxy += (x - mx) * (y - my); sxx += (x - mx) * (x - mx); }
		return sxx > 0 ? sxy / sxx : 0.0;
		};

	// Matchs reels.
	std::vector<std::pair<double, double>> fixturePoints;
	double fixtureTotal = 0;
	for (const auto& f : fixtureRecords) { fixturePoints.push_back({ f.predictedHome, double(f.home) }); fixturePoints.push_back({ f.predictedAway, double(f.away) }); fixtureTotal += f.home + f.away; }
	const double fixtureMean = fixturePoints.empty() ? 0.0 : fixtureTotal / fixturePoints.size();
	double fixtureSq = 0, constantSq = 0;
	for (const auto& [p, a] : fixturePoints) { fixtureSq += (a - p) * (a - p); constantSq += (a - fixtureMean) * (a - fixtureMean); }
	const double fixtureN = static_cast<double>(std::max<std::size_t>(1, fixturePoints.size()));

	// Joueurs : tous, et titulaires choisis dans les ligues MPG.
	std::set<std::size_t> fieldedIndices;
	for (const WMPGBacktestLineup& lineup : lineups)
		for (const std::string& id : lineup.mine)
			if (const auto found = recordIndex.find({ lineup.realGameweek, id }); found != recordIndex.end())
				fieldedIndices.insert(found->second);

	struct PlayerSummary { int n = 0; double bias = 0, rmse = 0, slope = 0, goalRatio = 0, deviance = 0, topGoalRatio = 0; };
	auto summarize = [&](auto include)
		{
		PlayerSummary s;
		std::vector<std::pair<double, double>> points;
		double sq = 0, predictedGoals = 0, goals = 0, deviance = 0, topPredicted = 0, topGoals = 0;
		int goalN = 0;
		for (std::size_t i = 0; i < records.size(); ++i)
			{
			const BacktestRecord& r = records[i];
			if (!r.played || !include(i)) continue;
			s.n++;
			s.bias += r.rating - r.mean;
			sq += (r.rating - r.mean) * (r.rating - r.mean);
			points.push_back({ r.mean, r.rating });
			if (r.line > 0)
				{
				const double mu = std::max(1e-4, r.goalRate);
				predictedGoals += mu; goals += r.goals; goalN++;
				deviance += 2.0 * ((r.goals > 0 ? r.goals * std::log(r.goals / mu) : 0.0) - (r.goals - mu));
				if (r.goalRate >= 0.3) { topPredicted += mu; topGoals += r.goals; }
				}
			}
		if (s.n > 0) { s.bias /= s.n; s.rmse = std::sqrt(sq / s.n); }
		s.slope = slope(points);
		s.goalRatio = predictedGoals > 0 ? goals / predictedGoals : 0.0;
		s.deviance = goalN > 0 ? deviance / goalN : 0.0;
		s.topGoalRatio = topPredicted > 0 ? topGoals / topPredicted : 0.0;
		return s;
		};
	const PlayerSummary all = summarize([](std::size_t) { return true; });
	const PlayerSummary fielded = summarize([&](std::size_t i) { return fieldedIndices.count(i) > 0; });

	char buffer[1024];
	std::snprintf(buffer, sizeof(buffer),
		"%-14s J%d-J%d | clubs : EQM %.3f (cst %.3f) pente %.2f | notes tous : biais %+.3f EQ %.3f pente %.2f | buts tous : reel/prevu %.2f (>=0.3 : %.2f) deviance %.4f"
		" | MPG : notes biais %+.3f EQ %.3f pente %.2f, buts reel/prevu %.2f (>=0.3 : %.2f) deviance %.4f\n",
		label.c_str(), firstGameweek, lastPlayed, fixtureSq / fixtureN, constantSq / fixtureN, slope(fixturePoints),
		all.bias, all.rmse, all.slope, all.goalRatio, all.topGoalRatio, all.deviance,
		fielded.bias, fielded.rmse, fielded.slope, fielded.goalRatio, fielded.topGoalRatio, fielded.deviance);
	summary = buffer;

	// Presence (probabilite d'avoir une note) : Brier et log-loss, hors joueurs absents connus (blesses / suspendus du jour).
	auto presence = [&](auto include)
		{
		int n = 0; double b = 0, l = 0, predicted = 0, actual = 0;
		for (std::size_t i = 0; i < records.size(); ++i)
			{
			const BacktestRecord& r = records[i];
			if (r.unavailable || !include(i)) continue;
			const double p = std::clamp(r.play, 0.01, 0.99);
			const double y = r.played ? 1.0 : 0.0;
			b += (r.play - y) * (r.play - y);
			l -= y * std::log(p) + (1 - y) * std::log(1 - p);
			predicted += r.play; actual += y; n++;
			}
		return n ? Format("Brier %.4f log-loss %.4f prevu/reel %.0f/%.0f (n %d)", b / n, l / n, predicted, actual, n) : std::string("n 0");
		};
	summary += "      presence tous : " + presence([](std::size_t) { return true; })
		+ " | retours de blessure : " + presence([&](std::size_t i) { return records[i].injuryReturn; })
		+ " | MPG : " + presence([&](std::size_t i) { return fieldedIndices.count(i) > 0; }) + "\n";

	// Par ligne : pente note prevue -> reelle (1 = ecarts entre joueurs justes, < 1 = surestimes), EQ.
	summary += "      notes par ligne (pente / EQ) :";
	for (int line = 0; line < 4; ++line)
		{
		const PlayerSummary s = summarize([&](std::size_t i) { return records[i].line == line; });
		summary += Format("  %c %.2f / %.3f", "GDMA"[line], s.slope, s.rmse);
		}
	summary += "\n";
	}
	const std::string bankReport=empiricalN ? Format("Banque : %d joueur-matchs, Brier presence %.4f, RMSE notes %.4f (%d), buts reels %.0f / simules %.1f\n",
		empiricalN,brier/empiricalN,std::sqrt(ratingSq/std::max(1,ratedN)),ratedN,actualGoals,expectedGoals) : "";
	if (summaryOnly) return summary+bankReport;

	std::ostringstream report;
	report << bankReport;
	report << "=== Backtest des previsions (donnees anterieures a chaque journee) ===\n";
	report << Format("Journees reelles J%d a J%d, %d joueurs avec detail, %zu previsions joueur-match, %zu matchs reels.\n", firstGameweek, lastPlayed, detailed, records.size(), fixtureRecords.size());
	report << Format("Force des clubs : %s.\n", eloClubsMin > 0 && eloClubsMin < (1 << 20) ? Format("a priori ClubElo (au moins %d clubs notes par journee)", eloClubsMin).c_str() : "resultats de la saison seuls (pas de ClubElo)");
	report << "Statuts MPG (blessures...) inconnus a posteriori : tous les joueurs sont prevus disponibles.\n\n";

	// --- 1. Matchs reels -----------------------------------------------------------------
	{
	double ph = 0, pa = 0, ah = 0, aa = 0, sq = 0, sqNaive = 0;
	double total = 0;
	for (const auto& f : fixtureRecords) { total += f.home + f.away; }
	const double n = static_cast<double>(fixtureRecords.size());
	const double average = n > 0 ? total / (2 * n) : 0.0;
	for (const auto& f : fixtureRecords)
		{
		ph += f.predictedHome; pa += f.predictedAway; ah += f.home; aa += f.away;
		sq += (f.home - f.predictedHome) * (f.home - f.predictedHome) + (f.away - f.predictedAway) * (f.away - f.predictedAway);
		sqNaive += (f.home - average) * (f.home - average) + (f.away - average) * (f.away - average);
		}
	report << "--- 1. Matchs reels : buts par equipe ---\n";
	if (n > 0)
		{
		report << Format("  Domicile  : prevu %.3f, reel %.3f (ecart %+.3f, +-%.3f)\n", ph / n, ah / n, ah / n - ph / n, 2.0 * std::sqrt(ah / n / n));
		report << Format("  Exterieur : prevu %.3f, reel %.3f (ecart %+.3f, +-%.3f)\n", pa / n, aa / n, aa / n - pa / n, 2.0 * std::sqrt(aa / n / n));
		report << Format("  Rapport dom/ext reel %.2f (modele : homeGoalFactor/awayGoalFactor = %.2f)\n", aa > 0 ? ah / aa : 0.0, settings.homeGoalFactor / settings.awayGoalFactor);
		report << Format("  Erreur quadratique moyenne : modele %.3f, moyenne constante %.3f (Poisson pur : ~variance = moyenne %.2f)\n", sq / (2 * n), sqNaive / (2 * n), average);

		// Calibration par tranche de buts prevus.
		std::vector<std::pair<double, int>> all;
		for (const auto& f : fixtureRecords) { all.push_back({ f.predictedHome, f.home }); all.push_back({ f.predictedAway, f.away }); }
		std::sort(all.begin(), all.end());
		report << "  Par quart de buts prevus :";
		for (int q = 0; q < 4; ++q)
			{
			const std::size_t from = all.size() * q / 4, to = all.size() * (q + 1) / 4;
			double p = 0, a = 0;
			for (std::size_t i = from; i < to; ++i) { p += all[i].first; a += all[i].second; }
			const double m = static_cast<double>(to - from);
			if (m > 0) report << Format("  [%.2f -> %.2f]", p / m, a / m);
			}
		report << "  (prevu -> reel)\n\n";

		// Detail par match (comparaison avec des sources externes) : MATCH;journee;date;domicile;exterieur;prevu dom;prevu ext;buts dom;buts ext
		for (const auto& f : fixtureRecords)
			report << Format("MATCH;%d;%s;%s;%s;%.3f;%.3f;%d;%d\n", f.gameweek, f.date.c_str(), f.homeClub.c_str(), f.awayClub.c_str(),
				f.predictedHome, f.predictedAway, f.home, f.away);
		report << "\n";
		}
	}

	// --- 2. Joueurs ------------------------------------------------------------------------
	auto playerReport = [&](const std::vector<const BacktestRecord*>& set, const char* title)
		{
		report << title;

		// Probabilite d'avoir une note (joueurs disponibles).
		{
		const double edges[] = { 0.0, 0.1, 0.3, 0.5, 0.7, 0.9, 0.95, 0.999, 1.01 };
		int unavailable = 0;
		for (const auto* r : set) unavailable += r->unavailable ? 1 : 0;
		for (const bool all : { false, true })
			{
			report << (all ? "  Probabilite d'avoir une note (tous, blesses/suspendus du jour compris) :\n   " : "  Probabilite d'avoir une note (dispo) : [prevu -> reel (n)]\n   ");
			for (int b = 0; b + 1 < static_cast<int>(std::size(edges)); ++b)
				{
				double p = 0, a = 0; int n = 0;
				for (const auto* r : set)
					if ((all || !r->unavailable) && r->play >= edges[b] && r->play < edges[b + 1]) { p += r->play; a += r->played ? 1 : 0; n++; }
				if (n > 0) report << Format(" [%.3f -> %.3f (%d)]", p / n, a / n, n);
				}
			report << "\n";
			}
		report << Format("   (%d joueur-matchs blesses/suspendus)\n", unavailable);
		}

		// Note quand il joue, par ligne.
		report << "  Note quand il joue :  n    prevue  reelle   ecart  (+-)    RMSE  RMSE naif  z ecart-type\n";
		for (int line = -1; line < 4; ++line)
			{
			double p = 0, a = 0, sq = 0, sqNaive = 0, z2 = 0; int n = 0, nNaive = 0;
			for (const auto* r : set)
				if (r->played && (line < 0 || r->line == line))
					{
					n++; p += r->mean; a += r->rating;
					sq += (r->rating - r->mean) * (r->rating - r->mean);
					z2 += (r->rating - r->mean) * (r->rating - r->mean) / r->variance;
					if (r->naive >= 0) { nNaive++; sqNaive += (r->rating - r->naive) * (r->rating - r->naive); }
					}
			if (n == 0) continue;
			const double rmse = std::sqrt(sq / n);
			report << Format("    %-4s           %6d  %6.3f  %6.3f  %+6.3f  %.3f  %6.3f  %6.3f     %5.2f\n", line < 0 ? "tous" : lineNames[line], n, p / n, a / n, a / n - p / n,
				2.0 * rmse / std::sqrt(static_cast<double>(n)), rmse, nNaive > 0 ? std::sqrt(sqNaive / nNaive) : 0.0, std::sqrt(z2 / n));
			}

		// Note par tranche de note prevue : pente (sur- ou sous-dispersion des previsions).
		{
		const double edges[] = { 0.0, 4.5, 5.0, 5.5, 6.0, 10.0 };
		report << "  Note par tranche de note prevue : [prevue -> reelle (n)]\n   ";
		for (int b = 0; b + 1 < static_cast<int>(std::size(edges)); ++b)
			{
			double p = 0, a = 0; int n = 0;
			for (const auto* r : set) if (r->played && r->mean >= edges[b] && r->mean < edges[b + 1]) { p += r->mean; a += r->rating; n++; }
			if (n > 0) report << Format(" [%.2f -> %.2f (%d)]", p / n, a / n, n);
			}
		report << "\n";
		}

		// Domicile / exterieur.
		for (const bool home : { true, false })
			{
			double p = 0, a = 0; int n = 0;
			for (const auto* r : set) if (r->played && r->home == home) { p += r->mean; a += r->rating; n++; }
			if (n > 0) report << Format("  Note a %-9s : prevue %.3f, reelle %.3f, ecart %+.3f (%d)\n", home ? "domicile" : "exterieur", p / n, a / n, a / n - p / n, n);
			}

		// Buts reels quand il joue.
		report << "  Buts reels quand il joue :  n    prevus/match  reels/match  reel/prevu  (+-)\n";
		for (int line = 1; line <= 4; ++line)
			{
			const int target = line == 4 ? -1 : line;
			double p = 0, a = 0; int n = 0;
			for (const auto* r : set) if (r->played && (target < 0 ? r->line > 0 : r->line == target)) { p += r->goalRate; a += r->goals; n++; }
			if (n == 0 || p <= 0) continue;
			report << Format("    %-4s           %6d     %.4f       %.4f       %.2f   %.2f\n", target < 0 ? "tous" : lineNames[target], n, p / n, a / n, a / p, 2.0 * std::sqrt(std::max(a, 1.0)) / p);
			}
		{
		const double edges[] = { 0.0, 0.05, 0.1, 0.2, 0.35, 5.0 };
		report << "  Buts par tranche de buts prevus : [prevus -> reels (n)]\n   ";
		for (int b = 0; b + 1 < static_cast<int>(std::size(edges)); ++b)
			{
			double p = 0, a = 0; int n = 0;
			for (const auto* r : set) if (r->played && r->line > 0 && r->goalRate >= edges[b] && r->goalRate < edges[b + 1]) { p += r->goalRate; a += r->goals; n++; }
			if (n > 0) report << Format(" [%.3f -> %.3f (%d)]", p / n, a / n, n);
			}
		report << "\n";
		}
		};

	std::vector<const BacktestRecord*> everyone;
	for (const BacktestRecord& record : records) everyone.push_back(&record);
	playerReport(everyone, "--- 2. Tous les joueurs du championnat ---\n");

	// Sensibilites de la note au score du match reel (moindres carres, par ligne) :
	// note - note de base = c + s_enc x (encaisses habituels - encaisses) + s_marq x (marques - marques habituels) + s_but x (buts du joueur - attendus).
	report << "  Sensibilites mesurees (parametres du modele entre parentheses) :\n";
	for (int line = 0; line < 4; ++line)
		{
		std::vector<std::vector<double>> rows;
		std::vector<double> y;
		for (const BacktestRecord& r : records)
			if (r.played && r.line == line)
				{
				if (line == 0) rows.push_back({ 1.0, r.clubGoalsAgainst - r.conceded, r.scored - r.clubGoalsFor });  // Gardien : pas de buts.
				else rows.push_back({ 1.0, r.clubGoalsAgainst - r.conceded, r.scored - r.clubGoalsFor, r.goals - r.goalRate });
				y.push_back(r.rating - r.base);
				}
		if (rows.size() < 30) continue;
		const std::vector<double> b = LeastSquares(rows, y);
		double residual = 0.0;
		for (std::size_t i = 0; i < rows.size(); ++i)
			{
			double fit = 0.0;
			for (std::size_t j = 0; j < b.size(); ++j) fit += b[j] * rows[i][j];
			residual += (y[i] - fit) * (y[i] - fit);
			}
		report << Format("    %s (n %zu) : constante %+.3f, par but encaisse %.3f (%.2f), par but marque par le club %.3f (%.2f), par but du joueur %.3f (%.2f), ecart-type residuel %.3f\n",
			lineNames[line], rows.size(), b[0], b[1], settings.concededSensitivity[line], b[2], settings.scoredSensitivity[line], b.size() > 3 ? b[3] : 0.0, line == 0 ? 0.0 : settings.ratingPerGoal,
			std::sqrt(residual / std::max<std::size_t>(1, rows.size() - b.size())));
		}
	report << "\n";

	// --- 3. Compos MPG reelles ----------------------------------------------------------------
	if (!lineups.empty())
		{
		std::vector<const BacktestRecord*> fielded;
		struct Team { double predictedGoals = 0, goals = 0, predictedRating = 0, rating = 0; int players = 0; };
		std::vector<std::pair<Team, Team>> teams;
		int missing = 0;

		for (const WMPGBacktestLineup& lineup : lineups)
			{
			auto collect = [&](const std::vector<std::string>& ids, Team& team, bool keep)
				{
				for (const std::string& id : ids)
					{
					const auto found = recordIndex.find({ lineup.realGameweek, id });
					if (found == recordIndex.end()) { missing++; continue; }
					const BacktestRecord& r = records[found->second];
					if (keep) fielded.push_back(&r);
					if (!r.played) continue;
					team.predictedGoals += r.line > 0 ? r.goalRate : 0.0;
					team.goals += r.goals;
					team.predictedRating += r.mean;
					team.rating += r.rating;
					team.players++;
					}
				};
			Team mine, theirs;
			collect(lineup.mine, mine, true);
			collect(lineup.theirs, theirs, false);
			if (mine.players > 0 && theirs.players > 0) teams.push_back({ mine, theirs });
			}

		report << Format("--- 3. Joueurs alignes dans les ligues MPG (%zu compos, %zu joueur-matchs, %d sans prevision) ---\n", lineups.size(), fielded.size(), missing);
		report << "Selection : les coachs alignent les joueurs qu'ils jugent les meilleurs ; un ecart ici et pas en 2 = biais de selection.\n";
		playerReport(fielded, "");

		if (!teams.empty())
			{
			double pg = 0, g = 0, pc = 0, c = 0, pr = 0, rr = 0, sqG = 0, sqR = 0;
			for (const auto& [mine, theirs] : teams)
				{
				pg += mine.predictedGoals; g += mine.goals; pc += theirs.predictedGoals; c += theirs.goals;
				pr += mine.predictedRating / mine.players; rr += mine.rating / mine.players;
				sqG += (mine.goals - mine.predictedGoals) * (mine.goals - mine.predictedGoals);
				const double dr = mine.rating / mine.players - mine.predictedRating / mine.players;
				sqR += dr * dr;
				}
			const double n = static_cast<double>(teams.size());
			report << Format("  Par equipe MPG et par match (%d equipe-matchs, joueurs notes parmi les titulaires choisis) :\n", static_cast<int>(n));
			report << Format("    Buts reels marques   : prevus %.3f, reels %.3f, ecart %+.3f (+-%.3f), RMSE %.3f\n", pg / n, g / n, g / n - pg / n, 2.0 * std::sqrt(sqG / n / n), std::sqrt(sqG / n));
			report << Format("    Buts reels encaisses : prevus %.3f, reels %.3f, ecart %+.3f\n", pc / n, c / n, c / n - pc / n);
			report << Format("    Note moyenne         : prevue %.3f, reelle %.3f, ecart %+.3f (+-%.3f), RMSE %.3f\n", pr / n, rr / n, rr / n - pr / n, 2.0 * std::sqrt(sqR / n / n), std::sqrt(sqR / n));
			}
		}

	report << "\nResume : " << summary;
	return report.str();
	}
