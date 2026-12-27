#include "WMPGMatchPointsEvaluator.h"
#include "WMPGMonteCarloLineupOptimizer.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <map>
#include <string>

namespace
	{
	const char* const LINE_KEYS[] = { "G", "D", "M", "A" };

	std::string Format(const char* format, double a, double b = 0.0, double c = 0.0)
		{
		char buffer[256];
		std::snprintf(buffer, sizeof(buffer), format, a, b, c);
		return buffer;
		}
	}

WMPGMatchPointsEvaluator::WMPGMatchPointsEvaluator()
	{
	WMPGEvaluationContext::DeclareParameters(m_parameters);

	// Valeurs recalibrees par backtest (--modeltest evaluateur, championnat 4, 2026 : calibre sur J4-J10, valide sur J11-J15).
	// Propres a cet evaluateur : l'evaluateur pondere garde les valeurs communes.
	static const std::map<std::string, double> RECALIBRATED =
		{
		{ "club.shrinkMatches", 40.0 }, { "data.ratingShrinkMatches", 10.0 }, { "data.goalShrinkMatches", 15.0 },
		{ "data.subAppearanceWeight", 0.5 }, { "data.recentStartWeight", 0.5 }, { "data.luckRemoval", 1.0 },
		};
	for (WMPGParameter& parameter : m_parameters.GetParameters())
		{
		if (const auto value = RECALIBRATED.find(parameter.id); value != RECALIBRATED.end())
			parameter.value = parameter.defaultValue = value->second;
		}

	m_parameters.SetCurrentGroup("Valeur en points de match");

	const double ratingValue[] = { 0.15, 0.077, 0.042, 0.047 };
	const double replacement[] = { 4.5, 4.5, 4.5, 4.5 };
	const double conceded[] = { 0.75, 0.52, 0.26, 0.16 };

	for (int line = 0; line < 4; ++line)
		{
		const std::string position = WMPGPositionName(WMPGPositionFromIndex(line));

		WMPGParameter& value = m_parameters.AddFloat(std::string("points.rating.") + LINE_KEYS[line], position + " : point de note", ratingValue[line], 0.0, 1.0,
			"Points de match gagnes par l'equipe pour un point de note de plus d'un titulaire a ce poste (mesure sur les matchs reels : G 0,15, D 0,077, M 0,042, A 0,047).");
		value.rowLabel = position;
		value.columnLabel = "Point de note";

		WMPGParameter& base = m_parameters.AddFloat(std::string("points.replacement.") + LINE_KEYS[line], position + " : note du remplacant", replacement[line], 2.0, 7.0,
			"Note de reference : celle d'un remplacant pris pour presque rien. Seul l'ecart avec cette note rapporte des points.");
		base.rowLabel = position;
		base.columnLabel = "Note du remplacant";

		WMPGParameter& calendar = m_parameters.AddFloat(std::string("points.conceded.") + LINE_KEYS[line], position + " : par but encaisse", conceded[line], 0.0, 1.5,
			"Note perdue pour chaque but encaisse par son club : sert a traduire la difficulte du calendrier en note attendue (mesure par backtest : G 0,75, D 0,52, M 0,26, A 0,16).");
		calendar.rowLabel = position;
		calendar.columnLabel = "Par but encaisse";
		}

	m_parameters.AddFloat("points.goal", "Valeur d'un but reel", 0.38, 0.0, 1.0,
		"Points de match gagnes par l'equipe pour un but reel de plus (mesure : 0,34 a 0,42 selon le poste).");
	m_parameters.AddFloat("points.ratingPerGoal", "Note apportee par un but", 1.25, 0.0, 2.0,
		"La note MPG d'un buteur inclut son but : on retire cette part de la note moyenne pour ne pas compter le but deux fois.");
	m_parameters.AddFloat("points.leagueGoals", "Buts encaisses par match (moyenne)", 1.3, 0.5, 3.0,
		"Moyenne de buts par equipe et par match, pour traduire le calendrier en buts encaisses.");
	m_parameters.AddFloat("points.scale", "Echelle de la note", 300.0, 10.0, 1000.0,
		"Note affichee = points de match par journee x echelle (300 : 100 = un tiers de point par journee).");

	m_parameters.SetCurrentGroup({});
	}

std::string WMPGMatchPointsEvaluator::GetDescription() const
	{
	return "Note = points MPG que le joueur fait gagner a son equipe par journee, dans la meme unite pour tous les postes : "
		"probabilite de jouer x (valeur d'un point de note au poste x ecart avec un remplacant + valeur d'un but reel x buts attendus). "
		"Valeurs mesurees en rejouant les matchs MPG reels avec le moteur.";
	}

std::vector<WMPGPlayerEvaluation> WMPGMatchPointsEvaluator::Evaluate(const WMPGMercatoDataSet& dataSet)
	{
	m_context.Build(dataSet, m_parameters);

	const double goalValue = m_parameters.Get("points.goal");
	const double ratingPerGoal = m_parameters.Get("points.ratingPerGoal");
	const double leagueGoals = m_parameters.Get("points.leagueGoals");
	const double scale = m_parameters.Get("points.scale");

	std::vector<WMPGPlayerEvaluation> evaluations(dataSet.players.size());

	for (std::size_t p = 0; p < dataSet.players.size(); ++p)
		{
		const WMPGPlayerProfile& player = dataSet.players[p];
		const WMPGPlayerMetrics metrics = m_context.ComputeMetrics(player);
		const int line = static_cast<int>(WMPGPositionIndex(player.position));

		const double ratingValue = m_parameters.Get(std::string("points.rating.") + LINE_KEYS[line]);
		const double replacement = m_parameters.Get(std::string("points.replacement.") + LINE_KEYS[line]);
		const double conceded = m_parameters.Get(std::string("points.conceded.") + LINE_KEYS[line]);
		const bool keeper = player.position == WMPGPlayerPosition::Goalkeeper;

		// Note hors buts (le but est compte a part), ajustee au calendrier defensif :
		// des adversaires qui marquent peu font encaisser moins de buts, donc de meilleures notes.
		//   buts encaisses evites par match = buts moyens x (1 - 1 / calendrier defensif),
		//   note de base = note - points.ratingPerGoal x buts/match + points.conceded x buts evites.
		// Points par journee = P(jouer) x [points.rating x (note de base - remplacant) + points.goal x buts/match x calendrier offensif].
		// Gardien : buts ignores. Sans note connue, la note du remplacant est prise : la contribution de note
		// se reduit alors au bonus de calendrier defensif moins la deduction des buts.
		const double goals = keeper ? 0.0 : metrics.goalsPerMatch;
		const double rating = metrics.rating.value_or(replacement);
		const double calendarDefense = metrics.club.calendarDefense > 0.0 ? metrics.club.calendarDefense : 1.0;
		const double calendarRating = conceded * leagueGoals * (1.0 - 1.0 / calendarDefense);
		const double baseRating = rating - ratingPerGoal * goals + calendarRating;

		const double ratingPoints = ratingValue * (baseRating - replacement);
		const double goalPoints = goalValue * goals * metrics.club.calendarAttack;
		const double play = std::clamp(metrics.startRate, 0.0, 1.0);
		const double points = play * (ratingPoints + goalPoints);

		WMPGPlayerEvaluation& evaluation = evaluations[p];
		evaluation.playerId = player.id;
		evaluation.score = scale * points;
		evaluation.positionNeutral = true;
		evaluation.scorePerPoint = scale;
		evaluation.startProbability = metrics.startRate;
		evaluation.injuredMatches = metrics.injuredMatches;
		evaluation.previousUnavailableMatches = metrics.previousUnavailableMatches;
		evaluation.suspendedMatches = metrics.suspendedMatches;
		evaluation.expectedGoals = metrics.expectedGoals;
		evaluation.expectedRating = metrics.rating.value_or(0.0);
		evaluation.calendarFactor = metrics.calendarFactor;
		evaluation.reliability = metrics.reliability;

		// Score s'il joue (sans P(jouer)), journee par journee : affiche de chaque match (neutre si inconnue).
		// Sert a la paire de gardiens de l'optimiseur sac a dos.
		evaluation.firstGameweek = dataSet.league.firstGameweek;
		for (int gameweek = dataSet.league.firstGameweek; gameweek <= dataSet.league.lastGameweek; ++gameweek)
			{
			const auto fixture = metrics.club.gameweekCalendar.find(gameweek);
			const double attack = fixture != metrics.club.gameweekCalendar.end() ? fixture->second.first : 1.0;
			const double defense = fixture != metrics.club.gameweekCalendar.end() ? std::max(0.2, fixture->second.second) : 1.0;
			const double matchRating = rating - ratingPerGoal * goals + conceded * leagueGoals * (1.0 - 1.0 / defense);
			evaluation.gameweekScores.push_back(scale * (ratingValue * (matchRating - replacement) + goalValue * goals * attack));
			}

		// Detail affiche dans la fiche joueur : chaque ligne en points de match par journee (x echelle).
		auto add = [&](const char* id, const std::string& label, double raw, double contribution)
			{
			WMPGCriterionScore score;
			score.criterionId = id;
			score.label = label;
			score.hasValue = true;
			score.rawValue = raw;
			score.normalized = std::clamp(contribution / 100.0, 0.0, 1.0);
			score.weight = contribution;
			evaluation.breakdown.push_back(score);
			};

		add("rating", Format("Note hors buts %.2f vs remplacant %.1f (x %.3f pt)", baseRating, replacement, ratingValue), baseRating, scale * play * ratingPoints);
		if (!keeper)
			add("goals", Format("Buts par match %.2f (x %.2f pt, calendrier x %.2f)", goals, goalValue, metrics.club.calendarAttack), goals, scale * play * goalPoints);
		add("play", Format("Probabilite de jouer %.0f %%", 100.0 * play), play, 0.0);

		if (const char* status = WMPGAvailabilityName(player.availability); *status != '\0')
			evaluation.notes.push_back(std::string(status) + " (statut MPG)");
		if (!player.currentSeason.HasData() && player.previousSeason && player.previousSeason->HasData()) evaluation.notes.push_back("Donnees saison N-1 uniquement");
		if (!player.currentSeason.HasData() && !(player.previousSeason && player.previousSeason->HasData())) evaluation.notes.push_back("Aucun historique");
		if (metrics.reliability < 0.5) evaluation.notes.push_back("Echantillon faible");
		evaluation.notes.push_back(Format("%.3f point(s) de match attendu(s) par journee", points));
		}

	return evaluations;
	}

// --- Backtest (--modeltest evaluateur) -------------------------------------------------------

std::string WMPGRunEvaluatorBacktest(const WMPGMercatoDataSet& dataSet, int firstGameweek, int lastGameweek, int horizon,
	const std::map<std::string, double>& overrides, bool summaryOnly, const std::string& label)
	{
	auto F = [](const char* format, auto... values)
		{
		char buffer[1024];
		std::snprintf(buffer, sizeof(buffer), format, values...);
		return std::string(buffer);
		};

	WMPGMatchPointsEvaluator evaluator;
	WMPGParameterSet& parameters = evaluator.GetParameters();
	for (const auto& [id, value] : overrides) parameters.Set(id, value);

	const double goalValue = parameters.Get("points.goal");
	const double ratingPerGoal = parameters.Get("points.ratingPerGoal");
	const double leagueGoals = parameters.Get("points.leagueGoals");

	int lastPlayed = 0;
	std::map<std::pair<std::string, int>, std::string> opponents;     // (club, journee) -> adversaire.
	for (const WMPGFixture& fixture : dataSet.fixtures)
		{
		if (fixture.IsPlayed()) lastPlayed = std::max(lastPlayed, fixture.gameweek);
		opponents[{ fixture.homeClubId, fixture.gameweek }] = fixture.awayClubId;
		opponents[{ fixture.awayClubId, fixture.gameweek }] = fixture.homeClubId;
		}
	if (lastGameweek > 0) lastPlayed = std::min(lastPlayed, lastGameweek);

	struct Record
		{
		int line = 0;
		double play = 0, rating = 0, calendar = 0, goals = 0;  // Prevu (note avec calendrier, buts s'il joue).
		double baseRating = 0;                                  // Note du joueur hors calendrier.
		bool unavailable = false, played = false, started = false;
		double actualRating = 0; int actualGoals = 0;
		double predictedPoints = 0, actualPoints = 0;
		};
	std::vector<Record> records;
	struct Window { int line = 0; bool starter = false; double predicted = 0, actual = 0; };
	std::vector<Window> windows;     // Par joueur et par journee G : points sur la fenetre.

	for (int start = firstGameweek; start <= lastPlayed; ++start)
		{
		WMPGMercatoDataSet truncated = WMPGTruncateSeason(dataSet, start);
		truncated.league.firstGameweek = start;
		truncated.league.lastGameweek = start + horizon - 1;

		WMPGEvaluationContext context;
		context.Build(truncated, parameters);

		for (std::size_t p = 0; p < dataSet.players.size(); ++p)
			{
			const WMPGPlayerProfile& full = dataSet.players[p];
			if (!full.currentSeason.matchesComplete) continue;

			const WMPGPlayerMetrics metrics = context.ComputeMetrics(truncated.players[p]);
			const int line = static_cast<int>(WMPGPositionIndex(full.position));
			const bool keeper = line == 0;
			const double ratingValue = parameters.Get(std::string("points.rating.") + LINE_KEYS[line]);
			const double replacement = parameters.Get(std::string("points.replacement.") + LINE_KEYS[line]);
			const double conceded = parameters.Get(std::string("points.conceded.") + LINE_KEYS[line]);
			const double goals = keeper ? 0.0 : metrics.goalsPerMatch;
			const double rating = metrics.rating.value_or(replacement);
			const double play = std::clamp(metrics.startRate, 0.0, 1.0);

			Window window;
			window.line = line;
			window.starter = play >= 0.5;
			bool any = false;
			for (int gameweek = start; gameweek < start + horizon && gameweek <= lastPlayed; ++gameweek)
				{
				const auto actual = std::find_if(full.currentSeason.matches.begin(), full.currentSeason.matches.end(), [&](const WMPGPlayerMatchStats& e) { return e.gameweek == gameweek; });
				if (actual == full.currentSeason.matches.end()) continue;
				// Transfert : le club actuel n'avait pas cet adversaire.
				const auto opponent = opponents.find({ full.clubId, gameweek });
				if (opponent == opponents.end() || opponent->second != actual->opponentClubId) continue;

				const auto fixture = metrics.club.gameweekCalendar.find(gameweek);
				const double attack = fixture != metrics.club.gameweekCalendar.end() ? fixture->second.first : 1.0;
				const double defense = fixture != metrics.club.gameweekCalendar.end() ? std::max(0.2, fixture->second.second) : 1.0;

				Record r;
				r.line = line;
				r.play = play;
				r.baseRating = rating;
				r.calendar = leagueGoals * (1.0 - 1.0 / defense);
				r.rating = rating + conceded * r.calendar;
				r.goals = goals * attack;
				r.unavailable = actual->Unavailable();
				r.played = actual->rating.has_value();
				r.started = actual->started;
				r.actualRating = actual->rating.value_or(0.0);
				r.actualGoals = actual->goals;
				// Points de match : meme formule que l'evaluation, prevue (avec P(jouer)) et realisee.
				r.predictedPoints = play * (ratingValue * (rating - ratingPerGoal * goals + conceded * r.calendar - replacement) + goalValue * goals * attack);
				// Reel : part du but dans la note retiree avec la valeur mesuree (1,25), identique pour tous les jeux de parametres.
				r.actualPoints = r.played ? ratingValue * (r.actualRating - 1.25 * r.actualGoals - replacement) + goalValue * r.actualGoals : 0.0;
				window.predicted += r.predictedPoints;
				window.actual += r.actualPoints;
				any = true;
				records.push_back(r);
				}
			if (any) windows.push_back(window);
			}
		}

	auto slope = [](const std::vector<std::pair<double, double>>& points)
		{
		if (points.size() < 2) return 0.0;
		double mx = 0, my = 0;
		for (const auto& [x, y] : points) { mx += x; my += y; }
		mx /= points.size(); my /= points.size();
		double sxy = 0, sxx = 0;
		for (const auto& [x, y] : points) { sxy += (x - mx) * (y - my); sxx += (x - mx) * (x - mx); }
		return sxx > 0 ? sxy / sxx : 0.0;
		};
	auto correlation = [](const std::vector<std::pair<double, double>>& points)
		{
		if (points.size() < 2) return 0.0;
		double mx = 0, my = 0;
		for (const auto& [x, y] : points) { mx += x; my += y; }
		mx /= points.size(); my /= points.size();
		double sxy = 0, sxx = 0, syy = 0;
		for (const auto& [x, y] : points) { sxy += (x - mx) * (y - my); sxx += (x - mx) * (x - mx); syy += (y - my) * (y - my); }
		return sxx > 0 && syy > 0 ? sxy / std::sqrt(sxx * syy) : 0.0;
		};

	// Probabilite de jouer (disponibles) : prevue vs avoir une note / etre titulaire.
	std::vector<std::pair<double, double>> playPoints;
	double playPredicted = 0, playActual = 0, startActual = 0;
	// Note quand il joue.
	std::vector<std::pair<double, double>> ratingPoints;
	double ratingBias = 0, ratingSq = 0;
	// Buts.
	double goalsPredicted = 0, goalsActual = 0, topPredicted = 0, topActual = 0;
	// Erreurs a comparer d'un jeu de parametres a l'autre : Brier de presence, deviance de Poisson des buts.
	double brier = 0, deviance = 0;
	int goalCount = 0;
	for (const Record& r : records)
		{
		if (!r.unavailable)
			{
			playPoints.push_back({ r.play, r.played ? 1.0 : 0.0 });
			brier += (r.play - (r.played ? 1.0 : 0.0)) * (r.play - (r.played ? 1.0 : 0.0));
			playPredicted += r.play; playActual += r.played ? 1 : 0; startActual += r.started ? 1 : 0;
			}
		if (r.played)
			{
			ratingPoints.push_back({ r.rating, r.actualRating });
			ratingBias += r.actualRating - r.rating;
			ratingSq += (r.actualRating - r.rating) * (r.actualRating - r.rating);
			if (r.line > 0)
				{
				goalsPredicted += r.goals; goalsActual += r.actualGoals;
				const double mu = std::max(1e-4, r.goals);
				deviance += 2.0 * ((r.actualGoals > 0 ? r.actualGoals * std::log(r.actualGoals / mu) : 0.0) - (r.actualGoals - mu));
				goalCount++;
				if (r.goals >= 0.3) { topPredicted += r.goals; topActual += r.actualGoals; }
				}
			}
		}
	const double nPlay = std::max<std::size_t>(1, playPoints.size());
	const double nRating = std::max<std::size_t>(1, ratingPoints.size());

	std::vector<std::pair<double, double>> windowPoints;
	double windowPredicted = 0, windowActual = 0;
	for (const Window& w : windows) { windowPoints.push_back({ w.predicted, w.actual }); windowPredicted += w.predicted; windowActual += w.actual; }
	const double nWindows = std::max<std::size_t>(1, windows.size());

	const std::string summary = F("%-14s J%d-J%d h%d | jouer : prevu %.3f, note %.3f, titu %.3f, pente %.2f Brier %.4f | notes : biais %+.3f EQ %.4f pente %.2f | buts : reel/prevu %.2f (>=0.3 : %.2f) deviance %.4f"
		" | points/fenetre : prevu %.3f reel %.3f pente %.2f correl %.4f\n",
		label.c_str(), firstGameweek, lastPlayed, horizon, playPredicted / nPlay, playActual / nPlay, startActual / nPlay, slope(playPoints), brier / nPlay,
		ratingBias / nRating, std::sqrt(ratingSq / nRating), slope(ratingPoints), goalsPredicted > 0 ? goalsActual / goalsPredicted : 0.0, topPredicted > 0 ? topActual / topPredicted : 0.0, deviance / std::max(1, goalCount),
		windowPredicted / nWindows, windowActual / nWindows, slope(windowPoints), correlation(windowPoints));

	// Par ligne : pente de la note, et pente / correlation des points sur la fenetre parmi les titulaires probables
	// (P(jouer) >= 0,5 : ceux qu'on achete). Une pente < 1 = ecarts entre joueurs du poste surestimes.
	std::string byLine = "      par ligne (note pente | points pente/correl, titulaires) :";
	for (int line = 0; line < 4; ++line)
		{
		std::vector<std::pair<double, double>> ratings, points;
		for (const Record& r : records) if (r.played && r.line == line) ratings.push_back({ r.rating, r.actualRating });
		for (const Window& w : windows) { if (w.line == line && w.starter) points.push_back({ w.predicted, w.actual }); }
		byLine += F("  %s %.2f | %.2f/%.2f", LINE_KEYS[line], slope(ratings), slope(points), correlation(points));
		}
	if (summaryOnly) return summary + byLine + "\n";

	std::string report = "=== Backtest de l'evaluateur du mercato ===\n";
	report += F("Journees de depart J%d a J%d, fenetre de %d journees, %zu joueur-matchs, %zu joueur-fenetres.\n\n", firstGameweek, lastPlayed, horizon, records.size(), windows.size());

	report += "Probabilite de jouer (taux de titularisation) par tranche : [prevue -> a une note / titulaire (n)]\n  ";
	{
	const double edges[] = { 0.0, 0.1, 0.3, 0.5, 0.7, 0.9, 1.01 };
	for (int b = 0; b + 1 < 7; ++b)
		{
		double p = 0, a = 0, s = 0; int n = 0;
		for (const Record& r : records)
			if (!r.unavailable && r.play >= edges[b] && r.play < edges[b + 1]) { p += r.play; a += r.played ? 1 : 0; s += r.started ? 1 : 0; n++; }
		if (n > 0) report += F(" [%.2f -> %.2f / %.2f (%d)]", p / n, a / n, s / n, n);
		}
	}
	report += "\nNote quand il joue, par ligne : n, prevue, reelle, ecart, EQ, pente\n";
	const char* names[] = { "G", "D", "M", "A" };
	for (int line = 0; line < 4; ++line)
		{
		std::vector<std::pair<double, double>> points;
		double p = 0, a = 0, sq = 0;
		for (const Record& r : records)
			if (r.played && r.line == line) { points.push_back({ r.rating, r.actualRating }); p += r.rating; a += r.actualRating; sq += (r.actualRating - r.rating) * (r.actualRating - r.rating); }
		if (points.empty()) continue;
		const double n = static_cast<double>(points.size());
		report += F("  %s %5d  %.3f  %.3f  %+.3f  %.3f  %.2f\n", names[line], static_cast<int>(n), p / n, a / n, a / n - p / n, std::sqrt(sq / n), slope(points));
		}
	report += "Note par tranche de note prevue : [prevue -> reelle (n)]\n  ";
	{
	const double edges[] = { 0.0, 4.5, 5.0, 5.5, 6.0, 10.0 };
	for (int b = 0; b + 1 < 6; ++b)
		{
		double p = 0, a = 0; int n = 0;
		for (const Record& r : records) if (r.played && r.rating >= edges[b] && r.rating < edges[b + 1]) { p += r.rating; a += r.actualRating; n++; }
		if (n > 0) report += F(" [%.2f -> %.2f (%d)]", p / n, a / n, n);
		}
	}
	// Effet du calendrier sur la note : pente de (note reelle - note du joueur) sur le terme calendrier.
	report += "\nEffet du calendrier sur la note (par but encaisse attendu en moins) : mesure (parametre)\n ";
	for (int line = 0; line < 4; ++line)
		{
		std::vector<std::pair<double, double>> points;
		for (const Record& r : records) if (r.played && r.line == line) points.push_back({ r.calendar, r.actualRating - r.baseRating });
		report += F(" %s %.2f (%.2f)", names[line], slope(points), parameters.Get(std::string("points.conceded.") + names[line]));
		}
	report += "\nButs par ligne quand il joue : reel/prevu\n ";
	for (int line = 1; line < 4; ++line)
		{
		double p = 0, a = 0;
		for (const Record& r : records) if (r.played && r.line == line) { p += r.goals; a += r.actualGoals; }
		report += F(" %s %.2f (%.3f prevus/match)", names[line], p > 0 ? a / p : 0.0, p / std::max<std::size_t>(1, std::count_if(records.begin(), records.end(), [&](const Record& r) { return r.played && r.line == line; })));
		}
	report += "\nButs par tranche de buts prevus : [prevus -> reels (n)]\n  ";
	{
	const double edges[] = { 0.0, 0.05, 0.1, 0.2, 0.35, 5.0 };
	for (int b = 0; b + 1 < 6; ++b)
		{
		double p = 0, a = 0; int n = 0;
		for (const Record& r : records) if (r.played && r.line > 0 && r.goals >= edges[b] && r.goals < edges[b + 1]) { p += r.goals; a += r.actualGoals; n++; }
		if (n > 0) report += F(" [%.3f -> %.3f (%d)]", p / n, a / n, n);
		}
	}
	report += "\nPoints de match sur la fenetre par quintile de points prevus : [prevus -> reels]\n  ";
	{
	std::vector<std::pair<double, double>> sorted = windowPoints;
	std::sort(sorted.begin(), sorted.end());
	for (int q = 0; q < 5; ++q)
		{
		const std::size_t from = sorted.size() * q / 5, to = sorted.size() * (q + 1) / 5;
		double p = 0, a = 0;
		for (std::size_t i = from; i < to; ++i) { p += sorted[i].first; a += sorted[i].second; }
		if (to > from) report += F(" [%.3f -> %.3f]", p / (to - from), a / (to - from));
		}
	}
	report += "\n\nResume : " + summary + byLine + "\n";
	return report;
	}
