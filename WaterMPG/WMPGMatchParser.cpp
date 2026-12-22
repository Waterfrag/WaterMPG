#include "WMPGMatchParser.h"

#include <WUJson.h>

#include <cmath>
#include <cstdlib>
#include <set>

// Conversion des reponses MPG (matchs entre coachs, compos) vers le modele du moteur de match
// (WMPGMatch : liste de joueurs + deux feuilles de match qui les designent par indice).

namespace
	{
	// Memes conventions que WMPGApiDataProvider (lecture tolerante, poste 1..4 = G, D, M, A).
	int ToInt(const Water::WUJson& json, int defaultValue = 0)
		{
		if (json.IsNumber()) return static_cast<int>(std::lround(json.GetNumber()));
		if (json.IsString())
			{
			try { return std::stoi(json.GetString()); }
			catch (...) {}
			}
		return defaultValue;
		}

	std::string ToString(const Water::WUJson& json)
		{
		return json.IsString() ? json.GetString() : std::string();
		}

	WMPGPlayerPosition ToPosition(int position)
		{
		switch (position)
			{
			case 2: return WMPGPlayerPosition::Defender;
			case 3: return WMPGPlayerPosition::Midfielder;
			case 4: return WMPGPlayerPosition::Forward;
			default: return WMPGPlayerPosition::Goalkeeper;
			}
		}

	// Rotaldo : joueur fictif que MPG place dans une case laissee vide (note forfaitaire, voir
	// WMPGMatchEngine) ; traite ici comme une case vide.
	bool IsRotaldo(const std::string& id)
		{
		return id.rfind("rotaldo", 0) == 0;
		}

	bool IsFinishedPeriod(const std::string& period)
		{
		return period == "fullTime" || period == "finished" || period == "ended" || period == "afterPenalties";
		}

	// Identifiant de joueur d'une case de playersOnPitch : objet { playerId }, chaine ou null.
	std::string SlotPlayerId(const Water::WUJson& slot)
		{
		if (slot.IsString()) return slot.GetString();
		if (slot.IsObject()) return ToString(slot.Get("playerId"));
		return {};
		}

	// Bonus joue par une equipe d'un match de division : { nomApi: { playerId? } }. "captain" et
	// "boostDefense*" ne sont pas des bonus a stock et sont ignores ; s'il y en a plusieurs, le dernier l'emporte.
	void ReadBonus(const Water::WUJson& bonuses, WMPGTeamSheet& sheet, WMPGMatch& match)
		{
		if (!bonuses.IsObject())
			return;

		for (const std::string& key : bonuses.GetKeys())
			{
			if (key == "captain" || key.rfind("boostDefense", 0) == 0)
				continue;

			const WMPGBonus bonus = WMPGBonusFromApiName(key);
			if (bonus == WMPGBonus::None)
				continue;

			sheet.bonus = bonus;
			const Water::WUJson detail = bonuses.Get(key);

			// McDo+ : notre joueur. Valise : joueur adverse vise.
			if (bonus == WMPGBonus::BoostOnePlayer || bonus == WMPGBonus::RemoveGoal)
				sheet.bonusTarget = match.FindPlayer(ToString(detail.Get("playerId")));

			// Miroir : { "<bonus retourne>": { playerId... } } -> cible du bonus recupere.
			if (bonus == WMPGBonus::Mirror && detail.IsObject())
				for (const std::string& mirrored : detail.GetKeys())
					if (detail.Get(mirrored).IsObject() && detail.Get(mirrored).Get("playerId").IsString())
						sheet.bonusTarget = match.FindPlayer(ToString(detail.Get(mirrored).Get("playerId")));
			}
		}

	// Remplacements tactiques : [ { starterId, subId, rating (seuil, 5 par defaut) } ].
	void ReadTacticalSubs(const Water::WUJson& subs, WMPGTeamSheet& sheet, const WMPGMatch& match)
		{
		if (!subs.IsArray())
			return;

		for (const Water::WUJson& sub : subs.GetArray())
			{
			WMPGTacticalSub entry;
			entry.starter = match.FindPlayer(ToString(sub.Get("starterId")));
			entry.sub = match.FindPlayer(ToString(sub.Get("subId")));
			entry.threshold = sub.Get("rating").GetNumber(5.0);

			if (entry.starter >= 0 && entry.sub >= 0)
				sheet.tacticalSubs.push_back(entry);
			}
		}

	// Remplacements live : isLiveSubstitutesEnabled + liveSubstitutesHistory [{ subId, subOffId, positionOnPitch }].
	void ReadLiveSubs(const Water::WUJson& side, WMPGTeamSheet& sheet, const std::function<int(const std::string&)>& find)
		{
		sheet.liveSubstitutes = side.Get("isLiveSubstitutesEnabled").GetBool(false);

		const Water::WUJson history = side.Get("liveSubstitutesHistory");
		if (!history.IsArray())
			return;

		for (const Water::WUJson& entry : history.GetArray())
			{
			WMPGLiveSub live;
			live.slot = ToInt(entry.Get("positionOnPitch")) - 1;
			live.sub = find(ToString(entry.Get("subId")));
			live.subOff = find(ToString(entry.Get("subOffId")));

			if (live.slot >= 0 && live.slot < 11 && live.sub >= 0)
				sheet.liveSubs.push_back(live);
			}
		}

	// Feuille de match : 1..11 titulaires, 12..18 remplacants.
	// original : titulaires d'origine (starterId des cases ou un remplacant est entre, sinon l'occupant).
	void ReadSlots(const Water::WUJson& playersOnPitch, WMPGTeamSheet& sheet, const WMPGMatch& match, std::vector<int>* original = nullptr)
		{
		sheet.starters.assign(11, -1);
		sheet.bench.clear();
		if (original) original->assign(11, -1);

		for (int slot = 1; slot <= 18; ++slot)
			{
			const Water::WUJson entry = playersOnPitch.Get(std::to_string(slot));
			const std::string id = SlotPlayerId(entry);
			const int index = id.empty() || IsRotaldo(id) ? -1 : match.FindPlayer(id);

			if (slot <= 11 && original)
				{
				const std::string starterId = entry.IsObject() ? ToString(entry.Get("starterId")) : std::string();
				(*original)[slot - 1] = starterId.empty() || IsRotaldo(starterId) ? index : match.FindPlayer(starterId);
				}

			if (slot <= 11)
				sheet.starters[slot - 1] = index;
			else if (index >= 0)
				sheet.bench.push_back(index);
			}
		}

	// Joueurs d'une equipe : players { id: { playerId, lastName, firstName, clubId, position, goals,
	// ownGoals, matchId (match reel), compositionStatus, status, rating, hasMatchPostponed, bonusRating,
	// mpgGoals, canceledGoal } }. Etat : note presente -> a joue ; match MPG valide, match reel termine
	// ou reporte, ou statut d'absence -> n'a pas joue ; sinon en attente (match reel a venir ou en cours).
	void ReadSidePlayers(const Water::WUJson& side, WMPGDivisionMatch& result, bool home)
		{
		WMPGTeamSheet& sheet = home ? result.match.home : result.match.away;
		WMPGMatch& match = result.match;

		sheet.teamId = ToString(side.Get("teamId"));
		sheet.composition = ToString(side.Get("composition"));
		if (sheet.composition.empty()) sheet.composition = "343";

		const Water::WUJson players = side.Get("players");

		if (players.IsObject())
			{
			for (const std::string& key : players.GetKeys())
				{
				if (IsRotaldo(key))
					continue;

				const Water::WUJson json = players.Get(key);

				WMPGMatchPlayer player;
				player.id = ToString(json.Get("playerId"));
				if (player.id.empty()) player.id = key;

				player.name = ToString(json.Get("lastName"));
				if (player.name.empty()) player.name = ToString(json.Get("firstName"));
				player.clubId = ToString(json.Get("clubId"));
				player.position = ToPosition(ToInt(json.Get("position"), 1));
				player.goals = ToInt(json.Get("goals"));
				player.ownGoals = ToInt(json.Get("ownGoals"));

				const std::string matchId = ToString(json.Get("matchId"));
				const auto period = result.realMatchPeriods.find(matchId);
				const bool periodKnown = period != result.realMatchPeriods.end() && !period->second.empty();
				const bool matchFinished = periodKnown && IsFinishedPeriod(period->second);

				if (periodKnown && !matchFinished)
					{
					player.matchLive = true;
					const auto time = result.realMatchTimes.find(matchId);
					if (time != result.realMatchTimes.end()) player.matchTime = time->second;
					}

				const int compositionStatus = ToInt(json.Get("compositionStatus"));
				const int performanceStatus = ToInt(json.Get("status"));

				if (json.Get("rating").IsNumber())
					{
					player.state = WMPGPerformanceState::Played;
					player.rating = json.Get("rating").GetNumber();
					}
				else if (result.status == WMPGDivisionMatchStatus::Finished || matchFinished
					|| json.Get("hasMatchPostponed").GetBool(false)
					|| compositionStatus == 3 || performanceStatus >= 3)
					player.state = WMPGPerformanceState::DidNotPlay;
				else
					player.state = WMPGPerformanceState::Pending;

				match.AddPlayer(player);

				WMPGServerPlayerResult server;
				server.bonusRating = json.Get("bonusRating").GetNumber(0.0);
				server.mpgGoals = ToInt(json.Get("mpgGoals"));
				server.canceledGoals = ToInt(json.Get("canceledGoal"));
				result.serverResults[player.id] = server;
				}
			}
		}

	// Apres ReadSidePlayers des deux equipes (la Valise vise un joueur adverse).
	void ReadSideSheet(const Water::WUJson& side, WMPGDivisionMatch& result, bool home)
		{
		WMPGTeamSheet& sheet = home ? result.match.home : result.match.away;
		WMPGMatch& match = result.match;

		ReadSlots(side.Get("playersOnPitch"), sheet, match, &result.originalStarters[home ? 0 : 1]);
		sheet.captain = match.FindPlayer(ToString(side.Get("captain")));
		ReadTacticalSubs(side.Get("tacticalSubs"), sheet, match);
		ReadLiveSubs(side, sheet, [&](const std::string& id) { return match.FindPlayer(id); });
		ReadBonus(side.Get("bonuses"), sheet, match);

		if (side.Get("score").IsNumber())
			(home ? result.serverHomeScore : result.serverAwayScore) = ToInt(side.Get("score"));
		}
	}

// Champs lus : id, divisionId, status (0 a venir, 1 en cours, 2 valide), divisionGameWeek,
// championshipGameWeekNumber, championshipMatches { id: { period, matchTime } } (detail seulement),
// home / away { teamId, composition, players, playersOnPitch, captain, tacticalSubs, bonuses, score,
// isLiveSubstitutesEnabled, liveSubstitutesHistory }.
WMPGDivisionMatch WMPGParseDivisionMatch(const Water::WUJson& json)
	{
	WMPGDivisionMatch result;

	result.id = ToString(json.Get("id"));
	result.divisionId = ToString(json.Get("divisionId"));
	result.status = static_cast<WMPGDivisionMatchStatus>(ToInt(json.Get("status")));
	result.divisionGameweek = ToInt(json.Get("divisionGameWeek"));
	result.realGameweek = ToInt(json.Get("championshipGameWeekNumber"));

	// Anciennes reponses sans divisionGameWeek : mpg_division_match_<ligue>_<n>_<division>_<journee>_<match>_<dom>_<ext>.
	if (result.divisionGameweek == 0)
		{
		std::vector<std::string> parts;
		std::size_t start = 0;
		for (std::size_t end; (end = result.id.find('_', start)) != std::string::npos; start = end + 1)
			parts.push_back(result.id.substr(start, end - start));
		parts.push_back(result.id.substr(start));

		if (parts.size() >= 4)
			result.divisionGameweek = std::atoi(parts[parts.size() - 4].c_str());
		}

	const Water::WUJson realMatches = json.Get("championshipMatches");
	if (realMatches.IsObject())
		for (const std::string& id : realMatches.GetKeys())
			{
			const Water::WUJson realMatch = realMatches.Get(id);
			result.realMatchPeriods[id] = ToString(realMatch.Get("period"));
			result.realMatchTimes[id] = ToString(realMatch.Get("matchTime"));
			}

	ReadSidePlayers(json.Get("home"), result, true);
	ReadSidePlayers(json.Get("away"), result, false);
	ReadSideSheet(json.Get("home"), result, true);
	ReadSideSheet(json.Get("away"), result, false);

	return result;
	}

std::vector<WMPGDivisionMatch> WMPGParseDivisionMatches(const Water::WUJson& json)
	{
	std::vector<WMPGDivisionMatch> matches;

	const Water::WUJson list = json.Get("divisionMatches");
	if (list.IsArray())
		for (const Water::WUJson& match : list.GetArray())
			matches.push_back(WMPGParseDivisionMatch(match));

	return matches;
	}

// Format : { composition "343", playersOnPitch { "1".."18": playerId | { playerId } | null }, tacticalSubs,
// captain, isLiveSubstitutesEnabled, liveSubstitutesHistory, selectedBonus { name, playerId },
// availableBonuses { nomApi: stock } }. Les joueurs sont ajoutes a match au fil de la lecture (ensure).
WMPGFormationInfo WMPGParseFormation(const Water::WUJson& json, WMPGMatch& match, const WMPGPlayerLookup& lookup)
	{
	WMPGFormationInfo info;
	WMPGTeamSheet& sheet = info.sheet;

	sheet.composition = ToString(json.Get("composition"));
	if (sheet.composition.empty()) sheet.composition = "343";

	auto ensure = [&](const std::string& id) -> int
		{
		if (id.empty() || IsRotaldo(id)) return -1;

		const int existing = match.FindPlayer(id);
		if (existing >= 0) return existing;

		WMPGMatchPlayer player;
		player.id = id;
		player.name = id;

		if (lookup)
			if (const auto found = lookup(id))
				player = *found;

		return match.AddPlayer(player);
		};

	const Water::WUJson playersOnPitch = json.Get("playersOnPitch");
	sheet.starters.assign(11, -1);

	for (int slot = 1; slot <= 18; ++slot)
		{
		const int index = ensure(SlotPlayerId(playersOnPitch.Get(std::to_string(slot))));

		if (slot <= 11)
			sheet.starters[slot - 1] = index;
		else if (index >= 0)
			sheet.bench.push_back(index);
		}

	const Water::WUJson subs = json.Get("tacticalSubs");
	if (subs.IsArray())
		for (const Water::WUJson& sub : subs.GetArray())
			{
			WMPGTacticalSub entry;
			entry.starter = ensure(ToString(sub.Get("starterId")));
			entry.sub = ensure(ToString(sub.Get("subId")));
			entry.threshold = sub.Get("rating").GetNumber(5.0);
			if (entry.starter >= 0 && entry.sub >= 0)
				sheet.tacticalSubs.push_back(entry);
			}

	sheet.captain = ensure(ToString(json.Get("captain")));
	ReadLiveSubs(json, sheet, ensure);

	const Water::WUJson selected = json.Get("selectedBonus");
	if (selected.IsObject())
		{
		sheet.bonus = WMPGBonusFromApiName(ToString(selected.Get("name")));
		info.hasSelectedBonus = sheet.bonus != WMPGBonus::None;
		if (sheet.bonus == WMPGBonus::BoostOnePlayer)
			sheet.bonusTarget = ensure(ToString(selected.Get("playerId")));
		}

	const Water::WUJson available = json.Get("availableBonuses");
	if (available.IsObject())
		for (const std::string& key : available.GetKeys())
			{
			const WMPGBonus bonus = WMPGBonusFromApiName(key);
			if (bonus != WMPGBonus::None)
				info.availableBonuses[bonus] = ToInt(available.Get(key));
			}

	return info;
	}

// Compo finale officielle -> feuille equivalente pour le moteur : les joueurs
// entres en cours (presents aussi sur le banc) remplacent un titulaire fictif absent.
WMPGMatch WMPGFinalLineupMatch(const WMPGDivisionMatch& source)
	{
	WMPGMatch match = source.match;

	auto convert = [&](WMPGTeamSheet& sheet, const char* side)
		{
		const std::set<int> bench(sheet.bench.begin(), sheet.bench.end());
		WMPGComposition composition;
		if (!WMPGParseComposition(sheet.composition, composition)) composition = { 1, 3, 4, 3 };

		std::vector<WMPGPlayerPosition> lines;
		for (int line = 0; line < 4; ++line)
			for (int k = 0; k < composition[line]; ++k)
				lines.push_back(static_cast<WMPGPlayerPosition>(line));

		sheet.bench.clear();
		sheet.tacticalSubs.clear();
		sheet.liveSubstitutes = false;
		sheet.liveSubs.clear();

		for (int i = 0; i < 11; ++i)
			{
			const int player = sheet.starters[i];
			if (player < 0 || !bench.contains(player))
				continue;

			WMPGMatchPlayer absent;
			absent.id = std::string("absent_") + side + "_" + std::to_string(i);
			absent.name = "(titulaire remplace)";
			absent.position = lines[i];
			absent.state = WMPGPerformanceState::DidNotPlay;

			const int dummy = match.AddPlayer(absent);
			sheet.starters[i] = dummy;
			sheet.tacticalSubs.push_back({ dummy, player, 0.0 });
			}
		};

	convert(match.home, "home");
	convert(match.away, "away");
	return match;
	}
