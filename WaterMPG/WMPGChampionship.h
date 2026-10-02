#pragma once

#include <string>
#include <vector>

class WMPGTeam;
class WMPGGameweek;

class WMPGChampionship
	{
	public:
		WMPGChampionship() = default;
		WMPGChampionship(const std::string& name, int startYear, int endYear);

		const std::string& GetName() const { return m_name; }
		int GetStartYear() const { return m_startYear; }
		int GetEndYear() const { return m_endYear; }

		const std::vector<WMPGTeam*>& GetTeams() const { return m_teams; }
		const std::vector<WMPGGameweek*>& GetGameweeks() const { return m_gameweeks; }

		void SetName(const std::string& name) { m_name = name; }
		void SetStartYear(int year) { m_startYear = year; }
		void SetEndYear(int year) { m_endYear = year; }

		void AddTeam(WMPGTeam* team);
		void AddGameweek(WMPGGameweek* gameweek);

	private:
		std::string m_name;
		int m_startYear = 0;
		int m_endYear = 0;

		std::vector<WMPGTeam*> m_teams;
		std::vector<WMPGGameweek*> m_gameweeks;
	};