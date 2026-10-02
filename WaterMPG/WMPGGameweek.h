#pragma once

#include <vector>

class WMPGChampionship;
class WMPGFootballMatch;

class WMPGGameweek
	{
	public:
		WMPGGameweek() = default;
		WMPGGameweek(int number, WMPGChampionship* championship);

		int GetNumber() const { return m_number; }
		WMPGChampionship* GetChampionship() const { return m_championship; }
		const std::vector<WMPGFootballMatch*>& GetMatches() const { return m_matches; }

		void SetNumber(int number) { m_number = number; }
		void SetChampionship(WMPGChampionship* championship) { m_championship = championship; }

		void AddMatch(WMPGFootballMatch* match);

	private:
		int m_number = 0;
		WMPGChampionship* m_championship = nullptr;
		std::vector<WMPGFootballMatch*> m_matches;
	};