// Modele de match MPG (voir WMPGMatchModel.h) : noms des bonus, formations, feuilles de match.

#include "WMPGMatchModel.h"

namespace
	{
	// Indexe par WMPGBonus (meme ordre que l'enum).
	struct BonusInfo
		{
		const char* apiName;
		const char* name;
		const char* description;
		};

	const BonusInfo BONUSES[WMPG_BONUS_COUNT] =
		{
			{ "", "Aucun", "Pas de bonus." },
			{ "removeGoal", "Valise a Nanard", "Annule le but (reel ou MPG) du joueur adverse vise, s'il marque." },
			{ "boostOnePlayer", "McDo+", "+1 a un joueur de champ (non cumulable avec le capitaine)." },
			{ "nerfGoalkeeper", "Suarez", "-1 au gardien adverse." },
			{ "boostAllPlayers", "Zahia", "+0,5 a chacun de ses joueurs." },
			{ "mirror", "Miroir", "Retourne le bonus de l'adversaire contre lui (perdu s'il n'en joue pas)." },
			{ "blockTacticalSubs", "Tonton Pat'", "Bloque les remplacements tactiques adverses." },
			{ "fourStrikers", "4-2-4", "Autorise la formation 4-2-4 (bonus defense a 4)." },
			{ "nerfAllPlayers", "Cheat Code", "-0,5 a chaque joueur de champ adverse." }
		};
	}

const char* WMPGBonusApiName(WMPGBonus bonus)
	{
	const int index = static_cast<int>(bonus);
	return index >= 0 && index < WMPG_BONUS_COUNT ? BONUSES[index].apiName : "";
	}

const char* WMPGBonusName(WMPGBonus bonus)
	{
	const int index = static_cast<int>(bonus);
	return index >= 0 && index < WMPG_BONUS_COUNT ? BONUSES[index].name : "";
	}

const char* WMPGBonusDescription(WMPGBonus bonus)
	{
	const int index = static_cast<int>(bonus);
	return index >= 0 && index < WMPG_BONUS_COUNT ? BONUSES[index].description : "";
	}

WMPGBonus WMPGBonusFromApiName(const std::string& name)
	{
	for (int i = 1; i < WMPG_BONUS_COUNT; ++i)
		if (name == BONUSES[i].apiName)
			return static_cast<WMPGBonus>(i);
	return WMPGBonus::None;
	}

bool WMPGParseComposition(const std::string& composition, WMPGComposition& counts)
	{
	if (composition.size() != 3)
		return false;

	counts = { 1, composition[0] - '0', composition[1] - '0', composition[2] - '0' };

	for (int count : counts)
		if (count < 1 || count > 6)
			return false;

	return counts[1] + counts[2] + counts[3] == 10;
	}

const std::vector<std::string>& WMPGStandardCompositions()
	{
	static const std::vector<std::string> compositions = { "343", "352", "433", "442", "451", "532", "541" };
	return compositions;
	}

bool WMPGTeamSheet::HasLineup() const
	{
	if (starters.size() != 11)
		return false;

	for (int starter : starters)
		if (starter >= 0)
			return true;

	return false;
	}

int WMPGMatch::FindPlayer(const std::string& id) const
	{
	for (std::size_t i = 0; i < players.size(); ++i)
		if (players[i].id == id)
			return static_cast<int>(i);
	return -1;
	}

int WMPGMatch::AddPlayer(const WMPGMatchPlayer& player)
	{
	const int existing = FindPlayer(player.id);
	if (existing >= 0)
		return existing;

	players.push_back(player);
	return static_cast<int>(players.size()) - 1;
	}

int WMPGMatchResult::Points(bool homeSide) const
	{
	const int ours = homeSide ? home.score : away.score;
	const int theirs = homeSide ? away.score : home.score;
	return ours > theirs ? 3 : ours == theirs ? 1 : 0;
	}
