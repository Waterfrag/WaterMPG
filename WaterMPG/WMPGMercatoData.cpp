#include "WMPGMercatoData.h"

const char* WMPGPositionShortName(WMPGPlayerPosition position)
	{
	switch (position)
		{
		case WMPGPlayerPosition::Goalkeeper: return "G";
		case WMPGPlayerPosition::Defender: return "D";
		case WMPGPlayerPosition::Midfielder: return "M";
		case WMPGPlayerPosition::Forward: return "A";
		}

	return "?";
	}

const char* WMPGPositionName(WMPGPlayerPosition position)
	{
	switch (position)
		{
		case WMPGPlayerPosition::Goalkeeper: return "Gardiens";
		case WMPGPlayerPosition::Defender: return "Defenseurs";
		case WMPGPlayerPosition::Midfielder: return "Milieux";
		case WMPGPlayerPosition::Forward: return "Attaquants";
		}

	return "?";
	}

const char* WMPGUltraPositionShortName(WMPGUltraPosition position)
	{
	switch (position)
		{
		case WMPGUltraPosition::Goalkeeper: return "G";
		case WMPGUltraPosition::CentralDefender: return "DC";
		case WMPGUltraPosition::FullBack: return "DL";
		case WMPGUltraPosition::DefensiveMidfielder: return "MD";
		case WMPGUltraPosition::OffensiveMidfielder: return "MO";
		case WMPGUltraPosition::Forward: return "A";
		case WMPGUltraPosition::Unknown: break;
		}

	return "?";
	}

const char* WMPGAvailabilityName(WMPGPlayerAvailability availability)
	{
	switch (availability)
		{
		case WMPGPlayerAvailability::Uncertain: return "Incertain";
		case WMPGPlayerAvailability::Injured: return "Blesse";
		case WMPGPlayerAvailability::Suspended: return "Suspendu";
		case WMPGPlayerAvailability::Absent: return "Absent";
		case WMPGPlayerAvailability::Available:
		case WMPGPlayerAvailability::Unknown: break;
		}

	return "";
	}

std::string WMPGPlayerProfile::GetDisplayName() const
	{
	if (firstName.empty()) return lastName;
	if (lastName.empty()) return firstName;

	return firstName.substr(0, 1) + ". " + lastName;
	}

const WMPGClubProfile* WMPGMercatoDataSet::FindClub(const std::string& clubId) const
	{
	const auto iterator = clubs.find(clubId);
	return iterator != clubs.end() ? &iterator->second : nullptr;
	}

const WMPGPlayerProfile* WMPGMercatoDataSet::FindPlayer(const std::string& playerId) const
	{
	for (const WMPGPlayerProfile& player : players)
		if (player.id == playerId)
			return &player;

	return nullptr;
	}

std::string WMPGMercatoDataSet::GetClubName(const std::string& clubId) const
	{
	const WMPGClubProfile* club = FindClub(clubId);

	if (club == nullptr) return clubId;
	if (!club->shortName.empty()) return club->shortName;

	return club->name;
	}
