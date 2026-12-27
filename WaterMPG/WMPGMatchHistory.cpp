#include "WMPGMatchHistory.h"

// Fenetre glissante sur les matchs d'un joueur : voir WMPGMatchHistory.h.

#include <algorithm>
#include <cmath>
#include <set>

namespace
	{
	constexpr int DEFAULT_SEASON_LENGTH = 38;

	double Weight(int age, const WMPGMatchHistorySettings& settings)
		{
		if (age >= settings.window) return 0.0;
		return settings.halfLife > 0.0 ? std::exp2(-age / settings.halfLife) : 1.0;
		}

	// Nombre de journees de la saison precedente.
	int SeasonLength(const WMPGPlayerSeasonStats& season)
		{
		int length = std::max(season.clubMatches, season.statusHistoryGameweeks);
		for (const WMPGPlayerMatchStats& match : season.matches) length = std::max(length, match.gameweek);
		return length > 0 ? length : DEFAULT_SEASON_LENGTH;
		}

	// Ajoute une saison de length journees, la derniere ayant l'anciennete offset.
	void AddSeason(const WMPGPlayerSeasonStats& season, bool previousSeason, int length, int offset, const WMPGMatchHistorySettings& settings,
		const std::function<bool(int)>& ignored, WMPGMatchHistory& history)
		{
		WMPGMatchHistory::SeasonCount& count = previousSeason ? history.previous : history.current;
		const auto ageOf = [&](int gameweek) { return offset + std::max(0, length - gameweek); };
		const auto weightOf = [&](int gameweek) { return Weight(ageOf(gameweek), settings); };

		// Matchs connus, du plus recent au plus ancien ; leurs totaux (toute la saison) servent au complement plus bas.
		std::set<int> known;
		int matches = 0, played = 0, started = 0, goals = 0, penaltyGoals = 0, assists = 0;
		double ratingSum = 0.0;
		for (auto match = season.matches.rbegin(); match != season.matches.rend(); ++match)
			{
			if (!previousSeason && ignored && ignored(match->gameweek)) continue;
			known.insert(match->gameweek);
			matches++;
			if (match->rating) { played++; ratingSum += *match->rating; }
			started += match->started ? 1 : 0;
			goals += match->goals;
			penaltyGoals += match->penaltyGoals;
			assists += match->assists;

			const double weight = weightOf(match->gameweek);
			if (weight <= 0.0) continue;

			const int absence = WMPGMatchAbsence(season, match->gameweek, &*match, settings.statusHistory);
			history.entries.push_back({ &*match, previousSeason, ageOf(match->gameweek), weight, absence });
			if (absence != 0)
				{
				(absence == 4 ? count.injured : count.suspended)++;
				continue;
				}
			history.available += weight;
			count.available += 1.0;
			if (match->started) history.started += weight;
			if (!match->rating) continue;
			if (!match->started) history.substituted += weight;
			history.played += weight;
			history.ratingSum += weight * *match->rating;
			history.goals += weight * match->goals;
			history.penaltyGoals += weight * match->penaltyGoals;
			history.assists += weight * match->assists;
			count.played += 1.0;
			}
		if (season.matchesComplete) return;

		// Detail partiel : le reste des totaux de la saison est reparti sur les journees inconnues, au poids moyen
		// de ces journees (nul pour celles hors de la fenetre).
		int unavailable = 0, unknown = 0, inWindow = 0;
		double weightSum = 0.0;
		for (int gameweek = 1; gameweek <= length; ++gameweek)
			{
			if (known.contains(gameweek) || (!previousSeason && ignored && ignored(gameweek))) continue;
			const double weight = weightOf(gameweek);
			if (const int absence = WMPGMatchAbsence(season, gameweek, nullptr, settings.statusHistory))
				{
				unavailable++;
				if (weight > 0.0) (absence == 4 ? count.injured : count.suspended)++;
				continue;
				}
			unknown++;
			inWindow += weight > 0.0 ? 1 : 0;
			weightSum += weight;
			}
		if (unknown == 0) return;

		const double restPlayed = std::max(0, season.matchesPlayed - played);
		const double clubMatches = season.clubMatches > 0 ? season.clubMatches : season.HasData() ? length : 0;
		const double restAvailable = std::max(restPlayed, clubMatches - matches - unavailable);
		const double restStarted = std::clamp<double>(season.matchesStarted - started, 0.0, restPlayed);
		const double weight = weightSum / unknown;
		const double share = static_cast<double>(inWindow) / unknown;

		history.available += weight * restAvailable;
		count.available += share * restAvailable;
		if (restPlayed <= 0.0) return;
		history.started += weight * restStarted;
		history.substituted += weight * (restPlayed - restStarted);
		count.played += share * restPlayed;
		if (season.averageRating)
			{
			const double rating = std::clamp((*season.averageRating * season.matchesPlayed - ratingSum) / restPlayed, 1.0, 10.0);
			history.played += weight * restPlayed;
			history.ratingSum += weight * restPlayed * rating;
			history.goals += weight * std::max(0, season.goals - goals);
			history.penaltyGoals += weight * std::max(0, season.penaltyGoals - penaltyGoals);
			history.assists += weight * std::max(0, season.assists - assists);
			}
		}
	}

int WMPGLastPlayedGameweek(const std::vector<WMPGFixture>& fixtures)
	{
	int last = 0;
	for (const WMPGFixture& fixture : fixtures)
		if (fixture.IsPlayed()) last = std::max(last, fixture.gameweek);
	return last;
	}

int WMPGMatchAbsence(const WMPGPlayerSeasonStats& season, int gameweek, const WMPGPlayerMatchStats* match, bool statusHistory)
	{
	if (match && match->Unavailable()) return match->absenceStatus;
	if (!statusHistory || (match && match->played)) return 0;
	const int status = season.StatusAt(gameweek);
	return status == 2 ? 4 : status == 3 ? 5 : 0;
	}

WMPGMatchHistory WMPGBuildMatchHistory(const WMPGPlayerProfile& player, int lastPlayedGameweek, const WMPGMatchHistorySettings& settings,
	const std::function<bool(int)>& ignored)
	{
	WMPGMatchHistory history;
	AddSeason(player.currentSeason, false, lastPlayedGameweek, 0, settings, ignored, history);
	if (player.previousSeason)
		AddSeason(*player.previousSeason, true, SeasonLength(*player.previousSeason), lastPlayedGameweek, settings, {}, history);
	return history;
	}
