#include "WMPGMatchDay.h"

#include <algorithm>

const char* WMPGLeaguePhaseName(WMPGLeaguePhase phase)
	{
	switch (phase)
		{
		case WMPGLeaguePhase::Mercato: return "Mercato";
		case WMPGLeaguePhase::Preparation: return "Preparation du match";
		case WMPGLeaguePhase::Live: return "Match en cours";
		case WMPGLeaguePhase::Finished: return "Saison terminee";
		default: return "Inconnue";
		}
	}

bool WMPGLineupIds::IsComplete() const
	{
	return starters.size() == 11 && std::none_of(starters.begin(), starters.end(), [](const std::string& id) { return id.empty(); });
	}

WMPGLineupIds WMPGToLineupIds(const WMPGMatch& match, const WMPGTeamSheet& sheet)
	{
	auto id = [&](int index) { return index >= 0 && index < static_cast<int>(match.players.size()) ? match.players[index].id : std::string(); };

	WMPGLineupIds lineup;
	lineup.composition = sheet.composition;

	for (int starter : sheet.starters) lineup.starters.push_back(id(starter));
	for (int sub : sheet.bench) lineup.bench.push_back(id(sub));

	lineup.captain = id(sheet.captain);

	for (const WMPGTacticalSub& sub : sheet.tacticalSubs)
		lineup.tacticalSubs.push_back({ id(sub.starter), id(sub.sub), sub.threshold });

	lineup.bonus = sheet.bonus;
	lineup.bonusTarget = id(sheet.bonusTarget);
	return lineup;
	}

WMPGTeamSheet WMPGToTeamSheet(const WMPGLineupIds& lineup, const WMPGMatch& match)
	{
	auto index = [&](const std::string& id) { return id.empty() ? -1 : match.FindPlayer(id); };

	WMPGTeamSheet sheet;
	sheet.composition = lineup.composition;
	sheet.starters.assign(11, -1);

	for (std::size_t i = 0; i < lineup.starters.size() && i < 11; ++i)
		sheet.starters[i] = index(lineup.starters[i]);

	for (const std::string& id : lineup.bench)
		if (const int sub = index(id); sub >= 0)
			sheet.bench.push_back(sub);

	sheet.captain = index(lineup.captain);

	for (const WMPGLineupIds::Sub& sub : lineup.tacticalSubs)
		{
		const int starter = index(sub.starter);
		const int substitute = index(sub.sub);
		if (starter >= 0 && substitute >= 0)
			sheet.tacticalSubs.push_back({ starter, substitute, sub.threshold });
		}

	sheet.bonus = lineup.bonus;
	sheet.bonusTarget = index(lineup.bonusTarget);
	return sheet;
	}

const WMPGCoachTeam* WMPGMatchDay::FindTeam(const std::string& id) const
	{
	const auto iterator = teams.find(id);
	return iterator != teams.end() ? &iterator->second : nullptr;
	}

std::string WMPGMatchDay::TeamName(const std::string& id) const
	{
	const WMPGCoachTeam* team = FindTeam(id);
	return team && !team->name.empty() ? team->name : id;
	}
