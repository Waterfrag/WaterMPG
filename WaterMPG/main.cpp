// Point d'entree de WaterMPG.
//
// Sans argument particulier : application ImGui (WMPGApplication). Si le premier argument est un
// mode diagnostic, l'executable travaille sans interface, ecrit un rapport texte et se termine :
//   --selftest     pipeline du mercato (+ journee si une division est donnee)     WMPGSelfTest.h
//   --mercatotest  idem, puis choix de l'effectif selon le terrain simule          WMPGSelfTest.h
//   --modeltest    backtest des previsions (optimiseur de compo ou evaluateur)     WMPGSelfTest.h
//   --matchtest    validation du moteur de match sur des reponses API enregistrees WMPGMatchTest.h
//   --postmortem   analyse post mortem d'une ligue ou d'un tournoi                 WMPGSelfTest.h
//   --clubtest     cout d'une paire de titulaires du meme club                     (ici)
// Chaque mode relit la ligne de commande complete : args[0] = executable, args[1] = mode,
// args[2] = fichier de sortie, puis ses arguments propres.

#include "WMPGApplication.h"
#include "WMPGCache.h"
#include "WMPGScenarioBank.h"
#include "WMPGMatchTest.h"
#include "WMPGMonteCarloLineupOptimizer.h"
#include "WMPGSelfTest.h"

#include <Windows.h>
#include <shellapi.h>

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <string>
#include <vector>

namespace
	{
	// Arguments de la ligne de commande complete (args[0] = executable).
	std::vector<std::wstring> CommandLineArguments()
		{
		int count = 0;
		LPWSTR* arguments = CommandLineToArgvW(GetCommandLineW(), &count);
		if (arguments == nullptr) return {};

		std::vector<std::wstring> args(arguments, arguments + count);
		LocalFree(arguments);
		return args;
		}

	// --clubtest [sortie] [tirages] : cout d'une paire de titulaires du meme club.
	int RunClubTest(const std::vector<std::wstring>& args)
		{
		const std::wstring output = args.size() > 2 ? args[2] : L"WaterMPG_clubtest.txt";
		const int scenarios = args.size() > 3 ? _wtoi(args[3].c_str()) : 100000;
		std::ofstream(output) << WMPGMeasureSameClubPairs(scenarios);
		return 0;
		}
	}

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int)
	{
	// Le mode est le premier argument, compare exactement : chercher le texte dans toute la ligne
	// de commande declencherait aussi un mode sur un argument qui le contient (chemin, nom...).
	WMPGBank::SetDirectory(WMPGGetDataDirectory());
	const std::vector<std::wstring> args = CommandLineArguments();
	const std::wstring mode = args.size() > 1 ? args[1] : std::wstring();

	if (mode == L"--generate-scenarios" || mode == L"--validate-scenarios" || mode == L"--benchmark")
		return WMPGRunScenarioCommand(args);
	if (mode == L"--selftest" || mode == L"--mercatotest")
		return WMPGRunSelfTest(GetCommandLineW());
	if (mode == L"--modeltest")
		return WMPGRunModelTest(GetCommandLineW());
	if (mode == L"--matchtest")
		return WMPGRunMatchTest(GetCommandLineW());
	if (mode == L"--postmortem")
		return WMPGRunPostMortemTest(GetCommandLineW());
	if (mode == L"--clubtest")
		return RunClubTest(args);

#ifdef _DEBUG
	// Console de debug : printf / std::cout visibles.
	AllocConsole();

	FILE* stream = nullptr;
	freopen_s(&stream, "CONOUT$", "w", stdout);
	freopen_s(&stream, "CONOUT$", "w", stderr);
#endif

	WMPGApplication app;

	if (!app.Create())
		return -1;

	return app.Run();
	}
