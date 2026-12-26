// Mode --postmortem : rapport texte de l'analyse post mortem (memes calculs que la fenetre Post mortem).
//
// WaterMPG.exe --postmortem <sortie> <code ligue | mpg_league_... | mpg_division_... | mpg_tournament_...>
//                           [equipe] [sansbonus] [optimiseur] [tousdispo] [detail] [oracle] [adverse] [param:<id>=<valeur> ...]
//
// args[4] est l'equipe analysee (mpg_team_...) sauf si c'est un mot-cle ou un param: ; sans equipe
// valide : premiere equipe de la ligue (ordre des ids). Mots-cles (n'importe ou a partir de args[4]) :
//   sansbonus   compos optimales sans bonus (sinon : bonus reellement joue, McDo+ re-cible) ;
//   optimiseur  rejoue aussi la compo que l'optimiseur de compo aurait recommandee la veille ;
//   tousdispo   optimiseur : ignore les statuts MPG publies (tous disponibles) ;
//   detail      optimiseur + prevision de chaque joueur de notre effectif ;
//   oracle      optimiseur + oracle des presences (sait qui aura une note) ;
//   adverse     optimiseur + oracle de la compo adverse (compo finale adverse connue) ;
//   param:<id>=<valeur>  surcharge un parametre de l'optimiseur de compo (settings.json sinon).
// Token : WaterMPGData/token.txt (connexion requise). Cache : WaterMPGData/cache.

#include "WMPGPostMortem.h"
#include "WMPGSelfTest.h"

#include "WMPGApiDataProvider.h"
#include "WMPGCache.h"
#include "WMPGClient.h"
#include "WMPGCorrections.h"
#include "WMPGMercatoEngine.h"

#include <Windows.h>
#include <shellapi.h>

#include <algorithm>
#include <chrono>
#include <optional>
#include <cstdarg>
#include <cstdio>
#include <fstream>
#include <filesystem>
#include <iterator>
#include <random>
#include <map>
#include <sstream>
#include <string>
#include <vector>

namespace
	{
	std::string Narrow(const std::wstring& value)
		{
		if (value.empty()) return {};
		const int size = WideCharToMultiByte(CP_UTF8, 0, value.c_str(), static_cast<int>(value.size()), nullptr, 0, nullptr, nullptr);
		std::string result(static_cast<std::size_t>(size), '\0');
		WideCharToMultiByte(CP_UTF8, 0, value.c_str(), static_cast<int>(value.size()), result.data(), size, nullptr, nullptr);
		return result;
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

		// Compo de l'optimiseur : onze final, apres remplacements.
		if (lineup.recommended)
			{
			for (const WMPGLineupEntry& entry : (lineup.home ? lineup.result.home : lineup.result.away).lineup)
				{
				if (!text.empty()) text += ", ";
				if (entry.player < 0) { text += "Rotaldo"; continue; }
				const WMPGMatchPlayer& player = lineup.match.players[static_cast<std::size_t>(entry.player)];
				text += Format("%s %.1f%s%s%s", player.name.c_str(), player.rating, player.goals > 0 ? Format(" %db", player.goals).c_str() : "",
					entry.player == sheet.captain ? " (C)" : "", entry.replaced >= 0 ? Format(" [pour %s]", lineup.match.players[static_cast<std::size_t>(entry.replaced)].name.c_str()).c_str() : "");
				}
			return text;
			}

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

		// args[2] = sortie, args[3] = competition, puis equipe facultative et options dans n'importe quel ordre.
		WMPGPostMortemSource source;
		source.code = args.size() > 3 ? Narrow(args[3]) : "";

		WMPGPostMortemOptions options;
		bool withOptimizer = false;
		bool useMpgStatuses = true;
		bool detail = false;
		bool oracle = false;
		bool opponentOracle = false;
		for (std::size_t i = 4; i < args.size(); ++i)
			{
			bool keyword = true;
			if (args[i] == L"sansbonus") options.keepBonus = false;
			else if (args[i] == L"optimiseur") withOptimizer = true;
			else if (args[i] == L"tousdispo") useMpgStatuses = false;
			else if (args[i] == L"detail") detail = withOptimizer = true;
			else if (args[i] == L"oracle") oracle = withOptimizer = true;
			else if (args[i] == L"adverse") opponentOracle = withOptimizer = true;
			else keyword = args[i].rfind(L"param:", 0) == 0;
			if (i == 4 && !keyword) source.myTeamId = Narrow(args[i]);     // Equipe analysee.
			}

		const std::atomic<bool> cancel = false;
		const auto start = std::chrono::steady_clock::now();
		const WMPGPostMortemData data = WMPGLoadPostMortem(client, WMPGCache(WMPGGetDataDirectory() / "cache"), source, nullptr, cancel);
		const auto loaded = std::chrono::steady_clock::now();

		report << Format("%s (%s) : %d journee(s), equipe analysee %s (%s), championnat %d saison %d\n", data.name.c_str(), data.divisionId.c_str(),
			static_cast<int>(data.gameweeks.size()), data.TeamName(data.analysedTeamId).c_str(), data.analysedTeamId.c_str(), data.championshipId, data.season);
		for (const std::string& warning : data.warnings) report << "  ! " << warning << "\n";

		// Optimiseur de compo : reglages de l'application (settings.json) et donnees completes du championnat.
		WMPGMercatoEngine mercato;
		mercato.LoadSettings(WMPGGetDataDirectory() / "settings.json");
		// param:<id>=<valeur> : valeur non numerique -> exception de std::stod, rapportee en ERREUR.
		for (std::size_t i = 4; i < args.size(); ++i)
			if (args[i].rfind(L"param:", 0) == 0)
				{
				const std::string text = Narrow(args[i].substr(6));
				const std::size_t equal = text.find('=');
				if (equal == std::string::npos) continue;
				mercato.GetLineupOptimizers().Selected().GetParameters().Set(text.substr(0, equal), std::stod(text.substr(equal + 1)));
				report << "Parametre " << text << "\n";
				}
		std::optional<WMPGMercatoDataSet> full;
		if (withOptimizer)
			{
			WMPGCompetition competition;
			competition.type = WMPGCompetitionType::League;
			competition.id = "postmortem";
			competition.name = data.name;
			competition.championshipId = data.championshipId;
			WMPGLoadOptions loadOptions;
			loadOptions.loadPlayerDetails = true;
			loadOptions.clubEloHistory = true;
			loadOptions.externalStatuses = false;
			const auto before = std::chrono::steady_clock::now();
			full = WMPGApiDataProvider(client, WMPGCache(WMPGGetDataDirectory() / "cache")).Load(competition, loadOptions, {});
			report << Format("Donnees du championnat : %d joueurs, %.1f s\n", static_cast<int>(full->players.size()),
				std::chrono::duration<double>(std::chrono::steady_clock::now() - before).count());
			}
		WMPGCorrectionSet corrections;
		corrections.Load(data.championshipId);
		report << Format("Statuts : %s, %d correction(s) manuelle(s)\n", useMpgStatuses ? "MPG de l'epoque" : "tous disponibles", static_cast<int>(corrections.GetCorrections().size()));
		// Cumuls sur les journees ou l'optimiseur a ete rejoue (ligne de resume et ligne VS;) :
		// points contre l'adversaire reel, moyenne "vs tous" (points par match contre chaque coach)
		// et ecart de buts de l'optimiseur. Optimal : meilleure des compos optimales par formation.
		int realPoints = 0, optimizerPoints = 0, bestPoints = 0, compared = 0;
		double realVersus = 0.0, optimizerVersus = 0.0, bestVersus = 0.0;
		int optimizerDifference = 0;
		std::map<std::pair<std::string,std::string>,std::vector<double>> pairedDays;
		auto versusAverage = [](const WMPGPostMortemLineup& lineup)
			{
			double sum = 0.0;
			for (const auto& [team, score] : lineup.versus) sum += score.points;
			return lineup.versus.empty() ? 0.0 : sum / static_cast<double>(lineup.versus.size());
			};

		// Par journee : recommandation de l'optimiseur (si demandee), puis analyse (reel, optimiseur,
		// optimal par formation) ; les deux temps de calcul sont mesures separement.
		const WMPGMatchEngine engine;
		std::vector<std::optional<WMPGPostMortemRecommendation>> recommendations(data.gameweeks.size());
		std::vector<double> recommendationSeconds(data.gameweeks.size(), 0.0);
		if (full)
			{
			// Compo reelle et compos optimales a evaluer par l'optimiseur avec les infos de la veille.
			std::vector<std::optional<WMPGPostMortemAnalysis>> hindsights;
			for (const WMPGPostMortemGameweek& gameweek : data.gameweeks) hindsights.push_back(WMPGAnalysePostMortem(data, gameweek, engine, options, nullptr));
			WMPGRecommendPostMortems(data, *full, mercato.GetLineupOptimizers().Selected(), nullptr, useMpgStatuses, &corrections, oracle, opponentOracle, hindsights,
				[&](std::size_t i, std::optional<WMPGPostMortemRecommendation> result, double elapsed)
				{
				recommendations[i] = std::move(result);
				recommendationSeconds[i] = elapsed;
				});
			}
		for (std::size_t week = 0; week < data.gameweeks.size(); ++week)
			{
			const WMPGPostMortemGameweek& gameweek = data.gameweeks[week];
			const auto& recommendation = recommendations[week];
			const double optimizerSeconds = recommendationSeconds[week];
			const auto before = std::chrono::steady_clock::now();
			const auto analysis = WMPGAnalysePostMortem(data, gameweek, engine, options, nullptr, recommendation ? &*recommendation : nullptr);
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

			// Une ligne par compo : score contre l'adversaire reel, moyenne d'equipe, points, moyenne vs tous.
			auto line = [&](const WMPGPostMortemLineup& lineup)
				{
				report << Format("  %-10s %d - %d (%+d) moy %.2f pts %d | vs tous %.2f pts/match%s%s\n", (lineup.real ? "reelle " + lineup.composition : lineup.recommended ? "optim. " + lineup.composition : lineup.composition).c_str(),
					lineup.score.goalsFor, lineup.score.goalsAgainst, lineup.score.goalsFor - lineup.score.goalsAgainst, lineup.score.average, lineup.score.points,
					versusAverage(lineup), lineup.complete ? "" : " (Rotaldo)",
					lineup.expected ? Format(" | esperance avant match %.2f pts", lineup.expected->expectedPoints).c_str() : "");
				report << "             " << Starters(lineup) << "\n";
				};

			line(analysis->real);
			if (analysis->recommended)
				{
				const WMPGLineupEvaluation& forecast = *analysis->recommended->forecast;
				report << Format("  optimiseur (prevu %.2f pts, V %.0f%% N %.0f%% D %.0f%%, buts %.1f - %.1f ; calcul %.1f s)\n", forecast.expectedPoints,
					forecast.win * 100.0, forecast.draw * 100.0, forecast.loss * 100.0, forecast.goalsFor, forecast.goalsAgainst, optimizerSeconds);
				const WMPGTeamSheet& sheet = analysis->recommended->home ? analysis->recommended->match.home : analysis->recommended->match.away;
				std::string bench;
				for (const int index : sheet.bench) bench += (bench.empty() ? "" : ", ") + analysis->recommended->match.players[static_cast<std::size_t>(index)].name;
				line(*analysis->recommended);
				std::string unavailable;
				for (const std::string& name : analysis->recommended->unavailable) unavailable += (unavailable.empty() ? "" : ", ") + name;
				report << "             indisponibles : " << (unavailable.empty() ? "aucun" : unavailable) << "\n";
				report << "             banc : " << bench << (sheet.bonus != WMPGBonus::None ? std::string(" ; bonus ") + WMPGBonusName(sheet.bonus) : std::string()) << "\n";

				auto name = [&](const std::string& id)
					{
					for (const WMPGLineupForecast& forecast : recommendation->forecasts)
						if (forecast.id == id) return forecast.name;
					return id;
					};
				std::string subs;
				for (const WMPGLineupIds::Sub& sub : recommendation->lineup.tacticalSubs)
					subs += (subs.empty() ? "" : ", ") + Format("%s -> %s si < %.1f", name(sub.starter).c_str(), name(sub.sub).c_str(), sub.threshold);
				report << "             rempl. tactiques : " << (subs.empty() ? "aucun" : subs) << "\n";

				if (detail)
					{
					std::vector<WMPGLineupForecast> forecasts = recommendation->forecasts;
					std::stable_sort(forecasts.begin(), forecasts.end(), [](const WMPGLineupForecast& a, const WMPGLineupForecast& b) { return a.position < b.position; });
					for (const WMPGLineupForecast& forecast : forecasts)
						{
						const auto& d = forecast.breakdown;
						std::string impact;
						for (const WMPGLineupPlayerImpact& entry : recommendation->impacts)
							if (entry.id == forecast.id)
								impact = Format(" impact %+.2f (%s)", entry.deltaPoints, name(entry.comparedWith).c_str());
						const auto performance = gameweek.performances.find(forecast.id);
						const std::string real = performance == gameweek.performances.end() || performance->second.state != WMPGPerformanceState::Played
							? std::string("-") : Format("%.1f", performance->second.rating);
						report << Format("               %c %-18s P %.2f note %.2f (+-%.2f) buts %.2f | saison %.2f recent %.2f (%d/%d) joues %d/%d N-1 %d/%d echantillon %.1f statut %.2f%s | reel %s\n",
							"GDMA"[static_cast<int>(forecast.position)], forecast.name.c_str(), forecast.playProbability, forecast.meanRating, forecast.ratingDeviation,
							forecast.goalRate, d.seasonRating, d.recentRating, d.recentPlayed, d.recentCount, d.seasonPlayed, d.seasonClubMatches,
							d.previousPlayed, d.previousClubMatches, d.ratingSample, d.statusFactor, impact.c_str(), real.c_str());
						}
					}
				}
			// Unite statistique : une journee, meme si tous les adversaires sont rejoues.
			for (const auto& a : analysis->beforeKickoff)
				for (const auto& b : analysis->beforeKickoff)
					if (a.composition < b.composition)
						pairedDays[{a.composition,b.composition}].push_back(versusAverage(a)-versusAverage(b));
			for (const auto& prior : analysis->beforeKickoff)
				report << Format("AVANT;%d;%s;%.4f;%d;%.4f\n", analysis->gameweek, prior.composition.c_str(),
					prior.forecast->expectedPoints, prior.score.points, versusAverage(prior));
			for (const WMPGPostMortemLineup& lineup : analysis->optimal) line(lineup);

			if (analysis->recommended && !analysis->optimal.empty())
				{
				int best = 0;
				for (const WMPGPostMortemLineup& lineup : analysis->optimal) best = (std::max)(best, lineup.score.points);
				realPoints += analysis->real.score.points;
				optimizerPoints += analysis->recommended->score.points;
				bestPoints += best;
				realVersus += versusAverage(analysis->real);
				optimizerVersus += versusAverage(*analysis->recommended);
				optimizerDifference += analysis->recommended->score.goalsFor - analysis->recommended->score.goalsAgainst;
				double bestAverage = 0.0;
				for (const WMPGPostMortemLineup& lineup : analysis->optimal) bestAverage = (std::max)(bestAverage, versusAverage(lineup));
				bestVersus += bestAverage;
				compared++;
				}
			}

		for (const auto& [pair,days] : pairedDays)
			{
			if (days.size() < 2) continue;
			std::mt19937 rng(1543);
			std::uniform_int_distribution<std::size_t> pick(0,days.size()-1);
			std::vector<double> samples(4000);
			const double n = static_cast<double>(days.size());
			double mean = 0;
			for (double d : days) mean += d/n;
			for (auto& sample : samples)
				for (std::size_t j=0; j<days.size(); ++j) sample += days[pick(rng)]/n;
			std::sort(samples.begin(),samples.end());
			report << Format("BOOT;%s;%s;%zu;%.4f;%.4f;%.4f\n",pair.first.c_str(),pair.second.c_str(),
				days.size(),mean,samples[99],samples[3899]);
			}
		if (compared > 0)
			{
			report << Format("\nSur %d journee(s) : compo reelle %d pts, optimiseur %d pts, optimal a posteriori %d pts\n", compared, realPoints, optimizerPoints, bestPoints);
			// Ligne machine : VS;journees;pts reel;pts optimiseur;pts optimal;vs tous reel;vs tous optimiseur;vs tous optimal;ecart de buts optimiseur.
			report << Format("VS;%d;%d;%d;%d;%.3f;%.3f;%.3f;%d\n", compared, realPoints, optimizerPoints, bestPoints, realVersus, optimizerVersus, bestVersus, optimizerDifference);
			}

		report << Format("\nChargement %.1f s\n", std::chrono::duration<double>(loaded - start).count());
		}
	catch (const std::exception& exception)
		{
		report << "ERREUR : " << exception.what() << "\n";
		}

	std::ofstream(std::filesystem::path(output), std::ios::binary) << report.str();
	return 0;
	}
