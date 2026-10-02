#include "WMPGChampionship.h"

WMPGChampionship::WMPGChampionship(const std::string& name, int startYear, int endYear) :
	m_name(name),
	m_startYear(startYear),
	m_endYear(endYear)
	{
	}

void WMPGChampionship::AddTeam(WMPGTeam* team)
	{
	m_teams.push_back(team);
	}

void WMPGChampionship::AddGameweek(WMPGGameweek* gameweek)
	{
	m_gameweeks.push_back(gameweek);
	}