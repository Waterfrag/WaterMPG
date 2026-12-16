// --postmortem <sortie> <code ligue | id division | id tournoi> [equipe analysee] [sansbonus]
// Rapport texte de l'analyse post mortem (memes calculs que les fenetres).

#include "WMPGPostMortem.h"

#include "WMPGCache.h"
#include "WMPGClient.h"

#include <Windows.h>
#include <shellapi.h>

#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <sstream>
#include <string>
#include <vector>

namespace
	{
	std::string Narrow(const std::wstring& value)
		{
		return std::string(value.begin(), value.end());
		}

	std::string Format(const char* format, ...)
		{
		char buffer[1024];
		va_list arguments;
		va_start(arguments, format);
		std::vsnprintf(buffer, sizeof(buffer), format, arguments);
		va_end(arguments);
		return buffer;
		}

	std::string Starters(const WMPGPostMortemLineup& lineup)
		{
		const WMPGTeamSheet& sheet = lineup.home ? lineup.match.home : lineup.match.away;
		std::string text;
		for (const int index : sheet.starters)
			{
			if (!text.empty()) text += ", ";
			if (index < 0) { text += "Rotaldo"; continue; }
			const WMPGMatchPlayer& player = lineup.match.players[static_cast<std::size_t>(index)];
			text += Format("%s %.1f%s%s", player.name.c_str(), player.rating, player.goals > 0 ? Format(" %db", player.goals).c_str() : "", index == sheet.captain ? " (C)" : "");
			}
		return text;
		}
	}

int WMPGRunPostMortemTest(const std::wstring& commandLine)
	{
	int count = 0;
	LPWSTR* arguments = CommandLineToArgvW(commandLine.c_str(), &count);
	std::vector<std::wstring> args(arguments, arguments + count);
	LocalFree(arguments);

	const std::wstring output = args.size() > 2 ? args[2] : L"WaterMPG_postmortem.txt";
	std::ostringstream report;

	try
		{
		WMPGClient client;
		if (std::ifstream tokenStream(WMPGGetDataDirectory() / "token.txt", std::ios::binary); tokenStream)
			client.SetToken(std::string(std::istreambuf_iterator<char>(tokenStream), std::istreambuf_iterator<char>()));

		WMPGPostMortemSource source;
		source.code = args.size() > 3 ? Narrow(args[3]) : "";
		source.myTeamId = args.size() > 4 ? Narrow(args[4]) : "";

		WMPGPostMortemOptions options;
		for (std::size_t i = 5; i < args.size(); ++i)
			if (args[i] == L"sansbonus") options.keepBonus = false;

		const std::atomic<bool> cancel = false;
		const auto start = std::chrono::steady_clock::now();
		const WMPGPostMortemData data = WMPGLoadPostMortem(client, WMPGCache(WMPGGetDataDirectory() / "cache"), source, nullptr, cancel);
		const auto loaded = std::chrono::steady_clock::now();

		report << Format("%s (%s) : %d journee(s), equipe analysee %s (%s), championnat %d saison %d\n", data.name.c_str(), data.divisionId.c_str(),
			static_cast<int>(data.gameweeks.size()), data.TeamName(data.analysedTeamId).c_str(), data.analysedTeamId.c_str(), data.championshipId, data.season);
		for (const std::string& warning : data.warnings) report << "  ! " << warning << "\n";

		const WMPGMatchEngine engine;
		for (const WMPGPostMortemGameweek& gameweek : data.gameweeks)
			{
			const auto before = std::chrono::steady_clock::now();
			const auto analysis = WMPGAnalysePostMortem(data, gameweek, engine, options);
			const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - before).count();
			if (!analysis) { report << Format("\nJ%d : pas de match\n", gameweek.gameweek); continue; }

			int played = 0;
			for (const auto& [id, player] : gameweek.performances) played += player.state == WMPGPerformanceState::Played;

			const WMPGDivisionMatch* match = gameweek.FindMatch(data.analysedTeamId);
			const bool home = match->match.home.teamId == data.analysedTeamId;
			report << Format("\nJ%d (reelle J%d) contre %s : %d joueur(s) note(s) sur %d, calcul %.2f s\n", gameweek.gameweek, gameweek.realGameweek,
				data.TeamName(analysis->opponentId).c_str(), played, static_cast<int>(gameweek.performances.size()), seconds);
			if (match->serverHomeScore && match->serverAwayScore)
				report << Format("  Score MPG officiel %d - %d\n", home ? *match->serverHomeScore : *match->serverAwayScore, home ? *match->serverAwayScore : *match->serverHomeScore);

			auto line = [&](const WMPGPostMortemLineup& lineup)
				{
				double versusPoints = 0.0;
				for (const auto& [team, score] : lineup.versus) versusPoints += score.points;
				report << Format("  %-10s %d - %d (%+d) moy %.2f pts %d | vs tous %.2f pts/match%s\n", (lineup.real ? "reelle " + lineup.composition : lineup.composition).c_str(),
					lineup.score.goalsFor, lineup.score.goalsAgainst, lineup.score.goalsFor - lineup.score.goalsAgainst, lineup.score.average, lineup.score.points,
					lineup.versus.empty() ? 0.0 : versusPoints / static_cast<double>(lineup.versus.size()), lineup.complete ? "" : " (Rotaldo)");
				report << "             " << Starters(lineup) << "\n";
				};

			line(analysis->real);
			for (const WMPGPostMortemLineup& lineup : analysis->optimal) line(lineup);
			}

		report << Format("\nChargement %.1f s\n", std::chrono::duration<double>(loaded - start).count());
		}
	catch (const std::exception& exception)
		{
		report << "ERREUR : " << exception.what() << "\n";
		}

	std::ofstream(output, std::ios::binary) << report.str();
	return 0;
	}
