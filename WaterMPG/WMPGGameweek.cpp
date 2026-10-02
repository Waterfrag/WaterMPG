#include "WMPGGameweek.h"

WMPGGameweek::WMPGGameweek(int number, WMPGChampionship* championship) :
	m_number(number),
	m_championship(championship)
	{
	}

void WMPGGameweek::AddMatch(WMPGFootballMatch* match)
	{
	m_matches.push_back(match);
	}