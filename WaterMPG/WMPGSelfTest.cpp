// Modes diagnostic --selftest / --mercatotest (WMPGRunSelfTest) et --modeltest (WMPGRunModelTest).
//
// --selftest <sortie> [championnat (defaut 1)] [coachs (defaut 8)] [competition] [equipe] [journee] [options...]
//   competition : mpg_division_... (ligue reelle, journee chargee si la saison est en cours),
//                 "-" (aucune), "tournoi" (tournoi simule du championnat) ou mpg_tournament_... ;
//   equipe      : mpg_team_... (args[6], pris seulement s'il commence par mpg_team) ;
//   journee     : args[7] sans '=' ni ':' -> saison en cours (divisionStatus 4) ; "live" -> journee en direct.
//   Options (n'importe ou) : knapsack, precise, explain, base:<id>=<v>, sim:<id>=<v>, eval:<id>=<v>,
//   exclure=<nom|numero>, joueur=<nom>, gkmarge=<v>, compo:<id>=<v>.
// --mercatotest : memes arguments, plus sims=N (3000) et journees=N (8) pour la comparaison de terrain.
// --modeltest <sortie> [championnat (defaut 4)] [mpg_division_... ...] [periode=a-b ...] [depuis=N] [jusqu=N]
//   [set=nom;id=v;... ...] [detail] [evaluateur] [horizon=N]

#include "WMPGSelfTest.h"
#include "WMPGScenarioCLI.h"
#include "WMPGCorrections.h"
#include "WMPGCache.h"
#include "WMPGMatchEngine.h"
#include "WMPGMatchParser.h"

#include "WMPGApiDataProvider.h"
#include "WMPGClient.h"
#include "WMPGMercatoEngine.h"
#include "WMPGMonteCarloLineupOptimizer.h"
#include "WMPGMatchPointsEvaluator.h"
#include <WUJson.h>
#include "WMPGSimulatedSquadOptimizer.h"

#include <Windows.h>
#include <shellapi.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdlib>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <numeric>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

namespace
	{
	std::string Narrow(const std::wstring& value)
		{
		if (value.empty()) return {};
		const int size = WideCharToMultiByte(CP_UTF8, 0, value.c_str(), static_cast<int>(value.size()), nullptr, 0, nullptr, nullptr);
		std::string result(size, '\0');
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

	int IntArgument(const std::vector<std::wstring>& args, const std::wstring& prefix, int fallback)
		{
		for (const std::wstring& arg : args)
			if (arg.rfind(prefix, 0) == 0)
				return _wtoi(arg.substr(prefix.size()).c_str());
		return fallback;
		}

	// Chaque effectif candidat du mercato est rejoue contre les memes effectifs de reference sous
	// plusieurs hypotheses de terrain. L'optimiseur garde le meilleur candidat de l'hypothese choisie :
	// le cout d'une hypothese = points perdus, sur la vraie saison (calendrier / alterne), par son choix.
	void RunSideComparison(WMPGMercatoEngine& engine, const std::vector<std::wstring>& args, std::ostringstream& report)
		{
		auto* simulated = dynamic_cast<WMPGSimulatedSquadOptimizer*>(&engine.GetOptimizers().Selected());
		const WMPGSquadPlan& plan = engine.GetPlan();
		if (simulated == nullptr || plan.alternatives.empty())
			{
			report << "\n=== Terrain simule : optimiseur \"formations simulees\" requis ===\n";
			return;
			}

		using Side = WMPGSimulatedSquadOptimizer::Side;
		const WMPGMercatoDataSet& data = engine.GetDataSet();
		const int gameweeks = (std::min)(IntArgument(args, L"journees=", 8), (std::max)(1, data.league.GameweekCount()));
		const int simulations = IntArgument(args, L"sims=", 3000);

		WMPGMercatoDataSet oneWay = data;
		oneWay.league.oneWay = true;
		WMPGMercatoDataSet twoWay = data;
		twoWay.league.oneWay = false;

		struct Mode { const char* label; const WMPGMercatoDataSet* dataSet; Side side; };
		const Mode modes[] =
			{
				{ "Dom AR", &twoWay, Side::Home },
				{ "Ext AR", &twoWay, Side::Away },
				{ "Saison AR", &twoWay, Side::Schedule },
				{ "Saison AS", &oneWay, Side::Schedule },
			};
		constexpr std::size_t MODES = std::size(modes);

		std::string referenceLabels;
		for (const auto& reference : simulated->GetLastReferences())
			referenceLabels += (referenceLabels.empty() ? "" : ", ") + reference.label;

		report << "\n=== Terrain simule : choix de l'effectif ===\n";
		report << Format("%d journee(s) a partir de J%d, %d simulations par match, references : %s.\n", gameweeks, data.league.firstGameweek, simulations, referenceLabels.c_str());
		report << Format("Ligue reelle : %s, calendrier MPG connu pour %zu journee(s).\n", data.league.oneWay ? "aller simple" : "aller-retour", data.league.homeByGameweek.size());
		report << "AR = aller-retour (le domicile gagne les egalites), AS = aller simple (l'attaquant passe toujours). Saison = calendrier reel sinon alterne.\n\n";

		std::vector<std::array<double, MODES>> scores(plan.alternatives.size());
		double matches = 0.0;
		const auto start = std::chrono::steady_clock::now();
		for (std::size_t c = 0; c < plan.alternatives.size(); ++c)
			{
			std::vector<std::string> ids;
			for (const WMPGSquadPick& pick : plan.alternatives[c].picks)
				ids.push_back(data.players[pick.playerIndex].id);
			for (std::size_t m = 0; m < MODES; ++m)
				{
				const auto result = simulated->Simulate(*modes[m].dataSet, ids, simulated->GetLastReferences(), modes[m].side, gameweeks, simulations);
				scores[c][m] = result.Average();
				matches = result.matches;
				}
			}

		report << Format("%-52s", "Candidat (pts de match / journee)");
		for (const Mode& mode : modes) report << Format(" %10s", mode.label);
		report << "\n";
		for (std::size_t c = 0; c < plan.alternatives.size(); ++c)
			{
			const auto& counts = plan.alternatives[c].counts;
			report << Format("%-44.44s %d-%d-%d-%d", plan.alternatives[c].label.c_str(), counts[0], counts[1], counts[2], counts[3]);
			for (std::size_t m = 0; m < MODES; ++m) report << Format(" %10.3f", scores[c][m]);
			report << "\n";
			}

		auto best = [&](std::size_t mode)
			{
			std::size_t index = 0;
			for (std::size_t c = 1; c < scores.size(); ++c)
				if (scores[c][mode] > scores[index][mode]) index = c;
			return index;
			};

		const double noise = 2.0 * 1.3 * std::sqrt(2.0 / (std::max)(1.0, simulations * matches));
		report << Format("\nBruit (2 ecarts-types d'une difference) : ~%.3f pt.\n", noise);
		report << "Cout de choisir l'effectif sous une hypothese, mesure sur la vraie saison :\n";
		for (const std::size_t truth : { std::size_t(2), std::size_t(3) })
			{
			const std::size_t ideal = best(truth);
			report << Format("  Verite %s (meilleur : %s, %.3f)\n", modes[truth].label, plan.alternatives[ideal].label.c_str(), scores[ideal][truth]);
			for (std::size_t m = 0; m < MODES; ++m)
				{
				const std::size_t chosen = best(m);
				report << Format("    choix %-10s -> %-44.44s : %.3f, cout %+.3f pt / journee\n", modes[m].label, plan.alternatives[chosen].label.c_str(),
					scores[chosen][truth], scores[ideal][truth] - scores[chosen][truth]);
				}
			}
		report << Format("Comparaison : %.1f s\n", std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count());
		}
	}

int WMPGRunScenarioCommand(const std::vector<std::wstring>& args)
	{
	const auto root=WMPGGetDataDirectory();
	auto output=root/"WaterMPG_scenarios.txt";
	try
		{
		auto command=WMPGBank::Parse(args);
		if(command.output!=L"WaterMPG_scenarios.txt") output=command.output;
		WMPGClient client;
		if(std::ifstream token(root/"token.txt",std::ios::binary);token)
			client.SetToken(std::string(std::istreambuf_iterator<char>(token),std::istreambuf_iterator<char>()));
		WMPGApiDataProvider provider(client,WMPGCache(root/"cache"));
		WMPGCompetition competition;
		competition.type=WMPGCompetitionType::League;
		competition.id="scenarios";
		competition.name="Scenarios";
		competition.championshipId=command.league;
		competition.divisionId=Narrow(command.division);
		WMPGLoadOptions options;
		options.forceRefresh=command.refresh;
		options.loadPlayerDetails=command.details;
		options.clubEloHistory=command.details && command.request.first>0;
		options.externalStatuses=!options.clubEloHistory;
		auto data=provider.Load(competition,options,{});
		WMPGCorrectionSet corrections;
		corrections.Load(std::atoi(data.league.championshipId.c_str()));
		WMPGApplyCorrections(corrections,WMPGCorrectionGameweek(data),data.players);
		WMPGMercatoEngine engine;
		engine.LoadSettings(root/"settings.json");
		auto& request=command.request;
		if(!request.first) request.first=WMPGCorrectionGameweek(data);
		if(!request.last) request.last=request.first;
		const auto result=WMPGBank::Prepare(data,engine.GetLineupOptimizers().Selected().GetParameters(),request);
		std::ofstream out(output,std::ios::binary);
		for(const auto& warning:data.warnings) out<<warning<<"\n";
		out<<result.text;
		out.close();
		return !out ? 3 : result.ok ? 0 : 2;
		}
	catch(const std::exception& e)
		{
		std::ofstream(output)<<"Erreur : "<<e.what()<<"\n";
		return 1;
		}
	}

int WMPGRunSelfTest(const std::wstring& commandLine)
	{
	int argumentCount = 0;
	LPWSTR* arguments = CommandLineToArgvW(commandLine.c_str(), &argumentCount);

	std::vector<std::wstring> args(arguments, arguments + argumentCount);
	LocalFree(arguments);

	// args[0] = exe, args[1] = --selftest
	const std::wstring output = args.size() > 2 ? args[2] : L"WaterMPG_selftest.txt";
	const int championshipId = args.size() > 3 ? _wtoi(args[3].c_str()) : 1;
	const int coachCount = args.size() > 4 ? _wtoi(args[4].c_str()) : 8;

	std::ostringstream report;

	try
		{
		WMPGClient client;

		// Token enregistre par l'application, s'il existe : active les donnees authentifiees
		// (division, statuts des joueurs...), lues depuis le cache tant qu'il est frais.
		if (std::ifstream tokenStream(WMPGGetDataDirectory() / "token.txt", std::ios::binary); tokenStream)
			client.SetToken(std::string(std::istreambuf_iterator<char>(tokenStream), std::istreambuf_iterator<char>()));

		WMPGApiDataProvider provider(client, WMPGCache(WMPGGetDataDirectory() / "cache"));

		WMPGCompetition competition;
		competition.type = WMPGCompetitionType::League;
		competition.id = "selftest";
		competition.name = "Selftest";
		competition.championshipId = championshipId;

		// Division optionnelle (relue depuis le cache perime si aucun token n'est enregistre).
		if (args.size() > 5)
			competition.divisionId = Narrow(args[5]);
		if (competition.divisionId == "-")
			competition.divisionId.clear();
		// Simulation de tournoi : args[5] = tournoi
		if (competition.divisionId == "tournoi")
			{
			competition.type = WMPGCompetitionType::Tournament;
			competition.id = "simulation_tournament_" + std::to_string(championshipId);
			competition.divisionId.clear();
			}
		// Tournoi : args[5] = mpg_tournament_...
		if (competition.divisionId.rfind("mpg_tournament", 0) == 0)
			{
			competition.type = WMPGCompetitionType::Tournament;
			competition.id = competition.divisionId;
			competition.divisionId.clear();
			competition.championshipId = 0;
			}
		if (args.size() > 6 && args[6].rfind(L"mpg_team", 0) == 0)
			competition.teamId = Narrow(args[6]);
		// args[7] = journee, sauf s'il s'agit d'une option (cle=valeur, prefixe: ou mot-cle) : sinon
		// "--selftest out 1 8 - - knapsack" chargerait la saison en cours.
		const bool optionWord = args.size() > 7 && (args[7] == L"knapsack" || args[7] == L"precise" || args[7] == L"explain" || args[7] == L"analyse");
		if (args.size() > 7 && !optionWord && args[7].find(L'=') == std::wstring::npos && args[7].find(L':') == std::wstring::npos)
			{
			competition.divisionStatus = 4;
			competition.isLive = args[7] == L"live";
			}

		WMPGMercatoDataSet dataSet = provider.Load(competition, {}, {});
		if (competition.divisionId.empty())
			dataSet.league.coachCount = coachCount;
		// "appli" : memes corrections manuelles et memes reglages (settings.json) que l'application.
		const bool asApplication = std::find(args.begin(), args.end(), std::wstring(L"appli")) != args.end();
		if (asApplication)
			{
			WMPGCorrectionSet corrections;
			corrections.Load(std::atoi(dataSet.league.championshipId.c_str()));
			WMPGApplyCorrections(corrections, WMPGCorrectionGameweek(dataSet), dataSet.players);
			}

		report << dataSet.sourceDescription << "\n";
		report << Format("Periode : J%d a J%d, %d coachs, budget %d\n", dataSet.league.firstGameweek, dataSet.league.lastGameweek, dataSet.league.coachCount, dataSet.league.budget);
		report << Format("Mercato : tour %d, budget restant %d, %d joueurs possedes, %d offres en cours (%d engages)\n", dataSet.mercato.turn, dataSet.mercato.remainingBudget,
			static_cast<int>(dataSet.mercato.ownedPlayers.size()), static_cast<int>(dataSet.mercato.pendingBids.size()), dataSet.mercato.PendingBidsTotal());
		if (dataSet.league.squadRestricted)
			report << Format("Limiter les effectifs : %d joueurs max (par poste : %d / %d / %d / %d, 0 = libre)\n", dataSet.league.maximumSquadSize,
				dataSet.league.maximumPlayers[0], dataSet.league.maximumPlayers[1], dataSet.league.maximumPlayers[2], dataSet.league.maximumPlayers[3]);

		if (dataSet.tournament)
			for (const std::string& constraint : dataSet.tournament->constraints)
				report << "  [tournoi] " << constraint << "\n";
		for (const std::string& warning : dataSet.warnings)
			report << "  [avertissement] " << warning << "\n";

		// Dernier match du club : sorties sur blessure, expulsions, jaunes qui suspendent ; ce qui en est retenu
		// (statut MPG / Betinf qui prime sinon).
		for (const WMPGPlayerProfile& player : dataSet.players)
			if (const auto& event = player.lastMatchEvent)
				report << Format("  [dernier match] %-24s %-5s %s -> %s\n", player.GetDisplayName().c_str(), dataSet.GetClubName(player.clubId).c_str(),
					event->Describe().c_str(), event->applied ? WMPGAvailabilityName(event->Availability()) : (std::string(WMPGAvailabilityName(player.SourceAvailability())) + " (MPG / Betinf)").c_str());

		// Statuts Betinf rapproches : statut MPG (avant Betinf), entree Betinf, et ce qui en est retenu.
		for (const WMPGPlayerProfile& player : dataSet.players)
			if (const auto& external = player.externalStatus)
				{
				const char* mpg = WMPGAvailabilityName(player.mpgAvailability.value_or(player.availability));
				std::string lastPlayed = "-";   // Date du dernier match joue (controle de la regle "a rejoue depuis").
				for (const WMPGPlayerMatchStats& match : player.currentSeason.matches)
					if (match.played)
						for (const WMPGFixture& fixture : dataSet.fixtures)
							if (fixture.gameweek == match.gameweek && (fixture.homeClubId == player.clubId || fixture.awayClubId == player.clubId) && fixture.date.size() >= 10
								&& (lastPlayed == "-" || fixture.date.substr(0, 10) > lastPlayed))
								lastPlayed = fixture.date.substr(0, 10);
				report << Format("  [betinf] %-24s %-5s MPG %-10s | %s %-3s %-14s maj %s, a joue le %s -> %s\n", player.GetDisplayName().c_str(), dataSet.GetClubName(player.clubId).c_str(),
					*mpg ? mpg : "dispo", external->source.c_str(), external->marker.c_str(), external->reason.c_str(), external->date.c_str(), lastPlayed.c_str(),
					external->outdated ? "a rejoue, ignore" : (external->applied ? "applique" : "MPG prime"));
				}

		// Options de reglage, appliquees dans l'ordre : choix de l'optimiseur, base:, sim:, eval:, exclure=.
		WMPGMercatoEngine engine;
		if (asApplication && !engine.LoadSettings(WMPGGetDataDirectory() / "settings.json"))
			report << "  [avertissement] settings.json non lu, reglages par defaut\n";
		// "knapsack" : optimiseur de base seul (rapide) ; par defaut, formations simulees.
		if (std::find(args.begin(), args.end(), std::wstring(L"knapsack")) != args.end())
			engine.GetOptimizers().SelectById("knapsack");
		if (std::find(args.begin(), args.end(), std::wstring(L"precise")) != args.end() && engine.GetOptimizers().SelectById("simulated"))
			{
			engine.GetOptimizers().Selected().GetParameters().Set("simulations", 1500);
			engine.GetOptimizers().Selected().GetParameters().Set("gameweeks", 8);
			}
		// Reglage de l'optimiseur de base : base:<id>=<valeur> (ex. base:budget.maxCredits.G=45).
		// Le knapsack est selectionne le temps du reglage, puis l'optimiseur choisi est reselectionne.
		for (const std::wstring& arg : args)
			if (arg.rfind(L"base:", 0) == 0 && arg.find(L'=') != std::wstring::npos && engine.GetOptimizers().SelectById("knapsack"))
				{
				const std::size_t equal = arg.find(L'=');
				engine.GetOptimizers().Selected().GetParameters().Set(Narrow(arg.substr(5, equal - 5)), _wtof(arg.substr(equal + 1).c_str()));
				engine.GetOptimizers().SelectById(std::find(args.begin(), args.end(), std::wstring(L"knapsack")) != args.end() ? "knapsack" : "simulated");
				}
		// Reglage de l'optimiseur simule : sim:<id>=<valeur> (ex. sim:risk.aversion=1).
		for (const std::wstring& arg : args)
			if (arg.rfind(L"sim:", 0) == 0 && arg.find(L'=') != std::wstring::npos)
				if (auto* simulated = dynamic_cast<WMPGSimulatedSquadOptimizer*>(&engine.GetOptimizers().Selected()))
					{
					const std::size_t equal = arg.find(L'=');
					simulated->GetParameters().Set(Narrow(arg.substr(4, equal - 4)), _wtof(arg.substr(equal + 1).c_str()));
					}
		// Reglage de l'evaluateur : eval:<id>=<valeur> (ex. eval:data.luckRemoval=0).
		for (const std::wstring& arg : args)
			if (arg.rfind(L"eval:", 0) == 0 && arg.find(L'=') != std::wstring::npos)
				{
				const std::size_t equal = arg.find(L'=');
				engine.GetEvaluators().Selected().GetParameters().Set(Narrow(arg.substr(5, equal - 5)), _wtof(arg.substr(equal + 1).c_str()));
				}
		// Reglage de l'optimiseur de compo : compo:<id>=<valeur>, applique aussi au calcul de reference.
		auto setLineup = [&](WMPGMercatoEngine& target)
			{
			for (const std::wstring& arg : args)
				if (arg.rfind(L"compo:", 0) == 0 && arg.find(L'=') != std::wstring::npos)
					{
					const std::size_t equal = arg.find(L'=');
					target.GetLineupOptimizers().Selected().GetParameters().Set(Narrow(arg.substr(6, equal - 6)), _wtof(arg.substr(equal + 1).c_str()));
					}
			};
		setLineup(engine);
		const bool baseOverrides = std::any_of(args.begin(), args.end(), [](const std::wstring& arg)
			{
			return arg.rfind(L"base:", 0) == 0 || arg.rfind(L"sim:", 0) == 0 || arg.rfind(L"exclure=", 0) == 0;
			});
		const WMPGMercatoDataSet dataSetCopy = baseOverrides ? dataSet : WMPGMercatoDataSet{};
		// Joueur laisse aux adversaires : exclure=<nom de famille ou numero MPG> (compare a l'effectif sans exclusion).
		for (const std::wstring& arg : args)
			if (arg.rfind(L"exclure=", 0) == 0)
				{
				const std::string key = Narrow(arg.substr(8));
				const bool numeric = !key.empty() && std::all_of(key.begin(), key.end(), [](char c) { return c >= '0' && c <= '9'; });
				for (const WMPGPlayerProfile& player : dataSet.players)
					if (numeric ? player.id == "mpg_championship_player_" + key : player.lastName == key)
						{
						dataSet.mercato.unavailablePlayerIds.push_back(player.id);
						report << Format("Exclu (achete par un adversaire) : %s\n", player.GetDisplayName().c_str());
						}
				}
		engine.SetDataSet(std::move(dataSet));
		engine.Run(true);

		if (!engine.GetLastError().empty())
			report << "ERREUR : " << engine.GetLastError() << "\n";

		// Comparaison equitable avec les reglages par defaut : les deux effectifs retenus jouent contre
		// les memes effectifs de reference (ceux du mercato sans reglage base:).
		if (baseOverrides && !engine.GetPlan().picks.empty())
			{
			WMPGMercatoEngine reference;
			setLineup(reference);
			reference.SetDataSet(WMPGMercatoDataSet(dataSetCopy));
			reference.Run(true);
			auto* simulated = dynamic_cast<WMPGSimulatedSquadOptimizer*>(&reference.GetOptimizers().Selected());
			if (simulated != nullptr && !reference.GetPlan().picks.empty())
				{
				auto ids = [&](const WMPGSquadPlan& plan)
					{
					std::vector<std::string> result;
					for (const WMPGSquadPick& pick : plan.picks) result.push_back(reference.GetDataSet().players[pick.playerIndex].id);
					return result;
					};
				const int gameweeks = (std::min)(IntArgument(args, L"journees=", 8), (std::max)(1, reference.GetDataSet().league.GameweekCount()));
				const int simulations = IntArgument(args, L"sims=", 3000);
				using Side = WMPGSimulatedSquadOptimizer::Side;
				const int threads = IntArgument(args, L"threads=", 1);
				// Scenarios distincts de ceux qui ont choisi les effectifs : pas d'avantage au plus chanceux.
				const auto defaults = simulated->Simulate(reference.GetDataSet(), ids(reference.GetPlan()), simulated->GetLastReferences(), Side::Schedule, gameweeks, simulations, threads, true);
				const auto tuned = simulated->Simulate(reference.GetDataSet(), ids(engine.GetPlan()), simulated->GetLastReferences(), Side::Schedule, gameweeks, simulations, threads, true);
				report << Format("\n=== Reglages base: contre defaut (memes references, %d journees, %d simulations) ===\n", gameweeks, simulations);
				// Ecart observe pour chaque strategie sur les marches simules.
				auto risk = [](const WMPGSquadPlan& plan)
					{
					if (plan.alternatives.empty()) return 0.0;
					const auto& alt=plan.alternatives.front();
					return alt.idealPoints-alt.points;
					};
				report << Format("  defaut : %.3f pts/journee (perte attendue des encheres %.3f -> %.3f), cout %d, depenses G %d D %d M %d A %d\n", defaults.Average(), risk(reference.GetPlan()), defaults.Average() - risk(reference.GetPlan()), reference.GetPlan().totalCost,
					reference.GetPlan().spentByPosition[0], reference.GetPlan().spentByPosition[1], reference.GetPlan().spentByPosition[2], reference.GetPlan().spentByPosition[3]);
				report << Format("  regle  : %.3f pts/journee (perte attendue des encheres %.3f -> %.3f), cout %d, depenses G %d D %d M %d A %d\n", tuned.Average(), risk(engine.GetPlan()), tuned.Average() - risk(engine.GetPlan()), engine.GetPlan().totalCost,
					engine.GetPlan().spentByPosition[0], engine.GetPlan().spentByPosition[1], engine.GetPlan().spentByPosition[2], engine.GetPlan().spentByPosition[3]);
				}
			}

		const WMPGMercatoDataSet& data = engine.GetDataSet();
		const auto& evaluations = engine.GetEvaluations();

		// Diagnostic d'un joueur : joueur=<nom>
		for (const std::wstring& arg : args)
			if (arg.rfind(L"joueur=", 0) == 0)
				for (std::size_t p = 0; p < data.players.size(); ++p)
					{
					const WMPGPlayerProfile& player = data.players[p];
					if (player.lastName != Narrow(arg.substr(7))) continue;
					const WMPGPlayerSeasonStats& season = player.currentSeason;
					int injured = 0;
					std::string detail;
					for (const WMPGPlayerMatchStats& match : season.matches)
						{
						if (match.absenceStatus == 4) injured++;
						detail += Format(" J%d:%s", match.gameweek, match.started ? "T" : match.played ? "R" : match.absenceStatus == 4 ? "B" : match.absenceStatus == 5 ? "S" : "-");
						}
					report << Format("[joueur] %s %s : dispo %d, saison : club %d, joues %d, titu %d, detail %zu matchs (complet %d, blesse %d) ; saison prec. : joues %d, titu %d ; titu estimee %.0f%%, note %.2f, score %.1f\n",
						player.firstName.c_str(), player.lastName.c_str(), static_cast<int>(player.availability), season.clubMatches, season.matchesPlayed, season.matchesStarted,
						season.matches.size(), season.matchesComplete ? 1 : 0, injured,
						player.previousSeason ? player.previousSeason->matchesPlayed : -1, player.previousSeason ? player.previousSeason->matchesStarted : -1,
						evaluations[p].startProbability * 100.0, evaluations[p].expectedRating, evaluations[p].score);
					report << "[joueur]  " << detail << "\n";

					// Statuts publies par MPG avant chaque journee (B blesse, S suspendu, I incertain, A absent).
					const auto history = [](const WMPGPlayerSeasonStats& stats)
						{
						std::string text = Format("%d journees lues :", stats.statusHistoryGameweeks);
						for (const auto& [gameweek, status] : stats.statusHistory)
							text += Format(" J%d:%s", gameweek, status == 1 ? "I" : status == 2 ? "B" : status == 3 ? "S" : status == 6 ? "A" : status == 4 || status == 5 ? "R" : "?");
						return text;
						};
					report << "[joueur]  statuts MPG N : " << history(season) << "\n";
					if (player.previousSeason)
						report << "[joueur]  statuts MPG N-1 : " << history(*player.previousSeason) << " ; matchs N-1 retires du calcul : "
							<< evaluations[p].previousUnavailableMatches << "\n";
					}
		const auto& bids = engine.GetBids();

		report << Format("Calcul : %.0f ms\n\n", engine.GetLastRunMilliseconds());

		for (std::size_t position = 0; position < WMPG_POSITION_COUNT; ++position)
			{
			std::vector<std::size_t> indices;
			for (std::size_t p = 0; p < data.players.size(); ++p)
				if (WMPGPositionIndex(data.players[p].position) == position)
					indices.push_back(p);

			std::sort(indices.begin(), indices.end(), [&](std::size_t a, std::size_t b) { return evaluations[a].score > evaluations[b].score; });

			report << "=== " << WMPGPositionName(WMPGPositionFromIndex(position)) << " (top 15 sur " << indices.size() << ") ===\n";
			report << "Joueur                     Club   Pf  Cote  Note  Titu  Buts/m  ButsAtt  Cal   Fiab  Juste  Marche  Min Cib Max\n";

			for (std::size_t i = 0; i < std::min<std::size_t>(15, indices.size()); ++i)
				{
				const std::size_t p = indices[i];
				const WMPGPlayerProfile& player = data.players[p];
				const WMPGPlayerEvaluation& evaluation = evaluations[p];
				const WMPGBidRange& bid = bids[p];

				double goalsPerMatch = 0.0;
				for (const auto& criterion : evaluation.breakdown)
					if (criterion.criterionId == "goalThreat" || criterion.criterionId == "goals") goalsPerMatch = criterion.rawValue;

				report << Format("%-26.26s %-6.6s %-3s %4d  %5.1f %4.0f%%  %6.2f  %7.2f  %4.2f  %4.2f  %5.0f  %6.0f  %3d %3d %3d %s %s\n",
					player.GetDisplayName().c_str(), data.GetClubName(player.clubId).c_str(), WMPGUltraPositionShortName(player.ultraPosition),
					player.quotation, evaluation.score, evaluation.startProbability * 100.0, goalsPerMatch, evaluation.expectedGoals,
					evaluation.calendarFactor, evaluation.reliability, bid.fairValue, bid.marketEstimate, bid.minimum, bid.target, bid.maximum, bid.comment.c_str(), WMPGAvailabilityName(player.availability));
				}

			report << "\n";
			}

		// Aller-retour de la configuration : un parametre modifie doit etre relu a l'identique.
		if (WMPGParameterSet& parameters = engine.GetEvaluators().Selected().GetParameters(); !parameters.GetParameters().empty())
		{
		const std::filesystem::path settingsPath = WMPGGetDataDirectory() / "selftest_settings.json";
		const std::string id = parameters.GetParameters().back().id;
		const double original = parameters.Get(id);

		parameters.Set(id, 1.234);
		const bool saved = engine.SaveSettings(settingsPath);
		parameters.Set(id, original);
		const bool loaded = engine.LoadSettings(settingsPath);
		const double reloaded = parameters.Get(id);
		parameters.Set(id, original);
		std::filesystem::remove(settingsPath);

		report << Format("Configuration : sauvegarde %s, relecture %s, %s = %.3f (attendu 1.234)\n\n",
			saved ? "ok" : "ECHEC", loaded ? "ok" : "ECHEC", id.c_str(), reloaded);
		}

		const WMPGSquadPlan& plan = engine.GetPlan();

		report << "=== Effectif optimal ===\n";
		report << Format("Faisable : %s, cout %d / %d, objectif %.1f, buts attendus des titulaires %.1f\n",
			plan.feasible ? "oui" : "non", plan.totalCost, plan.budget, plan.objective, plan.expectedStarterGoals);
		report << Format("Effectif : %d G, %d D, %d M, %d A - depenses : G %d, D %d, M %d, A %d\n",
			plan.counts[0], plan.counts[1], plan.counts[2], plan.counts[3],
			plan.spentByPosition[0], plan.spentByPosition[1], plan.spentByPosition[2], plan.spentByPosition[3]);

		for (const std::string& message : plan.messages)
			report << "  " << message << "\n";
		for (const WMPGSquadAlternative& alternative : plan.alternatives)
			report << Format("    %.3f pts (complet %.3f, %4.1f/%2d encheres) %s %-34s cout %d, depenses G %d D %d M %d A %d\n", alternative.points, alternative.idealPoints,
				alternative.expectedWins, alternative.targets, alternative.tie ? "=" : " ", alternative.label.c_str(),
				alternative.totalCost, alternative.spentByPosition[0], alternative.spentByPosition[1], alternative.spentByPosition[2], alternative.spentByPosition[3]);

		for (const WMPGSquadPick& pick : plan.picks)
			{
			const WMPGPlayerProfile& player = data.players[pick.playerIndex];
			report << Format("  %s %-3s %-26.26s %-6.6s cote %3d  mise %3d (%3.0f%%, marche %3d)  note %5.1f  titu %3.0f%%  buts att. %5.2f\n",
				WMPGPositionShortName(player.position), pick.starter ? "TIT" : "", player.GetDisplayName().c_str(), data.GetClubName(player.clubId).c_str(),
				player.quotation, pick.price, pick.winProbability * 100.0, pick.market, evaluations[pick.playerIndex].score, evaluations[pick.playerIndex].startProbability * 100.0,
				evaluations[pick.playerIndex].expectedGoals);
			if (pick.maximum > 0)
				report << Format("        marche %3d  max %3d  perte %5.1f cr  repli %s\n", pick.market, pick.maximum, pick.lossCredits,
					pick.fallback < data.players.size() ? data.players[pick.fallback].GetDisplayName().c_str() : "-");
			}

		// --- --mercatotest : choix de l'effectif selon le terrain simule ---
		if (args.size() > 1 && args[1] == L"--mercatotest")
			RunSideComparison(engine, args, report);

		// --- Journee : compo optimale (args[6] = equipe, args[7] = "live" si la journee est en cours) ---
		if (data.matchDay && data.matchDay->phase != WMPGLeaguePhase::Mercato)
			{
			// "livesubs" : remplacements live forces, meme si la ligue ne les autorise pas.
			WMPGMatchDay day = *data.matchDay;
			if (std::find(args.begin(), args.end(), std::wstring(L"livesubs")) != args.end()) day.liveSubstitutesAvailable = true;
			report << "\n=== Journee MPG ===\n";
			report << Format("Etape : %s, J%d (reelle %d), %s contre %s, %d journees restantes\n", WMPGLeaguePhaseName(day.phase), day.divisionGameweek, day.realGameweek,
				day.home ? "domicile" : "exterieur", day.TeamName(day.opponentTeamId).c_str(), day.RemainingGameweeks());

			for (const auto& [bonus, stock] : day.availableBonuses)
				report << Format("  bonus %-16s x%d\n", WMPGBonusName(bonus), stock);

			// Bonus gardes pour les playoffs, comme les fenetres Preparation et Analyse de ligue.
			WMPGPlayoffBonusPlan playoffPlan;
			if (day.phase != WMPGLeaguePhase::Finished && !day.divisionMatchId.empty())
				{
				const auto begin = std::chrono::steady_clock::now();
				playoffPlan = engine.GetLineupOptimizers().Selected().PlanPlayoffBonuses({ data, day, nullptr });
				// garder=nerfGoalkeeper+boostAllPlayers : bonus gardes imposes, comme le choix manuel de la preparation.
				for (const std::wstring& arg : args)
					if (arg.rfind(L"garder=", 0) == 0)
						{
						std::map<WMPGBonus, int> keep;
						std::istringstream names(Narrow(arg.substr(7)));
						for (std::string name; std::getline(names, name, '+');)
							if (const WMPGBonus bonus = WMPGBonusFromApiName(name); bonus != WMPGBonus::None) ++keep[bonus];
						playoffPlan.ApplyChoice(&keep);
						}
				if (playoffPlan.valid)
					report << WMPGPlayoffBonusSummary(playoffPlan) << Format(" (%.1f s)\n",
						std::chrono::duration<double>(std::chrono::steady_clock::now() - begin).count()) << WMPGPlayoffBonusDetails(playoffPlan) << "\n";
				for (const auto& option : playoffPlan.tried)
					report << Format("   essai %-34s titre %.2f %% / rivaux gardent %.2f %% / moyenne %.2f %%\n", WMPGBonusListText(option.keep).c_str(),
						100 * option.champion, 100 * option.championRivalsKeep, 100 * option.Value());
				}

			// Option "analyse" (saisons=N) : analyse de ligue (fenetre Analyse de ligue).
			if (std::find(args.begin(), args.end(), std::wstring(L"analyse")) != args.end())
				{
				WMPGLeagueAnalysisInput analysisInput{ data, day, nullptr };
				for (const std::wstring& arg : args)
					if (arg.rfind(L"saisons=", 0) == 0) analysisInput.draws = std::stoi(arg.substr(8));
				if (playoffPlan.valid) analysisInput.playoffPlan = &playoffPlan;
				const WMPGLeagueAnalysis analysis = engine.GetLineupOptimizers().Selected().AnalyzeLeague(analysisInput);
				report << Format("\n=== Analyse de ligue : %s, %d saisons, journees %d a %d, %.1f s ===\n", analysis.valid ? "ok" : "ECHEC",
					analysis.draws, analysis.firstSimulatedGameweek, analysis.totalGameweeks, analysis.seconds);
				for (const std::string& message : analysis.messages) report << "  " << message << "\n";
				report << "  Coach                      Pts  J  Force  Calend  PtsFin  DiffFin  Rang   1er  Playoffs Champion\n";
				for (const auto& team : analysis.teams)
					report << Format("  %-24.24s %4d %2d  %5.2f  %6.2f  %6.1f  %+7.1f  %4.1f  %4.0f%%  %6.0f%%  %6.0f%%\n", team.name.c_str(), team.points, team.played,
						team.strengthPoints, team.schedulePoints, team.expectedPoints, team.expectedDifference, team.expectedRank,
						100 * team.first, 100 * team.playoffs, 100 * team.champion);
				for (const auto& fixture : analysis.fixtures)
					if (!fixture.played && fixture.gameweek <= analysis.firstSimulatedGameweek + 1)
						report << Format("  J%-2d %-22.22s - %-22.22s  1 %3.0f%%  N %3.0f%%  2 %3.0f%%  buts %.2f-%.2f  probable %d-%d (%.0f%%)\n", fixture.gameweek,
							day.TeamName(fixture.home).c_str(), day.TeamName(fixture.away).c_str(), 100 * fixture.homeWin, 100 * fixture.draw, 100 * fixture.awayWin,
							fixture.homeGoals, fixture.awayGoals, fixture.likelyHome, fixture.likelyAway, 100 * fixture.likelyShare);
				for (const auto& lineup : analysis.lineups)
						{
						report << Format("  J%d %-22.22s %s %s bonus %s (%.1f) :", lineup.gameweek, day.TeamName(lineup.teamId).c_str(), lineup.lineup.composition.c_str(), lineup.optimized ? "optimisee" : "estimee", WMPGBonusName(lineup.lineup.bonus), lineup.expectedRating);
						for (const std::string& id : lineup.lineup.starters)
							{
							const WMPGPlayerProfile* player = data.FindPlayer(id);
							report << " " << (player ? player->GetDisplayName() : std::string("-")) << (id == lineup.lineup.captain ? "(C)" : "");
							}
						report << "\n";
						}
				}

			auto playerName = [&](const std::string& id) -> std::string
				{
				if (id.empty()) return "-";
				const WMPGPlayerProfile* player = data.FindPlayer(id);
				return player ? player->GetDisplayName() : id;
				};

			auto printLineup = [&](const char* title, const WMPGLineupIds& lineup)
				{
				report << title << " " << lineup.composition << " : ";
				for (const std::string& id : lineup.starters) report << playerName(id) << ", ";
				report << "\n    banc : ";
				for (const std::string& id : lineup.bench) report << playerName(id) << ", ";
				report << "\n    capitaine : " << playerName(lineup.captain) << ", bonus : " << WMPGBonusName(lineup.bonus) << " " << playerName(lineup.bonusTarget) << "\n";
				for (const WMPGLineupIds::Sub& sub : lineup.tacticalSubs)
					report << Format("    rempl. tactique : %s -> %s si < %.1f\n", playerName(sub.starter).c_str(), playerName(sub.sub).c_str(), sub.threshold);
				};

			if (day.savedLineup) printLineup("Compo enregistree", *day.savedLineup);
			if (day.liveMatch)
				report << Format("Match en direct / precedent : %s, statut %d, score serveur %d-%d\n", day.liveMatch->id.c_str(), static_cast<int>(day.liveMatch->status),
					day.liveMatch->serverHomeScore.value_or(-1), day.liveMatch->serverAwayScore.value_or(-1));
			if (day.liveMatch)
				{
				const WMPGMatch liveSheet = day.liveMatch->status == WMPGDivisionMatchStatus::Finished ? WMPGFinalLineupMatch(*day.liveMatch) : day.liveMatch->match;
				const WMPGMatchResult live = WMPGMatchEngine().Play(liveSheet, true);
				report << Format("  Moteur : %d - %d (%d + %d joueurs sans note)\n", live.home.score, live.away.score, live.home.pendingPlayers, live.away.pendingPlayers);
				for (const WMPGTeamResult* team : { &live.home, &live.away })
					{
					for (const WMPGLineupEntry& entry : team->lineup)
						report << Format("    %s %-22.22s %s note %.1f bonus %+.1f finale %.1f buts %d %s\n", WMPGPositionShortName(entry.line),
							entry.player >= 0 ? liveSheet.players[entry.player].name.c_str() : "Rotaldo", entry.pending ? "ATTENTE" : "       ", entry.rating, entry.bonus, entry.finalRating, entry.goals, entry.mpgGoal ? "BUT MPG" : "");
					for (const std::string& event : team->events) report << "    > " << event << "\n";
					}

				// Prediction du panneau Live : etat actuel, puis sans aucune prestation connue (avant match).
				const WMPGLineupOptimizer& model = engine.GetLineupOptimizers().Selected();
				if (model.PredictsLive())
					{
					WMPGMatch blank = day.liveMatch->match;
					for (WMPGMatchPlayer& player : blank.players)
						{
						player.state = WMPGPerformanceState::Pending;
						player.rating = 0.0;
						player.goals = player.ownGoals = 0;
						player.matchLive = false;
						}
					// Mi-temps simulee : notes connues devenues provisoires (45'), buts deja marques gardes.
					WMPGMatch halfTime = day.liveMatch->match;
					for (WMPGMatchPlayer& player : halfTime.players)
						if (player.state == WMPGPerformanceState::Played)
							{
							player.matchLive = true;
							player.matchTime = "45' +2";
							}
					// Previsions calculees une fois (comme le panneau), reutilisees pour chaque etat du match.
					const auto forecast = model.PrepareLive({ data, day, blank, day.liveMatch->realGameweek, nullptr });
					const std::pair<const char*, const WMPGMatch*> cases[] = { { "etat actuel", &day.liveMatch->match }, { "mi-temps", &halfTime }, { "avant match", &blank } };
					for (const auto& [label, sheet] : cases)
						{
						const WMPGLivePrediction p = forecast ? WMPGLineupOptimizer::PredictLive(*forecast, *sheet) : WMPGLivePrediction{};
						report << Format("  Prediction (%s) : %s %.2f - %.2f (MPG %.2f / %.2f) V/N/D %.0f/%.0f/%.0f %% %s\n", label, p.valid ? "" : "ECHEC",
							p.homeGoals, p.awayGoals, p.homeMpgGoals, p.awayMpgGoals, 100 * p.homeWin, 100 * p.draw, 100 * p.awayWin, p.message.c_str());
						for (const WMPGLivePrediction::Score& s : p.scores) report << Format("    %d-%d %.1f %%\n", s.home, s.away, 100 * s.probability);
						if (p.valid && sheet == &day.liveMatch->match)
							{
							// Score du panneau Live : buts reels connus + buts MPG avec notes reelles + estimees.
							const WMPGMatch estimatedSheet = WMPGEstimatedLiveMatch(*sheet, p);
							const WMPGMatchResult est = WMPGMatchEngine().Play(estimatedSheet, true);
							report << Format("  Notes reelles + estimees : %d - %d (affiche : %d (+%d) - %d (+%d))\n", est.home.score, est.away.score,
								live.home.score - live.home.mpgGoals, est.home.mpgGoals, live.away.score - live.away.mpgGoals, est.away.mpgGoals);
							for (const WMPGTeamResult* team : { &est.home, &est.away })
								{
								report << Format("    reels %d MPG %d CSC concedes %d CSC Rotaldos %d moyenne %.2f\n", team->realGoals, team->mpgGoals, team->ownGoalsConceded, team->rotaldoOwnGoals, team->average);
								for (const WMPGLineupEntry& entry : team->lineup)
									{
									const std::string replaced = entry.origin != WMPGLineupOrigin::Starter && entry.replaced >= 0 ? "(remplace " + estimatedSheet.players[entry.replaced].name + ")" : "";
									report << Format("    %s %-22.22s note %.2f bonus %+.1f finale %.2f buts %d lignes %d/%d %s %s\n", WMPGPositionShortName(entry.line),
										entry.player >= 0 ? estimatedSheet.players[entry.player].name.c_str() : "Rotaldo", entry.rating, entry.bonus, entry.finalRating, entry.goals,
										entry.linesPassed, entry.linesToPass, entry.mpgGoal ? (entry.mpgGoalCanceled ? "BUT MPG annule" : "BUT MPG") : "", replaced.c_str());
									}
								for (const std::string& event : team->events) report << "    > " << event << "\n";
								}
							}
						if (p.valid && sheet == &day.liveMatch->match)
							for (int side = 0; side < 2; ++side)
								for (std::size_t slot = 0; slot < p.slots[side].size(); ++slot)
									if (p.slots[side][slot].size() > 1)
										{
										std::string text;
										for (const WMPGLivePrediction::SlotOutcome& o : p.slots[side][slot])
											text += Format(" %s %.0f%%", o.player >= 0 ? sheet->players[o.player].name.c_str() : "Rotaldo", 100 * o.probability);
										report << Format("    %s poste %zu :%s\n", side == 0 ? "DOM" : "EXT", slot + 1, text.c_str());
										}
						if (p.valid && sheet == &day.liveMatch->match)
							for (int side = 0; side < 2; ++side)
								for (std::size_t i = 0; i < p.players[side].size(); ++i)
									if (const auto& e = p.players[side][i]; e.onPitch > 0.0)
										report << Format("    %s %-22.22s joue %3.0f %% note reelle %.2f / terrain %3.0f %% sorti tact. %3.0f %% finale %.2f but %3.0f %% MPG %3.0f %%\n", side == 0 ? "DOM" : "EXT",
											sheet->players[i].name.c_str(), 100 * p.playProbability[i], p.realRating[i], 100 * e.onPitch, 100 * e.tacticalOut, e.finalRating, 100 * e.goal, 100 * e.mpgGoal);
						}
					}
				}

			if (!day.divisionMatchId.empty())
				{
				if (playoffPlan.valid) day.playoffReserve = playoffPlan.Chosen().keep;
				WMPGLineupInput lineupInput{ data, day, nullptr };
				lineupInput.threads = 0;
				lineupInput.explainFormations = std::find(args.begin(), args.end(), std::wstring(L"explain")) != args.end();
				for (const std::wstring& arg : args)
					if (arg.rfind(L"gkmarge=", 0) == 0)
						engine.GetLineupOptimizers().Selected().GetParameters().Set("opponentKeeperMargin", std::stod(arg.substr(8)));
				const WMPGLineupPlan lineupPlan = engine.GetLineupOptimizers().Selected().Optimize(lineupInput);
				report << Format("\nOptimisation : %s, %d simulations, %.0f ms\n", lineupPlan.valid ? "ok" : "ECHEC", lineupPlan.simulations, lineupPlan.milliseconds);
				for (const std::string& message : lineupPlan.messages) report << "  " << message << "\n";

				for (int i = 0; i < static_cast<int>(lineupPlan.forecasts.size()); ++i)
					{
					const WMPGLineupForecast& f = lineupPlan.forecasts[i];
					report << Format("      score attendu %.2f - %.2f (club %.2f / %.2f) effet %+.2f base %.2f\n", f.expectedGoalsFor, f.expectedGoalsAgainst, f.clubGoalsFor, f.clubGoalsAgainst, f.breakdown.opponentAdjustment, f.baseRating);
					report << Format("  %s %s %-24.24s %-10.10s vs %-10.10s %s jouer %3.0f%%  note %.2f +-%.2f  buts %.2f  dispo %d/%d bless %d susp %d%s\n", i < lineupPlan.myForecastCount ? "MOI" : "ADV",
						WMPGPositionShortName(f.position), f.name.c_str(), data.GetClubName(f.clubId).c_str(), data.GetClubName(f.opponentClubId).c_str(), f.home ? "dom" : "ext",
						f.playProbability * 100.0, f.meanRating, f.ratingDeviation, f.goalRate, f.breakdown.seasonPlayed, f.breakdown.seasonClubMatches, f.breakdown.injuredMatches, f.breakdown.suspendedMatches, f.breakdown.detailed ? "" : " (totaux)");
					}

				for (const WMPGLineupPlayerImpact& impact : lineupPlan.impacts)
					report << Format("  impact %-24.24s %-9s %+.3f vs %s\n", playerName(impact.id).c_str(), impact.starter ? "titulaire" : impact.bench ? "banc" : "hors", impact.deltaPoints, playerName(impact.comparedWith).c_str());

				for (const auto& option : lineupPlan.compositions)
					report << Format("  formation %s : %.3f pts (V %.0f%% N %.0f%% D %.0f%%) buts %.2f-%.2f\n", option.composition.c_str(), option.evaluation.expectedPoints,
						option.evaluation.win * 100, option.evaluation.draw * 100, option.evaluation.loss * 100, option.evaluation.goalsFor, option.evaluation.goalsAgainst);

				report << Format("Sans bonus : %.3f pts\n", lineupPlan.evaluationWithoutBonus.expectedPoints);
				for (const auto& option : lineupPlan.bonuses)
					{
					report << Format("  bonus %-16s x%d : %.3f pts, gain %+.3f (requis %.3f) %s %s %s\n", WMPGBonusName(option.bonus), option.stock, option.evaluation.expectedPoints,
						option.gain, option.requiredGain, playerName(option.target).c_str(), option.recommended ? "<= RECOMMANDE" : "", option.comment.c_str());
					if (!option.futureText.empty()) report << "      suivants : " << option.futureText << "\n";
					}

				auto printLive = [&](const std::optional<WMPGLiveSubPlan>& live)
					{
					if (!live) return;
					report << Format("  live : %.3f pts contre %.3f en tactique\n", live->evaluation.expectedPoints, live->tactical.expectedPoints);
					for (const WMPGLiveSubRule& rule : live->rules)
						report << Format("    %s : %s -> %s si absent%s%s, %.0f%%\n", WMPGKickoffText(rule.kickoff).c_str(), playerName(rule.starter).c_str(), playerName(rule.sub).c_str(),
							rule.threshold > 0.0 ? Format(" ou < %.1f", rule.threshold).c_str() : "", rule.fallback ? " (2e choix)" : "", 100 * rule.share);
					for (const std::string& id : live->uncovered) report << "    sans remplacant : " << playerName(id) << "\n";
					};

				printLineup("Compo recommandee", lineupPlan.lineup);
				printLive(lineupPlan.live);
				for (const WMPGLiveLineup& live : lineupPlan.liveLineups)
					{
					printLineup("Compo pour le live", live.lineup);
					printLive(live.live);
					report << Format("  live %.3f pts contre %.3f (recommandee, tactique) : %+.3f +-%.3f\n", live.live.evaluation.expectedPoints,
						live.recommended.expectedPoints, live.gain, live.margin);
					}
				report << Format("  => %.3f pts (V %.0f%% N %.0f%% D %.0f%%)\n", lineupPlan.evaluation.expectedPoints, lineupPlan.evaluation.win * 100, lineupPlan.evaluation.draw * 100, lineupPlan.evaluation.loss * 100);
				for (const WMPGLineupCompositionOption& option : lineupPlan.compositions)
					if (option.lineup && option.composition != lineupPlan.lineup.composition)
						{
						printLineup(("Variante " + option.composition).c_str(), *option.lineup);
						printLive(option.live);
						report << Format("  => %.3f pts (V %.0f%% N %.0f%% D %.0f%%)\n", option.evaluation.expectedPoints, option.evaluation.win * 100, option.evaluation.draw * 100, option.evaluation.loss * 100);
						}
				if (lineupPlan.savedEvaluation)
					report << Format("Compo enregistree : %.3f pts\n", lineupPlan.savedEvaluation->expectedPoints);
				if (lineupPlan.savedEvaluationWithoutBonus)
					report << Format("Compo enregistree sans son bonus : %.3f pts\n", lineupPlan.savedEvaluationWithoutBonus->expectedPoints);
				printLineup("Compo probable adverse", lineupPlan.opponentLineup);
				}
			}
		}
	catch (const std::exception& exception)
		{
		report << "ECHEC : " << exception.what() << "\n";
		}

	std::ofstream stream(output, std::ios::binary | std::ios::trunc);
	stream << report.str();

	return 0;
	}

int WMPGRunModelTest(const std::wstring& commandLine)
	{
	int argumentCount = 0;
	LPWSTR* arguments = CommandLineToArgvW(commandLine.c_str(), &argumentCount);
	std::vector<std::wstring> args(arguments, arguments + argumentCount);
	LocalFree(arguments);

	// args[0] = exe, args[1] = --modeltest, args[2] = sortie, args[3] = championnat, puis divisions et depuis=N.
	const std::wstring output = args.size() > 2 ? args[2] : L"WaterMPG_modeltest.txt";
	const int championshipId = args.size() > 3 ? _wtoi(args[3].c_str()) : 4;
	const int firstGameweek = IntArgument(args, L"depuis=", 4);

	std::ostringstream report;
	try
		{
		WMPGClient client;
		if (std::ifstream tokenStream(WMPGGetDataDirectory() / "token.txt", std::ios::binary); tokenStream)
			client.SetToken(std::string(std::istreambuf_iterator<char>(tokenStream), std::istreambuf_iterator<char>()));

		const WMPGCache cache(WMPGGetDataDirectory() / "cache");
		WMPGApiDataProvider provider(client, cache);

		WMPGCompetition competition;
		competition.type = WMPGCompetitionType::League;
		competition.id = "modeltest";
		competition.name = "Modeltest";
		competition.championshipId = championshipId;

		WMPGLoadOptions options;
		options.loadPlayerDetails = true;
		options.clubEloHistory = true;
		options.externalStatuses = false;
		const WMPGMercatoDataSet dataSet = provider.Load(competition, options, {});
		report << dataSet.sourceDescription << "\n";

		// Lecture authentifiee en cache (12 h), sinon requete.
		auto fetch = [&](const std::string& path) -> std::optional<Water::WUJson>
			{
			const std::string key = "auth" + path;
			std::optional<std::string> content = cache.Get(key, 12 * 3600);
			if (!content)
				{
				try { content = client.GetAuthenticated(path); cache.Put(key, *content); }
				catch (const std::exception&) { content = cache.Get(key, -1); }
				}
			if (!content) return std::nullopt;
			try { return Water::WUJson::Parse(*content); }
			catch (...) { return std::nullopt; }
			};

		// Compos d'origine des ligues donnees (mpg_division_...), une entree par equipe et par match
		// termine (status 2) : servent de compo jouee au backtest de l'optimiseur de compo.
		std::vector<WMPGBacktestLineup> lineups;
		for (std::size_t a = 4; a < args.size(); ++a)
			{
			if (args[a].rfind(L"mpg_division", 0) != 0) continue;
			const std::string divisionId = Narrow(args[a]);
			const auto division = fetch("/division/" + divisionId);
			if (!division)
				{
				report << "Division illisible : " << divisionId << "\n";
				continue;
				}
			const Water::WUJson state = division->Get("liveState");
			const int firstReal = state.Get("firstRealGameWeek").IsNumber() ? static_cast<int>(state.Get("firstRealGameWeek").GetNumber()) : 0;
			int last = 0;
			for (const char* key : { "currentGameWeekWithPlayoffs", "currentGameWeek" })
				if (last == 0 && state.Get(key).IsNumber()) last = static_cast<int>(state.Get(key).GetNumber());

			int found = 0;
			for (int gameweek = 1; gameweek <= last; ++gameweek)
				{
				const auto json = fetch("/division/" + divisionId + "/game-week/" + std::to_string(gameweek) + "/matches");
				if (!json) continue;
				// Compos d'origine (choix des coachs avant remplacements) : starterId si le titulaire a ete
				// remplace, sinon playerId. La compo finale serait biaisee par le resultat (un titulaire mal note sort).
				const Water::WUJson matches = json->Get("divisionMatches");
				if (!matches.IsArray()) continue;
				for (const Water::WUJson& match : matches.GetArray())
					{
					if (!match.Get("status").IsNumber() || static_cast<int>(match.Get("status").GetNumber()) != 2) continue;
					const Water::WUJson realJson = match.Get("championshipGameWeekNumber");
					const int real = realJson.IsNumber() && realJson.GetNumber() > 0 ? static_cast<int>(realJson.GetNumber()) : firstReal + gameweek - 1;

					auto ids = [&](const char* side)
						{
						std::vector<std::string> result;
						const Water::WUJson pitch = match.Get(side).Get("playersOnPitch");
						for (int slot = 1; slot <= 11; ++slot)
							{
							const Water::WUJson entry = pitch.Get(std::to_string(slot));
							std::string id = entry.Get("starterId").IsString() ? entry.Get("starterId").GetString() : "";
							if (id.empty() && entry.Get("playerId").IsString()) id = entry.Get("playerId").GetString();
							if (!id.empty() && id.rfind("rotaldo", 0) != 0) result.push_back(id);
							}
						return result;
						};
					const std::vector<std::string> home = ids("home");
					const std::vector<std::string> away = ids("away");
					const std::string id = match.Get("id").GetString("");
					lineups.push_back({ id, real, home, away });
					lineups.push_back({ id, real, away, home });
					found++;
					}
				}
			report << Format("Division %s : %d matchs valides (J%d a J%d MPG, journee reelle de depart %d).\n", divisionId.c_str(), found, 1, last, firstReal);
			}
		report << "\n";

		// Periodes : periode=4-10 (plusieurs possibles), sinon depuis=N [jusqu=N].
		// Jeux de parametres : set=nom;id=valeur;id=valeur (plusieurs possibles) -> une ligne de resume
		// par periode et par jeu ; "detail" ajoute le rapport complet de chacun.
		std::vector<std::pair<int, int>> periods;
		std::vector<std::pair<std::string, std::map<std::string, double>>> sets;
		const bool detail = std::find(args.begin(), args.end(), std::wstring(L"detail")) != args.end();
		for (const std::wstring& arg : args)
			{
			if (arg.rfind(L"periode=", 0) == 0)
				{
				const std::wstring value = arg.substr(8);
				const std::size_t dash = value.find(L'-');
				periods.push_back({ _wtoi(value.substr(0, dash).c_str()), dash == std::wstring::npos ? 0 : _wtoi(value.substr(dash + 1).c_str()) });
				}
			if (arg.rfind(L"set=", 0) == 0)
				{
				std::stringstream parts(Narrow(arg.substr(4)));
				std::string part, name;
				std::map<std::string, double> values;
				std::getline(parts, name, ';');
				while (std::getline(parts, part, ';'))
					if (const std::size_t equal = part.find('='); equal != std::string::npos)
						values[part.substr(0, equal)] = std::stod(part.substr(equal + 1));
				sets.push_back({ name, values });
				}
			}
		if (periods.empty()) periods.push_back({ firstGameweek, IntArgument(args, L"jusqu=", 0) });

		// "evaluateur" : backtest de l'evaluateur du mercato (fenetre horizon=N journees) au lieu de l'optimiseur de compo.
		const bool evaluatorMode = std::find(args.begin(), args.end(), std::wstring(L"evaluateur")) != args.end();
		const int horizon = IntArgument(args, L"horizon=", 5);
		if (sets.empty()) sets.push_back({ "defauts", {} });
		for (const auto& [first, last] : periods)
			{
			for (const auto& [name, values] : sets)
				{
				const bool summaryOnly = !detail && sets.size() > 1;
				report << (evaluatorMode ? WMPGRunEvaluatorBacktest(dataSet, first, last, horizon, values, summaryOnly, name)
					: WMPGRunModelBacktest(dataSet, lineups, first, last, values, summaryOnly, name));
				if (!summaryOnly) report << "\n";
				}
			report << "\n";
			}
		}
	catch (const std::exception& exception)
		{
		report << "ECHEC : " << exception.what() << "\n";
		}

	std::ofstream stream(output, std::ios::binary | std::ios::trunc);
	stream << report.str();
	return 0;
	}
