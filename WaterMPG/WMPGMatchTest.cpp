// Outil --matchtest (voir WMPGMatchTest.h) : rejoue les matchs termines de l'API avec le moteur
// et compare au resultat officiel ; mesure aussi la valeur d'un point de note par poste.

#include "WMPGMatchTest.h"

#include "WMPGMatchEngine.h"
#include "WMPGMatchParser.h"
#include "WMPGMercatoData.h"

#include <WUJson.h>

#include <Windows.h>
#include <shellapi.h>

#include <array>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <vector>

namespace
	{
	std::string ReadFile(const std::filesystem::path& path)
		{
		std::ifstream stream(path, std::ios::binary);
		std::ostringstream content;
		content << stream.rdbuf();
		return content.str();
		}

	std::string Format(const char* format, ...)
		{
		char buffer[2048];
		va_list arguments;
		va_start(arguments, format);
		std::vsnprintf(buffer, sizeof(buffer), format, arguments);
		va_end(arguments);
		return buffer;
		}

	const char* LineName(WMPGPlayerPosition position)
		{
		static const char* names[] = { "G", "D", "M", "A" };
		return names[static_cast<int>(position)];
		}

	std::string PlayerName(const WMPGMatch& match, int index)
		{
		return index >= 0 && index < static_cast<int>(match.players.size()) ? match.players[index].name : std::string("Rotaldo");
		}

	struct Totals
		{
		int matches = 0;
		int scoresOk = 0;
		int players = 0;
		int bonusOk = 0;
		int mpgGoalsOk = 0;
		int mpgGoalsServer = 0;
		int mpgGoalsOurs = 0;
		int lineupsChecked = 0;
		int lineupsOk = 0;
		int lineupScoresOk = 0;
		std::vector<std::string> tieLines;
		};

	// Valeur d'un point de note par poste : sur chaque match reel, on donne +1 puis -1 a un
	// titulaire et on rejoue le match. Mesure l'effet sur les points et les buts de son equipe.
	struct LineValue
		{
		std::array<double, 4> points = {};
		std::array<double, 4> goalsFor = {};
		std::array<double, 4> goalsAgainst = {};
		std::array<int, 4> samples = {};
		std::array<double, 4> goalPoints = {};
		std::array<double, 4> goalScore = {};
		std::array<double, 4> rating5Points = {};
		std::array<int, 4> rating5Samples = {};
		};

	int Points(const WMPGMatchResult& result, bool home) { return result.Points(home); }

	void MeasureLineValue(const WMPGDivisionMatch& source, const WMPGMatchEngine& engine, LineValue& value)
		{
		WMPGMatch match = WMPGFinalLineupMatch(source);

		for (int side = 0; side < 2; ++side)
			{
			const bool home = side == 0;
			const WMPGTeamSheet& sheet = home ? match.home : match.away;

			for (int player : sheet.starters)
				{
				if (player < 0 || match.players[player].state != WMPGPerformanceState::Played) continue;

				WMPGMatchPlayer& target = match.players[player];
				const double rating = target.rating;
				const int line = static_cast<int>(target.position);

				target.rating = (std::min)(10.0, rating + 1.0);
				const WMPGMatchResult up = engine.Play(match, false);
				target.rating = (std::max)(1.0, rating - 1.0);
				const WMPGMatchResult down = engine.Play(match, false);
				target.rating = rating;

				const WMPGTeamResult& upMine = home ? up.home : up.away;
				const WMPGTeamResult& downMine = home ? down.home : down.away;
				const WMPGTeamResult& upTheirs = home ? up.away : up.home;
				const WMPGTeamResult& downTheirs = home ? down.away : down.home;

				value.points[line] += (Points(up, home) - Points(down, home)) / 2.0;
				value.goalsFor[line] += (upMine.score - downMine.score) / 2.0;
				value.goalsAgainst[line] += (downTheirs.score - upTheirs.score) / 2.0;
				value.samples[line]++;

				// Un but reel de plus (note inchangee).
				const WMPGMatchResult base = engine.Play(match, false);
				target.goals++;
				const WMPGMatchResult scored = engine.Play(match, false);
				target.goals--;
				value.goalPoints[line] += Points(scored, home) - Points(base, home);
				value.goalScore[line] += (home ? scored.home.score - base.home.score : scored.away.score - base.away.score);

				// Valeur d'un point autour d'une note moyenne (5), pour comparer les postes a niveau egal.
				target.rating = 5.5;
				const WMPGMatchResult up5 = engine.Play(match, false);
				target.rating = 4.5;
				const WMPGMatchResult down5 = engine.Play(match, false);
				target.rating = rating;
				value.rating5Points[line] += Points(up5, home) - Points(down5, home);
				value.rating5Samples[line]++;
				}
			}
		}

	// Partie A : compo finale officielle (remplacements deja faits par MPG) -> bonus par joueur, buts MPG
	// par joueur et score compares au serveur ; listes des egalites decisives contraires a la regle.
	void CheckFinalLineup(const WMPGDivisionMatch& source, const WMPGMatchEngine& engine, Totals& totals, std::ostringstream& report)
		{
		const WMPGMatch match = WMPGFinalLineupMatch(source);
		const WMPGMatchResult result = engine.Play(match, true);

		totals.matches++;
		const bool scoreOk = result.home.score == source.serverHomeScore.value_or(-1) && result.away.score == source.serverAwayScore.value_or(-1);
		if (scoreOk) totals.scoresOk++;

		std::vector<std::string> problems;

		auto lines = [&](const WMPGTeamResult& team)
			{
			double total[4] = {};
			int count[4] = {};
			std::string text;
			for (const WMPGLineupEntry& entry : team.lineup)
				{
				total[static_cast<int>(entry.line)] += entry.finalRating;
				count[static_cast<int>(entry.line)]++;
				}
			for (int line = 3; line >= 0; --line)
				text += Format("%s %.2f  ", LineName(static_cast<WMPGPlayerPosition>(line)), count[line] ? total[line] / count[line] : 0.0);
			return text;
			};

		auto compare = [&](const WMPGTeamResult& team)
			{
			const WMPGTeamResult& opponent = &team == &result.home ? result.away : result.home;
			for (const WMPGLineupEntry& entry : team.lineup)
				{
				if (entry.player < 0) continue;

				const WMPGMatchPlayer& player = match.players[entry.player];
				const auto server = source.serverResults.find(player.id);
				if (server == source.serverResults.end()) continue;

				totals.players++;

				const double expectedBonus = server->second.bonusRating;
				const double ourBonus = entry.bonus + entry.positionPenalty;
				if (std::fabs(expectedBonus - ourBonus) < 1e-6) totals.bonusOk++;
				else problems.push_back(Format("bonus %s (%s) : MPG %+.1f, moteur %+.1f", player.name.c_str(), LineName(entry.line), expectedBonus, ourBonus));

				const int ours = entry.mpgGoal && !entry.mpgGoalCanceled ? 1 : 0;
				const int theirs = server->second.mpgGoals;
				totals.mpgGoalsServer += theirs;
				totals.mpgGoalsOurs += ours;

				if (ours == theirs) totals.mpgGoalsOk++;
				else problems.push_back(Format("but MPG %s (%s %s, note %.1f + %.1f, lignes %d/%d) : MPG %d, moteur %d%s | adverse : %s",
					player.name.c_str(), &team == &result.home ? "dom" : "ext", LineName(entry.line), entry.rating, entry.bonus, entry.linesPassed, entry.linesToPass, theirs, ours,
					entry.mpgGoalCanceled ? " (annule)" : "", lines(opponent).c_str()));
				}
			};

		compare(result.home);
		compare(result.away);

		// Egalites decisives : une seule comparaison a egalite, toutes les autres franchies nettement.
		// Reprend le chemin et les malus du moteur avec les valeurs MPG par defaut (5 ; -1 puis -0,5).
		auto analyseTies = [&](const WMPGTeamResult& team, const WMPGTeamResult& opponent, bool home)
			{
			double total[4] = {}, raw[4] = {};
			int count[4] = {};
			for (const WMPGLineupEntry& entry : opponent.lineup)
				{
				const int line = static_cast<int>(entry.line);
				total[line] += entry.finalRating;
				raw[line] += entry.rating;
				count[line]++;
				}

			static const std::vector<int> paths[4] = { {}, { 3, 2, 1, 0 }, { 2, 1, 0 }, { 1, 0 } };

			for (const WMPGLineupEntry& entry : team.lineup)
				{
				if (entry.player < 0 || entry.goals > 0 || entry.canceledGoals > 0 || entry.finalRating < 5.0 - 1e-9) continue;
				const int line = static_cast<int>(entry.line);
				if (line == 0) continue;

				double current = entry.finalRating;
				int ties = 0, failures = 0, tieLine = -1, step = 0;
				double tieValue = 0.0, tieRaw = 0.0;

				for (int opponentLine : paths[line])
					{
					const double average = total[opponentLine] / count[opponentLine];
					if (std::fabs(average - current) < 1e-9) { ties++; tieLine = opponentLine; tieValue = current; tieRaw = raw[opponentLine] / count[opponentLine]; }
					else if (average > current) failures++;
					step++;
					current -= step == 1 ? 1.0 : 0.5;
					}

				if (ties != 1 || failures != 0) continue;

				const auto server = source.serverResults.find(match.players[entry.player].id);
				const int goal = server != source.serverResults.end() ? server->second.mpgGoals : -1;

				// Seules les egalites contredisant la regle sont listees.
				const bool expected = home || match.tieBreak == WMPGTieBreak::Attacker;
				if (expected == (goal > 0)) continue;

				totals.tieLines.push_back(Format("%-48s %s %s %-16s egalite %s a %.2f (sans bonus %.2f), moy. equipe %.2f / adv. %.2f -> %s",
					source.id.c_str(), home ? "dom" : "ext", LineName(entry.line), match.players[entry.player].name.c_str(),
					LineName(static_cast<WMPGPlayerPosition>(tieLine)), tieValue, tieRaw, team.average, opponent.average, goal > 0 ? "BUT" : "pas de but"));
				}
			};

		analyseTies(result.home, result.away, true);
		analyseTies(result.away, result.home, false);

		if (scoreOk && problems.empty())
			return;

		report << Format("[A] %s : MPG %d-%d, moteur %d-%d\n", source.id.c_str(), source.serverHomeScore.value_or(-1), source.serverAwayScore.value_or(-1), result.home.score, result.away.score);
		for (const std::string& problem : problems)
			report << "      " << problem << "\n";
		for (const std::string& event : result.home.events) report << "      dom: " << event << "\n";
		for (const std::string& event : result.away.events) report << "      ext: " << event << "\n";
		}

	// Partie B : compo d'origine des deux equipes (avant remplacements) -> le moteur doit retrouver la
	// compo finale officielle case par case, et le score. Les joueurs absents de la feuille de match sont
	// ajoutes comme n'ayant pas joue. Bonus repris de la feuille finale.
	void CheckSubstitutions(const WMPGDivisionMatch& source, const std::map<std::string, Water::WUJson>& formations, const WMPGMatchEngine& engine, Totals& totals, std::ostringstream& report)
		{
		const auto homeFormation = formations.find(source.match.home.teamId + "#" + std::to_string(source.divisionGameweek));
		const auto awayFormation = formations.find(source.match.away.teamId + "#" + std::to_string(source.divisionGameweek));
		if (homeFormation == formations.end() || awayFormation == formations.end())
			return;

		WMPGMatch match = source.match;

		auto lookup = [](const std::string& id) -> std::optional<WMPGMatchPlayer>
			{
			WMPGMatchPlayer player;
			player.id = id;
			player.name = id;
			player.state = WMPGPerformanceState::DidNotPlay;
			return player;
			};

		auto apply = [&](WMPGTeamSheet& sheet, const Water::WUJson& json)
			{
			WMPGFormationInfo info = WMPGParseFormation(json, match, lookup);
			info.sheet.teamId = sheet.teamId;
			info.sheet.bonus = sheet.bonus;
			info.sheet.bonusTarget = sheet.bonusTarget;
			sheet = info.sheet;
			};

		apply(match.home, homeFormation->second);
		apply(match.away, awayFormation->second);

		const WMPGMatchResult result = engine.Play(match, true);

		totals.lineupsChecked++;

		std::vector<std::string> problems;

		auto compare = [&](const WMPGTeamResult& team, const WMPGTeamSheet& official, const char* side)
			{
			for (int i = 0; i < 11; ++i)
				{
				const int officialPlayer = official.starters[i];
				const std::string officialId = officialPlayer >= 0 ? source.match.players[officialPlayer].id : std::string();
				const int ours = team.lineup[i].player;
				const std::string ourId = ours >= 0 ? match.players[ours].id : std::string();

				if (officialId != ourId)
					problems.push_back(Format("%s case %d (%s) : MPG %s, moteur %s", side, i + 1, LineName(team.lineup[i].line),
						officialPlayer >= 0 ? source.match.players[officialPlayer].name.c_str() : "Rotaldo",
						PlayerName(match, ours).c_str()));
				}
			};

		compare(result.home, source.match.home, "dom");
		compare(result.away, source.match.away, "ext");

		const bool scoreOk = result.home.score == source.serverHomeScore.value_or(-1) && result.away.score == source.serverAwayScore.value_or(-1);
		if (scoreOk) totals.lineupScoresOk++;
		if (problems.empty()) totals.lineupsOk++;

		if (problems.empty() && scoreOk)
			return;

		report << Format("[B] %s : MPG %d-%d, moteur %d-%d\n", source.id.c_str(), source.serverHomeScore.value_or(-1), source.serverAwayScore.value_or(-1), result.home.score, result.away.score);
		for (const std::string& problem : problems)
			report << "      " << problem << "\n";
		for (const std::string& event : result.home.events) report << "      dom: " << event << "\n";
		for (const std::string& event : result.away.events) report << "      ext: " << event << "\n";
		}
	}

int WMPGRunMatchTest(const std::wstring& commandLine)
	{
	int argumentCount = 0;
	LPWSTR* arguments = CommandLineToArgvW(commandLine.c_str(), &argumentCount);
	std::vector<std::wstring> args(arguments, arguments + argumentCount);
	LocalFree(arguments);

	// args[0] = exe, args[1] = --matchtest, args[2] = fichier de sortie, args[3] = dossier des reponses JSON.
	const std::wstring output = args.size() > 2 ? args[2] : L"WaterMPG_matchtest.txt";
	const std::filesystem::path directory = args.size() > 3 ? std::filesystem::path(args[3]) : std::filesystem::current_path();

	std::ostringstream report;
	std::vector<WMPGDivisionMatch> matches;
	std::map<std::string, Water::WUJson> formations;    // equipe#journee -> compo d'origine
	std::map<std::string, bool> oneWay;                 // division -> aller simple

	try
		{
		for (const auto& file : std::filesystem::directory_iterator(directory))
			{
			if (file.path().extension() != ".json") continue;

			const Water::WUJson json = Water::WUJson::Parse(ReadFile(file.path()));

			// Division (/division/{id}) : regle d'egalite.
			if (json.Get("type").GetString("") == "mpg_division")
				{
				oneWay[json.Get("id").GetString("")] = json.Get("gameSettings").Get("isOneWay").GetBool(false);
				continue;
				}

			if (json.Get("divisionMatches").IsArray())
				{
				for (WMPGDivisionMatch& match : WMPGParseDivisionMatches(json))
					if (match.status == WMPGDivisionMatchStatus::Finished)
						matches.push_back(std::move(match));
				continue;
				}

			// Compos d'origine : { teamId: { id: "..._<journee>_<match>_<equipe>", ... } }
			for (const std::string& teamId : json.GetKeys())
				{
				const Water::WUJson formation = json.Get(teamId);
				const std::string id = formation.Get("id").GetString("");
				if (id.empty()) continue;

				std::vector<std::string> parts;
				std::stringstream stream(id);
				for (std::string part; std::getline(stream, part, '_');) parts.push_back(part);
				if (parts.size() < 3) continue;

				formations[teamId + "#" + parts[parts.size() - 3]] = formation;
				}
			}

		WMPGMatchEngine engine;
		Totals totals;
		LineValue lineValue;
		std::ostringstream details;

		for (WMPGDivisionMatch& match : matches)
			{
			const auto division = oneWay.find(match.divisionId);
			if (division == oneWay.end())
				report << "Division inconnue pour " << match.id << " : regle d'egalite au domicile.\n";
			else
				match.match.tieBreak = division->second ? WMPGTieBreak::Attacker : WMPGTieBreak::Home;

			CheckFinalLineup(match, engine, totals, details);
			CheckSubstitutions(match, formations, engine, totals, details);
			MeasureLineValue(match, engine, lineValue);
			}

		report << Format("Matchs termines : %d (compos d'origine lues : %zu, matchs avec les deux compos : %d)\n\n", totals.matches, formations.size(), totals.lineupsChecked);
		report << Format("A. Depuis la compo finale officielle\n");
		report << Format("   Scores exacts      : %d / %d\n", totals.scoresOk, totals.matches);
		report << Format("   Bonus par joueur   : %d / %d\n", totals.bonusOk, totals.players);
		report << Format("   Buts MPG par joueur: %d / %d (MPG %d buts, moteur %d)\n", totals.mpgGoalsOk, totals.players, totals.mpgGoalsServer, totals.mpgGoalsOurs);
		report << Format("B. Depuis la compo d'origine (remplacements)\n");
		report << Format("   Compos finales     : %d / %d\n", totals.lineupsOk, totals.lineupsChecked);
		report << Format("   Scores exacts      : %d / %d\n\n", totals.lineupScoresOk, totals.lineupsChecked);
		if (totals.lineupsChecked == 0 && !formations.empty() && !matches.empty())
			report << "Cle compo : " << formations.begin()->first << " / cle match : " << matches.front().match.home.teamId << "#" << matches.front().divisionGameweek << "\n\n";

		report << "Valeur d'un point de note pour UN titulaire (moyenne +1 / -1, matchs reels rejoues) :\n";
		for (int line = 0; line < 4; ++line)
			if (lineValue.samples[line] > 0)
				report << Format("   %-10s : %+.3f pt de match, %+.3f but marque, %+.3f but evite (%d cas)\n", WMPGPositionName(static_cast<WMPGPlayerPosition>(line)),
					lineValue.points[line] / lineValue.samples[line], lineValue.goalsFor[line] / lineValue.samples[line], lineValue.goalsAgainst[line] / lineValue.samples[line], lineValue.samples[line]);
		for (int line = 0; line < 4; ++line)
			if (lineValue.samples[line] > 0)
				report << Format("   %-10s : 4,5 -> 5,5 : %+.3f pt ; but reel en plus : %+.3f pt, %+.3f but au score\n", WMPGPositionName(static_cast<WMPGPlayerPosition>(line)),
					lineValue.rating5Points[line] / lineValue.rating5Samples[line], lineValue.goalPoints[line] / lineValue.samples[line], lineValue.goalScore[line] / lineValue.samples[line]);
		report << "\n";

		report << "Egalites decisives (" << totals.tieLines.size() << ") :\n";
		for (const std::string& line : totals.tieLines)
			report << "   " << line << "\n";
		report << "\n";

		report << details.str();
		}
	catch (const std::exception& exception)
		{
		report << "ERREUR : " << exception.what() << "\n";
		}

	std::ofstream stream(std::filesystem::path(output), std::ios::binary | std::ios::trunc);
	stream << report.str();
	return 0;
	}
