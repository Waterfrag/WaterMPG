#include "WMPGFootballMatch.h"

WMPGFootballMatch::WMPGFootballMatch(WMPGGameweek* gameweek, WMPGTeam* homeTeam, WMPGTeam* awayTeam) :
	m_gameweek(gameweek),
	m_homeTeam(homeTeam),
	m_awayTeam(awayTeam)
	{
	}

void WMPGFootballMatch::SetScore(int homeScore, int awayScore)
	{
	m_homeScore = homeScore;
	m_awayScore = awayScore;
	}

void WMPGFootballMatch::ClearScore()
	{
	m_homeScore.reset();
	m_awayScore.reset();
	}