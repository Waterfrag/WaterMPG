#pragma once

#include <string>

class WMPGTeam;

enum class WMPGPlayerPosition
	{
	Goalkeeper,
	Defender,
	Midfielder,
	Forward
	};

class WMPGPlayer
	{
	public:
		WMPGPlayer() = default;
		WMPGPlayer(const std::string& name, WMPGPlayerPosition position, WMPGTeam* team);

		const std::string& GetName() const { return m_name; }
		WMPGPlayerPosition GetPosition() const { return m_position; }
		WMPGTeam* GetTeam() const { return m_team; }

		void SetName(const std::string& name) { m_name = name; }
		void SetPosition(WMPGPlayerPosition position) { m_position = position; }
		void SetTeam(WMPGTeam* team) { m_team = team; }

	private:
		std::string m_name;
		WMPGPlayerPosition m_position = WMPGPlayerPosition::Goalkeeper;
		WMPGTeam* m_team = nullptr;
	};