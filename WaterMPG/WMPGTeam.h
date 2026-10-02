#pragma once

#include <string>
#include <vector>

class WMPGChampionship;
class WMPGPlayer;

class WMPGTeam
	{
	public:
		WMPGTeam() = default;
		WMPGTeam(const std::string& name, WMPGChampionship* championship);

		const std::string& GetName() const { return m_name; }
		WMPGChampionship* GetChampionship() const { return m_championship; }
		const std::vector<WMPGPlayer*>& GetPlayers() const { return m_players; }

		void SetName(const std::string& name) { m_name = name; }
		void SetChampionship(WMPGChampionship* championship) { m_championship = championship; }

		void AddPlayer(WMPGPlayer* player);

	private:
		std::string m_name;
		WMPGChampionship* m_championship = nullptr;
		std::vector<WMPGPlayer*> m_players;
	};