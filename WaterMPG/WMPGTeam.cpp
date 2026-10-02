#include "WMPGTeam.h"

WMPGTeam::WMPGTeam(const std::string& name, WMPGChampionship* championship) :
	m_name(name),
	m_championship(championship)
	{
	}

void WMPGTeam::AddPlayer(WMPGPlayer* player)
	{
	m_players.push_back(player);
	}