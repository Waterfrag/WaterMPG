#include "WMPGEvaluationContext.h"

#include <algorithm>
#include <cmath>
#include <set>

namespace
	{
	constexpr double DEFAULT_GOALS_PER_TEAM_MATCH = 1.35;

	constexpr std::array<double, WMPG_POSITION_COUNT> DEFAULT_GOAL_PRIOR = { 0.0, 0.04, 0.12, 0.30 };
	constexpr double DEFAULT_RATING_PRIOR = 5.0;

	double Ratio(double numerator, double denominator)
		{
		return denominator > 0.0 ? numerator / denominator : 0.0;
		}

	// Lisse une valeur vers une valeur a priori, selon la taille de l'echantillon.
	double Shrink(double value, double sample, double prior, double shrinkSample)
		{
		if (sample + shrinkSample <= 0.0) return prior;
		return (value * sample + prior * shrinkSample) / (sample + shrinkSample);
		}

	struct ClubTotals
		{
		double matches = 0.0;
		double goalsFor = 0.0;
		double goalsAgainst = 0.0;
		};

	ClubTotals ToTotals(const WMPGClubSeasonStats& stats)
		{
		return { static_cast<double>(stats.Matches()), static_cast<double>(stats.GoalsFor()), static_cast<double>(stats.GoalsAgainst()) };
		}
	}

void WMPGEvaluationContext::DeclareParameters(WMPGParameterSet& parameters)
	{
	parameters.SetCurrentGroup("Donnees et saisons");

	parameters.AddInt("data.historyWindow", "Fenetre (journees)", 30, 1, 76,
		"Nombre de dernieres journees prises en compte, que le joueur ait joue ou non. Les journees de la saison precedente suivent celles de la saison en cours.");
	parameters.AddFloat("data.halfLife", "Demi-vie (journees)", 20.0, 0.0, 200.0,
		"Un match vieux de ce nombre de journees compte moitie moins dans la titularisation, la note et les buts (poids 2^(-anciennete / demi-vie)). 0 : tous les matchs de la fenetre comptent autant.");
	parameters.AddInt("data.recentMatchCount", "Matchs recents", 5, 1, 15,
		"Nombre de journees prises en compte pour la forme recente (titularisation et note).");
	parameters.AddFloat("data.recentStartWeight", "Poids titularisation recente", 0.35, 0.0, 1.0,
		"Part de la titularisation sur les derniers matchs dans le taux de titularisation final.");
	parameters.AddFloat("data.subAppearanceWeight", "Poids des entrees en jeu", 0.0, 0.0, 1.0,
		"Une entree en jeu compte pour cette part d'une titularisation dans la probabilite de jouer (un joueur entre en jeu a une note MPG). 0 : titularisations seules.");
	parameters.AddFloat("data.goalShrinkMatches", "Lissage buts (matchs)", 5.0, 0.0, 30.0,
		"Nombre de matchs 'fictifs' a la moyenne du poste ajoutes pour lisser le ratio de buts des petits echantillons.");
	parameters.AddFloat("data.ratingShrinkMatches", "Lissage note (matchs)", 3.0, 0.0, 30.0,
		"Nombre de matchs 'fictifs' a la moyenne du poste ajoutes pour lisser la note moyenne.");
	for (const char* key : { "G", "D", "M", "A" })
		parameters.AddFloat(std::string("data.ratingShrinkFactor.") + key, std::string("Lissage note : facteur ") + key, 1.0, 0.0, 30.0,
			"Multiplie le lissage de la note pour ce poste. Plus la note du poste est imprevisible d'apres la moyenne du joueur, plus il faut "
			"la tirer vers la moyenne du poste (gardien surtout : sa note depend de sa defense).");
	parameters.AddFloat("data.luckRemoval", "Chance du club retiree de la note", 0.0, 0.0, 1.0,
		"Part retiree de la note moyenne (saison en cours) de l'effet des buts encaisses et marques par son club au-dela de son niveau : "
		"un gardien dont la defense a peu encaisse n'est pas forcement meilleur. 0 = note brute, 1 = correction complete.");
	{
	const double conceded[] = { 0.75, 0.52, 0.26, 0.16 };
	const double scored[] = { 0.15, 0.25, 0.25, 0.22 };
	for (std::size_t position = 0; position < WMPG_POSITION_COUNT; ++position)
		{
		const std::string key(1, "GDMA"[position]);
		parameters.AddFloat("data.luckConceded." + key, "Chance : note par but encaisse " + key, conceded[position], 0.0, 1.5,
			"Note perdue pour chaque but encaisse par son club (sert a retirer la chance du club ; backtest : G 0,75, D 0,52, M 0,26, A 0,16).");
		parameters.AddFloat("data.luckScored." + key, "Chance : note par but marque " + key, scored[position], 0.0, 1.5,
			"Note gagnee pour chaque but marque par son club hors ses buts (sert a retirer la chance du club ; backtest : G 0,15, D 0,25, M 0,25, A 0,22).");
		}
	}
	parameters.AddFloat("data.penaltyWeight", "Poids des penaltys", 1.0, 0.0, 1.0,
		"Valeur d'un but sur penalty par rapport a un but dans le jeu (0 : ignore les penaltys).");
	parameters.AddFloat("data.reliableMatchCount", "Matchs pour fiabilite max", 15.0, 1.0, 50.0,
		"Nombre de matchs joues (ponderes par leur anciennete) a partir duquel les donnees sont jugees fiables.");
	parameters.AddFloat("data.injuredStartFactor", "Facteur blesse", 0.4, 0.0, 1.0,
		"Multiplicateur applique a la titularisation d'un joueur blesse (la duree d'indisponibilite n'est pas connue).");
	parameters.AddFloat("data.absentStartFactor", "Facteur absent", 0.5, 0.0, 1.0,
		"Multiplicateur applique a la titularisation d'un joueur absent (selection, raison personnelle...).");
	parameters.AddFloat("data.uncertainStartFactor", "Facteur incertain", 0.85, 0.0, 1.0,
		"Multiplicateur applique a la titularisation d'un joueur incertain.");
	parameters.AddBool("data.statusHistory", "Historique des statuts MPG", true,
		"Retire des matchs du club, pour le taux de titularisation (les deux saisons), les journees ou MPG donnait le joueur blesse ou suspendu et ou il n'a pas joue.");

	parameters.SetCurrentGroup("Clubs et calendrier");

	parameters.AddFloat("club.shrinkMatches", "Lissage force des clubs (matchs)", 6.0, 0.0, 80.0,
		"Nombre de matchs 'fictifs' a la moyenne du championnat ajoutes pour lisser la force des clubs.");
	parameters.AddFloat("club.previousSeasonWeight", "Poids saison N-1 des clubs", 0.35, 0.0, 1.0,
		"Poids d'un match de la saison precedente dans la force des clubs. Le bilan N-1 est reconstruit depuis le pool de joueurs (buts des joueurs encore presents) : peu fiable.");
	parameters.AddFloat("club.eloScale", "ClubElo : buts par 100 points Elo", 0.16, 0.0, 0.6,
		"Force a priori des clubs d'apres le classement ClubElo : 100 points d'ecart multiplient l'attaque par exp(valeur) et la faiblesse defensive par exp(-valeur). "
		"0 = force estimee sur les seuls resultats (lissage et saison N-1 ci-dessus, aussi utilises si ClubElo est indisponible).");
	parameters.AddFloat("club.eloShrinkMatches", "ClubElo : poids de l.a priori (matchs)", 50.0, 0.0, 200.0,
		"Avec ClubElo : les buts reels du club, compares a ceux attendus face a ses adversaires, corrigent l'a priori Elo comme si celui-ci valait ce nombre de matchs.");
	parameters.AddFloat("club.homeAdvantage", "Avantage domicile", 1.15, 1.0, 1.6,
		"Rapport buts a domicile / buts a l'exterieur.");
	parameters.AddFloat("club.defenderCalendarAttackShare", "Part offensive calendrier defenseurs", 0.5, 0.0, 1.0,
		"Pour un defenseur : part du calendrier offensif (adversaires passoires) vs defensif (adversaires steriles).");

	parameters.SetCurrentGroup({});
	}

// Moyenne ponderee par les echantillons : (vN x nN + vN-1 x nN-1 x w) / (nN + nN-1 x w). 0 sans echantillon.
double WMPGEvaluationContext::Blend(double current, double currentSample, double previous, double previousSample, double previousSeasonWeight)
	{
	const double weightedPrevious = previousSample * previousSeasonWeight;
	const double total = currentSample + weightedPrevious;

	if (total <= 0.0) return 0.0;

	return (current * currentSample + previous * weightedPrevious) / total;
	}

void WMPGEvaluationContext::Build(const WMPGMercatoDataSet& dataSet, const WMPGParameterSet& parameters)
	{
	m_dataSet = &dataSet;

	m_history.window = parameters.GetInt("data.historyWindow");
	m_history.halfLife = parameters.Get("data.halfLife");
	m_recentMatchCount = parameters.GetInt("data.recentMatchCount");
	m_recentStartWeight = parameters.Get("data.recentStartWeight");
	m_subAppearanceWeight = parameters.Get("data.subAppearanceWeight");
	m_goalShrinkMatches = parameters.Get("data.goalShrinkMatches");
	m_ratingShrinkMatches = parameters.Get("data.ratingShrinkMatches");
	for (std::size_t position = 0; position < WMPG_POSITION_COUNT; ++position)
		m_ratingShrinkFactor[position] = parameters.Get(std::string("data.ratingShrinkFactor.") + "GDMA"[position]);
	m_luckRemoval = parameters.Get("data.luckRemoval");
	for (std::size_t position = 0; position < WMPG_POSITION_COUNT; ++position)
		{
		m_luckConceded[position] = parameters.Get(std::string("data.luckConceded.") + "GDMA"[position]);
		m_luckScored[position] = parameters.Get(std::string("data.luckScored.") + "GDMA"[position]);
		}
	m_penaltyWeight = parameters.Get("data.penaltyWeight");
	m_reliableMatchCount = parameters.Get("data.reliableMatchCount");
	m_injuredStartFactor = parameters.Get("data.injuredStartFactor");
	m_absentStartFactor = parameters.Get("data.absentStartFactor");
	m_uncertainStartFactor = parameters.Get("data.uncertainStartFactor");
	m_history.statusHistory = parameters.GetBool("data.statusHistory");
	m_clubShrinkMatches = parameters.Get("club.shrinkMatches");
	m_clubPreviousSeasonWeight = parameters.Get("club.previousSeasonWeight");
	m_clubEloScale = parameters.Get("club.eloScale");
	m_clubEloShrinkMatches = parameters.Get("club.eloShrinkMatches");
	m_homeAdvantage = parameters.Get("club.homeAdvantage");
	m_defenderCalendarAttackShare = parameters.Get("club.defenderCalendarAttackShare");

	m_lastPlayedGameweek = WMPGLastPlayedGameweek(dataSet.fixtures);

	m_clubs.clear();
	m_results.clear();
	m_neutralClub = {};
	m_neutralClub.windowMatches = dataSet.league.GameweekCount();
	m_neutralClub.windowKnownMatches = 0;

	BuildClubStrengths();
	BuildCalendar();
	BuildPositionPriors();
	}

void WMPGEvaluationContext::BuildClubStrengths()
	{
	const WMPGMercatoDataSet& dataSet = *m_dataSet;

	// Bilan saison en cours : celui fourni par la source, sinon reconstruit a partir des resultats.
	std::map<std::string, ClubTotals> fromFixtures;
	std::map<std::string, std::set<int>> playedGameweeks;

	for (const WMPGFixture& fixture : dataSet.fixtures)
		{
		if (!fixture.IsPlayed())
			continue;

		ClubTotals& home = fromFixtures[fixture.homeClubId];
		home.matches += 1.0;
		home.goalsFor += *fixture.homeScore;
		home.goalsAgainst += *fixture.awayScore;

		ClubTotals& away = fromFixtures[fixture.awayClubId];
		away.matches += 1.0;
		away.goalsFor += *fixture.awayScore;
		away.goalsAgainst += *fixture.homeScore;

		playedGameweeks[fixture.homeClubId].insert(fixture.gameweek);
		playedGameweeks[fixture.awayClubId].insert(fixture.gameweek);
		m_results[{ fixture.homeClubId, fixture.gameweek }] = { double(*fixture.homeScore), double(*fixture.awayScore), fixture.awayClubId };
		m_results[{ fixture.awayClubId, fixture.gameweek }] = { double(*fixture.awayScore), double(*fixture.homeScore), fixture.homeClubId };
		}

	std::set<std::string> clubIds;
	for (const auto& [id, club] : dataSet.clubs) clubIds.insert(id);
	for (const auto& [id, totals] : fromFixtures) clubIds.insert(id);

	std::map<std::string, ClubTotals> current;
	std::map<std::string, ClubTotals> previous;

	ClubTotals currentLeague;
	ClubTotals previousLeague;

	for (const std::string& id : clubIds)
		{
		const WMPGClubProfile* club = dataSet.FindClub(id);

		ClubTotals currentTotals;

		if (club != nullptr && club->currentSeason.Matches() > 0)
			currentTotals = ToTotals(club->currentSeason);
		else if (fromFixtures.contains(id))
			currentTotals = fromFixtures[id];

		current[id] = currentTotals;
		currentLeague.matches += currentTotals.matches;
		currentLeague.goalsFor += currentTotals.goalsFor;

		if (club != nullptr && club->previousSeason && club->previousSeason->Matches() > 0)
			{
			const ClubTotals previousTotals = ToTotals(*club->previousSeason);
			previous[id] = previousTotals;
			previousLeague.matches += previousTotals.matches;
			previousLeague.goalsFor += previousTotals.goalsFor;
			}
		}

	const double currentAverage = currentLeague.matches > 0.0 ? currentLeague.goalsFor / currentLeague.matches : DEFAULT_GOALS_PER_TEAM_MATCH;
	const double previousAverage = previousLeague.matches > 0.0 ? previousLeague.goalsFor / previousLeague.matches : currentAverage;
	m_leagueGoals = currentAverage;

	if (BuildEloStrengths(clubIds, playedGameweeks)) return;

	// Sans ClubElo : attaque = buts marques par match / moyenne du championnat (idem buts encaisses),
	// saisons N et N-1 melangees (Blend), puis lissees vers 1 (club moyen) avec club.shrinkMatches matchs fictifs.
	for (const std::string& id : clubIds)
		{
		const ClubTotals& cur = current[id];
		const ClubTotals prev = previous.contains(id) ? previous[id] : ClubTotals{};

		const double currentAttack = Ratio(Ratio(cur.goalsFor, cur.matches), currentAverage);
		const double currentDefense = Ratio(Ratio(cur.goalsAgainst, cur.matches), currentAverage);
		const double previousAttack = Ratio(Ratio(prev.goalsFor, prev.matches), previousAverage);
		const double previousDefense = Ratio(Ratio(prev.goalsAgainst, prev.matches), previousAverage);

		const double sample = cur.matches + prev.matches * m_clubPreviousSeasonWeight;

		WMPGClubStrength strength;
		strength.attack = Shrink(Blend(currentAttack, cur.matches, previousAttack, prev.matches, m_clubPreviousSeasonWeight), sample, 1.0, m_clubShrinkMatches);
		strength.defenseWeakness = Shrink(Blend(currentDefense, cur.matches, previousDefense, prev.matches, m_clubPreviousSeasonWeight), sample, 1.0, m_clubShrinkMatches);

		if (playedGameweeks.contains(id))
			strength.playedGameweeks.assign(playedGameweeks[id].begin(), playedGameweeks[id].end());

		m_clubs[id] = std::move(strength);
		}
	}

// Force des clubs d'apres ClubElo (faux si desactive ou si moins de la moitie des clubs ont un Elo) :
//   1. a priori : d = (Elo - Elo moyen) / 100 ; attaque = exp(s x d), faiblesse defensive = exp(-s x d)
//      (s = club.eloScale), renormalises a une moyenne de 1 sur le championnat ;
//   2. sur les matchs joues, buts reels (en buts moyens du championnat) et buts attendus d'apres l'a priori
//      (attaque x faiblesse adverse, x ou / racine de l'avantage domicile) ;
//   3. correction multiplicative lissee : attaque = a priori x (buts + k x a priori) / (attendus + k x a priori),
//      k = club.eloShrinkMatches (l'a priori vaut k matchs). Meme formule pour la faiblesse defensive.
bool WMPGEvaluationContext::BuildEloStrengths(const std::set<std::string>& clubIds, const std::map<std::string, std::set<int>>& playedGameweeks)
	{
	if (m_clubEloScale <= 0.0) return false;

	// Clubs du championnat : ceux des matchs.
	std::set<std::string> leagueIds;
	for (const WMPGFixture& fixture : m_dataSet->fixtures) { leagueIds.insert(fixture.homeClubId); leagueIds.insert(fixture.awayClubId); }
	std::map<std::string, double> elo;
	double eloSum = 0.0;
	for (const std::string& id : leagueIds)
		if (const WMPGClubProfile* club = m_dataSet->FindClub(id))
			if (const auto rating = club->CurrentElo()) { elo[id] = *rating; eloSum += *rating; }
	if (leagueIds.empty() || elo.size() * 2 < leagueIds.size()) return false;
	const double eloMean = eloSum / static_cast<double>(elo.size());

	// A priori (attaque, faiblesse defensive), moyenne 1 sur le championnat ; clubs sans note : moyens.
	std::map<std::string, std::pair<double, double>> prior;
	double attackSum = 0.0, defenseSum = 0.0;
	for (const std::string& id : leagueIds)
		{
		const auto rating = elo.find(id);
		const double d = rating != elo.end() ? (rating->second - eloMean) / 100.0 : 0.0;
		prior[id] = { std::exp(m_clubEloScale * d), std::exp(-m_clubEloScale * d) };
		attackSum += prior[id].first;
		defenseSum += prior[id].second;
		}
	const double n = static_cast<double>(leagueIds.size());
	for (auto& [id, strength] : prior) { strength.first *= n / attackSum; strength.second *= n / defenseSum; }
	auto priorOf = [&](const std::string& id) { const auto found = prior.find(id); return found != prior.end() ? found->second : std::pair<double, double>(1.0, 1.0); };

	// Buts reels et attendus (a priori, en buts moyens du championnat) sur les matchs joues.
	struct Totals { double scored = 0.0, conceded = 0.0, expectedScored = 0.0, expectedConceded = 0.0; };
	std::map<std::string, Totals> totals;
	const double homeFactor = std::sqrt(m_homeAdvantage);
	const double average = std::max(0.1, m_leagueGoals);
	for (const WMPGFixture& fixture : m_dataSet->fixtures)
		{
		if (!fixture.IsPlayed()) continue;
		const auto home = priorOf(fixture.homeClubId), away = priorOf(fixture.awayClubId);
		const double homeExpected = home.first * away.second * homeFactor;
		const double awayExpected = away.first * home.second / homeFactor;
		Totals& h = totals[fixture.homeClubId];
		Totals& a = totals[fixture.awayClubId];
		h.scored += *fixture.homeScore / average; h.conceded += *fixture.awayScore / average; h.expectedScored += homeExpected; h.expectedConceded += awayExpected;
		a.scored += *fixture.awayScore / average; a.conceded += *fixture.homeScore / average; a.expectedScored += awayExpected; a.expectedConceded += homeExpected;
		}

	const double k = m_clubEloShrinkMatches;
	for (const std::string& id : clubIds)
		{
		const auto [attack, defense] = priorOf(id);
		const Totals t = totals.contains(id) ? totals[id] : Totals{};

		// Denominateur nul (k = 0 et aucun match joue) : l'a priori seul.
		WMPGClubStrength strength;
		const double attackDenominator = t.expectedScored + k * attack;
		const double defenseDenominator = t.expectedConceded + k * defense;
		strength.attack = attackDenominator > 0.0 ? attack * (t.scored + k * attack) / attackDenominator : attack;
		strength.defenseWeakness = defenseDenominator > 0.0 ? defense * (t.conceded + k * defense) / defenseDenominator : defense;
		if (const auto played = playedGameweeks.find(id); played != playedGameweeks.end())
			strength.playedGameweeks.assign(played->second.begin(), played->second.end());
		m_clubs[id] = std::move(strength);
		}
	return true;
	}

// Calendrier de chaque club sur la periode [firstGameweek, lastGameweek], avec h = racine(avantage domicile) :
//   facteur offensif d'un match  = faiblesse defensive adverse x h (domicile) ou / h (exterieur),
//   facteur defensif d'un match  = h / attaque adverse (domicile) ou 1 / (h x attaque adverse) (exterieur),
//   l'attaque adverse etant bornee a 0,2 au minimum. Les facteurs de la periode sont moyennes ; une
//   journee sans match connu compte pour 1 (neutre).
void WMPGEvaluationContext::BuildCalendar()
	{
	const WMPGLeagueContext& league = m_dataSet->league;
	const double homeFactor = std::sqrt(m_homeAdvantage);

	struct Accumulator
		{
		int matches = 0;
		double attack = 0.0;
		double defense = 0.0;
		};

	std::map<std::string, Accumulator> accumulators;

	for (const WMPGFixture& fixture : m_dataSet->fixtures)
		{
		if (fixture.gameweek < league.firstGameweek || fixture.gameweek > league.lastGameweek)
			continue;

		const WMPGClubStrength& home = GetClubStrength(fixture.homeClubId);
		const WMPGClubStrength& away = GetClubStrength(fixture.awayClubId);

		Accumulator& homeAccumulator = accumulators[fixture.homeClubId];
		homeAccumulator.matches++;
		homeAccumulator.attack += away.defenseWeakness * homeFactor;
		homeAccumulator.defense += homeFactor / std::max(0.2, away.attack);
		m_clubs[fixture.homeClubId].gameweekCalendar[fixture.gameweek] = { away.defenseWeakness * homeFactor, homeFactor / std::max(0.2, away.attack) };

		Accumulator& awayAccumulator = accumulators[fixture.awayClubId];
		awayAccumulator.matches++;
		awayAccumulator.attack += home.defenseWeakness / homeFactor;
		awayAccumulator.defense += 1.0 / (homeFactor * std::max(0.2, home.attack));
		m_clubs[fixture.awayClubId].gameweekCalendar[fixture.gameweek] = { home.defenseWeakness / homeFactor, 1.0 / (homeFactor * std::max(0.2, home.attack)) };
		}

	// Les journees de la periode dont le match n'est pas connu comptent comme neutres (facteur 1).
	for (auto& [id, strength] : m_clubs)
		{
		const auto iterator = accumulators.find(id);
		const Accumulator accumulator = iterator != accumulators.end() ? iterator->second : Accumulator{};

		const int total = std::max(accumulator.matches, league.GameweekCount());

		strength.windowMatches = total;
		strength.windowKnownMatches = accumulator.matches;
		strength.calendarAttack = total > 0 ? (accumulator.attack + (total - accumulator.matches)) / total : 1.0;
		strength.calendarDefense = total > 0 ? (accumulator.defense + (total - accumulator.matches)) / total : 1.0;
		}
	}

// A priori par poste (valeurs vers lesquelles les joueurs sont lisses) : buts par match joue et note moyenne
// de tous les joueurs du poste, ponderes comme ceux du joueur (fenetre et demi-vie).
void WMPGEvaluationContext::BuildPositionPriors()
	{
	std::array<double, WMPG_POSITION_COUNT> goals = {};
	std::array<double, WMPG_POSITION_COUNT> matches = {};
	std::array<double, WMPG_POSITION_COUNT> ratingSum = {};

	for (const WMPGPlayerProfile& player : m_dataSet->players)
		{
		const std::size_t position = WMPGPositionIndex(player.position);

		const WMPGMatchHistory history = WMPGBuildMatchHistory(player, m_lastPlayedGameweek, m_history);

		goals[position] += history.goals;
		matches[position] += history.played;
		ratingSum[position] += history.ratingSum;
		}

	for (std::size_t position = 0; position < WMPG_POSITION_COUNT; ++position)
		{
		m_goalPrior[position] = matches[position] > 0.0 ? goals[position] / matches[position] : DEFAULT_GOAL_PRIOR[position];
		m_ratingPrior[position] = matches[position] > 0.0 ? ratingSum[position] / matches[position] : DEFAULT_RATING_PRIOR;
		}
	}

const WMPGClubStrength& WMPGEvaluationContext::GetClubStrength(const std::string& clubId) const
	{
	const auto iterator = m_clubs.find(clubId);
	return iterator != m_clubs.end() ? iterator->second : m_neutralClub;
	}

// Metriques d'un joueur, sur les matchs de la fenetre glissante (deux saisons), chacun pondere par son anciennete (WMPGMatchHistory) :
//   titularisation = (1 - wr) x taux de la fenetre + wr x taux sur les data.recentMatchCount dernieres journees
//                    (wr = data.recentStartWeight), taux de la fenetre = (titularisations + entrees x
//                    data.subAppearanceWeight) / matchs du club ou il etait disponible,
//                    puis multipliee selon le statut MPG (blesse, absent, incertain, suspendu) ;
//   buts / match   = Shrink(buts / matchs joues, matchs joues, moyenne du poste, data.goalShrinkMatches),
//                    un penalty valant data.penaltyWeight but ;
//   note           = Shrink(note moyenne corrigee de la chance du club, matchs notes, moyenne du poste,
//                    data.ratingShrinkMatches x data.ratingShrinkFactor.<poste>) ;
//   buts attendus  = titularisation x buts / match x matchs de la periode x calendrier offensif.
WMPGPlayerMetrics WMPGEvaluationContext::ComputeMetrics(const WMPGPlayerProfile& player) const
	{
	const WMPGMercatoDataSet& dataSet = *m_dataSet;
	const std::size_t position = WMPGPositionIndex(player.position);

	WMPGPlayerMetrics metrics;
	metrics.club = GetClubStrength(player.clubId);

	// --- Titularisation ---------------------------------------------------
	// Seuls les matchs ou le joueur etait disponible comptent : un match manque sur blessure
	// ou suspension ne dit rien de sa place dans l'equipe. Entrees en jeu : comptees pour
	// subAppearanceWeight (un joueur entre en jeu a une note MPG).
	const WMPGMatchHistory history = WMPGBuildMatchHistory(player, m_lastPlayedGameweek, m_history);

	metrics.injuredMatches = history.current.injured;
	metrics.suspendedMatches = history.current.suspended;
	metrics.previousUnavailableMatches = history.previous.injured + history.previous.suspended;
	metrics.seasonStartRate = Ratio(history.started + m_subAppearanceWeight * history.substituted, history.available);

	// Dernieres journees connues de la saison en cours ou il etait disponible.
	{
	double starts = 0.0;
	int count = 0;
	for (const WMPGMatchHistoryEntry& entry : history.entries)
		{
		if (entry.previousSeason || count >= m_recentMatchCount) break;
		if (entry.absence != 0) continue;
		starts += entry.match->started ? 1.0 : (entry.match->rating ? m_subAppearanceWeight : 0.0);
		count++;
		}
	if (count > 0) metrics.recentStartRate = starts / count;
	}

	metrics.startRate = metrics.recentStartRate
		? (1.0 - m_recentStartWeight) * metrics.seasonStartRate + m_recentStartWeight * *metrics.recentStartRate
		: metrics.seasonStartRate;

	// --- Buts et passes ---------------------------------------------------
	metrics.effectiveMatches = history.played;
	metrics.reliability = std::min(1.0, metrics.effectiveMatches / std::max(1.0, m_reliableMatchCount));

	metrics.goalsPerMatch = Shrink(Ratio(history.goals - history.penaltyGoals * (1.0 - m_penaltyWeight), history.played), history.played,
		m_goalPrior[position], m_goalShrinkMatches);
	metrics.assistsPerMatch = Ratio(history.assists, history.played);

	// --- Note --------------------------------------------------------------
	if (history.played > 0.0)
		{
		// Chance du club retiree (saison en cours) : ecart entre le score de son club dans ses matchs notes et
		// le niveau habituel du club (son club ce jour-la = l'adversaire de son adversaire, robuste aux transferts).
		// Par match note : chance = luckConceded x (faiblesse def. x buts moyens - buts encaisses)
		//                         + luckScored x (buts marques - attaque x buts moyens) ; positive = note gonflee.
		// Chaque match connu ne corrige que sa propre note, avec son poids (scores N-1 non charges : sans correction).
		double luck = 0.0;
		if (m_luckRemoval > 0.0)
			for (const WMPGMatchHistoryEntry& entry : history.entries)
				{
				if (entry.previousSeason) break;
				if (entry.absence != 0 || !entry.match->rating) continue;
				const auto opponent = m_results.find({ entry.match->opponentClubId, entry.match->gameweek });
				if (opponent == m_results.end()) continue;
				const WMPGClubStrength& club = GetClubStrength(opponent->second.opponentId);
				const double goalsFor = opponent->second.goalsAgainst;
				const double goalsAgainst = opponent->second.goalsFor;
				luck += entry.weight * (m_luckConceded[position] * (club.defenseWeakness * m_leagueGoals - goalsAgainst)
					+ m_luckScored[position] * (goalsFor - club.attack * m_leagueGoals));
				}

		metrics.rating = Shrink((history.ratingSum - m_luckRemoval * luck) / history.played, history.played,
			m_ratingPrior[position], m_ratingShrinkMatches * m_ratingShrinkFactor[position]);
		}

	{
	double sum = 0.0;
	int count = 0;
	for (const WMPGMatchHistoryEntry& entry : history.entries)
		{
		if (count >= m_recentMatchCount) break;
		if (!entry.match->rating) continue;
		sum += *entry.match->rating;
		count++;
		}
	if (count > 0) metrics.recentRating = sum / count;
	}

	// --- Disponibilite -----------------------------------------------------
	const int windowMatches = metrics.club.windowMatches > 0 ? metrics.club.windowMatches : dataSet.league.GameweekCount();

	if (player.availability == WMPGPlayerAvailability::Injured)
		metrics.startRate *= m_injuredStartFactor;
	else if (player.availability == WMPGPlayerAvailability::Absent)
		metrics.startRate *= m_absentStartFactor;
	else if (player.availability == WMPGPlayerAvailability::Uncertain)
		metrics.startRate *= m_uncertainStartFactor;
	else if (player.availability == WMPGPlayerAvailability::Suspended && windowMatches > 0)
		metrics.startRate *= std::max(0.0, (windowMatches - 1.0) / windowMatches);    // Un match manque sur la periode.

	// --- Calendrier et projection -----------------------------------------
	switch (player.position)
		{
		case WMPGPlayerPosition::Goalkeeper:
			metrics.calendarFactor = metrics.club.calendarDefense;
			break;

		case WMPGPlayerPosition::Defender:
			metrics.calendarFactor = m_defenderCalendarAttackShare * metrics.club.calendarAttack + (1.0 - m_defenderCalendarAttackShare) * metrics.club.calendarDefense;
			break;

		default:
			metrics.calendarFactor = metrics.club.calendarAttack;
			break;
		}

	metrics.expectedGoals = metrics.startRate * metrics.goalsPerMatch * windowMatches * metrics.club.calendarAttack;

	return metrics;
	}
