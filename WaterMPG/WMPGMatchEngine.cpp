#include "WMPGMatchEngine.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <string>

namespace
	{
	constexpr double EPSILON = 1e-9;

	int LineIndex(WMPGPlayerPosition position) { return static_cast<int>(position); }
	WMPGPlayerPosition LineFromIndex(int index) { return static_cast<WMPGPlayerPosition>(index); }

	const char* LineShortName(int line)
		{
		static const char* names[] = { "G", "D", "M", "A" };
		return line >= 0 && line < 4 ? names[line] : "?";
		}

	std::string FormatRating(double value)
		{
		char buffer[32];
		std::snprintf(buffer, sizeof(buffer), std::fabs(value * 2.0 - std::round(value * 2.0)) < 1e-6 ? "%.1f" : "%.2f", value);
		return buffer;
		}

	// Bonus des deux equipes apres application du Miroir.
	struct EffectiveBonus
		{
		WMPGBonus bonus = WMPGBonus::None;
		int target = -1;
		bool stolen = false;    // Notre bonus a ete vole par un Miroir adverse.
		bool mirrored = false;  // Notre bonus vient d'un Miroir.
		};

	void ResolveBonuses(const WMPGTeamSheet& home, const WMPGTeamSheet& away, EffectiveBonus& homeBonus, EffectiveBonus& awayBonus)
		{
		homeBonus = { home.bonus, home.bonusTarget };
		awayBonus = { away.bonus, away.bonusTarget };

		auto mirror = [](EffectiveBonus& owner, EffectiveBonus& victim)
			{
			owner.bonus = WMPGBonus::None;

			switch (victim.bonus)
				{
				case WMPGBonus::None:
				case WMPGBonus::Mirror:
					return;

				// La formation 4-2-4 reste en place.
				case WMPGBonus::FourStrikers:
					return;

				// McDo+ : la cible est un joueur adverse, le bonus est simplement perdu.
				case WMPGBonus::BoostOnePlayer:
					victim.bonus = WMPGBonus::None;
					victim.stolen = true;
					return;

				default:
					owner.bonus = victim.bonus;
					owner.mirrored = true;
					victim.bonus = WMPGBonus::None;
					victim.stolen = true;
					return;
				}
			};

		if (homeBonus.bonus == WMPGBonus::Mirror && awayBonus.bonus == WMPGBonus::Mirror)
			{
			homeBonus.bonus = WMPGBonus::None;
			awayBonus.bonus = WMPGBonus::None;
			}
		else if (homeBonus.bonus == WMPGBonus::Mirror)
			mirror(homeBonus, awayBonus);
		else if (awayBonus.bonus == WMPGBonus::Mirror)
			mirror(awayBonus, homeBonus);
		}

	class TeamBuilder
		{
		public:
			TeamBuilder(const WMPGMatch& match, const WMPGTeamSheet& sheet, const WMPGMatchRules& rules, WMPGTeamResult& result, bool withEvents)
				: m_match(match), m_sheet(sheet), m_rules(rules), m_result(result), m_withEvents(withEvents), m_used(match.players.size(), 0)
				{
				}

			void BuildLineup(bool tacticalSubsBlocked)
				{
				WMPGComposition composition;
				if (!WMPGParseComposition(m_sheet.composition, composition))
					composition = { 1, 3, 4, 3 };

				m_composition = composition;
				m_result.lineup.assign(11, WMPGLineupEntry{});

				int slot = 0;
				for (int line = 0; line < 4; ++line)
					for (int k = 0; k < composition[line] && slot < 11; ++k)
						m_result.lineup[slot++].line = LineFromIndex(line);

				for (int starter : m_sheet.starters)
					if (Valid(starter)) m_used[starter] = 1;

				// 1. Titulaires.
				std::array<int, 11> absentStarter;
				absentStarter.fill(-2);

				for (int i = 0; i < 11; ++i)
					{
					WMPGLineupEntry& entry = m_result.lineup[i];
					const int starter = i < static_cast<int>(m_sheet.starters.size()) ? m_sheet.starters[i] : -1;

					if (Valid(starter) && Player(starter).state == WMPGPerformanceState::Played)
						{
						entry.player = starter;
						entry.rating = Player(starter).rating;
						}
					else if (Valid(starter) && Player(starter).state == WMPGPerformanceState::Pending)
						{
						entry.player = starter;
						entry.pending = true;
						}
					else
						absentStarter[i] = starter;
					}

				// Remplacements live : seuls ceux du coach comptent, un absent non remplace est un Rotaldo.
				if (m_sheet.liveSubstitutes)
					{
					ApplyLiveSubs(absentStarter, tacticalSubsBlocked);

					for (int i = 0; i < 11; ++i)
						if (absentStarter[i] != -2)
							SetRotaldo(m_result.lineup[i], absentStarter[i]);
					return;
					}

				// 2. Titulaires absents : remplacant prevu, puis meme poste, puis poste inferieur, sinon Rotaldo.
				for (int i = 0; i < 11; ++i)
					if (absentStarter[i] != -2)
						ReplaceAbsent(i, absentStarter[i]);

				// 3. Remplacements tactiques (note sous le seuil).
				if (tacticalSubsBlocked)
					{
					if (!m_sheet.tacticalSubs.empty())
						Event("Remplacements tactiques bloques par le Tonton Pat' adverse.");
					}
				else
					ApplyTacticalSubs();
				}

			void ApplyBonuses(const EffectiveBonus& ours, const EffectiveBonus& theirs)
				{
				const int defenders = m_composition[1];
				const double defenseBonus = defenders >= 5 ? m_rules.defenseBonus5 : defenders == 4 ? m_rules.defenseBonus4 : 0.0;
				const bool captainBlocked = ours.bonus == WMPGBonus::BoostOnePlayer && ours.target == m_sheet.captain;

				for (WMPGLineupEntry& entry : m_result.lineup)
					{
					if (entry.origin == WMPGLineupOrigin::Rotaldo)
						{
						entry.finalRating = entry.rating;
						continue;
						}

					const bool goalkeeper = entry.line == WMPGPlayerPosition::Goalkeeper;

					if (entry.origin == WMPGLineupOrigin::Starter && entry.line == WMPGPlayerPosition::Defender)
						entry.defenseBonus = defenseBonus;

					if (entry.player >= 0 && entry.player == m_sheet.captain && !goalkeeper && !captainBlocked)
						entry.captainBonus = m_rules.captainBonus;

					if (ours.bonus == WMPGBonus::BoostOnePlayer && entry.player >= 0 && entry.player == ours.target)
						entry.specialBonus += m_rules.boostOnePlayer;
					if (ours.bonus == WMPGBonus::BoostAllPlayers && (!goalkeeper || m_rules.boostAllIncludesGoalkeeper))
						entry.specialBonus += m_rules.boostAllPlayers;
					if (theirs.bonus == WMPGBonus::NerfGoalkeeper && goalkeeper)
						entry.specialBonus += m_rules.nerfGoalkeeper;
					if (theirs.bonus == WMPGBonus::NerfAllPlayers && !goalkeeper)
						entry.specialBonus += m_rules.nerfAllPlayers;

					entry.bonus = entry.defenseBonus + entry.captainBonus + entry.specialBonus;
					entry.finalRating = entry.rating + entry.bonus;
					}

				double total = 0.0;
				int count = 0;
				m_result.pendingPlayers = 0;

				for (const WMPGLineupEntry& entry : m_result.lineup)
					{
					if (entry.pending) { m_result.pendingPlayers++; continue; }
					total += entry.finalRating;
					count++;
					}

				m_result.average = count > 0 ? total / count : 0.0;
				}

			const WMPGComposition& GetComposition() const { return m_composition; }

		private:
			bool Valid(int index) const { return index >= 0 && index < static_cast<int>(m_match.players.size()); }
			const WMPGMatchPlayer& Player(int index) const { return m_match.players[index]; }

			std::string Name(int index) const { return Valid(index) ? Player(index).name : std::string("Rotaldo"); }

			void Event(const std::string& text)
				{
				if (m_withEvents)
					m_result.events.push_back(text);
				}

			void ReplaceAbsent(int slot, int starter)
				{
				WMPGLineupEntry& entry = m_result.lineup[slot];
				const int line = LineIndex(entry.line);

				entry.replaced = starter;

				int candidate = -1;
				double penalty = 0.0;
				bool waiting = false;

				auto consider = [&](int player, double candidatePenalty) -> bool
					{
					if (!Valid(player) || m_used[player]) return false;

					const WMPGPerformanceState state = Player(player).state;

					if (state == WMPGPerformanceState::Played)
						{
						candidate = player;
						penalty = candidatePenalty;
						return true;
						}

					if (state == WMPGPerformanceState::Pending)
						waiting = true;

					return false;
					};

				// Remplacant prevu dans les remplacements tactiques (malus s'il vient d'un autre poste).
				if (Valid(starter))
					for (const WMPGTacticalSub& sub : m_sheet.tacticalSubs)
						if (sub.starter == starter && Valid(sub.sub)
							&& consider(sub.sub, std::abs(line - LineIndex(Player(sub.sub).position)) * m_rules.positionStepPenalty))
							break;

				// Meme poste, puis postes inferieurs (le gardien n'est remplace que par un gardien).
				for (int step = 0; candidate < 0 && !waiting && step < 4; ++step)
					{
					const int candidateLine = line - step;
					if (candidateLine < 0 || (step > 0 && candidateLine == 0) || (line == 0 && step > 0))
						break;

					for (int player : m_sheet.bench)
						if (Valid(player) && LineIndex(Player(player).position) == candidateLine && consider(player, step * m_rules.positionStepPenalty))
							break;
					}

				if (candidate >= 0)
					{
					m_used[candidate] = 1;
					entry.player = candidate;
					entry.origin = WMPGLineupOrigin::Replacement;
					entry.positionPenalty = -penalty;
					entry.rating = Player(candidate).rating - penalty;

					Event(Name(candidate) + " remplace " + (Valid(starter) ? Name(starter) : std::string("un poste vide"))
						+ (penalty > 0.0 ? " (poste inferieur, -" + FormatRating(penalty) + ")" : std::string()));
					}
				else if (waiting)
					{
					entry.player = -1;
					entry.pending = true;
					entry.origin = WMPGLineupOrigin::Replacement;
					Event((Valid(starter) ? Name(starter) : std::string("Poste vide")) + " n'a pas joue : remplacant en attente de son match.");
					}
				else
					SetRotaldo(entry, starter);
				}

			void SetRotaldo(WMPGLineupEntry& entry, int starter)
				{
				entry.player = -1;
				entry.replaced = starter;
				entry.pending = false;
				entry.origin = WMPGLineupOrigin::Rotaldo;
				entry.rating = m_rules.rotaldoRating;
				Event("Rotaldo (" + FormatRating(m_rules.rotaldoRating) + ") a la place de " + (Valid(starter) ? Name(starter) : std::string("un poste vide")) + ".");
				}

			void ApplyLiveSubs(std::array<int, 11>& absentStarter, bool blocked)
				{
				const int allowed = blocked ? m_rules.liveSubsAllowedAgainstTontonPat : 1000;
				int done = 0;

				for (const WMPGLiveSub& live : m_sheet.liveSubs)
					{
					if (done >= allowed)
						{
						Event("Remplacement live de " + Name(live.sub) + " ignore (Tonton Pat' adverse).");
						continue;
						}

					if (live.slot < 0 || live.slot >= 11 || !Valid(live.sub) || m_used[live.sub] == 2)
						continue;

					WMPGLineupEntry& entry = m_result.lineup[live.slot];
					const int line = LineIndex(entry.line);
					const WMPGMatchPlayer& sub = Player(live.sub);
					const double penalty = std::abs(line - LineIndex(sub.position)) * m_rules.positionStepPenalty;

					const int out = absentStarter[live.slot] != -2 ? absentStarter[live.slot] : entry.player;
					absentStarter[live.slot] = -2;

					m_used[live.sub] = 2;
					entry.replaced = out;
					entry.player = live.sub;
					entry.origin = WMPGLineupOrigin::LiveSub;
					entry.positionPenalty = -penalty;
					entry.pending = sub.state == WMPGPerformanceState::Pending;
					entry.rating = sub.state == WMPGPerformanceState::Played ? sub.rating - penalty : 0.0;

					if (sub.state == WMPGPerformanceState::DidNotPlay)
						SetRotaldo(entry, out);
					else
						Event("Remplacement live : " + sub.name + " remplace " + Name(out) + ".");

					done++;
					}
				}

			void ApplyTacticalSubs()
				{
				int done = 0;

				for (const WMPGTacticalSub& sub : m_sheet.tacticalSubs)
					{
					if (done >= m_rules.maxTacticalSubs)
						break;

					auto iterator = std::find_if(m_result.lineup.begin(), m_result.lineup.end(), [&](const WMPGLineupEntry& entry)
						{
						return entry.origin == WMPGLineupOrigin::Starter && entry.player == sub.starter;
						});

					if (iterator == m_result.lineup.end() || iterator->pending || iterator->line == WMPGPlayerPosition::Goalkeeper)
						continue;

					if (!(iterator->rating < sub.threshold - EPSILON))
						continue;

					if (!Valid(sub.sub) || m_used[sub.sub])
						continue;

					const WMPGPerformanceState state = Player(sub.sub).state;

					if (state == WMPGPerformanceState::Pending)
						{
						Event(Name(sub.starter) + " (" + FormatRating(iterator->rating) + ") sous le seuil de " + FormatRating(sub.threshold) + " : " + Name(sub.sub) + " n'a pas encore joue.");
						continue;
						}

					if (state != WMPGPerformanceState::Played)
						continue;

					const int steps = std::abs(LineIndex(iterator->line) - LineIndex(Player(sub.sub).position));
					const double penalty = steps * m_rules.positionStepPenalty;

					m_used[sub.sub] = 1;
					Event(Name(sub.sub) + " remplace " + Name(sub.starter) + " (" + FormatRating(iterator->rating) + " < " + FormatRating(sub.threshold) + ")");

					iterator->replaced = iterator->player;
					iterator->player = sub.sub;
					iterator->origin = WMPGLineupOrigin::TacticalSub;
					iterator->positionPenalty = -penalty;
					iterator->rating = Player(sub.sub).rating - penalty;
					done++;
					}
				}

			const WMPGMatch& m_match;
			const WMPGTeamSheet& m_sheet;
			const WMPGMatchRules& m_rules;
			WMPGTeamResult& m_result;
			bool m_withEvents;
			std::vector<char> m_used;
			WMPGComposition m_composition = { 1, 3, 4, 3 };
		};

	struct LineAverages
		{
		std::array<double, 4> average = {};
		std::array<int, 4> count = {};
		};

	LineAverages ComputeLineAverages(const WMPGTeamResult& team)
		{
		LineAverages result;
		std::array<double, 4> total = {};

		for (const WMPGLineupEntry& entry : team.lineup)
			{
			if (entry.pending) continue;
			const int line = LineIndex(entry.line);
			total[line] += entry.finalRating;
			result.count[line]++;
			}

		for (int line = 0; line < 4; ++line)
			result.average[line] = result.count[line] > 0 ? total[line] / result.count[line] : 0.0;

		return result;
		}
	}

WMPGMatchResult WMPGMatchEngine::Play(const WMPGMatch& match, bool withEvents) const
	{
	WMPGMatchResult result;

	EffectiveBonus homeBonus, awayBonus;
	ResolveBonuses(match.home, match.away, homeBonus, awayBonus);

	result.home.effectiveBonus = homeBonus.bonus;
	result.home.bonusStolen = homeBonus.stolen;
	result.away.effectiveBonus = awayBonus.bonus;
	result.away.bonusStolen = awayBonus.stolen;

	if (withEvents)
		{
		auto describe = [&](const WMPGTeamSheet& sheet, const EffectiveBonus& bonus, WMPGTeamResult& team)
			{
			if (bonus.stolen)
				team.events.push_back(std::string("Bonus ") + WMPGBonusName(sheet.bonus) + " retourne par le Miroir adverse.");
			else if (bonus.mirrored)
				team.events.push_back(std::string("Miroir : recupere le bonus adverse (") + WMPGBonusName(bonus.bonus) + ").");
			else if (bonus.bonus != WMPGBonus::None)
				team.events.push_back(std::string("Bonus joue : ") + WMPGBonusName(bonus.bonus) + ".");
			};

		describe(match.home, homeBonus, result.home);
		describe(match.away, awayBonus, result.away);
		}

	TeamBuilder home(match, match.home, m_rules, result.home, withEvents);
	TeamBuilder away(match, match.away, m_rules, result.away, withEvents);

	home.BuildLineup(awayBonus.bonus == WMPGBonus::BlockTacticalSubs);
	away.BuildLineup(homeBonus.bonus == WMPGBonus::BlockTacticalSubs);

	home.ApplyBonuses(homeBonus, awayBonus);
	away.ApplyBonuses(awayBonus, homeBonus);

	const LineAverages homeLines = ComputeLineAverages(result.home);
	const LineAverages awayLines = ComputeLineAverages(result.away);

	auto name = [&](int index) { return index >= 0 && index < static_cast<int>(match.players.size()) ? match.players[index].name : std::string("Rotaldo"); };

	// --- Buts reels, buts MPG, CSC -----------------------------------------------
	auto attack = [&](WMPGTeamResult& team, const WMPGTeamResult& opponent, const LineAverages& opponentLines, bool winsTies)
		{
		static const std::vector<int> paths[4] =
			{
				{},             // Gardien : ne marque pas de but MPG.
				{ 3, 2, 1, 0 }, // Defenseur : attaque, milieu, defense, gardien adverses.
				{ 2, 1, 0 },    // Milieu : milieu, defense, gardien.
				{ 1, 0 }        // Attaquant : defense, gardien.
			};

		int rotaldos = 0;

		for (WMPGLineupEntry& entry : team.lineup)
			{
			if (entry.origin == WMPGLineupOrigin::Rotaldo) { rotaldos++; continue; }
			if (entry.pending || entry.player < 0) continue;

			const WMPGMatchPlayer& player = match.players[entry.player];

			entry.goals = player.goals;
			team.realGoals += player.goals;
			team.ownGoalsConceded += player.ownGoals;

			if (withEvents)
				{
				for (int goal = 0; goal < player.goals; ++goal)
					team.events.push_back("But de " + player.name + ".");
				for (int goal = 0; goal < player.ownGoals; ++goal)
					team.events.push_back("CSC de " + player.name + ".");
				}

			const int line = LineIndex(entry.line);
			if (line == 0 || player.goals > 0 || entry.finalRating < m_rules.mpgGoalMinimumRating - EPSILON)
				continue;

			double current = entry.finalRating;
			const std::vector<int>& path = paths[line];
			entry.linesToPass = static_cast<int>(path.size());

			for (int opponentLine : path)
				{
				if (opponentLines.count[opponentLine] > 0)
					{
					const double average = opponentLines.average[opponentLine];
					const bool passes = average < current - EPSILON || (std::fabs(average - current) <= EPSILON && winsTies);
					if (!passes) break;
					}

				entry.linesPassed++;
				current -= entry.linesPassed == 1 ? m_rules.firstLineMalus : m_rules.nextLineMalus;
				}

			if (entry.linesPassed == entry.linesToPass)
				{
				entry.mpgGoal = true;
				team.mpgGoals++;

				if (withEvents)
					team.events.push_back("But MPG de " + player.name + " (" + FormatRating(entry.finalRating) + ").");
				}
			}

		const int lots = m_rules.rotaldosPerOwnGoal > 0 ? rotaldos / m_rules.rotaldosPerOwnGoal : 0;
		team.rotaldoOwnGoals = std::min(lots, m_rules.maxRotaldoOwnGoals);

		if (withEvents && team.rotaldoOwnGoals > 0)
			team.events.push_back(std::to_string(rotaldos) + " Rotaldos : " + std::to_string(team.rotaldoOwnGoals) + " CSC.");

		(void)opponent;
		};

	// Egalite : l'attaquant passe (ou l'equipe a domicile seulement, selon WMPGTieBreak).
	const bool awayWinsTies = match.tieBreak == WMPGTieBreak::Attacker;

	attack(result.home, result.away, awayLines, true);
	attack(result.away, result.home, homeLines, awayWinsTies);

	// --- Annulations : Arret MPG puis Valise ------------------------------------------
	auto cancelMpg = [&](WMPGTeamResult& attacking, WMPGLineupEntry& entry, WMPGTeamResult& defending, const std::string& reason) -> bool
		{
		if (!entry.mpgGoal || entry.mpgGoalCanceled) return false;
		entry.mpgGoalCanceled = true;
		attacking.mpgGoals--;
		if (withEvents) defending.events.push_back(reason + " : but MPG de " + name(entry.player) + " annule.");
		return true;
		};

	auto cancelReal = [&](WMPGTeamResult& attacking, WMPGLineupEntry& entry, WMPGTeamResult& defending, const std::string& reason) -> bool
		{
		if (entry.goals <= 0) return false;
		entry.goals--;
		entry.canceledGoals++;
		attacking.realGoals--;
		if (withEvents) defending.events.push_back(reason + " : but de " + name(entry.player) + " annule.");
		return true;
		};

	auto cancel = [&](WMPGTeamResult& attacking, WMPGTeamResult& defending, const EffectiveBonus& defendingBonus)
		{
		// Arret MPG.
		const WMPGLineupEntry& keeper = defending.lineup.front();

		if (!keeper.pending && keeper.origin != WMPGLineupOrigin::Rotaldo && keeper.finalRating >= m_rules.keeperSaveRating - EPSILON)
			{
			const std::string reason = "Arret MPG de " + name(keeper.player);

			for (WMPGLineupEntry& entry : attacking.lineup)
				{
				if (defending.keeperSaves >= m_rules.maxKeeperSaves) break;

				const bool done = m_rules.keeperSaveCancelsRealGoal ? cancelReal(attacking, entry, defending, reason) : cancelMpg(attacking, entry, defending, reason);
				if (done) defending.keeperSaves++;
				}
			}

		// Valise.
		if (defendingBonus.bonus != WMPGBonus::RemoveGoal)
			return;

		bool done = false;

		if (defendingBonus.target >= 0)
			{
			for (WMPGLineupEntry& entry : attacking.lineup)
				if (entry.player == defendingBonus.target)
					done = cancelMpg(attacking, entry, defending, "Valise") || cancelReal(attacking, entry, defending, "Valise");

			if (!done && withEvents)
				defending.events.push_back("Valise sur " + name(defendingBonus.target) + " : pas de but a annuler.");
			}
		else
			{
			for (int pass = 0; pass < 2 && !done; ++pass)
				{
				const bool mpg = (pass == 0) == m_rules.valiseCancelsMpgGoalFirst;
				for (WMPGLineupEntry& entry : attacking.lineup)
					if (!done)
						done = mpg ? cancelMpg(attacking, entry, defending, "Valise") : cancelReal(attacking, entry, defending, "Valise");
				}
			}

		if (done) defending.valiseCancels++;
		};

	cancel(result.home, result.away, awayBonus);
	cancel(result.away, result.home, homeBonus);

	result.home.score = result.home.realGoals + result.home.mpgGoals + result.away.ownGoalsConceded + result.away.rotaldoOwnGoals;
	result.away.score = result.away.realGoals + result.away.mpgGoals + result.home.ownGoalsConceded + result.home.rotaldoOwnGoals;

	return result;
	}
