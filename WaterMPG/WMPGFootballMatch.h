#pragma once

#include <optional>

class WMPGGameweek;
class WMPGTeam;

class WMPGFootballMatch
	{
	public:
		WMPGFootballMatch() = default;
		WMPGFootballMatch(WMPGGameweek* gameweek, WMPGTeam* homeTeam, WMPGTeam* awayTeam);

		WMPGGameweek* GetGameweek() const { return m_gameweek; }
		WMPGTeam* GetHomeTeam() const { return m_homeTeam; }
		WMPGTeam* GetAwayTeam() const { return m_awayTeam; }

		bool HasScore() const { return m_homeScore.has_value() && m_awayScore.has_value(); }
		const std::optional<int>& GetHomeScore() const { return m_homeScore; }
		const std::optional<int>& GetAwayScore() const { return m_awayScore; }

		void SetGameweek(WMPGGameweek* gameweek) { m_gameweek = gameweek; }
		void SetHomeTeam(WMPGTeam* team) { m_homeTeam = team; }
		void SetAwayTeam(WMPGTeam* team) { m_awayTeam = team; }

		void SetScore(int homeScore, int awayScore);
		void ClearScore();

	private:
		WMPGGameweek* m_gameweek = nullptr;
		WMPGTeam* m_homeTeam = nullptr;
		WMPGTeam* m_awayTeam = nullptr;

		std::optional<int> m_homeScore;
		std::optional<int> m_awayScore;
	};